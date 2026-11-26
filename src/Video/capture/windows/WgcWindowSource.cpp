/// @file WgcWindowSource.cpp
/// Per-window capture with Windows Graphics Capture (Windows.Graphics.Capture, through C++/WinRT).
///
/// The system renders the window into the textures of a frame pool. Frames are taken out of the
/// pool on the capture thread, copied to a staging texture and delivered as BGRA.
///
/// C++/WinRT reports every failure by throwing winrt::hresult_error: each function that touches a
/// WinRT object is either called under a try block of this file or catches for itself.

#include "WgcWindowSource.hpp"

#include "D3D11Helpers.hpp"
#include "WindowsCaptureCommon.hpp"

// <unknwn.h> has to come before any C++/WinRT header: that is what lets winrt::com_ptr and as<>()
// work with classic COM interfaces.
#include <unknwn.h>

#include <d3d11.h>
#include <dwmapi.h>
#include <dxgi.h>
#include <inspectable.h>
#include <sdkddkver.h>
#include <wrl/client.h>

#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Metadata.h>
#include <winrt/Windows.Graphics.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>

#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <iterator>
#include <memory>
#include <new>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace cyrtc::detail::win {
namespace {

using Microsoft::WRL::ComPtr;
using winrt::Windows::Foundation::Metadata::ApiInformation;
using winrt::Windows::Graphics::SizeInt32;
using winrt::Windows::Graphics::Capture::Direct3D11CaptureFrame;
using winrt::Windows::Graphics::Capture::Direct3D11CaptureFramePool;
using winrt::Windows::Graphics::Capture::GraphicsCaptureItem;
using winrt::Windows::Graphics::Capture::GraphicsCaptureSession;
using winrt::Windows::Graphics::DirectX::DirectXPixelFormat;
using winrt::Windows::Graphics::DirectX::Direct3D11::IDirect3DDevice;

constexpr std::string_view kWindowIdPrefix = "window:";

constexpr wchar_t kSessionClassName[] = L"Windows.Graphics.Capture.GraphicsCaptureSession";

/// One frame being read plus one the system renders into. A frame that waits for its delivery slot
/// keeps a buffer, so two is the minimum that lets a newer frame replace it.
constexpr std::int32_t kFramePoolBuffers = 2;

/// COM apartment of a thread that uses C++/WinRT.
///
/// C++/WinRT caches activation factories for the whole process. A cached factory that outlives the
/// last apartment of the process points into a module COM has unloaded, and the next capture would
/// call into it: the cache is emptied before the apartment is left. Emptying it while another source
/// is running is harmless, that source simply fetches its factories again.
class WinrtApartment {
public:
    WinrtApartment() noexcept = default;
    ~WinrtApartment() { winrt::clear_factory_cache(); } // runs before ~ComApartment()

    WinrtApartment(const WinrtApartment &) = delete;
    WinrtApartment &operator=(const WinrtApartment &) = delete;

    [[nodiscard]] bool usable() const noexcept { return com_.usable(); }

private:
    ComApartment com_;
};

// ---------------------------------------------------------------------------------------------------
// Window enumeration
// ---------------------------------------------------------------------------------------------------

/// Title of a window, without sending it a message: GetWindowText() would block on a window whose
/// thread is hung, InternalGetWindowText() reads the copy the window manager keeps.
std::wstring windowTitle(HWND window) {
    wchar_t buffer[512];
    const int length = InternalGetWindowText(window, buffer, static_cast<int>(std::size(buffer)));
    return length > 0 ? std::wstring(buffer, static_cast<std::size_t>(length)) : std::wstring();
}

/// The filter of a window picker: what the user would call an application window.
bool isCapturableWindow(HWND window) noexcept {
    if (window == GetShellWindow() || IsWindowVisible(window) == FALSE ||
        GetAncestor(window, GA_ROOT) != window) {
        return false;
    }
    if ((GetWindowLongPtrW(window, GWL_STYLE) & WS_DISABLED) != 0 ||
        (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) != 0) {
        return false;
    }
    // A cloaked window is "visible" but not shown: a window on another virtual desktop, or the
    // frame of a suspended store application.
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) {
        return false;
    }
    wchar_t firstCharacters[2];
    return InternalGetWindowText(window, firstCharacters, 2) > 0;
}

std::string makeWindowId(HWND window) {
    char digits[2 * sizeof(std::uintptr_t)];
    const auto end =
        std::to_chars(digits, digits + sizeof(digits), reinterpret_cast<std::uintptr_t>(window), 16).ptr;
    std::string id(kWindowIdPrefix);
    id.append(digits, end);
    return id;
}

/// Parses "window:<hex>". Null when the text is not an identifier.
HWND parseWindowId(std::string_view id) noexcept {
    if (id.substr(0, kWindowIdPrefix.size()) != kWindowIdPrefix) {
        return nullptr;
    }
    id.remove_prefix(kWindowIdPrefix.size());
    std::uintptr_t value = 0;
    const char *const end = id.data() + id.size();
    const auto parsed = std::from_chars(id.data(), end, value, 16);
    if (parsed.ec != std::errc{} || parsed.ptr != end) {
        return nullptr;
    }
    return reinterpret_cast<HWND>(value);
}

struct WindowEnumeration {
    std::vector<CaptureDeviceInfo> *devices{nullptr};
    bool outOfMemory{false};
};

BOOL CALLBACK collectWindow(HWND window, LPARAM parameter) noexcept {
    auto *const enumeration = reinterpret_cast<WindowEnumeration *>(parameter);
    if (!isCapturableWindow(window)) {
        return TRUE;
    }
    // No exception may unwind through EnumWindows().
    try {
        CaptureDeviceInfo info;
        info.id = makeWindowId(window);
        info.name = wideToUtf8(windowTitle(window));
        info.kind = CaptureKind::Window;
        // A minimised window has no meaningful rectangle: its size stays unknown.
        RECT bounds{};
        if (IsIconic(window) == FALSE &&
            (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &bounds, sizeof(bounds))) ||
             GetWindowRect(window, &bounds) != FALSE)) {
            info.width = std::max(0, static_cast<int>(bounds.right - bounds.left));
            info.height = std::max(0, static_cast<int>(bounds.bottom - bounds.top));
        }
        enumeration->devices->push_back(std::move(info));
    } catch (...) {
        enumeration->outOfMemory = true;
        return FALSE;
    }
    return TRUE;
}

// ---------------------------------------------------------------------------------------------------
// Capture
// ---------------------------------------------------------------------------------------------------

/// What the WinRT event handlers share with the capture thread. The handlers run on threads of the
/// system thread pool and may still be running when the capture thread has moved on, so they own
/// this block through a shared_ptr and do nothing but raise flags.
struct CaptureSignals {
    Event frameArrived{false}; // auto-reset
    std::atomic<bool> itemClosed{false};
};

/// Maps a C++/WinRT failure to the error domain of the library.
RtcError toRtcError(const winrt::hresult_error &error) noexcept {
    const HRESULT code = error.code();
    if (code == REGDB_E_CLASSNOTREG || code == E_NOINTERFACE || code == E_NOTIMPL) {
        return RtcError::NotSupported; // a system older than the API
    }
    return RtcError::CaptureFailure;
}

/// A frame pool cannot have an empty size, which is what a minimised window reports.
SizeInt32 atLeastOnePixel(SizeInt32 size) noexcept {
    return SizeInt32{std::max(size.Width, 1), std::max(size.Height, 1)};
}

/// Reads frames of the pool back to system memory. Lives on the stack of the capture thread.
class FrameReader {
public:
    FrameReader(ComPtr<ID3D11Device> device, ComPtr<ID3D11DeviceContext> context)
        : device_(std::move(device)), context_(std::move(context)) {}

    [[nodiscard]] bool hasPicture() const noexcept { return staging_.filled(); }

    /// Copies the content of `frame` to the staging texture.
    /// @return false when the device is lost. Throws winrt::hresult_error.
    [[nodiscard]] bool load(const Direct3D11CaptureFrame &frame) {
        const auto access =
            frame.Surface().as<::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
        ComPtr<ID3D11Texture2D> texture;
        winrt::check_hresult(access->GetInterface(IID_PPV_ARGS(&texture)));
        D3D11_TEXTURE2D_DESC description{};
        texture->GetDesc(&description);

        // While the window is being resized, the texture still has the size of the pool and the
        // content has the new size of the window: only the part both cover is meaningful.
        const SizeInt32 content = frame.ContentSize();
        const UINT width =
            static_cast<UINT>(std::clamp(content.Width, 1, static_cast<int>(description.Width)));
        const UINT height =
            static_cast<UINT>(std::clamp(content.Height, 1, static_cast<int>(description.Height)));
        if (FAILED(staging_.ensure(device_.Get(), width, height, description.Format))) {
            return false;
        }
        const D3D11_BOX region{0, 0, 0, width, height, 1};
        context_->CopySubresourceRegion(staging_.get(), 0, 0, 0, 0, texture.Get(), 0, &region);
        staging_.markFilled();
        return true;
    }

    /// Maps the last picture and passes it to `consume` as a frame that is valid until `consume`
    /// returns.
    /// @pre hasPicture()
    /// @return false when the device is lost.
    template <class Consumer>
    [[nodiscard]] bool readPicture(TimePoint captureTime, Consumer &&consume) noexcept {
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(context_->Map(staging_.get(), 0, D3D11_MAP_READ, 0, &mapped))) {
            return false;
        }
        consume(makeBgraView(mapped, staging_.width(), staging_.height(), captureTime));
        context_->Unmap(staging_.get(), 0);
        return true;
    }

private:
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> context_;
    StagingTexture staging_;
};

/// Applies the options of a session that newer systems added. Each one is probed first: calling a
/// property the running system does not have fails with E_NOINTERFACE.
void configureSession(const GraphicsCaptureSession &session, bool captureCursor) {
    // Windows 10 version 2004. Before that the pointer is always part of the frames.
    if (ApiInformation::IsPropertyPresent(kSessionClassName, L"IsCursorCaptureEnabled")) {
        session.IsCursorCaptureEnabled(captureCursor);
    }

#if defined(NTDDI_WIN10_CO) && (WDK_NTDDI_VERSION >= NTDDI_WIN10_CO)
    // Windows 11: the coloured border the system draws around a captured window can be turned off.
    // (Only compiled with an SDK that knows the property; Windows 10 always draws the border.)
    if (ApiInformation::IsPropertyPresent(kSessionClassName, L"IsBorderRequired")) {
        try {
            using winrt::Windows::Graphics::Capture::GraphicsCaptureAccess;
            using winrt::Windows::Graphics::Capture::GraphicsCaptureAccessKind;
            // The request must precede the property. A desktop application is answered without
            // any prompt; the wait is bounded all the same, because capture matters more than the
            // border.
            const auto request =
                GraphicsCaptureAccess::RequestAccessAsync(GraphicsCaptureAccessKind::Borderless);
            (void)request.wait_for(std::chrono::seconds(2));
            session.IsBorderRequired(false);
        } catch (const winrt::hresult_error &) {
            // Refused by the user or by policy: the border stays, capture goes on.
        }
    }
#endif
}

class WgcWindowSource final : public ThreadedCaptureSource {
public:
    WgcWindowSource(HWND window, std::string name, bool captureCursor)
        : window_(window), name_(std::move(name)), captureCursor_(captureCursor) {}
    ~WgcWindowSource() override { stop(); }

    [[nodiscard]] CaptureKind kind() const noexcept override { return CaptureKind::Window; }

    [[nodiscard]] std::string name() const override {
        try {
            return name_;
        } catch (...) {
            return {};
        }
    }

protected:
    [[nodiscard]] RtcError run(const VideoCaptureFormat &format) override {
        // Declared outside of the try block: the exception object refers to COM error information
        // and has to be destroyed while the thread is still in its apartment.
        const WinrtApartment apartment;
        if (!apartment.usable()) {
            return RtcError::InternalError;
        }
        try {
            return capture(format);
        } catch (const winrt::hresult_error &error) {
            return toRtcError(error);
        }
    }

private:
    /// Throws winrt::hresult_error.
    [[nodiscard]] RtcError capture(const VideoCaptureFormat &format) {
        if (!GraphicsCaptureSession::IsSupported()) {
            return RtcError::NotSupported;
        }

        // The pool renders with a device of ours. Any adapter will do: the system copies across
        // adapters when the window is composed on another one.
        ComPtr<ID3D11Device> device;
        ComPtr<ID3D11DeviceContext> context;
        if (FAILED(createD3D11Device(nullptr, device, context))) {
            return RtcError::CaptureFailure;
        }
        ComPtr<IDXGIDevice> dxgiDevice;
        winrt::check_hresult(device.As(&dxgiDevice));
        winrt::com_ptr<::IInspectable> inspectableDevice;
        winrt::check_hresult(CreateDirect3D11DeviceFromDXGIDevice(dxgiDevice.Get(), inspectableDevice.put()));
        const IDirect3DDevice winrtDevice = inspectableDevice.as<IDirect3DDevice>();

        // A capture item for a window handle only exists through this interop interface; the WinRT
        // way is a system picker.
        const auto interop =
            winrt::get_activation_factory<GraphicsCaptureItem, ::IGraphicsCaptureItemInterop>();
        GraphicsCaptureItem item{nullptr};
        winrt::check_hresult(
            interop->CreateForWindow(window_, winrt::guid_of<GraphicsCaptureItem>(), winrt::put_abi(item)));

        SizeInt32 poolSize = atLeastOnePixel(item.Size());
        // "Free threaded": FrameArrived is raised on a pool thread instead of requiring a
        // DispatcherQueue (a message loop) on this one.
        const Direct3D11CaptureFramePool pool = Direct3D11CaptureFramePool::CreateFreeThreaded(
            winrtDevice, DirectXPixelFormat::B8G8R8A8UIntNormalized, kFramePoolBuffers, poolSize);
        const GraphicsCaptureSession session = pool.CreateCaptureSession(item);

        // Closes the capture however this function is left. Declared before the event registrations
        // so that the handlers are revoked first.
        struct CaptureCloser {
            const GraphicsCaptureSession &session;
            const Direct3D11CaptureFramePool &pool;
            ~CaptureCloser() {
                try {
                    session.Close();
                    pool.Close();
                } catch (...) {
                }
            }
        } const closer{session, pool};

        configureSession(session, captureCursor_);

        const auto signals = std::make_shared<CaptureSignals>();
        if (!signals->frameArrived.valid()) {
            return RtcError::InternalError;
        }
        const auto frameArrived = pool.FrameArrived(
            winrt::auto_revoke, [signals](const Direct3D11CaptureFramePool &,
                                          const winrt::Windows::Foundation::IInspectable &) noexcept {
                signals->frameArrived.set();
            });
        const auto itemClosed = item.Closed(
            winrt::auto_revoke, [signals](const GraphicsCaptureItem &,
                                          const winrt::Windows::Foundation::IInspectable &) noexcept {
                signals->itemClosed.store(true);
                signals->frameArrived.set(); // wakes the capture thread
            });

        session.StartCapture();
        notifyStarted();

        FrameReader reader(device, context);
        FramePacer pacer(format.framesPerSecond);
        const DeadlineTimer timer;
        TimePoint nextRepeat = Clock::now() + kIdleRepeatInterval;
        const auto deliverPicture = [&](TimePoint captureTime) {
            nextRepeat = captureTime + kIdleRepeatInterval;
            return reader.readPicture(captureTime, [this](const VideoFrameView &frame) { deliver(frame); });
        };

        // The most recent frame, waiting for its delivery slot. Frames are taken out of the pool
        // as soon as they arrive rather than when the slot comes: a full pool makes the system
        // drop the *new* frames, and the slot would then deliver a stale one.
        Direct3D11CaptureFrame pending{nullptr};
        TimePoint pendingTime{};

        for (;;) {
            const TimePoint beforeWait = Clock::now();
            const Clock::duration delay = pending ? pacer.untilDue(beforeWait) : nextRepeat - beforeWait;
            const Wake wake = timer.wait(stopEvent(), signals->frameArrived.handle(), delay);
            if (wake == Wake::Stop) {
                break;
            }
            if (wake == Wake::Failed) {
                return RtcError::InternalError;
            }
            // IsWindow() backs the Closed event up: it costs nothing and does not depend on the
            // event being delivered.
            if (signals->itemClosed.load() || IsWindow(window_) == FALSE) {
                return RtcError::CaptureFailure;
            }

            while (Direct3D11CaptureFrame frame = pool.TryGetNextFrame()) {
                if (pending) {
                    pending.Close(); // gives the buffer back to the pool right away
                }
                pending = std::move(frame);
                pendingTime = Clock::now();
            }

            const TimePoint now = Clock::now();
            if (pending) {
                if (!pacer.isDue(now)) {
                    continue;
                }
                const SizeInt32 contentSize = atLeastOnePixel(pending.ContentSize());
                const bool loaded = reader.load(pending);
                pending.Close();
                pending = nullptr;
                pacer.advance(now);
                if (!loaded || !deliverPicture(pendingTime)) {
                    return RtcError::CaptureFailure; // the Direct3D device is lost
                }
                if (contentSize != poolSize) {
                    // The window was resized: the following frames need textures of the new size.
                    poolSize = contentSize;
                    pool.Recreate(winrtDevice, DirectXPixelFormat::B8G8R8A8UIntNormalized, kFramePoolBuffers,
                                  poolSize);
                }
            } else if (now >= nextRepeat) {
                // No frame arrives while the window does not change or is minimised: repeat the
                // last picture at a low rate.
                nextRepeat = now + kIdleRepeatInterval;
                if (reader.hasPicture() && !deliverPicture(now)) {
                    return RtcError::CaptureFailure;
                }
            }
        }
        return RtcError::None;
    }

    const HWND window_;
    const std::string name_;
    const bool captureCursor_;
};

} // namespace

// ---------------------------------------------------------------------------------------------------
// Entry points
// ---------------------------------------------------------------------------------------------------

bool isWindowCaptureSupported() noexcept {
    // The answer cannot change while the process runs. -1: not asked yet.
    static std::atomic<int> cached{-1};
    const int known = cached.load();
    if (known >= 0) {
        return known != 0;
    }

    bool supported = false;
    {
        const WinrtApartment apartment;
        if (apartment.usable()) {
            try {
                // Contract 8 is Windows 10 version 1903, the first with CreateForWindow().
                supported =
                    ApiInformation::IsApiContractPresent(L"Windows.Foundation.UniversalApiContract", 8) &&
                    GraphicsCaptureSession::IsSupported();
            } catch (...) {
                supported = false;
            }
        }
    }
    cached.store(supported ? 1 : 0);
    return supported;
}

void enumerateWindows(std::vector<CaptureDeviceInfo> &devices) {
    std::vector<CaptureDeviceInfo> found;
    WindowEnumeration enumeration{&found, false};
    EnumWindows(&collectWindow, reinterpret_cast<LPARAM>(&enumeration));
    if (enumeration.outOfMemory) {
        throw std::bad_alloc();
    }
    devices.insert(devices.end(), std::make_move_iterator(found.begin()),
                   std::make_move_iterator(found.end()));
}

Result<std::shared_ptr<IVideoCaptureSource>> createWgcWindowSource(const ScreenCaptureOptions &options) {
    if (!isWindowCaptureSupported()) {
        return RtcError::NotSupported;
    }
    const HWND window = parseWindowId(options.id);
    if (window == nullptr || IsWindow(window) == FALSE) {
        return RtcError::InvalidArgument;
    }
    std::shared_ptr<IVideoCaptureSource> source =
        std::make_shared<WgcWindowSource>(window, wideToUtf8(windowTitle(window)), options.captureCursor);
    return source;
}

} // namespace cyrtc::detail::win
