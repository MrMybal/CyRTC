/// @file AndroidCapture.cpp
/// The Android capture backend: Camera2 NDK for cameras, a MediaProjection sink for the screen.

#include "../CaptureBackend.hpp"

#include "Camera2Source.hpp"
#include "MediaProjectionSource.hpp"

namespace cyrtc::detail {

bool platformSupportsCapture(CaptureKind kind) noexcept {
    switch (kind) {
    case CaptureKind::Screen:
        return mediaProjectionAvailable();
    case CaptureKind::Camera:
        return true;
    case CaptureKind::Window:
        // MediaProjection shares the whole display, or one application chosen by the user in the
        // system dialog (Android 14): an application can never name a window to capture.
        break;
    }
    return false;
}

void platformEnumerateCaptureDevices(CaptureKind kind, std::vector<CaptureDeviceInfo> &devices) {
    // Screens are not listed: the consent dialog of MediaProjection is the only picker.
    if (kind == CaptureKind::Camera) {
        enumerateCamera2Devices(devices);
    }
}

Result<std::shared_ptr<IVideoCaptureSource>>
platformCreateScreenCapture(const ScreenCaptureOptions &options) {
    if (options.kind != CaptureKind::Screen) {
        return RtcError::NotSupported;
    }
    return createMediaProjectionSource(options);
}

Result<std::shared_ptr<IVideoCaptureSource>>
platformCreateCameraCapture(const CameraCaptureOptions &options) {
    return createCamera2Source(options);
}

void *platformCaptureSurface(const std::shared_ptr<IVideoCaptureSource> &source) noexcept {
    return mediaProjectionSurface(source);
}

} // namespace cyrtc::detail
