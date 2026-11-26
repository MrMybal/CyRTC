#pragma once

/// @file Capture.hpp
/// Native screen, window and camera capture sources of CyRTC::Video.
///
/// | Platform | Screen and window                         | Camera           |
/// | -------- | ----------------------------------------- | ---------------- |
/// | Windows  | DXGI desktop duplication, Windows Graphics Capture | Media Foundation |
/// | Linux    | PipeWire (node handed over by the desktop portal)  | V4L2             |
/// | macOS    | ScreenCaptureKit                          | AVFoundation     |
/// | Android  | MediaProjection (surface handed over by the app)   | Camera2 NDK      |
///
/// No operating-system header leaks through this file: sources are created by the factory functions
/// below and used through IVideoCaptureSource. When CyRTC was built without the capture backends
/// (CYRTC_BUILD_CAPTURE=OFF) or on a platform without one, the factories return NotSupported and the
/// enumeration is empty.

#include <CyRTC/Core/IVideoCaptureSource.hpp>
#include <CyRTC/Core/Result.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace cyrtc {

/// One entry of enumerateCaptureDevices().
struct CaptureDeviceInfo {
    /// Opaque identifier, stable while the device stays connected. Pass it back in
    /// ScreenCaptureOptions::id or CameraCaptureOptions::id.
    std::string id;

    /// Name to show in a picker, UTF-8.
    std::string name;

    CaptureKind kind{CaptureKind::Screen};

    /// The primary display, or the default camera of the system.
    bool isDefault{false};

    /// Native size in pixels, 0 when unknown before the capture starts.
    int width{0};
    int height{0};
};

/// What to capture and how, for a screen or a window.
struct ScreenCaptureOptions {
    /// CaptureKind::Screen or CaptureKind::Window.
    CaptureKind kind{CaptureKind::Screen};

    /// Identifier from enumerateCaptureDevices(). Empty selects the primary display.
    std::string id;

    /// Draw the mouse cursor into the frames, where the platform allows the choice.
    bool captureCursor{true};

    /// Platform objects the application obtained from a user-consent flow CyRTC cannot run itself.
    ///
    /// - Linux: `nativeFd` is the PipeWire remote file descriptor and `nativeNodeId` the stream node
    ///   id returned by the xdg-desktop-portal ScreenCast request (OpenPipeWireRemote / Start). The
    ///   source takes ownership of the descriptor.
    /// - Android: MediaProjection can only be granted to Java or Kotlin code. The source creates an
    ///   image reader and exposes its surface (see androidCaptureSurface()); the application
    ///   attaches it to the VirtualDisplay it creates from its MediaProjection.
    /// - Windows, macOS: unused.
    int nativeFd{-1};
    std::uint32_t nativeNodeId{0};
};

/// Which camera to open.
struct CameraCaptureOptions {
    /// Identifier from enumerateCaptureDevices(). Empty selects the default camera.
    std::string id;
};

/// True when this build of CyRTC::Video has a native source of the given kind.
[[nodiscard]] bool isCaptureSupported(CaptureKind kind) noexcept;

/// Lists the displays, windows or cameras that can be captured right now. The result is empty when
/// the kind is not supported, and for screens and windows on platforms where only a system picker
/// may choose the target (PipeWire portals, Android MediaProjection).
[[nodiscard]] std::vector<CaptureDeviceInfo> enumerateCaptureDevices(CaptureKind kind);

/// Creates a screen or window capture source. The source is idle until start() is called.
///
/// @return the source, or NotSupported when this build or this platform has no backend,
///         or InvalidArgument when `options.id` names nothing that can be captured.
[[nodiscard]] Result<std::shared_ptr<IVideoCaptureSource>>
createScreenCaptureSource(const ScreenCaptureOptions &options = {});

/// Creates a camera capture source. The source is idle until start() is called.
///
/// @return the source, or NotSupported when this build or this platform has no backend,
///         or InvalidArgument when `options.id` names no camera.
[[nodiscard]] Result<std::shared_ptr<IVideoCaptureSource>>
createCameraCaptureSource(const CameraCaptureOptions &options = {});

/// Android only: the `ANativeWindow*` (as `void*`) of a screen capture source created by
/// createScreenCaptureSource(), to be wrapped in an `android.view.Surface` and given to
/// `MediaProjection.createVirtualDisplay()`. Valid between start() and stop(). Returns nullptr on
/// every other platform and for sources of another kind.
[[nodiscard]] void *androidCaptureSurface(const std::shared_ptr<IVideoCaptureSource> &source) noexcept;

} // namespace cyrtc
