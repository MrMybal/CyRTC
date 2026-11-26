#include "CaptureBackend.hpp"

namespace cyrtc {
bool isCaptureSupported(CaptureKind kind) noexcept {
    return detail::platformSupportsCapture(kind);
}
std::vector<CaptureDeviceInfo> enumerateCaptureDevices(CaptureKind kind) {
    std::vector<CaptureDeviceInfo> result;
    detail::platformEnumerateCaptureDevices(kind, result);
    return result;
}
Result<std::shared_ptr<IVideoCaptureSource>> createScreenCaptureSource(const ScreenCaptureOptions &options) {
    if (options.kind != CaptureKind::Screen && options.kind != CaptureKind::Window)
        return RtcError::InvalidArgument;
    return detail::platformCreateScreenCapture(options);
}
Result<std::shared_ptr<IVideoCaptureSource>> createCameraCaptureSource(const CameraCaptureOptions &options) {
    return detail::platformCreateCameraCapture(options);
}
void *androidCaptureSurface(const std::shared_ptr<IVideoCaptureSource> &source) noexcept {
    return detail::platformCaptureSurface(source);
}
} // namespace cyrtc
