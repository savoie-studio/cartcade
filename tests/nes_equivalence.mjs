// nes_equivalence.mjs — checks that the MULTI_EMU NES core behaves exactly
// like the NES_EMU core it was ported from.
//
// Not part of run_all.sh: version 1.0 changed the core's timing on purpose, so
// it no longer matches. Kept for tracking down when a difference came in.
//
// Usage: node tests/nes_equivalence.mjs <reference.wasm> <rom>... [--frames N]
//
// <reference.wasm> is NES_EMU's installed BUILD 6.23 core, for example
// custom.wasm (unpublished). Both cores get the
// same ROM and the same input every frame; the picture, the sound and the
// battery RAM must match exactly, frame by frame.
// Node 26 can deadlock on exit while V8's background baseline compiler waits
// for a garbage collection (seen in this project: a finished test hung for
// over 10 minutes). Compiling on the main thread avoids it.
import { setFlagsFromString } from 'node:v8';
setFlagsFromString('--no-concurrent-sparkplug');
import { readFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { dirname, join, basename } from 'node:path';

const args = process.argv.slice(2);
let frames = 1200;
const fi = args.indexOf('--frames');
if (fi >= 0) { frames = +args[fi + 1]; args.splice(fi, 2); }
const [refPath, ...roms] = args;
if (!refPath || !roms.length) {
  console.error('Usage: node tests/nes_equivalence.mjs <reference.wasm> <rom>... [--frames N]');
  process.exit(2);
}
const here = dirname(fileURLToPath(import.meta.url));
const newPath = join(here, '..', 'player', 'cores', 'nes.wasm');

async function instantiate(path) {
  const { instance } = await WebAssembly.instantiate(readFileSync(path), {});
  instance.exports._initialize?.();
  return instance.exports;
}

// Same scripted input as the contract test: every NES button over time,
// never opposite directions together.
function inputFor(frame, port) {
  const phase = (frame + port * 37) % 240;
  let b = 0;
  if (phase < 40) b |= 1 << 3;
  else if (phase < 80) b |= 1 << 1;
  if (phase % 30 < 8) b |= 1 << 4;
  if (phase % 50 < 6) b |= 1 << 5;
  if (phase === 100 || phase === 101) b |= 1 << 10;
  if (phase === 210) b |= 1 << 11;
  return b;
}

// Virtual pad -> NES byte (A, B, Select, Start, Up, Down, Left, Right).
function nesByte(b) {
  const map = [[4, 0], [5, 1], [11, 2], [10, 3], [0, 4], [1, 5], [2, 6], [3, 7]];
  return map.reduce((v, [from, to]) => v | (((b >> from) & 1) << to), 0);
}

// Where two arrays first differ, or -1.
function firstDiff(a, b) {
  const n = Math.min(a.length, b.length);
  for (let i = 0; i < n; i++) if (a[i] !== b[i]) return i;
  return a.length === b.length ? -1 : n;
}

let failures = 0;
for (const romPath of roms) {
  const rom = readFileSync(romPath);
  const ref = await instantiate(refPath);
  const cur = await instantiate(newPath);
  new Uint8Array(ref.memory.buffer, ref.nes_get_rom_ptr(), rom.length).set(rom);
  const refRc = ref.nes_load_rom(rom.length);
  new Uint8Array(cur.memory.buffer, cur.emu_rom_buffer(rom.length), rom.length).set(rom);
  const curRc = cur.emu_load_rom(rom.length);
  const name = basename(romPath);
  if (refRc !== 0 || curRc !== 0) {
    const same = (refRc === 0) === (curRc === 0);
    console.log(`${same ? 'ok  ' : 'FAIL'}  ${name}: both reject = ${same} (reference ${refRc}, ` +
      `new ${curRc})`);
    if (!same) failures++;
    continue;
  }
  const battery = (rom[6] & 2) !== 0;
  let problem = null;
  for (let f = 0; f < frames && !problem; f++) {
    const p0 = inputFor(f, 0), p1 = inputFor(f, 1);
    ref.nes_set_input(nesByte(p0));
    ref.nes_set_input2(0x100 | nesByte(p1));
    ref.nes_run_frame();
    cur.emu_set_input(0, p0);
    cur.emu_set_input(1, p1);
    cur.emu_run_frame();

    const rv = new Uint8Array(ref.memory.buffer, ref.nes_get_framebuffer_ptr(), 256 * 240 * 4);
    const cv = new Uint8Array(cur.memory.buffer, cur.emu_video_buffer(), 256 * 240 * 4);
    let d = firstDiff(rv, cv);
    if (d >= 0) { problem = `frame ${f}: picture differs at pixel ${d >> 2}`; break; }

    const rn = ref.nes_get_audio_sample_count();
    const ra = new Int16Array(ref.memory.buffer, ref.nes_get_audio_buffer_ptr(), rn);
    const cn = cur.emu_audio_frames();
    const ca = new Int16Array(cur.memory.buffer, cur.emu_audio_buffer(), cn * 2);
    if (rn !== cn) { problem = `frame ${f}: ${rn} vs ${cn} audio samples`; break; }
    for (let i = 0; i < rn; i++) {
      if (ra[i] !== ca[i * 2] || ra[i] !== ca[i * 2 + 1]) {
        problem = `frame ${f}: audio differs at sample ${i}`;
        break;
      }
    }
    if (problem) break;

    if (battery) {
      const size = cur.emu_save_ram_size();
      if (size !== ref.nes_get_prgram_size()) {
        problem = `save size ${size} vs ${ref.nes_get_prgram_size()}`;
        break;
      }
      const rs = new Uint8Array(ref.memory.buffer, ref.nes_get_prgram_ptr(), size);
      const cs = new Uint8Array(cur.memory.buffer, cur.emu_save_ram(), size);
      d = firstDiff(rs, cs);
      if (d >= 0) { problem = `frame ${f}: battery RAM differs at byte ${d}`; break; }
    }
  }
  if (problem) { failures++; console.log(`FAIL  ${name}: ${problem}`); }
  else console.log(`ok    ${name}: ${frames} frames identical (picture, ` +
    `sound${battery ? ', battery RAM' : ''})`);
}
console.log(failures ? `\n${failures} ROM(s) differ` : '\nAll identical');
process.exitCode = failures ? 1 : 0;
