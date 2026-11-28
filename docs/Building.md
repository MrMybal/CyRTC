# Building CyRTC 0.1

Start with [build and integrate](../Documentation/Documentation.html#/en/getting-started/requirements) and the [first audio call tutorial](../Documentation/Documentation.html#/en/quickstart/goal). For a failed configuration or link, see [troubleshooting](../Documentation/Documentation.html#/en/troubleshooting/build-link). This page retains detailed build options.

Use CMake 3.24+ and C++20. Core depends only on the CyTransport 0.1 contract. Audio uses CyDSP; the optional device bridge uses CyAudioCore 0.2 Core/Devices. The other CyAudioCore modules are disabled when CyRTC adds that checkout.

## Dependency resolution

Existing CMake targets take priority. Next come `CYRTC_CYTRANSPORT_SOURCE_DIR`, `CYRTC_CYDSP_SOURCE_DIR`, `CYRTC_CYAUDIOCORE_SOURCE_DIR`. For a top-level build, `CYRTC_USE_SIBLING_CHECKOUTS=ON` also looks in adjacent folders. Finally `find_package(... CONFIG REQUIRED)` searches installed packages through `CMAKE_PREFIX_PATH`.

Third parties are optional `AUTO`/`ON`/`OFF` settings. `AUTO` preserves the ability to build and supply your own codecs; it does not promise that the built-in codec is present. `production` requires all four main third parties. No configure step downloads code.

| Library | Selection / hints | Expected target |
| --- | --- | --- |
| Opus | `CYRTC_WITH_OPUS`, `CYRTC_OPUS_SOURCE_DIR`, `CMAKE_PREFIX_PATH` | `Opus::opus` |
| SpeexDSP | `CYRTC_WITH_SPEEXDSP`, `CYRTC_SPEEXDSP_ROOT`, prefix/pkg-config | `SpeexDSP::SpeexDSP` |
| libyuv | `CYRTC_WITH_LIBYUV`, `CYRTC_LIBYUV_SOURCE_DIR`, prefix/pkg-config | `Libyuv::Libyuv` |
| OpenH264 | `CYRTC_WITH_OPENH264`, `CYRTC_OPENH264_ROOT`, prefix/pkg-config | `OpenH264::OpenH264` |
| PipeWire | `CYRTC_WITH_PIPEWIRE`, pkg-config `libpipewire-0.3` | `PkgConfig::CYRTC_PIPEWIRE` |

Source builds of Opus/libyuv are linked in the build tree. An installed CyRTC still requires an installed equivalent of those dependencies: its package re-discovers them and supplies the complete static link interface. CyRTC does not merge third-party code into its own archives. Keep the associated license notices with redistributed binaries.

## Windows x64

Use Visual Studio 2022 with Desktop C++, a Windows 10/11 SDK and C++/WinRT headers. WGC needs a recent Windows SDK; runtime support is queried before use. The native libraries are linked privately. For clang-cl use a compatible MSVC STL version. CyRTC enables `cx16` for the WGC translation unit on Clang x64 because C++/WinRT uses 128-bit compare/exchange.

```sh
cmake --preset production -G "Visual Studio 17 2022" -A x64 -DCMAKE_PREFIX_PATH=D:/deps
cmake --build --preset production
ctest --preset production
```

Alternatively use Ninja inside a configured MSVC/Clang developer environment. Native capture is compiled but tests never request access to a microphone, camera or screen.

## Linux

GCC 12+ or a recent Clang/libc++ is suitable. Install your distribution's Opus, SpeexDSP, OpenH264, libyuv and PipeWire development packages for a production build. ALSA development headers may be used by CyAudioCore. V4L2 comes from the Linux headers. PipeWire capture requires the application to supply a portal-created remote descriptor and node id; CyRTC does not open a desktop consent dialog.

```sh
cmake --preset production -G Ninja
cmake --build --preset production
ctest --preset production
```

For the native GCC/Clang/sanitizer checks on Ubuntu, install the development
packages plus the optional synthetic-video test runtime:

```sh
sudo apt-get install ninja-build pkg-config libopus-dev libspeexdsp-dev libyuv-dev \
  libopenh264-dev libpipewire-0.3-dev libspa-0.2-dev libasound2-dev pipewire-bin libspa-0.2-modules
bash scripts/validate-linux.sh build/linux-gcc
CXX=clang++-18 bash scripts/validate-linux.sh build/linux-clang
CXX=clang++-18 CYRTC_SANITIZERS=1 bash scripts/validate-linux.sh build/linux-asan
```

The script requires every codec and PipeWire, builds public-header checks, runs CTest and the headless
audio example, and retains logs/JUnit results in the chosen directory. `CyRTC.PipeWire` starts a private
daemon and synthetic video node; it does not access the user's desktop or devices. It is added when
Python and the PipeWire command-line tools are present, and skipped if the SPA videotestsrc module is
absent.

## macOS

Use an AppleClang toolchain with C++20 and a macOS SDK containing ScreenCaptureKit (12.3+). CMake enables Objective-C++20 and ARC only for the private native backend. ScreenCaptureKit is weak-linked. AVFoundation, CoreMedia, CoreVideo, Foundation and CoreGraphics are system frameworks. The host provides its camera usage description and screen-recording consent.

Use the same Ninja/preset commands as Linux, adding your installed dependency prefix when necessary. macOS native compilation and device behavior require validation on a Mac; they cannot be established by Windows cross-compilation.

## Android NDK

NDK r27 was used for arm64-v8a compilation. CyRTC's MediaProjection path requires API 26; Camera2 NDK requires API 24. Build a separate dependency prefix for each ABI. Do not point an Android build at Windows libraries.

```sh
cmake -S . -B build/android -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-26 \
  -DCYRTC_BUILD_TESTS=OFF -DCYRTC_BUILD_EXAMPLES=OFF -DCYRTC_INSTALL=OFF \
  -DCMAKE_PREFIX_PATH=/path/to/android-dependencies
cmake --build build/android
```

The host obtains Camera permission, MediaProjection consent and creates the VirtualDisplay. After starting a screen source, wrap `androidCaptureSurface()`'s `ANativeWindow*` in a Java Surface. The surface lives until source stop; release the VirtualDisplay before stopping the source. See `include/CyRTC/Video/Capture.hpp`.

Use a current CyAudioCore 0.2 checkout with its Clang/Android SPSC record and AMidi availability fixes. For an older dependency, update CyAudioCore or set `CYRTC_WITH_CYAUDIOCORE=OFF` and feed `processAudio()` from the host.

## Minimal builds, tests and installation

```sh
cmake --preset core -G Ninja
cmake --build --preset core
ctest --preset core

cmake --preset portable -G Ninja
cmake --build --preset portable
ctest --preset portable

cmake --install build/production --config Release --prefix build/install
```

Core tests exercise serialization, fragmentation, wraparound, clocks, jitter, negotiation and rate control. Session tests use CyTransport Loopback. Call tests exercise two directions, audio/video workers, a 240-byte datagram budget, audio loss/PLC, lost video fragments and key-frame repair. Codec-specific roundtrips run when linked; the portable call explicitly uses a test-only raw video codec. Every installed public header is also compiled independently when tests are enabled.

An installed consumer uses `find_package(CyRTC 0.1 CONFIG REQUIRED COMPONENTS Audio Video)`. Put both the CyRTC install prefix and codec dependency prefix in its `CMAKE_PREFIX_PATH`. `CyRTC::Core` is always exported; requesting a disabled Audio/Video component fails at configure time.
