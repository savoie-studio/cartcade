// cartridges.mjs — checks the rarer cartridge chips and the Super Game Boy
// with small cartridges made here: a list of memory writes and reads,
// turned into a program. No game code is involved.
//
// Usage: node tests/cartridges.mjs
// Node 26 can hang on exit without this (see core_contract.mjs).
import { setFlagsFromString } from 'node:v8';
setFlagsFromString('--no-concurrent-sparkplug');
import assert from 'node:assert/strict';
import { existsSync, readFileSync } from 'node:fs';
import { Core } from '../player/js/core.js';

// A core running a cartridge. `prepare` can set it up before the game loads.
const boot = async (id, rom, prepare) => {
  const file = new URL(`../player/cores/${id}.wasm`, import.meta.url);
  const { instance } = await WebAssembly.instantiate(readFileSync(file), {});
  const c = new Core(instance.exports);
  prepare?.(c);
  c.loadRom(rom);
  return c;
};
const frames = (c, n) => { for (let i = 0; i < n; i++) c.runFrame(); };
// Every kind of cartridge must keep the promise of save states: the same
// state and input give the same run.
const repeats = c => {
  const s = c.saveState();
  frames(c, 20);
  const a = c.saveState();
  c.loadState(s);
  frames(c, 20);
  assert.ok(Buffer.from(a).equals(Buffer.from(c.saveState())), 'a state replays the same');
};

// ---- Game Boy. ops: [addr, value] writes, [addr] reads into the results.
// Also ['code', bytes] for instructions as they are, ['read high', n] for a
// read of $FF00 + n, and ['wait', n] for n turns of a loop.
function gbCart(type, ram, ops, { sgb = false } = {}) {
  const rom = new Uint8Array(0x8000), code = [];
  let results = 0;
  for (const [addr, value] of ops) {
    if (addr === 'code') code.push(...value);
    else if (addr === 'read high') { code.push(0xF0, value, 0xEA, results & 255, 0xC0); results++; }
    // a loop of 7 cycles
    else if (addr === 'wait')
      code.push(0x01, value & 255, value >> 8, 0x0B, 0x78, 0xB1, 0x20, 0xFB);
    else if (value === undefined) {
      code.push(0xFA, addr & 255, addr >> 8, 0xEA, results & 255, 0xC0 + (results >> 8));
      results++;
    }
    else code.push(0x3E, value, 0xEA, addr & 255, addr >> 8);
  }
  code.push(0x18, 0xFE);
  assert.ok(code.length < 0x3E00, 'the program fits');
  rom.set([0xC3, 0x00, 0x02], 0x100);
  rom.set(code, 0x200);
  rom[0x147] = type; rom[0x149] = ram;
  if (sgb) { rom[0x146] = 3; rom[0x14B] = 0x33; }
  rom[0x14D] = rom.subarray(0x134, 0x14D).reduce((x, b) => (x - b - 1) & 255, 0);
  return rom;
}
// What the program read, in order.
const results = (c, n, at = 0) =>
  Array.from({ length: n }, (_, i) => c.e.gb_debug_peek(0xC000 + at + i));

// MBC7: the EEPROM on four wires, then the tilt sensor.
{
  const bits = (n, count) => Array.from({ length: count }, (_, i) => n >> (count - 1 - i) & 1);
  // Each bit goes out on the data wire while the clock wire goes up. A command
  // starts with chip select going up and a 1.
  const send = list => list.flatMap(b => [[0xA080, 0x80 | b << 1], [0xA080, 0xC0 | b << 1]]);
  const command = list => [[0xA080, 0], [0xA080, 0x80], ...send([1, ...list])];
  const read = word => [...command([1, 0, ...bits(word, 8)]),
    ...bits(0, 16).flatMap(() => [[0xA080, 0x80], [0xA080, 0xC0], [0xA080]])];
  const c = await boot('gb', gbCart(0x22, 0, [
    [0x0000, 0x0A], [0x4000, 0x40],
    ...command([0, 1, ...bits(5, 8), ...bits(0x1234, 16)]),          // refused: still locked
    ...command([0, 0, ...bits(0xC0, 8)]),                            // unlock
    ...command([0, 1, ...bits(6, 8), ...bits(0xBEEF, 16)]),
    ...read(5), ...read(6),
    [0xA000, 0x55], [0xA010, 0xAA], [0xA020], [0xA030], [0xA040], [0xA050],
  ]));
  c.setTilt(1024, -512, 0);
  assert.deepEqual([c.extras().tilt, c.saveRamSize()], [true, 256]);
  frames(c, 12);
  const word = at => results(c, 16, at).reduce((v, b) => v << 1 | (b & 1), 0);
  assert.deepEqual([word(0), word(16)], [0, 0xBEEF], 'EEPROM');
  assert.deepEqual([...c.saveRam().subarray(12, 14)], [0xEF, 0xBE], 'the save holds it');
  const [xl, xh, yl, yh] = results(c, 4, 32);
  assert.deepEqual([xl | xh << 8, yl | yh << 8], [0x81D0 + 0x70, 0x81D0 - 0x38], 'tilt');
  repeats(c);
}

// MMM01: the menu, in the last 32 KiB, starts first and maps a game, which
// then has an MBC1 of its own and can't reach the rest.
{
  const make = (ram, setup, game, { menuFirst = false } = {}) => {
    const rom = new Uint8Array(0x100000);                               // 32 games' worth of 32 KiB
    // Every bank answers a read of $3FFF or $7FFF with its own number.
    const menu = gbCart(0x0D, ram, []), play = gbCart(1, 0, game);
    // The menu runs from RAM, as the ROM changes under
    // it, then starts the game.
    const code = setup.flatMap(([a, v]) => [0x3E, v, 0xEA, a & 255, a >> 8])
      .concat([0xC3, 0x00, 0x01]);
    menu.set([0x21, 0x00, 0x03, 0x11, 0x00, 0xD0, 0x06, code.length, 0x2A, 0x12, 0x13, 0x05, 0x20,
      0xFA, 0xC3, 0x00, 0xD0], 0x200);
    menu.set(code, 0x300);
    for (let i = 0; i < 31; i++) rom.set(play, i * 0x8000);
    rom.set(menu, 0xF8000);
    for (let b = 0; b < 64; b++) rom[b * 0x4000 + 0x3FFF] = b;
    if (!menuFirst) return rom;
    const moved = new Uint8Array(rom.length);
    moved.set(rom.subarray(0xF8000)); moved.set(rom.subarray(0, 0xF8000), 0x8000);
    return moved;
  };
  // The 128 KiB game at bank $28, with the second 8 KiB of RAM.
  const setup = [[0x2000, 0x28], [0x6000, 0x30], [0x4000, 0x01], [0x0000, 0x30], [0x0000, 0x7A]];
  const game = [[0x3FFF], [0x7FFF], [0x2000, 3], [0x7FFF], [0x2000, 8], [0x7FFF], [0x2000, 0x7F],
    [0x7FFF], [0x3FFF],
    [0x4000, 3], [0x6000, 1], [0x3FFF], [0xA000, 0x5A], [0xA000], [0x0000, 0], [0xA000],
      [0x0000, 0x0A], [0xA000]];
  const want = [0x28, 0x29, 0x2B, 0x29, 0x2F, 0x28, 0x28, 0x5A, 0xFF, 0x5A];
  for (const menuFirst of [false, true]) {
    const c = await boot('gb', make(3, setup, game, { menuFirst }));
    frames(c, 4);
    assert.deepEqual(results(c, want.length), want,
      `MMM01${menuFirst ? ', menu first in the file' : ''}`);
    assert.deepEqual([c.saveRamSize(), c.saveRam()[0x2000], c.saveRam()[0]], [0x8000, 0x5A, 0],
      'its RAM bank');
    repeats(c);
  }
  // Multiplexed: a 1 MiB game with 8 KiB of RAM; $0000 follows the MBC1 mode.
  const big = await boot('gb',
    make(3, [[0x2000, 0x40], [0x6000, 0x40], [0x4000, 0x00], [0x0000, 0x4A]],
    [[0x4000, 1], [0x3FFF], [0x7FFF], [0x2000, 5], [0x7FFF], [0x6000, 1], [0x7FFF],
      [0xA000, 0x33]]));
  frames(big, 4);
  assert.deepEqual([results(big, 4), big.saveRam()[0x4000]], [[0x00, 0x21, 0x25, 0x25], 0x33],
    'MMM01 multiplexed');
}

// MBC6: four small windows and a flash chip, which is erased and programmed
// by commands. Its first part is protected.
{
  // flash bank n at $4000-$5FFF
  const bank = n => [[0x2000, n], [0x2800, 0x08]];
  const command = v => [...bank(2), [0x5555, 0xAA], ...bank(1), [0x4AAA, 0x55], ...bank(2),
    [0x5555, v]];
  const again = [...bank(2), [0x5555, 0xAA], ...bank(1), [0x4AAA, 0x55]];
  const program = (b, first) => [...command(0xA0), ...bank(b),
    ...Array.from({ length: 128 }, (_, i) => [0x4000 + i, (first + i) & 255]), [0x407F, 0],
      [0x4000], [0x4000, 0xF0]];
  const c = await boot('gb', gbCart(0x20, 0, [
    [0x0C00, 1], ...command(0x90), [0x4000], [0x4001], [0x4000, 0xF0],  // the maker and the chip
    ...bank(0x10), [0x4005], ...program(0x10, 0x40), [0x4000], [0x407F],
    // programming only clears bits
    ...program(0x10, 0x0F), [0x4000],
    ...program(0, 0x40), ...bank(0), [0x4000],                          // the protected part stays
    ...command(0x80), ...again, ...bank(0x10), [0x4000, 0x30], [0x4000], [0x4000, 0xF0], [0x4000],
    ...program(0x11, 0x20),
    [0x0000, 0x0A], [0x0400, 3], [0x0800, 5], [0xA000, 0x33], [0xB000, 0x55], [0x0400, 5],
      [0xA000]]));
  frames(c, 6);
  assert.deepEqual(results(c, 13),
    [0xC2, 0x81, 0xFF, 0x80, 0x40, 0xBF, 0x80, 0x00, 0x80, 0xFF, 0x80, 0xFF, 0x80],
    'MBC6 flash');
  assert.equal(results(c, 1, 13)[0], 0x55, 'MBC6 RAM windows');
  const save = c.saveRam(), at = save.indexOf(0x20, 0x8000);
  assert.deepEqual([save[0x3000], save[0x5000], at, save[at + 127]],
    [0x33, 0x55, 0x8000 + 0x11 * 0x2000, 0x9F],
    'the save holds RAM and flash');
  repeats(c);
}

// An H-Blank DMA started during H-Blank copies its first 16 bytes at once.
{
  const rom = gbCart(0, 0, [[0xFF51, 0x02], [0xFF52, 0], [0xFF53, 0], [0xFF54, 0],
    ['code', [0xF0, 0x41, 0xE6, 3, 0xFE, 3, 0x20, 0xF8, 0xF0, 0x41, 0xE6, 3, 0x20, 0xFA, 0x3E,
      0x81, 0xE0, 0x55]],
    ['read high', 0x55], ['wait', 200], ['read high', 0x55]]);
  rom[0x143] = 0x80;
  rom[0x14D] = rom.subarray(0x134, 0x14D).reduce((x, b) => (x - b - 1) & 255, 0);
  const c = await boot('gb', rom);
  frames(c, 4);
  assert.deepEqual(results(c, 2), [0x00, 0xFF], 'H-Blank DMA begun in H-Blank');
}

// HuC3 and TAMA5: the time moves on as if the game had kept running, and
// the save isn't mistaken for one with the common clock's times.
for (const [name, type, ram] of [['HuC3', 0xFE, 3], ['TAMA5', 0xFD, 0]]) {
  const c = await boot('gb', gbCart(type, ram, [[0xC000, 1]]));
  assert.equal(c.advanceClock(0), true, `${name} has a clock`);
  assert.equal(c.hasClockFooter(), false);
  const tail = () => {
    const r = c.saveRam();
    return Buffer.from(r.subarray(name === 'HuC3' ? r.length - 48 - 32 : 0)).toString('hex');
  };
  const start = c.saveState(), before = tail();
  c.advanceClock(7200);
  const once = tail();
  c.loadState(start);
  c.advanceClock(3600); c.advanceClock(3600);
  assert.notEqual(once, before, `${name}: the time moved`);
  assert.equal(tail(), once, `${name}: in steps or at once`);
  c.loadState(start);
  frames(c, Math.ceil(61 * 59.7275));
  const played = tail();
  c.loadState(start);
  c.advanceClock(61);
  assert.equal(tail(), played, `${name}: a minute of play`);
  repeats(c);
}
{
  const c = await boot('gb', gbCart(0x10, 2, [[0xC000, 1]]));
  assert.equal(c.hasClockFooter(), true, 'the common clock has them');
}

// The camera: a picture dark on the left and bright on the right.
{
  const matrix = Array.from({ length: 48 }, (_, i) => [0xA006 + i, [0x40, 0x80, 0xC0][i % 3]]);
  const c = await boot('gb', gbCart(0xFC, 4, [
    [0x0000, 0x0A], [0x4000, 0x10],
    [0xA001, 0x00], [0xA002, 0x10], [0xA003, 0x00], [0xA004, 0x00], [0xA005, 0x00], ...matrix,
    [0xA000, 0x03], [0xA000], ['wait', 60000], ['wait', 60000], [0xA000],
    [0x4000, 0x00], [0xA100], [0xA101], [0xA1F0], [0xA1F1],
  ]));
  assert.equal(c.extras().camera, true);
  const see = c.cameraPixels();
  for (let i = 0; i < see.length; i++) see[i] = i % 128 < 64 ? 0 : 255;
  frames(c, 90);
  const [busy, done, ...tiles] = results(c, 6);
  assert.deepEqual([busy & 1, done & 1], [1, 0], 'a capture takes time');
  assert.deepEqual(tiles, [0xFF, 0xFF, 0, 0], 'dark on the left, white on the right');
  repeats(c);
}

// Rumble: bit 3 of the RAM bank runs the motor.
{
  const c = await boot('gb', gbCart(0x1C, 0, [[0x4000, 8]])),
    still = await boot('gb', gbCart(0x19, 0, [[0x4000, 8]]));
  frames(c, 5); frames(still, 5);
  assert.deepEqual([c.extras().rumble, c.rumble(), still.extras().rumble, still.rumble()],
    [true, 255, false, 0]);
}

// ---- Super Game Boy
// A command as the game sends it: 16-byte packets on the two button-select
// lines, each with a start pulse, 128 bits and a stop bit.
const packet = bytes => {
  const all = [...bytes, ...new Array(16).fill(0)].slice(0, Math.ceil(bytes.length / 16) * 16),
    ops = [];
  for (let p = 0; p < all.length; p += 16) {
    ops.push([0xFF00, 0x00], [0xFF00, 0x30]);
    for (let b = 0; b < 128; b++)
      ops.push([0xFF00, all[p + (b >> 3)] >> (b & 7) & 1 ? 0x10 : 0x20], [0xFF00, 0x30]);
    ops.push([0xFF00, 0x20], [0xFF00, 0x30]);
  }
  return ops;
};
// A 15-bit color as the player shows it, and the color of a dot on screen.
const rgb = c => [c & 31, c >> 5 & 31, c >> 10 & 31].map(v => v << 3 | v >> 2);
const pixel = (c, x, y) => {
  const v = c.video();
  return [...v.data.slice(y * v.pitch + x * 4, y * v.pitch + x * 4 + 3)];
};
{
  const RED = 0x001F, GREEN = 0x03E0;
  const pair = [RED, 0, 0, 0, 0, 0, 0].flatMap(w => [w & 255, w >> 8]);
  const program = [
    ...packet([0x00 << 3 | 1, ...pair]),                              // color 0 red
    ...packet([0x11 << 3 | 1, 1]),                                    // two controllers
    [0xFF00, 0x30], [0xFF00], [0xFF00, 0x10], [0xFF00, 0x30], [0xFF00],
  ];
  const sgb = c => c.setModel(4);
  const c = await boot('gb', gbCart(0, 0, program, { sgb: true }), sgb);
  frames(c, 12);
  assert.deepEqual([c.video().width, c.video().height], [160, 144], 'no border yet');
  assert.deepEqual(pixel(c, 80, 72), rgb(RED), 'the palette it sent');
  assert.deepEqual(results(c, 2).map(v => v & 15).sort(), [14, 15],
    'the two controllers take turns');
  repeats(c);
  const s = c.saveState(), other = await boot('gb', gbCart(0, 0, program, { sgb: true }));
  frames(other, 12);
  assert.deepEqual(pixel(other, 80, 72), [255, 255, 255], 'a plain Game Boy ignores all this');
  assert.throws(() => other.loadState(s), /Super Game Boy/);
  assert.throws(() => c.loadState(other.saveState()), /another console/);

  const bordered = await boot('gb', gbCart(0, 0, [
    ...packet([0x00 << 3 | 1, GREEN & 255, GREEN >> 8, ...pair.slice(2)]),
    ...packet([0x14 << 3 | 1, 0]), ['wait', 60000],
  ], { sgb: true }), sgb);
  frames(bordered, 60);
  assert.deepEqual([bordered.video().width, bordered.video().height], [256, 224],
    'the border is there');
  assert.deepEqual([pixel(bordered, 2, 2), pixel(bordered, 128, 112)], [rgb(GREEN), rgb(GREEN)]);
  repeats(bordered);

  // A border's tiles stay on screen for a time counted by the CPU (here 3.2
  // frames), which the overclock must not shorten.
  for (const percent of [100, 150, 200]) {
    const fast = await boot('gb', gbCart(0, 0, [
      ...packet([0x00 << 3 | 1, GREEN & 255, GREEN >> 8, ...pair.slice(2)]),
      ...packet([0x14 << 3 | 1, 0]), ['wait', 12000],
      ...packet([0x13 << 3 | 1, 0]), ['wait', 8000], [0xFF47, 0xFF],
    ], { sgb: true }), c => { c.setModel(4); c.setOverclock(percent); });
    frames(fast, 60);
    assert.deepEqual([fast.video().width, pixel(fast, 2, 2)], [256, rgb(GREEN)],
      `the border at ${percent}%`);
  }

  // A new border's tiles stay out of sight until its map comes. Every tile
  // of the first is blank, so the backdrop's green shows; the second's are
  // solid color 15, which its palette (the screen's data is all ones) has as
  // white.
  const swap = await boot('gb', gbCart(0, 0, [
    ...packet([0x00 << 3 | 1, GREEN & 255, GREEN >> 8, ...pair.slice(2)]),
    ...packet([0x13 << 3 | 1, 0]), ['wait', 12000],
    ...packet([0x14 << 3 | 1, 0]), ['wait', 12000],
    [0xFF47, 0xFF], ...packet([0x13 << 3 | 1, 0]), ['wait', 60000],
    ...packet([0x13 << 3 | 1, 1]), ['wait', 60000],
    ...packet([0x14 << 3 | 1, 0]), ['wait', 12000],
  ], { sgb: true }), sgb);
  const seen = [];
  for (let i = 0; i < 90; i++) {
    frames(swap, 1);
    const dot = swap.video().width === 256 ? pixel(swap, 2, 2).join() : 'none';
    if (seen.at(-1) !== dot) seen.push(dot);
  }
  assert.deepEqual(seen, ['none', rgb(GREEN).join(), rgb(0x7FFF).join()],
    'a border changes once, whole');

  // A start pulse, then only button reading, as when a menu hands over to a
  // game: no command (it would be an all-black palette).
  const polls = await boot('gb', gbCart(0, 0, [...program, [0xFF00, 0], [0xFF00, 0x30],
    ...Array.from({ length: 140 }, () => [[0xFF00, 0x20], [0xFF00, 0x10], [0xFF00, 0x30]]).flat()],
      { sgb: true }),
      sgb);
  frames(polls, 30);
  assert.deepEqual(pixel(polls, 80, 72), rgb(RED), 'reading the buttons sends nothing');
  // The same reading in the middle of a packet, as from an interrupt.
  const at = program.length >> 1,
    first = program.findIndex((op, i) => i >= at && op[0] === 0xFF00 && op[1] === 0x30);
  assert.ok(first > 0);
  const amid = await boot('gb', gbCart(0, 0, [...program.slice(0, first + 1),
    [0xFF00, 0x20], [0xFF00, 0x10], [0xFF00, 0x30], ...program.slice(first + 1)], { sgb: true }),
      sgb);
  frames(amid, 30);
  assert.deepEqual(pixel(amid, 80, 72), rgb(RED), 'nor does it spoil a packet');
  // the header doesn't ask for it
  const refuses = await boot('gb', gbCart(0, 0, program), sgb);
  frames(refuses, 12);
  assert.notDeepEqual(pixel(refuses, 80, 72), rgb(RED), 'commands need the header\'s say');
}

// ---- Game Boy Advance. ops: [size, addr, value] writes, [size, addr] reads.
function gbaCart(code4, ops) {
  const rom = new Uint8Array(0x8000), v = new DataView(rom.buffer);
  let at = 0x200, n = 0;
  const word = w => { v.setUint32(at, w >>> 0, true); at += 4; };
  v.setUint32(0, 0xEA00007E, true);                                    // branch to $200
  rom.set(new TextEncoder().encode(code4), 0xAC);
  rom[0xB2] = 0x96;
  for (const [size, addr, value] of ops) {
    // r0 = address, r1 = value or place
    word(0xE59F0004); word(0xE59F1004); word(0xEA000001);
    word(addr); word(value ?? 0x02000000 + n++ * 4);
    if (value !== undefined) word(size === 1 ? 0xE5C01000 : 0xE1C010B0);
    else { word(size === 1 ? 0xE5D02000 : 0xE1D020B0); word(0xE5812000); }
  }
  word(0xEAFFFFFE);
  return rom;
}
// What the program read, in order.
const words = (c, n, at = 0) =>
  Array.from({ length: n }, (_, i) => c.e.gba_debug_peek16(0x02000000 + (at + i) * 4));
const DATA = 0x080000C4, DIR = 0x080000C6, CONTROL = 0x080000C8;
{
  const c = await boot('gba', gbaCart('KYGE', [
    [1, 0x0E008000, 0x55], [1, 0x0E008100, 0xAA], [1, 0x0E008200], [1, 0x0E008300],
      [1, 0x0E008400], [1, 0x0E008500]]));
  c.setTilt(1024, -1024, 0);
  frames(c, 3);
  const [xl, xh, yl, yh] = words(c, 4);
  assert.deepEqual([c.extras().tilt, xh >> 7, xl | (xh & 15) << 8, yl | yh << 8],
    [true, 1, 0x392 + 0xE3, 0x3A0 - 0xE3], 'tilt');
  repeats(c);
}
{
  const clocked = Array.from({ length: 16 }, () => [[2, DATA, 0x0A], [2, DATA, 0x08], [2, DATA]])
    .flat();
  const c = await boot('gba', gbaCart('RZWE',
    [[2, CONTROL, 1], [2, DIR, 0x0B], [2, DATA, 0x09], [2, DATA, 0x08], ...clocked]));
  c.setTilt(0, 0, -1024);
  frames(c, 3);
  assert.equal(words(c, 16).reduce((v, b) => v << 1 | (b >> 2 & 1), 0), 0x6C0 - 0x323,
    'gyro sensor');
  assert.deepEqual([c.extras().gyro, c.extras().rumble, c.rumble()], [true, true, 255], 'motor');
  repeats(c);
}
{
  // The light sensor counts up until it passes the light: brighter is sooner.
  const count = async light => {
    const c = await boot('gba',
      gbaCart('U3IE', [[2, CONTROL, 1], [2, DIR, 7], [2, DATA, 2], [2, DATA, 0],
      ...Array.from({ length: 256 }, () => [[2, DATA, 1], [2, DATA, 0], [2, DATA]]).flat()]));
    assert.equal(c.extras().light, true);
    c.setLight(light);
    frames(c, 6);
    return words(c, 256).findIndex(v => v & 8);
  };
  const [dark, sunny] = await Promise.all([count(20), count(200)]);
  assert.equal(dark - sunny, 180, 'light sensor');
}
assert.deepEqual(Object.values((await boot('gba', gbaCart('ABCE', []))).extras()),
  [false, false, false, false, false]);

// ---- Super Nintendo. ops as for the Game Boy, with 24-bit addresses.
// Without a header, only the vectors are there, as on some unlicensed boards.
function snesCart(size, header, ops) {
  const rom = new Uint8Array(size), code = [0x78];
  let n = 0;
  for (const [addr, value] of ops) {
    const long = a => [a & 255, a >> 8 & 255, a >> 16];
    if (value === undefined) code.push(0xAF, ...long(addr), 0x8F, ...long(0x7E1000 + n++));
    else code.push(0xA9, value, 0x8F, ...long(addr));
  }
  code.push(0x80, 0xFE);
  // a mark in each megabyte
  for (let mb = 0; mb < size; mb += 0x100000) rom[mb] = 0xA0 + mb / 0x100000;
  rom.set(code, 0x200);
  rom.set([0x00, 0x82], 0x7FFC);
  if (header) {
    rom.set(new TextEncoder().encode('CARTRIDGE TEST       '), 0x7FC0);
    rom.set([header.map, header.type, Math.log2(size / 1024), 0, 1, 0, 0, 0xFF, 0xFF, 0, 0],
      0x7FD5);
  } else rom.fill(0, 0x7FC0, 0x7FFC);
  return rom;
}
// What the program read, in order.
const work = (c, n) => Array.from({ length: n }, (_, i) => c.e.snes_debug_peek(0x7E1000 + i));
{
  // S-DD1: each of four windows shows any megabyte.
  const c = await boot('snes', snesCart(0x400000, { map: 0x32, type: 0x43 }, [
    [0xC00000], [0xD00000], [0xE00000], [0xF00000],
    [0x004804, 3], [0x004807, 1], [0xC00000], [0xF00000], [0x004804]]));
  frames(c, 4);
  assert.deepEqual(work(c, 7).map(v => v & 0x0F), [0, 1, 2, 3, 3, 1, 3], 'S-DD1 windows');
  repeats(c);
}
{
  // An unlicensed cartridge without a header, with a scrambling chip.
  const c = await boot('snes', snesCart(0x100000, null, [
    [0x896000, 0x01], [0x896000], [0x896000, 0x20], [0x896000], [0x006000, 0x5A], [0x006000]]));
  frames(c, 4);
  assert.deepEqual(work(c, 3), [0x80, 0x01, 0x5A], 'latch and RAM');
  assert.equal(c.saveRamSize(), 0x2000);
  repeats(c);
}

// The same program on a HiROM board.
function snesHigh(size, map, type, ops) {
  const rom = snesCart(size, null, ops);
  rom.copyWithin(0x8200, 0x200, 0x8000);
  rom.fill(0, 0x200, 0x8000);
  rom.set(new TextEncoder().encode('CARTRIDGE TEST       '), 0xFFC0);
  rom.set([map, type, Math.ceil(Math.log2(size / 1024)), 3, 1, 0, 0, 0xFF, 0xFF, 0, 0], 0xFFD5);
  rom.set([0x00, 0x82], 0xFFFC);
  return rom;
}
{
  // SPC7110: a known text, packed in 1, 2 and 4 bitplanes (the bytes are from
  // public hardware notes), then the ROM reader, arithmetic and windows.
  const text = 'Test123.ABCDABCDAAAAAAAAaaaabbbbccccdddd7654321076543210.Test123';
  const packed = [
    '68913615F8BF4235 2F673DB7AA05B4F7 707A2620EA582C09 6100C5008C6FFFD1 429DEE7F7287DFD6 ' +
      '5F92650000',
    '4BF6801E3A4C426C DA160FC644ED6410 77AF500005C00127 22B083510532 4A1E7493087607E5 ' +
      '3212B4999E55A3F800',
    '13B327A6F45CD8ED 6C6DF87680A78720 394B371ACC3FE43D BE652D897E0B0AD3 46D50C1FD381F3AD ' +
      'DDE85CC0BD62AACB F8B53800',
  ].map(h => Buffer.from(h.replaceAll(' ', ''), 'hex'));
  // Writes a run of the chip's registers, from $4800 + r.
  const set = (r, bytes) => bytes.map((b, i) => [0x4800 + r + i, b]);
  for (const mode of [0, 1, 2]) {
    const rom = snesHigh(0x200000, 0x3A, 0xF5, [...set(1, [0, 0, 0, mode, 0, 0]), [0x480C],
      ...Array.from({ length: 64 }, (_, i) => [i & 1 ? 0x500000 : 0x4800])]);
    packed.forEach((p, m) => {
      rom.set([m, 0, 1, m * 64], 0x100000 + m * 4);
      rom.set(p, 0x100100 + m * 64);
    });
    const c = await boot('snes', rom);
    frames(c, 4);
    assert.equal(work(c, 1)[0], 0x80, 'ready');
    assert.equal(String.fromCharCode(...work(c, 65).slice(1)), text, `SPC7110, ${1 << mode} ` +
      `bitplanes`);
    repeats(c);
  }
  const rom = snesHigh(0x300000, 0x3A, 0xF9, [
    // reads on, one by one
    ...set(0x11, [0x10, 0, 0]), [0x4810], [0x4810], [0x4811],
    // steps of 3
    ...set(0x14, [4, 0, 3, 0]), [0x4818, 1], ...set(0x11, [0x20, 0, 0]), [0x4810], [0x4810],
    ...set(0x20, [0x34, 0x12]), ...set(0x24, [0x10, 0]), [0x4828], [0x4829], [0x482A],
    ...set(0x20, [100, 0, 0, 0]), ...set(0x26, [7, 0]), [0x4828], [0x482C],
    // -2 x 3
    [0x482E, 1], ...set(0x20, [0xFE, 0xFF]), ...set(0x24, [3, 0]), [0x4828], [0x482B],
    [0x4834, 1], [0xD00000], [0x4831, 1], [0xD00000], [0xC00000],
    [0x4830, 0x80], [0x6000, 0x5A], [0x6000], [0x4830, 0], [0x6000],
    // RTC-4513: the time digits, in 24-hour form, then back.
    [0x4840, 0], [0x4840, 1], [0x4841, 3], [0x4841, 0],
    ...[6, 5, 9, 5, 3, 2, 8, 2, 2, 0, 6, 9, 3, 2, 0, 4].map(v => [0x4841, v]),
    [0x4840, 0], [0x4840, 1], [0x4841, 12], [0x4841, 0], [0x4841], [0x4841], [0x4841],
      [0x4840, 0]]);
  for (let i = 0; i < 64; i++) rom[0x100010 + i] = i + 1;
  const c = await boot('snes', rom);
  frames(c, 4);
  assert.deepEqual(work(c, 21),
    [1, 2, 0x12, 0x11, 0x14, 0x40, 0x23, 1, 14, 2, 0xFA, 0xFF, 0xA1, 0xA2, 0xA0, 0x5A, 0,
    6, 5, 9, 0].slice(0, 20).concat(work(c, 21)[20]), 'SPC7110 registers');
  assert.equal(c.saveRamSize(), 0x2010);
  assert.equal(c.advanceClock(5), true);
  assert.deepEqual([...c.saveRam().subarray(0x2000, 0x200D)],
    [1, 0, 0, 0, 0, 0, 9, 2, 2, 0, 6, 9, 4],
    'RTC-4513, into 29 February 1996');
  repeats(c);
}
{
  // S-RTC: set to 28 February 2024, 23:59:58, and read back.
  const set = [14, 0, 8, 5, 9, 5, 3, 2, 8, 2, 2, 4, 2, 10];
  const c = await boot('snes',
    snesHigh(0x100000, 0x31, 0x55, [...set.map(v => [0x2801, v]), [0x2801, 13],
    ...Array.from({ length: 15 }, () => [0x2800])]));
  frames(c, 4);
  assert.deepEqual(work(c, 15).map(v => v & 15), [15, ...set.slice(2), 3, 15], 'S-RTC');
  const digits = () => [...c.saveRam().subarray(0x2000, 0x200D)];
  frames(c, 170);
  assert.deepEqual(digits(), [0, 0, 0, 0, 0, 0, 9, 2, 2, 4, 2, 10, 4], 'it runs, into a leap day');
  for (const gap of [59, 86400, 366 * 86400 + 3723, 20000 * 86400]) {
    const then = Date.UTC(2024, 1, 28, 12, 0, 0), ram = c.saveRam();
    ram.set([0, 0, 0, 0, 2, 1, 8, 2, 2, 4, 2, 10, 3], 0x2000);
    c.setSaveRam(ram);
    assert.equal(c.advanceClock(gap), true);
    const t = new Date(then + gap * 1000), two = n => [n % 10, Math.floor(n / 10)],
      y = t.getUTCFullYear();
    assert.deepEqual(digits(),
      [...two(t.getUTCSeconds()), ...two(t.getUTCMinutes()), ...two(t.getUTCHours()),
      ...two(t.getUTCDate()),
      t.getUTCMonth() + 1, y % 10, Math.floor(y / 10) % 10, Math.floor(y / 100) - 10,
        t.getUTCDay()], `${gap} s later`);
  }
  repeats(c);
}
{
  // ST018: needs the user's file, and a wrong one is not taken for it.
  const rom = snesCart(0x80000, { map: 0x30, type: 0xF5 }, [[0x3804]]);
  rom[0x7FBF] = 2; rom[0x7FDA] = 0x33;
  await assert.rejects(boot('snes', rom), /ST018 firmware/);
  const wrong = c => assert.throws(() => c.loadBios(new Uint8Array(0x28000).fill(1)));
  await assert.rejects(boot('snes', rom, wrong), /ST018 firmware/);
  const file = new URL('../../BIOS/snes/SNES_st018.rom', import.meta.url);
  if (existsSync(file)) {
    const c = await boot('snes', rom, k => k.loadBios(new Uint8Array(readFileSync(file))));
    frames(c, 30);
    assert.equal(c.saveRamSize() > 0, true);
    repeats(c);
  }
}

// ---- Pictures that change partway along a line
{
  // SNES: a white screen, its brightness switched on and
  // off as fast as it goes.
  // A cartridge that does the `setup` writes once, then the `loop` ones
  // forever.
  const cart = (setup, loop) => {
    const rom = snesCart(0x8000 * 4, { map: 0x20, type: 0 }, []);
    const at = rom[0x7FFC] | rom[0x7FFD] << 8, code = [0x78];
    for (const [a, v] of setup) code.push(0xA9, v, 0x8D, a & 255, a >> 8);
    const top = code.length;
    for (const [a, v] of loop) code.push(0xA9, v, 0x8D, a & 255, a >> 8);
    code.push(0x80, (top - code.length - 2) & 255);
    rom.set(code, at - 0x8000);
    return rom;
  };
  const white = [[0x2100, 0x80], [0x2121, 0], [0x2122, 0xFF], [0x2122, 0x7F], [0x212C, 0],
    [0x2130, 0], [0x2131, 0], [0x2133, 0], [0x2100, 0x0F]];
  const c = await boot('snes', cart(white, [[0x2100, 0x0F], [0x2100, 0x00]]));
  frames(c, 4);
  const v = c.video(), row = Array.from({ length: 256 },
    (_, x) => v.data[100 * v.pitch + x * 8] ? 1 : 0);
  const changes = row.filter((p, x) => x && p !== row[x - 1]).length;
  assert.ok(changes >= 10 && changes <= 40, `brightness changes along a line: ${changes}`);
  repeats(c);

  const laced = await boot('snes', cart([...white, [0x2133, 1]], [[0x2121, 0]]));
  frames(laced, 6);
  const p = laced.video();
  assert.deepEqual([p.height, p.interlaced, v.height, v.interlaced], [448, true, 224, false],
    'interlaced size');
  for (const y of [0, 1, 446, 447])
    assert.equal(p.data[y * p.pitch], 255, `interlaced line ${y} drawn`);
  repeats(laced);

  // Game Boy Advance: the forced blank (white) switched on and off.
  const rom = gbaCart('ABCE', []), w = new DataView(rom.buffer);
  [0xE3A00301, 0xE3A01000, 0xE3A02080, 0xE1C010B0, 0xE1C020B0,
    0xEAFFFFFC].forEach((op, i) => w.setUint32(0x200 + i * 4, op, true));
  const a = await boot('gba', rom);
  frames(a, 4);
  const q = a.video(), line = Array.from({ length: 240 },
    (_, x) => q.data[80 * q.pitch + x * 4] ? 1 : 0);
  const flips = line.filter((b, x) => x && b !== line[x - 1]).length;
  assert.ok(flips >= 10, `forced blank changes along a GBA line: ${flips}`);
  repeats(a);
}

// ---- NES: a plain header can't say how much RAM an MMC5 board has.
{
  const rom = new Uint8Array(16 + 0x8000 + 0x2000);
  rom.set([0x4E, 0x45, 0x53, 0x1A, 2, 1, 0x52, 0], 0);
  rom.set([0x4C, 0x00, 0xE0], 16 + 0x6000);
  rom.set([0x00, 0xE0, 0x00, 0xE0, 0x00, 0xE0], 16 + 0x7FFA);
  assert.equal((await boot('nes', rom)).saveRamSize(), 0x10000, 'all of an MMC5 cartridge\'s RAM ' +
    'is saved');
}
// The other boards. ops as above; the program is in every fixed bank.
function nesCart(mapper, submapper, ops) {
  const rom = new Uint8Array(16 + 0x40000 + (mapper === 232 ? 0 : 0x20000)), code = [0x78, 0xD8];
  let n = 0;
  for (const [addr, value] of ops) {
    if (addr === 'irq on') code.push(0x58);
    else if (value === undefined) code.push(0xAD, addr & 255, addr >> 8, 0x8D, n++, 3);
    else code.push(0xA9, value, 0x8D, addr & 255, addr >> 8);
  }
  // INX counts in a loop
  code.push(0xE8, 0xD0, 0xFD, 0x4C, (0xC100 + code.length) & 255, (0xC100 + code.length) >> 8);
  rom.set([0x4E, 0x45, 0x53, 0x1A, 16, mapper === 232 ? 0 : 16, (mapper & 15) << 4,
    (mapper & 0xF0) | 8, submapper << 4 | mapper >> 8, 0, 0, mapper === 232 ? 7 : 0], 0);
  for (let b = 0; b < 16; b++) {
    const at = 16 + b * 0x4000;
    rom[at] = b;
    rom.set(code, at + 0x100);
    // the IRQ says it came
    rom.set([0xA9, 0x77, 0x8D, 0xF0, 3, 0xA9, 0, 0x8D, 0x0A, 0x60, 0x40], at + 0x3F00);
    rom.set([0x00, 0xFF, 0x00, 0xC1, 0x00, 0xFF], at + 0x3FFA);
  }
  return rom;
}
// What the program read, in order.
const low = (c, n, at = 0x300) => Array.from({ length: n },
  (_, i) => new Uint8Array(c.e.memory.buffer)[c.e.emu_ram_find(at + i)]);
{
  // Camerica's four-game board; on the Aladdin one the
  // block's bits are swapped.
  const ops = [[0x8000], [0xC000], [0xC000, 1], [0x8000], [0x9000, 0x08], [0x8000], [0xC000],
    [0x9000, 0x10], [0x8000], [0xC000, 2], [0x8000]];
  for (const [sub, want] of [[0, [0, 3, 1, 5, 7, 9, 10]], [1, [0, 3, 1, 9, 11, 5, 6]]]) {
    const c = await boot('nes', nesCart(232, sub, ops));
    frames(c, 4);
    assert.deepEqual(low(c, 7), want, `mapper 232 submapper ${sub}`);
    repeats(c);
  }
}
{
  // Bandai FCG-1/2: registers at $6000, a counter written
  // directly, and its IRQ.
  const c = await boot('nes',
    nesCart(16, 4, [[0x6008, 5], [0x8000], [0x8008, 9], [0x8000], [0xC000],
    [0x600B, 0x00], [0x600C, 0x10], [0x600A, 1], ['irq on'], [0x03F0]]));
  frames(c, 6);
  assert.deepEqual([low(c, 4), low(c, 1, 0x3F0)], [[5, 5, 15, 0xFF], [0x77]],
    'mapper 16 submapper 4');
  repeats(c);
}
{
  // Mapper 37: an MMC3 whose register at $6000 picks a block of the ROMs. Each
  // 16 KiB of PRG and each 1 KiB of CHR starts with its number.
  const ops = [[0x8000, 0], [0x8001, 6], [0x8000, 6], [0x8001, 2], [0xA001, 0], [0x6000, 3],
    [0x8000], [0xA001, 0x80]];
  for (let block = 0; block < 8; block++)
    ops.push([0x6000, block], [0x8001, 2], [0x8000], [0x8001, 10], [0x8000], [0xC000]);
  for (const block of [3, 4])
    ops.push([0x6000, block], [0x2006, 0], [0x2006, 0], [0x2007], [0x2007]);
  const small = nesCart(37, 0, ops), rom = new Uint8Array(small.length + 0x20000);
  rom.set(small);
  rom[5] = 32;
  for (let bank = 0; bank < 256; bank++) rom[16 + 0x40000 + bank * 1024] = bank;
  const c = await boot('nes', rom);
  frames(c, 6);
  assert.deepEqual(low(c, 25), [1,                                     // writes not allowed yet
    ...[1, 1, 3], ...[1, 1, 3], ...[1, 1, 3], ...[5, 5, 7],
    ...[9, 13, 15], ...[9, 13, 15], ...[9, 13, 15], ...[13, 13, 15]], 'mapper 37 program banks');
  assert.deepEqual([low(c, 1, 0x31A), low(c, 1, 0x31C)], [[6], [134]], 'mapper 37 pictures');
  repeats(c);
  c.reset(false);
  frames(c, 6);
  assert.deepEqual(low(c, 4), [1, 1, 1, 3], 'a reset goes back to the first game');
}
// The boards of Japanese games. Every 8 KiB of program and 1 KiB of pictures
// starts with its number, and the rest of the program chip is $FF, so a write
// there isn't changed by a bus conflict. The program is in every bank and runs
// from the last. An op is a write, a read, or one of these:
//   ['picture', addr]  a byte of picture memory
//   ['screens']        which nametables are the same: each gets its number,
//                      then all are read
function boardCart({ mapper, sub = 0, prg, chr, ram = 0, flags = 0, nes2 = true }, ops) {
  const rom = new Uint8Array(16 + prg * 0x4000 + chr * 0x2000).fill(0xFF);
  const code = [0x78, 0xD8];
  let n = 0;
  const write = (addr, value) => code.push(0xA9, value, 0x8D, addr & 255, addr >> 8);
  const read = keep => addr => {
    code.push(0xAD, addr & 255, addr >> 8);
    if (keep) code.push(0x8D, n++, 3);
  };
  const point = addr => { write(0x2006, addr >> 8); write(0x2006, addr & 255); };
  for (const [addr, value] of ops) {
    if (addr === 'irq on') code.push(0x58);
    else if (addr === 'wait') for (let i = 0; i < value; i++) code.push(0xEA);
    else if (addr === 'picture') { point(value); read(false)(0x2007); read(true)(0x2007); }
    else if (addr === 'screens') {
      for (let i = 0; i < 4; i++) { point(0x2000 + i * 0x400); write(0x2007, i); }
      for (let i = 0; i < 4; i++) {
        point(0x2000 + i * 0x400);
        read(false)(0x2007);
        read(true)(0x2007);
      }
    } else if (value === undefined) read(true)(addr);
    else write(addr, value);
  }
  code.push(0xE8, 0xD0, 0xFD, 0x4C, (0xE100 + code.length) & 255, (0xE100 + code.length) >> 8);
  assert.ok(code.length < 0xE00, 'the program fits');
  rom.set([0x4E, 0x45, 0x53, 0x1A, prg, chr, (mapper & 15) << 4 | flags,
    (mapper & 0xF0) | (nes2 ? 8 : 0), nes2 ? sub << 4 : 0, 0, nes2 ? ram : 0,
    nes2 && !chr ? 7 : 0, 0, 0, 0, 0]);
  for (let bank = 0; bank < prg * 2; bank++) {
    const at = 16 + bank * 0x2000;
    rom[at] = bank;
    rom.set(code, at + 0x100);
    // the interrupt says it came, and goes back with interrupts off
    rom.set([0xA9, 0x77, 0x8D, 0xF0, 3, 0x68, 0x09, 4, 0x48, 0x40], at + 0x1F00);
    rom.set([0x00, 0xFF, 0x00, 0xE1, 0x00, 0xFF], at + 0x1FFA);
  }
  for (let bank = 0; bank < chr * 8; bank++) rom[16 + prg * 0x4000 + bank * 1024] = bank;
  return rom;
}
const VERTICAL = [2, 3, 2, 3], HORIZONTAL = [1, 1, 3, 3], ONE = [3, 3, 3, 3];
async function board(name, header, ops, want) {
  const c = await boot('nes', boardCart(header, ops));
  frames(c, 6);
  assert.deepEqual(low(c, want.length), want, name);
  repeats(c);
  return c;
}
{
  const F = 0x1010;                                   // an $FF in every bank
  await board('mapper 87', { mapper: 87, prg: 2, chr: 4 },
    [[0x6000, 1], ['picture', 0], [0x6000, 2], ['picture', 0x400], [0x6000], [0x8000]],
    [16, 9, 0x60, 0]);
  await board('mapper 152', { mapper: 152, prg: 8, chr: 16 },
    [[0x8000 + F, 0x35], [0x8000], [0xC000], ['picture', 0], ['screens'],
      // the bank's own number, 6, is there: only its bits get through
      [0x8000, 0xFF], [0x8000]], [6, 14, 40, ...ONE, 0]);
  await board('mapper 180', { mapper: 180, prg: 8, chr: 0 },
    [[0x8000 + F, 5], [0x8000], [0xA000]], [0, 1]);
  await board('mapper 184', { mapper: 184, prg: 2, chr: 4 },
    [[0x6000, 0x23], ['picture', 0], ['picture', 0x1000]], [12, 24]);
  await board('mapper 185', { mapper: 185, sub: 6, prg: 2, chr: 1 },
    [[0x8000 + F, 2], ['picture', 0x400], [0x8000 + F, 1], ['picture', 0x455],
      [0x8000 + F, 2], ['picture', 0xC00]], [1, 0x55, 3]);
  await board('mapper 185, value not named', { mapper: 185, prg: 2, chr: 1, nes2: false },
    [['picture', 0x455], ['picture', 0x400]], [0x55, 1]);
  await board('mapper 93', { mapper: 93, prg: 8, chr: 0 },
    [[0x8000 + F, 0x31], [0x8000], [0xC000], [0x2006, 0], [0x2006, 0x44], [0x2007, 9],
      ['picture', 0x44], [0x8000 + F, 0x30], [0x2006, 0], [0x2006, 0x44], [0x2007, 8],
      ['picture', 0x44], [0x8000 + F, 0x31], ['picture', 0x44]], [6, 14, 9, 0x44, 9]);
  for (const [sub, ...screens] of [[1, ONE, ONE], [3, HORIZONTAL, VERTICAL]])
    await board(`mapper 78 submapper ${sub}`, { mapper: 78, sub, prg: 8, chr: 16 },
      [[0x8000 + F, 0x52], [0x8000], [0xC000], ['picture', 0], ['screens'],
        [0x8000 + F, 0x5A], ['screens']], [4, 14, 40, ...screens[0], ...screens[1]]);
  // Namco 3425: bit 5 of the two large picture banks picks the nametable.
  await board('mapper 95', { mapper: 95, prg: 8, chr: 4 },
    [[0x8000, 6], [0x8001, 5], [0x8000, 7], [0x8001, 4], [0x8000], [0xA000], [0xC000],
      [0x8000, 0], [0x8001, 6], [0x8000, 1], [0x8001, 0x28], [0x8000, 2], [0x8001, 9],
      ['picture', 0x400], ['picture', 0x800], ['picture', 0x1000], ['screens'],
      [0x8000, 0], [0x8001, 0x26], ['screens']],
    [5, 4, 14, 7, 8, 9, ...HORIZONTAL, ...ONE]);
  await board('mapper 75', { mapper: 75, prg: 8, chr: 16 },
    [[0x8000, 3], [0xA000, 5], [0xC000, 7], [0x8000], [0xA000], [0xC000], [0xE000],
      [0xE000, 2], [0xF000, 3], [0x9000, 4], ['picture', 0], ['picture', 0x1000], ['screens'],
      [0x9000, 3], ['picture', 0], ['picture', 0x1000], ['screens']],
    [3, 5, 7, 15, 8, 76, ...VERTICAL, 72, 12, ...HORIZONTAL]);
  // Sunsoft-3: the interrupt comes when the counter passes 0, and it stops.
  const s3 = await board('mapper 67', { mapper: 67, prg: 8, chr: 16 },
    [[0xF800, 3], [0x8000], [0xC000], [0x8800, 1], [0x9800, 5], [0xA800, 9], [0xB800, 63],
      ['picture', 0], ['picture', 0x800], ['picture', 0x1000], ['picture', 0x1C00],
      [0xE800, 0], ['screens'], [0xE800, 1], ['screens'], [0xE800, 2], ['screens'],
      [0x3F0, 0], [0xD800, 0], [0xC800, 0x00], [0xC800, 0x80], ['irq on'], [0xD800, 0x10],
      ['wait', 40], [0x3F0], ['wait', 40], [0x3F0]],
    [6, 14, 2, 10, 18, 127, ...VERTICAL, ...HORIZONTAL, ...ONE, 0, 0x77]);
  assert.equal(s3.e.emu_ram_count(), 1, 'no cartridge RAM is listed');
  await board('mapper 210, Namco 175',
    { mapper: 210, sub: 1, prg: 16, chr: 32, ram: 0x50, flags: 3 },
    [[0xE000, 0xC9], [0xE800, 10], [0xF000, 11], [0x8000], [0xA000], [0xC000], [0xE000],
      [0x8000, 200], [0xB800, 77], ['picture', 0], ['picture', 0x1C00], ['screens'],
      [0x6000, 5], [0x6000], [0xC000, 1], [0x6000, 6], [0x6000], [0x6800], [0xC000, 0], [0x6000]],
    [9, 10, 11, 31, 200, 77, ...VERTICAL, 0x60, 6, 6, 0x60]);
  await board('mapper 210, Namco 340', { mapper: 210, sub: 2, prg: 16, chr: 32 },
    [[0xE000, 0x49], [0x8000], ['screens'], [0xE000, 0xC9], ['screens'], [0xE000, 0x09],
      ['screens'], [0xC000, 1], [0x6000, 6], [0x6000]],
    [9, ...VERTICAL, ...HORIZONTAL, ...ONE, 0x60]);
  // The VRC2 and VRC4: each board wires the chip's two register pins its own
  // way. `at` gives the addresses of a register's four places.
  for (const [mapper, sub, ...at] of [[23, 1, 0, 1, 2, 3], [23, 2, 0, 4, 8, 12],
    [23, 3, 0, 1, 2, 3], [25, 1, 0, 2, 1, 3], [25, 2, 0, 8, 4, 12], [25, 3, 0, 2, 1, 3],
    [23, 0, 0, 1, 2, 3], [23, 0, 0, 4, 8, 12], [25, 0, 0, 2, 1, 3], [25, 0, 0, 8, 4, 12]]) {
    const vrc2 = sub === 3, name = `mapper ${mapper} submapper ${sub}`;
    const ops = [[0x8000, 9], [0xA000, 10], [0x8000], [0xA000], [0xC000], [0xE000],
      [0xB000 + at[0], 5], [0xB000 + at[1], 1], [0xB000 + at[2], 7], [0xB000 + at[3], 2],
      [0xE000 + at[2], 3], [0xE000 + at[3], 4],
      ['picture', 0], ['picture', 0x400], ['picture', 0x1C00],
      [0x9000, 0], ['screens'], [0x9000, 1], ['screens'], [0x9000, 2], ['screens']];
    const want = [9, 10, 30, 31, 0x15, 0x27, 0x43, ...VERTICAL, ...HORIZONTAL,
      ...(vrc2 ? VERTICAL : ONE)];
    if (vrc2) {
      ops.push([0x6000, 1], [0x6000], [0x6000, 0], [0x6000], [0x9000 + at[2], 2], [0x8000]);
      want.push(0x61, 0x60, 9);
    } else {
      ops.push([0x9000 + at[2], 2], [0x8000], [0xC000]);
      want.push(30, 9);
      if (sub) {                                      // 2 KiB of RAM, turned on by bit 0
        ops.push([0x6000, 5], [0x6000], [0x9000 + at[2], 1], [0x6000, 6], [0x6800], [0x7000]);
        want.push(0x60, 6, 0x70);
      }
      // the interrupt, counting CPU cycles
      ops.push([0x3F0, 0], [0xF000 + at[0], 0], [0xF000 + at[1], 14], [0xF000 + at[2], 6],
        ['irq on'], ['wait', 60], [0x3F0]);
      want.push(0x77);
    }
    await board(name, { mapper, sub, prg: 16, chr: 32, ram: sub && !vrc2 ? 5 : 0, nes2: !!sub },
      ops, want);
  }
  // Namco 163 without cartridge RAM
  await board('mapper 19 without RAM', { mapper: 19, sub: 3, prg: 8, chr: 16 },
    [[0xF800, 0x40], [0x6000, 5], [0x6000], [0xE000, 3], [0x8000]], [0x60, 3]);
  await assert.rejects(boot('nes', boardCart({ mapper: 210, prg: 8, chr: 16, nes2: false }, [])),
    /NES 2.0 header/);
}
// An 8 KiB program, whose size the header gives as a power of two, plays as if
// it were stored twice.
{
  const plain = boardCart({ mapper: 0, prg: 1, chr: 1 }, [[0x8000], [0xA000], ['picture', 0x400]]);
  plain.copyWithin(16, 16 + 0x2000, 16 + 0x4000);
  const small = new Uint8Array(plain.length - 0x2000);
  small.set(plain.subarray(0, 16));
  small.set(plain.subarray(16 + 0x2000), 16);
  small[4] = 0x34;
  small[9] = 0x0F;
  const c = await boot('nes', small);
  frames(c, 6);
  assert.deepEqual(low(c, 3), [1, 1, 1], 'an 8 KiB program');
  repeats(c);
  await assert.rejects(boot('nes', small.subarray(0, 16 + 0x2000)), /shorter/);
}
console.log('cartridge chips, Super Game Boy and mid-line pictures: PASS');
