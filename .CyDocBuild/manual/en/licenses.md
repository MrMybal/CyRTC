---
id: licenses
title: Licenses and distribution
description: Understand the library license and optional dependency notices.
section: Manual
parent: overview
order: 7
previous: reference#api
next:
kind: guide
revision: 2
---

## Components and terms {#components}

CyRTC's original code is MIT-licensed. Preserve its copyright and permission notice. Optional libraries keep their own terms; a dependency's license does not replace the application's license.

| Component | License | Scope |
| --- | --- | --- |
| CyTransport, CyDSP, CyAudioCore | MIT | Transport contract, audio primitives and optional Core/Devices bridge; preserve each package's transitive notices |
| Opus | BSD-3-Clause and patent notice | Optional audio codec |
| SpeexDSP | BSD-3-Clause | Optional echo cancellation |
| libyuv | BSD-3-Clause and patent grant | Optional conversion/scaling |
| OpenH264 | BSD-2-Clause | Optional video codec; copyright terms and H.264 patent coverage are separate |
| PipeWire | MIT | Optional Linux capture; use the exact installed package's notices |
| CyDoc 0.2.0 | MIT, with bundled dependency notices | Offline documentation reader and graph module only |

The source repository contains full codec texts under `third_party/licenses/` and a provenance index in `third_party/README.md`. Generated reader notices are under `Documentation/DocData/`. CyAudioCore Core/Devices may carry permissive private dependencies; keep the notices distributed by that package. OS SDKs are external platform requirements.

## Redistribute a build {#distribute}

Ship the relevant license texts with linked third-party binaries, including static links. CyRTC does not merge external implementations into its own archives or download codec binaries. Confirm the terms for the exact artifacts being distributed. Cisco's prebuilt OpenH264 distribution and a source-built codec do not automatically have the same patent coverage; consult [upstream information](https://www.openh264.org/).

Distribute the entire `Documentation/` directory when including this offline manual. Node.js and the documentation generator are not required for reading it.
