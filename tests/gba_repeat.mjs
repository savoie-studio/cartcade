// gba_repeat.mjs — checks what a Game Boy Advance game finds past the end of
// its cartridge, with cartridges made here.
//
// The Classic NES Series' 1 MiB chips repeat; the games check that. Any other
// cartridge shows the address bus there. The program copies one word from
// 1 MiB further on, and one from 16 MiB further on, to 02000000.
//
// Usage: node tests/gba_repeat.mjs [core.wasm]
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { Core } from '../player/js/core.js';

function buildRom(id, size) {
  const rom = new Uint8Array(size), v = new DataView(rom.buffer);
  const code = [
    0xE59F0010,               // ldr r0, [pc, #16]
    0xE59F1010,               // ldr r1, [pc, #16]
    0xE3A02402,               // mov r2, #0x02000000
    0xE5900000, 0xE5911000,   // ldr r0, [r0]; ldr r1, [r1]
    0xE8820003,               // stm r2, {r0, r1}
    0x081000C0, 0x090000C0,
  ];
  code[0] = 0xE59F0014; code[1] = 0xE59F1014;
  code.splice(6, 0, 0xEAFFFFFE);                  // b .
  v.setUint32(0, 0xEA00002E, true);               // b 080000C0
  rom.set(new TextEncoder().encode(id), 0xAC);
  rom[0xB2] = 0x96;
  code.forEach((w, i) => v.setUint32(0xC0 + i * 4, w, true));
  return rom;
}

// The two words the program copied, for a cartridge of this code and size.
async function words(id, size) {
  const file = process.argv[2] ?? new URL('../player/cores/gba.wasm', import.meta.url);
  const { instance } = await WebAssembly.instantiate(readFileSync(file), {});
  instance.exports._initialize?.();
  const core = new Core(instance.exports);
  core.loadRom(buildRom(id, size));
  for (let i = 0; i < 3; i++) core.runFrame();
  const mem = core.cheatMemory(),
    word = a => [3, 2, 1, 0].reduce((x, i) => x * 256 + mem.bytes()[mem.ram(0x02000000 + a + i)],
      0);
  return [word(0), word(4)];
}

const FIRST = 0xE59F0014, BUS = 0x00610060;
assert.deepEqual(await words('FXXE', 0x100000), [FIRST, FIRST],
  'a Classic NES Series chip repeats');
assert.deepEqual(await words('AXXE', 0x100000), [BUS, BUS], 'another chip of that size does not');
assert.deepEqual(await words('FXXE', 0x400000), [0, BUS], 'nor does a larger one');
console.log('PASS  Game Boy Advance: Classic NES Series chips repeat past their end, ' +
  'others do not');
