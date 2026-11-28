# Architecture and contracts

For a guided introduction, use the [manual overview](../Documentation/Documentation.html#/en/overview/integration), the [call lifecycle graph](../Documentation/Documentation.html#/en/sessions/lifecycle-map?media=call-lifecycle) and the [audio callback diagram](../Documentation/Documentation.html#/en/audio/callback). This page retains the detailed developer contracts.

CyRTC has no UI, transport security implementation or hidden network backend. The host passes an authenticated, connected `cytransport::IPeerSession`. Session and media operations return `cyrtc::Status`/`Result<T>`; callbacks should not throw and must return promptly.

## Modules

| Target | Responsibilities | Public dependencies |
| --- | --- | --- |
| `CyRTC::Core` | Session, capabilities/signalling, packetization, reassembly, clocks, jitter, bitrate, abstract media interfaces | CyTransport contract |
| `CyRTC::Audio` | CyAudioCore device bridge, host callback, CyDSP SPSC/mixing, Opus, AEC | Core, CyDSP |
| `CyRTC::Video` | Frame conversion, OpenH264, capture, decode/playout worker | Core |
| `CyRTC::CyRTC` | Aggregate of the enabled modules | Enabled targets above |

Private codec classes/implementation pointers hide the external ABIs. Native SDK headers are restricted to `src/Video/capture/<platform>`. The interface is C++20, not an ABI-stable plugin boundary; rebuild consumers and static archives together after API changes.

## Session lifetime and signalling

The offerer opens a reliable stream with protocol id `cyrtc/1.0`. The answerer receives it from its registered protocol handler. Attach the audio/video handlers before starting either side. Only codecs both endpoints support are selected; each media kind can be absent. The call needs at least one common media kind.

Signalling messages contain a type byte, a big-endian 16-bit body length and the body. The offer contains versioned capability lists (maximum 32 entries per kind). The answer contains the selected codec/payload type and the tightest limits. Other messages request a video key frame, publish mute/camera state or end the call. This is an internal protocol for matching CyRTC versions, not SDP.

Sessions weakly reference media handlers. Transport callbacks weakly reference the RTC session. The host must retain its pipelines and sessions for the whole call. A session retains its transport peer; closing/destroying the RTC session does not close that peer. It clears only its chosen datagram channel. Allocate a different channel for every simultaneous call sharing one peer.

## Media wire format

Every integer uses network byte order. Header lengths are 10 bytes for an unfragmented packet and 14 for a fragment.

| Offset | Size | Field |
| --- | --- | --- |
| 0 | 1 | Version, kind (audio/video/feedback), key-frame and fragmentation bits |
| 1 | 1 | Negotiated payload type |
| 2 | 2 | Packet sequence number, per media kind |
| 4 | 4 | Timestamp in the shared 48,000-tick/s media timebase |
| 8 | 2 | Frame number, per media kind |
| 10 | 2 | Fragment index, only when fragmented |
| 12 | 2 | Fragment count, only when fragmented |

Packet sequences, frame numbers and timestamps unwrap to signed 64-bit positions locally. Fragmentation reads `maxDatagramSize()` for every frame, including after a path-MTU change. Reassembly bounds pending frames/bytes and expires incomplete pictures. It rejects inconsistent fragment metadata and duplicate completions. It does not retransmit media; audio uses PLC/FEC and video repairs its reference chain with an IDR requested over the reliable stream.

Receiver reports encode loss ratios, audio jitter and dropped video frames. Bitrate adaptation samples `LinkMetrics` on the video send path. It uses both reported and local loss, reduces the target under congestion, respects estimated bandwidth, and caps relayed traffic. Pipelines apply changes on the next encoding iteration.

## Audio ownership and timing

```text
CyAudioCore / host callback                      Audio worker
capture + ACTUAL summed render -> CyDSP SPSC -> 10 ms AEC -> 20 ms encode -> sessions
sum host output + remote mono  <- CyDSP SPSC <- mix <- PLC/FEC/decode <- jitter <- sessions
```

The callback accepts arbitrary frame counts at 48 kHz, averages capture to mono, adds remote mono output to every host render channel, and accumulates 480-sample capture/reference blocks. Its state is single-producer/single-consumer: do not call `processAudio` from two threads. Block storage is allocated before start. Overload drops capture blocks; render starvation emits silence for the remote contribution. The callback never performs codec/network calls, takes a mutex, allocates or invokes application code.

The audio worker serializes AEC and codecs. Two 10 ms microphone blocks form one 20 ms frame. Each session owns its own encoder/decoder and jitter buffer. The worker mixes participants using CyDSP vector operations and limits the final sum to [-1, 1]. Network callbacks only copy received encoded frames into a participant's bounded jitter buffer, with a worker/network mutex outside the hardware callback.

Opus uses mono 48 kHz/20 ms with in-band FEC and PLC. The optional SpeexDSP backend removes echo using the actual render reference; the portable fallback estimates an echo path with NLMS. The fallback is useful for tests and simple paths, with greater CPU cost and less robust double-talk handling than a production frequency-domain AEC. Tune `tailMs`/`referenceDelayMs` for the hardware path. A shared custom canceller requires exclusive ownership by one pipeline worker.

Microphone sample counts anchor the local sender clock. Audio and video pipelines of one endpoint must share that clock (the process clock is the default). The receiver anchors each session's playout clock from decoded audio and estimated queued render latency. Video uses that clock while its audio anchor is fresh, then falls back to its own timestamp cadence. Device latency and worker scheduling add synchronization uncertainty; this release does not measure DAC presentation timestamps or perform drift-compensating resampling.

## Video ownership and callbacks

Capture callbacks copy frames into a bounded latest-frame slot. Under load, the newest capture replaces the older pending one. The video worker converts/scales separately for each negotiated stream, applies bitrate/key-frame requests and sends a full encoded access unit through session fragmentation.

Received complete frames enter the per-session video jitter buffer. It waits briefly for reordering, discards undecodable delta pictures after a gap, requests IDR at a bounded frequency and releases pictures against audio time. Decoding and `onRemoteVideoFrame` run on the video worker. The borrowed planes are valid only until callback return. Copy pixels or upload them before returning, and schedule actual UI rendering on the host's chosen thread.

Callbacks run outside pipeline locks. They may replace callback handlers or submit a frame, but must not stop/destroy the pipeline or capture source from their own callback thread. Stop/destruction joins the worker; joining oneself is invalid. Lifecycle and capture replacement belong to an externally serialized control thread. For host-owned audio, stop its callback before stopping/destroying the pipeline.

## Native capture boundaries

Windows uses DXGI desktop duplication for displays, WGC for windows and Media Foundation for cameras. Linux cameras use V4L2 memory-mapped buffers; PipeWire receives portal-authorized mapped-memory frames. macOS uses ScreenCaptureKit and AVFoundation behind Objective-C++. Android uses a Camera2 image reader and a separate MediaProjection image-reader surface.

The host owns consent and platform lifecycle. PipeWire receives a portal descriptor; Android receives a host-created VirtualDisplay. Supported format and cursor behavior vary by platform; see each backend's implementation comments and public `Capture.hpp`. A backend compiled successfully still requires hardware/OS permission validation on the target system.
