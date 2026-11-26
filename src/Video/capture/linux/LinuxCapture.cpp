/// @file LinuxCapture.cpp
/// Linux implementation of the capture backend contract (see ../CaptureBackend.hpp).
///
/// - Cameras: V4L2 (V4l2Camera.cpp), always available.
/// - Screens and windows: PipeWire (PipeWireScreen.cpp), when CyRTC is built with it. The build
///   system defines CYRTC_HAVE_PIPEWIRE to 0 or 1. On a Wayland desktop only the user may choose
///   what is shared, through the desktop portal's own picker: there is nothing to enumerate, and
///   the application passes the portal's result in ScreenCaptureOptions::nativeFd / nativeNodeId.

#include "../CaptureBackend.hpp"

#include "V4l2Camera.hpp"

#if defined(CYRTC_HAVE_PIPEWIRE) && CYRTC_HAVE_PIPEWIRE
#    include "PipeWireScreen.hpp"
#endif

#include <iterator>
#include <memory>
#include <vector>

namespace cyrtc::detail {

bool platformSupportsCapture(CaptureKind kind) noexcept {
    switch (kind) {
    case CaptureKind::Camera:
        return true;
    case CaptureKind::Screen:
    case CaptureKind::Window:
#if defined(CYRTC_HAVE_PIPEWIRE) && CYRTC_HAVE_PIPEWIRE
        return true;
#else
        return false;
#endif
    }
    return false;
}

void platformEnumerateCaptureDevices(CaptureKind kind, std::vector<CaptureDeviceInfo> &devices) {
    if (kind != CaptureKind::Camera) {
        return; // screens and windows are picked by the portal, not listed
    }
    try {
        std::vector<CaptureDeviceInfo> cameras = enumerateV4l2Cameras();
        // Inserting at the end either succeeds or leaves `devices` as it was.
        devices.insert(devices.end(), std::make_move_iterator(cameras.begin()),
                       std::make_move_iterator(cameras.end()));
    } catch (...) {
        // out of memory: `devices` is untouched
    }
}

Result<std::shared_ptr<IVideoCaptureSource>>
platformCreateScreenCapture(const ScreenCaptureOptions &options) {
#if defined(CYRTC_HAVE_PIPEWIRE) && CYRTC_HAVE_PIPEWIRE
    return createPipeWireScreen(options);
#else
    static_cast<void>(options);
    return RtcError::NotSupported;
#endif
}

Result<std::shared_ptr<IVideoCaptureSource>>
platformCreateCameraCapture(const CameraCaptureOptions &options) {
    return createV4l2Camera(options);
}

void *platformCaptureSurface(const std::shared_ptr<IVideoCaptureSource> & /*source*/) noexcept {
    return nullptr; // Android only
}

} // namespace cyrtc::detail
