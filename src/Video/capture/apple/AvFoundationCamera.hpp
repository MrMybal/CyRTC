#pragma once

/// @file AvFoundationCamera.hpp
/// Camera capture with AVFoundation (macOS and iOS).
///
/// Private to the Apple capture backend. The header is plain C++: the Objective-C objects live in
/// AvFoundationCamera.mm, behind the IVideoCaptureSource the factory returns.

#include <CyRTC/Core/IVideoCaptureSource.hpp>
#include <CyRTC/Core/Result.hpp>
#include <CyRTC/Video/Capture.hpp>

#include <memory>
#include <vector>

namespace cyrtc::detail {

/// Appends the cameras of the system. The id of an entry is the `uniqueID` of its AVCaptureDevice.
/// Never throws; leaves `devices` untouched on failure. Listing cameras needs no permission.
void enumerateAvFoundationCameras(std::vector<CaptureDeviceInfo> &devices);

/// Creates an idle camera source. An empty id selects the default camera, resolved when the source
/// starts.
///
/// @return the source, or InvalidArgument when `options.id` names no camera.
[[nodiscard]] Result<std::shared_ptr<IVideoCaptureSource>>
createAvFoundationCamera(const CameraCaptureOptions &options);

} // namespace cyrtc::detail
