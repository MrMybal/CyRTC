---
id: getting-started
title: Build and integrate
description: Select dependencies, compile the library and link a CMake consumer.
section: Manual
parent: overview
order: 1
previous: overview#integration
next: quickstart#goal
kind: guide
revision: 2
---

## Requirements {#requirements}

Use CMake 3.24+, a C++20 compiler and CyTransport 0.1. Audio additionally needs CyDSP. The optional device bridge needs CyAudioCore 0.2 Core/Devices. Supply existing targets, explicit `CYRTC_CYTRANSPORT_SOURCE_DIR`, `CYRTC_CYDSP_SOURCE_DIR`, `CYRTC_CYAUDIOCORE_SOURCE_DIR` paths, adjacent checkouts, or installed packages through `CMAKE_PREFIX_PATH`. CMake does not download dependencies.

For top-level builds, `CYRTC_USE_SIBLING_CHECKOUTS` enables adjacent checkout discovery. Existing targets take priority, followed by explicit source directories, adjacent checkouts and installed packages. Use a current CyAudioCore checkout with its Clang/Android queue and AMidi compatibility fixes, or disable the bridge with `CYRTC_WITH_CYAUDIOCORE=OFF`.

## Build from source {#build}

```sh
git clone https://github.com/MrMybal/CyRTC.git
cd CyRTC
cmake --preset portable -G Ninja
cmake --build --preset portable
ctest --preset portable
```

The commands assume Ninja and discoverable CyTransport/CyDSP dependencies. On Windows, run them in a configured compiler environment. `portable` builds both pipelines without external codecs, devices or native capture. Use `core` for Core only, `release` for available optional libraries, or `production` to require Opus, SpeexDSP, libyuv and OpenH264. The production preset's name does not establish release maturity.

| Option | Effect |
| --- | --- |
| `CYRTC_BUILD_AUDIO`, `CYRTC_BUILD_VIDEO` | Select pipeline targets |
| `CYRTC_WITH_CYAUDIOCORE` | Enable the Core/Devices bridge |
| `CYRTC_BUILD_CAPTURE` | Compile native capture sources |
| `CYRTC_WITH_OPUS`, `CYRTC_WITH_SPEEXDSP` | `AUTO`, `ON` or `OFF` for audio dependencies |
| `CYRTC_WITH_LIBYUV`, `CYRTC_WITH_OPENH264`, `CYRTC_WITH_PIPEWIRE` | `AUTO`, `ON` or `OFF` for video dependencies |
| `CYRTC_BUILD_TESTS`, `CYRTC_BUILD_EXAMPLES` | Build the test suites and examples |
| `CYRTC_INSTALL` | Generate installation and package rules |

`AUTO` permits an absent library; `ON` fails configuration if it is unavailable. Without Opus, mu-law remains available. Without SpeexDSP or libyuv, portable NLMS or conversion/scaling is used. Video needs OpenH264 or an application-supplied codec. Opus/libyuv accept `CYRTC_OPUS_SOURCE_DIR`/`CYRTC_LIBYUV_SOURCE_DIR`; SpeexDSP/OpenH264 accept `CYRTC_SPEEXDSP_ROOT`/`CYRTC_OPENH264_ROOT`. Installed packages and pkg-config are also supported where applicable.

## Install and consume {#consume}

```sh
cmake --install build/portable --config Release --prefix build/install
```

```cmake
find_package(CyRTC 0.1 CONFIG REQUIRED COMPONENTS Audio Video)
target_link_libraries(my_app PRIVATE CyRTC::Audio CyRTC::Video)
```

Add the install prefixes of CyRTC and its dependencies to the consumer's `CMAKE_PREFIX_PATH`. The package exports Core and enabled Audio/Video targets; requesting a disabled component fails configuration. Static archives retain their dependency link requirements. Install equivalent dependencies even when the original build used source-directory hints, and keep their distribution notices.

For a source integration, add CyRTC with `add_subdirectory` after providing dependencies, then link the same targets. See [platform toolchains](doc:platforms#toolchains).
