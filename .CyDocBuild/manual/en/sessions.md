---
id: sessions
title: Connect and manage a call
description: Negotiate media, retain objects and handle call state safely.
section: Manual
parent: overview
order: 2
revision: 1
---

## Negotiate media {#negotiate}

Register a protocol handler for `cyrtc::kProtocolId` (`cyrtc/1.0`) on the answering CyTransport backend before listening. In that handler, call `RtcSession::answer(peer, stream)`, attach the pipelines, install callbacks and start the session. Keep the accepted session alive beyond the handler's return.

The caller receives a connected `cytransport::IPeerSession`, calls `RtcSession::offer(peer)`, attaches the pipelines, installs callbacks and starts the call. Check every `Result<T>` and `Status` before accessing a result. This excerpt assumes `peer` is connected and `audio` is a retained AudioPipeline:

```cpp
auto result = cyrtc::RtcSession::offer(peer);
if (!result) return;
auto call = *result;
if (!audio->attach(call)) return;
if (!audio->start()) return;
if (!call->start()) {
    audio->stop();
    return;
}
// Retain call and audio in the application's call controller.
```

States progress from `New` through `Negotiating` to `Connected`, then `Closed`. `RtcSessionCallbacks::onNegotiated` exposes selected parameters; `onStateChanged` supplies the state and error. Each media kind selects a common codec and compatible limits. At least one common kind is required. Media cannot be sent before the session is connected.

## Lifetime and threading {#lifetime}

Sessions weakly reference media handlers. Retain pipelines and sessions until the call ends. A session retains its transport peer; closing the RTC call leaves that peer available. Allocate an agreed, distinct `RtcSessionConfig::datagramChannel` for each simultaneous RTC call on the same peer, because a peer's datagram handler is exclusive per channel.

Callbacks must return promptly and should not throw. Session events normally run on the transport backend thread; a locally caused state change may run on the calling thread. Video bitrate changes run on the sending thread. Marshal UI work to the application's UI thread.

Serialize start, stop, destruction and capture replacement on an external control thread. Stop the host audio callback before stopping its pipeline. Do not stop or destroy a pipeline/capture source from its own callback: stopping joins worker threads. Close the call, stop the pipelines, release capture resources and then release retained objects according to the host's lifecycle.

## Media state and diagnostics {#state}

`AudioPipeline::setMuted` controls local microphone transmission. `RtcSession::setLocalMediaState` tells the remote application about mute/camera state; it is informational and does not itself stop capture. Listen through `onRemoteMediaState` to update the remote UI.

Use `RtcSession::stats()` for loss, malformed packets, dropped frames, target video bitrate and link metrics. Media is not retransmitted. Audio uses jitter buffering, PLC/FEC when the codec supports it, and video requests key frames after broken reference chains. Fragmentation follows the peer's current datagram budget. See [diagnostics](doc:reference#diagnose).
