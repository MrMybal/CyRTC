import assert from 'node:assert/strict';
import { readFile, stat } from 'node:fs/promises';
import { dirname, resolve } from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';
import vm from 'node:vm';

const workspace = dirname(fileURLToPath(import.meta.url));
const root = resolve(workspace, '..');
const engine = resolve(process.env.CYDOC_ROOT || resolve(workspace, '../../CyDoc'));
const pin = JSON.parse(await readFile(resolve(workspace, 'toolchain.json'), 'utf8'));
const staged = resolve(workspace, `internal/toolchain/cydoc-${pin.version}-${pin.revision.slice(0, 7)}`);
const { createDocumentation, createLink, parseLink, hasAnchor } = await import(pathToFileURL(resolve(staged, 'dist/index.js')));
const { mountViewer } = await import(pathToFileURL(resolve(staged, 'dist/viewer.js')));
const { default: graphModule } = await import(pathToFileURL(resolve(staged, 'dist/modules/graph.js')));
const { Window } = await import(pathToFileURL(resolve(engine, 'node_modules/happy-dom/lib/index.js')));
const output = resolve(root, 'Documentation');
const manifest = JSON.parse(await readFile(resolve(output, 'DocData/manifest.json'), 'utf8'));
const docs = createDocumentation(manifest);
const args = process.argv.slice(2);
if (args.length && (args.length !== 2 || args[0] !== '--baseline')) throw new Error('Usage: node .CyDocBuild/check.mjs [--baseline manifest.json]');
assert.equal(manifest.defaultLocale, 'en');
assert.deepEqual(docs.availableLocales().map(locale => locale.code).sort(), ['en', 'fr']);

let preserved = 0;
if (args[1]) {
  const baseline = JSON.parse(await readFile(resolve(args[1]), 'utf8'));
  for (const page of baseline.pages) {
    const current = docs.resolve(page.id, page.locale)?.page;
    assert.ok(current && current.locale === page.locale, `Missing legacy page: ${page.locale}/${page.id}`);
    for (const anchor of [...page.headings.map(heading => heading.id), ...(page.anchors || [])]) {
      assert.ok(hasAnchor(current, anchor), `Missing legacy anchor: ${page.locale}/${page.id}/${anchor}`);
      preserved++;
    }
  }
}
const report = JSON.parse(await readFile(resolve(output, 'DocData/translation-report.json'), 'utf8'));
assert.deepEqual(report.missing, []);
assert.deepEqual(report.outdated, []);
for (const en of docs.pages('en')) {
  const fr = docs.resolve(en.id, 'fr')?.page;
  assert.ok(fr && fr.locale === 'fr');
  for (const field of ['parent', 'previous', 'next', 'kind']) assert.equal(fr[field], en[field], `${en.id}: ${field}`);
  assert.deepEqual(fr.headings.map(h => h.id), en.headings.map(h => h.id), en.id);
  assert.ok(!/^(?:DocAI|internal|translation-report)$/i.test(en.id));
}

let checkedLinks = 0;
for (const file of ['README.md', 'README.fr.md', 'VERSION.md', 'VERSION.fr.md', 'docs/Building.md', 'docs/Architecture.md', 'third_party/README.md']) {
  const text = await readFile(resolve(root, file), 'utf8');
  for (const match of text.matchAll(/\]\(([^)]+)\)|href="([^"]+)"/g)) {
    const target = match[1] || match[2];
    if (/^[a-z]+:|^#/.test(target)) continue;
    const [path, fragment] = target.split('#');
    assert.ok((await stat(resolve(dirname(resolve(root, file)), decodeURIComponent(path)))).isFile(), `${file}: ${target}`);
    if (path.endsWith('Documentation.html') && fragment) {
      const route = parseLink('#' + fragment, 'en', 'overview');
      const page = docs.resolve(route.pageId, route.locale)?.page;
      assert.ok(page, target);
      if (route.anchor) assert.ok(hasAnchor(page, route.anchor), target);
    }
    checkedLinks++;
  }
}

// Check the actual classic-script export without opening a browser or using a server.
const html = await readFile(resolve(output, 'Documentation.html'), 'utf8');
for (const match of html.matchAll(/(?:src|href)="([^"]+)"/g)) {
  assert.ok(!/^[a-z]+:|^\/\//i.test(match[1]), 'Reader bootstrap must use local resources');
  await stat(resolve(output, match[1]));
}
const scope = {};
vm.runInNewContext(await readFile(resolve(output, 'DocData/data.js'), 'utf8'), scope);
assert.deepEqual(JSON.parse(JSON.stringify(scope.CYDOC_DATA)), manifest);
assert.deepEqual(Array.from(scope.CYDOC_OPTIONS.modules), ['graph']);
for (const name of ['viewer', 'media-graph']) {
  const source = await readFile(resolve(output, `DocData/${name}.js`), 'utf8');
  new vm.Script(source, { filename: `${name}.js` });
  assert.ok(!/\bfetch\s*\(/.test(source), 'Offline reader must not fetch local manifests');
}
const css = await readFile(resolve(output, 'DocData/viewer.css'), 'utf8');
assert.ok(!/@import|url\(\s*['"]?https?:/i.test(css), 'Styles must not depend on remote assets');
await stat(resolve(output, 'DocData/assets/favicon.svg'));
assert.equal(await readFile(resolve(output, 'DocData/CyDoc.LICENSE.txt'), 'utf8'), await readFile(resolve(engine, 'LICENSE'), 'utf8'));

// These are DOM component fixtures, not visual/browser or native-device validation.
const window = new Window({ settings: {
  disableJavaScriptFileLoading: true, enableJavaScriptEvaluation: false,
  enableImageFileLoading: false, enableCSSFileLoading: false,
} });
let networkAttempts = 0;
const deniedFetch = () => { networkAttempts++; throw new Error('Network is disabled in offline checks'); };
window.fetch = deniedFetch;
const route = { hash: '#/en/overview', href: 'file:///manual/Documentation.html#/en/overview' };
const bindings = {
  window, document: window.document, localStorage: window.localStorage, location: route,
  navigator: window.navigator, ResizeObserver: window.ResizeObserver,
  IntersectionObserver: window.IntersectionObserver, matchMedia: window.matchMedia.bind(window),
  requestAnimationFrame: window.requestAnimationFrame.bind(window),
  cancelAnimationFrame: window.cancelAnimationFrame.bind(window), fetch: deniedFetch,
};
const previous = new Map();
for (const [name, value] of Object.entries(bindings)) {
  previous.set(name, Object.getOwnPropertyDescriptor(globalThis, name));
  Object.defineProperty(globalThis, name, { configurable: true, writable: true, value });
}
const host = window.document.createElement('div');
window.document.body.append(host);
const viewer = mountViewer(host, manifest, { homePage: 'overview', assetBase: 'DocData/', modules: { graph: async () => graphModule } });
const settle = async () => { await new Promise(accept => setImmediate(accept)); await new Promise(accept => setImmediate(accept)); };
async function navigate(locale, pageId, anchor, state) {
  route.hash = createLink({ locale, pageId, anchor, state });
  route.href = 'file:///manual/Documentation.html' + route.hash;
  window.dispatchEvent(new window.Event('hashchange'));
  await settle();
  assert.equal(window.document.documentElement.lang, locale);
  assert.equal(host.querySelector('.article-header h1')?.textContent, docs.resolve(pageId, locale).page.title);
  if (anchor) assert.ok(host.querySelector(`article [id="${anchor}"]`), `${pageId}/${anchor}`);
}
try {
  for (const locale of ['en', 'fr']) {
    for (const page of docs.pages(locale)) {
      await navigate(locale, page.id);
      for (const [field, selector] of [['previous', '.pagination-previous'], ['next', '.pagination-next']]) {
        const target = page[field];
        const link = host.querySelector(selector);
        if (target === '') assert.equal(link, null, `${page.id}/${field}`);
        else if (target !== undefined) {
          const [pageId, anchor] = target.split('#');
          assert.equal(link?.getAttribute('href'), createLink({ locale, pageId, anchor }), `${page.id}/${field}`);
        }
      }
    }
    await navigate(locale, 'overview', 'integration');
    assert.equal(host.querySelectorAll('article .cy-diagram').length || host.querySelectorAll('article svg').length, 1);
    const expand = host.querySelector('.diagram-expand');
    assert.ok(expand);
    expand.click();
    assert.equal(host.querySelector('.diagram-dialog')?.open, true);
    host.querySelector('.diagram-dialog').dispatchEvent(new window.Event('cancel', { cancelable: true }));
    assert.equal(host.querySelector('.diagram-dialog')?.open, false);

    await navigate(locale, 'quickstart', 'run');
    const breadcrumb = host.querySelector('.page-breadcrumb');
    assert.ok(breadcrumb.textContent.includes(docs.resolve('getting-started', locale).page.title));
    assert.match(host.querySelector('article').textContent, locale === 'en' ? /Expected result/ : /Résultat attendu/);

    await navigate(locale, 'sessions', 'lifecycle-map', { media: 'call-lifecycle' });
    assert.equal(host.querySelectorAll('.graph-node').length, 6, host.querySelector('[data-cydoc-module="graph"]')?.textContent);
    assert.equal(host.querySelector('.cy-graph')?.classList.contains('is-exploring'), false);
    const explore = host.querySelector('[data-graph="explore"]');
    explore.click();
    assert.equal(host.querySelector('.cy-graph').classList.contains('is-exploring'), true);
    host.querySelector('.media-stage').dispatchEvent(new window.KeyboardEvent('keydown', { key: 'Escape', bubbles: true }));
    assert.equal(host.querySelector('.cy-graph').classList.contains('is-exploring'), false);
    const textView = host.querySelector('.graph-text-view');
    textView.open = true;
    textView.dispatchEvent(new window.Event('toggle'));
    assert.equal(textView.querySelectorAll('.graph-node-list>li').length, 6);
    const query = textView.querySelector('input');
    query.value = 'CyTransport';
    query.dispatchEvent(new window.Event('input', { bubbles: true }));
    assert.ok(textView.querySelectorAll('.graph-node-list>li').length > 0);

    const results = docs.search('referenceDelayMs', locale);
    assert.ok(results.some(hit => hit.anchor && hasAnchor(hit.page, hit.anchor)), 'Search should target a matching section');
    const search = host.querySelector('[data-header-search]');
    search.value = 'referenceDelayMs';
    search.dispatchEvent(new window.Event('input', { bubbles: true }));
    assert.ok(host.querySelectorAll('#search-results a').length > 0);
    assert.ok(host.querySelector('[data-search-kind] option[value="api"]'));
    await navigate(locale, 'licenses');
    assert.equal(host.querySelector('.pagination-next'), null);
  }
  assert.equal(networkAttempts, 0);
} finally {
  viewer.destroy();
  await window.happyDOM.abort();
  window.close();
  for (const [name, descriptor] of previous) {
    if (descriptor) Object.defineProperty(globalThis, name, descriptor);
    else delete globalThis[name];
  }
}
console.log(`Checked ${manifest.pages.length} localized pages, ${checkedLinks} local links, ${preserved} legacy anchors, translations, reading paths, section search, diagrams and graph controls. No browser, server or network was used.`);
