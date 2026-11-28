# Documentation authoring workspace

The English and French sources are in `manual/en` and `manual/fr`. Their page IDs, explicit anchors and revision numbers must agree. The public output is the complete `Documentation/` directory, opened through `Documentation.html` without a server.

Generation requires Node.js 22+ and the built [CyDoc 0.2.0](https://github.com/MrMybal/CyDoc/tree/9837f815cdaa67e3206f68e15d04f4700f040dbf) checkout at the revision recorded in `toolchain.json`. This is the reader/toolchain version; the documented CyRTC library remains 0.1.0. Build that checkout with its lockfile (`npm ci`, then `npm run build`). Place it next to CyRTC, or set `CYDOC_ROOT` to its absolute directory. The wrapper checks source and compiled generator inputs and dependency versions before compiling. Its private, versioned copy keeps the input checkout intact:

```sh
node .CyDocBuild/build.mjs
node .CyDocBuild/build.mjs --check
node .CyDocBuild/check.mjs
```

The build wrapper's two commands regenerate the export. Edit the Markdown sources rather than generated manifests or scripts. The reader enables only the optional `graph` module; static diagrams compile to SVG and do not add another reader module. CyDoc's MIT notice remains with the generated files. Distribute the complete export, including `DocData/media-graph.js`; the existing CMake directory install includes it automatically.

`check.mjs` reads the export and checks language parity, help links, classic scripts, local assets, reading paths, section search and diagram/graph controls. Its DOM component fixtures use the checkout's locked `happy-dom` development dependency without opening a browser, controlling the desktop or running a server. These checks do not establish visual rendering or native-device compatibility. An optional `--baseline path/to/previous-manifest.json` also checks that every previous page and heading/code anchor still resolves.

Keep page IDs and explicit anchors stable. Navigation `parent` fields group the tree; `previous`/`next` fields define the learning path independently. Update English `revision` and French `sourceRevision` together after reviewing both editions. New tutorials should state prerequisites, actions, expected results and a remedy for failed steps. API information stays on `reference`; symptom-based instructions belong on `troubleshooting`, while `reference#diagnose` remains a compatibility index.

Keep local working records under `internal/`, which is ignored by Git and outside the content roots. Do not add verification reports or documentation maintenance instructions to the human manual. The library's build and integration instructions belong in the manual; instructions for generating that manual belong here.
