#pragma once

/// @file IVideoCaptureSource.hpp
/// The contract of a video capture source: a screen, a window or a camera.
///
/// CyRTC::Video ships native sources behind createScreenCaptureSource() and
/// createCameraCaptureSource() (see Video/Capture.hpp). An application can also implement this
/// interface itself, for example to feed frames rendered by its own engine, and hand the object to
/// VideoPipeline::setCaptureSource().

#include <CyRTC/Core/Result.hpp>
#include <CyRTC/Core/Types.hpp>
#include <CyRTC/Core/VideoFrame.hpp>

#include <functional>
#include <string>

namespace cyrtc {

enum class CaptureKind : std::uint8_t {
    Screen = 0, ///< A whole display.
    Window,     ///< One application window.
    Camera,     ///< A webcam or a phone camera.
};

[[nodiscard]] constexpr std::string_view toString(CaptureKind kind) noexcept {
    switch (kind) {
    case CaptureKind::Screen:
        return "Screen";
    case CaptureKind::Window:
        return "Window";
    case CaptureKind::Camera:
        return "Camera";
    }
    return "Invalid";
}

/// What the caller would like to receive. A source treats every field as a hint: it delivers its
/// closest native mode, and the pipeline converts and scales the frames it gets.
struct VideoCaptureFormat {
    int width{0};        ///< 0 selects the native width of the source.
    int height{0};       ///< 0 selects the native height of the source.
    float framesPerSecond{30.0F};
    PixelFormat preferredFormat{PixelFormat::Unknown}; ///< Unknown lets the source choose.
};

/// Event handlers of a capture source.
///
/// Threading: both callbacks run on a thread owned by the source, never on the thread that calls
/// start() or stop(), and never concurrently with each other. They must not call start() or stop()
/// on the source they belong to.
struct VideoCaptureCallbacks {
    /// One captured frame. The view and its planes are valid only until the callback returns.
    /// The callback should return quickly: a source drops the frames that arrive while it runs.
    std::function<void(const VideoFrameView &frame)> onFrame;

    /// The source stopped by itself: the device was unplugged, the captured window was closed, the
    /// user revoked the permission. No frame follows. Optional.
    std::function<void(RtcError reason)> onError;
};

/// A source of raw video frames.
///
/// Thread-safety: start(), stop() and isRunning() may be called from any thread, but not
/// concurrently with each other.
class IVideoCaptureSource {
public:
    virtual ~IVideoCaptureSource() = default;

    IVideoCaptureSource(const IVideoCaptureSource &) = delete;
    IVideoCaptureSource &operator=(const IVideoCaptureSource &) = delete;

    [[nodiscard]] virtual CaptureKind kind() const noexcept = 0;

    /// Human-readable name of the source, for logs and device pickers.
    [[nodiscard]] virtual std::string name() const = 0;

    /// Starts delivering frames to `callbacks.onFrame`.
    ///
    /// @return success, or InvalidArgument when onFrame is empty, InvalidState when the source is
    ///         already running, CaptureFailure when the device cannot be opened, NotSupported when
    ///         the platform refuses the capture (missing permission, unsupported OS version).
    virtual Status start(const VideoCaptureFormat &format, VideoCaptureCallbacks callbacks) = 0;

    /// Stops the capture. Returns once no callback is running and none will run any more, so the
    /// objects the callbacks refer to can be destroyed. Idempotent.
    virtual void stop() = 0;

    [[nodiscard]] virtual bool isRunning() const noexcept = 0;

protected:
    IVideoCaptureSource() = default;
};

} // namespace cyrtc
