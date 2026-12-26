// n64_overclock.mjs — checks the Nintendo 64 overclock around a timer, with a
// cartridge made here.
//
// Donkey Kong 64 gets the extra speed only while no timer is about to go off
// (emu_set_overclock in n64_core.c says why). The cartridge's program counts
// loops over the same stretch of the Count register, first with its timer
// far away, then with it near, and leaves both numbers at 80300000. It does
// so as it starts, where every game runs at normal speed, and again 3.5
// seconds later. Five games have a highest speed.
//
// Usage: node tests/n64_overclock.mjs [core.wasm]
import { setFlagsFromString } from 'node:v8';
setFlagsFromString('--no-concurrent-sparkplug');   // see core_contract.mjs
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { Core } from '../player/js/core.js';

const SPAN = 200000, COUNT = 9, COMPARE = 11;       // in Counts, two cycles each

// The cartridge, with a game's code in its header. Registers by number,
// instructions as in the CPU's manual.
function buildRom(id) {
  const rom = new Uint8Array(0x8000), v = new DataView(rom.buffer);
  const I = (op, rs, rt, imm) => (op << 26 | rs << 21 | rt << 16 | imm & 0xFFFF) >>> 0;
  const li = (rt, x) => [I(15, 0, rt, x >>> 16), I(13, rt, rt, x)],
    sw = (rt, off, base) => I(0x2B, base, rt, off);
  const mfc0 = (rt, rd) => (0x40000000 | rt << 16 | rd << 11) >>> 0,
    mtc0 = (rt, rd) => (0x40800000 | rt << 16 | rd << 11) >>> 0;
  const R = (rs, rt, rd, f) => (rs << 21 | rt << 16 | rd << 11 | f) >>> 0;
  const [box, start, now, span, n, t, vi] = [8, 9, 10, 11, 12, 13, 14];
  const code = [
    li(box, 0xA0300000), li(vi, 0xA4400000), li(span, SPAN),
    li(t, 0x3202), sw(t, 0, vi), li(t, 0x20D), sw(t, 0x18, vi), li(t, 0xC15), sw(t, 0x1C, vi),
    li(t, 0x140), sw(t, 8, vi),
  ].flat();
  [5000000, 250000, 5000000, 250000].forEach((away, i) => {
    if (i === 2)
      code.push(...li(t, 3.5 * 46875000), mfc0(now, COUNT), 0, R(now, t, now, 0x2B),
        I(5, now, 0, -4), 0);
    code.push(mfc0(start, COUNT), ...li(t, away), R(start, t, t, 0x21), mtc0(t, COMPARE),
      I(9, 0, n, 0));
    code.push(I(9, n, n, 1), mfc0(now, COUNT), R(now, start, now, 0x23), R(now, span, now, 0x2B),
      I(5, now, 0, -5), 0);
    code.push(sw(n, i * 4, box));
  });
  code.push(I(4, 0, 0, -1), 0);
  v.setUint32(0, 0x80371240); v.setUint32(4, 0xF); v.setUint32(8, 0x80000400);
  rom.set(new TextEncoder().encode('TIMER CHECK         '), 0x20);
  rom.set(new TextEncoder().encode(id), 0x3B);
  code.forEach((w, i) => v.setUint32(0x40 + i * 4, w));
  return rom;
}

// The four counts: far and near as it starts, far and near later.
async function loops(id, percent) {
  const file = process.argv[2] ?? new URL('../player/cores/n64.wasm', import.meta.url);
  const { instance } = await WebAssembly.instantiate(readFileSync(file), {});
  instance.exports._initialize?.();
  const core = new Core(instance.exports);
  core.loadRom(buildRom(id));
  core.setOverclock(percent);
  for (let i = 0; i < 230; i++) core.runFrame();
  const mem = core.cheatMemory(),
    word = a => [0, 1, 2, 3].reduce((x, i) => x * 256 + mem.bytes()[mem.ram(0x80300000 + a + i)],
      0);
  return [word(0), word(4), word(8), word(12)];
}
const near = (a, b, what) =>
  assert.ok(a > 0 && Math.abs(a / b - 1) < 0.05, `${what}: ${a}, expected about ${b}`);

// [game code, percent, how much faster far from the timer, and near it]
const [usual] = await loops('NDOE', 100);
for (const [id, percent, far, close] of [
    ['NDOE', 100, 1, 1], ['NDOE', 200, 2, 1], ['NDOP', 200, 2, 1], ['NDOE', 150, 32 / 21, 1],
    ['NXXE', 100, 1, 1], ['NXXE', 200, 2, 2],
    ['NOFE', 200, 1, 1], ['NDQE', 200, 1, 1], ['NSCE', 200, 1, 1],
    ['NH5E', 150, 32 / 21, 32 / 21], ['NH5E', 400, 32 / 21, 32 / 21],
    ['NBRE', 150, 32 / 21, 32 / 21], ['NBRE', 200, 32 / 21, 32 / 21],
    ['NXXE', 400, 4, 4],
  ]) {
  const [first, second, a, b] = await loops(id, percent);
  near(first, usual, `${id} at ${percent}%, as it starts`);
  near(second, usual, `${id} at ${percent}%, as it starts, the timer near`);
  near(a, usual * far, `${id} at ${percent}%, the timer far away`);
  near(b, usual * close, `${id} at ${percent}%, the timer near`);
}
console.log('PASS  Nintendo 64: the overclock waits for a near timer in Donkey Kong 64 only, and ' +
  'for the start-up in every game; five games have a highest speed');
