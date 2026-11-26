# Documentation authoring workspace

The English and French sources are in `manual/en` and `manual/fr`. Their page IDs, explicit anchors and revision numbers must agree. The public output is the complete `Documentation/` directory, opened through `Documentation.html` without a server.

Generation requires Node.js 22+ and the built [CyDoc](https://github.com/MrMybal/CyDoc) checkout at the revision recorded in `toolchain.json`. Build that checkout with its lockfile (`npm ci`, then `npm run build`). Place it next to CyRTC, or set `CYDOC_ROOT` to its absolute directory. The wrapper checks the generator inputs and dependency versions before compiling:

```sh
node .CyDocBuild/build.mjs
node .CyDocBuild/build.mjs --check
```

Both commands regenerate the export. Edit the Markdown sources rather than generated manifests or scripts. The reader uses no optional media modules. CyDoc and its bundled dependency notices remain with the generated files.

Keep local working records under `internal/`, which is ignored by Git and outside the content roots. Do not add verification reports or documentation maintenance instructions to the human manual. The library's build and integration instructions belong in the manual; instructions for generating that manual belong here.
