---
id: reference
title: Public API and wire contracts
description: Find public entry points, timing contracts and links to symptom-based help.
section: Manual
parent: overview
order: 6
previous: troubleshooting#first-checks
next: licenses#components
kind: api
revision: 2
---

## Public API entry points {#api}

All library types are in namespace `cyrtc`; public headers do not expose native SDK or codec headers. Include `CyRTC/CyRTC.hpp` for the Core umbrella, then the selected pipeline headers.

| Header | Main interfaces |
| --- | --- |
| `CyRTC/Core/RtcSession.hpp` | `RtcSession::offer`, `answer`, `start`, `close`, `setCallbacks`, `stats`; media handlers and call state |
| `CyRTC/Core/Result.hpp` | `Result<T>`, `Status`, `RtcError`; inspect failure before dereferencing |
| `CyRTC/Core/IAudioCodec.hpp`, `IVideoCodec.hpp`, `IEchoCanceller.hpp` | Custom codec and echo cancellation contracts |
| `CyRTC/Core/VideoFrame.hpp`, `MediaClock.hpp` | Borrowed frame layouts and media time |
| `CyRTC/Audio/AudioPipeline.hpp` | `AudioPipeline::create`, `attach`, `start`, `processAudio`, `setMuted`, `stop`, `stats` |
| `CyRTC/Video/VideoPipeline.hpp` | `VideoPipeline::create`, `attach`, `setCaptureSource`, `submitFrame`, `setCallbacks`, `start`, `stop`, `stats` |
| `CyRTC/Video/Capture.hpp` | `isCaptureSupported`, `enumerateCaptureDevices`, `createScreenCaptureSource`, `createCameraCaptureSource`, `androidCaptureSurface` |

Creation returns `Result<std::shared_ptr<...>>`; lifecycle and submission methods returning `Status` report errors without requiring exceptions. Consult the installed headers for complete signatures, option defaults, buffer ownership and thread contracts. Custom media handlers must not block their transport callbacks.

## Diagnose a call {#diagnose}

Use the [troubleshooting guide](doc:troubleshooting#first-checks) for checks, remedies and expected results. This index keeps the common symptoms close to the API reference.

| Symptom | Check |
| --- | --- |
| [Negotiation fails](doc:troubleshooting#negotiation) | Registered protocol handler, connected peer, handlers attached before start, at least one common codec |
| [Audio is silent](doc:troubleshooting#silent-audio) | 48 kHz host callback, pipeline started, mute state, decoded counters, output buffer setup and render underruns |
| [Echo remains](doc:troubleshooting#echo-dropouts) | Actual summed render reference, hardware delay/tail settings, SpeexDSP availability, acoustic path |
| [No video codec](doc:troubleshooting#video) | OpenH264 linked or a compatible custom codec configured on both endpoints |
| [Video freezes after loss](doc:troubleshooting#video) | Dropped-frame/key-frame counters, reliable signalling health, bitrate target and transport datagram capacity |
| [Capture unsupported or denied](doc:troubleshooting#capture) | Native capture enabled, runtime availability, host permissions/portal descriptor, source error |
| [Callback pixels become invalid](doc:troubleshooting#video) | Borrowed frame copied/uploaded before returning; no view retained beyond the callback |
| [Stop hangs](doc:troubleshooting#shutdown) | Stop/destruction called from an external control thread, host audio callback already stopped |
| [Installed target fails to link](doc:troubleshooting#build-link) | Matching ABI/build runtime and all dependency install prefixes/notices available |

## Timing and packet contracts {#wire}

The media timebase is 48,000 ticks per second. Media datagrams use a 10-byte header, or 14 bytes when fragmented, with network-byte-order sequence, timestamp and frame fields. Fragmentation queries the peer's current MTU budget. Reassembly bounds pending memory and expires incomplete frames. Local counters unwrap wire sequence/timestamp wraparound.

Receiver reports and transport link metrics drive video bitrate adaptation, including relayed-link caps. This private wire format is intended for matching CyRTC versions. It provides no RTP/WebRTC compatibility or independent authentication/encryption layer.

For a reproducible integration example, build `examples/loopback_audio.cpp`. Report issues with the selected build options, target platform and minimal reproducer through the [project tracker](https://github.com/MrMybal/CyRTC/issues); avoid including credentials or personal capture data.
