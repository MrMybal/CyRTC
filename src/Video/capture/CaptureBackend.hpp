#pragma once

/// @file CaptureBackend.hpp
/// Internal contract between Capture.cpp (the public factory) and the platform backends.
///
/// Exactly one translation unit set implements these five functions per build: the files of one
/// platform directory (windows/, linux/, apple/, android/), or NullCapture.cpp when the capture
/// backends are disabled or the platform has none. Operating-system headers stay inside those files.

#include <CyRTC/Core/IVideoCaptureSource.hpp>
#include <CyRTC/Core/Result.hpp>
#include <CyRTC/Video/Capture.hpp>

#include <memory>
#include <vector>

namespace cyrtc::detail {

/// True when the backend can create sources of this kind at all.
[[nodiscard]] bool platformSupportsCapture(CaptureKind kind) noexcept;

/// Appends the capturable devices of `kind` to `devices`. Must not throw; leaves `devices`
/// untouched when enumeration fails or is not possible on the platform.
void platformEnumerateCaptureDevices(CaptureKind kind, std::vector<CaptureDeviceInfo> &devices);

/// Creates an idle screen or window source (options.kind tells which).
[[nodiscard]] Result<std::shared_ptr<IVideoCaptureSource>>
platformCreateScreenCapture(const ScreenCaptureOptions &options);

/// Creates an idle camera source.
[[nodiscard]] Result<std::shared_ptr<IVideoCaptureSource>>
platformCreateCameraCapture(const CameraCaptureOptions &options);

/// Android: the ANativeWindow of a screen source, see androidCaptureSurface(). Other platforms
/// return nullptr.
[[nodiscard]] void *platformCaptureSurface(const std::shared_ptr<IVideoCaptureSource> &source) noexcept;

} // namespace cyrtc::detail
