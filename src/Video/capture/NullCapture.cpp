#include "CaptureBackend.hpp"

namespace cyrtc::detail {
bool platformSupportsCapture(CaptureKind) noexcept {
    return false;
}
void platformEnumerateCaptureDevices(CaptureKind, std::vector<CaptureDeviceInfo> &) {}
Result<std::shared_ptr<IVideoCaptureSource>> platformCreateScreenCapture(const ScreenCaptureOptions &) {
    return RtcError::NotSupported;
}
Result<std::shared_ptr<IVideoCaptureSource>> platformCreateCameraCapture(const CameraCaptureOptions &) {
    return RtcError::NotSupported;
}
void *platformCaptureSurface(const std::shared_ptr<IVideoCaptureSource> &) noexcept {
    return nullptr;
}
} // namespace cyrtc::detail
