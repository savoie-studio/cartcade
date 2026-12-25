// Direct copies into the Color's picture memory ($FF55), of every size: a
// size of $7F is the largest, 2 KB, and once copied nothing at all.
// node tests/gb_copy.mjs
import { readFileSync } from 'node:fs';
import { Core } from '../player/js/core.js';
const module = new WebAssembly.Module(readFileSync(new URL('../player/cores/gb.wasm',
  import.meta.url)));
let failures = 0;
for (const blocks of [1, 2, 64, 127, 128]) {
  const rom = new Uint8Array(0x8000);
  rom[0x143] = 0xC0; rom.set([0xC3, 0x50, 0x01], 0x100);       // Color only; jp $0150
  const set = (reg, v) => [0x3E, v, 0xE0, reg];                // ld a,v; ldh (reg),a
  rom.set([0xF3, 0xF0, 0x44, 0xFE, 0x90, 0x20, 0xFA,           // wait for V-Blank
    ...set(0x40, 0), ...set(0x51, 0x40), ...set(0x52, 0), ...set(0x53, 0), ...set(0x54, 0),
    ...set(0x55, blocks - 1),
    0xF0, 0x55, 0xE0, 0x80, 0x18, 0xFE], 0x150);               // keep what $FF55 says, then stay
  for (let i = 0; i < 0x1000; i++) rom[0x4000 + i] = 1 + i % 251;
  let sum = 0; for (let i = 0x134; i < 0x14D; i++) sum = sum - rom[i] - 1 & 0xFF; rom[0x14D] = sum;
  const core = new Core(new WebAssembly.Instance(module, {}).exports);
  core.loadRom(rom);
  for (let f = 0; f < 10; f++) core.runFrame();
  const at = a => core.e.gb_debug_peek(a) & 0xFF;
  let copied = 0; while (copied < 0x1000 && at(0x8000 + copied) === 1 + copied % 251) copied++;
  const good = copied === blocks * 16 && at(0xFF80) === 0xFF;
  console.log(`${good ? 'ok  ' : 'FAIL'} a copy of ${blocks * 16} ` +
    `bytes${good ? '' : `: ${copied} arrived, $FF55 is ${at(0xFF80)}`}`);
  if (!good) failures++;
}
process.exit(failures ? 1 : 0);
