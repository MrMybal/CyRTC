#pragma once

/// @file V4l2Camera.hpp
/// Linux camera backend: webcams through the V4L2 streaming API. Private to src/Video/capture/linux;
/// no kernel header leaks through this file.

#include <CyRTC/Core/IVideoCaptureSource.hpp>
#include <CyRTC/Core/Result.hpp>
#include <CyRTC/Video/Capture.hpp>

#include <memory>
#include <vector>

namespace cyrtc::detail {

/// Lists the /dev/videoN nodes that are single-planar V4L2 capture devices with streaming I/O, in
/// node order. The first one is flagged as the default camera. Empty when there is none or when the
/// enumeration fails.
[[nodiscard]] std::vector<CaptureDeviceInfo> enumerateV4l2Cameras() noexcept;

/// Creates an idle camera source. `options.id` is a device path (as listed by
/// enumerateV4l2Cameras(), or any other path to a V4L2 capture node); empty selects the first
/// camera.
///
/// @return the source, or InvalidArgument when the path is not a usable capture device or when no
///         camera is connected, or OutOfMemory.
[[nodiscard]] Result<std::shared_ptr<IVideoCaptureSource>>
createV4l2Camera(const CameraCaptureOptions &options) noexcept;

} // namespace cyrtc::detail
