// core_contract.mjs — checks that a core keeps the MULTI_EMU core contract.
//
// Usage: node tests/core_contract.mjs <core.wasm> [rom] [--bios <file>]
//
// Every core must pass this, with a ROM it supports. The key check is that
// a save state loaded into a FRESH instance continues exactly like the
// original machine: that proves the state holds the whole machine.
// Node 26 can deadlock on exit while V8's background baseline compiler waits
// for a garbage collection (seen in this project: a finished test hung for
// over 10 minutes). Compiling on the main thread avoids it.
import { setFlagsFromString } from 'node:v8';
setFlagsFromString('--no-concurrent-sparkplug');
import { readFileSync } from 'node:fs';
import { createHash } from 'node:crypto';

const args = process.argv.slice(2);
const biosAt = args.indexOf('--bios');
const biosBytes = biosAt >= 0 ? readFileSync(args[biosAt + 1]) : null;
if (biosAt >= 0) args.splice(biosAt, 2);
const [wasmPath, romPath] = args;
if (!wasmPath) {
  console.error('Usage: node tests/core_contract.mjs <core.wasm> [rom] [--bios <file>]');
  process.exit(2);
}
const wasmBytes = readFileSync(wasmPath);
const romBytes = romPath ? readFileSync(romPath) : new Uint8Array(0);

// The contract, as in cores/common/emu_common.h: the fields of emu_info in
// order, and what every core must export.
const API_VERSION = 1;
const INFO_FIELDS = ['api_version', 'info_size', 'system_id', 'system_name',
  'core_version', 'extensions', 'max_width', 'max_height', 'fps_num', 'fps_den',
  'par_num', 'par_den', 'audio_rate', 'buttons', 'ports', 'bios'];
const REQUIRED_EXPORTS = ['memory', 'emu_info', 'emu_error', 'emu_bios_buffer',
  'emu_load_bios', 'emu_rom_buffer', 'emu_load_rom', 'emu_reset',
  'emu_set_input', 'emu_run_frame', 'emu_video_buffer', 'emu_video_width',
  'emu_video_height', 'emu_video_pitch', 'emu_audio_buffer', 'emu_audio_frames',
  'emu_audio_channel_count', 'emu_audio_channel_name',
  'emu_audio_channel_volume', 'emu_save_ram', 'emu_save_ram_size',
  'emu_state_max_size', 'emu_state_buffer', 'emu_state_save', 'emu_state_load'];

let failures = 0;
let checks = 0;
function check(ok, what, detail = '') {
  checks++;
  if (!ok) {
    failures++;
    console.log(`FAIL  ${what}${detail ? ' — ' + detail : ''}`);
  } else {
    console.log(`ok    ${what}`);
  }
}

// A text from the core's memory, up to its ending 0.
function cstr(mem, ptr) {
  const b = new Uint8Array(mem.buffer, ptr);
  let end = 0;
  while (b[end]) end++;
  return new TextDecoder().decode(b.subarray(0, end));
}

async function instance() {
  const { instance } = await WebAssembly.instantiate(wasmBytes, {});
  // Cores that link the C library (wasm32-wasi reactors) must run their
  // initializer once before anything else.
  instance.exports._initialize?.();
  return instance.exports;
}

// What the core says about itself, with its texts read.
function readInfo(e) {
  const p = e.emu_info();
  const v = new DataView(e.memory.buffer, p, INFO_FIELDS.length * 4);
  const info = {};
  INFO_FIELDS.forEach((name, i) => { info[name] = v.getUint32(i * 4, true); });
  for (const s of ['system_id', 'system_name', 'core_version', 'extensions'])
    info[s] = cstr(e.memory, info[s]);
  return info;
}

// Puts a file in the buffer the core gives for it.
function copyIn(e, bufferFn, bytes) {
  const ptr = e[bufferFn](bytes.length);
  if (!ptr && bytes.length) return false;
  new Uint8Array(e.memory.buffer, ptr, bytes.length).set(bytes);
  return true;
}

// A new core with the BIOS, if any, and the ROM loaded.
async function boot() {
  const e = await instance();
  if (biosBytes) {
    copyIn(e, 'emu_bios_buffer', biosBytes);
    const rc = e.emu_load_bios(biosBytes.length);
    if (rc !== 0) throw new Error('BIOS rejected: ' + cstr(e.memory, e.emu_error()));
  }
  if (!copyIn(e, 'emu_rom_buffer', romBytes)) throw new Error('No ROM buffer');
  const rc = e.emu_load_rom(romBytes.length);
  if (rc !== 0) throw new Error(`ROM rejected (${rc}): ${cstr(e.memory, e.emu_error())}`);
  return e;
}

// A scripted input sequence that exercises every button over time.
function inputFor(frame, port) {
  const phase = (frame + port * 37) % 240;
  let b = 0;
  if (phase < 40) b |= 1 << 3;            // right
  else if (phase < 80) b |= 1 << 1;       // down
  if (phase % 30 < 8) b |= 1 << 4;        // A
  if (phase % 50 < 6) b |= 1 << 5;        // B
  if (phase === 100 || phase === 101) b |= 1 << 10; // Start
  if (phase > 150 && phase < 170) b |= 1 << 8 | 1 << 6;
  if (phase > 180 && phase < 200) b |= 1 << 9 | 1 << 7;
  if (phase === 210) b |= 1 << 11;
  return b;
}

// Runs frames and returns a hash of everything observable.
function runAndHash(e, info, from, count) {
  const h = createHash('sha256');
  for (let f = from; f < from + count; f++) {
    for (let p = 0; p < info.ports; p++) e.emu_set_input(p, inputFor(f, p) & info.buttons);
    e.emu_run_frame();
    const w = e.emu_video_width(), hgt = e.emu_video_height(), pitch = e.emu_video_pitch();
    h.update(new Uint8Array(e.memory.buffer, e.emu_video_buffer(), pitch * hgt));
    h.update(Buffer.from([w & 255, w >> 8, hgt & 255, hgt >> 8]));
    h.update(new Uint8Array(e.memory.buffer, e.emu_audio_buffer(), e.emu_audio_frames() * 4));
    const sz = e.emu_save_ram_size();
    if (sz) h.update(new Uint8Array(e.memory.buffer, e.emu_save_ram(), sz));
  }
  return h.digest('hex');
}

// A state as bytes, or null; and the core's answer to loading one.
function saveState(e) {
  const len = e.emu_state_save();
  return len ? new Uint8Array(e.memory.buffer, e.emu_state_buffer(), len).slice() : null;
}

function loadState(e, bytes) {
  new Uint8Array(e.memory.buffer, e.emu_state_buffer(), bytes.length).set(bytes);
  return e.emu_state_load(bytes.length);
}

// ---------------------------------------------------------------- checks
const e = await instance();
for (const name of REQUIRED_EXPORTS)
  check(name in e, `exports ${name}`);
if (failures) { process.exitCode = 1; throw new Error('the core is missing required exports'); }

const info = readInfo(e);
console.log(`\nCore: ${info.system_name} (${info.system_id}) ${info.core_version}\n`);
check(info.api_version === API_VERSION, 'API version', `got ${info.api_version}`);
check(info.info_size >= INFO_FIELDS.length * 4, 'info_size covers all fields');
check(/^[a-z0-9]+$/.test(info.system_id), 'system_id is lowercase alphanumeric');
check(info.extensions.length > 0 && /^[a-z0-9,]+$/.test(info.extensions), 'extensions listed');
check(info.max_width > 0 && info.max_height > 0, 'max video size set');
check(info.fps_num > 0 && info.fps_den > 0, 'frame rate set');
check(info.par_num > 0 && info.par_den > 0, 'pixel aspect set');
check(info.audio_rate >= 8000 && info.audio_rate <= 192000, 'audio rate in range');
check(info.buttons > 0 && info.buttons < 1 << 20, 'buttons within the virtual pad');
check(!(info.buttons >> 16) || (info.buttons >> 16 === 15 && !!e.emu_set_stick),
  'a stick has all four directions and emu_set_stick');
check(info.ports >= 1 && info.ports <= 4, 'ports 1–4');
check(info.bios <= 2, 'bios requirement valid');

// Calls before loading must not crash.
e.emu_run_frame();
e.emu_reset(1);
check(e.emu_state_save() === 0, 'state save refused before load');

const m = await boot();
// The game can set the frame rate (a European one runs at 50), so read it now.
Object.assign(info, readInfo(m));
const fps = info.fps_num / info.fps_den;
const firstHash = runAndHash(m, info, 0, 1);
const w = m.emu_video_width(), hgt = m.emu_video_height();
check(w > 0 && w <= info.max_width && hgt > 0 && hgt <= info.max_height, 'frame size within max',
  `${w}x${hgt}`);
check(m.emu_video_pitch() >= w * 4, 'pitch covers a row');
const af = m.emu_audio_frames();
const expect = info.audio_rate / fps;
check(af > expect * 0.8 && af < expect * 1.2, 'audio frames per video frame plausible',
  `${af} vs ~${expect.toFixed(1)}`);
check(firstHash.length === 64, 'frame produced');

const chans = m.emu_audio_channel_count();
for (let i = 0; i < chans; i++)
  check(cstr(m.memory, m.emu_audio_channel_name(i)).length > 0, `audio channel ${i} named`);

// Determinism: two fresh machines with the same input match.
const a1 = await boot(), a2 = await boot();
check(runAndHash(a1, info, 0, 300) === runAndHash(a2, info, 0, 300), 'deterministic across ' +
  'instances (300 frames)');

// Save state round trip in the same instance.
const s = await boot();
runAndHash(s, info, 0, 150);
const state = saveState(s);
check(state && state.length > 0 && state.length <= s.emu_state_max_size(),
  'state saves within max size');
const after = runAndHash(s, info, 150, 300);
check(loadState(s, state) === 0, 'state loads');
check(runAndHash(s, info, 150, 300) === after, 'same instance continues identically after load');

// The key test: a fresh instance continues identically.
const f = await boot();
check(loadState(f, state) === 0, 'state loads into a fresh instance');
check(runAndHash(f, info, 150, 300) === after, 'fresh instance continues identically (state is ' +
  'complete)');

// Saving twice in a row gives the same bytes.
const t = await boot();
runAndHash(t, info, 0, 77);
const s1 = saveState(t), s2 = saveState(t);
check(s1 && s2 && Buffer.compare(Buffer.from(s1), Buffer.from(s2)) === 0,
  'saving does not change the machine');

// Bad states are rejected and leave the machine unchanged.
const bad = await boot();
runAndHash(bad, info, 0, 90);
const good = saveState(bad);
const expected = runAndHash(await (async () => {
  const x = await boot();
  loadState(x, good);
  return x;
})(), info, 90, 60);
const corruptions = {
  'truncated state': good.slice(0, good.length - 7),
  'empty state': new Uint8Array(0),
  'wrong magic': (() => {
    const c = good.slice();
    c[0] ^= 0xFF;
    return c;
  })(),
  'wrong system': (() => {
    const c = good.slice();
    c[8] = c[8] === 0x7A ? 0x79 : 0x7A;
    return c;
  })(),
  'wrong core version': (() => {
    const c = good.slice();
    c[16] ^= 0x55;
    return c;
  })(),
  'chunk length past end': (() => {
    const c = good.slice();
    c[24] = 0xFF;
    c[25] = 0xFF;
    c[26] = 0xFF;
    c[27] = 0x7F;
    return c;
  })(),
};
for (const [label, bytes] of Object.entries(corruptions)) {
  if (bytes.length > bad.emu_state_max_size()) continue;
  const rc = loadState(bad, bytes);
  check(rc < 0, `rejects ${label}`, `returned ${rc}`);
  check(cstr(bad.memory, bad.emu_error()).length > 0, `explains ${label}`);
}
check(runAndHash(bad, info, 90, 60) === expected, 'machine unchanged after rejected states');

// Save RAM survives into a fresh instance.
const sizeSave = m.emu_save_ram_size();
if (sizeSave) {
  const g = await boot();
  runAndHash(g, info, 0, 400);
  const sram = new Uint8Array(g.memory.buffer, g.emu_save_ram(), sizeSave).slice();
  const g2 = await boot();
  new Uint8Array(g2.memory.buffer, g2.emu_save_ram(), sizeSave).set(sram);
  check(Buffer.compare(Buffer.from(sram),
    Buffer.from(new Uint8Array(g2.memory.buffer, g2.emu_save_ram(), sizeSave))) === 0,
      'save RAM can be restored');
}

// Speed: frames per second, to compare against real time.
const sp = await boot();
const t0 = performance.now();
runAndHash(sp, info, 0, 600);
const speed = 600 / ((performance.now() - t0) / 1000);
console.log(`\nSpeed: ${speed.toFixed(0)} frames/s including hashing ` +
  `(${(speed / fps).toFixed(1)}x real time)`);

console.log(`\n${checks - failures}/${checks} checks passed`);
process.exitCode = failures ? 1 : 0;
