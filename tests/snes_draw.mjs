// The Super Nintendo's drawing, with random scenes: node tests/snes_draw.mjs [core.wasm] [scenes]
//   Random video memory, colors, sprites and registers, in every mode, while a
//   small program changes registers partway along the lines. The pictures must
//   stay as they were: their checksum comes from the core as it drew before
//   December 2026, pixel by pixel, checked in 783 games. If drawing is made
//   more accurate on purpose, look at what changed and put the new one here.
import { readFileSync } from 'node:fs';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { Core } from '../player/js/core.js';
import { samples } from './state_samples.mjs';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const wasm = process.argv[2] ?? join(root, 'player/cores/snes.wasm'),
  scenes = +(process.argv[3] ?? 300);
const EXPECTED = { 300: 'beac001e' };

// Random numbers, the same every time. The first constant is one of Chris
// Wellons's hash-prospector results.
let seed = 1;
const rnd = n => {
  seed = Math.imul(seed ^ seed >>> 15, 0x2C1B3C6D) + 0x9E3779B9 | 0;
  return ((seed ^ seed >>> 13) >>> 0) % n;
};

const core = new Core(new WebAssembly.Instance(new WebAssembly.Module(readFileSync(wasm)), {})
  .exports);
core.loadRom(samples().find(s => s.core === 'snes').rom);
for (let i = 0; i < 5; i++) core.runFrame();
const base = Uint8Array.from(core.saveState());

// The state's own list of its values says where each one is.
const text = Buffer.from(base).toString('latin1'),
  list = text.match(/\d+\n(?:[a-z]\d(?:\*\d+)? \d+ [\w.\[\]]+\n)+/)[0];
const size = +list.split('\n')[0], places = new Map();
for (const line of list.split('\n').slice(1)) {
  const [type, at, name] = line.split(' ');
  if (name) places.set(name, { size: +type[1], count: +(type.split('*')[1] ?? 1), at: +at });
}
let start = -1;                                  // the chunk: its name, its size, the values
for (let i = text.indexOf('SNES'); i >= 0; i = text.indexOf('SNES', i + 1))
  if (new DataView(base.buffer).getUint32(i + 4, true) === size) start = i + 8;
if (start < 0) throw new Error('the state has no values');

// A random scene, put into a copy of the state value by value.
function scene() {
  const s = base.slice(), v = new DataView(s.buffer);
  const set = (name, value, i = 0) => {
    const p = places.get(name), at = start + p.at + i * p.size;
    if (p.size === 1) s[at] = value;
    else if (p.size === 2) v.setUint16(at, value, true);
    else v.setUint32(at, value, true);
  };
  const byte = () => rnd(256), some = () => rnd(3) ? 0 : byte();
  const empty = rnd(4);                          // some scenes have many see-through pixels
  for (let i = 0; i < 0x8000; i++) set('vram', empty && rnd(4) < empty ? 0 : rnd(65536), i);
  for (let i = 0; i < 256; i++) set('cgram', rnd(32768), i);
  for (let i = 0; i < 544; i++) set('oam', byte(), i);
  if (rnd(2)) for (let i = 0; i < 128; i++) set('oam', rnd(3) ? 240 : byte(), i * 4 + 1);
  for (const r of ['obsel', 'm7sel', 'w12sel', 'w34sel', 'wobjsel', 'wbglog', 'wobjlog', 'cgadsub'])
    set(r, byte());
  set('bgmode', rnd(8) | byte() & 0xF8);
  set('inidisp', rnd(4) ? 15 : rnd(16));
  set('mosaic', some()); set('mosaic_line', 1);
  set('tm', rnd(4) ? 31 : byte()); set('ts', rnd(3) ? 31 : byte());
  set('tmw', some()); set('tsw', some()); set('cgwsel', rnd(2) ? byte() : byte() & 15);
  set('setini', rnd(3) ? some() & 0x4A : byte() & 0x4F); set('field', rnd(2));
  for (let i = 0; i < 4; i++) {
    set('bgsc', byte(), i);
    set('bghofs', rnd(65536), i);
    set('bgvofs', rnd(1024), i);
    set('wh', byte(), i);
  }
  for (let i = 0; i < 2; i++) set('bgnba', byte(), i);
  for (let i = 0; i < 3; i++) set('coldata', rnd(32), i);
  for (const r of ['m7a', 'm7b', 'm7c', 'm7d']) set(r, rnd(2) ? rnd(65536) : rnd(1024));
  for (const r of ['m7x', 'm7y', 'm7hofs', 'm7vofs']) set(r, rnd(8192));
  set('oamadd', rnd(2) ? 0x8000 | rnd(256) : 0);
  set('nmitimen', 0); set('hdma_en', 0);
  // The program: LDA #n, STA $21xx, now and then a wait (NOPs), for ever.
  const code = [0x78], quiet = rnd(2);
  while (code.length < 700) {
    if (!quiet && !rnd(6)) {
      const r = rnd(20), value = r === 0 ? rnd(16) : r === 17 ? byte() & 0x4A : byte();
      code.push(0xA9, value, 0x8D, r === 0 ? 0 : 0x22 + r, 0x21);
    } else code.push(0xEA, 0xEA, 0xEA);
  }
  code.push(0x4C, 0x00, 0x10);
  code.forEach((b, i) => set('wram', b, 0x1000 + i));
  set('cpu.pb', 0x7E);
  set('cpu.pc', 0x1000);
  set('cpu.e', 1);
  set('cpu.p', 0x34);
  set('cpu.waiting', 0);
  set('cpu.stopped', 0);
  set('cpu.nmi_pending', 0);
  return s;
}

// One frame of each scene, all added up in one checksum.
let hash = 0xCBF29CE4, colors = 0;
for (let n = 0; n < scenes; n++) {
  core.loadState(scene());
  core.runFrame();
  const d = new Uint32Array(Uint8Array.from(core.video().data).buffer);
  colors += new Set(d).size > 16;
  for (const c of d) hash = Math.imul(hash ^ c, 0x01000193) ^ hash >>> 15;
}
const got = (hash >>> 0).toString(16), want = EXPECTED[scenes];
const ok = got === want || (process.argv[3] && !want);
console.log(`${ok && colors > scenes / 3 ? 'PASS' : 'FAIL'}  ${scenes} random scenes, ${colors} ` +
  `of them colorful: ${got}${ok ? '' : `, expected ${want}`}`);
process.exit(ok && colors > scenes / 3 ? 0 : 1);
