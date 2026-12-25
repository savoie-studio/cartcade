// n64_synthetic_rom.mjs — checks the Nintendo 64 core with a small test
// cartridge built here, so the check needs no game file.
//
// The cartridge's program (MIPS code, assembled below) runs one small case
// for each part of the console and writes what it got to a table in memory
// at 80300000, which is compared with what the hardware's documentation
// says. Then, every frame, it reads the controller, counts, paints the
// screen through the RDP and plays a square wave. After that come the
// stick, the paks, rumble, resets, overclocking and a save state.
//
// The kept save states of state_history.mjs belong to exactly this cartridge,
// so its bytes must not change: put new cases in a cartridge of their own.
//
// Usage: node tests/n64_synthetic_rom.mjs [core.wasm]
//        node tests/n64_synthetic_rom.mjs --rom <file>   only writes the cartridge
import { setFlagsFromString } from 'node:v8';
setFlagsFromString('--no-concurrent-sparkplug');   // see core_contract.mjs
import assert from 'node:assert/strict';
import { readFileSync, writeFileSync } from 'node:fs';
import { pathToFileURL } from 'node:url';
import { Core } from '../player/js/core.js';

// ---- a tiny assembler ----
// Registers by their usual names, then instructions by theirs: I and R make the
// two common forms of a word. A branch is { word, to } until assemble() knows
// where its label is.
const [, , v0, , , , , , t0, t1, t2, t3, , , , , s0, s1] = Array.from({ length: 18 }, (_, i) => i);
const k0 = 26, k1 = 27;
const I = (op, rs, rt, imm) => (op << 26 | rs << 21 | rt << 16 | imm & 0xFFFF) >>> 0;
const R = (fn, rd, rs, rt, sa = 0) => (rs << 21 | rt << 16 | rd << 11 | sa << 6 | fn) >>> 0;
const load = op => (rt, off, base) => I(op, base, rt, off);
const [lb, lwl, lw, lbu, lwr, sw, ld, sd] = [0x20, 0x22, 0x23, 0x24, 0x26, 0x2B, 0x37,
  0x3F].map(load);
const addiu = (rt, rs, v) => I(9, rs, rt, v), ori = (rt, rs, v) => I(13, rs, rt, v),
  andi = (rt, rs, v) => I(12, rs, rt, v);
const li = (rt, v) => [I(15, 0, rt, v >>> 16), ori(rt, rt, v)];
const jr = rs => R(8, 0, rs, 0), addu = (d, s, t) => R(0x21, d, s, t), nop = 0;
const mfc0 = (rt, rd) => I(16, 0, rt, rd << 11), mtc0 = (rt, rd) => I(16, 4, rt, rd << 11);
const mtc1 = (rt, fs) => I(17, 4, rt, fs << 11), mfc1 = (rt, fs) => I(17, 0, rt, fs << 11);
const fp = (fn, fd, fs, ft = 0, fmt = 16) =>
  (17 << 26 | fmt << 21 | ft << 16 | fs << 11 | fd << 6 | fn) >>> 0;
const br = (op, rs, rt, to) => ({ word: I(op, rs, rt, 0), to });
const beq = (s, t, to) => br(4, s, t, to), bne = (s, t, to) => br(5, s, t, to),
  b = to => beq(0, 0, to);
const label = name => ({ label: name });
function assemble(list) {
  const flat = list.flat(Infinity), labels = {}, out = [];
  let n = 0;
  for (const x of flat) if (x.label) labels[x.label] = n; else n++;
  for (const x of flat)
    if (!x.label) out.push(x.to ? (x.word | labels[x.to] - out.length - 1 & 0xFFFF) >>> 0 : x);
  return out;
}

// ---- the cases: code that leaves its answer in v0, and that answer ----
const cases = [
  ['mult, low', [li(t0, -3), li(t1, 7), R(0x18, 0, t0, t1), R(0x12, v0, 0, 0)], -21],
  ['mult, high', [li(t0, -3), li(t1, 7), R(0x18, 0, t0, t1), R(0x10, v0, 0, 0)], -1],
  ['div, quotient', [li(t0, -17), li(t1, 5), R(0x1A, 0, t0, t1), R(0x12, v0, 0, 0)], -3],
  ['div, remainder', [li(t0, -17), li(t1, 5), R(0x1A, 0, t0, t1), R(0x10, v0, 0, 0)], -2],
  ['dmultu, high', [addiu(t0, 0, -1), addiu(t1, 0, 16), R(0x1D, 0, t0, t1), R(0x10, v0, 0, 0)], 15],
  ['64-bit store, load and shift',
  [li(t0, 0x12345678), R(0x3C, t0, 0, t0), ori(t0, t0, 0x9ABC), sd(t0, 0x40, s0), ld(t1, 0x40, s0),
  R(0x3E, v0, 0, t1, 4)], 0x01234567],
  ['the high half first in memory',
    [li(t0, 0x12345678), R(0x3C, t0, 0, t0), sd(t0, 0x40, s0), lw(v0, 0x40, s0)],
  0x12345678],
  ['lwl and lwr', [li(t0, 0x11223344), sw(t0, 0x40, s0), li(t0, 0x55667788), sw(t0, 0x44, s0),
    lwl(v0, 0x41, s0), lwr(v0, 0x44, s0)], 0x22334455],
  ['lb extends the sign', [li(t0, 0x00F00000), sw(t0, 0x40, s0), lb(v0, 0x41, s0)], -16],
  ['lbu does not', [li(t0, 0x00F00000), sw(t0, 0x40, s0), lbu(v0, 0x41, s0)], 240],
  ['a likely branch not taken skips its slot',
  [addiu(v0, 0, 1), addiu(t0, 0, 1), I(20, t0, 0, 1), addiu(v0, 0, 2), nop], 1],
  ['a branch not taken runs its slot',
    [addiu(v0, 0, 1), addiu(t0, 0, 1), I(4, t0, 0, 1), addiu(v0, 0, 2), nop], 2],
  ['syscall and back', [addiu(k1, 0, 0), 12, andi(v0, k1, 0x7C)], 8 << 2],
  ['int to float, times', [addiu(t0, 0, 3), mtc1(t0, 2), fp(0x20, 2, 2, 0, 20), fp(2, 4, 2, 2),
    mfc1(v0, 4)],
  0x41100000],
  ['float division', [li(t0, 0x3F800000), mtc1(t0, 2), li(t0, 0x40400000), mtc1(t0, 4),
    fp(3, 6, 2, 4), mfc1(v0, 6)],
  0x3EAAAAAB],
  ['square root', [li(t0, 0x40000000), mtc1(t0, 2), fp(4, 4, 2), mfc1(v0, 4)], 0x3FB504F3],
  ['rounding to even', [li(t0, 0x40200000), mtc1(t0, 2), fp(0x24, 4, 2), mfc1(v0, 4)], 2],
  ['comparing floats', [li(t0, 0x3F800000), mtc1(t0, 2), li(t0, 0x40000000), mtc1(t0, 4),
    addiu(v0, 0, 1),
  fp(0x3C, 0, 2, 4), nop, (17 << 26 | 8 << 21 | 1 << 16 | 2) >>> 0, addiu(v0, 0, 5),
    addiu(v0, 0, 9)], 5],
  // 00400000 is mapped to 00200000 (4 KiB pages), written there, and read
  // back without the mapping.
  ['the TLB', [mtc0(0, 0), mtc0(0, 5), li(t0, 0x00400000), mtc0(t0, 10),
    li(t0, 0x200000 >> 6 | 0x17), mtc0(t0, 2),
    li(t0, 0x201000 >> 6 | 0x17), mtc0(t0, 3), nop, 0x42000002, nop, nop, li(t0, 0x00401234),
    li(t1, 0xCAFE1234), sw(t1, 0, t0), nop, li(t0, 0xA0201234), lw(v0, 0, t0)], 0xCAFE1234],
  ['cartridge memory', [li(t0, 0xB0001000), lw(v0, 0, t0)], 'first word'],
  // The RSP program below: adds two vectors and stops.
  ['the RSP adds vectors', ['RSP', li(t0, 0xA4000020), lw(v0, 0, t0)], 0x00110022],
  ['and holds sums at the limit', [li(t0, 0xA4000020), lw(v0, 4, t0)], 0x7FFF8000],
  ['a 4-kilobit EEPROM answers', ['EEPROM', li(t0, 0xA0310008), lw(v0, 0, t0)], 0x008000FF],
  ['and gives back what was written', [li(t0, 0xA0300200), lw(v0, 0, t0)], 0x01020304],
];
// lqv $v1,0($0); lqv $v2,16($0); vadd $v3,$v1,$v2; sqv $v3,32($0); break
const RSP = [0xC8012000, 0xC8022001, 0x4A0208D0, 0xE8032002, 0x0000000D];
const VECTORS = [0x00010002, 0x70008001, 0, 0, 0x00100020, 0x7000FFF0, 0, 0];
const poke = (addr, v) => [li(t0, addr), li(t1, v), sw(t1, 0, t0)];
const words = (addr, list) => list.map((v, i) => poke(addr + i * 4, v));
// Runs a 64-byte block through the controller port chip, from 80310000.
const joybus = (...block) =>
  [words(0xA0310000, block), poke(0xA4800000, 0x310000), poke(0xA4800010, 0x1FC007C0),
  siWait(), poke(0xA4800000, 0x310000), poke(0xA4800004, 0x1FC007C0), siWait()];
// Waits for the controller port chip; each wait needs a label of its own.
let made = 0;
const siWait = () => {
  const l = `si${made++}`;
  return [li(t0, 0xA4800018), label(l), lw(t1, 0, t0), andi(t1, t1, 3), bne(t1, 0, l), nop];
};
// Longer steps that a case names by a word.
const STEPS = {
  RSP: () => [words(0xA4001000, RSP), words(0xA4000000, VECTORS), poke(0xA4080000, 0),
    poke(0xA4040010, 5),
    li(t0, 0xA4040010), label('rsp'), lw(t1, 0, t0), andi(t1, t1, 1), beq(t1, 0, 'rsp'), nop],
  // Writes 8 bytes to block 3 of a 4-kilobit EEPROM, waits, and reads them.
  EEPROM: () => [joybus(0x00000000, 0x0A010503, 0x01020304, 0x05060708, 0xFFFE0000, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 1),
    li(t0, 2000000), label('ee'), addiu(t0, t0, -1), bne(t0, 0, 'ee'), nop,
    joybus(0x00000000, 0x02080403, 0xFFFFFFFF, 0xFFFFFFFF, 0xFE000000, 0, 0, 0, 0, 0, 0, 0, 0, 0,
      0, 1),
    li(t0, 0xA0310008), lw(t2, 0, t0), li(t0, 0xA0300200), sw(t2, 0, t0),
    joybus(0x00000000, 0xFF010300, 0xFFFFFFFF, 0xFE000000, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1)],
};

// The cartridge: its first 4 KiB loads the program to 80001000 and starts it.
export function buildRom() {
  made = 0;
  const TABLE = 0xA0300000, LIST = 0x320000;
  const setup = [
    li(s0, TABLE), li(s1, 0xA0300100),
    // Exceptions, at 80000180, go to `trap`. Status: the FPU on.
    words(0xA0000180, [I(15, 0, k0, 0x8000), ori(k0, k0, 0x1000 + 8), jr(k0), nop]),
    li(t0, 0x34000000), mtc0(t0, 12), nop,
  ];
  // At 80001008: a syscall leaves its cause in k1 and goes on after it.
  const trap = [mfc0(k1, 13), mfc0(k0, 14), addiu(k0, k0, 4), mtc0(k0, 14), nop, nop, 0x42000018,
    nop];
  const tests = cases.map(([, code], i) =>
    [code.map(x => typeof x === 'string' ? STEPS[x]() : x), li(s0, TABLE),
    sw(v0, i * 4, s0)]);
  const screen = [
    poke(0xA4400004, 0x100000), poke(0xA4400008, 320), poke(0xA440000C, 2),
    poke(0xA4400014, 0x03E52239), poke(0xA4400018, 0x20D), poke(0xA440001C, 0xC15),
    poke(0xA4400020, 0x0C150C15), poke(0xA4400024, 0x006C02EC), poke(0xA4400028, 0x002501FF),
      poke(0xA440002C, 0x000E0204), poke(0xA4400030, 0x200), poke(0xA4400034, 0x400),
    poke(0xA4400000, 0x3202),
    // A square wave: 16 samples up, 16 down.
    li(t0, 0xA0330000), li(t1, 0x18001800), addiu(t2, 0, 512), label('wave'), sw(t1, 0, t0),
    addiu(t0, t0, 4), addiu(t2, t2, -1), andi(t3, t2, 15), bne(t3, 0, 'same'), nop,
    li(t3, 0xE800E800 ^ 0x18001800), R(0x26, t1, t1, t3), label('same'), bne(t2, 0, 'wave'), nop,
    poke(0xA4500008, 1), poke(0xA4500010, 0x5F1), poke(0xA4500014, 15),
  ];
  const frame = [
    label('frame'),
    li(t0, 0xA4400010),                 // wait for the end of the picture
    label('low'), lw(t1, 0, t0), I(11, t1, t2, 0x1E0), beq(t2, 0, 'low'), nop,
    label('high'), lw(t1, 0, t0), I(11, t1, t2, 0x1E0), bne(t2, 0, 'high'), nop,
    // Count, and fill a page of memory with the count.
    lw(t0, 0, s1), addiu(t0, t0, 1), sw(t0, 0, s1), li(t1, 0x80340000), addiu(t2, 0, 64),
    label('page'), sw(t0, 0, t1), addiu(t1, t1, 4), addiu(t2, t2, -1), bne(t2, 0, 'page'), nop,
    joybus(0xFF010401, 0xFFFFFFFF, 0xFE000000, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1),
    li(t0, 0xA0310004), lw(t1, 0, t0), sw(t1, 4, s1),
    // The RDP: fill mode, the whole picture green, or blue with A held.
    words(0xA0000000 + LIST, [0x2D000000, 0x005003C0, 0x2F300000, 0, 0x3F10013F, 0x00100000]),
    li(t2, 0x07C107C1), li(t0, 0xA0310004), lw(t3, 0, t0), br(1, t3, 1, 'up'), nop,
    li(t2, 0x003F003F), label('up'),
    li(t0, 0xA0000018 + LIST), li(t1, 0x37000000), sw(t1, 0, t0), sw(t2, 4, t0),
    words(0xA0000020 + LIST, [0x364FC3BC, 0, 0x29000000, 0]),
    poke(0xA4100000, LIST), poke(0xA4100004, LIST + 0x30),
    // Keep the sound going.
    li(t0, 0xA450000C), lw(t1, 0, t0), br(1, t1, 0, 'full'), nop, poke(0xA4500000, 0x330000),
    poke(0xA4500004, 2048), label('full'),
    b('frame'), nop,
  ];
  const main = assemble([b('start'), nop, trap, label('start'), setup, tests, screen, frame]);
  const boot = assemble([
    li(t0, 0xA4600000), li(t1, 0x1000), sw(t1, 0, t0), li(t1, 0x10001000), sw(t1, 4, t0),
      li(t1, main.length * 4 + 7 & ~7), addiu(t1, t1, -1), sw(t1, 12, t0),
    label('busy'), lw(t1, 16, t0), andi(t1, t1, 3), bne(t1, 0, 'busy'), nop, li(t0, 0x80001000),
      jr(t0), nop]);
  const rom = new Uint8Array(0x8000), v = new DataView(rom.buffer);
  v.setUint32(0, 0x80371240); v.setUint32(4, 0xF); v.setUint32(8, 0x80001000);
  rom.set(new TextEncoder().encode('MULTI_EMU TEST      '), 0x20);
  // a code the core gives a 4-kilobit EEPROM
  rom.set(new TextEncoder().encode('NSME'), 0x3B);
  boot.forEach((w, i) => v.setUint32(0x40 + i * 4, w));
  main.forEach((w, i) => v.setUint32(0x1000 + i * 4, w));
  return rom;
}

// ---- the checks ----

async function check(path) {
  const rom = buildRom(), module = await WebAssembly.compile(readFileSync(path));
  const boot = async (bytes = rom) => {
    const { exports } = await WebAssembly.instantiate(module, {});
    exports._initialize?.();
    const c = new Core(exports);
    c.loadRom(bytes);
    return c;
  };
  const word = (core, addr) => [0, 1, 2,
    3].reduce((v, i) => (v << 8 | core.cheatMemory()
      .bytes()[core.cheatMemory().ram(addr + i)]) >>> 0, 0);
  const run = (core, n, buttons = 0, each) => { for (let i = 0; i < n; i++) {
    core.setInput(0, buttons);
    core.runFrame();
    each?.();
  } };
  const pixel = core => {
    const v = core.video();
    return [...v.data.subarray(v.pitch * (v.height >> 1) + 320 * 4).subarray(0, 3)];
  };

  const core = await boot();
  core.setAccessory(0, 2);
  run(core, 30);
  const first = new DataView(rom.buffer).getUint32(0x1000);
  let bad = 0;
  cases.forEach(([name, , want], i) => {
    const got = word(core, 0x80300000 + i * 4),
      expected = (want === 'first word' ? first : want) >>> 0;
    if (got !== expected) {
      bad++;
      console.log(`FAIL ${name}: ${got.toString(16)}, not ${expected.toString(16)}`);
    }
  });
  assert.equal(bad, 0, 'the cases above');
  assert.deepEqual([...core.saveRam().subarray(24, 32)], [1, 2, 3, 4, 5, 6, 7, 8],
    'the EEPROM\'s bytes are in the save');

  // The same game in the other two byte orders runs the same.
  const order = n => rom.map((_, i) => rom[i ^ n]);
  for (const n of [1, 3]) {
    const other = await boot(order(n));
    run(other, 30);
    assert.ok(Buffer.from(other.video().data).equals(Buffer.from(core.video().data)),
      `byte order ${n}`);
    assert.equal(word(other, 0x80300000), word(core, 0x80300000));
  }

  // Frames, the controller and the picture.
  const count = () => word(core, 0x80300100), before = count();
  run(core, 60);
  assert.ok(Math.abs(count() - before - 60) <= 1, `one count a frame: ${count() - before}`);
  const [r, g, bl] = pixel(core);
  { // The video chip blanks the first 8 and last 7 dots of a line.
    const v = core.video(), at = v.pitch * (v.height >> 1), lit = [];
    for (let x = 0; x < v.width; x++)
      if (v.data[at + x * 4] | v.data[at + x * 4 + 1] | v.data[at + x * 4 + 2])
      lit.push(x);
    assert.deepEqual([lit[0], lit.at(-1)], [8, v.width - 8], 'the picture\'s blanked edges');
  }
  assert.ok(g > 200 && r < 60 && bl < 60, `a green picture: ${[r, g, bl]}`);
  const loud = Math.max(...core.audio());
  assert.ok(loud > 4000 && loud < 8000, `the square wave is heard: ${loud}`);
  core.setStick(0, 80, -70);
  run(core, 4, 0x10 | 0x40 | 1 << 12);                          // A, Z and C up
  assert.equal(word(core, 0x80300104), 0xA00850BA, 'buttons and stick');
  assert.ok(pixel(core)[2] > 200, 'blue while A is held');
  core.setStick(0, 0, 0);
  run(core, 4);

  // The paks: a Rumble Pak is announced, and nothing shakes unasked.
  assert.equal(core.extras().rumble, false);
  core.setAccessory(0, 3);
  run(core, 2);
  assert.ok(core.extras().rumble && core.rumble() === 0, 'a Rumble Pak');
  core.setAccessory(0, 2);

  // A state brings back the machine; the game goes on the same.
  const state = core.saveState();
  run(core, 40, 0x10);
  const later = Buffer.from(core.saveState());
  core.loadState(state);
  run(core, 40, 0x10);
  assert.ok(later.equals(Buffer.from(core.saveState())),
    'the same 40 frames after loading a state');

  // Reset leaves memory; a power cycle clears it. Both keep the save.
  const marker = 0x80700000, mem = core.cheatMemory();
  for (const hard of [false, true]) {
    mem.bytes()[mem.ram(marker)] = 0x77;
    core.reset(hard);
    assert.equal(mem.bytes()[mem.ram(marker)], hard ? 0 : 0x77,
      `memory after a ${hard ? 'power cycle' : 'reset'}`);
    assert.equal(word(core, 0x8000030C), hard ? 0 : 1, 'the game is told which it was');
    assert.equal(core.saveRam()[24], 1, 'the save is kept');
    run(core, 30);
    assert.equal(word(core, 0x80300000), cases[0][2] >>> 0, 'and it starts again');
  }

  // At 200% the processor does about twice as much between two pictures, from
  // 3 seconds after power-on.
  const loops = async percent => {
    const c = await boot(spin(rom));
    c.setOverclock(percent);
    run(c, 240);
    const a = word(c, 0x80300100);
    run(c, 20);
    return word(c, 0x80300100) - a;
  };
  const ratio = await loops(200) / await loops(100);
  assert.ok(ratio > 1.9 && ratio < 2.1, `overclock: ${ratio}`);
  console.log(`PASS  Nintendo 64: ${cases.length} hardware cases, byte orders, controller, ` +
    `picture, sound, paks, states, resets, overclock`);
}

// The cartridge with its frame loop replaced by one that only counts.
function spin(rom) {
  const out = rom.slice(), v = new DataView(out.buffer);
  assemble([li(t0, 0xA0300100), li(t1, 0xA4400000), li(t2, 0x3202), sw(t2, 0, t1), li(t2, 0x20D),
    sw(t2, 0x18, t1), li(t2, 0xC15), sw(t2, 0x1C, t1), li(t2, 0x140), sw(t2, 8, t1),
    li(t1, 0), label('again'), addiu(t1, t1, 1), sw(t1, 0, t0), b('again'), nop])
      .forEach((w, i) => v.setUint32(0x1000 + i * 4, w));
  return out;
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  if (process.argv[2] === '--rom') writeFileSync(process.argv[3], buildRom());
  else await check(process.argv[2] || new URL('../player/cores/n64.wasm', import.meta.url)
    .pathname);
}
