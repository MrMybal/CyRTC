---
id: sessions
title: Connect and manage a call
description: Negotiate media, retain objects and handle call state safely.
section: Manual
parent: overview
order: 2
previous: quickstart#run
next: audio#configure
kind: guide
revision: 2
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

## Explore the normal call path {#lifecycle-map}

Select a node to see its role and open the matching guide. The graph starts in reading mode so scrolling still moves the page. Use **Explore graph** for panning/zooming, or **Text view: nodes and connections** to read and filter the same relationships. This is the normal setup path; failures can close a session before it reaches `Connected`.

```graph
{"id":"call-lifecycle","title":"From connected peer to closed call","nodes":[{"id":"peer","title":"Connected peer","description":"Supply an authenticated CyTransport peer. The answerer registered kProtocolId before listening.","x":0,"y":0,"outputs":[{"id":"next","label":"Next","type":"exec"}],"link":"doc:sessions#negotiate"},{"id":"session","title":"Create offer / answer","description":"Check the creation result and retain the RTC session.","x":290,"y":0,"inputs":[{"id":"in","label":"In","type":"exec"}],"outputs":[{"id":"next","label":"Next","type":"exec"}],"link":"doc:sessions#negotiate"},{"id":"attach","title":"Attach media handlers","description":"Retain audio/video pipelines and attach them before negotiation starts.","x":580,"y":0,"inputs":[{"id":"in","label":"In","type":"exec"}],"outputs":[{"id":"next","label":"Next","type":"exec"}],"link":"doc:audio#configure"},{"id":"start","title":"Start workers and session","description":"Check start results. The session moves from New to Negotiating.","x":580,"y":210,"inputs":[{"id":"in","label":"In","type":"exec"}],"outputs":[{"id":"next","label":"Next","type":"exec"}],"link":"doc:sessions#negotiate"},{"id":"connected","title":"Connected","description":"Compatible media was negotiated. Feed host audio/frames and observe counters.","x":290,"y":210,"inputs":[{"id":"in","label":"In","type":"exec"}],"outputs":[{"id":"next","label":"Next","type":"exec"}],"link":"doc:audio#callback"},{"id":"closed","title":"Close, then stop","description":"Stop host callbacks and release capture resources in platform order; close and stop from a control thread.","x":0,"y":210,"inputs":[{"id":"in","label":"In","type":"exec"}],"link":"doc:sessions#lifetime"}],"links":[{"from":["peer","next"],"to":["session","in"]},{"from":["session","next"],"to":["attach","in"]},{"from":["attach","next"],"to":["start","in"]},{"from":["start","next"],"to":["connected","in"]},{"from":["connected","next"],"to":["closed","in"]}]}
```
