// nes_boards.mjs — checks the NES boards that put one or several games in a
// larger cartridge: mappers 115, 268 and 446, and how loud a Namco 163 is.
//
// Usage: node tests/nes_boards.mjs <nes.wasm>
//
// Each check is a small original cartridge. Every 8 KiB of its program and
// every 1 KiB of its pictures starts with its own number, and the program is
// in all of them, so it goes on whatever it switches. It writes the values
// given, then stores which banks it sees in the console's RAM.
import { setFlagsFromString } from 'node:v8';
setFlagsFromString('--no-concurrent-sparkplug');   // see core_contract.mjs
import { readFileSync } from 'node:fs';
import { Asm, buildRom } from './nes_synthetic_roms.mjs';
import { Core } from '../player/js/core.js';

const wasmPath = process.argv[2];
if (!wasmPath) { console.error('Usage: node tests/nes_boards.mjs <nes.wasm>'); process.exit(2); }
const module = new WebAssembly.Module(readFileSync(wasmPath));

let failures = 0;
function check(ok, what, detail = '') {
  if (!ok) failures++;
  console.log(`${ok ? 'ok  ' : 'FAIL'}  ${what}${!ok && detail ? ' — ' + detail : ''}`);
}
const same = (what, got, want) => check(`${got}` === `${want}`, what, `got ${got}, not ${want}`);

const CODE = 0xF000, IRQS = 0x02, DONE = 0x03, PRG = 0x10, CHR = 0x20;

// Points $2006 at a PPU address.
const ppuAt = (a, addr) => a.lda(0x2002).poke(0x2006, addr >> 8).poke(0x2006, addr & 0xFF);

// `setUp` writes the registers. Then the numbers of the four program banks go
// to $10-$17 and those of the eight picture banks to $20-$2F, low byte first.
function cartridge({ mapper, sub = 0, prg16, chr8 = 0, chrRam = 0, setUp }) {
  const a = new Asm(CODE);
  a.label('reset').sei().cld().ldxI(0xFF).txs().poke(0x2000, 0).poke(0x2001, 0)
    .poke(0x4017, 0x40);                            // none of the console's own interrupts
  a.ldaI(0).staZ(IRQS).staZ(DONE);
  a.label('w1').bit(0x2002).bpl('w1').label('w2').bit(0x2002).bpl('w2');
  setUp(a);
  for (let i = 0; i < 4; i++) {
    a.lda(0x8000 + i * 0x2000).staZ(PRG + i * 2).lda(0x8001 + i * 0x2000).staZ(PRG + i * 2 + 1);
  }
  for (let i = 0; i < 8; i++) {
    ppuAt(a, i * 0x400).lda(0x2007).lda(0x2007).staZ(CHR + i * 2);
    a.lda(0x2007).staZ(CHR + i * 2 + 1);
  }
  a.ldaI(1).staZ(DONE).label('stay').jmp('stay');
  a.label('irq').pha().incZ(IRQS).poke(0x9003, 0).pla().rti();
  const code = a.resolve();
  if (code.length > 0xFF0) throw new Error('Program too large');
  const rom = new Uint8Array(16 + prg16 * 0x4000 + chr8 * 0x2000);
  rom.set([0x4E, 0x45, 0x53, 0x1A, prg16, chr8, (mapper & 15) << 4, (mapper & 0xF0) | 8,
    sub << 4 | mapper >> 8, 0, 0, chrRam]);
  for (let i = 0; i < prg16 * 2; i++) {
    const at = 16 + i * 0x2000;
    rom.set([i & 0xFF, i >> 8], at);
    rom.set(code, at + 0x1000);
    for (const [k, name] of ['irq', 'reset', 'irq'].entries()) {
      const to = a.labels[name];
      rom.set([to & 0xFF, to >> 8], at + 0x1FFA + k * 2);
    }
  }
  for (let i = 0; i < chr8 * 8; i++) {
    rom.set([i & 0xFF, i >> 8], 16 + prg16 * 0x4000 + i * 0x400);
  }
  return rom;
}

function start(rom) {
  const e = new WebAssembly.Instance(module, {}).exports, core = new Core(e);
  core.loadRom(rom);
  return { e, core };
}
function run(options) {
  const { e, core } = start(cartridge(options));
  for (let i = 0; i < 12; i++) core.runFrame();
  const ram = new Uint8Array(e.memory.buffer, e.emu_ram_find(0) >>> 0, 0x800);
  const words = (at, n) => Array.from({ length: n }, (_, i) => ram[at + i * 2]
    | ram[at + i * 2 + 1] << 8);
  if (!ram[DONE]) check(false, 'the program finished');
  return { e, core, irqs: ram[IRQS], prg: words(PRG, 4), chr: words(CHR, 8) };
}
const pokes = (list) => (a) => { for (const [addr, value] of list) a.poke(addr, value); };
// The MMC3's banks 6 and 7 (program) and 0 to 5 (pictures).
const MMC3 = [[0x8000, 6], [0x8001, 4], [0x8000, 7], [0x8001, 5], [0x8000, 0], [0x8001, 8],
  [0x8000, 1], [0x8001, 10], [0x8000, 2], [0x8001, 20], [0x8000, 3], [0x8001, 21],
  [0x8000, 4], [0x8001, 22], [0x8000, 5], [0x8001, 23]];
const PICTURES = [8, 9, 10, 11, 20, 21, 22, 23];
const plus = (list, n) => list.map((x) => x + n);

{
  const board = { mapper: 115, prg16: 32, chr8: 64 };
  const go = (list) => run({ ...board, setUp: pokes([...MMC3, ...list]) });
  let r = go([]);
  same('115: an MMC3 of 256 KiB at first', r.prg, [4, 5, 30, 31]);
  same('115: its pictures', r.chr, PICTURES);
  r = go([[0x6000, 0x40], [0x6001, 1]]);
  same('115: $6000 bit 6 picks the other 256 KiB', r.prg, [36, 37, 62, 63]);
  same('115: $6001 picks the other pictures', r.chr, plus(PICTURES, 256));
  same('115: 16 KiB twice', go([[0x6000, 0x83]]).prg, [6, 7, 6, 7]);
  same('115: 32 KiB', go([[0x6000, 0xA6]]).prg, [12, 13, 14, 15]);
}
{
  const board = { mapper: 268, prg16: 128, chr8: 64 };
  const go = (list) => run({ ...board, setUp: pokes([...MMC3, ...list]) });
  let r = go([]);
  same('268: an MMC3 of 512 KiB at first', r.prg, [4, 5, 62, 63]);
  same('268: its pictures', r.chr, PICTURES);
  same('268: 128 KiB blocks', go([[0x6000, 0x42], [0x6001, 0x80]]).prg, [36, 37, 46, 47]);
  same('268: a 2 MiB game', go([[0x6001, 0x60]]).prg, [4, 5, 254, 255]);
  same('268: the second 1 MiB', go([[0x6001, 0x10]]).prg, [132, 133, 190, 191]);
  same('268: its own CHR A17', go([[0x6000, 0x88]]).chr, plus(PICTURES, 128));
  r = go([[0x6000, 0xC1], [0x6001, 0x80], [0x6002, 3], [0x6003, 0x14]]);
  same('268: 16 KiB twice', r.prg, [20, 21, 20, 21]);
  same('268: 8 KiB of pictures', r.chr, [24, 25, 26, 27, 28, 29, 30, 31]);
  same('268: 32 KiB', go([[0x6000, 0xC1], [0x6001, 0x82], [0x6003, 0x18]]).prg, [24, 25, 26, 27]);
  same('268: the lock', go([[0x6003, 0x80], [0x6000, 0x42]]).prg, [4, 5, 62, 63]);
}
{
  // Fills each of `count` 8 KiB blocks of CHR RAM with a number in its first
  // two bytes, through the outer bank register.
  const fill = (a, count) => {
    for (let i = 0; i < count; i++) {
      ppuAt(a.poke(0x5006, i), 0).poke(0x2007, 0x40 + i).poke(0x2007, 1);
    }
    a.poke(0x5006, 0);
  };
  const board = { mapper: 446, sub: 3, prg16: 64, chrRam: 12 };
  let r = run({ ...board, setUp: pokes([[0x8000, 5]]) });
  same('446: a UNROM at first', r.prg, [10, 11, 126, 127]);
  const h3001 = [[0x5001, 0x20], [0x5003, 0xE0], [0x5000, 0x81]];
  const go = (list) => run({ ...board, setUp: pokes([...h3001, ...list]) });
  same('446: a 256 KiB game on the H3001', go([]).prg, [32, 33, 62, 63]);
  same('446: its banks', go([[0x8000, 7], [0xA000, 9]]).prg, [39, 41, 62, 63]);
  same('446: the other layout', go([[0x8000, 7], [0x9000, 0x80]]).prg, [62, 33, 39, 63]);
  same('446: the lock', go([[0x5001, 0]]).prg, [32, 33, 62, 63]);

  const setUp = (a) => {
    fill(a, 32);
    a.poke(0x5005, 4);
    ppuAt(a, 0).poke(0x2007, 0xEE);                 // must not get there
    pokes([...h3001, ...[0, 8, 64, 128, 248, 0, 0, 0].map((bank, i) => [0xB000 + i, bank])])(a);
  };
  const want = [0x140, 0x141, 0x148, 0x150, 0x15F, 0x140, 0x140, 0x140];
  r = run({ ...board, setUp });
  same('446: 256 KiB of CHR RAM, protected', r.chr, want);
  // The CHR RAM is in save states, and comes back over other contents.
  const state = r.core.saveState(), twin = start(cartridge({ ...board, setUp }));
  twin.core.loadState(state);
  const next = twin.core.saveState();
  check(Buffer.compare(Buffer.from(state), Buffer.from(next)) === 0, '446: a save state holds it');

  const irq = (enable) => run({ ...board, setUp: (a) => {
    pokes([...h3001, [0x9005, 1], [0x9006, 0], [0x9004, 0], [0x9003, enable]])(a);
    a.cli().ldxI(0).label('wait').dex().bne('wait').sei();
  } }).irqs;
  same('446: the counter interrupts once', irq(0x80), 1);
  same('446: and not when it is off', irq(0), 0);
}
{
  // The same tune on boards with each of the three resistors.
  const peaks = [3, 4, 5].map((sub) => {
    const rom = buildRom('n163');
    rom[8] = sub << 4;
    const { core } = start(rom);
    core.setChannelVolume?.(0, 0);
    let peak = 0;
    for (let i = 0; i < 240; i++) {
      core.runFrame();
      for (const s of core.audio()) peak = Math.max(peak, Math.abs(s));
    }
    return peak;
  });
  check(peaks[0] < peaks[1] && peaks[1] < peaks[2], 'Namco 163: three loudnesses', `${peaks}`);
}
{
  const refused = (what, options) => {
    let message = '';
    try { start(cartridge({ setUp() {}, prg16: 8, ...options })); }
    catch (e) { message = e.message; }
    check(/isn't supported/.test(message), what, message || 'it loaded');
  };
  refused('446: other sets of boards are refused', { mapper: 446, sub: 1, chrRam: 12 });
  refused('268: other wirings are refused', { mapper: 268, sub: 4, chrRam: 9 });
}
console.log(failures ? `${failures} failed` : 'NES game boards: all passed');
process.exit(failures ? 1 : 0);
