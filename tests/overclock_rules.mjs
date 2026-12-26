// overclock_rules.mjs — checks where the overclock must hold back.
//
// Game Boy Advance: a transfer (DMA) starts a few cycles after the write that
// asks for it, and some games jump straight into the code it copies. The
// cartridge made here does that with 0 to 7 idle instructions between, and
// notes whether the old or the new code ran: the same at every speed.
//
// NES and Super Nintendo: a game's first 10 seconds go exactly as at normal
// speed, and the overclock works after that.
//
// Usage: node tests/overclock_rules.mjs
//        (GBA_WASM, NES_WASM and SNES_WASM name other cores to test)
import { setFlagsFromString } from 'node:v8';
setFlagsFromString('--no-concurrent-sparkplug');   // see core_contract.mjs
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { Core } from '../player/js/core.js';
import { samples } from './state_samples.mjs';

const RUNNER = 0x200, NEW_CODE = 0x600, PADS = 8;

// The cartridge. ARM instructions as in the CPU's manual.
function buildRom() {
  const rom = new Uint8Array(0x8000), v = new DataView(rom.buffer);
  const li = (r, x) => [
    0xE3A00000 | r << 12 | x & 255,
    ...[12, 8, 4].map((turn, i) =>
      0xE3800000 | r << 16 | r << 12 | turn << 8 | x >>> 8 * (i + 1) & 255)];
  const put = (at, words) => words.forEach((w, i) => v.setUint32(at + i * 4, w >>> 0, true));
  rom[0xB2] = 0x96;
  put(0, [0xEA00002E]);                             // b 0xC0
  put(0xC0, [                                       // copies the runner to fast RAM
    ...li(0, 0x08000000 + RUNNER), ...li(1, 0x03000200), ...li(2, 0x100), ...li(12, 0x03000200),
    0xE4903004, 0xE4813004, 0xE2522001, 0x1AFFFFFB, // ldr, str, subs, bne
    0xE12FFF1C,                                     // bx r12
  ]);
  const code = [
    ...li(4, 0x040000D4), ...li(5, 0x03000100), ...li(7, 0x02000000),
    ...li(8, 0xE3A00001), ...li(9, 0xE12FFF1E),     // the old code: mov r0,#1; bx lr
    ...li(10, 0x08000000 + NEW_CODE), ...li(11, 0x84000002),
  ];
  for (let pad = 0; pad < PADS; pad++)
    code.push(
      0xE8850300,                                   // stmia r5,{r8,r9}: the old code
      0xE1A0000A, 0xE1A01005, 0xE1A0200B,           // from, to, two words now
      0xE28FE004 + pad * 4,                         // lr = after the bx
      0xE8840007,                                   // stmia r4,{r0-r2}: start DMA 3
      ...Array(pad).fill(0xE1A00000), 0xE12FFF15,   // nops, bx r5
      0xE4870004);                                  // str r0,[r7],#4
  put(RUNNER, [...code, 0xEAFFFFFE]);
  put(NEW_CODE, [0xE3A00002, 0xE12FFF1E]);          // mov r0,#2; bx lr
  return rom;
}

async function boot(system, rom, percent) {
  const file = process.env[`${system.toUpperCase()}_WASM`]
    ?? new URL(`../player/cores/${system}.wasm`, import.meta.url);
  const { instance } = await WebAssembly.instantiate(readFileSync(file), {});
  instance.exports._initialize?.();
  const core = new Core(instance.exports);
  core.loadRom(rom);
  core.setOverclock(percent);
  return core;
}

async function whichRan(percent) {
  const core = await boot('gba', buildRom(), percent);
  for (let i = 0; i < 5; i++) core.runFrame();
  const mem = core.cheatMemory();
  return Array.from({ length: PADS }, (_, i) => mem.bytes()[mem.ram(0x02000000 + i * 4)]).join(' ');
}
const normal = await whichRan(100);
assert.match(normal, /^(1 )*2( 2)*$/, `the new code should run once there is time: ${normal}`);
for (const percent of [125, 150, 200, 300, 400])
  assert.equal(await whichRan(percent), normal, `Game Boy Advance at ${percent}%`);

// The sample games, made to count in work RAM for as long as they run.
const nes = samples().find(s => s.name === 'nes-nrom').rom.slice(),
  snes = samples().find(s => s.name === 'snes').rom.slice();
const counting = [0xE6, 0x10, 0xD0, 0xFC, 0xE6, 0x11, 0x4C];   // inc $10, bne, inc $11, jmp
const nesAt = 16 + ((nes[16 + 0x7FFC] | nes[16 + 0x7FFD] << 8) & 0x7FFF),
  snesAt = (snes[0x7FFC] | snes[0x7FFD] << 8) & 0x7FFF;
nes.set([0x78, ...counting, (nesAt - 15) & 255, 0x80 | (nesAt - 15) >> 8], nesAt);
snes.set([0x78, ...counting, (snesAt + 1) & 255, 0x80 | (snesAt + 1) >> 8], snesAt);

const same = (a, b) => Buffer.compare(Buffer.from(a.saveState()), Buffer.from(b.saveState())) === 0;
for (const [name, rom] of Object.entries({ nes, snes })) {
  const cores = await Promise.all([100, 200].map(p => boot(name, rom, p)));
  const run = n => { for (let i = 0; i < n; i++) cores.forEach(c => c.runFrame()); };
  run(598);
  assert.ok(same(...cores), `${name}: the first 10 seconds should go as at normal speed`);
  run(60);
  assert.ok(!same(...cores), `${name}: the overclock should work after 10 seconds`);
}
console.log('PASS  overclock: code copied by DMA is there in time (Game Boy Advance); ' +
  'games start at normal speed (NES, Super Nintendo)');
