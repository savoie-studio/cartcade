// n64_whole_fields.mjs — checks when the Nintendo 64 reports a picture as
// drawn, with a cartridge made here.
//
// Donkey Kong 64 stops for good if two pictures end in one field, so there a
// picture started and finished within a field ends as the next field starts
// (command() in n64_rdp.c says why). The cartridge's program sends the drawing
// chip a picture's end twice: all in one field, then with the picture's
// first command a field earlier. It leaves how long each report took, in
// Counts, at 80300000. Other games hear at once, both times.
//
// Usage: node tests/n64_whole_fields.mjs [core.wasm]
import { setFlagsFromString } from 'node:v8';
setFlagsFromString('--no-concurrent-sparkplug');   // see core_contract.mjs
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { Core } from '../player/js/core.js';

const COUNT = 9, FIELD = 783500;          // a field in Counts

// The cartridge, with a game's code in its header. Registers by number,
// instructions as in the CPU's manual.
function buildRom(id) {
  const rom = new Uint8Array(0x8000), v = new DataView(rom.buffer);
  const I = (op, rs, rt, imm) => (op << 26 | rs << 21 | rt << 16 | imm & 0xFFFF) >>> 0;
  const li = (rt, x) => [I(15, 0, rt, x >>> 16), I(13, rt, rt, x)],
    lw = (rt, off, base) => I(0x23, base, rt, off), sw = (rt, off, base) => I(0x2B, base, rt, off);
  const mfc0 = (rt, rd) => (0x40000000 | rt << 16 | rd << 11) >>> 0;
  const R = (rs, rt, rd, f) => (rs << 21 | rt << 16 | rd << 11 | f) >>> 0;
  const [box, start, now, list, t, vi, dp, mi] = [8, 9, 10, 11, 13, 14, 15, 16];
  // Waits until the picture is past line 200 of 525, or before it.
  const past = [lw(t, 0x10, vi), I(11, t, t, 200), I(5, t, 0, -3), 0];
  const before = [lw(t, 0x10, vi), I(11, t, t, 200), I(4, t, 0, -3), 0];
  // Sends the drawing chip one command of the list.
  const send = at => [I(9, list, t, at), sw(t, 0, dp), I(9, list, t, at + 8), sw(t, 4, dp)];
  // Sends the picture's end, and stores how long until it is reported.
  const end = i => [
    mfc0(start, COUNT), ...send(8),
    lw(t, 8, mi), I(12, t, t, 0x20), I(4, t, 0, -3), 0,
    mfc0(now, COUNT), R(now, start, now, 0x23), sw(now, i * 4, box),
    I(13, 0, t, 0x800), sw(t, 0, mi),
  ];
  const code = [
    li(box, 0xA0300000), li(vi, 0xA4400000), li(dp, 0xA4100000), li(mi, 0xA4300000),
    li(t, 0x3202), sw(t, 0, vi), li(t, 0x20D), sw(t, 0x18, vi), li(t, 0xC15), sw(t, 0x1C, vi),
    li(t, 0x140), sw(t, 8, vi),
    // the list, at 200000: a sync, then the picture's end
    li(list, 0xA0200000), li(t, 0xE7000000), sw(t, 0, list), sw(0, 4, list),
    li(t, 0xE9000000), sw(t, 8, list), sw(0, 12, list), li(list, 0x200000),
    I(13, 0, t, 1), sw(t, 0xC, dp),
    past, before, past, send(0), end(0),
    past, send(0), before, past, end(1),
    I(4, 0, 0, -1), 0,
  ].flat();
  v.setUint32(0, 0x80371240); v.setUint32(4, 0xF); v.setUint32(8, 0x80000400);
  rom.set(new TextEncoder().encode('PICTURE END CHECK   '), 0x20);
  rom.set(new TextEncoder().encode(id), 0x3B);
  code.forEach((w, i) => v.setUint32(0x40 + i * 4, w));
  return rom;
}

// How long the two reports took.
async function reports(id) {
  const file = process.argv[2] ?? new URL('../player/cores/n64.wasm', import.meta.url);
  const { instance } = await WebAssembly.instantiate(readFileSync(file), {});
  instance.exports._initialize?.();
  const core = new Core(instance.exports);
  core.loadRom(buildRom(id));
  for (let i = 0; i < 30; i++) core.runFrame();
  const mem = core.cheatMemory(),
    word = a => [0, 1, 2, 3].reduce((x, i) => x * 256 + mem.bytes()[mem.ram(0x80300000 + a + i)],
      0);
  return [word(0), word(4)];
}

for (const id of ['NDOE', 'NDOP', 'NXXE']) {
  const [within, across] = await reports(id);
  const waits = id.startsWith('NDO');
  assert.ok(within > 0 && across > 0, `${id}: both pictures end (${within}, ${across})`);
  // The first is sent at line 200 of 525, so about 0.62 of a field is left.
  assert.ok(waits ? Math.abs(within / FIELD - 0.62) < 0.05 : within < 2000,
    `${id}: a picture within one field took ${within}`);
  assert.ok(across < 2000, `${id}: a picture across two fields took ${across}`);
}
console.log('PASS  Nintendo 64: a picture drawn within one field ends with it in Donkey Kong 64, ' +
  'and at once in other games');
