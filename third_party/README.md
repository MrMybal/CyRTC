# Dependencies and notices

CyRTC original sources are MIT. No third-party implementation is vendored into the production C++ source tree. The generated documentation reader bundles CyDoc and its reader dependencies with notices under `Documentation/DocData/`. CMake resolves libraries already supplied by the host, local checkouts or installed packages, without downloading anything.

The `licenses/` directory retains the complete upstream license texts of optional codecs used during validation. Its Opus patent notice and libyuv patent grant are included separately. CyTransport, CyDSP and CyAudioCore installations retain their own complete transitive notices; CyRTC uses only CyAudioCore Core/Devices, excluding Files/Sources/Plugins and their codec/plugin runtimes.

| Component | Validated source | Terms |
| --- | --- | --- |
| Opus | Xiph v1.5.2 source archive | BSD-3-Clause; see `licenses/opus.txt` and `opus-patents.txt` |
| SpeexDSP | Xiph SpeexDSP-1.2.1 source archive | BSD-3-Clause; `licenses/speexdsp.txt` |
| OpenH264 | Cisco v2.6.0 source archive | BSD-2-Clause; `licenses/openh264.txt` |
| libyuv | Official main archive, version 1985, retrieved 2026-11-26 | BSD-3-Clause and additional patent grant; `licenses/libyuv.txt`, `libyuv-PATENTS.txt` |
| PipeWire | External Linux package when enabled | MIT; preserve the exact package's upstream notices when distributing it |

`manifest.json` records validation archive hashes, not runtime downloads. Different installed versions are allowed subject to API compatibility. Codec libraries must match the application's target ABI, runtime and build configuration.

OpenH264 source copyright permission and H.264 patent coverage are separate. Cisco's prebuilt binary distribution has its own terms; rebuilding source does not itself grant the same coverage. Consult [Cisco's upstream distribution information](https://www.openh264.org/) for the actual artifact being distributed. CyRTC neither downloads Cisco binaries nor promises patent clearance for an application.

The portable mu-law codec, color converter and NLMS canceller in CyRTC are original code under its MIT license. Test-only raw I420 is deliberately named `test-i420`, never advertised as H.264.
