// nes_timing.mjs — checks the NES core's timing with small programs of our own.
//
// Usage: node tests/nes_timing.mjs [nes.wasm]
//
// Each check is a cartridge built here that does one thing a chosen number of
// CPU cycles after another and leaves what it saw in RAM. The expected values
// are the console's documented behavior (nesdev.org), so no test ROM is needed.
import { setFlagsFromString } from 'node:v8';
setFlagsFromString('--no-concurrent-sparkplug');
import { readFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { Asm } from './nes_synthetic_roms.mjs';
import { nesRegion } from '../player/js/systems.js';

const path = process.argv[2] || fileURLToPath(new URL('../player/cores/nes.wasm', import.meta.url));
const module = new WebAssembly.Module(readFileSync(path));
let failures = 0;
const check = (ok, what, saw) => {
  console.log(`${ok ? 'ok  ' : 'FAIL'} ${what}${ok ? '' : ': ' + saw}`);
  if (!ok) failures++;
};

/** Runs a program and returns the console's 2 KiB of RAM. */
function run(build, { frames = 12, mapper = 0, nmi, irq, region = 0, sound, picture, nes2,
  blank } = {}) {
  const a = new Asm(0xE000);
  a.label('reset').sei().cld().ldxI(0xFF).txs().ldaI(0).sta(0x2000).sta(0x2001).sta(0x4015)
    .sta(0x4010)
    .poke(0x4017, 0x40).ldaI(0);
  for (const z of [0x10, 0x11, 0x12, 0x13, 0x20, 0x21, 0xF0, 0xF1]) a.staZ(z);
  build(a);
  a.label('done').jmp('done');
  a.label('nmi');
  if (nmi) nmi(a);
  else a.incZ(0xF0);
  a.rti();
  a.label('irq');
  if (irq) irq(a);
  else a.incZ(0xF1).bit(0x4015);
  a.rti();
  const code = a.resolve(), prg = new Uint8Array(0x8000);
  prg.set(code, 0x6000);
  for (const [at, name] of [[0x7FFA, 'nmi'], [0x7FFC, 'reset'], [0x7FFE, 'irq']]) {
    prg[at] = a.labels[name] & 0xFF;
    prg[at + 1] = a.labels[name] >> 8;
  }
  const rom = new Uint8Array(16 + 0x8000 + 0x2000);
  rom.set([0x4E, 0x45, 0x53, 0x1A, 2, 1, (mapper & 15) << 4, mapper & 0xF0]);
  if (nes2) {
    rom[6] |= 2;
    rom[7] |= 8;
    rom[8] = nes2.submapper << 4;
    rom[10] = nes2.prgRam;
  }
  rom.set(prg, 16); rom.fill(0xFF, 16 + 0x8000);          // every tile solid
  if (blank !== undefined)                                   // but for this 1 KiB of them
    rom.fill(0, 16 + 0x8000 + blank * 1024, 16 + 0x8000 + (blank + 1) * 1024);
  const e = new WebAssembly.Instance(module, {}).exports;
  e._initialize?.();
  new Uint8Array(e.memory.buffer, e.emu_rom_buffer(rom.length), rom.length).set(rom);
  e.emu_set_region?.(region);
  if (e.emu_load_rom(rom.length) !== 0) throw new Error('the core refused a test cartridge');
  for (let i = 0; i < frames; i++) {
    e.emu_run_frame();
    if (sound)
      new Int16Array(e.memory.buffer, e.emu_audio_buffer(), e.emu_audio_frames() * 2)
        .forEach((v, k) => {
      if (!(k & 1)) sound.push(v);
    });
  }
  if (picture)
    for (const v of new Uint8Array(e.memory.buffer, e.emu_video_buffer(), 256 * 240 * 4))
      picture.push(v);
  for (let i = 0; i < e.emu_ram_count(); i++)
    if (e.emu_ram_address(i) === 0)
      return new Uint8Array(e.memory.buffer, e.emu_ram_find ? e.emu_ram_find(0) : 0, 0x800).slice();
  throw new Error('no RAM block at 0');
}

/** Waits exactly n CPU cycles (n >= 2, not 3 less than a loop's worth). Uses X and Y. */
let labels = 0;
function wait(a, n) {
  // Outer loop: 256 inner rounds of 5 cycles, less 1, plus 5 = 1284 a round.
  const big = Math.floor((n - 20) / 1284);
  if (big > 0) {
    const l = 'w' + labels++;
    a.ldyI(big).ldxI(0).label(l).dex().bne(l).dey().bne(l);  // 4 + big * 1284 - 1
    n -= 3 + big * 1284;
  }
  while (n >= 16) {
    const c = Math.min(255, Math.floor((n - 3) / 5)), l = 'w' + labels++;
    a.ldxI(c).label(l).dex().bne(l);                         // 2 + c * 5 - 1
    n -= 1 + c * 5;
  }
  if (n === 1 || n < 0) throw new Error('cannot wait ' + n);
  if (n & 1) { a.b(0x24, 0xFE); n -= 3; }                    // BIT zero page: 3
  for (; n > 0; n -= 2) a.b(0xEA);
}

// ---- the V-Blank flag ----
// A frame with the picture off is 29,780 2/3 cycles, so a whole number of
// frames plus one more cycle each lands one dot later every time: the read
// steps past the moment the flag is set a dot at a time.
{
  const look = (frames, cycles) => {
    const ram = run(a => {
      a.bit(0x2002).label('v').bit(0x2002).bpl('v').label('v2').bit(0x2002).bpl('v2');
      wait(a, 29781 * frames - 60 + cycles);
      a.ldaI(0x80).sta(0x2000);                              // NMI on, just before
      a.lda(0x2002).staZ(0x10).lda(0x2002).staZ(0x11).ldaI(0).sta(0x2000);
    }, { frames: 26 });
    return (ram[0x10] & 0x80 ? 'V' : '-') + (ram[0x11] & 0x80 ? 'v' : '-') +
      (ram[0xF0] ? 'N' : '-');
  };
  let c = 0;
  while (c < 100 && look(1, c)[0] !== 'V') c++;              // the cycle, then the dot
  const seen = [];
  for (let dot = 0; dot < 9; dot++) seen.push(look(2 + dot, c - 2));
  const s = seen.join(' ');
  // A dot before it is set: never seen, and no NMI. On that dot and the next:
  // seen, but no NMI. Later: both.
  check(/(-vN|--N) --- V-- V-- V-N/.test(s), 'reading $2002 around the start of V-Blank', s);
}

// ---- the sound frame counter ----
/** Cycles after the $4017 write at which reading $4015 first shows bit. */
function firstRead(mode, setup, bit, from, to, gone) {
  for (let n = from; n <= to; n++) {
    const ram = run(a => {
      setup(a);
      a.poke(0x4017, mode);
      wait(a, n - 4);                                        // LDA reads on its 4th cycle
      a.lda(0x4015).staZ(0x10);
    }, { frames: 8 });
    if (!!(ram[0x10] & bit) !== !!gone) return n;
  }
  return -1;
}
{
  const n = firstRead(0x00, a => a.bit(0x4015), 0x40, 29820, 29840);
  check(n === 29831 || n === 29832, 'the frame interrupt flag comes 29,831 cycles after $4017', n);
  // A length counter of 2 with no halt runs out at the second half-frame clock.
  const len = a => a.poke(0x4015, 1).poke(0x4000, 0x10).poke(0x4003, 0x18);
  const l0 = firstRead(0x00, len, 1, 29820, 29840, true), l1 = firstRead(0x80, a => {
    len(a);
  }, 1, 14905, 14925, true);
  check(l0 === 29832 || l0 === 29833, 'the second length clock of 4-step mode', l0);
  check(l1 === 14916 || l1 === 14917, 'the second length clock of 5-step mode', l1);

  // Writes at the same moment as the length clock (at `at`): halting takes
  // effect after the clock, and a reload is lost if the counter wasn't 0.
  const at = l1 - 1;
  const race = (reg, before, v, when, len0) => run(a => {
    a.poke(0x4015, 1).poke(0x4000, before).poke(0x4003, len0);
    a.poke(0x4017, 0x80);
    wait(a, when - 6); a.ldaI(v).sta(reg);                   // STA writes on its 4th cycle
    wait(a, 40000); a.ldaI(0); a.lda(0x4015).staZ(0x10);
  }, { frames: 14 })[0x10] & 1;
  // Length 2: one clock at the $4017 write, the other at `at`.
  const halts = [], frees = [];
  for (let d = -2; d <= 2; d++) {
    halts.push(race(0x4000, 0x10, 0x30, at + d, 0x18));
    frees.push(race(0x4003, 0x10, 0x08, at + d, 0x18));
  }
  check(halts.join('') === '11000', 'halting a length counter as it is clocked is too late',
    halts.join(''));
  check(/^110[01]1$|^11011$/.test(frees.join('')), 'reloading a length counter as it is clocked ' +
    'is lost',
    frees.join(''));
}

// ---- interrupts and the CPU ----
{
  const ram = run(a => {
    // CLI lets one more instruction run before a waiting interrupt; SEI
    // is too late to stop one.
    a.poke(0x4017, 0); wait(a, 30000);
    a.ldxI(0).cli().inx().inx().b(0x86, 0x10).sei();
    wait(a, 30000);
    a.ldxI(0).cli().sei().inx().inx().b(0x86, 0x11);
  }, { irq: a => a.b(0x86, 0x20).bit(0x4015).b(0xE6, 0xF1).ldaZ(0xF1).b(0xC9, 1).bne('second')
    .b(0xA5, 0x20, 0x85, 0x21).label('second') });
  check(ram[0x21] === 1 && ram[0x20] === 0 && ram[0xF1] === 2,
    'CLI and SEI act an instruction late',
    [ram[0x21], ram[0x20], ram[0xF1]]);
}

// ---- addresses with nothing there ----
{
  const ram = run(a => {
    a.lda(0x5555).staZ(0x10).lda(0x4000).staZ(0x11);
    a.poke(0x4015, 0).lda(0x4015).staZ(0x12);
    a.ldxI(0).ldaX(0x4018).staZ(0x13);
  });
  check(ram[0x10] === 0x55 && ram[0x11] === 0x40 && ram[0x13] === 0x40,
    'reads with nothing there return the last byte on the bus', [...ram.slice(0x10, 0x14)]);
}

// ---- sprite memory while the picture is drawn ----
{
  const at = (cycles, body) => run(a => {
    for (let i = 0; i < 256; i++)
      if (i === 0) a.ldxI(0).ldaI(0x20).label('f').staX(0x200).inx().bne('f');
    a.poke(0x2003, 0).poke(0x4014, 2);
    a.bit(0x2002).label('v').bit(0x2002).bpl('v').label('v2').bit(0x2002).bpl('v2');
    a.poke(0x2001, 0x18);
    wait(a, 2273 + 114 * 20 + cycles);                       // some way along line 20 or so
    body(a);
  }, { frames: 8 });
  const reads = [];
  for (let c = 0; c < 114; c += 3) reads.push(at(c, a => a.lda(0x2004).staZ(0x10))[0x10]);
  const s = reads.map(v => v === 0xFF ? 'F' : v === 0x20 ? '2' : '?').join('');
  check(/F{5,}2{5,}/.test(s) || /2{5,}F{5,}/.test(s), '$2004 shows the sprite search while a ' +
    'line is drawn', s);
  // The address register is cleared as each line's sprites are fetched.
  const ram = run(a => {
    a.ldxI(0).label('f').txa().staX(0x200).inx().bne('f');
    a.poke(0x2003, 0).poke(0x4014, 2);
    a.bit(0x2002).label('v').bit(0x2002).bpl('v').label('v2').bit(0x2002).bpl('v2');
    a.poke(0x2003, 0x41).poke(0x2001, 0x18);
    wait(a, 2273 + 114 * 20); a.poke(0x2001, 0);
    a.lda(0x2004).staZ(0x10);
  }, { frames: 8 });
  check(ram[0x10] === 0, 'drawing clears the sprite address', ram[0x10]);
}

// ---- cartridge interrupts that count cycles ----
{
  // FME-7 (mapper 69): the counter goes down every cycle and interrupts as it
  // passes 0. A run of INX says how many instructions got in first.
  const seen = [];
  for (let n = 40; n < 46; n++) {
    const ram = run(a => {
      const reg = (r, v) => a.poke(0x8000, r).poke(0xA000, v);
      reg(13, 0);
      reg(14, n);
      reg(15, 0);
      a.cli().ldxI(0);
      reg(13, 0x81);
      for (let i = 0; i < 40; i++) a.inx();
    }, { mapper: 69, irq: a => a.b(0x86, 0x10).ldaI(13).sta(0x8000).ldaI(0).sta(0xA000)
      .b(0xE6, 0xF1) });
    seen.push(ram[0xF1] === 1 ? ram[0x10] : -1);
  }
  // Counting starts the cycle after the write; INX number k ends 2k cycles
  // after it and looks for interrupts one cycle before that.
  check(seen.join() === '21,22,22,23,23,24', 'cycle-counting cartridge interrupts arrive on ' +
    'their cycle', seen);
}

// ---- the European console ----
// 312 lines of 341 dots at 3.2 dots a cycle: 33,247.5 cycles a frame.
{
  // Counts turns of an 8-cycle loop between two NMIs.
  const turns = region => {
    const ram = run(a => {
      a.bit(0x2002).label('e').bit(0x2002).bpl('e').label('e2').bit(0x2002).bpl('e2')
        .poke(0x2000, 0x80);
      a.label('go').incZ(0x20).bne('go').incZ(0x21).jmp('go');
    }, { frames: 20, region, nmi: a => a.pha().ldaZ(0x20).staZ(0x12).ldaZ(0x21).staZ(0x13).ldaI(0)
      .staZ(0x20)
      .staZ(0x21).pla() });
    return (ram[0x12] | ram[0x13] << 8) * 8;
  };
  const [us, eu] = [turns(1), turns(2)];
  check(Math.abs(us - 29781) < 160 && Math.abs(eu - 33248) < 180,
    'a European frame has 33,248 CPU cycles, others 29,781', [us, eu]);

  const speed = (header, region) => {
    const rom = new Uint8Array(16 + 0x8000 + 0x2000);
    rom.set([0x4E, 0x45, 0x53, 0x1A, 2, 1, 0, 8, 0, 0, 0, 0, header]);
    rom.set([0x4C, 0x00, 0x80], 16); rom.set([0, 0x80, 0, 0x80, 0, 0x80], 16 + 0x7FFA);
    const e = new WebAssembly.Instance(module, {}).exports;
    e._initialize?.();
    new Uint8Array(e.memory.buffer, e.emu_rom_buffer(rom.length), rom.length).set(rom);
    e.emu_set_region(region);
    e.emu_load_rom(rom.length);
    const fps = () => {
      const v = new DataView(e.memory.buffer, e.emu_info());
      return Math.round(v.getUint32(32, true) / v.getUint32(36, true) * 100) / 100;
    };
    let n = 0;
    for (let i = 0; i < 400; i++) { e.emu_run_frame(); n += e.emu_audio_frames(); }
    const first = fps();
    e.emu_set_region(first < 55 ? 1 : 2); e.emu_reset(1);
    return [first, Math.round(44100 / (n / 400) * 10) / 10, fps()].join();
  };
  const saw = [speed(0, 0), speed(1, 0), speed(2, 0), speed(1, 1), speed(0, 2)];
  check(saw.join(' ') === '60.1,60.1,50.01 50.01,50,60.1 60.1,60.1,50.01 60.1,60.1,50.01 ' +
    '50.01,50,60.1',
    'the header or the setting picks the console, and a power cycle changes it', saw);
}
{
  const old = new Uint8Array(16), newer = old.slice(); newer[7] = 8;
  const by = (name, bytes = old, choice = 0) => nesRegion(bytes, name, choice);
  const saw = [by('Kick Off (Europe).nes'), by('Asterix (Europe) (En,Fr,De,Es,It).nes'),
    by('Game (E) [!].nes'), by('Game (PAL).nes'),
    by('Gumshoe (USA, Europe).nes'), by('Ice Climber (USA, Europe, Asia) (En).nes'),
    by('Game (U) [!].nes'), by('Europe.nes'), by('Game (Japan).nes'),
    by('Game (Europe).nes', newer), by('Game (Europe).nes', old, 1),
      by('Game (USA).nes', newer, 2)];
  check(saw.join('') === '222200000012', "an older file's name tells a European game", saw);
}

{
  // A 5,085 Hz square wave. Its 7th and 9th harmonics are too high for the
  // sound's 44,100 samples a second; without a filter they come out as false
  // tones at 8,507 and 1,663 Hz.
  const sound = [];
  run(a => a.poke(0x4015, 1).poke(0x4000, 0xBF).poke(0x4001, 8).poke(0x4002, 21).poke(0x4003, 8),
    { frames: 40, sound });
  const s = sound.slice(-16384), f = 1789772 / 16 / 22;
  const level = hz => {
    let re = 0, im = 0;
    s.forEach((v, i) => {
      const w = 0.5 - 0.5 * Math.cos(2 * Math.PI * i / s.length), p = 2 * Math.PI * hz * i / 44100;
      re += v * w * Math.cos(p);
      im += v * w * Math.sin(p);
    });
    return Math.hypot(re, im);
  };
  const below = [7, 9].map(n =>
    Math.round(20 * Math.log10(level(Math.abs(44100 - n * f)) / level(f))));
  check(level(f) > 1e6 && below.every(db => db < -50), 'high notes have no false tones (over 50 ' +
    'dB below the note)',
    below);
}

{
  // A game's backdrop, color by color, through the console's own registers.
  const shown = (color, tint = 0, region = 0) => {
    const picture = [], at = (100 * 256 + 100) * 4;
    run(a => a.lda(0x2002).poke(0x2006, 0x3F).poke(0x2006, 0).poke(0x2007, color).poke(0x2006, 0)
      .poke(0x2006, 0)
      .poke(0x2001, tint), { region, picture });
    return picture.slice(at, at + 3);
  };
  const [r, g, b] = [0x16, 0x1A, 0x12].map(c => shown(c));
  check(r[0] > r[1] && r[0] > r[2] && g[1] > g[0] && g[1] > g[2] && b[2] > b[0] && b[2] > b[1],
    'hues 6, 10 and 2 are red, green and blue', [r, g, b]);
  const grays = [0x00, 0x10, 0x20, 0x2D, 0x3D].map(c => shown(c));
  check(grays.every(c => c[0] === c[1] && c[1] === c[2]), 'grays have no color', grays);
  const tints = [0, 2].map(region => [0x20, 0x40, 0x80].map(t => {
    const c = shown(0x10, t, region);
    return c.indexOf(Math.max(...c));
  }).join(''));
  check(tints[0] === '012' && tints[1] === '102',
    'the tint bits are red, green, blue, and green, red, blue on a European console', tints);
}

{
  // A game that hides the left 8 dots and turns the picture off for a few
  // lines, as above a status bar: the strip stays black, even below a black
  // line, and wherever along the line it is turned off or on.
  const lit = new Set(); let off = 0;
  for (let c = 0; c < 114; c += 7) {
    const picture = [];
    run(a => {
      a.lda(0x2002).poke(0x2006, 0x3F).poke(0x2006, 0).poke(0x2007, 0x21).poke(0x2007, 0x0F)
        .poke(0x2007, 0x0F)
        .poke(0x2007, 0x0F);
      a.poke(0x2006, 0).poke(0x2006, 0).bit(0x2002).label('w').bit(0x2002).bpl('w')
        .poke(0x2000, 0x80);
    }, { frames: 12, picture, nmi: a => {
      a.poke(0x2006, 0).poke(0x2006, 0).poke(0x2001, 0x18);
      wait(a, 2273 + 114 * 100 + c);
      a.poke(0x2001, 0);
      wait(a, 114 * 3 + 2 * c);
      a.poke(0x2001, 0x18);
    } });
    for (let y = 1; y < 240; y++) for (let x = 0; x < 256; x++) {
      const j = (y * 256 + x) * 4;
      if (picture[j] | picture[j + 1] | picture[j + 2]) if (x < 8) lit.add(`${x},${y}`); else off++;
    }
  }
  check(off > 10000 && !lit.size, 'a hidden left edge stays black where the picture is off for a ' +
    'moment',
    [off, ...[...lit].slice(0, 8)]);
}

{
  // The Sunsoft 5B, by its registers. The levels are those measured on the
  // chip (nesdev.org, "NSFe" and forum topic 17745).
  const play = (settings, frames = 30, mapper = 69) => {
    const sound = [];
    run(a => {
      for (const [r, v] of settings) if (r > 0xFF) a.poke(r, v);
      else a.poke(0xC000, r).poke(0xE000, v);
    }, { mapper, frames, sound });
    return sound.slice(-16384);
  };
  const level = (s, hz) => {
    let re = 0, im = 0;
    s.forEach((v, i) => {
      const w = 0.5 - 0.5 * Math.cos(2 * Math.PI * i / s.length), p = 2 * Math.PI * hz * i / 44100;
      re += v * w * Math.cos(p);
      im += v * w * Math.sin(p);
    });
    return Math.hypot(re, im) / s.length;
  };
  const db = (a, b) => 20 * Math.log10(a / b), near = (a, b, by) => Math.abs(a - b) < by;
  const hz = 1789773 / (32 * 127),
    tone = (v, more = []) => [[0, 127], [1, 0], [2, 127], [3, 0], [4, 127], [5, 0], [7, 0x38],
      ...more, [8, v]];
  const pulse = level(play([[0x4015, 1], [0x4001, 8], [0x4000, 0xBF], [0x4002, 253], [0x4003, 0]]),
    hz);
  const at = [9, 12, 14, 15].map(v => level(play(tone(v)), hz));
  check(near(db(at[1], pulse), -1.3, 0.1), 'a 5B tone has its pitch, and is 1.3 dB below a pulse ' +
    'at volume 12',
    db(at[1], pulse));
  check(near(db(at[1], at[0]), 9, 0.15) && near(db(at[2], at[1]), 6, 0.15),
    'its volumes are 3 dB apart', at);
  const three = level(play(tone(15, [[9, 15], [10, 15]])), hz);
  check(near(db(at[3], at[2]), 1.74, 0.25) && near(db(three, at[1]), 11.3, 0.5),
    'its amplifier holds back what is loud', [db(at[3], at[2]), db(three, at[1])]);
  const quiet = s => Math.max(...s) - Math.min(...s) < 4;
  check(quiet(play(tone(0))) && quiet(play([[0xC000, 0x18], [0xE000, 15]])),
    'volume 0 is silent, and so is a register it does not have', 'sound');
  const same = (a, b) => a.every((v, i) => v === b[i]);
  check(same(play([[0, 0], [7, 0x38], [8, 12]]), play([[0, 1], [7, 0x38], [8, 12]])),
    'a period of 0 is 1', 'different');
  // The envelope: a saw, a triangle at half its pitch, and how each shape ends.
  const saw = play([[7, 0x3F], [11, 8], [13, 8], [8, 16]]),
    wave = play([[7, 0x3F], [11, 8], [13, 14], [8, 16]]),
    rate = 1789773 / (512 * 8);
  check(level(saw, rate) > 20 * level(saw, rate / 2) && level(wave, rate / 2) > level(wave, rate) &&
    level(wave, rate * 1.5) > 20 * level(saw, rate * 1.5),
    'its envelope repeats every 512 clocks a step, or back and forth in twice that',
    [level(saw, rate), level(wave, rate / 2)]);
  const ends = Array.from({ length: 16 },
    (_, shape) => level(play(tone(16, [[11, 1], [13, shape]])), hz) > at[3] * 0.9 ? 1 : 0).join('');
  check([...ends].every((e, i) => [8, 10, 12, 14].includes(i) || +e === +(i === 11 || i === 13)),
    'each envelope shape ends silent or loud as it should', ends);
  // Noise: 17 bits, a new one every 32 clocks a step, so it hisses evenly below
  // that rate and has no pitch.
  const hiss = play([[6, 1], [7, 0x07], [8, 12]]), slow = play([[6, 31], [7, 0x07], [8, 12]]);
  const band = (s, from) => {
    let sum = 0;
    for (let i = 0; i < 40; i++) sum += level(s, from + i * 37) ** 2;
    return sum;
  };
  check(near(10 * Math.log10(band(hiss, 12000) / band(hiss, 1000)), 0, 3) &&
    band(slow, 1805 * 1 - 740) < band(slow, 200) / 2, 'its noise is white, and lower at longer ' +
    'periods',
    [band(hiss, 12000), band(hiss, 1000)]);
  check(quiet(play(tone(15), 30, 0)), 'a board without the chip stays silent', 'sound');
}

{
  // The VRC7's own sound: one note, by its registers.
  const note = (settings, frames = 40) => {
    const sound = [], nes2 = { submapper: 2, prgRam: 0x70 };
    run(a => {
      a.poke(0xE000, 0x80);
      for (const [r, v] of settings) {
        a.poke(0x9010, r);
        wait(a, 20);
        a.poke(0x9030, v);
        wait(a, 60);
      }
    }, { mapper: 85, nes2, frames, sound });
    return sound.slice(-16384);
  };
  const level = (s, hz) => {
    let re = 0, im = 0;
    s.forEach((v, i) => {
      const w = 0.5 - 0.5 * Math.cos(2 * Math.PI * i / s.length), p = 2 * Math.PI * hz * i / 44100;
      re += v * w * Math.cos(p);
      im += v * w * Math.sin(p);
    });
    return Math.hypot(re, im) / s.length;
  };
  // A plain sine: no modulator, quickest rise, held.
  // F-number 290 in octave 4 is A.
  const sine = (volume, scale = 0, octave = 4) =>
    [[0, 0x20], [1, 0x21], [2, 0x3F], [3, scale << 6], [4, 0xF0],
    [5, 0xF0], [6, 0x0F], [7, 0x0F],
    [0x30, volume], [0x10, 290 & 255], [0x20, 0x10 | octave << 1 | 290 >> 8]];
  const hz = 49716 * 290 / 2 ** 15, db = x => 20 * Math.log10(x);
  const loud = note(sine(0)), around = [-12, 0, 12].map(d => level(loud, hz + d));
  check(around[1] > 100 && around[1] > 5 * around[0] && around[1] > 5 * around[2],
    'a VRC7 note has the pitch its registers ask for', around);
  const down = [1, 4, 8].map(v => db(level(note(sine(v)), hz) / around[1]));
  check(down.every((d, i) => Math.abs(d + 3 * [1, 4, 8][i]) < 0.2),
    'each VRC7 volume step is 3 dB', down);
  // Measured on the chip: at 3 dB an octave, this pitch in the top octave is
  // 100 / 2 steps of 0.375 dB down, and in the one below 8 steps less.
  const high = [7, 6].map(o => {
    const f = 49716 * 290 / 2 ** (19 - o);
    return db(level(note(sine(0, 2, o)), f) / level(note(sine(0, 0, o)), f));
  });
  check(Math.abs(high[0] + 100 / 2 * 0.375) < 0.3 && Math.abs(high[1] + 84 / 2 * 0.375) < 0.3,
    'high VRC7 notes are quieter by the measured amount', high);
  const off = note([...sine(0), [0x20, 4 << 1 | 1]]);
  check(level(off, hz) < 0.01 * around[1], 'a VRC7 note ends when its key is let go',
    level(off, hz));
}

// ---- a pattern bank changed while a line is drawn ----
// A line's sprites are read during the line before, so an MMC3 bank change
// leaves the line it falls on whole. A column of sprites loses its patterns and
// the picture turns gray right after it, which marks the place on the screen.
{
  const swap = cycles => {
    const picture = [];
    run(a => {
      for (let i = 0; i < 64; i++)
        [i < 30 ? i * 8 : 0xF0, 0, 0, 100].forEach((v, k) => a.poke(0x200 + i * 4 + k, v));
      a.bit(0x2002).label('warm').bit(0x2002).bpl('warm').label('warm2').bit(0x2002).bpl('warm2');
      for (const [at, v] of [[0x3F00, 0x0F], [0x3F03, 0x16], [0x3F13, 0x21]])
        a.poke(0x2006, at >> 8).poke(0x2006, at & 255).poke(0x2007, v);
      a.poke(0x8000, 0).poke(0x8001, 0).poke(0x8000, 2);
      a.label('frame').bit(0x2002).label('blank').bit(0x2002).bpl('blank');
      a.poke(0x8001, 4).poke(0x4014, 2).poke(0x2000, 0x08);
      a.poke(0x2005, 0).poke(0x2005, 0).poke(0x2001, 0x1E);
      wait(a, 13000 + cycles);
      a.ldaI(5).ldxI(0x1F).sta(0x8001).b(0x8E, 0x01, 0x20);  // STX $2001
      a.jmp('frame');
    }, { mapper: 4, frames: 14, picture, blank: 5 });
    const at = (x, y) => picture.slice((y * 256 + x) * 4, (y * 256 + x) * 4 + 3).join();
    // The first gray dot of the background, and the column's last line.
    let dot = 0, last = 239;
    while (dot < 61440 && at(dot & 255, dot >> 8) === at(9, 8)) {
      dot++;
      while ((dot & 255) >= 96 && (dot & 255) < 112) dot++;
    }
    while (last > 8 && [at(9, last), at(9, 239)].includes(at(103, last))) last--;
    return { x: dot & 255, line: dot >> 8, last };
  };
  // Eight places, 42 dots apart.
  const seen = [0, 14, 28, 42, 56, 70, 84, 98].map(swap);
  const inside = seen.filter(s => s.x > 12);
  check(inside.length >= 5 && inside.every(s => s.last === s.line),
    'a bank change while a line is drawn leaves its sprites whole',
    seen.map(s => `gray from ${s.line}:${s.x}, sprites to ${s.last}`).join('; '));
}

console.log(failures ? `${failures} NES timing check(s) failed` : 'All NES timing checks passed');
process.exit(failures ? 1 : 0);
