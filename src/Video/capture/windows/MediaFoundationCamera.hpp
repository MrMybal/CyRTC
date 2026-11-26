#pragma once

/// @file MediaFoundationCamera.hpp
/// Webcam capture with Media Foundation. Private to src/Video/capture/windows.

#include <CyRTC/Core/IVideoCaptureSource.hpp>
#include <CyRTC/Core/Result.hpp>
#include <CyRTC/Video/Capture.hpp>

#include <memory>
#include <vector>

namespace cyrtc::detail::win {

/// Appends one entry per video capture device. The identifier is the symbolic link of the device,
/// which stays the same for as long as the device is plugged into the same port; the first device
/// is reported as the default one, Windows having no notion of a default camera. May throw
/// std::bad_alloc.
void enumerateCameras(std::vector<CaptureDeviceInfo> &devices);

/// Creates an idle source for the camera named by `options.id`, or for the first camera when the
/// identifier is empty. The device is only opened by start(). May throw std::bad_alloc.
///
/// @return the source, or InvalidArgument when the identifier names no camera (which includes an
///         empty identifier on a machine without any camera).
[[nodiscard]] Result<std::shared_ptr<IVideoCaptureSource>>
createMediaFoundationCamera(const CameraCaptureOptions &options);

} // namespace cyrtc::detail::win
