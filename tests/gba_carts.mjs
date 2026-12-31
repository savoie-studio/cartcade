// Game Boy Advance cartridges that answer in their own way: Vast Fame's,
// with a lock on the save memory; programs that print on Nintendo's
// development cartridge; EEPROM saves, which take time to write; and those too
// large for the console to see at once.   node tests/gba_carts.mjs
import { readFileSync } from 'node:fs';
import { Core } from '../player/js/core.js';
const module = new WebAssembly.Module(readFileSync(new URL('../player/cores/gba.wasm',
  import.meta.url)));
let failures = 0;
const check = (ok, what, saw) => {
  console.log(`${ok ? 'ok  ' : 'FAIL'} ${what}${ok ? '' : `: ${saw}`}`);
  if (!ok) failures++;
};
/** A cartridge that makes a list of byte writes to the save memory, then stays. */
function start(writes, change = () => {}) {
  const rom = new Uint8Array(0x10000), view = new DataView(rom.buffer);
  const code = (at, words) => words.forEach((w, i) => view.setUint32(at + i * 4, w, true));
  code(0, [0xEA00007E]);                                       // b $200
  rom[0xB2] = 0x96;
  code(0x200, [
    // r0 = the list, r1 = the save memory
    0xE28F001C, 0xE3A0140E,
    // next: value and address in one word; 0 ends the list
    0xE4902004, 0xE1B03002, 0x0AFFFFFE,
    0xE1A03822, 0xE1A02802, 0xE7C13822, 0xEAFFFFF8]);          // strb value,[r1, address]; b next
  code(0x224, writes.map(([a, v]) => (v << 16 | a | 0x80000000) >>> 0));
  change(rom, view);
  const core = new Core(new WebAssembly.Instance(module, {}).exports);
  core.loadRom(rom);
  for (let f = 0; f < 6; f++) core.runFrame();
  return core;
}
// The save memory; the start-up code Vast Fame's cartridges are known by; and
// the writes that unlock their save memory and choose how it is mixed up.
const save = core => new Uint8Array(core.e.memory.buffer, core.e.emu_save_ram(),
  core.e.emu_save_ram_size());
const lock = rom => rom.set([0xB4, 0, 0x9F, 0xE5, 0x99, 0x10, 0xA0, 0xE3, 0, 0x10, 0xC0, 0xE5,
  0xAC, 0, 0x9F, 0xE5],
  0x15C);
const key = (...bytes) => bytes.map((v, i) => [0xFFF8 + i, v]);
const mode = m => [...key(0x99, 2, 5, 2, 3), [0xFFFE, m], ...key(0x99, 3, 0x62, 2, 0x56)];
{
  const held = (writes) => save(start(writes, lock));
  check(held([[0x1234, 0x5A]])[0x1234] !== 0x5A, 'locked save memory takes no writes', 'written');
  check(held([...mode(0), [0x1234, 0x5A]])[0x1234] === 0x5A, 'the key and mode 0 open it',
    'not written');
  check(held([...mode(0), [0xFFFE, 1], [0x1234, 0x5A]])[0x1234] === 0x5A, 'the other key shuts ' +
    'the mode in', 'changed');
  const one = held([...mode(1), [0x0001, 0x5A]]);
  check(one[0x0010] === 0x5A, 'mode 1 moves address bit 0 to bit 4',
    one.indexOf(0x5A).toString(16));
  const spread = m => {
    const seen = new Set();
    for (let b = 0; b < 15; b++) seen.add(held([...mode(m), [1 << b, 0xC3]]).lastIndexOf(0xC3));
    return seen.size;
  };
  check([1, 2, 3].every(m => spread(m) === 15), 'every mode keeps addresses apart',
    [1, 2, 3].map(spread));
  check(held([...mode(4), [5, 0x21]])[5] === 0x84 &&
    held([...mode(0x84), [5, 0x21]])[5] === (0x84 ^ 0xAA),
    'values turn by two bits, and flip', 'wrong');
  const e = start([], lock).e, peek = a => e.gba_debug_peek16(0x08000000 + a);
  check(peek(0x821234) === 0x1234 && peek(0x861234) === (0x1234 ^ 0xAAAA) &&
    peek(0x9F1234) === ((0x1F1234 >> 1 & 0xFFFF) ^ 0xFF), 'each 64 KB past the ROM has its own sum',
    [0x821234, 0x861234, 0x9F1234].map(a => peek(a).toString(16)));
}
{
  const plain = start([]).e,
    prints = start([], (rom, view) => view.setUint32(0x4000, 0x09FE209D, true)).e;
  check(prints.gba_debug_peek16(0x09FE209C) === 0x4770 && prints.gba_debug_peek16(0x09FE20FC) === 0,
    'printing on a development cartridge returns at once', 'nothing there');
  check(plain.gba_debug_peek16(0x09FE209C) === 0x104E, 'other cartridges show the address there',
    plain.gba_debug_peek16(0x09FE209C).toString(16));
}
{
  // Writes block 5 of an EEPROM a bit at a time, then times how long it is busy.
  const data = [0xB1, 2, 3, 4, 5, 6, 7, 0x8D];
  const bits = (v, n) => [...v.toString(2).padStart(n, '0')].map(Number);
  const core = start([], (rom, view) => {
    rom.set(new TextEncoder().encode('EEPROM_V120'), 0x1000);
    rom.set([1, 0, ...bits(5, 14), ...data.flatMap(v => bits(v, 8)), 0], 0x300);
    [ // r0 = the bits, r1 = the EEPROM, r4 = how many
      0xE28F00F8, 0xE3A0140D, 0xE3A04051,
      0xE4D02001, 0xE1C120B0, 0xE2544001, 0x1AFFFFFB,         // strh each
      0xE3A05404, 0xE3A06881, 0xE5856100,                     // timer 0, one step in 64 cycles
      0xE1D120B0, 0xE3120001, 0x0AFFFFFC,                     // until the EEPROM reads 1
      0xE5956100, 0xE3A07402, 0xE5876000, 0xEAFFFFFE,         // the timer to $02000000
    ].forEach((w, i) => view.setUint32(0x200 + i * 4, w, true));
  });
  const time = core.e.gba_debug_peek16(0x02000000) * 64;
  check(time > 108000 && time < 108800, 'an EEPROM takes 6.5 ms to store a block', time);
  check(data.every((v, i) => save(core)[40 + i] === v), 'and the block is stored',
    save(core).slice(40, 48));
}
{
  // A 64 MB cartridge. Each 512 bytes start with their own number, and the
  // program, in the first 512, makes a list of writes: address, value, bytes.
  const large = (writes, first = [0x10000200, 0x08001000, 4], frames = 3) => {
    const rom = new Uint8Array(64 << 20), view = new DataView(rom.buffer);
    const code = (at, words) => words.forEach((w, i) => view.setUint32(at + i * 4, w, true));
    for (let i = 1; i < rom.length / 512; i++) view.setUint32(i * 512, i, true);
    code(0, [0xEA00004E]);                                     // b $140
    rom[0xB2] = 0x96;
    code(0x100, first);
    code(0x140, [
      0xE28F0018, 0xE8B0000E, 0xE3530000, 0x0AFFFFFE,          // each: r1, r2, r3; r3 = 0 ends
      0xE3530004, 0x05812000, 0x11C120B0, 0xEAFFFFF8]);        // str or strh
    code(0x160, [...writes.flat(), 0, 0, 0]);
    const core = new Core(new WebAssembly.Instance(module, {}).exports);
    core.loadRom(rom);
    for (let f = 0; f < frames; f++) core.runFrame();
    return core;
  };
  const block = (core, at) => core.e.gba_debug_peek16(at) | core.e.gba_debug_peek16(at + 2) << 16;
  const blocks = (core) => [0x08001000, 0x08001200, 0x08001600, 0x08001800, 0x08001E00]
    .map(a => block(core, a));
  const is = (what, got, want) => check(`${got}` === `${want}`, what, got);
  const R = 0x08800180;
  const empty = [0x08001800, 0x08001E00].map(a => (a >> 1 & 0xFFFF) | (a + 2 >> 1 & 0xFFFF) << 16);
  is('a 64 MB cartridge starts with what its header asks for', blocks(large([])),
    [1, 2, 4, ...empty]);
  const words = [[R + 4, 0x12100200, 4], [R + 8, 0x08001800, 4], [R + 12, 4, 4], [R, 0x11, 4]];
  is('it shows blocks past 32 MB', blocks(large(words)), [1, 2, 4, 0x10801, 0x10804]);
  const halves = [...words, [R + 8, 0x1000, 2], [R + 4, 0x13FFFC00, 4], [R + 12, 2, 2], [R, 1, 2]];
  const core = large(halves), want = [0x1FFFE, 0x1FFFF, 4, 0x10801, 0x10804];
  is('and takes halfwords', blocks(core), want);
  is('its start stays', core.e.gba_debug_peek16(0x080000B2) & 0xFF, 0x96);
  const twin = large(halves, undefined, 0);
  twin.loadState(core.saveState());
  is('save states keep what it shows', blocks(twin), want);
  let message = '';
  try { large([], [0, 0, 0]); } catch (e) { message = e.message; }
  check(/too large/.test(message), 'another file that large is refused', message || 'it loaded');
}
process.exit(failures ? 1 : 0);
