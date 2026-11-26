---
id: overview
title: CyRTC
description: Add real-time audio and video calls to a C++20 application.
section: Manual
order: 0
revision: 1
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

## Start a call {#start}

1. [Build the required targets](doc:getting-started#build).
2. [Register the answering protocol handler and create a session](doc:sessions#negotiate).
3. Attach [audio](doc:audio#configure) and/or [video](doc:video#configure) before starting negotiation.
4. Observe state and media callbacks, then [stop the call on a control thread](doc:sessions#lifetime).

The source example `examples/loopback_audio.cpp` connects two synthetic audio endpoints without opening devices. For capture, read the [platform requirements](doc:platforms#capture) before requesting permissions.

## Integration boundaries {#limits}

CyRTC uses its own `cyrtc/1.0` signalling and datagram format. It is not interoperable with WebRTC/RTP. Transport security, connectivity and permission dialogs belong to the application and its selected transport backend.

The built-in audio path is mono 48 kHz with 20 ms network frames. A/V synchronization estimates render latency; it does not measure exact DAC presentation times or resample to correct long-term device drift. API/ABI stability is not promised across 0.x minor releases. Rebuild consumers together with the static libraries.

See [troubleshooting and public API entry points](doc:reference#diagnose) and [licenses](doc:licenses#components).
