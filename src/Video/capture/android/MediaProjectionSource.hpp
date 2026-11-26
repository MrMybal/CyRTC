#pragma once

/// @file MediaProjectionSource.hpp
/// Screen capture on Android: the receiving end of a MediaProjection virtual display.
///
/// A MediaProjection can only be obtained and used by Java or Kotlin code, and CyRTC makes no JNI
/// call. The source therefore only owns the sink: on start() it creates an RGBA AImageReader, whose
/// ANativeWindow the application wraps in an android.view.Surface (ANativeWindow_toSurface) and
/// passes to MediaProjection.createVirtualDisplay(). Every frame the system then renders into that
/// surface is delivered through the capture callbacks.

#include <CyRTC/Core/IVideoCaptureSource.hpp>
#include <CyRTC/Core/Result.hpp>
#include <CyRTC/Video/Capture.hpp>

#include <memory>

namespace cyrtc::detail {

/// False on devices older than Android 8.0 (API 26). The source itself would work there, but
/// ANativeWindow_toSurface() does not exist before API 26, which leaves the application no way to
/// hand the reader's window to a virtual display.
[[nodiscard]] bool mediaProjectionAvailable() noexcept;

/// Creates an idle screen source.
///
/// @return the source, or NotSupported when !mediaProjectionAvailable(), InvalidArgument when
///         `options.id` is not empty (there is nothing to choose from: the system consent dialog
///         picks the target), OutOfMemory.
[[nodiscard]] Result<std::shared_ptr<IVideoCaptureSource>>
createMediaProjectionSource(const ScreenCaptureOptions &options);

/// The ANativeWindow of a source created by createMediaProjectionSource(), between its start() and
/// its stop(); nullptr otherwise and for any other source.
[[nodiscard]] void *mediaProjectionSurface(const std::shared_ptr<IVideoCaptureSource> &source) noexcept;

} // namespace cyrtc::detail
