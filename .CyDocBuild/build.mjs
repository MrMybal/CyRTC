import { readFile, mkdir, cp, copyFile } from 'node:fs/promises';
import { createHash } from 'node:crypto';
import { spawn } from 'node:child_process';
import { dirname, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const workspace = dirname(fileURLToPath(import.meta.url));
const args = process.argv.slice(2);
if (args.some(arg => arg !== '--check')) throw new Error('Usage: node .CyDocBuild/build.mjs [--check]');
if (Number(process.versions.node.split('.')[0]) < 22) throw new Error('Node.js 22 or later is required');
const engine = resolve(process.env.CYDOC_ROOT || resolve(workspace, '../../CyDoc'));
const pin = JSON.parse(await readFile(resolve(workspace, 'toolchain.json'), 'utf8'));
const metadata = JSON.parse(await readFile(resolve(engine, 'package.json'), 'utf8'));
if (metadata.name !== 'cydoc' || metadata.version !== pin.version) throw new Error('Incorrect CyDoc package');
for (const [name, record] of Object.entries(pin.files)) {
  const actual = createHash('sha256').update(await readFile(resolve(engine, name))).digest('hex');
  if (actual !== record.sha256) throw new Error(`CyDoc file differs from pinned generator: ${name}`);
}
for (const [name, expected] of Object.entries(pin.buildDependencies)) {
  const dependency = JSON.parse(await readFile(resolve(engine, 'node_modules', name, 'package.json'), 'utf8'));
  if (dependency.version !== expected) throw new Error(`Incorrect generation dependency: ${name}`);
}
// The compiler refreshes dist/viewer.css. Run an isolated copy so the input checkout stays intact.
const staged = resolve(workspace, `internal/toolchain/cydoc-${pin.version}-${pin.revision.slice(0, 7)}`);
await mkdir(staged, { recursive: true });
for (const name of ['dist', 'tools', 'web', 'src', 'package.json', 'LICENSE']) {
  await cp(resolve(engine, name), resolve(staged, name), { recursive: true });
}
for (const name of ['marked', 'prismjs', 'esbuild', '@esbuild']) {
  await cp(resolve(engine, 'node_modules', name), resolve(staged, 'node_modules', name), { recursive: true });
}
const child = spawn(process.execPath, [resolve(staged, 'tools/cli.mjs'),
  args.includes('--check') ? 'check' : 'build', resolve(workspace, 'cydoc.config.json')],
  { cwd: workspace, stdio: 'inherit', windowsHide: true });
child.on('error', error => { console.error(error.message); process.exitCode = 1; });
const exitCode = await new Promise((accept, reject) => {
  child.on('error', reject);
  child.on('exit', accept);
});
process.exitCode = exitCode ?? 1;
if (exitCode === 0) {
  await copyFile(resolve(engine, 'LICENSE'), resolve(workspace, '../Documentation/DocData/CyDoc.LICENSE.txt'));
}
