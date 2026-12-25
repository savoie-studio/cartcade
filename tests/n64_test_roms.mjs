// n64_test_roms.mjs — runs PeterLemon's public Nintendo 64 test programs, if
// they have been downloaded (they are not part of this project):
//   n64/peterlemon/  https://github.com/PeterLemon/N64 (.N64 and .png files)
//
// Each comes with a picture of what it should show. The last screen is
// compared with that picture: a program passes if hardly any point is
// clearly different. n64_test_roms.json lists the programs that can't match
// their picture, or fail for a known reason, each with why. For those it holds
// a checksum of our own screen, as looked at by eye when it was listed, so any
// change since is reported. Moving pictures have no checksum.
//
// Usage: node tests/n64_test_roms.mjs [folder with n64/]
//        --share=0/8     every eighth program, from the first
//        --all           prints every program's figure, worst last
//        --only=<text>   programs whose name contains this
//        --sums          prints our screens' checksums for the ones that differ
//        --save=<folder> writes our screen beside the expected one, as PNG
import { setFlagsFromString } from 'node:v8';
setFlagsFromString('--no-concurrent-sparkplug');   // see core_contract.mjs
import { existsSync, readFileSync, readdirSync, statSync, writeFileSync } from 'node:fs';
import { basename, dirname, join, relative } from 'node:path';
import { crc32, deflateSync, inflateSync } from 'node:zlib';
import { fileURLToPath } from 'node:url';

const args = process.argv.slice(2),
  option = n => args.find(a => a.startsWith(`--${n}=`))?.slice(n.length + 3);
const folder = join(args.find(a => !a.startsWith('--')) ||
  fileURLToPath(new URL('../../test-roms', import.meta.url)),
  'n64/peterlemon');
if (!existsSync(folder)) { console.log(`skipped: no ${folder}`); process.exit(0); }
const known = JSON.parse(readFileSync(new URL('./n64_test_roms.json', import.meta.url), 'utf8'));
const module = new WebAssembly.Module(readFileSync(process.env.WASM ||
  new URL('../player/cores/n64.wasm', import.meta.url)));
const walk = d => readdirSync(d).sort().flatMap(n => {
  const p = join(d, n);
  return statSync(p).isDirectory() ? walk(p) : [p];
});

function readPng(b) {                       // 8-bit gray, RGB or RGBA, not interlaced
  const w = b.readUInt32BE(16), h = b.readUInt32BE(20), n = { 0: 1, 2: 3, 6: 4 }[b[25]], data = [];
  if (b[24] !== 8 || !n || b[28]) return null;
  for (let p = 8; p < b.length;) {
    const len = b.readUInt32BE(p);
    if (b.toString('latin1', p + 4, p + 8) === 'IDAT') data.push(b.subarray(p + 8, p + 8 + len));
    p += len + 12;
  }
  const raw = inflateSync(Buffer.concat(data)), row = w * n, out = new Uint8Array(w * h * 3),
    cur = new Uint8Array(row), up = new Uint8Array(row);
  for (let y = 0; y < h; y++) {
    const f = raw[y * (row + 1)];
    for (let i = 0; i < row; i++) {
      const a = i >= n ? cur[i - n] : 0, u = up[i], c = i >= n ? up[i - n] : 0, q = a + u - c;
      const paeth = Math.abs(q - a) <= Math.abs(q - u) &&
        Math.abs(q - a) <= Math.abs(q - c) ? a : Math.abs(q - u) <= Math.abs(q - c) ? u : c;
      cur[i] = raw[y * (row + 1) + 1 + i] + [0, a, u, a + u >> 1, paeth][f];
    }
    for (let x = 0; x < w; x++)
      for (let k = 0; k < 3; k++) out[(y * w + x) * 3 + k] = cur[x * n + (n < 3 ? 0 : k)];
    up.set(cur);
  }
  return { w, h, rgb: out };
}
// A picture as a PNG file, without any library.
function writePng(w, h, rgb) {
  const raw = Buffer.alloc((w * 3 + 1) * h), chunk = (t, d) => {
    const c = Buffer.alloc(d.length + 12);
    c.writeUInt32BE(d.length);
    c.write(t, 4, 'latin1');
    d.copy(c, 8);
    c.writeUInt32BE(crc32(c.subarray(4, d.length + 8)), d.length + 8);
    return c;
  };
  for (let y = 0; y < h; y++)
    raw.set(rgb.subarray(y * w * 3, (y + 1) * w * 3), y * (w * 3 + 1) + 1);
  const head = Buffer.alloc(13);
  head.writeUInt32BE(w);
  head.writeUInt32BE(h, 4);
  head[8] = 8;
  head[9] = 2;
  return Buffer.concat([Buffer.from('89504e470d0a1a0a', 'hex'), chunk('IHDR', head),
    chunk('IDAT', deflateSync(raw)), chunk('IEND', Buffer.alloc(0))]);
}

const files = walk(folder), roms = files.filter(f => /\.n64$/i.test(f));
// The picture with the program's name, else the only
// screen-sized one beside it.
function expected(path) {
  const same = path.replace(/\.n64$/i, '.png'),
    near = files.filter(f => dirname(f) === dirname(path) && f.endsWith('.png'));
  const read = p => {
    const i = readPng(readFileSync(p));
    return i && i.w >= 320 && i.w <= 640 ? i : null;
  };
  return near.includes(same) ? read(same) : roms.filter(r => dirname(r) === dirname(path))
    .length === 1 && near.map(read).filter(Boolean).length === 1 ? near.map(read).find(Boolean)
      : null;
}
// The picture the program drew, straight from memory and scaled to the
// expected picture's size. (What the console then sends to the TV is
// softened and shifted; the expected pictures were taken before that.)
function screen(e, w, h) {
  const regs = new Uint32Array(e.memory.buffer, e.n64_debug(29), 14), ram = e.n64_debug(22),
    out = new Uint8Array(w * h * 3);
  const type = regs[0] & 3, step = regs[2], W = Math.round((regs[12] & 0xFFF) * 640 / 1024),
    H = Math.round((regs[13] & 0xFFF) * 240 / 1024);
  const m = new Uint8Array(e.memory.buffer, ram, 8 << 20);
  if (type >= 2) for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) {
    const p = regs[1] + (Math.floor(y * H / h) * step + Math.floor(x * W / w)) * (type === 3 ? 4
      : 2),
      i = (y * w + x) * 3;
    if (type === 3) for (let k = 0; k < 3; k++) out[i + k] = m[p + k ^ 3];
    else {
      const c = m[p ^ 3] << 8 | m[p + 1 ^ 3];
      [c >> 11, c >> 6 & 31, c >> 1 & 31].forEach((v, k) => { out[i + k] = v << 3 | v >> 2; });
    }
  }
  return out;
}

// The share of points that are clearly different, away from the edges, with
// our screen moved by up to a few points: the pictures were not all taken
// from the same place on the console's output. Some were also stretched from
// the 237 lines a console shows to 240, so a few lines are in them twice.
function difference(got, { w, h, rgb }) {
  let best = 1;
  const at = (dx, dy, lines, step) => {
    let n = 0, all = 0;
    for (let y = 6; y < h - 6; y += step) {
      const from = Math.floor(y * lines / 240) + dy;
      for (let x = 6; x < w - 6; x++) {
        const i = (y * w + x) * 3, j = (from * w + x + dx) * 3;
        all++;
        if (Math.abs(got[j] - rgb[i]) > 48 || Math.abs(got[j + 1] - rgb[i + 1]) > 48 ||
          Math.abs(got[j + 2] - rgb[i + 2]) > 48) n++;
      }
    }
    return n / all;
  };
  for (const lines of [240, 237]) for (let dy = -4; dy <= 4; dy++) for (let dx = -4; dx <= 4; dx++)
    if (at(dx, dy, lines, 7) <= best + 0.01) best = Math.min(best, at(dx, dy, lines, 1));
  return best;
}

const [part, parts] = (option('share') ?? '0/1').split('/').map(Number), only = option('only'),
  save = option('save');
let good = 0, bad = 0, listed = 0, skipped = 0;
const figures = [];
roms.filter(p => !only || p.includes(only)).forEach((path, k) => {
  if (k % parts !== part) return;
  const name = relative(folder, path).replaceAll('\\', '/'), want = expected(path);
  if (!want) {
    skipped++;
    if (args.includes('--all')) console.log(`----   ${name}: no picture to compare`);
    return;
  }
  const rom = readFileSync(path), e = new WebAssembly.Instance(module, {}).exports;
  new Uint8Array(e.memory.buffer, e.emu_rom_buffer(rom.length), rom.length).set(rom);
  let far = 1, got = null;
  if (e.emu_load_rom(rom.length) === 0) {
    for (let f = 0; f < 240; f++) e.emu_run_frame();
    got = screen(e, want.w, want.h);
    far = difference(got, want);
  }
  figures.push([far, name]);
  if (save && got) {
    // Ours on the left, the expected one on the right.
    const both = new Uint8Array(want.w * 2 * want.h * 3);
    for (let y = 0; y < want.h; y++) {
      both.set(got.subarray(y * want.w * 3, (y + 1) * want.w * 3), y * want.w * 6);
      both.set(want.rgb.subarray(y * want.w * 3, (y + 1) * want.w * 3),
        y * want.w * 6 + want.w * 3);
    }
    writeFileSync(join(save, basename(path).replace(/\.n64$/i, '.png')),
      writePng(want.w * 2, want.h, both));
  }
  // Judge it: a pass, a listed difference that is still the same, or a failure.
  const pass = far < 0.002, sum = got ? crc32(got).toString(16).padStart(8, '0') : '';
  if (args.includes('--sums')) { if (!pass) console.log(`${sum} ${name}`); return; }
  if (pass && !known[name]) good++;
  else if (pass) {
    bad++;
    console.log(`FAIL ${name} passes now: take it out of n64_test_roms.json`);
  }
  else if (known[name] && (known[name][0] === null || known[name][0] === sum)) listed++;
  else if (known[name]) {
    bad++;
    console.log(`FAIL ${name}: the screen has changed since it was listed`);
  }
  else {
    bad++;
    if (!args.includes('--all'))
      console.log(`FAIL ${name}: ${(far * 100).toFixed(2)}% of the screen differs`);
  }
});
if (args.includes('--all')) for (const [far, name] of figures.sort((a, b) => a[0] - b[0]))
  console.log(`${(far * 100).toFixed(2).padStart(6)} ${name}`);
console.log(`${good} programs pass, ${bad} fail, ${listed} differ for a listed reason, ` +
  `${skipped} have no picture`);
process.exit(bad ? 1 : 0);
