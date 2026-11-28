---
id: audio
title: Integrate audio
description: Feed host audio, select codecs and tune echo cancellation.
section: Manual
parent: sessions
order: 3
previous: sessions#negotiate
next: video#configure
kind: guide
revision: 2
---

## Configure the pipeline {#configure}

Include `CyRTC/Audio/AudioPipeline.hpp` and link `CyRTC::Audio`. `AudioPipeline::create(config)` returns a result containing a shared pipeline. Check it, attach each session with `attach`, then start the worker. Empty codec configuration selects available built-in codecs; provide `IAudioCodec` implementations to override that list.

Set `AudioPipelineConfig::useDevices=false` when the host owns audio. With the CyAudioCore bridge enabled, device mode opens the configured input/output IDs through Core/Devices. Device access and permissions must be available on the target. Host-owned mode also works when the bridge is compiled out.

## Feed an existing audio callback {#callback}

Run at 48 kHz and call `processAudio(capture, render)` from one audio callback thread, using planar `cydsp::AudioBlock` views. Arbitrary callback frame counts are accepted. The pipeline averages capture channels to mono and adds received mono audio to every host output channel. Clear or populate the host render buffer before calling it: the echo reference includes that actual summed output.

The callback uses preallocated blocks and SPSC queues. It performs no codec/network calls or application callbacks. The worker performs AEC on 480-sample/10 ms blocks and encodes two blocks per mono 20 ms network frame. Do not call `processAudio` concurrently from multiple producers. On overload, capture blocks are dropped; on render starvation, the remote contribution is silent. Inspect `captureBlocksDropped` and `renderUnderruns` in `stats()`.

```diagram
{"type":"flow","title":"Keep processing off the audio callback","description":"The top row sends microphone blocks to the worker. The bottom row returns decoded remote audio to the host output. SPSC queues separate the callback from codec and network work.","nodes":[{"id":"capture","label":"Host callback: capture + render reference","x":20,"y":20},{"id":"capture-queue","label":"SPSC capture queue","x":340,"y":20},{"id":"send","label":"Worker: AEC + encode + send","x":660,"y":20},{"id":"decode","label":"Worker: receive + decode + mix","x":660,"y":180},{"id":"render-queue","label":"SPSC render queue","x":340,"y":180},{"id":"render","label":"Host callback: add remote audio","x":20,"y":180}],"edges":[{"from":"capture","to":"capture-queue","label":"10 ms"},{"from":"capture-queue","to":"send"},{"from":"decode","to":"render-queue"},{"from":"render-queue","to":"render"}]}
```

## Echo cancellation and codecs {#echo}

Enable `echoCancellation` and tune `EchoCancellerConfig::tailMs` and `referenceDelayMs` for the real capture/render path. SpeexDSP is selected when available; portable NLMS is the fallback. NLMS has higher CPU cost and handles complex echo/double-talk less robustly. A custom `IEchoCanceller` must be owned exclusively by one pipeline worker.

Opus uses mono 48 kHz, 20 ms frames, packet-loss concealment and in-band FEC. The built-in mu-law codec permits audio without external codec libraries. A session needs a codec shared by both endpoints. Network stereo negotiation and device-rate resampling are not provided.

Each participant has its own codec state and jitter buffer. The worker mixes received participants with CyDSP vector operations and limits the sum to [-1, 1]. `setMuted(true)` controls local microphone transmission. Use session media-state signalling separately when the remote UI must show mute status.

## Synchronize audio and video {#clock}

Use the same `MediaClock` for an endpoint's audio and video pipelines; the process clock is the default. Capture sample count anchors sender time. Decoded audio and estimated render queue latency anchor receiver playout. This estimates synchronization without precise DAC timestamps or long-term drift resampling. Stop the host callback before stopping or destroying its pipeline.
