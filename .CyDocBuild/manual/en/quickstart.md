---
id: quickstart
title: Run your first audio call
description: Build and run two synthetic audio endpoints before adding devices or video.
section: Manual
parent: getting-started
order: 1.5
previous: getting-started#build
next: sessions#negotiate
revision: 1
---

## Goal and prerequisites {#goal}

Run the existing `cyrtc_loopback_audio` example. It connects two endpoints inside one process, sends a generated tone and measures received audio. Success means decoded frames and positive output energy; it does not play sound or test a physical device.

Have a C++20 compiler, CMake 3.24+, Ninja, and discoverable CyTransport/CyDSP dependencies. CyTransport must provide its Loopback target. On Windows, use a configured developer shell. See [dependency setup](doc:getting-started#requirements).

## Build the example {#build}

```sh
cmake --preset portable -G Ninja
cmake --build --preset portable --target cyrtc_loopback_audio
```

The portable preset supplies the built-in mu-law codec and disables devices, capture and external codecs. It is enough for this first call. The executable is placed under `build/portable/bin/` (`cyrtc_loopback_audio.exe` on Windows).

**Expected result:** the configure summary enables Core and Audio, the Loopback target is available, and the example links successfully. If the target is missing, enable CyTransport Loopback and `CYRTC_BUILD_EXAMPLES` with Audio enabled; see [build and link failures](doc:troubleshooting#build-link).

## Run and understand the call {#run}

From the repository root:

```sh
./build/portable/bin/cyrtc_loopback_audio
```

On Windows, run `build/portable/bin/cyrtc_loopback_audio.exe`. After about two seconds, the program prints `Decoded … audio frames, output energy …` and exits with code 0. Counts vary with scheduling; positive energy is the success criterion. If it exits with code 1, start with [negotiation](doc:troubleshooting#negotiation) and [silent audio](doc:troubleshooting#silent-audio).

```steps
{"items":[{"title":"Create the answering endpoint","body":"The example registers `kProtocolId` before listening. The handler calls `RtcSession::answer`, attaches its retained audio pipeline and starts negotiation.","result":"The caller has a peer that accepts the RTC signalling stream.","troubleshooting":"Check the result of protocol registration and listening before connecting."},{"title":"Start the caller and both workers","body":"The example connects the Loopback peer, calls `RtcSession::offer`, attaches the caller's pipeline and starts both audio workers and the calling session.","result":"The two endpoints select a common audio codec and the answering session is retained.","troubleshooting":"Check every Result/Status and retain both sessions and pipelines. See [session setup](doc:sessions#negotiate)."},{"title":"Feed 10 ms blocks","body":"The example supplies planar blocks of 480 samples at 48 kHz to each pipeline's `processAudio`. It clears output before each call and accumulates decoded output energy.","result":"The received-frame count and output energy increase; no microphone is opened.","troubleshooting":"Do not expect speakers to play. Check worker startup, mute state and the [host callback contract](doc:audio#callback)."},{"title":"Close and stop","body":"After feeding the blocks, the example closes the RTC call, stops both pipelines and shuts down the Loopback backends.","result":"The executable prints its counters and terminates.","troubleshooting":"In an application, perform teardown on an external control thread after stopping the host callback; see [lifetime rules](doc:sessions#lifetime)."}]}
```

## Continue in your application {#next-steps}

Keep the same order when replacing Loopback with a connected, authenticated CyTransport peer. Read [session setup](doc:sessions#negotiate), then choose [host-owned audio](doc:audio#callback) or the [device bridge](doc:audio#configure). Add [video](doc:video#configure) after the audio call works, with a shared clock and a common video codec.
