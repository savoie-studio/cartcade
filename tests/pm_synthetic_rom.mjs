// pm_synthetic_rom.mjs — checks the Pokémon Mini core with a cartridge made
// here: sums, jumps and banks, the interrupts, a timer, the buttons, the
// picture, a tone, the save memory, the motor, the clock and save states,
// without a BIOS and with a small made-up one.
//
// What the answers should be is worked out by hand from the descriptions of
// the instructions and registers.
//
// Usage: node tests/pm_synthetic_rom.mjs [core.wasm]
//        node tests/pm_synthetic_rom.mjs --rom <file> | --bios <file>
// Node 26 can hang on exit without this (see core_contract.mjs).
import { setFlagsFromString } from 'node:v8';
setFlagsFromString('--no-concurrent-sparkplug');
import assert from 'node:assert/strict';
import { readFileSync, writeFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';

const SIZE = 0x20000, START = 0x2200, SUB = 0x2F00, FAR_SUB = 0x10100;
const TILES = 0x4000, SPRITES = 0x5000, ENTRIES = 0x2102;
// Places in memory. A sum's results are A, B and the flags.
const MAP = 0x1360, SPRITE_LIST = 0x1300;
const RESULTS = 0x1800, COUNT = 0x1900, TICKS = 0x1902, COPIES = 0x1903, READ_BACK = 0x1904,
  KEYS = 0x1910, SHAKES = 0x1918;
const EEPROM_AT = 0x1234, EEPROM_VALUE = 0x5A;
const FRAME_RATE = 4e6 / 65 / 856;

// ---- a small assembler ----
const low = v => v & 255, high = v => v >> 8 & 255;
const setHl = v => [0xC5, low(v), high(v)], setSc = v => [0x9F, v];
const port = (register, value) => [0xDD, register, value];    // with BR at the registers
const poke = (address, value) => [...setHl(address), 0xB5, value];

// Bits of the flags.
const Z = 1, C = 2, V = 4, N = 8, DECIMAL = 0x10, HALF = 0x20;
// [name, A, B, flags before, instructions, A, B and flags after]. They may be
// a function of the address they are put at.
const SUMS = [
  ['add, past the sign', 0x7F, 1, 0, [0x01], 0x80, 1, V | N],
  ['add, past the end', 0xFF, 1, 0, [0x01], 0, 1, Z | C],
  ['decimal add with carry', 0x58, 0x67, DECIMAL | C, [0x09], 0x26, 0x67, C],
  ['decimal subtract', 0x20, 0x35, DECIMAL, [0x11], 0x85, 0x35, C],
  ['add of 4 bits', 0x39, 0x24, HALF, [0x01], 0x0D, 0x24, N],
  ['subtract with carry', 0x10, 0x10, C, [0x19], 0xFF, 0x10, C | N],
  ['compare', 5, 9, 0, [0x31], 5, 9, C | N],
  ['and keeps the carry', 0xF0, 0x0F, C, [0x21], 0, 0x0F, Z | C],
  ['shift left', 0x81, 0, 0, [0xCE, 0x84], 2, 0, C],
  ['shift right, keeping the sign', 0x82, 0, V, [0xCE, 0x88], 0xC1, 0, N],
  ['rotate right through the carry', 1, 0, C, [0xCE, 0x98], 0x80, 0, C | N],
  ['negate', 1, 0, 0, [0xCE, 0xA4], 0xFF, 0, C | N],
  ['swap digits', 0x12, 0, 0, [0xF6], 0x21, 0, 0],
  ['pack', 9, 7, 0, [0xDE], 0x79, 7, 0],
  ['unpack', 0x79, 0, 0, [0xDF], 9, 7, 0],
  ['the sign, over B', 0x80, 0, 0, [0xCE, 0xA8], 0x80, 0xFF, 0],
  ['multiply', 0x55, 0, 0, [0xB2, 0x20, 0xCE, 0xD8, 0x42, 0x4B], 0xA0, 0x0A, 0],
  ['divide', 0x10, 0, 0, [...setHl(0x123), 0xCE, 0xD9, 0x42, 0x4B], 0x12, 3, 0],
  ['subtract 16 bits with carry', 0, 0x10, C, [...setHl(1), 0xCF, 0x0D], 0xFE, 0x0F, 0],
  ['add 16 bits, past the sign', 0xFF, 0x7F, 0, [...setHl(1), 0xCF, 0x01], 0, 0x80, V | N],
  ['a jump if less, with a sign', 0x80, 1, 0, [0x31, 0xCE, 0xE0, 2, 0x80], 0x80, 1, V],
  ['a jump not taken', 5, 5, 0, [0x31, 0xE7, 2, 0x80], 6, 5, 0],
  ['a loop on B', 1, 5, 0, [0x02, 3, 0xF5, 0xFD], 16, 0, Z],
  ['a call and a return', 1, 0, 0, at => [0xF2, low(SUB - at - 2), high(SUB - at - 2)], 2, 0, 0],
  ['a call into another bank', 1, 0, 0, at => {
    const by = 0x8000 + (FAR_SUB & 0x7FFF) - (at + 4) - 2;
    return [0xCE, 0xC4, FAR_SUB >> 15, 0xF2, low(by), high(by)];
  }, 3, 0, 0],
  ['everything put away and back', 7, 8, 0, [0xCF, 0xB9, 0xB0, 9, 0xCF, 0xBD], 7, 8, 0],
];

// The save memory's two lines: a bit is put on the data line, and the clock
// goes up and down.
const DATA = 4, CLOCK = 8, MOTOR = 0x10;
const line = value => port(0x61, value);
const sendBit = bit => [bit ? DATA : 0, bit ? DATA | CLOCK : CLOCK, bit ? DATA : 0].flatMap(line);
const sendByte = v => [...[7, 6, 5, 4, 3, 2, 1, 0].flatMap(i => sendBit(v >> i & 1)),
  ...sendBit(1)];                                        // and the chip's answer
const startSending = [DATA, DATA | CLOCK, CLOCK, 0].flatMap(line);
const stopSending = [0, CLOCK, DATA | CLOCK].flatMap(line);
const place = [0xA0, high(EEPROM_AT), low(EEPROM_AT)];
const eepromCheck = () => [
  ...port(0x60, DATA | CLOCK | MOTOR),
  ...startSending, ...[...place, EEPROM_VALUE].flatMap(sendByte), ...stopSending,
  ...startSending, ...place.flatMap(sendByte), ...startSending, ...sendByte(0xA1),
  ...port(0x60, CLOCK | MOTOR), ...setHl(READ_BACK),     // the chip has the data line
  // Each bit: from the port, through the carry, into the byte in memory.
  ...Array(8).fill([...line(CLOCK), 0x44, 0x61, 0xCE, 0x8C, 0xCE, 0x8C, 0xCE, 0x8C, 0xCE, 0x93,
    ...line(0)]).flat(),
  ...port(0x60, DATA | CLOCK | MOTOR), ...sendBit(1), ...stopSending,
];

export function buildRom() {
  const rom = new Uint8Array(SIZE).fill(0xFF);
  let at;
  const put = (...lists) => { for (const l of lists) { rom.set(l, at); at += l.length; } };
  const jump = to => { const by = to - at - 2; put([0xF3, low(by), high(by)]); };

  rom.set(new TextEncoder().encode('MN'), 0x2100);
  rom.set(new TextEncoder().encode('NINTENDO'), 0x21A4);   // the console's mark
  rom.set([0x80, 0xF8], SUB);                              // INC A, RET
  rom.set([0x80, 0x80, 0xF8], FAR_SUB);

  // The interrupts: each counts in memory, answers, and may do more.
  let handler = 0x2B00;
  const interrupt = (entry, counter, register, bit, more = []) => {
    at = ENTRIES + entry * 6;
    jump(handler);
    at = handler;
    put([0xCF, 0xB9], setHl(counter), [0x86], port(register, bit), more, [0xCF, 0xBD, 0xF9]);
    handler = at;
  };
  // After each copy of the picture one tile changes between empty and full.
  interrupt(1, COPIES, 0x27, 0x80, [...setHl(MAP + 7), 0xB0, 1, 0x3B, 0x68]);
  interrupt(3, TICKS, 0x27, 0x20);
  interrupt(14, SHAKES, 0x2A, 0x40, line(MOTOR | DATA | CLOCK));
  for (let i = 0; i < 8; i++) interrupt(15 + i, KEYS + 7 - i, 0x29, 0x80 >> i);

  at = ENTRIES;
  jump(START);
  at = START;
  put([0xB4, 0x20], [0xCE, 0xC5, 0]);                      // BR at the registers, EP
  SUMS.forEach(([, a, b, flags, code], i) => {
    put([0xB0, a, 0xB1, b], setSc(0xC0 | flags));
    put(typeof code === 'function' ? code(at) : code);
    put([0xA7, 0xA0], setSc(0xC0), setHl(RESULTS + i * 3));
    put([0xA8, 0x68, 0x91, 0x69, 0x91, 0xCF, 0xB4, 0x68]);
  });
  put(eepromCheck());

  // The picture: tile 1 is full, tile 2 has every second line. The sprite is
  // a square of 8 dots in its upper left corner, and turned round, right.
  rom.fill(0, TILES, TILES + 8);
  rom.fill(0x55, TILES + 16, TILES + 24);
  rom.fill(0, SPRITES, SPRITES + 8);
  put(port(0x82, low(TILES)), port(0x83, high(TILES)), port(0x84, 0));
  put(port(0x87, low(SPRITES)), port(0x88, high(SPRITES)), port(0x89, 0));
  put(poke(MAP, 1), poke(MAP + 2, 2));
  [[40 + 16, 20 + 16, 0, 8], [70 + 16, 20 + 16, 0, 9]].forEach((s, i) =>
    s.forEach((v, k) => put(poke(SPRITE_LIST + i * 4 + k, v))));
  put(port(0x81, 0), port(0x80, 0x0E));                    // 24 pictures a second

  // A tone of 2,000,000 / 4,545 = 440 Hz, and an interrupt every half second.
  put(port(0x19, 0x30), port(0x1C, 8), port(0x1D, 0));
  put(port(0x4A, low(4544)), port(0x4B, high(4544)), port(0x4C, low(2272)));
  put(port(0x4D, high(2272)), port(0x71, 3), port(0x48, 0x86));
  put(port(0x1A, 0x0F), port(0x1B, 1), port(0x3A, 127), port(0x3B, 0), port(0x38, 0x86));

  put(port(0x20, 0xA0), port(0x21, 0x08), port(0x22, 2));
  put(port(0x23, 0xA0), port(0x25, 0xFF), port(0x26, 0x40));
  put(setHl(0), setSc(0), [0xCE, 0xAE]);                   // sleep until the first
  const again = at;
  put([0x91], [0xBD, low(COUNT), high(COUNT)]);            // count for ever
  put([0xF1, low(again - at - 1)]);
  assert.ok(at < 0x2B00 && handler < SUB, 'the program is too long');
  return rom;
}

// A BIOS that starts the game and passes interrupts on to it.
export function buildBios() {
  const bios = new Uint8Array(0x1000).fill(0xFF);
  let at = 0x100;
  const jump = to => {
    const by = to - at - 2;
    bios.set([0xF3, low(by), high(by)], at);
    at += 3;
  };
  for (let n = 0; n < 0x20; n++) {
    bios.set([low(at), high(at)], n * 2);
    if (n === 0) {
      const start = [0xCF, 0x6E, 0, 0x20, 0xB4, 0x20, ...port(0xFE, 0xAF), ...port(0x08, 1),
        0xCE, 0xC4, 0];
      bios.set(start, at);
      at += start.length;
    }
    jump(ENTRIES + 6 * (n < 3 ? 0 : n <= 0x10 ? n - 2 : n === 0x14 ? 26 : n === 0x15 ? 15 : n - 6));
  }
  return bios;
}

// ---- running it ----
async function boot(file, rom, bios = null, save = null) {
  const { instance } = await WebAssembly.instantiate(readFileSync(file), {}), e = instance.exports;
  if (bios) {
    const at = e.emu_bios_buffer(bios.length);
    new Uint8Array(e.memory.buffer).set(bios, at);
    assert.equal(e.emu_load_bios(bios.length), 0);
  }
  const at = e.emu_rom_buffer(rom.length);
  new Uint8Array(e.memory.buffer).set(rom, at);
  assert.equal(e.emu_load_rom(rom.length), 0);
  const saved = () => new Uint8Array(e.memory.buffer, e.emu_save_ram(), e.emu_save_ram_size());
  if (save) saved().set(save);
  const byte = a => new Uint8Array(e.memory.buffer)[e.emu_ram_find(a)];
  return { e, byte, saved, word: a => byte(a) | byte(a + 1) << 8,
    clock: () => saved()[8192] | saved()[8193] << 8,
    run: (n, keys = 0) => {
      for (let i = 0; i < n; i++) { e.emu_set_input(0, keys); e.emu_run_frame(); }
    },
    dark: (x, y) => new Uint8Array(e.memory.buffer)[e.emu_video_buffer() +
      y * e.emu_video_pitch() + x * 4] < 60 };
}

async function check(file, bios) {
  const rom = buildRom(), pm = await boot(file, rom, bios), { e, byte, dark } = pm;
  pm.run(40);

  SUMS.forEach(([name, , , , , ...wanted], i) => {
    const got = [0, 1, 2].map(k => byte(RESULTS + i * 3 + k));
    got[2] &= 15;
    assert.deepEqual(got, wanted, name);
  });
  assert.equal(byte(READ_BACK), EEPROM_VALUE, 'read back from the save memory');
  assert.equal(pm.saved()[EEPROM_AT], EEPROM_VALUE);
  console.log(`${SUMS.length} sums, jumps and calls, and the save memory: right`);

  // The timer, 2 a second, the pictures, 24 a second, and the clock.
  const ticks = byte(TICKS), copies = byte(COPIES), seconds = pm.clock();
  pm.run(Math.round(FRAME_RATE * 10));
  assert.ok(Math.abs(byte(TICKS) - ticks - 20) < 2, `${byte(TICKS) - ticks} timer interrupts`);
  assert.ok(Math.abs((byte(COPIES) - copies & 255) - 240) < 3, `${byte(COPIES) - copies} pictures`);
  assert.ok(Math.abs(pm.clock() - seconds - 10) < 2, 'seconds');
  const before = pm.clock();
  assert.equal(e.emu_advance_clock(100), 2);
  assert.equal(pm.clock(), before + 100);
  // Our buttons, in the order of the console's: A, B, C, the D-pad and power.
  [4, 5, 9, 0, 1, 2, 3, 11].forEach((ours, i) => {
    pm.run(3, 1 << ours);
    pm.run(3);
    assert.deepEqual(Array.from({ length: 8 }, (_, k) => byte(KEYS + k)),
      Array.from({ length: 8 }, (_, k) => +(k <= i)), `button ${ours}`);
  });
  assert.deepEqual([byte(SHAKES), e.emu_rumble()], [0, 0]);
  pm.run(3, 1 << 8);
  assert.deepEqual([byte(SHAKES), e.emu_rumble()], [1, 255], 'a shake, and the motor');
  console.log('timer, clock, interrupts, buttons, shaking and the motor: right');

  // The picture.
  const row = (y, places) => places.map(x => dark(x, y));
  assert.deepEqual(row(3, [0, 7, 8, 24]), [true, true, false, false], 'a tile');
  assert.deepEqual([0, 1, 2, 7, 8].map(y => dark(18, y)), [true, false, true, false, false],
    'a tile with lines');
  assert.deepEqual(row(20, [39, 40, 47, 48, 77, 78, 85, 86]),
    [false, true, true, false, false, true, true, false], 'a sprite, and one turned round');
  assert.deepEqual([19, 20, 27, 28].map(y => dark(42, y)), [false, true, true, false]);
  const blinking = new Set();
  for (let i = 0; i < 12; i++) {
    pm.run(1);
    blinking.add(new Uint8Array(e.memory.buffer)[e.emu_video_buffer() + 58 * 4]);
  }
  assert.ok(blinking.size === 1 && [...blinking][0] > 90 && [...blinking][0] < 120,
    `a dot that blinks is a steady gray: ${[...blinking]}`);

  // The tone: how often the sound rises through its middle in 2 seconds.
  let rises = 0, last = 0, peak = 0;
  for (let f = 0; f < 144; f++) {
    e.emu_run_frame();
    const s = new Int16Array(e.memory.buffer, e.emu_audio_buffer(), e.emu_audio_frames() * 2);
    for (let i = 0; i < s.length; i += 2) {
      if (s[i] > 0 && last <= 0) rises++;
      if (s[i]) last = s[i];
      peak = Math.max(peak, Math.abs(s[i]));
    }
  }
  const pitch = rises / 144 * FRAME_RATE;
  assert.ok(Math.abs(pitch - 440) < 2, `a tone of ${pitch} Hz`);
  assert.ok(peak > 1000 && peak < 32767, `peak ${peak}`);

  // Overclock: twice the work, but the timer keeps its pace.
  const work = async percent => {
    const v = await boot(file, rom, bios);
    v.e.emu_set_overclock(percent);
    v.run(40);
    const from = v.word(COUNT), t = v.byte(TICKS);
    v.run(72);
    return [(v.word(COUNT) - from) & 0xFFFF, v.byte(TICKS) - t];
  };
  const [normal, twice] = [await work(100), await work(200)];
  assert.equal(normal[1], twice[1]);
  assert.ok(twice[0] > normal[0] * 1.8, `${normal[0]} rounds, ${twice[0]} at 200%`);

  // The save and the clock come back in a new core.
  const later = await boot(file, rom, bios, pm.saved().slice());
  assert.equal(later.e.emu_advance_clock(50), 2);
  later.run(1);
  assert.equal(later.clock(), pm.clock() + 50);
  assert.equal(later.saved()[EEPROM_AT], EEPROM_VALUE);

  // A save state: what follows is the same, in a new core too, but not in one
  // with another choice of BIOS.
  const size = e.emu_state_save();
  const state = new Uint8Array(e.memory.buffer, e.emu_state_buffer(), size).slice();
  const loadIn = v => {
    new Uint8Array(v.e.memory.buffer).set(state, v.e.emu_state_buffer());
    return v.e.emu_state_load(size);
  };
  const other = await boot(file, rom, bios);
  assert.equal(loadIn(other), 0);
  const out = v => {
    const all = [];
    for (let i = 0; i < 20; i++) {
      v.run(1);
      const { memory: { buffer } } = v.e;
      all.push(Buffer.from(new Uint8Array(buffer, v.e.emu_video_buffer(), 96 * 64 * 4)),
        Buffer.from(new Uint8Array(buffer, v.e.emu_audio_buffer(), v.e.emu_audio_frames() * 4)));
    }
    return Buffer.concat(all);
  };
  assert.ok(out(pm).equals(out(other)), 'the same after loading a state');
  assert.notEqual(loadIn(await boot(file, rom, bios ? null : buildBios())), 0);
  console.log('picture, tone, overclock, saves and save states: right');
}

// Switched off through a call that pm_bios.c answers: a small game does it.
async function checkPower(file) {
  const rom = buildRom(), at = START;
  rom.set([...setHl(COUNT), 0x86, 0xFC, 0x42, 0xF1, 0], at);   // count, suspend, and stop
  const pm = await boot(file, rom);
  pm.run(5);
  assert.equal(pm.e.pm_debug_regs() && pm.byte(COUNT), 1);
  const pc = () => new Uint32Array(pm.e.memory.buffer, pm.e.pm_debug_regs(), 16)[4];
  assert.equal(pc(), START + 6, 'asleep');
  pm.run(5, 1 << 4);
  assert.equal(pc(), START + 6, 'only the power button wakes it');
  pm.run(2, 1 << 11);
  assert.notEqual(pc(), START + 6, 'awake');
  assert.equal(pm.byte(COUNT), 1, 'and it goes on');
  rom[at + 5] = 0x48;                                          // the same, but off
  const off = await boot(file, rom);
  off.run(5);
  off.run(2, 1 << 11);
  assert.equal(off.byte(COUNT), 1, 'it starts again, from empty memory');
  assert.equal(new Uint32Array(off.e.memory.buffer, off.e.pm_debug_regs(), 16)[4], START + 6);
  console.log('asleep and off without a BIOS: right');
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  if (process.argv[2] === '--rom') writeFileSync(process.argv[3], buildRom());
  else if (process.argv[2] === '--bios') writeFileSync(process.argv[3], buildBios());
  else {
    const file = process.argv[2] ?? new URL('../player/cores/pm.wasm', import.meta.url);
    await check(file, null);
    await check(file, buildBios());
    await checkPower(file);
    console.log('PASS');
  }
}
