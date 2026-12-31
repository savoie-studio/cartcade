// n64_save.mjs — checks the Nintendo 64's SRAM saves: the usual 32 KB, and
// the 96 KB in three parts, with a cartridge made here.
//
// The cartridge runs one program: it takes an order from a mailbox in memory
// at 80300000 and copies a block to or from the save chip, or reads or
// writes one word of it, as a game would.
//
// Usage: node tests/n64_save.mjs [core.wasm]
import { setFlagsFromString } from 'node:v8';
setFlagsFromString('--no-concurrent-sparkplug');   // see core_contract.mjs
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { Core } from '../player/js/core.js';

const PART = 0x8000, PARTS = [0x08000000, 0x08040000, 0x08080000];
const FROM_CHIP = 1, TO_CHIP = 2, READ_WORD = 3, WRITE_WORD = 4;

// The program, as the cartridge's own start-up code. `code` is the game's
// two letters, which decide its save chip.
function buildRom(code) {
  const rom = new Uint8Array(0x8000), v = new DataView(rom.buffer);
  const I = (op, rs, rt, imm) => (op << 26 | rs << 21 | rt << 16 | imm & 0xFFFF) >>> 0;
  const li = (rt, x) => [I(15, 0, rt, x >>> 16), I(13, rt, rt, x)],
    lw = (rt, off, base) => I(0x23, base, rt, off),
    sw = (rt, off, base) => I(0x2B, base, rt, off);
  const [box, pi, vi, order, cart, ram, len, t] = [8, 9, 10, 11, 12, 13, 14, 15];
  const out = [
    li(box, 0xA0300000), li(pi, 0xA4600000), li(vi, 0xA4400000),
    li(t, 0x3202), sw(t, 0, vi), li(t, 0x20D), sw(t, 0x18, vi), li(t, 0xC15), sw(t, 0x1C, vi),
    li(t, 0x140), sw(t, 8, vi),
  ].flat();
  // Runs `body` if the order is number n.
  const when = (n, body) =>
    out.push(I(9, 0, t, n), I(5, order, t, body.length + 1), 0, ...body);
  const loop = out.length;
  out.push(lw(order, 0, box), I(4, order, 0, loop - out.length - 2), 0);
  out.push(lw(cart, 4, box), lw(ram, 8, box), lw(len, 12, box));
  when(FROM_CHIP, [sw(ram, 0, pi), sw(cart, 4, pi), sw(len, 12, pi)]);
  when(TO_CHIP, [sw(ram, 0, pi), sw(cart, 4, pi), sw(len, 8, pi)]);
  when(READ_WORD, [lw(t, 0, cart), sw(t, 16, box)]);
  when(WRITE_WORD, [lw(t, 16, box), sw(t, 0, cart)]);
  const wait = out.length;
  out.push(lw(t, 16, pi), I(12, t, t, 3), I(5, t, 0, wait - out.length - 3), 0);
  out.push(sw(0, 0, box), I(4, 0, 0, loop - out.length - 2), 0);
  v.setUint32(0, 0x80371240); v.setUint32(4, 0xF); v.setUint32(8, 0x80000400);
  rom.set(new TextEncoder().encode('SAVE CHECK          '), 0x20);
  rom.set(new TextEncoder().encode(`N${code}J`), 0x3B);
  out.forEach((w, i) => v.setUint32(0x40 + i * 4, w));
  return rom;
}

const wasm = new WebAssembly.Module(readFileSync(process.argv[2] ?? 'player/cores/n64.wasm'));

function boot(code, save) {
  const { exports: e } = new WebAssembly.Instance(wasm, {});
  e._initialize?.();
  const core = new Core(e);
  core.loadRom(buildRom(code));
  const chip = () => new Uint8Array(e.memory.buffer, e.emu_save_ram(), e.emu_save_ram_size());
  if (save) chip().set(save);
  const mem = core.cheatMemory(), at = a => mem.ram(0x80300000 + a);
  const put = (a, x) => {
    for (let i = 0; i < 4; i++) mem.bytes()[at(a + i)] = x >>> (24 - 8 * i);
  };
  const get = a => [0, 1, 2, 3].reduce((x, i) => (x << 8 | mem.bytes()[at(a + i)]) >>> 0, 0);
  for (let i = 0; i < 20; i++) core.runFrame();
  const order = (n, cart, len = 4, word = 0) => {
    put(4, cart); put(8, 0x00300100); put(12, len - 1); put(16, word); put(0, n);
    for (let i = 0; i < 10 && get(0); i++) core.runFrame();
    assert.equal(get(0), 0, 'the program answered');
  };
  return {
    chip,
    read: (a, len) => {
      order(FROM_CHIP, a, len);
      return Array.from({ length: len }, (_, i) => mem.bytes()[at(0x100 + i)]);
    },
    write: (a, data) => {
      data.forEach((x, i) => { mem.bytes()[at(0x100 + i)] = x; });
      order(TO_CHIP, a, data.length);
    },
    readWord: a => { order(READ_WORD, a + 0xA0000000); return get(16); },
    writeWord: (a, x) => order(WRITE_WORD, a + 0xA0000000, 4, x),
  };
}
const block = n => Array.from({ length: 64 }, (_, i) => (n * 67 + i * 3 + 1) & 0xFF);

// 96 KB: each part keeps its own data, at its start and at its end.
const big = boot('DZ');
assert.equal(big.chip().length, 3 * PART + 0x8000, '96 KB, then the Controller Pak');
const pak = big.chip().slice(3 * PART);
PARTS.forEach((a, n) => {
  big.write(a, block(n));
  big.write(a + PART - 64, block(n + 3));
  big.writeWord(a + 0x100, 0x11223344 * (n + 1));
});
big.write(0x080C0000, block(9));
big.writeWord(0x080C0100, 0xDEADBEEF);
const checkBig = (m, when) => PARTS.forEach((a, n) => {
  assert.deepEqual(m.read(a, 64), block(n), `part ${n + 1}, start, ${when}`);
  assert.deepEqual(m.read(a + PART - 64, 64), block(n + 3), `part ${n + 1}, end, ${when}`);
  assert.equal(m.readWord(a + 0x100), 0x11223344 * (n + 1), `part ${n + 1}, a word, ${when}`);
});
checkBig(big, 'as written');
assert.deepEqual([...big.chip().slice(PART, PART + 64)], block(1), 'the parts follow each other');
assert.deepEqual(big.chip().slice(3 * PART), pak, 'the Controller Pak was left alone');
checkBig(boot('DZ', big.chip().slice()), 'after a restart');

// 32 KB: one part, seen again at every address.
const small = boot('ZL');
assert.equal(small.chip().length, PART + 0x8000, '32 KB, then the Controller Pak');
small.write(PARTS[0], block(1));
small.writeWord(PARTS[0] + 0x100, 0xCAFE1234);
for (const a of PARTS) {
  assert.deepEqual(small.read(a, 64), block(1), 'the same data at every part');
  assert.equal(small.readWord(a + 0x100), 0xCAFE1234, 'the same word at every part');
}
console.log('N64 SRAM saves: 32 KB, and 96 KB in three parts, kept and read back');
