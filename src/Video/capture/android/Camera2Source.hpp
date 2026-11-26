#pragma once

/// @file Camera2Source.hpp
/// Camera capture on Android, with the Camera2 NDK and an AImageReader.
///
/// The source class itself lives in Camera2Source.cpp: nothing outside that file needs the NDK
/// camera headers.

#include <CyRTC/Core/IVideoCaptureSource.hpp>
#include <CyRTC/Core/Result.hpp>
#include <CyRTC/Video/Capture.hpp>

#include <memory>
#include <vector>

namespace cyrtc::detail {

/// Appends the cameras that can deliver YUV frames to `devices`. Does not throw and leaves
/// `devices` untouched when the camera service cannot be reached.
///
/// The first front-facing camera is the default one: CyRTC is a calling library. Listing cameras
/// does not need the CAMERA permission; opening one does.
void enumerateCamera2Devices(std::vector<CaptureDeviceInfo> &devices);

/// Creates an idle source for the camera `options.id`, or for the default camera when it is empty.
///
/// @return the source, or InvalidArgument when the id names no usable camera, NotSupported when the
///         device has no usable camera at all, CaptureFailure when the camera service cannot be
///         reached, OutOfMemory.
[[nodiscard]] Result<std::shared_ptr<IVideoCaptureSource>>
createCamera2Source(const CameraCaptureOptions &options);

} // namespace cyrtc::detail
