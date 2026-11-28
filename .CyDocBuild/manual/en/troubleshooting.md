---
id: troubleshooting
title: Troubleshoot a call
description: Check a symptom, apply a remedy and recognize the expected result.
section: Manual
parent: overview
order: 5.5
previous: platforms#capture
next: reference#api
revision: 1
---

## Start with a small check {#first-checks}

Record the failing `Result<T>` or `Status` before changing configuration. Check `RtcSession::state()` and `stats()`, then the pipeline's counters. Compare both endpoints' enabled codecs and negotiated parameters. Keep UI updates outside media callbacks.

Run the [synthetic audio tutorial](doc:quickstart#run) first when separating application/device problems from session problems. It needs neither physical capture nor a remote service. Follow the symptom below; change one cause at a time and repeat the same check.

## Configuration, missing example or link failure {#build-link}

**Check:** read the first CMake or linker error. Are CyTransport/CyDSP discoverable? Does the consumer use the correct ABI and build runtime? Is the missing library forced to `ON`, or is an Audio/Video component disabled? The tutorial target also needs `CyTransport::Loopback` and examples enabled.

**Remedy:** provide existing targets, source-directory hints or installed dependency prefixes as described in [build and integrate](doc:getting-started#requirements). Use `portable` for the initial audio tutorial; use `production` only with its required codecs. Install equivalent dependencies for an installed static consumer. If the dependency layout changed, configure a fresh build directory rather than reusing incompatible objects.

**Expected result:** CMake reports the intended modules and codec choices, and the selected executable links without unresolved symbols.

## Negotiation fails or never connects {#negotiation}

**Check:** confirm that the transport peer is connected, the answerer registered `kProtocolId` before listening, and both retained pipelines were attached before session start. Inspect `onStateChanged` and `onNegotiated`. At least one media kind must have a common codec.

**Remedy:** follow the [offer/answer order](doc:sessions#negotiate), check each return value, retain the accepted session and agree on the same datagram channel at both endpoints. Give simultaneous calls on a shared peer distinct channels.

**Expected result:** each side reaches `Connected` and exposes compatible negotiated parameters. A failure instead reaches `Closed` with an error to handle.

## Audio is silent {#silent-audio}

**Check:** have the worker and session started? Is local transmission muted? For host-owned audio, is one callback feeding planar blocks at 48 kHz? Does `framesDecoded` increase, or does `renderUnderruns` increase while data is missing?

**Remedy:** set `useDevices=false` for an existing engine, clear or populate its render output before `processAudio`, and keep feeding capture/render blocks from one callback thread. Use [the callback contract](doc:audio#callback). For device mode, check selected IDs and host permission separately.

**Expected result:** decoded frames increase and the host output contains the remote contribution. The synthetic tutorial reports positive output energy but deliberately plays no sound.

## Echo remains or audio drops {#echo-dropouts}

**Check:** is the AEC reference the actual summed output heard by the microphone? Are `tailMs`/`referenceDelayMs` appropriate? Inspect `captureBlocksDropped` and `renderUnderruns`; distinguish capture overload from missing received data.

**Remedy:** enable echo cancellation, provide the actual render reference and tune the [echo settings](doc:audio#echo) for the hardware path. Prefer SpeexDSP for difficult echo/double-talk. Keep codec/network operations and blocking work off the host audio callback.

**Expected result:** echo is reduced in the same acoustic setup and overload counters stop increasing under the intended workload. The portable fallback does not guarantee cancellation for every room or device.

## No video or a frozen image {#video}

**Check:** are OpenH264 or matching custom codecs present on both endpoints? Is a source started or is the host submitting frames? Compare `framesSubmitted`, `framesEncoded`, `framesDecoded`, session loss and key-frame counters.

**Remedy:** first confirm codec negotiation, then supply valid frame layouts/strides through the [video pipeline](doc:video#submit). After network loss, keep reliable signalling available so the receiver can request an IDR. Check bitrate and the peer's datagram capacity. Copy/upload borrowed decoded planes before callback return.

**Expected result:** encode/decode counters advance and the image updates again after a usable key frame. Do not retain a frame view after its callback.

## Capture is unavailable or permission is denied {#capture}

**Check:** was native capture compiled, and does `isCaptureSupported` report the requested kind? A support result or enumeration does not grant OS permission. On Linux, screen/window enumeration may be empty because the portal chooses the target.

**Remedy:** follow [platform capture setup](doc:platforms#capture). The host obtains consent, passes PipeWire its owned descriptor/node ID, or connects Android's borrowed surface to a VirtualDisplay. Handle revocation in the application's lifecycle.

**Expected result:** source startup succeeds and frame-submission counters advance. An unsupported backend requires a compatible host capture source or target build; repeated permission requests cannot add a missing backend.

## Stop hangs or destruction is unsafe {#shutdown}

**Check:** is stop/destruction being called from a pipeline or capture callback? Does the host still call `processAudio` while its pipeline is stopping?

**Remedy:** send a stop request to an external control thread, stop the host callback, close the session and stop workers there. On Android, release the VirtualDisplay before stopping its capture source. See [lifetime and threading](doc:sessions#lifetime).

**Expected result:** workers join and objects can be released after callbacks have ceased, without waiting for their own callback thread.

## Offline manual shows a blank page or missing graph {#manual}

**Check:** is the complete `Documentation/` directory present beside `Documentation.html`, including `DocData/data.js`, `viewer.js`, `viewer.css`, assets and `media-graph.js`? Does the runtime allow local JavaScript? The reader cannot execute inside GitHub's HTML source view.

**Remedy:** restore the complete exported folder and open `Documentation.html` directly in a runtime that supports local files. Do not move individual scripts or add a server to repair missing files. Use the graph's text view to read its nodes and connections, and the search filters to distinguish guides from API entries.

**Expected result:** the page tree, English/French selector, section search and call lifecycle graph are available without a network connection.

## Report a reproducible problem {#report}

Include the target platform, selected modules/codecs, failing status, relevant counters and a small reproducer in the [project tracker](https://github.com/MrMybal/CyRTC/issues). Separate a synthetic result from physical-device behavior. Remove credentials and personal capture data before sharing a report.
