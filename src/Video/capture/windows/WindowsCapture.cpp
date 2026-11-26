/// @file WindowsCapture.cpp
/// The Windows capture backend: implements the contract of CaptureBackend.hpp by dispatching to the
/// three native sources.
///
/// | Kind   | Source                                   | Minimum system           |
/// | ------ | ---------------------------------------- | ------------------------ |
/// | Screen | DXGI desktop duplication                 | Windows 8                |
/// | Window | Windows Graphics Capture                 | Windows 10 version 1903  |
/// | Camera | Media Foundation source reader           | Windows 8                |
///
/// The three sources are linked together and C++/WinRT needs Windows 10, which is therefore the
/// minimum of the backend as a whole; on a Windows 10 older than 1903 only window capture is missing.
///
/// This file is also the exception boundary of the backend: the sources may throw std::bad_alloc
/// while they build strings and lists, and nothing may leave these functions.

#include "../CaptureBackend.hpp"

#include "DxgiScreenSource.hpp"
#include "MediaFoundationCamera.hpp"
#include "WgcWindowSource.hpp"

#include <iterator>
#include <memory>
#include <new>
#include <utility>
#include <vector>

namespace cyrtc::detail {

bool platformSupportsCapture(CaptureKind kind) noexcept {
    switch (kind) {
    case CaptureKind::Screen:
    case CaptureKind::Camera:
        return true;
    case CaptureKind::Window:
        return win::isWindowCaptureSupported();
    }
    return false;
}

void platformEnumerateCaptureDevices(CaptureKind kind, std::vector<CaptureDeviceInfo> &devices) {
    try {
        // Collected apart, so that a failure half-way leaves `devices` as it was.
        std::vector<CaptureDeviceInfo> found;
        switch (kind) {
        case CaptureKind::Screen:
            win::enumerateDisplays(found);
            break;
        case CaptureKind::Window:
            if (win::isWindowCaptureSupported()) {
                win::enumerateWindows(found);
            }
            break;
        case CaptureKind::Camera:
            win::enumerateCameras(found);
            break;
        }
        devices.insert(devices.end(), std::make_move_iterator(found.begin()),
                       std::make_move_iterator(found.end()));
    } catch (...) {
    }
}

Result<std::shared_ptr<IVideoCaptureSource>>
platformCreateScreenCapture(const ScreenCaptureOptions &options) {
    try {
        switch (options.kind) {
        case CaptureKind::Screen:
            return win::createDxgiScreenSource(options);
        case CaptureKind::Window:
            return win::createWgcWindowSource(options);
        case CaptureKind::Camera:
            break;
        }
        return RtcError::InvalidArgument;
    } catch (const std::bad_alloc &) {
        return RtcError::OutOfMemory;
    } catch (...) {
        return RtcError::InternalError;
    }
}

Result<std::shared_ptr<IVideoCaptureSource>>
platformCreateCameraCapture(const CameraCaptureOptions &options) {
    try {
        return win::createMediaFoundationCamera(options);
    } catch (const std::bad_alloc &) {
        return RtcError::OutOfMemory;
    } catch (...) {
        return RtcError::InternalError;
    }
}

void *platformCaptureSurface(const std::shared_ptr<IVideoCaptureSource> & /*source*/) noexcept {
    return nullptr; // Android only
}

} // namespace cyrtc::detail
