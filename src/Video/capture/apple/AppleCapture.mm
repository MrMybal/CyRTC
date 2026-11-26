/// @file AppleCapture.mm
/// The Apple implementation of the capture backend contract (CaptureBackend.hpp).
///
/// | Kind             | macOS                           | iOS          |
/// | ---------------- | ------------------------------- | ------------ |
/// | Screen, Window   | ScreenCaptureKit (macOS 12.3+)  | NotSupported |
/// | Camera           | AVFoundation                    | AVFoundation |
///
/// Screen and window capture is decided twice: at build time (TARGET_OS_OSX, here) and at run time
/// (@available(macOS 12.3, *), inside ScreenCaptureKitSource.mm, next to the code it protects). Before
/// macOS 12.3 the three ScreenCaptureKit entry points answer "not supported" by themselves.

#include "../CaptureBackend.hpp"

#include "AvFoundationCamera.hpp"
#include "ScreenCaptureKitSource.hpp"

#include <TargetConditionals.h>

namespace cyrtc::detail {

bool platformSupportsCapture(CaptureKind kind) noexcept {
    switch (kind) {
    case CaptureKind::Camera:
        return true;
    case CaptureKind::Screen:
    case CaptureKind::Window:
#if TARGET_OS_OSX
        return screenCaptureKitAvailable();
#else
        return false;
#endif
    }
    return false;
}

void platformEnumerateCaptureDevices(CaptureKind kind, std::vector<CaptureDeviceInfo> &devices) {
    switch (kind) {
    case CaptureKind::Camera:
        enumerateAvFoundationCameras(devices);
        return;
    case CaptureKind::Screen:
    case CaptureKind::Window:
#if TARGET_OS_OSX
        enumerateScreenCaptureKitTargets(kind, devices);
#endif
        return;
    }
}

Result<std::shared_ptr<IVideoCaptureSource>>
platformCreateScreenCapture(const ScreenCaptureOptions &options) {
#if TARGET_OS_OSX
    return createScreenCaptureKitSource(options);
#else
    // iOS can only broadcast the screen from a ReplayKit extension, which a library cannot provide.
    (void)options;
    return RtcError::NotSupported;
#endif
}

Result<std::shared_ptr<IVideoCaptureSource>>
platformCreateCameraCapture(const CameraCaptureOptions &options) {
    return createAvFoundationCamera(options);
}

void *platformCaptureSurface(const std::shared_ptr<IVideoCaptureSource> &source) noexcept {
    (void)source;
    return nullptr; // Android only.
}

} // namespace cyrtc::detail
