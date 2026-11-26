#pragma once

/// @file PipeWireScreen.hpp
/// Linux screen and window backend: a PipeWire stream on the node the desktop portal handed over.
/// Private to src/Video/capture/linux; no PipeWire header leaks through this file.
///
/// The function below only exists when CyRTC is built with PipeWire (CYRTC_HAVE_PIPEWIRE=1).

#include <CyRTC/Core/IVideoCaptureSource.hpp>
#include <CyRTC/Core/Result.hpp>
#include <CyRTC/Video/Capture.hpp>

#include <memory>

namespace cyrtc::detail {

/// Creates an idle screen or window source from the result of an xdg-desktop-portal ScreenCast
/// session the application ran itself: `options.nativeFd` is the descriptor returned by
/// OpenPipeWireRemote and `options.nativeNodeId` the node id returned by Start. `options.id` and
/// `options.captureCursor` are not used: the portal's own picker chose the target, and the cursor
/// mode was chosen in the portal's SelectSources request.
///
/// On success the source owns the descriptor and closes it. On failure the descriptor is left
/// untouched and still belongs to the caller.
///
/// @return the source, or InvalidArgument when the kind is not Screen or Window, when `nativeFd` is
///         negative or when `nativeNodeId` is 0, or OutOfMemory.
[[nodiscard]] Result<std::shared_ptr<IVideoCaptureSource>>
createPipeWireScreen(const ScreenCaptureOptions &options) noexcept;

} // namespace cyrtc::detail
