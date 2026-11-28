<table width="100%">
  <tr>
    <td width="300" align="left" valign="top">
      <a href="Documentation/Documentation.html#/en/overview">Manual</a><br>
      <a href="https://github.com/MrMybal/CyRTC">Repository</a><br><br>
      <sub>README</sub><br>
      <a href="README.md">English</a> · <a href="README.fr.md">Français</a>
    </td>
    <td width="400" align="center" valign="middle"><strong>CyRTC</strong><br><sub>C++20 real-time audio/video</sub></td>
    <td width="300" align="right" valign="top">
      <p><sub>Library license</sub><br><a href="LICENSE"><strong>MIT</strong></a></p>
      <p><sub>Version</sub><br><a href="VERSION.md"><strong>0.1.0</strong></a><br><strong>IN DEVELOPMENT</strong></p>
    </td>
  </tr>
</table>

<h1 align="center">CyRTC</h1>

A modular C++20 communication library for CyTransport applications. CyRTC negotiates calls, transports audio/video frames and provides optional media workers. CyDSP supplies audio primitives; CyAudioCore supplies optional microphone and loudspeaker devices.

> **IN DEVELOPMENT · 0.1.0**
>
> Available as source for integration and target evaluation. Read the [version notes and known limitations](VERSION.md).

## About CyRTC

Negotiate codecs over a reliable `cyrtc/1.0` stream and send media in MTU-sized unreliable datagrams. One audio pipeline can mix participants from multiple sessions. Video is delivered through borrowed I420 or RGBA callbacks. The application chooses its UI, renderer and transport backend.

The wire format is specific to CyRTC and does not interoperate with RTP/WebRTC. The host owns transport authentication/encryption, connectivity and permission dialogs. Native SDK and codec headers stay private.

## Features

- **Core:** negotiation, fragmentation/reassembly, adaptive audio and timed video jitter buffers, shared clocks, loss reports and video bitrate control.
- **Audio:** mono 48 kHz, 10 ms AEC, 20 ms Opus with PLC/FEC, host callback integration, participant mixing, mute control and optional CyAudioCore Core/Devices.
- **Video:** libyuv or portable conversion/scaling, OpenH264 software encoding/decoding, key-frame recovery, audio-clock playout and custom codec/capture interfaces.
- **Native capture:** Windows DXGI/WGC/Media Foundation, Linux PipeWire/V4L2, macOS ScreenCaptureKit/AVFoundation and Android MediaProjection/Camera2. Target permissions and hardware behavior require host validation.
- **Modules:** static `CyRTC::Core`, `CyRTC::Audio`, `CyRTC::Video` targets and aggregate `CyRTC::CyRTC`; independently selectable pipelines, capture and external libraries.

---

## Installation

CyRTC is distributed as source. Use CMake 3.24+, C++20 and CyTransport 0.1.x. Audio also requires CyDSP; native audio devices require CyAudioCore 0.2.x. Supply matching dependency headers and binaries for each target ABI.

Install a build, add its prefix and the dependency prefixes to `CMAKE_PREFIX_PATH`, then link the selected components:

```cmake
find_package(CyRTC 0.1 CONFIG REQUIRED COMPONENTS Audio Video)
target_link_libraries(my_app PRIVATE CyRTC::Audio CyRTC::Video)
```

## Source, build and required libraries

Place CyTransport and CyDSP next to CyRTC, provide explicit `CYRTC_*_SOURCE_DIR` paths, or use installed packages. The optional device bridge additionally needs CyAudioCore. Configuration does not download dependencies.

```sh
git clone https://github.com/MrMybal/CyRTC.git
cd CyRTC
cmake --preset portable -G Ninja
cmake --build --preset portable
ctest --preset portable
cmake --install build/portable --config Release --prefix build/install
```

This portable build disables external codecs, devices and native capture. Use `core` for Core only, `release` for available optional libraries, or `production` to require Opus, SpeexDSP, libyuv and OpenH264. The preset name does not indicate release maturity. Run Ninja in a configured compiler environment; Windows also supports the Visual Studio 2022 generator.

`CYRTC_WITH_OPUS`, `CYRTC_WITH_SPEEXDSP`, `CYRTC_WITH_LIBYUV`, `CYRTC_WITH_OPENH264` and `CYRTC_WITH_PIPEWIRE` accept `AUTO`, `ON` or `OFF`. Without Opus, mu-law remains available. Portable NLMS and conversion remain available without SpeexDSP/libyuv. Video needs OpenH264 or a custom codec.

See the [build guide](Documentation/Documentation.html#/en/getting-started), [platform setup](Documentation/Documentation.html#/en/platforms) and [call integration](Documentation/Documentation.html#/en/sessions). After downloading the repository, open `Documentation/Documentation.html` directly for the complete offline manual. GitHub displays HTML source rather than running the reader.

For a first working call, follow the [synthetic audio tutorial](Documentation/Documentation.html#/en/quickstart/goal), then use the audio/video integration guides. The [troubleshooting guide](Documentation/Documentation.html#/en/troubleshooting/first-checks) pairs each symptom with checks, a remedy and an expected result. The manual includes guided reading paths, section search, architecture diagrams and an explorable call lifecycle graph.

---

## License

CyRTC's original code uses the [MIT license](LICENSE). Dependencies retain their own terms. Preserve complete notices when distributing linked code.

| Library · source | License · terms | Use / scope |
| --- | --- | --- |
| [CyTransport](https://github.com/MrMybal/CyTransport) | [MIT](https://github.com/MrMybal/CyTransport/blob/main/LICENSE) | Transport contract and test-only Loopback backend |
| [CyDSP](https://github.com/MrMybal/CyDSP) | [MIT](https://github.com/MrMybal/CyDSP/blob/main/LICENSE) | Audio blocks, SPSC queues and mixing |
| [CyAudioCore](https://github.com/MrMybal/CyAudioCore) | [MIT](https://github.com/MrMybal/CyAudioCore/blob/main/LICENSE) | Optional Core/Devices bridge; retain its private dependency notices |
| [Opus](https://opus-codec.org/) | [BSD-3-Clause](third_party/licenses/opus.txt) | Optional audio codec; patent notice included |
| [SpeexDSP](https://github.com/xiph/speexdsp) | [BSD-3-Clause](third_party/licenses/speexdsp.txt) | Optional echo cancellation |
| [libyuv](https://chromium.googlesource.com/libyuv/libyuv/) | [BSD-3-Clause](third_party/licenses/libyuv.txt) | Optional conversion/scaling; patent grant included |
| [OpenH264](https://github.com/cisco/openh264) | [BSD-2-Clause](third_party/licenses/openh264.txt) | Optional video codec; copyright terms and H.264 patent coverage are separate |
| [PipeWire](https://pipewire.org/) | [MIT](https://gitlab.freedesktop.org/pipewire/pipewire/-/blob/master/LICENSE) | Optional Linux capture; retain the installed package notices |
| [CyDoc 0.2.0](https://github.com/MrMybal/CyDoc) | [MIT](Documentation/DocData/CyDoc.LICENSE.txt) | Offline documentation reader, including the graph module; bundled notices in `Documentation/DocData/` |

See [dependency provenance and full notices](third_party/README.md). OS SDKs are external platform requirements. This table indexes licenses without replacing distribution notices.

## References and links

- [Offline manual](Documentation/Documentation.html#/en/overview)
- [First audio call](Documentation/Documentation.html#/en/quickstart/goal)
- [Troubleshooting](Documentation/Documentation.html#/en/troubleshooting/first-checks)
- [Version notes](VERSION.md)
- [Headless audio example](examples/loopback_audio.cpp)
- [Issues](https://github.com/MrMybal/CyRTC/issues)
