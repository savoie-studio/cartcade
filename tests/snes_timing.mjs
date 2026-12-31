// snes_timing.mjs — checks some of the SNES core's timing with a small
// cartridge built here, so no game or test ROM is needed.
//
//   - The multiply/divide unit works one bit per CPU cycle: results read too
//     early show the unfinished work.
//   - DMA takes 8 master cycles a byte.
//   - HDMA stops the CPU for about 18 cycles a line, plus 8 for each channel
//     and 8 for each byte.
//   - The sound CPU reads the ports to the main CPU half a cycle before its
//     instruction ends: two loops that echo bytes to each other never miss one.
//   - Interrupts are looked for before an instruction's last cycle, so one
//     more instruction runs after CLI, and a loop that waits for V-Blank's
//     flag sees it now and then although the NMI handler clears it.
//   - The DMA registers start as all ones.
//
// Usage: node tests/snes_timing.mjs [core.wasm]
import { setFlagsFromString } from 'node:v8';
setFlagsFromString('--no-concurrent-sparkplug');
import { readFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';

const module = new WebAssembly.Module(readFileSync(process.argv[2] ||
  fileURLToPath(new URL('../player/cores/snes.wasm', import.meta.url))));
let failures = 0;
const check = (ok, what, saw) => {
  console.log(`${ok ? 'ok  ' : 'FAIL'} ${what}${ok ? '' : ': ' + saw}`);
  if (!ok) failures++;
};

// Pieces of 65C816 code. `keep` puts A in battery RAM, where the checks read
// it.
const lda = v => [0xA9, v], sta = a => [0x8D, a & 0xFF, a >> 8],
  get = a => [0xAD, a & 0xFF, a >> 8];
const keep = n => [0x8F, n & 0xFF, n >> 8, 0x70];                 // sta $70:n, battery RAM
const poke = (a, v) => [...lda(v), ...sta(a)];
const nops = n => Array(n).fill(0xEA);

/** Runs 65C816 code (native mode, 8-bit registers) and returns battery RAM. */
function run(code, { frames = 6, data = [], vector } = {}) {
  const rom = new Uint8Array(0x8000);
  rom.set([0x78, 0x18, 0xFB, 0xC2, 0x30, 0xA2, 0xFF, 0x1F, 0x9A, 0xE2, 0x30, ...poke(0x2100, 0x8F),
    ...code, 0x80, 0xFE]);
  rom.set(data, 0x7000);                                          // at $00:F000
  rom.set([...'MULTI_EMU TIMING TEST'].map(c => c.charCodeAt(0)), 0x7FC0);
  rom.set([0x20, 0x02, 0x05, 0x01, 0x01], 0x7FD5);
  rom.set([0x00, 0x80], 0x7FFC);
  if (vector) rom.set([0x00, 0xF0], vector - 0x8000);             // the handler is the data
  const sum = rom.reduce((a, b) => a + b, 0x1FE);
  rom.set([~sum & 0xFF, ~sum >> 8 & 0xFF, sum & 0xFF, sum >> 8 & 0xFF], 0x7FDC);
  const e = new WebAssembly.Instance(module, {}).exports;
  e._initialize?.();
  new Uint8Array(e.memory.buffer, e.emu_rom_buffer(rom.length), rom.length).set(rom);
  if (e.emu_load_rom(rom.length) !== 0) throw new Error('the core refused a test cartridge');
  for (let i = 0; i < frames; i++) e.emu_run_frame();
  return new Uint8Array(e.memory.buffer, e.emu_save_ram(), 2048).slice();
}

// Multiply and divide: the store's own cycle, the NOPs (2 each) and the
// load's three fetches pass before the result is read.
for (const [a, b] of [[0xFF, 0xFF], [0xB7, 0x5D]]) {
  for (let n = 0; n < 4; n++) {
    const s = run([...poke(0x4202, a), ...poke(0x4203, b), ...nops(n), 0xC2, 0x20, ...get(0x4216),
      ...keep(0)]);
    // REP: 3 cycles
    const steps = Math.min(8, 1 + 2 * n + 3 + 3), after = k => b * (a & (1 << k) - 1);
    // the high byte is read a cycle later
    const want = after(steps) & 0xFF | after(steps + 1) & 0xFF00;
    check((s[0] | s[1] << 8) === want, `${a} x ${b} read after ${steps} cycles is ${want}`,
      s[0] | s[1] << 8);
  }
}
for (const [a, b] of [[50000, 7], [12345, 0]]) {
  for (const n of [2, 4, 5]) {
    const s = run([...poke(0x4204, a & 0xFF), ...poke(0x4205, a >> 8), ...poke(0x4206, b),
      ...nops(n), 0xC2, 0x20, ...get(0x4216), ...keep(0), ...get(0x4214), ...keep(2)]);
    const steps = Math.min(16, 1 + 2 * n + 3 + 3),
      after = k => b ? a % (b * 2 ** (16 - Math.min(16, k))) : a;
    const left = after(steps) & 0xFF | after(steps + 1) & 0xFF00;
    check((s[0] | s[1] << 8) === left, `${a} / ${b} after ${steps} cycles leaves ${left}`,
      s[0] | s[1] << 8);
    if (n === 5)
      check((s[2] | s[3] << 8) === (b ? a / b | 0 : 0xFFFF), `${a} / ${b} is right in the end`,
      s[2] | s[3] << 8);
  }
}

// DMA: the beam's dot before and after one of n bytes (to $2104, screen off).
const dot = n => [...get(0x2137), ...get(0x213F), ...get(0x213C), ...keep(n), ...get(0x213C), 0x29,
  0x01, ...keep(n + 1)];
// How many dots a DMA of n bytes takes, with the code around it.
const dma = n => {
  const s = run([
    // a new line
    0xAD, 0x12, 0x42, 0x29, 0x40, 0xF0, 0xF9, 0xAD, 0x12, 0x42, 0x29, 0x40, 0xD0, 0xF9,
    ...poke(0x4300, 0x00), ...poke(0x4301, 0x04), ...poke(0x4302, 0x00), ...poke(0x4303, 0xF0),
    ...poke(0x4304, 0x00),
    ...poke(0x4305, n), ...poke(0x4306, 0), ...dot(0), ...poke(0x420B, 1), ...dot(2)]);
  return (s[2] | s[3] << 8) - (s[0] | s[1] << 8);
};
const [d1, d2] = [dma(1), dma(33)];
check(Math.abs(d2 - d1 - 64) <= 2, '32 more bytes of DMA take 64 dots (256 master cycles)',
  d2 - d1);

// HDMA: how many turns of a counting loop fit between two V-Blanks.
const VBL = [0xAD, 0x12, 0x42, 0x30, 0xFB, 0xAD, 0x12, 0x42, 0x10, 0xFB];
const turns = channels => {
  const set = [];
  for (let c = 0; c < channels; c++)
    for (const [r, v] of [[0, 0], [1, 4], [2, 0], [3, 0xF0], [4, 0]])
    set.push(...poke(0x4300 + c * 16 + r, v));
  const s = run([...set, ...VBL, ...poke(0x420C, (1 << channels) - 1), ...VBL,
    // rep #$10; ldx #0; leave V-Blank
    0xC2, 0x10, 0xA2, 0x00, 0x00, 0xAD, 0x12, 0x42, 0x30, 0xFB,
    0xE8, 0xAD, 0x12, 0x42, 0x10, 0xFA, 0x8A, ...keep(0), 0xEB, 0x8A,    // inx; lda $4212; bpl; txa
    0xC2, 0x20, 0x8A, ...keep(2)],
      { frames: 10, data: [0xFF, ...Array(127).fill(0), 0xFF, ...Array(127).fill(0), 0] });
  return s[2] | s[3] << 8;
};
// master cycles a turn: INX, LDA, BPL
const TURN = 14 + 30 + 22, [none, one, three] = [turns(0), turns(1), turns(3)];
const cost = n => (none - n) * TURN / 224;
check(Math.abs(cost(one) - 34) <= 3, 'one HDMA channel of 1 byte costs about 34 cycles a line',
  cost(one).toFixed(1));
check(Math.abs(cost(three) - 66) <= 3, 'three cost about 66', cost(three).toFixed(1));

// The ports to the sound CPU. Each side puts out a byte, waits until it sees
// the same from the other, and goes on to the next, as Rendering Ranger R2
// does. The sound CPU comes a little later each round, so that every moment
// of the main CPU's loop is met.
const BYTES = [0x53, 0x59, 0x4E, 0x43], ROUNDS = 600;
const smp = [0xCD, 0x00,                                  // mov x,#0
  0x3D, 0x7D, 0xFD, 0xFE, 0xFE,                          // inc x; mov a,x; mov y,a; dbnz y,-2
  ...BYTES.flatMap(b => [0xE8, b, 0xC4, 0xF7, 0x64, 0xF7, 0xD0, 0xFC])];   // out, then cmp and bne
smp.push(0x2F, 2 - (smp.length + 2) & 0xFF);              // bra to inc x
const wait = (a, v) => [...get(a), 0xC9, v, 0xD0, 0xF9];  // until port a reads v
const upload = [...wait(0x2140, 0xAA), ...wait(0x2141, 0xBB),
  ...poke(0x2142, 0), ...poke(0x2143, 2), ...poke(0x2141, 1), ...poke(0x2140, 0xCC),
  ...wait(0x2140, 0xCC),
  ...smp.flatMap((b, i) => [...poke(0x2141, b), ...poke(0x2140, i), ...wait(0x2140, i)]),
  ...poke(0x2142, 0), ...poke(0x2143, 2), ...poke(0x2141, 0), ...poke(0x2140, smp.length + 1),
  ...wait(0x2140, smp.length + 1)];
const round = [...BYTES.flatMap(b => [...poke(0x2143, b), 0xCD, 0x43, 0x21, 0xD0, 0xFB]), 0xE8,
  0xE0, ROUNDS & 0xFF, ROUNDS >> 8];                      // inx; cpx #ROUNDS
const echoed = run([...upload, 0xC2, 0x10, 0xA2, 0x00, 0x00, ...round,
  0xD0, -(round.length + 2) & 0xFF, ...poke(0x2143, 0), ...lda(1), ...keep(0)], { frames: 120 });
check(echoed[0] === 1, `the two CPUs echo ${4 * ROUNDS} bytes to each other`, 'they lost step');

// An IRQ waits while the I flag is set. CLI lets it in one instruction late,
// so the handler finds that X was counted up once. SEI right after CLI is
// that instruction, and the IRQ still comes.
const IRQ = { vector: 0xFFEE, data: [0x8A, ...keep(0), ...get(0x4211), 0x68, 0x09, 0x04, 0x48,
  0x40] };                                                // txa; keep; pla; ora #4; pha; rti
const late = after => run([...poke(0x4209, 100), ...poke(0x420A, 0), ...poke(0x4200, 0x20), ...VBL,
  0xA2, 0x00, 0x58, ...after, 0xE8, 0xE8, 0xE8], IRQ)[0];
check(late([]) === 1, 'an IRQ comes one instruction after CLI', late([]));
check(late([0x78]) === 0, 'and even when that is SEI', late([0x78]));

// Football Fury's wait: the NMI handler reads $4210 as well, which clears it.
// Run from fast ROM, this loop only ever sees the flag through that late NMI.
const NMI = { vector: 0xFFEA, data: [0x48, 0xEA, ...get(0x4210), 0x68, 0x40], frames: 90 };
const FAST = [...poke(0x420D, 1), 0x5C];                  // jml to the same code in bank $80
const next = 0x8000 + 16 + FAST.length + 3;               // 16 bytes of run()'s come first
const seen = run([...FAST, next & 0xFF, next >> 8, 0x80, ...poke(0x4200, 0x80),
  0xEA, ...get(0x4210), 0x10, 0xFA, ...lda(1), ...keep(0)], NMI);
check(seen[0] === 1, 'a loop on $4210 gets on although the NMI handler clears it', 'never');

const first = run([...get(0x4301), ...keep(0), ...get(0x4374), ...keep(1), ...get(0x4365),
  ...keep(2)]);
check(first[0] === 0xFF && first[1] === 0xFF && first[2] === 0xFF,
  'the DMA registers start as all ones', first.slice(0, 3));

console.log(failures ? `${failures} check(s) failed` : 'All SNES timing checks passed');
process.exit(failures ? 1 : 0);
