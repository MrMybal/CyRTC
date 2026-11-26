#pragma once

/// @file DxgiScreenSource.hpp
/// Whole-display capture with DXGI desktop duplication. Private to src/Video/capture/windows.

#include <CyRTC/Core/IVideoCaptureSource.hpp>
#include <CyRTC/Core/Result.hpp>
#include <CyRTC/Video/Capture.hpp>

#include <memory>
#include <vector>

namespace cyrtc::detail::win {

/// Appends one entry per display attached to the desktop. The identifier is
/// `display:<adapterIndex>:<outputIndex>`, in DXGI enumeration order. May throw std::bad_alloc.
void enumerateDisplays(std::vector<CaptureDeviceInfo> &devices);

/// Creates an idle source for the display named by `options.id`, or for the primary display when
/// the identifier is empty. The display is remembered by its GDI device name, so the source keeps
/// following it when the enumeration order changes. May throw std::bad_alloc.
///
/// @return the source, InvalidArgument when the identifier names no attached display, or
///         NotSupported when the session has no display at all.
[[nodiscard]] Result<std::shared_ptr<IVideoCaptureSource>>
createDxgiScreenSource(const ScreenCaptureOptions &options);

} // namespace cyrtc::detail::win
