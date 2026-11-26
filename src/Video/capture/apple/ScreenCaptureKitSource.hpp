#pragma once

/// @file ScreenCaptureKitSource.hpp
/// Display and window capture with ScreenCaptureKit (macOS 12.3 and later).
///
/// Private to the Apple capture backend. The header is plain C++: the Objective-C objects live in
/// ScreenCaptureKitSource.mm, behind the IVideoCaptureSource the factory returns.
///
/// The three functions are defined on macOS only (ScreenCaptureKitSource.mm compiles to nothing on the
/// other Apple platforms). They check the OS version at run time themselves, so they are safe to call
/// with a deployment target older than macOS 12.3.

#include <CyRTC/Core/IVideoCaptureSource.hpp>
#include <CyRTC/Core/Result.hpp>
#include <CyRTC/Video/Capture.hpp>

#include <memory>
#include <vector>

namespace cyrtc::detail {

/// True on macOS 12.3 and later, when the library was built with an SDK that has ScreenCaptureKit.
[[nodiscard]] bool screenCaptureKitAvailable() noexcept;

/// Appends the displays (CaptureKind::Screen) or the windows (CaptureKind::Window) that can be captured.
/// Ids are "display:<CGDirectDisplayID>" and "window:<CGWindowID>". Never throws; leaves `devices`
/// untouched when the system refuses the enumeration (screen recording permission) or does not answer.
void enumerateScreenCaptureKitTargets(CaptureKind kind, std::vector<CaptureDeviceInfo> &devices);

/// Creates an idle display or window source.
///
/// @return the source, NotSupported before macOS 12.3, or InvalidArgument when `options.id` is not an id
///         of the right kind or names nothing that exists.
[[nodiscard]] Result<std::shared_ptr<IVideoCaptureSource>>
createScreenCaptureKitSource(const ScreenCaptureOptions &options);

} // namespace cyrtc::detail
