---
id: video
title: Capture and render video
description: Supply frames, select capture sources and consume borrowed decoded images.
section: Manual
parent: sessions
order: 4
previous: audio#clock
next: platforms#capture
kind: guide
revision: 2
---

## Configure the pipeline {#configure}

Include `CyRTC/Video/VideoPipeline.hpp` and link `CyRTC::Video`. Create a pipeline, check its result, attach sessions and install `VideoPipelineCallbacks` before starting. Supply `IVideoCodec` implementations or build with OpenH264. A portable converter alone does not provide a video codec.

To use native capture, include `CyRTC/Video/Capture.hpp`. Query `isCaptureSupported`, enumerate devices when applicable, create a screen or camera source with the appropriate options, and pass it to `setCaptureSource`. Enumeration/support do not imply permission has been granted. The [platform guide](doc:platforms#capture) explains host responsibilities.

## Supply application frames {#submit}

Call `submitFrame(VideoFrameView)` when the host already owns capture. Frame views describe format, dimensions, strides and borrowed planes; keep the input valid for the call. Capture/submitted frames are copied into a bounded latest-frame slot. Under load, a newer frame replaces the pending older frame instead of building unbounded latency.

The worker converts/scales per negotiated stream, applies bitrate and key-frame changes, encodes and sends the complete access unit through session fragmentation. libyuv provides conversion and bilinear scaling when available. The portable scaler uses nearest-neighbor sampling. Consult the public frame types for supported layouts and strides.

## Render decoded frames {#render}

`VideoPipelineCallbacks::onRemoteVideoFrame` receives a peer ID and a borrowed `VideoFrameView` on the video worker. Copy pixels or complete an upload before returning: the planes expire on callback return. Queue UI rendering on the host's chosen thread. Set `VideoPipelineConfig::outputFormat` to `PixelFormat::RGBA` when an RGBA callback representation is needed; the default is I420.

The receiver buffers short reordering, discards unusable delta frames after gaps and requests an IDR at a bounded frequency. Playout follows the session's audio anchor while fresh, then its own video cadence. `stats()` exposes submitted, dropped, encoded and decoded frames and codec errors.

## Change or stop capture {#stop}

Serialize source replacement and lifecycle calls on a control thread. Do not stop/destroy the pipeline or capture source from its callback thread. Stop and release host capture resources in their required order; Android must release its VirtualDisplay before source stop. `requestKeyFrame()` asks the local encoder for a key frame, while `RtcSession::requestKeyFrame()` requests one from the remote sender.
