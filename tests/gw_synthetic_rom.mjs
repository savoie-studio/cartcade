// gw_synthetic_rom.mjs — checks the Game & Watch core with small programs
// made here, one for each kind of chip: sums, skips, calls, the buttons, the
// screen, the second's tick, the tunes and save states.
//
// What the answers should be is worked out by hand from the descriptions of
// the instructions.
//
// Usage: node tests/gw_synthetic_rom.mjs [core.wasm]
//        node tests/gw_synthetic_rom.mjs --rom <sm5a|sm510|sm511> <file>
// Node 26 can hang on exit without this (see core_contract.mjs).
import { setFlagsFromString } from 'node:v8';
setFlagsFromString('--no-concurrent-sparkplug');
import assert from 'node:assert/strict';
import { readFileSync, writeFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';

export const CHIPS = ['sm5a', 'sm510', 'sm511'];
// Places in memory: a row of 16 digits (13 on an SM5A) times 16, and a column.
const RESULTS = 0x00, SECONDS = 0x1A, BUTTONS = 0x1B, SCRATCH = 0x20, SCREEN = 0x60;

// ---- a small assembler ----
const LDA = 0x18, EXC = 0x10, EXCI = 0x14, ADD = 8, ADD11 = 9, COMA = 0xA, EXBLA = 0xB,
  TC = 0x52, TAM = 0x53, TIS = 0x58, TA0 = 0x5A, RC = 0x66, SC = 0x67, DECB = 0x6C,
  RETURN = 0x6E, RETURN_SKIP = 0x6F;
const lax = n => 0x20 | n, adx = n => 0x30 | n, reset = bit => 4 | bit, setBit = bit => 0xC | bit,
  test = bit => 0x54 | bit, point = place => [0x5F, place];

// The checks: [name, instructions, what the accumulator holds at the end].
// `m` puts a value in the scratch digit and points to it.
const m = v => [...point(SCRATCH), lax(v), EXC];
const checks = chip => [
  ['add', [...m(9), lax(8), ADD], 1],
  ['add with carry skips', [...m(7), SC, lax(8), ADD11, lax(5)], 0],
  ['the carry stays', [...m(7), SC, lax(8), ADD11, SC, lax(3), TC, COMA], 12],
  ['no carry, no skip', [...m(7), RC, lax(7), ADD11, COMA], 1],
  ['add a number, and skip', [lax(9), adx(8), COMA], 1],
  ['adding 10 never skips', [lax(9), adx(10), COMA], 12],
  ['only the first of two loads', [lax(4), lax(9)], 4],
  ['clear a bit', [...m(15), reset(1), LDA], 13],
  ['set a bit', [...m(1), setBit(3), LDA], 9],
  ['a set bit skips', [...m(4), lax(2), test(2), COMA], 2],
  ['an equal digit skips', [...m(6), lax(6), TAM, COMA], 6],
  ['zero skips', [lax(0), TA0, COMA], 0],
  ['the pointer counts down, past the end', [...point(SCRATCH), DECB, COMA, lax(0), EXBLA], 15],
  chip === 'sm5a' ? ['the pointer counts up to 8', [...point(SCRATCH | 7), lax(0), EXCI, COMA,
    lax(0), EXBLA], 8]
    : ['rotate through carry', [SC, lax(6), chip === 'sm510' ? 0x6B : 0x00], 11],
  ['a call, and a return that skips', [lax(5), 'call', COMA], 10],
];

// Where the chip goes after each place in a page of 64 (see gw_cpu.c).
const next = at => at >> 1 | ((at ^ at >> 1) & 1 ? 0 : 32);

// A program: the checks at the start, then a loop that sleeps until a button
// or a new second.
export function buildRom(chip) {
  const old = chip === 'sm5a', rom = new Uint8Array(old ? 1856 : 4096);
  const start = old ? 0x3C0 : 0xDC0, loop = old ? 0x000 : 0x400, sub = old ? 0x400 : 0x480;
  let page = start, at = 0;
  const free = old ? [0x040, 0x080, 0x0C0, 0x100, 0x140, 0x180, 0x1C0, 0x200]
    : [0x800, 0x840, 0x880, 0x8C0, 0x900, 0x940, 0x980, 0x9C0];
  const byte = b => { rom[page | at] = b; at = next(at); };
  const go = to => old ? [0x70 | to >> 6 & 15, 0x80 | to & 63]
    : [0x70 | to >> 6 & 15, to >> 4 & 0xC0 | to & 63];
  let left = 60;
  // Instructions that must stay together, on a new page when this is full.
  const put = (...bytes) => {
    if (bytes.length > left - 2) {
      const to = free.shift();
      go(to).forEach(byte);
      page = to; at = 0; left = 60;
    }
    bytes.forEach(byte);
    left -= bytes.length;
  };
  // A call goes to the subroutine's page: by a jump that notes the way back.
  const call = old ? [0xC0] : chip === 'sm510' ? [0x7C | 2, 0x40] : [0x68 | 2, 0x40];

  checks(chip).forEach(([, code], i) => {
    if (i >= 13) i += 3;                      // an SM5A's rows are 13 long
    put(...code.flatMap(c => c === 'call' ? call : [c]), ...point(RESULTS + i), EXC);
  });
  if (old) {
    put(lax(0), 0x01);                        // R low: every button is asked for
    for (let i = 0; i < 9; i++) put(lax(5), 0x62);
    put(0x5C);                                // the screen: outputs 0 and 2 of each group
  } else {
    if (chip === 'sm510') put(lax(1), 0x61);  // the tone
    else put(0x61, 0x00, 0x60, 0x31);         // the tune from its start, on
    for (let i = 0; i < 8; i++) put(0x63);
    if (chip === 'sm511') put(0x6D);          // and every button is asked for
    put(...point(SCREEN | 3), lax(5), EXC);
  }
  put(...go(loop));

  page = sub; at = 0;
  [COMA, RETURN_SKIP, RETURN].forEach(byte);

  // Each second adds one to a digit; the buttons go into another.
  page = loop; at = 0;
  const wait = old ? [0x5E, 0x00] : [0x5D], ask = chip === 'sm511' ? 0x50 : 0x6A;
  [...point(BUTTONS), ask, EXC, TIS].forEach(byte);
  const jump = page | at;                     // skipped when no second has passed
  byte(0);
  wait.forEach(byte);
  rom[jump] = 0x80 | at;
  [...point(SECONDS), LDA, adx(1), SC, EXC, ...wait].forEach(byte);
  if (chip !== 'sm511') return rom;
  // Sixteen notes of the same pitch, then the end.
  const out = new Uint8Array(4096 + 256);
  out.set(rom);
  out.fill(0x12, 4096, 4096 + 16);
  out.fill(0x01, 4096 + 16);
  return out;
}

// ---- running it ----
async function boot(file, rom) {
  const { instance: { exports: e } } = await WebAssembly.instantiate(readFileSync(file), {});
  const at = e.emu_rom_buffer(rom.length);
  assert.ok(at, 'the size is taken');
  new Uint8Array(e.memory.buffer).set(rom, at);
  assert.equal(e.emu_load_rom(rom.length), 0);
  const run = (frames, held = 0) => {
    for (let i = 0; i < frames; i++) { e.emu_set_input(0, held); e.emu_run_frame(); }
  };
  const digit = place => new Uint8Array(e.memory.buffer)[e.emu_ram_find(place)];
  // The pitch and loudness of a number of frames.
  const listen = frames => {
    let rises = 0, peak = 0, before = 0, samples = 0;
    for (let i = 0; i < frames; i++) {
      run(1);
      const s = new Int16Array(e.memory.buffer, e.emu_audio_buffer(), e.emu_audio_frames() * 2);
      samples += s.length / 2;
      for (let k = 0; k < s.length; k += 2) {
        if (s[k] > 0 && before <= 0) rises++;
        if (s[k]) before = s[k];
        peak = Math.max(peak, Math.abs(s[k]));
      }
    }
    return { pitch: rises * 48000 / samples, peak };
  };
  return { e, run, digit, listen };
}

async function check(file, chip) {
  const rom = buildRom(chip), g = await boot(file, rom), { e } = g;
  // Notes last 1/16 of a second and the first eight are heard here.
  g.run(6);
  const { pitch, peak } = g.listen(30);
  // The SM510's divider at 32768 / 8, and the tune's 31 ticks for two waves.
  const wanted = { sm5a: 0, sm510: 4096, sm511: 32768 / 15.5 }[chip];
  assert.ok(Math.abs(pitch - wanted) < 25, `${chip}: a tone of ${pitch} Hz, not ${wanted}`);
  assert.ok(chip === 'sm5a' ? peak < 200 : peak > 1000 && peak < 8000, `${chip}: loudness ${peak}`);
  if (chip === 'sm511') { g.run(60); assert.ok(g.listen(20).peak < 200, 'the tune ends'); }

  checks(chip).forEach(([name, , answer], i) =>
    assert.equal(g.digit(RESULTS + i + (i >= 13 ? 3 : 0)), answer, `${chip}: ${name}`));

  const from = g.digit(SECONDS), n = 5;
  g.run(60 * n);
  assert.equal(g.digit(SECONDS) - from, n, `${chip}: seconds`);
  // On the last line: Time, Game B, Game A and Alarm.
  assert.equal(g.digit(BUTTONS), 0);
  for (const [button, bit] of [[0x100, 1], [0x800, 2], [0x400, 4], [0x200, 8], [0x10, 8]]) {
    g.run(3, button);
    assert.equal(g.digit(BUTTONS), bit, `${chip}: button ${button.toString(16)}`);
  }
  g.run(70);
  assert.equal(g.digit(BUTTONS), 0, `${chip}: let go`);

  const lit = [];
  for (let i = 0; i < 256; i++) if (e.gw_debug_segment(i)) lit.push(i);
  assert.deepEqual(lit, chip === 'sm5a'
    ? Array.from({ length: 9 }, (_, i) => [0, 1, 4, 5].map(k => i * 8 + k)).flat() : [12, 14],
    `${chip}: the screen`);

  // A save state: what follows is the same, in a new core too.
  const size = e.emu_state_save();
  const state = new Uint8Array(e.memory.buffer, e.emu_state_buffer(), size).slice();
  const other = await boot(file, rom);
  new Uint8Array(other.e.memory.buffer).set(state, other.e.emu_state_buffer());
  assert.equal(other.e.emu_state_load(size), 0);
  const out = v => {
    const all = [];
    for (let i = 0; i < 70; i++) {
      v.run(1, i > 30 && i < 35 ? 0x400 : 0);
      const { memory: { buffer } } = v.e;
      all.push(Buffer.from(new Uint8Array(buffer, v.e.emu_audio_buffer(),
        v.e.emu_audio_frames() * 4)));
    }
    v.e.emu_state_save();
    return Buffer.concat([...all, Buffer.from(new Uint8Array(v.e.memory.buffer,
      v.e.emu_state_buffer(), size))]);
  };
  assert.ok(out(g).equals(out(other)), `${chip}: the same after loading a state`);
  console.log(`${chip}: ${checks(chip).length} sums and skips, buttons, seconds, screen, ` +
    'sound and save states: right');
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  if (process.argv[2] === '--rom') writeFileSync(process.argv[4], buildRom(process.argv[3]));
  else {
    const file = process.argv[2] ?? new URL('../player/cores/gw.wasm', import.meta.url);
    for (const chip of CHIPS) await check(file, chip);
    // Files that aren't such programs are refused.
    const { instance: { exports: e } } = await WebAssembly.instantiate(readFileSync(file), {});
    assert.equal(e.emu_rom_buffer(5000), 0);
    console.log('PASS');
  }
}
