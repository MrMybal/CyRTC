/// @file MediaFoundationCamera.cpp
/// Webcam capture with Media Foundation: device enumeration (MFEnumDeviceSources) and a source
/// reader (IMFSourceReader) read synchronously on the capture thread.
///
/// Frames are delivered as NV12 or YUY2, straight from the buffer of the sample. A camera that only
/// produces something else (MJPG, RGB, H.264) goes through the decoder and the video processor the
/// source reader inserts on request.

#include "MediaFoundationCamera.hpp"

#include "WindowsCaptureCommon.hpp"

#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfobjects.h>
#include <mfreadwrite.h>
#include <wrl/client.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <new>
#include <string>
#include <utility>
#include <vector>

namespace cyrtc::detail::win {
namespace {

using Microsoft::WRL::ComPtr;

constexpr DWORD kVideoStream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
constexpr DWORD kAllStreams = static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS);

/// Size of a locked buffer that the API does not tell.
constexpr std::size_t kUnknownSize = std::numeric_limits<std::size_t>::max();

/// COM and Media Foundation for the lifetime of the object. MFStartup() is reference counted for
/// the process, so each thread that uses Media Foundation balances its own call and two sources, or
/// a source and the host application, do not disturb each other.
class MediaFoundationScope {
public:
    MediaFoundationScope() noexcept
        : startup_(com_.usable() ? MFStartup(MF_VERSION, MFSTARTUP_LITE) : E_FAIL) {}
    ~MediaFoundationScope() {
        if (SUCCEEDED(startup_)) {
            MFShutdown(); // before ~ComApartment()
        }
    }

    MediaFoundationScope(const MediaFoundationScope &) = delete;
    MediaFoundationScope &operator=(const MediaFoundationScope &) = delete;

    [[nodiscard]] bool usable() const noexcept { return SUCCEEDED(startup_); }

private:
    ComApartment com_;
    HRESULT startup_;
};

// ---------------------------------------------------------------------------------------------------
// Device enumeration
// ---------------------------------------------------------------------------------------------------

struct CameraDevice {
    std::wstring symbolicLink;
    std::wstring friendlyName;
};

std::wstring stringAttribute(IMFActivate *activate, REFGUID key) {
    struct TaskMemoryDeleter {
        void operator()(wchar_t *text) const noexcept { CoTaskMemFree(text); }
    };
    wchar_t *raw = nullptr;
    UINT32 length = 0;
    if (FAILED(activate->GetAllocatedString(key, &raw, &length)) || raw == nullptr) {
        return {};
    }
    const std::unique_ptr<wchar_t, TaskMemoryDeleter> text(raw);
    return std::wstring(text.get(), length);
}

/// The video capture devices of the system. Requires a MediaFoundationScope.
std::vector<CameraDevice> listCameras() {
    std::vector<CameraDevice> cameras;
    ComPtr<IMFAttributes> attributes;
    if (FAILED(MFCreateAttributes(&attributes, 1)) ||
        FAILED(attributes->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
                                   MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID))) {
        return cameras;
    }

    // The array and every activation object in it belong to the caller.
    struct ActivateArray {
        IMFActivate **items{nullptr};
        UINT32 count{0};
        ~ActivateArray() {
            for (UINT32 i = 0; i < count; ++i) {
                if (items[i] != nullptr) {
                    items[i]->Release();
                }
            }
            CoTaskMemFree(items);
        }
    } activates;
    if (FAILED(MFEnumDeviceSources(attributes.Get(), &activates.items, &activates.count)) ||
        activates.items == nullptr) {
        return cameras;
    }

    for (UINT32 i = 0; i < activates.count; ++i) {
        CameraDevice camera;
        camera.symbolicLink =
            stringAttribute(activates.items[i], MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK);
        camera.friendlyName = stringAttribute(activates.items[i], MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME);
        if (!camera.symbolicLink.empty()) {
            cameras.push_back(std::move(camera));
        }
    }
    return cameras;
}

/// Symbolic links are device paths: the system treats them without regard to case.
bool sameSymbolicLink(const std::wstring &left, const std::wstring &right) noexcept {
    return CompareStringOrdinal(left.c_str(), static_cast<int>(left.size()), right.c_str(),
                                static_cast<int>(right.size()), TRUE) == CSTR_EQUAL;
}

// ---------------------------------------------------------------------------------------------------
// Format selection
// ---------------------------------------------------------------------------------------------------

/// The two subtypes delivered as they are; anything else is Unknown and needs a conversion.
PixelFormat deliverableFormat(const GUID &subtype) noexcept {
    if (IsEqualGUID(subtype, MFVideoFormat_NV12) != FALSE) {
        return PixelFormat::NV12;
    }
    if (IsEqualGUID(subtype, MFVideoFormat_YUY2) != FALSE) {
        return PixelFormat::YUY2;
    }
    return PixelFormat::Unknown;
}

/// One of the modes a camera produces natively.
struct NativeMode {
    ComPtr<IMFMediaType> type;
    PixelFormat format{PixelFormat::Unknown};
    UINT32 width{0};
    UINT32 height{0};
    UINT32 rateNumerator{0};
    UINT32 rateDenominator{0};

    [[nodiscard]] double framesPerSecond() const noexcept {
        return rateDenominator != 0 ? static_cast<double>(rateNumerator) / rateDenominator : 0.0;
    }
};

bool describeMode(IMFMediaType *type, NativeMode &mode) {
    GUID subtype{};
    if (FAILED(type->GetGUID(MF_MT_SUBTYPE, &subtype)) ||
        FAILED(MFGetAttributeSize(type, MF_MT_FRAME_SIZE, &mode.width, &mode.height)) || mode.width == 0 ||
        mode.height == 0) {
        return false;
    }
    if (FAILED(MFGetAttributeRatio(type, MF_MT_FRAME_RATE, &mode.rateNumerator, &mode.rateDenominator))) {
        mode.rateNumerator = 0;
        mode.rateDenominator = 0;
    }
    mode.format = deliverableFormat(subtype);
    mode.type = type;
    return true;
}

/// Distance between a native mode and the request; the smallest wins.
///
/// The weights encode an order of importance rather than a precise metric: the size first, then the
/// rate (too slow counting double: a webcam typically offers its large uncompressed modes at 5 or
/// 10 fps), then the format, where a mode that needs a conversion costs more than a small rate
/// mismatch but less than a wrong size or a rate cut in half.
double modeCost(const NativeMode &mode, double wantedWidth, double wantedHeight, double wantedRate,
                PixelFormat favourite) noexcept {
    const double wantedArea = wantedWidth * wantedHeight;
    const double area = static_cast<double>(mode.width) * mode.height;
    const double sizeCost =
        std::abs(area - wantedArea) / wantedArea +
        std::abs(static_cast<double>(mode.width) / mode.height - wantedWidth / wantedHeight);

    const double rate = mode.framesPerSecond();
    double rateCost = 2.0; // unknown rate
    if (rate > 0.0) {
        rateCost =
            rate >= wantedRate ? (rate - wantedRate) / wantedRate : 2.0 * (wantedRate - rate) / wantedRate;
    }

    double formatCost = 0.5;
    if (mode.format != PixelFormat::Unknown) {
        formatCost = mode.format == favourite ? 0.0 : 0.05;
    }
    return 4.0 * sizeCost + 2.0 * rateCost + formatCost;
}

// ---------------------------------------------------------------------------------------------------
// Reading
// ---------------------------------------------------------------------------------------------------

/// The opened camera. Lives on the stack of the capture thread, inside a MediaFoundationScope.
class CameraReader {
public:
    /// Opens the device and negotiates the mode closest to `requested`.
    [[nodiscard]] RtcError open(const std::wstring &symbolicLink, const VideoCaptureFormat &requested) {
        ComPtr<IMFAttributes> deviceAttributes;
        if (FAILED(MFCreateAttributes(&deviceAttributes, 2)) ||
            FAILED(deviceAttributes->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
                                             MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID)) ||
            FAILED(deviceAttributes->SetString(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK,
                                               symbolicLink.c_str()))) {
            return RtcError::CaptureFailure;
        }
        ComPtr<IMFMediaSource> source;
        HRESULT result = MFCreateDeviceSource(deviceAttributes.Get(), &source);
        if (FAILED(result)) {
            // E_ACCESSDENIED: camera access is turned off in the privacy settings of Windows.
            return result == E_ACCESSDENIED ? RtcError::NotSupported : RtcError::CaptureFailure;
        }

        // Lets the reader insert a decoder and the video processor (colour conversion) when a
        // conversion is asked for below. It changes nothing for a mode that is delivered natively.
        ComPtr<IMFAttributes> readerAttributes;
        if (FAILED(MFCreateAttributes(&readerAttributes, 1)) ||
            FAILED(readerAttributes->SetUINT32(MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, TRUE))) {
            source->Shutdown();
            return RtcError::CaptureFailure;
        }
        result = MFCreateSourceReaderFromMediaSource(source.Get(), readerAttributes.Get(), &reader_);
        if (FAILED(result)) {
            source->Shutdown();
            return RtcError::CaptureFailure;
        }
        // From here on the reader owns the source and shuts it down when it is released.

        if (FAILED(reader_->SetStreamSelection(kAllStreams, FALSE)) ||
            FAILED(reader_->SetStreamSelection(kVideoStream, TRUE))) {
            return RtcError::CaptureFailure;
        }
        return negotiate(requested);
    }

    /// Blocks until the camera produces its next sample and passes it to `consume` as a frame that
    /// is valid until `consume` returns.
    /// @return false when the device stopped working (unplugged, taken away, driver failure).
    template <class Consumer>
    [[nodiscard]] bool readFrame(Consumer &&consume) {
        DWORD flags = 0;
        LONGLONG timestamp = 0;
        ComPtr<IMFSample> sample;
        const HRESULT result = reader_->ReadSample(kVideoStream, 0, nullptr, &flags, &timestamp, &sample);
        const TimePoint captureTime = Clock::now();
        if (FAILED(result) || (flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_ENDOFSTREAM)) != 0) {
            return false;
        }
        if ((flags &
             (MF_SOURCE_READERF_NATIVEMEDIATYPECHANGED | MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED)) != 0 &&
            !refreshFormat()) {
            return false;
        }
        if (sample == nullptr) {
            return true; // a gap in the stream (MF_SOURCE_READERF_STREAMTICK): nothing to deliver
        }
        present(sample.Get(), captureTime, consume);
        return true;
    }

private:
    [[nodiscard]] RtcError negotiate(const VideoCaptureFormat &requested) {
        // "Native size" has no obvious meaning for a camera with twenty modes: it is taken to be
        // the mode the device comes up in.
        double wantedWidth = requested.width;
        double wantedHeight = requested.height;
        if (requested.width <= 0 || requested.height <= 0) {
            wantedWidth = 1280.0;
            wantedHeight = 720.0;
            ComPtr<IMFMediaType> initial;
            NativeMode initialMode;
            if (SUCCEEDED(reader_->GetCurrentMediaType(kVideoStream, &initial)) &&
                describeMode(initial.Get(), initialMode)) {
                wantedWidth = initialMode.width;
                wantedHeight = initialMode.height;
            }
        }
        const double wantedRate = requested.framesPerSecond > 0.0F ? requested.framesPerSecond : 30.0;
        const PixelFormat favourite =
            requested.preferredFormat == PixelFormat::YUY2 ? PixelFormat::YUY2 : PixelFormat::NV12;

        NativeMode best;
        double bestCost = std::numeric_limits<double>::infinity();
        // The bound only guards against a driver whose enumeration never ends.
        for (DWORD index = 0; index < 4096; ++index) {
            ComPtr<IMFMediaType> type;
            if (FAILED(reader_->GetNativeMediaType(kVideoStream, index, &type))) {
                break; // MF_E_NO_MORE_TYPES
            }
            NativeMode mode;
            if (!describeMode(type.Get(), mode)) {
                continue;
            }
            const double cost = modeCost(mode, wantedWidth, wantedHeight, wantedRate, favourite);
            if (cost < bestCost) {
                bestCost = cost;
                best = std::move(mode);
            }
        }
        if (best.type == nullptr) {
            return RtcError::CaptureFailure;
        }

        // Selects the mode on the device itself.
        if (FAILED(reader_->SetCurrentMediaType(kVideoStream, nullptr, best.type.Get()))) {
            return RtcError::CaptureFailure;
        }
        if (best.format == PixelFormat::Unknown && !requestConversion(best, favourite)) {
            return RtcError::CaptureFailure;
        }
        return refreshFormat() ? RtcError::None : RtcError::CaptureFailure;
    }

    /// Asks the reader to turn the selected native mode into NV12 or YUY2 of the same size and rate.
    [[nodiscard]] bool requestConversion(const NativeMode &mode, PixelFormat favourite) {
        const GUID *const targets[2] = {
            favourite == PixelFormat::YUY2 ? &MFVideoFormat_YUY2 : &MFVideoFormat_NV12,
            favourite == PixelFormat::YUY2 ? &MFVideoFormat_NV12 : &MFVideoFormat_YUY2};
        for (const GUID *target : targets) {
            ComPtr<IMFMediaType> output;
            if (FAILED(MFCreateMediaType(&output)) ||
                FAILED(output->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video)) ||
                FAILED(output->SetGUID(MF_MT_SUBTYPE, *target)) ||
                FAILED(MFSetAttributeSize(output.Get(), MF_MT_FRAME_SIZE, mode.width, mode.height)) ||
                FAILED(output->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive)) ||
                FAILED(MFSetAttributeRatio(output.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1))) {
                continue;
            }
            if (mode.rateDenominator != 0 &&
                FAILED(MFSetAttributeRatio(output.Get(), MF_MT_FRAME_RATE, mode.rateNumerator,
                                           mode.rateDenominator))) {
                continue;
            }
            if (SUCCEEDED(reader_->SetCurrentMediaType(kVideoStream, nullptr, output.Get()))) {
                return true;
            }
        }
        return false;
    }

    /// Reads the format the reader actually delivers. Called after the negotiation, and again when
    /// the reader reports that the format changed under it.
    [[nodiscard]] bool refreshFormat() {
        ComPtr<IMFMediaType> type;
        GUID subtype{};
        UINT32 width = 0;
        UINT32 height = 0;
        if (FAILED(reader_->GetCurrentMediaType(kVideoStream, &type)) ||
            FAILED(type->GetGUID(MF_MT_SUBTYPE, &subtype)) ||
            FAILED(MFGetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, &width, &height))) {
            return false;
        }
        const PixelFormat format = deliverableFormat(subtype);
        if (format == PixelFormat::Unknown || width == 0 || height == 0 || width > 16384 || height > 16384) {
            return false;
        }

        // Stride of a contiguous buffer, for the samples that do not expose a 2D buffer. The
        // attribute is a signed value stored as unsigned; negative means the rows are bottom-up.
        LONG stride =
            static_cast<LONG>(static_cast<INT32>(MFGetAttributeUINT32(type.Get(), MF_MT_DEFAULT_STRIDE, 0)));
        if (stride == 0 && FAILED(MFGetStrideForBitmapInfoHeader(subtype.Data1, width, &stride))) {
            stride = 0;
        }
        if (stride == 0) {
            stride = planeRowBytes(format, 0, static_cast<int>(width));
        }

        format_ = format;
        width_ = static_cast<int>(width);
        height_ = static_cast<int>(height);
        defaultStride_ = stride;
        return true;
    }

    /// Locks the pixels of a sample and delivers them.
    template <class Consumer>
    void present(IMFSample *sample, TimePoint captureTime, Consumer &&consume) {
        // Returns the buffer itself, without a copy, when the sample has a single one.
        ComPtr<IMFMediaBuffer> buffer;
        if (FAILED(sample->ConvertToContiguousBuffer(&buffer))) {
            return;
        }

        // A 2D buffer gives the real pitch of the rows, padding included, and avoids the copy a
        // plain Lock() makes to present a video-memory or padded surface as a packed buffer.
        ComPtr<IMF2DBuffer2> buffer2d2;
        if (SUCCEEDED(buffer.As(&buffer2d2))) {
            BYTE *top = nullptr;
            LONG pitch = 0;
            BYTE *start = nullptr;
            DWORD length = 0;
            if (SUCCEEDED(buffer2d2->Lock2DSize(MF2DBuffer_LockFlags_Read, &top, &pitch, &start, &length))) {
                const std::size_t available =
                    pitch > 0 && top >= start && static_cast<std::size_t>(top - start) <= length
                        ? length - static_cast<std::size_t>(top - start)
                        : kUnknownSize;
                presentPlanes(top, pitch, available, captureTime, consume);
                buffer2d2->Unlock2D();
                return;
            }
        }
        ComPtr<IMF2DBuffer> buffer2d;
        if (SUCCEEDED(buffer.As(&buffer2d))) {
            BYTE *top = nullptr;
            LONG pitch = 0;
            if (SUCCEEDED(buffer2d->Lock2D(&top, &pitch))) {
                presentPlanes(top, pitch, kUnknownSize, captureTime, consume);
                buffer2d->Unlock2D();
                return;
            }
        }

        BYTE *data = nullptr;
        DWORD maximumLength = 0;
        DWORD currentLength = 0;
        if (FAILED(buffer->Lock(&data, &maximumLength, &currentLength))) {
            return;
        }
        if (defaultStride_ > 0) {
            presentPlanes(data, defaultStride_, currentLength, captureTime, consume);
        } else if (defaultStride_ < 0) {
            // Bottom-up: the first row of the picture is the last one in memory.
            const std::size_t rowPitch = static_cast<std::size_t>(-static_cast<long long>(defaultStride_));
            if (rowPitch * static_cast<std::size_t>(height_) <= currentLength) {
                presentPlanes(data + rowPitch * static_cast<std::size_t>(height_ - 1), defaultStride_,
                              kUnknownSize, captureTime, consume);
            }
        }
        buffer->Unlock();
    }

    /// Builds the view of a locked buffer. `top` is the first row of the picture, `pitch` the signed
    /// distance to the next one, `available` the number of bytes readable from `top` onwards.
    /// A buffer that is too small for the negotiated format is dropped rather than read past its end.
    template <class Consumer>
    void presentPlanes(const BYTE *top, LONG pitch, std::size_t available, TimePoint captureTime,
                       Consumer &&consume) {
        if (top == nullptr) {
            return;
        }
        VideoFrameView view;
        view.format = format_;
        view.width = width_;
        view.height = height_;
        view.captureTime = captureTime;

        const LONG rowBytes = planeRowBytes(format_, 0, width_);
        const std::size_t rows = static_cast<std::size_t>(height_);
        if (pitch >= rowBytes) {
            const std::size_t stride = static_cast<std::size_t>(pitch);
            std::size_t needed = stride * (rows - 1) + static_cast<std::size_t>(rowBytes);
            view.planes[0] = {top, static_cast<int>(pitch)};
            if (format_ == PixelFormat::NV12) {
                // The interleaved chroma plane follows the luma plane, with the same pitch.
                const std::size_t chromaRows = static_cast<std::size_t>(planeRows(format_, 1, height_));
                needed = stride * (rows + chromaRows - 1) +
                         static_cast<std::size_t>(planeRowBytes(format_, 1, width_));
                view.planes[1] = {top + stride * rows, static_cast<int>(pitch)};
            }
            if (needed > available) {
                return;
            }
        } else if (pitch <= -rowBytes && format_ == PixelFormat::YUY2) {
            // A view cannot express rows that go backwards in memory: straighten them into a
            // buffer of ours. (Uncompressed YUV is top-down in practice; this is the letter of the
            // MF_MT_DEFAULT_STRIDE contract. Bottom-up NV12 does not exist and is dropped.)
            const std::size_t rowSize = static_cast<std::size_t>(rowBytes);
            try {
                scratch_.resize(rowSize * rows);
            } catch (const std::bad_alloc &) {
                return;
            }
            for (std::size_t row = 0; row < rows; ++row) {
                std::memcpy(scratch_.data() + row * rowSize, top + static_cast<std::ptrdiff_t>(row) * pitch,
                            rowSize);
            }
            view.planes[0] = {scratch_.data(), static_cast<int>(rowBytes)};
        } else {
            return;
        }
        consume(view);
    }

    ComPtr<IMFSourceReader> reader_;
    PixelFormat format_{PixelFormat::Unknown};
    int width_{0};
    int height_{0};
    LONG defaultStride_{0};
    std::vector<std::uint8_t> scratch_;
};

class MediaFoundationCamera final : public ThreadedCaptureSource {
public:
    MediaFoundationCamera(std::wstring symbolicLink, std::string name)
        : symbolicLink_(std::move(symbolicLink)), name_(std::move(name)) {}
    ~MediaFoundationCamera() override { stop(); }

    [[nodiscard]] CaptureKind kind() const noexcept override { return CaptureKind::Camera; }

    [[nodiscard]] std::string name() const override {
        try {
            return name_;
        } catch (...) {
            return {};
        }
    }

protected:
    [[nodiscard]] RtcError run(const VideoCaptureFormat &format) override {
        const MediaFoundationScope mediaFoundation;
        if (!mediaFoundation.usable()) {
            return RtcError::CaptureFailure;
        }
        // Declared after the scope: the reader has to be released before MFShutdown().
        CameraReader reader;
        const RtcError opened = reader.open(symbolicLink_, format);
        if (opened != RtcError::None) {
            return opened;
        }
        notifyStarted();

        // The camera sets the pace: ReadSample() returns once per frame of the negotiated mode. It
        // cannot be interrupted, so stop() waits for the frame in flight.
        while (!stopRequested()) {
            if (!reader.readFrame([this](const VideoFrameView &frame) { deliver(frame); })) {
                return RtcError::CaptureFailure;
            }
        }
        return RtcError::None;
    }

private:
    const std::wstring symbolicLink_;
    const std::string name_;
};

} // namespace

// ---------------------------------------------------------------------------------------------------
// Entry points
// ---------------------------------------------------------------------------------------------------

void enumerateCameras(std::vector<CaptureDeviceInfo> &devices) {
    const MediaFoundationScope mediaFoundation;
    if (!mediaFoundation.usable()) {
        return;
    }
    bool first = true;
    for (const CameraDevice &camera : listCameras()) {
        CaptureDeviceInfo info;
        info.id = wideToUtf8(camera.symbolicLink);
        info.name = wideToUtf8(camera.friendlyName);
        info.kind = CaptureKind::Camera;
        info.isDefault = first;
        first = false;
        devices.push_back(std::move(info));
    }
}

Result<std::shared_ptr<IVideoCaptureSource>>
createMediaFoundationCamera(const CameraCaptureOptions &options) {
    const MediaFoundationScope mediaFoundation;
    if (!mediaFoundation.usable()) {
        return RtcError::CaptureFailure;
    }
    const std::vector<CameraDevice> cameras = listCameras();
    const CameraDevice *target = nullptr;
    if (options.id.empty()) {
        target = cameras.empty() ? nullptr : &cameras.front();
    } else {
        const std::wstring wanted = utf8ToWide(options.id);
        for (const CameraDevice &camera : cameras) {
            if (sameSymbolicLink(camera.symbolicLink, wanted)) {
                target = &camera;
                break;
            }
        }
    }
    if (target == nullptr) {
        return RtcError::InvalidArgument;
    }
    std::shared_ptr<IVideoCaptureSource> source =
        std::make_shared<MediaFoundationCamera>(target->symbolicLink, wideToUtf8(target->friendlyName));
    return source;
}

} // namespace cyrtc::detail::win
