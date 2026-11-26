# CyRTC 0.1.0

**IN DEVELOPMENT · source distribution**

## Available behavior

- Core sessions negotiate audio/video over CyTransport and packetize media within the peer's MTU budget.
- Audio provides jitter buffering, PLC/FEC, mono 48 kHz mixing, 10 ms echo cancellation and 20 ms codec frames.
- Video provides conversion/scaling, OpenH264, timed playout, key-frame recovery and native capture interfaces.
- CMake exports static Core, Audio and Video targets, optional dependencies and a headless integration example.

## Known limitations

- API/ABI stability is not promised across 0.x minor versions.
- The audio pipeline has no stereo network negotiation, device-rate resampling or drift-compensating resampling. A/V timing estimates render latency rather than exact DAC timestamps.
- Optional dependencies may be absent in AUTO mode. Video requires OpenH264 or an application-supplied codec. Portable scaling uses nearest-neighbor; NLMS has higher CPU cost and less robust echo/double-talk handling than SpeexDSP.
- The host owns transport security, connectivity and capture consent. Each simultaneous call sharing a peer requires its own agreed datagram channel. CyRTC is not interoperable with WebRTC/RTP and does not retransmit media.
- Windows and Linux have native build coverage; Android has cross-build coverage. macOS requires native compilation validation. Physical device/capture behavior and permission flows require validation on each target.
- OpenH264 copyright licensing and H.264 patent coverage are distinct; use the terms of the exact distributed artifact.

No bug-by-bug list or binary release is published for this source version. Report reproducible problems through the [issue tracker](https://github.com/MrMybal/CyRTC/issues). See the [manual](Documentation/Documentation.html#/en/overview) for integration contracts and platform requirements.
