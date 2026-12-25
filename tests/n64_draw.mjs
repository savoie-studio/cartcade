// n64_draw.mjs — checks the Nintendo 64 core's fast drawing against its plain one.
//
// The core draws most lines four pixels at a time (n64_rdp_four.h) and must
// give exactly what taking them one by one gives. Two copies of the core get
// the same drawing commands, one of them held to the plain way: triangles and
// rectangles with random settings, textures, colors and depths, including
// mixtures no game uses. After each list the pictures, the depths and memory's
// ninth bits must be the same.
//
// Usage: node tests/n64_draw.mjs [core.wasm] [--lists=<n>] [--seed=<n>]
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { Core } from '../player/js/core.js';
import { buildRom } from './n64_synthetic_rom.mjs';

const option = (name, otherwise) =>
  Number(process.argv.find(a => a.startsWith(`--${name}=`))?.split('=')[1] ?? otherwise);
const file = process.argv.slice(2)
  .find(a => !a.startsWith('--')) ?? new URL('../player/cores/n64.wasm', import.meta.url);
const lists = option('lists', 1500), firstSeed = option('seed', 1);

// A fixed list of random numbers (Marsaglia's xorshift32) for each seed, so a
// failure can be repeated.
let seed;
const random = () => {
  seed ^= seed << 13;
  seed ^= seed >>> 17;
  seed ^= seed << 5;
  return seed >>> 0;
};
const below = n => random() % n, chance = percent => below(100) < percent;
const pick = (...list) => list[below(list.length)];

// Two cores, the second told to draw the plain way, and views of their memory
// and its ninth bits.
const module = new WebAssembly.Module(readFileSync(file)), rom = buildRom();
const cores = [0, 1].map(plain => {
  const { exports } = new WebAssembly.Instance(module, {}), core = new Core(exports);
  core.loadRom(rom);
  const ram = exports.n64_debug(22) >>> 0, ninth = exports.n64_debug(31) >>> 0;
  if (plain) exports.n64_debug(32);
  return { exports, words: new Uint32Array(exports.memory.buffer, ram, 0x200000),
    bytes: new Uint8Array(exports.memory.buffer, ram, 0x800000),
    ninth: new Uint8Array(exports.memory.buffer, ninth, 0x400000) };
});

// Where in memory the picture, the depths, the textures and the commands are.
const COLOR = 0x200000, DEPTH = 0x280000, TEXTURE = 0x300000, LIST = 0x600000, SIZE = 0x50000;

// Every setting on its own chance: the ones games use most come up most.
function modes(cycle) {
  let hi = cycle << 20, lo = 0;
  const flag = (bit, percent) => { if (chance(percent)) hi |= 1 << bit; };
  // perspective, detail, sharpen, LOD
  flag(19, 60);
  flag(18, 10);
  flag(17, 10);
  flag(16, 25);
  // palette and its kind, bilinear, the middle
  flag(15, 30);
  flag(14, 30);
  flag(13, 80);
  flag(12, 20);
  hi |= pick(3, 3, 3, 3, 0, 1, 2, below(8)) << 9;                   // conversion
  flag(8, 5);
  hi |= pick(0, 1, 2, 3, 3) << 6 | pick(0, 1, 2, 3, 3) << 4;        // dither
  lo = chance(50) ? pick(0x00500000, 0x0C080000, 0x0F0A0000, 0xC8100000, 0x0C180000)
    : random() & 0xFFFF0000;
  lo |= random() & 0x4000;                                          // blend always
  if (chance(20)) lo |= 0x2000;
  if (chance(20)) lo |= 0x1000;
  lo |= below(4) << 10 | below(4) << 8;                             // kind of depth, coverage
  if (chance(15)) lo |= 0x80;
  lo |= random() & 0x78;                                            // read, anti-alias, depth
  if (chance(10)) lo |= 4;
  if (chance(25)) lo |= 1 | (chance(25) ? 2 : 0);
  return [(0x2F000000 | hi) >>> 0, lo >>> 0];
}

// How far an edge goes across for each line down, in 16.16.
function edge(x0, y0, x1, y1) {
  return y1 === y0 ? 0 : Math.max(-0x7FFFFFF,
    Math.min(0x7FFFFFF, Math.round((x1 - x0) / (y1 - y0) * 65536))) | 0;
}
// The whole parts of four values share two words, and
// their fractions two others.
const split = (a, b) => [((a >> 16) << 16 | (b >> 16) & 0xFFFF) >>> 0,
  ((a & 0xFFFF) << 16 | b & 0xFFFF) >>> 0];
// Four values with their steps (across, along the edge and down), as the
// triangle commands hold them.
function values(start, dx, de, dy) {
  const out = new Array(16);
  [start, dx, de, dy].forEach((v, k) => {
    const at = [0, 2, 8, 10][k];
    for (let i = 0; i < 2; i++) [out[at + i], out[at + 4 + i]] = split(v[i * 2], v[i * 2 + 1]);
  });
  return out;
}
const slope = () => (random() | 0) >> pick(8, 10, 12, 14, 31);
const slopes = () => [slope(), slope(), slope(), slope()];

// A triangle anywhere around the picture, with colors, texture and depth or
// without.
function triangle(width, height) {
  const big = chance(60), cx = below(width), cy = below(height), r = big ? 200 : 24;
  const p = [0, 1, 2].map(() => [cx + below(r * 2) - r + below(4) / 4,
    Math.max(0, cy + below(r * 2) - r) + below(4) / 4]).sort((a, b) => a[1] - b[1]);
  const [a, b, c] = p, long = edge(...a, ...c),
    at = a[0] + (c[0] - a[0]) * (b[1] - a[1]) / (c[1] - a[1] || 1);
  const shade = chance(60), texture = chance(85), depth = chance(60),
    y = v => Math.round(v * 4) & 0x3FFF,
    x = v => Math.round(v * 65536) >>> 0;
  const op = 8 | shade << 2 | texture << 1 | depth;
  const out = [(op << 24 | (b[0] > at) << 23 | below(8) << 19 | below(8) << 16 | y(c[1])) >>> 0,
    (y(b[1]) << 16 | y(a[1])) >>> 0,
    x(b[0]), edge(...b, ...c) >>> 0, x(a[0]), long >>> 0, x(a[0]), edge(...a, ...b) >>> 0];
  if (shade)
    out.push(...values([0, 0, 0, 0].map(() => below(300) << 16 | below(65536)), slopes(), slopes(),
      slopes()));
  if (texture) {
    const w = chance(90) ? (below(0x7FFF) << 16) : random() | 0;
    out.push(...values([random() | 0, random() | 0, w, 0], slopes(), slopes(), slopes()));
  }
  if (depth) out.push(random(), slope() >>> 0, slope() >>> 0, slope() >>> 0);
  return out;
}
function rectangle(width, height, cycle) {
  const x = below(width), y = below(height), w = below(chance(50) ? 24 : 200), h = below(40);
  const xh = x * 4 + below(4), xl = Math.min(0xFFF, xh + w * 4), yh = y * 4 + below(4),
    yl = yh + h * 4, plain = chance(15);
  const out = [((plain ? 0x36 : pick(0x24, 0x24, 0x24, 0x25)) << 24 | xl << 12 | yl) >>> 0,
    (below(8) << 24 | xh << 12 | yh) >>> 0];
  if (!plain)
    out.push(random(), chance(60) ? 0x04000400 : (below(0x2000) << 16 | below(0x2000)) >>> 0);
  return out;
}

// One list: where to draw, the textures and their tiles, then six settings with
// a few shapes each.
function commands() {
  const out = [], cycle = pick(0, 0, 1), depth4 = pick(2, 2, 2, 3), width = pick(320, 317, 64),
    height = 100;
  // Both buffers mostly start on a word, sometimes between two.
  const color = COLOR + (depth4 === 2 && chance(20) ? 2 : 0), z = DEPTH + (chance(20) ? 2 : 0);
  out.push((0x3F000000 | (depth4 === 2 && chance(10) ? 3 << 21 : 0) | depth4 << 19 |
    width - 1) >>> 0, color,
    0x3E000000, z);
  out.push(0x2D000000 | below(8) << 12 | below(8), (width - below(3)) << 14 | height * 4);
  out.push(0x3D000000 | 2 << 19 | 63, TEXTURE + below(256) * 8);
  // Texture memory: two loads of everything, and a palette in the upper half.
  out.push(0x35000000 | 2 << 19, 7 << 24, 0x33000000, (7 << 24 | 1023 << 12 | below(2048)) >>> 0);
  out.push(0x35000000 | 256, 6 << 24, 0x30000000, (6 << 24 | 255 << 14) >>> 0);
  for (let t = 0; t < 8; t++) {
    const s = below(64) * 4 + below(4), v = below(64) * 4 + below(4),
      one = (random() & 0xFFFFF) >>> 0;
    const kind = pick([0, 2], [0, 3], [2, 0], [2, 1], [3, 0], [3, 1], [3, 2], [4, 0], [4, 1],
      [2, 2], chance(10) ? [1, 2] : [0, 2], [below(5), below(4)]);
    if (kind[0] === 1 && kind[1] !== 2) kind[0] = 0;
    out.push((0x35000000 | kind[0] << 21 | kind[1] << 19 | below(20) << 9 | below(512)) >>> 0,
      (t << 24 | below(16) << 20 | one) >>> 0);
    out.push((0x32000000 | s << 12 | v) >>> 0,
      (t << 24 | s + below(256) << 12 | v + below(256)) >>> 0);
  }
  for (let n = 0; n < 6; n++) {
    out.push(...modes(cycle));
    // Any combination, or one of the usual: texture times shade, texture alone.
    out.push(...(chance(70) ? [(0x3C000000 | random() & 0xFFFFFF) >>> 0, random()]
      : pick([0x3C121824, 0xFF33FFFF], [0x3CFFFFFF, 0xFFFCF279], [0x3C26A004, 0x1F1093FF])));
    out.push(0x38000000, random(), 0x39000000, random(),
      (0x3A000000 | below(32) << 8 | below(256)) >>> 0, random(),
      0x3B000000, random());
    out.push(0x2C000000 | random() & 0x3FFFFF, random(), 0x2E000000, random());
    out.push(0x2A000000 | random() & 0xFFFFFF, random(), 0x2B000000, random() & 0xFFFFFFF);
    for (let k = 1 + below(3); k--;)
      out.push(...(chance(75) ? triangle(width, height) : rectangle(width, height, cycle)));
  }
  return out;
}

let fours = 0, changed = 0;
for (let n = 0; n < lists; n++) {
  seed = Math.imul(firstSeed + n, 0x9E3779B1) | 1;
  for (let i = 0; i < 8; i++) random();
  const [fast, plain] = cores, flat = chance(50), start = COLOR >> 2;
  // Every few lists new contents for the picture, the depths and the textures.
  if (n % 4 === 0) {
    for (let i = 0; i < SIZE >> 2; i++) {
      fast.words[start + i] = random();
      fast.words[(DEPTH >> 2) + i] = flat ? 0xFFFCFFFC : random();
      fast.words[(TEXTURE >> 2) + i % 0x2000] = random();
    }
    for (let i = 0; i < SIZE >> 1; i++) {
      fast.ninth[(COLOR >> 1) + i] = random() & 3;
      fast.ninth[(DEPTH >> 1) + i] = flat ? 0 : random() & 3;
    }
    plain.bytes.set(fast.bytes.subarray(COLOR, TEXTURE + 0x8000), COLOR);
    plain.ninth.set(fast.ninth.subarray(COLOR >> 1, (DEPTH + SIZE) >> 1), COLOR >> 1);
  }
  const before = fast.words.slice(start, start + 8000), list = commands();
  for (const c of cores) {
    c.words.set(list, LIST >> 2);
    c.exports.n64_debug(LIST + list.length * 4);
  }
  // What the plain core drew must be there byte for byte.
  const same = (a, b, from, to) => Buffer.compare(a.subarray(from, to), b.subarray(from, to)) === 0;
  assert.ok(same(fast.bytes, plain.bytes, COLOR - 64, DEPTH - 64),
    `the same picture (--seed=${firstSeed + n} --lists=1, or from --seed=${firstSeed + (n & ~3)})`);
  assert.ok(same(fast.bytes, plain.bytes, DEPTH - 64, DEPTH + SIZE), `the same depths (seed ` +
    `${firstSeed + n})`);
  assert.ok(same(fast.ninth, plain.ninth, (COLOR >> 1) - 32, (DEPTH + SIZE) >> 1),
    `the same ninth bits (seed ${firstSeed + n})`);
  for (let i = 0; i < 8000; i++) if (before[i] !== fast.words[start + i]) changed++;
}
fours = cores[0].exports.n64_debug(33);
assert.equal(cores[1].exports.n64_debug(33), 0, 'one core draws the plain way only');
assert.ok(fours > lists * 20 && changed > lists * 100, 'enough was drawn to mean something');
console.log(`N64 drawing: ${lists} random lists come out the same four pixels at a time ` +
  `(${fours} lines) and one by one`);
