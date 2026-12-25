// Two kinds of Game Boy Advance cartridge that answer in their own way:
// Vast Fame's, with a lock on the save memory, and programs that print on
// Nintendo's development cartridge.   node tests/gba_carts.mjs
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
process.exit(failures ? 1 : 0);
