---
id: platforms
title: Platform setup
description: Prepare native toolchains and manage capture permissions and resources.
section: Manual
parent: getting-started
order: 5
previous: video#configure
next: troubleshooting#first-checks
kind: guide
revision: 2
---

## Native toolchains {#toolchains}

| Platform | Requirements |
| --- | --- |
| Windows | Visual Studio 2022 C++20 or compatible clang-cl/MSVC STL, Windows SDK with C++/WinRT; recent SDK for WGC |
| Linux | GCC 12+ or recent Clang, development packages for selected codecs, PipeWire and optional ALSA device bridge |
| macOS | AppleClang C++20, SDK containing ScreenCaptureKit (12.3+), Objective-C++/ARC support |
| Android | NDK C++20; API 26 for the combined capture path, per-ABI dependency builds |

Windows and native Linux builds are supported by the build configuration. Android has cross-build coverage. macOS sources are provided but require native compilation validation. Physical microphone/camera/display behavior and permission flows require target testing on every platform.

On Windows, use the presets from a developer shell, or configure the production preset with `-G "Visual Studio 17 2022" -A x64` and an installed dependency prefix. Native SDK libraries remain private to the implementation.

On Ubuntu, a complete dependency setup can use:

```sh
sudo apt-get install cmake ninja-build pkg-config libopus-dev libspeexdsp-dev \
  libyuv-dev libopenh264-dev libpipewire-0.3-dev libspa-0.2-dev libasound2-dev
cmake --preset production -G Ninja
cmake --build --preset production
ctest --preset production
```

On macOS, provide equivalent installed codec packages and use a suitable SDK. ScreenCaptureKit is weak-linked; the host needs camera usage declarations and screen-recording consent.

For Android, set `CMAKE_TOOLCHAIN_FILE` to the NDK's `build/cmake/android.toolchain.cmake`, `ANDROID_ABI=arm64-v8a` and `ANDROID_PLATFORM=android-26`. Disable host tests/examples and provide an Android dependency prefix. Never link host codec binaries into a cross-build.

## Capture permissions and ownership {#capture}

| Platform | Capture path and host action |
| --- | --- |
| Windows | DXGI for displays, WGC for windows, Media Foundation for cameras; check runtime availability and OS privacy permissions |
| Linux | V4L2 camera buffers; PipeWire screen/window frames from a portal-authorized remote descriptor and node ID supplied by the host |
| macOS | ScreenCaptureKit and AVFoundation; the application obtains recording/camera consent |
| Android | Camera2 image reader and MediaProjection image-reader surface; the host obtains consent and creates/manages the VirtualDisplay |

CyRTC does not open portal dialogs. For PipeWire, provide `ScreenCaptureOptions::nativeFd` and `nativeNodeId`; the source takes ownership of the descriptor. See the contract in `Capture.hpp`. Supported formats and cursor handling vary by backend.

For Android screen capture, start the source, retrieve the borrowed `ANativeWindow*` through `androidCaptureSurface`, wrap it in a Java Surface and connect the host's VirtualDisplay. The window remains valid until source stop. Release the VirtualDisplay before stopping the source. Handle permission revocation and application lifecycle on the host's control thread.
