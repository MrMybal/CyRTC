/// @file DxgiScreenSource.cpp
/// Whole-display capture with DXGI desktop duplication (IDXGIOutputDuplication, Windows 8 and later).
///
/// The duplication hands out the desktop image as a GPU texture, and the mouse pointer separately as
/// a position and a shape. Each new image is copied to a staging texture, the pointer is drawn into
/// the mapped pixels, and the mapping is delivered as a BGRA frame.

#include "DxgiScreenSource.hpp"

#include "D3D11Helpers.hpp"
#include "WindowsCaptureCommon.hpp"

#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <memory>
#include <new>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace cyrtc::detail::win {
namespace {

using Microsoft::WRL::ComPtr;

constexpr std::string_view kDisplayIdPrefix = "display:";

/// Upper bound of one AcquireNextFrame call, which cannot be interrupted: it bounds how long stop()
/// may have to wait on an idle desktop.
constexpr UINT kAcquireTimeoutMs = 50;

/// Pause between two attempts to re-create a lost duplication.
constexpr std::chrono::milliseconds kRecoveryRetryInterval{200};

/// How long re-creating the duplication may keep failing before the source gives up.
constexpr std::chrono::seconds kRecoveryTimeout{5};

// ---------------------------------------------------------------------------------------------------
// Display enumeration
// ---------------------------------------------------------------------------------------------------

struct DisplayOutput {
    ComPtr<IDXGIAdapter1> adapter;
    ComPtr<IDXGIOutput> output;
    DXGI_OUTPUT_DESC description{};
    UINT adapterIndex{0};
    UINT outputIndex{0};
    bool primary{false};
};

/// The outputs attached to the desktop, in DXGI enumeration order. A new factory is created on
/// every call: a factory keeps reporting the display topology it was created with.
std::vector<DisplayOutput> listOutputs() {
    std::vector<DisplayOutput> outputs;
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
        return outputs;
    }
    for (UINT adapterIndex = 0;; ++adapterIndex) {
        ComPtr<IDXGIAdapter1> adapter;
        if (factory->EnumAdapters1(adapterIndex, &adapter) != S_OK) {
            break;
        }
        for (UINT outputIndex = 0;; ++outputIndex) {
            ComPtr<IDXGIOutput> output;
            if (adapter->EnumOutputs(outputIndex, &output) != S_OK) {
                break;
            }
            DisplayOutput entry;
            if (FAILED(output->GetDesc(&entry.description)) || entry.description.AttachedToDesktop == FALSE) {
                continue;
            }
            MONITORINFO monitor{};
            monitor.cbSize = sizeof(monitor);
            entry.primary = GetMonitorInfoW(entry.description.Monitor, &monitor) != FALSE &&
                            (monitor.dwFlags & MONITORINFOF_PRIMARY) != 0;
            entry.adapter = adapter;
            entry.output = std::move(output);
            entry.adapterIndex = adapterIndex;
            entry.outputIndex = outputIndex;
            outputs.push_back(std::move(entry));
        }
    }
    return outputs;
}

/// GDI device name of an output ("\\.\DISPLAY1"). It identifies the display for as long as it stays
/// attached, whereas DXGI indices shift when another display is plugged in.
std::wstring gdiDeviceName(const DXGI_OUTPUT_DESC &description) {
    return std::wstring(description.DeviceName,
                        wcsnlen(description.DeviceName, std::size(description.DeviceName)));
}

/// Name of the monitor as its EDID gives it ("DELL U2720Q"), or empty: built-in panels and virtual
/// displays often have none.
std::wstring monitorFriendlyName(const std::wstring &deviceName) {
    UINT32 pathCount = 0;
    UINT32 modeCount = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount) != ERROR_SUCCESS) {
        return {};
    }
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(pathCount);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(modeCount);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(), &modeCount, modes.data(),
                           nullptr) != ERROR_SUCCESS) {
        return {};
    }
    for (UINT32 i = 0; i < pathCount && i < paths.size(); ++i) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
        source.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        source.header.size = sizeof(source);
        source.header.adapterId = paths[i].sourceInfo.adapterId;
        source.header.id = paths[i].sourceInfo.id;
        if (DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS ||
            deviceName != source.viewGdiDeviceName) {
            continue;
        }
        DISPLAYCONFIG_TARGET_DEVICE_NAME target{};
        target.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
        target.header.size = sizeof(target);
        target.header.adapterId = paths[i].targetInfo.adapterId;
        target.header.id = paths[i].targetInfo.id;
        if (DisplayConfigGetDeviceInfo(&target.header) == ERROR_SUCCESS &&
            target.monitorFriendlyDeviceName[0] != 0) {
            return target.monitorFriendlyDeviceName;
        }
    }
    return {};
}

/// "DELL U2720Q (DISPLAY1)", or "DISPLAY1" when the monitor has no name of its own. The device part
/// tells two identical monitors apart.
std::string displayName(const DXGI_OUTPUT_DESC &description) {
    const std::wstring deviceName = gdiDeviceName(description);
    std::wstring_view shortName = deviceName;
    constexpr std::wstring_view kDevicePrefix = L"\\\\.\\";
    if (shortName.substr(0, kDevicePrefix.size()) == kDevicePrefix) {
        shortName.remove_prefix(kDevicePrefix.size());
    }
    std::string name = wideToUtf8(monitorFriendlyName(deviceName));
    if (name.empty()) {
        return wideToUtf8(shortName);
    }
    name += " (";
    name += wideToUtf8(shortName);
    name += ')';
    return name;
}

/// Size of the display in physical pixels, as the user sees it (a portrait display is taller than
/// wide). The current display mode is preferred to the desktop rectangle, which is expressed in
/// scaled units when the process is not DPI aware.
void displaySize(const DXGI_OUTPUT_DESC &description, int &width, int &height) {
    DEVMODEW mode{};
    mode.dmSize = sizeof(mode);
    if (EnumDisplaySettingsW(description.DeviceName, ENUM_CURRENT_SETTINGS, &mode) != FALSE &&
        mode.dmPelsWidth > 0 && mode.dmPelsHeight > 0) {
        width = static_cast<int>(mode.dmPelsWidth);
        height = static_cast<int>(mode.dmPelsHeight);
        return;
    }
    width = static_cast<int>(description.DesktopCoordinates.right - description.DesktopCoordinates.left);
    height = static_cast<int>(description.DesktopCoordinates.bottom - description.DesktopCoordinates.top);
}

/// Parses "display:<adapterIndex>:<outputIndex>".
bool parseDisplayId(std::string_view id, UINT &adapterIndex, UINT &outputIndex) {
    if (id.substr(0, kDisplayIdPrefix.size()) != kDisplayIdPrefix) {
        return false;
    }
    id.remove_prefix(kDisplayIdPrefix.size());
    const char *const end = id.data() + id.size();
    const auto adapter = std::from_chars(id.data(), end, adapterIndex);
    if (adapter.ec != std::errc{} || adapter.ptr == end || *adapter.ptr != ':') {
        return false;
    }
    const auto output = std::from_chars(adapter.ptr + 1, end, outputIndex);
    return output.ec == std::errc{} && output.ptr == end;
}

// ---------------------------------------------------------------------------------------------------
// Desktop duplication
// ---------------------------------------------------------------------------------------------------

/// DuplicateOutput() errors that mean "there is no desktop to duplicate right now" rather than "this
/// cannot work": the secure desktop is showing (UAC prompt, lock screen, Ctrl+Alt+Del), or the
/// remote session is disconnected. Those states end on their own, after an unbounded time.
bool isDesktopUnavailable(HRESULT result) noexcept {
    return result == E_ACCESSDENIED || result == DXGI_ERROR_SESSION_DISCONNECTED;
}

/// The duplication of one output, the device it lives on, and the last picture read back from it.
/// Lives on the stack of the capture thread.
class DesktopDuplicator {
public:
    enum class Acquired {
        Picture,   ///< The staging texture holds a new picture.
        Unchanged, ///< Something happened that does not change the delivered picture.
        Timeout,   ///< Nothing happened on the desktop.
        Lost,      ///< The duplication or the device is gone: close() and open() again.
    };

    DesktopDuplicator(std::wstring deviceName, bool captureCursor)
        : deviceName_(std::move(deviceName)), captureCursor_(captureCursor) {}

    [[nodiscard]] bool isOpen() const noexcept { return duplication_ != nullptr; }
    [[nodiscard]] bool hasPicture() const noexcept { return staging_.filled(); }

    /// Finds the display again and duplicates it. The device and the last picture are kept when the
    /// display is still on the same, healthy adapter, so that the picture can go on being delivered
    /// while the desktop is unavailable.
    [[nodiscard]] HRESULT open() {
        duplication_.Reset();

        std::vector<DisplayOutput> outputs = listOutputs();
        const auto target =
            std::find_if(outputs.begin(), outputs.end(), [this](const DisplayOutput &candidate) {
                return deviceName_ == gdiDeviceName(candidate.description);
            });
        if (target == outputs.end()) {
            return DXGI_ERROR_NOT_FOUND;
        }

        DXGI_ADAPTER_DESC1 adapterDescription{};
        HRESULT result = target->adapter->GetDesc1(&adapterDescription);
        if (FAILED(result)) {
            return result;
        }
        const bool reusable = device_ != nullptr && device_->GetDeviceRemovedReason() == S_OK &&
                              adapterLuid_.LowPart == adapterDescription.AdapterLuid.LowPart &&
                              adapterLuid_.HighPart == adapterDescription.AdapterLuid.HighPart;
        if (!reusable) {
            // The duplication only accepts a device created on the adapter that drives the output,
            // which matters on machines with several GPUs.
            releaseDevice();
            result = createD3D11Device(target->adapter.Get(), device_, context_);
            if (FAILED(result)) {
                releaseDevice();
                return result;
            }
            adapterLuid_ = adapterDescription.AdapterLuid;
        }

        ComPtr<IDXGIOutput1> output;
        result = target->output.As(&output);
        if (FAILED(result)) {
            return result;
        }
        result = output->DuplicateOutput(device_.Get(), &duplication_);
        if (FAILED(result)) {
            duplication_.Reset();
            return result;
        }

        DXGI_OUTDUPL_DESC description{};
        duplication_->GetDesc(&description);
        rotation_ = description.Rotation;
        // The picture kept from before belongs to a desktop that may have another size or
        // orientation: pointer positions no longer apply to it.
        imageCurrent_ = false;
        return S_OK;
    }

    /// Drops the duplication. The device and the last picture stay, see open().
    void close() noexcept { duplication_.Reset(); }

    /// Waits up to `timeoutMs` for the desktop to change and reads the new picture back.
    /// @pre isOpen()
    [[nodiscard]] Acquired acquire(UINT timeoutMs, TimePoint &acquiredAt) noexcept {
        DXGI_OUTDUPL_FRAME_INFO info{};
        ComPtr<IDXGIResource> resource;
        const HRESULT result = duplication_->AcquireNextFrame(timeoutMs, &info, &resource);
        acquiredAt = Clock::now();
        if (result == DXGI_ERROR_WAIT_TIMEOUT) {
            return Acquired::Timeout;
        }
        if (FAILED(result)) {
            // DXGI_ERROR_ACCESS_LOST (mode change, secure desktop, exclusive full screen), or a
            // removed device. Every case is handled the same way: start over.
            return Acquired::Lost;
        }

        // The frame is held from here to ReleaseFrame(). The desktop keeps accumulating updates
        // meanwhile, so the hold is kept as short as the copy.
        const bool pointerChanged = updatePointer(info);
        // A frame that only reports pointer movement (no present, nothing accumulated) comes
        // without a usable image: the first frame of a duplication is typically one of those, and
        // its surface is still blank. Only a presented frame is ever copied.
        const bool desktopChanged = info.LastPresentTime.QuadPart != 0 && info.AccumulatedFrames != 0;
        Acquired outcome = Acquired::Unchanged;
        if (desktopChanged) {
            outcome = copyToStaging(resource.Get()) ? Acquired::Picture : Acquired::Lost;
        } else if (pointerChanged && imageCurrent_) {
            // Same desktop, pointer elsewhere: the copy we have is redrawn in place.
            pointerDirty_ = true;
            outcome = Acquired::Picture;
        }
        resource.Reset();
        duplication_->ReleaseFrame();
        return outcome;
    }

    /// Maps the last picture and passes it to `consume` as a frame that is valid until `consume`
    /// returns.
    /// @pre hasPicture()
    /// @return false when the texture cannot be mapped, which means the device is lost.
    template <class Consumer>
    [[nodiscard]] bool readPicture(TimePoint captureTime, Consumer &&consume) noexcept {
        D3D11_MAPPED_SUBRESOURCE mapped{};
        // Blocks until the GPU has finished the copy. Write access is for the pointer.
        if (FAILED(context_->Map(staging_.get(), 0, D3D11_MAP_READ_WRITE, 0, &mapped))) {
            releaseDevice();
            return false;
        }
        if (pointerDirty_) {
            // Only when something changed: drawing again each time the same picture is delivered
            // would blend the pointer twice, and undo an inverting pointer.
            redrawPointer(mapped);
            pointerDirty_ = false;
        }
        VideoFrameView view = makeBgraView(mapped, staging_.width(), staging_.height(), captureTime);
        view.rotation = frameRotation();
        consume(view);
        context_->Unmap(staging_.get(), 0);
        return true;
    }

private:
    void releaseDevice() noexcept {
        duplication_.Reset();
        staging_.reset();
        context_.Reset();
        device_.Reset();
        imageCurrent_ = false;
        pointerDirty_ = false;
        patch_.valid = false;
    }

    bool copyToStaging(IDXGIResource *resource) noexcept {
        ComPtr<ID3D11Texture2D> texture;
        if (resource == nullptr || FAILED(resource->QueryInterface(IID_PPV_ARGS(&texture)))) {
            return false;
        }
        D3D11_TEXTURE2D_DESC description{};
        texture->GetDesc(&description);
        // Desktop duplication always produces 8-bit BGRA, including on HDR and wide-gamut displays,
        // where the compositor converts the image.
        if (description.Format != DXGI_FORMAT_B8G8R8A8_UNORM &&
            description.Format != DXGI_FORMAT_B8G8R8A8_UNORM_SRGB &&
            description.Format != DXGI_FORMAT_B8G8R8A8_TYPELESS) {
            return false;
        }
        if (FAILED(
                staging_.ensure(device_.Get(), description.Width, description.Height, description.Format))) {
            return false;
        }
        context_->CopyResource(staging_.get(), texture.Get());
        staging_.markFilled();
        stagedRotation_ = rotation_;
        imageCurrent_ = true;
        patch_.valid = false; // the copy overwrote the pointer drawn earlier: nothing to erase
        pointerDirty_ = captureCursor_;
        return true;
    }

    /// Tracks the pointer position and shape, which arrive as metadata next to the image because a
    /// hardware cursor is not part of it.
    /// @return true when what should be drawn changed.
    bool updatePointer(const DXGI_OUTDUPL_FRAME_INFO &info) noexcept {
        if (!captureCursor_) {
            return false;
        }
        bool changed = false;
        if (info.LastMouseUpdateTime.QuadPart != 0) {
            const bool visible = info.PointerPosition.Visible != FALSE;
            changed = visible != pointerVisible_ || info.PointerPosition.Position.x != pointerPosition_.x ||
                      info.PointerPosition.Position.y != pointerPosition_.y;
            pointerVisible_ = visible;
            pointerPosition_ = info.PointerPosition.Position;
        }
        if (info.PointerShapeBufferSize != 0) {
            changed = true;
            UINT required = 0;
            bool valid = false;
            try {
                shape_.resize(info.PointerShapeBufferSize);
                valid = SUCCEEDED(duplication_->GetFramePointerShape(
                            info.PointerShapeBufferSize, shape_.data(), &required, &shapeInfo_)) &&
                        isShapeConsistent();
            } catch (const std::bad_alloc &) {
                valid = false;
            }
            if (!valid) {
                shape_.clear(); // no pointer is better than garbage
            }
        }
        return changed;
    }

    /// Checks the shape description against the buffer, so that drawing needs no bounds check on the
    /// source side.
    [[nodiscard]] bool isShapeConsistent() const noexcept {
        if (shapeInfo_.Width == 0 || shapeInfo_.Height == 0 || shapeInfo_.Width > 4096 ||
            shapeInfo_.Height > 8192) {
            return false;
        }
        std::size_t rowBytes = 0;
        switch (shapeInfo_.Type) {
        case DXGI_OUTDUPL_POINTER_SHAPE_TYPE_MONOCHROME:
            if (shapeInfo_.Height % 2 != 0) {
                return false;
            }
            rowBytes = (static_cast<std::size_t>(shapeInfo_.Width) + 7) / 8;
            break;
        case DXGI_OUTDUPL_POINTER_SHAPE_TYPE_COLOR:
        case DXGI_OUTDUPL_POINTER_SHAPE_TYPE_MASKED_COLOR:
            rowBytes = static_cast<std::size_t>(shapeInfo_.Width) * 4;
            break;
        default:
            return false;
        }
        return shapeInfo_.Pitch >= rowBytes &&
               shape_.size() >= static_cast<std::size_t>(shapeInfo_.Pitch) * shapeInfo_.Height;
    }

    /// The surface is delivered in the native orientation of the display mode. On a rotated display
    /// the receiver has to turn it, exactly as it does for a phone camera.
    [[nodiscard]] VideoRotation frameRotation() const noexcept {
        switch (stagedRotation_) {
        case DXGI_MODE_ROTATION_ROTATE90:
            return VideoRotation::Cw90;
        case DXGI_MODE_ROTATION_ROTATE180:
            return VideoRotation::Cw180;
        case DXGI_MODE_ROTATION_ROTATE270:
            return VideoRotation::Cw270;
        default:
            return VideoRotation::None;
        }
    }

    /// Maps a position on the desktop of the output (as the user sees it) to the unrotated surface.
    /// @return false when the position is outside of the surface.
    [[nodiscard]] bool toSurface(int desktopX, int desktopY, int &surfaceX, int &surfaceY) const noexcept {
        const int width = static_cast<int>(staging_.width());
        const int height = static_cast<int>(staging_.height());
        switch (stagedRotation_) {
        case DXGI_MODE_ROTATION_ROTATE90:
            surfaceX = desktopY;
            surfaceY = height - 1 - desktopX;
            break;
        case DXGI_MODE_ROTATION_ROTATE180:
            surfaceX = width - 1 - desktopX;
            surfaceY = height - 1 - desktopY;
            break;
        case DXGI_MODE_ROTATION_ROTATE270:
            surfaceX = width - 1 - desktopY;
            surfaceY = desktopX;
            break;
        default:
            surfaceX = desktopX;
            surfaceY = desktopY;
            break;
        }
        return surfaceX >= 0 && surfaceX < width && surfaceY >= 0 && surfaceY < height;
    }

    /// Calls visit(x, y, pixel) for every pixel of a `width` x `height` pointer placed at `position`
    /// that falls inside the mapped picture; `pixel` points to its four bytes. A pointer is at most
    /// a few hundred pixels wide, so one pixel at a time is enough.
    template <class Visit>
    void forEachPointerPixel(const D3D11_MAPPED_SUBRESOURCE &mapped, POINT position, int width, int height,
                             Visit &&visit) const {
        auto *const pixels = static_cast<std::uint8_t *>(mapped.pData);
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                int surfaceX = 0;
                int surfaceY = 0;
                if (toSurface(position.x + x, position.y + y, surfaceX, surfaceY)) {
                    visit(x, y,
                          pixels + static_cast<std::size_t>(surfaceY) * mapped.RowPitch +
                              static_cast<std::size_t>(surfaceX) * 4);
                }
            }
        }
    }

    /// Brings the pointer drawn into the mapped picture up to date: erases it where it was, draws it
    /// where it is.
    ///
    /// The pixels under the pointer are saved before drawing. That is what allows a pointer that
    /// moves over an unchanged desktop to be handled on the mapped copy alone, instead of reading
    /// the whole desktop back from the GPU for every mouse report.
    void redrawPointer(const D3D11_MAPPED_SUBRESOURCE &mapped) {
        if (patch_.valid) {
            const int patchWidth = patch_.width;
            forEachPointerPixel(mapped, patch_.position, patch_.width, patch_.height,
                                [this, patchWidth](int x, int y, std::uint8_t *pixel) {
                                    std::memcpy(pixel, patch_.pixels.data() + patchOffset(x, y, patchWidth),
                                                4);
                                });
            patch_.valid = false;
        }
        if (!pointerVisible_ || shape_.empty()) {
            return;
        }

        const int width = static_cast<int>(shapeInfo_.Width);
        // A monochrome shape stacks two masks: AND on top, XOR below.
        const int height = static_cast<int>(shapeInfo_.Type == DXGI_OUTDUPL_POINTER_SHAPE_TYPE_MONOCHROME
                                                ? shapeInfo_.Height / 2
                                                : shapeInfo_.Height);
        try {
            patch_.pixels.resize(patchOffset(0, height, width));
        } catch (const std::bad_alloc &) {
            return; // a pointer that could not be erased afterwards is not drawn at all
        }
        // PointerPosition is the top-left corner of the shape, the hot spot is already applied.
        patch_.position = pointerPosition_;
        patch_.width = width;
        patch_.height = height;
        patch_.valid = true;
        forEachPointerPixel(mapped, pointerPosition_, width, height,
                            [this, width, height](int x, int y, std::uint8_t *pixel) {
                                std::memcpy(patch_.pixels.data() + patchOffset(x, y, width), pixel, 4);
                                blendPointerPixel(x, y, height, pixel);
                            });
    }

    [[nodiscard]] static std::size_t patchOffset(int x, int y, int width) noexcept {
        return (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)) *
               4;
    }

    /// Combines pixel (x, y) of the shape with one pixel of the picture (bytes B, G, R, A). The three
    /// shape kinds of the duplication API are handled. `height` is the height of the visible shape.
    void blendPointerPixel(int x, int y, int height, std::uint8_t *target) const noexcept {
        const std::size_t pitch = shapeInfo_.Pitch;
        const std::uint8_t *const row = shape_.data() + static_cast<std::size_t>(y) * pitch;
        switch (shapeInfo_.Type) {
        case DXGI_OUTDUPL_POINTER_SHAPE_TYPE_MONOCHROME: {
            const std::uint8_t bit = static_cast<std::uint8_t>(0x80U >> (x % 8));
            const bool andBit = (row[x / 8] & bit) != 0;
            const bool xorBit =
                (row[static_cast<std::size_t>(height) * pitch + static_cast<std::size_t>(x / 8)] & bit) != 0;
            if (!andBit) { // opaque: black or white
                target[0] = target[1] = target[2] = xorBit ? 0xFF : 0x00;
            } else if (xorBit) { // inverts the screen; AND without XOR is transparent
                target[0] = static_cast<std::uint8_t>(~target[0]);
                target[1] = static_cast<std::uint8_t>(~target[1]);
                target[2] = static_cast<std::uint8_t>(~target[2]);
            }
            break;
        }
        case DXGI_OUTDUPL_POINTER_SHAPE_TYPE_COLOR: {
            const std::uint8_t *const source = row + static_cast<std::size_t>(x) * 4; // B, G, R, A
            const unsigned alpha = source[3];
            for (int channel = 0; channel < 3; ++channel) {
                target[channel] = static_cast<std::uint8_t>(
                    (source[channel] * alpha + target[channel] * (255U - alpha) + 127U) / 255U);
            }
            break;
        }
        case DXGI_OUTDUPL_POINTER_SHAPE_TYPE_MASKED_COLOR: {
            // The fourth byte is a mask, not an opacity: 0 replaces the screen, 0xFF XORs with it.
            const std::uint8_t *const source = row + static_cast<std::size_t>(x) * 4;
            if (source[3] == 0) {
                target[0] = source[0];
                target[1] = source[1];
                target[2] = source[2];
            } else {
                target[0] = static_cast<std::uint8_t>(target[0] ^ source[0]);
                target[1] = static_cast<std::uint8_t>(target[1] ^ source[1]);
                target[2] = static_cast<std::uint8_t>(target[2] ^ source[2]);
            }
            break;
        }
        default:
            break;
        }
    }

    const std::wstring deviceName_;
    const bool captureCursor_;

    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> context_;
    LUID adapterLuid_{};
    ComPtr<IDXGIOutputDuplication> duplication_;
    DXGI_MODE_ROTATION rotation_{DXGI_MODE_ROTATION_IDENTITY}; // of the open duplication

    StagingTexture staging_;
    DXGI_MODE_ROTATION stagedRotation_{DXGI_MODE_ROTATION_IDENTITY}; // of the picture in staging_
    bool imageCurrent_{false}; // staging_ holds an image of the open duplication, not of a previous one

    // The pointer state outlives a re-created duplication: the shape is only sent when it changes.
    bool pointerVisible_{false};
    POINT pointerPosition_{};
    DXGI_OUTDUPL_POINTER_SHAPE_INFO shapeInfo_{};
    std::vector<std::uint8_t> shape_;
    bool pointerDirty_{false}; // the pointer drawn into staging_ is not the current one

    /// What the pointer drawn into staging_ covers, so that it can be erased.
    struct PointerPatch {
        bool valid{false};
        POINT position{};
        int width{0};
        int height{0};
        std::vector<std::uint8_t> pixels; // width * height saved pixels, 4 bytes each
    } patch_;
};

// ---------------------------------------------------------------------------------------------------
// The source
// ---------------------------------------------------------------------------------------------------

class DxgiScreenSource final : public ThreadedCaptureSource {
public:
    DxgiScreenSource(std::wstring deviceName, std::string name, bool captureCursor)
        : deviceName_(std::move(deviceName)), name_(std::move(name)), captureCursor_(captureCursor) {}
    ~DxgiScreenSource() override { stop(); }

    [[nodiscard]] CaptureKind kind() const noexcept override { return CaptureKind::Screen; }

    [[nodiscard]] std::string name() const override {
        try {
            return name_;
        } catch (...) {
            return {};
        }
    }

protected:
    [[nodiscard]] RtcError run(const VideoCaptureFormat &format) override {
        // Neither DXGI nor Direct3D 11 needs COM to be initialised on the thread.
        DesktopDuplicator duplicator(deviceName_, captureCursor_);
        const HRESULT opened = duplicator.open();
        if (FAILED(opened)) {
            if (opened == E_OUTOFMEMORY) {
                return RtcError::OutOfMemory;
            }
            // DXGI_ERROR_UNSUPPORTED: no duplication in this kind of session, or for this output.
            return opened == DXGI_ERROR_UNSUPPORTED ? RtcError::NotSupported : RtcError::CaptureFailure;
        }
        notifyStarted();

        FramePacer pacer(format.framesPerSecond);
        const DeadlineTimer timer;
        TimePoint lastDelivery = Clock::now();

        // Delivers the staged picture, new or repeated. False means the device is lost.
        const auto deliverPicture = [&](TimePoint captureTime) {
            lastDelivery = captureTime;
            return duplicator.readPicture(captureTime,
                                          [this](const VideoFrameView &frame) { deliver(frame); });
        };
        // An unchanged desktop produces no frame at all: repeat the last one at a low rate.
        const auto repeatIfIdle = [&](TimePoint now) {
            if (duplicator.hasPicture() && now - lastDelivery >= kIdleRepeatInterval) {
                (void)deliverPicture(now); // a lost device shows up at the next open()
            }
        };

        // Recovery bookkeeping. `failingSince` starts the clock of kRecoveryTimeout; it restarts
        // for as long as the desktop is merely unavailable, because a lock screen or a UAC prompt
        // can stay up for any length of time and capture must resume when it goes away.
        bool recovering = false;
        TimePoint failingSince{};
        const auto giveUpAfter = [&](TimePoint now, bool desktopUnavailable) {
            if (!recovering || desktopUnavailable) {
                recovering = true;
                failingSince = now;
                return false;
            }
            return now - failingSince >= kRecoveryTimeout;
        };

        while (!stopRequested()) {
            if (!duplicator.isOpen()) {
                const HRESULT reopened = duplicator.open();
                if (FAILED(reopened)) {
                    const TimePoint now = Clock::now();
                    if (giveUpAfter(now, isDesktopUnavailable(reopened))) {
                        return RtcError::CaptureFailure;
                    }
                    repeatIfIdle(now);
                    const Wake wake = timer.wait(stopEvent(), nullptr, kRecoveryRetryInterval);
                    if (wake == Wake::Failed) {
                        return RtcError::InternalError;
                    }
                    continue; // Wake::Stop ends the loop through its condition
                }
            }

            // Pacing happens before the acquisition, while no frame is held: the system merges the
            // updates that occur meanwhile, and the next acquisition returns the latest image.
            const TimePoint beforeAcquire = Clock::now();
            if (!pacer.isDue(beforeAcquire)) {
                const Wake wake = timer.wait(stopEvent(), nullptr, pacer.untilDue(beforeAcquire));
                if (wake == Wake::Stop) {
                    break;
                }
                if (wake == Wake::Failed) {
                    return RtcError::InternalError;
                }
            }

            TimePoint acquiredAt{};
            DesktopDuplicator::Acquired acquired = duplicator.acquire(kAcquireTimeoutMs, acquiredAt);
            if (acquired == DesktopDuplicator::Acquired::Picture) {
                pacer.advance(acquiredAt);
                if (!deliverPicture(acquiredAt)) {
                    acquired = DesktopDuplicator::Acquired::Lost;
                }
            }
            switch (acquired) {
            case DesktopDuplicator::Acquired::Picture:
                recovering = false;
                break;
            case DesktopDuplicator::Acquired::Unchanged:
                // Paced like a picture: a moving mouse reports hundreds of updates per second.
                pacer.advance(acquiredAt);
                recovering = false;
                repeatIfIdle(acquiredAt);
                break;
            case DesktopDuplicator::Acquired::Timeout:
                recovering = false;
                repeatIfIdle(acquiredAt);
                break;
            case DesktopDuplicator::Acquired::Lost: {
                duplicator.close();
                // The first loss is retried at once, which makes a mode change nearly seamless. A
                // duplication that opens but keeps failing is retried at the recovery rate and
                // counts towards the timeout like one that does not open.
                const bool retryNow = !recovering;
                if (giveUpAfter(acquiredAt, false)) {
                    return RtcError::CaptureFailure;
                }
                if (!retryNow && timer.wait(stopEvent(), nullptr, kRecoveryRetryInterval) == Wake::Failed) {
                    return RtcError::InternalError;
                }
                break;
            }
            }
        }
        return RtcError::None;
    }

private:
    const std::wstring deviceName_;
    const std::string name_;
    const bool captureCursor_;
};

} // namespace

// ---------------------------------------------------------------------------------------------------
// Entry points
// ---------------------------------------------------------------------------------------------------

void enumerateDisplays(std::vector<CaptureDeviceInfo> &devices) {
    for (const DisplayOutput &output : listOutputs()) {
        CaptureDeviceInfo info;
        info.id = std::string(kDisplayIdPrefix);
        info.id += std::to_string(output.adapterIndex);
        info.id += ':';
        info.id += std::to_string(output.outputIndex);
        info.name = displayName(output.description);
        info.kind = CaptureKind::Screen;
        info.isDefault = output.primary;
        displaySize(output.description, info.width, info.height);
        devices.push_back(std::move(info));
    }
}

Result<std::shared_ptr<IVideoCaptureSource>> createDxgiScreenSource(const ScreenCaptureOptions &options) {
    const std::vector<DisplayOutput> outputs = listOutputs();
    const DisplayOutput *target = nullptr;
    if (options.id.empty()) {
        if (outputs.empty()) {
            return RtcError::NotSupported; // a session without a display: nothing to capture
        }
        target = &outputs.front();
        for (const DisplayOutput &output : outputs) {
            if (output.primary) {
                target = &output;
                break;
            }
        }
    } else {
        UINT adapterIndex = 0;
        UINT outputIndex = 0;
        if (!parseDisplayId(options.id, adapterIndex, outputIndex)) {
            return RtcError::InvalidArgument;
        }
        for (const DisplayOutput &output : outputs) {
            if (output.adapterIndex == adapterIndex && output.outputIndex == outputIndex) {
                target = &output;
                break;
            }
        }
        if (target == nullptr) {
            return RtcError::InvalidArgument;
        }
    }
    std::shared_ptr<IVideoCaptureSource> source = std::make_shared<DxgiScreenSource>(
        gdiDeviceName(target->description), displayName(target->description), options.captureCursor);
    return source;
}

} // namespace cyrtc::detail::win
