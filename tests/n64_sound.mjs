// n64_sound.mjs — checks how the Nintendo 64's sound buffers follow each
// other, with a cartridge made here.
//
// A buffer that ends on an 8 KB boundary moves the next one 8 KB on, and
// games pass an address 8 KB too low to make up for it. The cartridge's
// program hands the sound hardware the address and size it finds in a
// mailbox at 80300000. Each 8 KB of memory holds its own level, so the sound
// tells which of them is playing.
//
// Usage: node tests/n64_sound.mjs [core.wasm]
import { setFlagsFromString } from 'node:v8';
setFlagsFromString('--no-concurrent-sparkplug');   // see core_contract.mjs
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { Core } from '../player/js/core.js';

// The cartridge: screen and sound on, then the mailbox for ever. Registers by
// number, instructions as in the CPU's manual.
function buildRom() {
  const rom = new Uint8Array(0x8000), v = new DataView(rom.buffer);
  const I = (op, rs, rt, imm) => (op << 26 | rs << 21 | rt << 16 | imm & 0xFFFF) >>> 0;
  const li = (rt, x) => [I(15, 0, rt, x >>> 16), I(13, rt, rt, x)],
    lw = (rt, off, base) => I(0x23, base, rt, off),
    sw = (rt, off, base) => I(0x2B, base, rt, off);
  const [box, ai, a, vi] = [8, 9, 11, 14];
  const code = [
    li(box, 0xA0300000), li(ai, 0xA4500000), li(vi, 0xA4400000),
    li(a, 0x3202), sw(a, 0, vi), li(a, 0x20D), sw(a, 0x18, vi), li(a, 0xC15), sw(a, 0x1C, vi),
    li(a, 0x140), sw(a, 8, vi),
    li(a, 1), sw(a, 8, ai), li(a, 0x5F1), sw(a, 0x10, ai), li(a, 15), sw(a, 0x14, ai),
  ].flat();
  const loop = code.length;
  // until there is a size in the mailbox
  code.push(lw(a, 4, box), I(4, a, 0, loop - code.length - 2), 0);
  code.push(lw(a, 0, box), sw(a, 0, ai), lw(a, 4, box), sw(a, 4, ai), sw(0, 4, box),
    I(4, 0, 0, loop - code.length - 6), 0);
  v.setUint32(0, 0x80371240); v.setUint32(4, 0xF); v.setUint32(8, 0x80000400);
  rom.set(new TextEncoder().encode('SOUND CHECK         '), 0x20);
  code.forEach((w, i) => v.setUint32(0x40 + i * 4, w));
  return rom;
}

// A core with the levels in memory. play() puts a buffer in the mailbox;
// levels() tells what was heard since.
async function boot() {
  const file = process.argv[2] ?? new URL('../player/cores/n64.wasm', import.meta.url);
  const { instance } = await WebAssembly.instantiate(readFileSync(file), {});
  instance.exports._initialize?.();
  const core = new Core(instance.exports);
  core.loadRom(buildRom());
  const mem = core.cheatMemory(), at = a => mem.ram(0x80000000 + a);
  for (let i = 0; i < 20; i++) core.runFrame();
  const word = (a, x) => {
    for (let i = 0; i < 4; i++) mem.bytes()[at(a + i)] = x >>> (24 - i * 8);
  };
  // 8 KB blocks 1 to 5, at levels 1000 to 5000
  const BASE = 0x320000;
  for (let b = 0; b < 6; b++)
    for (let i = 0; i < 0x2000; i += 4) word(BASE + b * 0x2000 + i, b * 1000 * 0x10001);
  let heard = [];
  const run = frames => {
    while (frames--) {
      core.runFrame();
      const a = core.audio();
      for (let k = 2; k < a.length; k += 2)
        if (a[k] >= 1000 && a[k] % 1000 === 0 && a[k] === a[k - 2] && heard.at(-1) !== a[k])
          heard.push(a[k]);
    }
  };
  return {
    core,
    play: (block, off, size) => {
      word(0x300000, BASE + block * 0x2000 + off);
      word(0x300004, size);
      run(1);
    },
    // once the sound has stopped: what was heard, in order
    levels: () => {
      run(40);
      const all = heard;
      heard = [];
      return all;
    },
  };
}

{ // The second address is 8 KB too low, as the library passes it.
  const { play, levels } = await boot();
  play(1, 0, 0x2000); play(2, 0, 0x1000);
  assert.deepEqual(levels(), [1000, 3000], 'a buffer after one that ends on the boundary plays 8 ' +
    'KB further on');
}
{ // It ends short of the boundary: nothing moves.
  const { play, levels } = await boot();
  play(1, 0, 0x1000); play(2, 0, 0x1000);
  assert.deepEqual(levels(), [1000, 2000], 'a buffer after one that ends elsewhere stays');
}
{ // The move is kept while nothing plays, goes to one buffer only, and is in a save state.
  const { core, play, levels } = await boot();
  play(1, 0x1000, 0x1000);
  assert.deepEqual(levels(), [1000]);
  const other = await boot();
  other.core.loadState(core.saveState());
  for (const c of [{ play, levels }, other]) {
    c.play(3, 0, 0x1000); c.play(1, 0, 0x1000);
    assert.deepEqual(c.levels(), [4000, 1000], 'the move waits for the next buffer, once');
  }
}
console.log('PASS  Nintendo 64: sound buffers on and off the 8 KB boundary, and in a save state');
