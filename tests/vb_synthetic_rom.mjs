// vb_synthetic_rom.mjs — checks the Virtual Boy core with a small test
// cartridge made here: the processor's sums, floats and bit strings, the
// picture for each eye, a tone, the timer's interrupt, the controller, save
// memory, the views, the overclock and save states.
//
// What the answers should be comes from Guy Perfect's "Virtual Boy - Sacred
// Tech Scroll", worked out by hand here rather than copied from the core.
//
// Usage: node tests/vb_synthetic_rom.mjs [core.wasm]
//        node tests/vb_synthetic_rom.mjs --rom <file>   (only writes the cartridge)
// Node 26 can hang on exit without this (see core_contract.mjs).
import { setFlagsFromString } from 'node:v8';
setFlagsFromString('--no-concurrent-sparkplug');
import assert from 'node:assert/strict';
import { readFileSync, writeFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';

const SIZE = 0x4000, RESULTS = 0x05001000, COUNT = 0x05000000, TICKS = 0x05000004,
  PAD = 0x05000008, SAVE = 0x06000000;
const Z = 1, S = 2, OV = 4, CY = 8, INEXACT = 0x10, UNDER = 0x20, OVER = 0x40, BY_ZERO = 0x80,
  INVALID = 0x100;

// ---- a small assembler: each function gives an instruction's halfwords ----
const one = (op, to, from = 0) => [op << 10 | (to & 31) << 5 | from & 31];
const two = (op, to, from, value) => [...one(op, to, from), value & 0xFFFF];
const movhi = (to, from, v) => two(0x2F, to, from, v),
  movea = (to, from, v) => two(0x28, to, from, v);
const set = (to, v) => [...movhi(to, 0, (v + 0x8000 >>> 16)), ...movea(to, to, v)];
const store = (size, value, base, at = 0) =>
  two({ 1: 0x34, 2: 0x35, 4: 0x37 }[size], value, base, at);
const load = (size, to, base, at = 0) => two({ 1: 0x30, 2: 0x31, 4: 0x33 }[size], to, base, at);
const branch = (condition, bytes) => [0x8000 | condition << 9 | bytes & 0x1FF];
const float = (sub, to, from) => [...one(0x3E, to, from), sub << 10];
const flagsTo = to => one(0x1D, to, 5), flagsFrom = from => one(0x1C, from, 5);
const ALWAYS = 5, NOT_ZERO = 10, ZERO = 2;

// ---- the processor's checks: [name, instruction on r6 and r7, r6, r7,
// what r6 becomes, the flags, and what r30 becomes where it matters] ----
const f32 = v => new Uint32Array(new Float32Array([v]).buffer)[0];
const SUMS = [
  ['add with carry', one(1, 6, 7), 0xFFFFFFFF, 1, 0, Z | CY],
  ['add past the top', one(1, 6, 7), 0x7FFFFFFF, 1, 0x80000000, S | OV],
  ['add a small number', one(0x11, 6, -3), 2, 0, 0xFFFFFFFF, S],
  ['subtract', one(2, 6, 7), 5, 7, 0xFFFFFFFE, S | CY],
  ['subtract past the bottom', one(2, 6, 7), 0x80000000, 1, 0x7FFFFFFF, OV],
  ['compare', one(3, 6, 7), 9, 9, 9, Z],
  ['shift left', one(4, 6, 7), 0xC0000001, 1, 0x80000002, S | CY],
  ['shift by nothing', one(4, 6, 7), 3, 32, 3, 0],
  ['shift right', one(5, 6, 7), 3, 1, 1, CY],
  ['shift right with sign', one(7, 6, 7), 0x80000000, 31, 0xFFFFFFFF, S],
  ['multiply', one(8, 6, 7), -3, 5, -15, S, -1],
  ['multiply past 32 bits', one(8, 6, 7), 0x10000, 0x10000, 0, Z | OV, 1],
  ['multiply without sign', one(0xA, 6, 7), 0xFFFFFFFF, 2, 0xFFFFFFFE, S | OV, 1],
  ['divide', one(9, 6, 7), -7, 2, -3, S, -1],
  ['divide past the top', one(9, 6, 7), 0x80000000, -1, 0x80000000, S | OV, 0],
  ['divide without sign', one(0xB, 6, 7), 0xFFFFFFFF, 0x10, 0x0FFFFFFF, 0, 15],
  ['or', one(0xC, 6, 7), 0x0F, 0xF0, 0xFF, 0],
  ['and', one(0xD, 6, 7), 0x0F, 0xF0, 0, Z],
  ['exclusive or', one(0xE, 6, 7), 0xFFFFFFFF, 1, 0xFFFFFFFE, S],
  ['not', one(0xF, 6, 7), 0, 0, 0xFFFFFFFF, S],
  ['a flag as a number', [...one(3, 6, 7), ...one(0x12, 6, ZERO)], 4, 4, 1, Z],
  ['add a constant', two(0x29, 6, 7, -1), 0, 1, 0, Z | CY],
  ['and with a constant', two(0x2D, 6, 7, 0xFFFF), 0, 0xFFFF8000, 0x8000, 0],
  ['swap bytes', float(8, 6, 7), 0x12345678, 0, 0x12347856, null],
  ['swap halves', float(9, 6, 7), 0x12345678, 0, 0x56781234, null],
  ['turn the bits around', float(0xA, 6, 7), 0, 0x80000005, 0xA0000001, null],
  ['multiply halves', float(0xC, 6, 7), -4, 1000, -4000, null],
  ['float from a whole number', float(2, 6, 7), 0, -3, f32(-3), S | CY],
  ['whole number from a float, to even', float(3, 6, 7), 0, f32(2.5), 2, INEXACT],
  ['whole number from a float, cut off', float(0xB, 6, 7), 0, f32(-2.75), -2, S | INEXACT],
  ['float add', float(4, 6, 7), f32(1.5), f32(2.25), f32(3.75), 0],
  ['float subtract', float(5, 6, 7), f32(1), f32(1), 0, Z],
  ['float multiply', float(6, 6, 7), f32(-3), f32(0.5), f32(-1.5), S | CY],
  ['float divide, rounded', float(7, 6, 7), f32(1), f32(3), f32(1 / 3), INEXACT],
  ['float compare', float(0, 6, 7), f32(1), f32(2), f32(1), S | CY],
];

// ---- the cartridge. Its bytes must never change: a save state in
// tests/states belongs to it (see state_samples.mjs). ----
export function buildRom() {
  const rom = new Uint8Array(SIZE), view = new DataView(rom.buffer);
  let at = 0;
  const put = (...words) => {
    for (const w of words.flat()) { view.setUint16(at, w, true); at += 2; }
  };
  const poke = (address, value, size = 2) =>
    put(set(10, address), set(11, value), store(size, 11, 10));

  put(flagsFrom(0), set(3, 0x0500F000));               // interrupts allowed
  put(one(0x1E, 0, 0));                                // but not yet
  put(set(20, RESULTS));
  for (const [, code, a, b] of SUMS) {
    // Dividing or multiplying leaves r30; the flags start clear.
    put(set(6, a), set(7, b), set(30, 0), set(12, 0x1000), flagsFrom(12), code, flagsTo(8));
    put(store(4, 6, 20, 0), store(4, 8, 20, 4), store(4, 30, 20, 8), two(0x29, 20, 20, 12));
  }
  // Bit strings: 40 bits from bit 4 of one place to bit 7 of another, then
  // a search for the first 1 after 9 zeros.
  poke(0x05002000, 0x89ABCDE0, 4); poke(0x05002004, 0x01234567, 4);
  poke(0x05002010, 0xFFFFFFFF, 4); poke(0x05002014, 0xFFFFFFFF, 4);
  put(set(30, 0x05002000), set(29, 0x05002010), set(28, 40), set(27, 4), set(26, 7),
    one(0x1F, 0, 11));
  poke(0x05002020, 0x00000200, 4);
  put(set(30, 0x05002020), set(29, 0), set(28, 64), set(27, 0), one(0x1F, 0, 2));
  put(set(10, 0x05002030), store(4, 27, 10, 0), store(4, 28, 10, 4), store(4, 29, 10, 8));
  put(flagsTo(8), store(4, 8, 10, 12));
  poke(SAVE + 0x20, 0x5A, 1);

  // The picture: a world of character 1 (all 3), 16 x 8 dots at 100, 50, 4
  // dots nearer; an object of character 2 (columns 0 1 2 3 0 1 2 3) at 200, 80.
  poke(0x0005F842, 1);                                 // drawing starts over
  for (let row = 0; row < 8; row++) {
    poke(0x00078010 + row * 2, 0xFFFF);
    poke(0x00078020 + row * 2, 0xE4E4);
  }
  for (let i = 0; i < 4; i++) poke(0x00020000 + i * 2, 1);
  poke(0x0005F860, 0xE4); poke(0x0005F868, 0xE4);
  [0xC000, 100, 0xFFFC, 50, 0, 0, 0, 15, 7, 0, 0].forEach((v, i) =>
    poke(0x0003D800 + 31 * 32 + i * 2, v));
  poke(0x0003D800 + 30 * 32, 0xF000);                  // the objects
  poke(0x0003D800 + 29 * 32, 0x0040);                  // the end
  [200, 0xC000, 80, 2].forEach((v, i) => poke(0x0003E000 + i * 2, v));
  poke(0x0005F84E, 0); poke(0x0005F848, 0); poke(0x0005F84A, 0); poke(0x0005F84C, 0);
  for (let i = 0; i < 256; i++) if (i % 32 === 0) {
    // One brightness for all columns: written in a loop, 32 at a time.
    put(set(10, 0x0003DC00 + i * 2), set(13, 0x0003DE00 + i * 2), set(11, 0xFF), set(12, 32));
    put(store(2, 11, 10), store(2, 11, 13), one(0x11, 10, 2), one(0x11, 13, 2), one(0x11, 12, -1),
      branch(NOT_ZERO, -14));
  }
  poke(0x0005F824, 32); poke(0x0005F826, 64); poke(0x0005F828, 32); poke(0x0005F82A, 0);
  poke(0x0005F822, 0x0302);                            // the lights on
  poke(0x0005F842, 2);                                 // and drawing

  // The sound: a square wave at 5,000,000 / (32 x 356) = 439 Hz.
  for (let i = 0; i < 32; i++) poke(0x01000000 + i * 4, i < 16 ? 63 : 0, 1);
  poke(0x01000418, 0, 1); poke(0x01000404, 0xFF, 1); poke(0x01000410, 0xF0, 1);
  poke(0x01000414, 0, 1); poke(0x01000408, 1692 & 255, 1); poke(0x0100040C, 1692 >> 8, 1);
  poke(0x01000400, 0x80, 1);

  // The timer: an interrupt every 500 steps of 100 microseconds.
  poke(0x02000018, 499 & 255, 1); poke(0x0200001C, 499 >> 8, 1); poke(0x02000020, 9, 1);
  put(one(0x16, 0, 0));                                // interrupts from here on
  // For ever: count, and read the controller.
  put(set(14, COUNT), set(15, 0x02000000));
  const again = at;
  put(load(4, 16, 14, 0), one(0x11, 16, 1), store(4, 16, 14, 0));
  put(set(17, 0x84), store(1, 17, 15, 0x28));
  put(load(1, 17, 15, 0x28), two(0x2D, 17, 17, 2), branch(NOT_ZERO, -8));
  put(load(1, 17, 15, 0x10), two(0x2D, 17, 17, 255), load(1, 18, 15, 0x14),
    two(0x2D, 18, 18, 255), one(0x14, 18, 8), one(0xC, 17, 18), store(4, 17, 14, PAD - COUNT));
  put(branch(ALWAYS, again - at));

  // The timer's interrupt: counted, and answered by turning interrupts off and
  // on again. The clearing bit would do nothing while the count is still zero.
  at = SIZE - 0x1F0;
  put(set(24, TICKS), load(4, 25, 24, 0), one(0x11, 25, 1), store(4, 25, 24, 0));
  put(set(24, 0x02000000), set(25, 1), store(1, 25, 24, 0x20));
  put(set(25, 9), store(1, 25, 24, 0x20), one(0x19, 0));
  rom.set(new TextEncoder().encode('MULTI_EMU TEST'), SIZE - 0x220);
  // The console starts 16 bytes from the end: jump to the beginning.
  at = SIZE - 0x10;
  put(set(1, 0x07000000), one(6, 0, 1));
  return rom;
}

// ---- running it ----
async function boot(file, rom) {
  const { instance } = await WebAssembly.instantiate(readFileSync(file), {}), e = instance.exports;
  const at = e.emu_rom_buffer(rom.length);
  new Uint8Array(e.memory.buffer).set(rom, at);
  assert.equal(e.emu_load_rom(rom.length), 0);
  const view = () => new DataView(e.memory.buffer);
  return { e, word: a => view().getUint32(e.emu_ram_find(a), true),
    run: n => { for (let i = 0; i < n; i++) e.emu_run_frame(); },
    dot: (x, y) => { const p = e.emu_video_buffer() + y * e.emu_video_pitch() + x * 4;
      return [...new Uint8Array(e.memory.buffer, p, 3)]; } };
}

async function check(file) {
  const rom = buildRom(), vb = await boot(file, rom), { e, word, dot } = vb;
  vb.run(100);

  SUMS.forEach(([name, , , , out, flags, high], i) => {
    const at = RESULTS + i * 12;
    assert.equal(word(at).toString(16), (out >>> 0).toString(16), name);
    if (flags !== null)
      assert.equal(word(at + 4) & 0x1FF, flags, `${name}: flags ${word(at + 4).toString(16)}`);
    if (high !== undefined) assert.equal(word(at + 8), high >>> 0, `${name}: r30`);
  });
  // 0x01234567 89ABCDE0 from bit 4 on: 7 89ABCDE and so on, moved up by 7.
  const bits = (0x0123456789ABCDE0n >> 4n & (1n << 40n) - 1n) << 7n |
    ~((1n << 40n) - 1n << 7n) & (1n << 64n) - 1n;
  assert.equal(BigInt(word(0x05002010)) | BigInt(word(0x05002014)) << 32n, bits, 'bits copied');
  assert.equal(word(0x05002038), 9, 'zeros passed over in a search');
  assert.equal(word(0x0500203C) & Z, 0, 'found');
  console.log(`${SUMS.length} sums and floats and 2 bit strings: right`);

  // Timer: 100 frames are 2 seconds, less the time the start took.
  const ticks = word(TICKS);
  vb.run(500);
  assert.equal(word(TICKS) - ticks, 200, 'timer interrupts in 10 seconds');
  for (const [ours, theirs] of [[0, 0x800], [1, 0x400], [2, 0x200], [3, 0x100], [4, 4], [5, 8],
    [8, 0x20], [9, 0x10], [10, 0x1000], [11, 0x2000], [12, 0x40], [13, 0x8000], [14, 0x4000],
    [15, 0x80]]) {
    e.emu_set_input(0, 1 << ours);
    vb.run(2);
    assert.equal(word(PAD), theirs | 2, `button ${ours}`);
  }
  e.emu_set_input(0, 3);                               // up and down at once
  vb.run(2);
  assert.equal(word(PAD), 2);
  e.emu_set_input(0, 0);
  console.log('timer, interrupts and all 14 buttons: right');

  // The picture. Nearer things are further right for the left eye.
  const lit = (x, y) => dot(x, y)[0], bright = lit(104, 50);
  assert.ok(bright > 150, `the brightest dot is ${bright}`);
  assert.deepEqual(dot(104, 50).slice(1), [0, 0], 'red');
  assert.deepEqual([103, 104, 119, 120].map(x => lit(x, 53) > 0), [false, true, true, false]);
  assert.deepEqual([49, 50, 57, 58].map(y => lit(110, y) > 0), [false, true, true, false]);
  const shades = [200, 201, 202, 203].map(x => lit(x, 80));
  assert.ok(shades[0] === 0 && shades[1] > 0 && shades[2] > shades[1] && shades[3] === bright,
    `shades ${shades}`);
  e.emu_set_view(1, 0x00FF00);                         // the right eye, in green, at once
  assert.deepEqual([95, 96, 111, 112].map(x => dot(x, 50)[1] > 0), [false, true, true, false]);
  assert.equal(dot(100, 50)[0], 0);
  e.emu_set_view(2, 0xFF0000);
  assert.deepEqual(dot(98, 50), [0, bright, bright], 'cyan for the right eye alone');
  assert.deepEqual(dot(118, 50), [bright, 0, 0], 'red for the left');
  for (const [view, left] of [[3, 104], [4, 96]]) {
    e.emu_set_view(view, 0xFF0000);
    assert.equal(e.emu_video_width(), 768);
    assert.ok(lit(left, 50) && !lit(left - 1, 50) && lit(384 + 200 - left, 50) &&
      !lit(384 + 199 - left, 50), `view ${view}`);
  }
  e.emu_set_view(0, 0xFF0000);
  console.log('picture, its shades and all 5 views: right');

  // The tone: how often the sound rises through its middle in 2 seconds.
  let rises = 0, before = 0, peak = 0;
  for (let f = 0; f < 100; f++) {
    e.emu_run_frame();
    const s = new Int16Array(e.memory.buffer, e.emu_audio_buffer(), e.emu_audio_frames() * 2);
    for (let i = 0; i < s.length; i += 2) {
      if (s[i] > 0 && before <= 0) rises++;
      if (s[i]) before = s[i];
      peak = Math.max(peak, Math.abs(s[i]));
    }
  }
  assert.ok(Math.abs(rises / 2 - 5e6 / 32 / 356) < 1.5, `tone of ${rises / 2} Hz`);
  assert.ok(peak > 1000 && peak < 32767, `peak ${peak}`);

  // Save memory, and through a reset.
  assert.equal(e.emu_save_ram_size(), 0x4000);
  const save = new Uint8Array(e.memory.buffer, e.emu_save_ram(), 0x4000);
  assert.equal(save[0x20], 0x5A);
  save[0x30] = 0x77;
  e.emu_reset(1);
  assert.deepEqual([word(COUNT), save[0x30]], [0, 0x77]);
  const plain = rom.slice();
  for (let i = 0; i < SIZE; i += 2)                    // the same without its save memory
    if (plain[i + 1] >> 2 === 0x2F && plain[i + 3] === 6) { plain[i + 3] = 5; plain[i + 2] = 1; }
  assert.equal((await boot(file, plain)).e.emu_save_ram_size(), 0);

  // Overclock: twice the work, but the timer keeps its pace.
  const work = async percent => {
    const v = await boot(file, rom);
    v.e.emu_set_overclock(percent);
    v.run(100);
    const from = v.word(COUNT), t = v.word(TICKS);
    v.run(100);
    return [v.word(COUNT) - from, v.word(TICKS) - t];
  };
  const [normal, twice] = [await work(100), await work(200)];
  assert.equal(normal[1], twice[1]);
  assert.ok(twice[0] > normal[0], `${normal[0]} rounds, ${twice[0]} at 200%`);

  // A save state: what follows is the same, in a new core too.
  vb.run(50);
  const size = e.emu_state_save();
  const state = new Uint8Array(e.memory.buffer, e.emu_state_buffer(), size).slice();
  const other = await boot(file, rom);
  new Uint8Array(other.e.memory.buffer).set(state, other.e.emu_state_buffer());
  assert.equal(other.e.emu_state_load(size), 0);
  const out = v => {
    const all = [];
    for (let i = 0; i < 20; i++) {
      v.run(1);
      const { memory: { buffer } } = v.e;
      all.push(Buffer.from(new Uint8Array(buffer, v.e.emu_video_buffer(), 384 * 224 * 4)),
        Buffer.from(new Uint8Array(buffer, v.e.emu_audio_buffer(), v.e.emu_audio_frames() * 4)));
    }
    return Buffer.concat(all);
  };
  assert.ok(out(vb).equals(out(other)), 'the same after loading a state');
  console.log('tone, save memory, overclock and save states: right');
  console.log('PASS');
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  if (process.argv[2] === '--rom') writeFileSync(process.argv[3], buildRom());
  else await check(process.argv[2] ?? new URL('../player/cores/vb.wasm', import.meta.url));
}
