---
id: overview
title: CyRTC
description: Add real-time audio and video calls to a C++20 application.
section: Manual
order: 0
previous:
next: getting-started#requirements
revision: 2
---

## Choose your integration {#integration}

CyRTC 0.1.0 is a C++20 library in development for applications using CyTransport. It adds call negotiation, media packetization, adaptive playout and optional audio/video pipelines. Supply a connected, authenticated transport peer and retain the session and pipelines for the call's lifetime.

| Target | Use |
| --- | --- |
| `CyRTC::Core` | Sessions, negotiation, clocks, jitter buffers, fragmentation and custom media handlers; depends on CyTransport |
| `CyRTC::Audio` | Host or CyAudioCore audio, CyDSP queues/mixing, Opus and echo cancellation; depends on Core and CyDSP |
| `CyRTC::Video` | Conversion/scaling, OpenH264, native capture and decoded-frame callbacks; depends on Core |
| `CyRTC::CyRTC` | Aggregate of the enabled targets |

Use Core when the application already owns its media stack. Add Audio and Video to use the supplied workers. Optional dependencies determine which codecs and capture backends are available; a successful minimal build does not provide H.264 automatically.

```diagram
{"type":"flow","title":"Where CyRTC fits","description":"The host supplies devices or frames. The pipelines process media; Core negotiates and packetizes it; CyTransport carries it to the other endpoint. The receive path follows the reverse direction.","nodes":[{"id":"host","label":"Host audio / video","x":20,"y":20,"link":"doc:audio#callback"},{"id":"pipelines","label":"Audio / Video workers","x":400,"y":20,"link":"doc:video#configure"},{"id":"core","label":"CyRTC Core","x":400,"y":155,"link":"doc:sessions#negotiate"},{"id":"transport","label":"CyTransport peer","x":20,"y":155,"link":"doc:reference#wire"}],"edges":[{"from":"host","to":"pipelines","label":"Frames"},{"from":"pipelines","to":"core","label":"Encoded media"},{"from":"core","to":"transport","label":"Datagrams"}]}
```

## Start a call {#start}

Start with the [first audio call tutorial](doc:quickstart#goal) to compile and run a call using synthetic audio. It needs no microphone, camera or remote service.

| Your task | Start here |
| --- | --- |
| Choose dependencies or install the library | [Build and integrate](doc:getting-started#requirements) |
| Add a call to an existing transport peer | [Session lifecycle](doc:sessions#negotiate) |
| Feed an existing audio engine | [Host audio callback](doc:audio#callback) |
| Capture or display video | [Video integration](doc:video#configure), then [platform permissions](doc:platforms#capture) |
| Resolve an error or missing media | [Troubleshooting](doc:troubleshooting#first-checks) |

The previous/next links follow this learning path: build, first call, sessions, audio, video, platform setup, troubleshooting and reference. The page tree groups related topics independently. Use Ctrl+K to search; a result can open the exact matching section.

The source example `examples/loopback_audio.cpp` connects two synthetic audio endpoints without opening devices. For capture, read the [platform requirements](doc:platforms#capture) before requesting permissions.

## Integration boundaries {#limits}

CyRTC uses its own `cyrtc/1.0` signalling and datagram format. It is not interoperable with WebRTC/RTP. Transport security, connectivity and permission dialogs belong to the application and its selected transport backend.

The built-in audio path is mono 48 kHz with 20 ms network frames. A/V synchronization estimates render latency; it does not measure exact DAC presentation times or resample to correct long-term device drift. API/ABI stability is not promised across 0.x minor releases. Rebuild consumers together with the static libraries.

See [troubleshooting](doc:troubleshooting#first-checks), [public API entry points](doc:reference#api) and [licenses](doc:licenses#components).
