// build_single_player.mjs: packs the separated player (player/) into one
// self-contained HTML file, dist/MULTI_EMU.html. The CSS, every JS module,
// the audio worklet and every built core (base64) go inside it, so it needs
// no server and no other files. player/ stays the editable, separated version.
//
// Usage (from MULTI_EMU): node tools/build_single_player.mjs [output.html]
// build.sh runs it after building the cores.
import { readFileSync, writeFileSync, mkdirSync, readdirSync } from 'node:fs';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const player = join(root, 'player');
const out = resolve(process.argv[2] || join(root, 'dist', 'MULTI_EMU.html'));
const read = p => readFileSync(join(player, p), 'utf8');

// Modules in dependency order (each only imports from earlier ones).
const ORDER = ['systems', 'features', 'cores', 'core', 'rom', 'gw', 'storage', 'input', 'touch',
  'menu', 'accessories', 'video', 'audio-queue', 'audio', 'extras', 'link', 'printer', 'cards',
  'art', 'library', 'cheats', 'own', 'backup', 'capture', 'app'];
// The only forms of import and export the modules use, so the bundler
// handles only these and stops at anything else.
const IMPORT = /^import \{([^}]*)\} from '\.\/([a-z-]+)\.js';\s*$/gm;
const EXPORT = /^export (?:async )?(?:const|let|class|function\*?) +([A-Za-z_$][\w$]*)/gm;

function fail(msg) { console.error('build_single_player: ' + msg); process.exit(1); }

// Each module becomes a function that returns what it exports.
const done = new Set();
let modules = '';
for (const name of ORDER) {
  let src = read(`js/${name}.js`);
  // The two places the separated player reaches for other files.
  if (name === 'core') {
    if (!src.includes('fetch(url)')) fail('core.js no longer calls fetch(url); update the bundler');
    src = src.replace('fetch(url)', '__embeddedFetch(url)');
  }
  if (name === 'rom') {
    // A page opened from disk may not get crypto.subtle (it does in Chrome
    // and Firefox on file://). Fall back to a built-in SHA-256 that gives the
    // same keys, so saves match the served player's.
    const from = /if \(!crypto\?\.subtle\)\s+throw new Error\([^;]*\);/;
    if (!from.test(src)) fail('rom.js hashes differently; update the bundler');
    src = src.replace(from, 'if (!globalThis.crypto?.subtle) return __sha256Hex(bytes);');
  }
  if (name === 'audio') {
    const from = "new URL('./audio-worklet.js', import.meta.url)";
    if (!src.includes(from)) fail('audio.js loads its worklet differently; update the bundler');
    src = src.replace(from, '__workletUrl()');
  }
  src = src.replace(IMPORT, (_, names, dep) => {
    if (!done.has(dep)) fail(`${name}.js imports ${dep}.js, which is not bundled before it`);
    return `const {${names}} = __mod_${dep.replace(/-/g, '_')};`;
  });
  const exported = [...src.matchAll(EXPORT)].map(m => m[1]);
  src = src.replace(/^export /gm, '');
  if (/^\s*(import|export)\b/m.test(src) || src.includes('import.meta') || src.includes('import('))
    fail(`${name}.js has an import or export form the bundler doesn't handle`);
  modules += `// ---- js/${name}.js\nconst __mod_${name.replace(/-/g, '_')} = (() => ` +
    `{\n${src}\nreturn { ${exported.join(', ')} };\n})();\n\n`;
  done.add(name);
}

// Every core the separated player has built, keyed by the URL systems.js uses.
const cores = {};
for (const f of readdirSync(join(player, 'cores')).filter(f => f.endsWith('.wasm')).sort())
  cores[`cores/${f}`] = readFileSync(join(player, 'cores', f)).toString('base64');
for (const m of read('js/systems.js').matchAll(/core: '([^']+)'/g))
  if (!cores[m[1]]) fail(`systems.js names ${m[1]}, which is not built; run ./build.sh first`);

// Plain SHA-256 (FIPS 180-4), used only when crypto.subtle is missing.
export function __sha256Hex(bytes) {
  const K = new Uint32Array([
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7,
      0xc67178f2]);
  const h = new Uint32Array([0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f,
    0x9b05688c, 0x1f83d9ab, 0x5be0cd19]);
  const n = bytes.length, total = Math.ceil((n + 9) / 64) * 64;
  const msg = new Uint8Array(total);
  msg.set(bytes); msg[n] = 0x80;
  const dv = new DataView(msg.buffer);
  dv.setUint32(total - 8, Math.floor(n / 0x20000000)); dv.setUint32(total - 4, (n * 8) >>> 0);
  const w = new Uint32Array(64);
  const r = (x, k) => (x >>> k) | (x << (32 - k));
  for (let o = 0; o < total; o += 64) {
    for (let i = 0; i < 16; i++) w[i] = dv.getUint32(o + i * 4);
    for (let i = 16; i < 64; i++)
      w[i] = (r(w[i-15], 7) ^ r(w[i-15], 18) ^ (w[i-15] >>> 3)) + w[i-7] +
        (r(w[i-2], 17) ^ r(w[i-2], 19) ^ (w[i-2] >>> 10)) + w[i-16];
    let [a, b, c, d, e, f, g, hh] = h;
    for (let i = 0; i < 64; i++) {
      const t1 = (hh + (r(e, 6) ^ r(e, 11) ^ r(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i]) >>> 0;
      const t2 = ((r(a, 2) ^ r(a, 13) ^ r(a, 22)) + ((a & b) ^ (a & c) ^ (b & c))) >>> 0;
      hh = g;
      g = f;
      f = e;
      e = (d + t1) >>> 0;
      d = c;
      c = b;
      b = a;
      a = (t1 + t2) >>> 0;
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
    h[5] += f;
    h[6] += g;
    h[7] += hh;
  }
  return Array.from(h, x => x.toString(16).padStart(8, '0')).join('');
}

// The worklet runs apart from the page, so it carries its
// own copy of the queue.
const queueImport = "import { AudioQueue } from './audio-queue.js';";
const workletSource = read('js/audio-worklet.js');
if (!workletSource.includes(queueImport))
  fail('audio-worklet.js imports differently; update the bundler');
const worklet = workletSource.replace(queueImport,
  () => read('js/audio-queue.js').replace(/^export /gm, ''));

// What stands in for the files next to the separated player: the cores and
// the worklet, kept as text in the page.
const runtime = `
${__sha256Hex.toString()}
const __CORES = ${JSON.stringify(cores)};
function __embeddedFetch(url) {
  const b64 = __CORES[url];
  if (!b64) return Promise.resolve(new Response(null, { status: 404 }));
  const bin = atob(b64), bytes = new Uint8Array(bin.length);
  for (let i = 0; i < bin.length; i++) bytes[i] = bin.charCodeAt(i);
  return Promise.resolve(new Response(bytes, { headers: { 'Content-Type': 'application/wasm' } }));
}
const __WORKLET = ${JSON.stringify(worklet)};
let __workletBlobUrl;
function __workletUrl() {
  return __workletBlobUrl ||= URL.createObjectURL(new Blob([__WORKLET],
    { type: 'text/javascript' }));
}
`;

// The page: its links to the style and the script become the things themselves.
let html = read('index.html');
// The separated player's "can't run from a file" notice doesn't apply here.
html = html.replace(/<!-- file-notice:[\s\S]*?<!-- \/file-notice -->\n?/, '');
if (html.includes('file-notice')) fail('could not remove the file-notice block from index.html');
const css = read('style.css');
const js = runtime + '\n' + modules;
if (/<\/(script|style)/i.test(js + css))
  fail('a closing script/style tag inside the code would end the inline block');
// The rewritten modules must still be valid JavaScript (checked here rather
// than when someone opens the page). Each module, with its imports, sits in
// its own function, so names can't clash between modules.
try {
  new Function(js);
  new Function(worklet);
} catch (err) {
  fail(`the packed script does not parse: ${err.message}`);
}
const link = '<link rel="stylesheet" href="style.css">';
const script = '<script type="module" src="js/app.js"></script>';
if (!html.includes(link) || !html.includes(script))
  fail('index.html changed how it loads style.css or js/app.js');
html = html.replace(link, () => `<style>\n${css}\n</style>`)
           .replace(script, () => `<script type="module">\n${js}</script>`);

// Licence notices travel with the file (see LICENSES.md): the project's own
// MIT licence, and the N64 core's lock-out chip answer (BSD).
const notices = [
  'MULTI_EMU single-file player, MIT License (text below). It also contains third-party code:',
  '- The answer to the Nintendo 64 6105 lock-out chip, by X-Scale, BSD 2-clause License; ' +
    'changed: rewritten to work in place.',
  'The licence texts follow.',
  '', '==== MULTI_EMU: MIT License ====', readFileSync(join(root, 'LICENSE'), 'utf8').trim(),
  '', '==== 6105 lock-out chip: BSD 2-clause License ====',
  readFileSync(join(root, 'cores/n64/LICENSE-cic-6105.txt'), 'utf8').trim(),
].join('\n');
if (/--!?>/.test(notices)) fail('a licence text would end the HTML comment');
const doctype = '<!DOCTYPE html>\n';
if (!html.startsWith(doctype)) fail('index.html no longer starts with <!DOCTYPE html>');
html = doctype + `<!--\n${notices}\n-->\n` + html.slice(doctype.length);

// Check what was built: every embedded core decodes to a WebAssembly module.
for (const [url, b64] of Object.entries(cores)) {
  const bytes = Buffer.from(b64, 'base64');
  if (!WebAssembly.validate(bytes)) fail(`the embedded ${url} is not a valid WebAssembly module`);
}

mkdirSync(dirname(out), { recursive: true });
writeFileSync(out, html);
console.log(`Built ${out} (${(html.length / 1024).toFixed(0)} KiB, cores: ` +
  `${Object.keys(cores).join(', ')})`);
