#pragma once

/// @file WgcWindowSource.hpp
/// Per-window capture with Windows Graphics Capture. Private to src/Video/capture/windows.

#include <CyRTC/Core/IVideoCaptureSource.hpp>
#include <CyRTC/Core/Result.hpp>
#include <CyRTC/Video/Capture.hpp>

#include <memory>
#include <vector>

namespace cyrtc::detail::win {

/// True when the system can capture a window chosen by the application, without the system picker:
/// Windows 10 version 1903 and later.
[[nodiscard]] bool isWindowCaptureSupported() noexcept;

/// Appends one entry per capturable top-level window, front to back. The identifier is
/// `window:<HWND in hexadecimal>`; it stays valid until the window is destroyed. May throw
/// std::bad_alloc.
void enumerateWindows(std::vector<CaptureDeviceInfo> &devices);

/// Creates an idle source for the window named by `options.id`. May throw std::bad_alloc.
///
/// @return the source, InvalidArgument when the identifier names no existing window, or
///         NotSupported when the system is too old.
[[nodiscard]] Result<std::shared_ptr<IVideoCaptureSource>>
createWgcWindowSource(const ScreenCaptureOptions &options);

} // namespace cyrtc::detail::win
