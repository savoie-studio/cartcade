// nes_synthetic_roms.mjs — builds small original NES test cartridges.
//
// Each cartridge runs the same program: it draws a scrolling screen and
// sprites, plays all five built-in sound channels (including DMC samples),
// reads both controllers, writes battery RAM every frame, and drives its
// board's own hardware: bank switching, scanline or cycle IRQs, and
// expansion audio. They exist to exercise the NES core (and its save
// states) without needing any commercial game. They are not accuracy tests.
//
// Usage as a script: node tests/nes_synthetic_roms.mjs <output-dir>
// Node 26 can deadlock on exit while V8's background baseline compiler waits
// for a garbage collection (seen in this project: a finished test hung for
// over 10 minutes). Compiling on the main thread avoids it.
import { setFlagsFromString } from 'node:v8';
setFlagsFromString('--no-concurrent-sparkplug');
import { writeFileSync, mkdirSync } from 'node:fs';
import { join } from 'node:path';

// ---------------------------------------------------------------- assembler
// A tiny 6502 assembler: just the instructions the program needs, plus
// labels and forward branches.
export class Asm {
  constructor(origin) {
    this.origin = origin;
    this.bytes = [];
    this.labels = {};
    this.fixups = [];
  }
  get pc() { return this.origin + this.bytes.length; }
  label(name) { this.labels[name] = this.pc; return this; }
  b(...xs) { this.bytes.push(...xs.map(v => v & 0xFF)); return this; }
  w(op, addr) { return this.b(op, addr & 0xFF, addr >> 8); }
  ref(op, name) {
    this.b(op);
    this.fixups.push({ at: this.bytes.length, name, rel: false });
    return this.b(0, 0);
  }
  br(op, name) {
    this.b(op);
    this.fixups.push({ at: this.bytes.length, name, rel: true });
    return this.b(0);
  }
  resolve() {
    for (const f of this.fixups) {
      const target = this.labels[f.name];
      if (target === undefined) throw new Error('Unknown label ' + f.name);
      if (f.rel) {
        const off = target - (this.origin + f.at + 1);
        if (off < -128 || off > 127) throw new Error('Branch too far: ' + f.name);
        this.bytes[f.at] = off & 0xFF;
      } else {
        this.bytes[f.at] = target & 0xFF; this.bytes[f.at + 1] = target >> 8;
      }
    }
    return Uint8Array.from(this.bytes);
  }
  // Named after the 6502's, plus how they address memory: I immediate, Z zero
  // page, X absolute plus X.
  // Instructions
  sei() { return this.b(0x78); } cld() { return this.b(0xD8); } cli() { return this.b(0x58); }
  txs() { return this.b(0x9A); } txa() { return this.b(0x8A); } tax() { return this.b(0xAA); }
  tya() { return this.b(0x98); } tay() { return this.b(0xA8); }
  pha() { return this.b(0x48); } pla() { return this.b(0x68); } rti() { return this.b(0x40); }
  inx() { return this.b(0xE8); }
  dex() { return this.b(0xCA); }
  iny() { return this.b(0xC8); }
  dey() { return this.b(0x88); }
  lsr() { return this.b(0x4A); } asl() { return this.b(0x0A); } clc() { return this.b(0x18); }
  ldaI(v) { return this.b(0xA9, v); }
  ldxI(v) { return this.b(0xA2, v); }
  ldyI(v) { return this.b(0xA0, v); }
  andI(v) { return this.b(0x29, v); }
  oraI(v) { return this.b(0x09, v); }
  eorI(v) { return this.b(0x49, v); }
  adcI(v) { return this.b(0x69, v); }
  cpxI(v) { return this.b(0xE0, v); }
  cpyI(v) { return this.b(0xC0, v); }
  ldaZ(z) { return this.b(0xA5, z); }
  staZ(z) { return this.b(0x85, z); }
  incZ(z) { return this.b(0xE6, z); }
  rolZ(z) { return this.b(0x26, z); }
  lda(a) { return this.w(0xAD, a); }
  sta(a) { return this.w(0x8D, a); }
  bit(a) { return this.w(0x2C, a); }
  inc(a) { return this.w(0xEE, a); }
  ldaX(a) { return this.w(0xBD, a); } staX(a) { return this.w(0x9D, a); }
  jmp(name) { return this.ref(0x4C, name); }
  bpl(n) { return this.br(0x10, n); }
  bne(n) { return this.br(0xD0, n); }
  beq(n) { return this.br(0xF0, n); }
  // Helpers
  poke(addr, v) { return this.ldaI(v).sta(addr); }
  // A = ((frame >> shift) & mask) | or, then store.
  pokeFrame(addr, { shift = 0, mask = 0xFF, or = 0 } = {}) {
    this.ldaZ(0x00);
    for (let i = 0; i < shift; i++) this.lsr();
    if (mask !== 0xFF) this.andI(mask);
    if (or) this.oraI(or);
    return this.sta(addr);
  }
}

// ---------------------------------------------------------------- boards
// Each board: header fields, PRG/CHR sizes and code snippets.
//   init(a)  runs once at reset    frame(a)  runs every NMI
//   irq(a)   acknowledges the board's IRQ (the handler also counts it)
const BOARDS = {
  nrom: {
    mapper: 0, prg16: 2, chr8: 1, battery: false,
    init() {}, frame() {}, irq() {},
  },
  uxrom: {
    mapper: 2, prg16: 8, chr8: 0, battery: false,
    init() {},
    frame(a) { a.pokeFrame(0x8000, { shift: 4, mask: 0x07 }); },
    irq() {},
  },
  mmc1: {
    mapper: 1, prg16: 8, chr8: 4, battery: true,
    init(a) {
      a.poke(0x8000, 0x80);                        // reset the shift register
      serial(a, 0x8000, 0x1E);                     // vertical mirroring, PRG mode 3, 4K CHR
    },
    frame(a) {
      a.ldaZ(0x00).lsr().lsr().lsr(); serialA(a, 0xA000); // CHR bank 0 follows the frame count
      // PRG bank, RAM enabled
      a.ldaZ(0x00).lsr().lsr().lsr().lsr(); a.andI(0x07); serialA(a, 0xE000);
    },
    irq() {},
  },
  mmc3: {
    mapper: 4, prg16: 8, chr8: 8, battery: true,
    init(a) {
      a.poke(0xA000, 0x01).poke(0xA001, 0x80);     // horizontal mirroring, RAM enabled
      a.poke(0xC000, 0x40).poke(0xC001, 0x00).poke(0xE001, 0x00); // scanline IRQ every 64 lines
    },
    frame(a) {
      for (let r = 0; r < 6; r++) {
        a.poke(0x8000, r);
        a.pokeFrame(0x8001, { shift: r % 3, mask: 0x3F });
      }
      a.poke(0x8000, 6); a.pokeFrame(0x8001, { shift: 5, mask: 0x0F });
    },
    irq(a) { a.sta(0xE000).sta(0xE001); },
  },
  mmc5: {
    mapper: 5, prg16: 8, chr8: 16, battery: true, nes2: { prgRam: 0x70 },
    init(a) {
      a.poke(0x5102, 0x02).poke(0x5103, 0x01).poke(0x5113, 0x00); // RAM writable, bank 0
      a.poke(0x5101, 0x03).poke(0x5104, 0x01).poke(0x5105, 0x44);  // 1K CHR, ExRAM attributes
      a.poke(0x5015, 0x03).poke(0x5000, 0xBF).poke(0x5004, 0x7F);  // expansion pulses on
      a.poke(0x5203, 0x60).poke(0x5204, 0x80);                     // IRQ on scanline 96
    },
    frame(a) {
      for (let r = 0; r < 8; r++) a.pokeFrame(0x5120 + r, { shift: r & 3, mask: 0x7F });
      a.pokeFrame(0x5002, { mask: 0xFF }).poke(0x5003, 0x08);
      a.pokeFrame(0x5006, { shift: 1 }).poke(0x5007, 0x09);
      a.pokeFrame(0x5205).poke(0x5206, 0x07).lda(0x5205).sta(0x6010); // multiplier
      a.pokeFrame(0x5C00, { mask: 0xFF });                            // ExRAM
    },
    irq(a) { a.lda(0x5204); },
  },
  vrc6: {
    mapper: 24, prg16: 8, chr8: 8, battery: true,
    init(a) {
      a.poke(0xB003, 0x84);                         // RAM on, vertical mirroring
      a.poke(0x9003, 0x00).poke(0x9000, 0x3F).poke(0xA000, 0x2A).poke(0xB000, 0x0C);
      // IRQ latch, enable, scanline mode... repeat on ack
      a.poke(0xF000, 0xC0).poke(0xF001, 0x03);
    },
    frame(a) {
      a.pokeFrame(0x8000, { shift: 4, mask: 0x07 });          // 16K PRG at $8000
      a.pokeFrame(0xC000, { shift: 3, mask: 0x0F });          // 8K PRG at $C000
      [0xD000, 0xD001, 0xD002, 0xD003, 0xE000, 0xE001, 0xE002,
        0xE003].forEach((r, i) => a.pokeFrame(r, { shift: i & 3, mask: 0x3F }));
      a.pokeFrame(0x9001).poke(0x9002, 0x81);
      a.pokeFrame(0xA001, { shift: 1 }).poke(0xA002, 0x82);
      a.pokeFrame(0xB001, { shift: 2 }).poke(0xB002, 0x83);
    },
    irq(a) { a.sta(0xF002); },
  },
  vrc7: {
    mapper: 85, prg16: 8, chr8: 8, battery: true, nes2: { submapper: 2, prgRam: 0x70 },
    init(a) {
      a.poke(0xE000, 0x80);                         // RAM on, sound on, vertical mirroring
      a.poke(0xE010, 0xA0).poke(0xF000, 0x07);      // IRQ: latch, enable, cycle mode
      opll(a, 0x30, 0x10); opll(a, 0x31, 0x32); opll(a, 0x32, 0x54);   // instruments and volumes
    },
    frame(a) {
      a.pokeFrame(0x8000, { shift: 4, mask: 0x0F }).pokeFrame(0x8010, { shift: 3, mask: 0x0F });
      [0xA000, 0xA010, 0xB000, 0xB010, 0xC000, 0xC010, 0xD000,
        0xD010].forEach((r, i) => a.pokeFrame(r, { shift: i & 3, mask: 0x3F }));
      for (let ch = 0; ch < 3; ch++) {
        a.poke(0x9010, 0x10 + ch); a.ldaZ(0x00).adcI(ch * 40).sta(0x9030);        // F-number low
        // key on/off, block
        a.poke(0x9010, 0x20 + ch);
        a.ldaZ(0x00).lsr().lsr().andI(0x10).oraI(0x08 + ch * 2).sta(0x9030);
      }
    },
    irq(a) { a.sta(0xF010); },
  },
  n163: {
    mapper: 19, prg16: 8, chr8: 8, battery: true, nes2: { submapper: 3, prgRam: 0x70 },
    init(a) {
      a.poke(0xF800, 0x40);                         // allow RAM writes
      // A short triangle-ish wave at chip RAM $00, then channel 8 at $78-$7F.
      a.poke(0xF800, 0x80);                         // address 0, auto-increment
      for (const v of [0x10, 0x32, 0x54, 0x76, 0x98, 0xBA, 0xDC, 0xFE]) a.poke(0x4800, v);
      a.poke(0xF800, 0xF8);
      // freq, length 16, volume 15, 1 channel
      for (const v of [0x00, 0x00, 0x20, 0x00, 0xF0, 0x00, 0x00, 0x0F]) a.poke(0x4800, v);
      a.poke(0x5000, 0x00).poke(0x5800, 0xF0);      // IRQ after 4096 cycles
    },
    frame(a) {
      [0x8000, 0x8800, 0x9000, 0x9800, 0xA000, 0xA800, 0xB000,
        0xB800].forEach((r, i) => a.pokeFrame(r, { shift: i & 3, mask: 0x3F }));
      a.pokeFrame(0xE000, { shift: 4, mask: 0x0F });  // PRG $8000 (sound stays enabled)
      a.poke(0xF800, 0x78); a.ldaZ(0x00).sta(0x4800);   // channel 8 frequency
      a.poke(0xF800, 0x40);
    },
    irq(a) { a.poke(0x5000, 0x00).poke(0x5800, 0xF0); },
  },
};

// MMC1 serial write of an immediate value, and of A.
function serial(a, addr, value) { a.ldaI(value); serialA(a, addr); }
function serialA(a, addr) { for (let i = 0; i < 5; i++) { a.sta(addr); if (i < 4) a.lsr(); } }
function opll(a, reg, value) { a.poke(0x9010, reg).poke(0x9030, value); }

// ---------------------------------------------------------------- the program

const PALETTE = [0x0F, 0x01, 0x11, 0x21, 0x0F, 0x06, 0x16, 0x26, 0x0F, 0x09, 0x19, 0x29, 0x0F,
  0x04, 0x14, 0x24,
                 0x0F, 0x02, 0x12, 0x30, 0x0F, 0x07, 0x17, 0x27, 0x0F, 0x0A, 0x1A, 0x2A, 0x0F,
                   0x05, 0x15, 0x25];

// Zero page: $00 frame, $01 pad 1, $02 IRQ count, $04 pad 2.
function program(board) {
  const a = new Asm(0xE000);
  const chrRam = board.chr8 === 0;
  a.label('reset').sei().cld().ldxI(0xFF).txs();
  a.poke(0x2000, 0).poke(0x2001, 0).poke(0x4017, 0x40);
  a.label('vb1').bit(0x2002).bpl('vb1').label('vb2').bit(0x2002).bpl('vb2');
  board.init(a);
  // Palette
  a.poke(0x2006, 0x3F).poke(0x2006, 0x00).ldxI(0);
  a.label('pal').ldaX(0xFF00).sta(0x2007).inx().cpxI(32).bne('pal');
  // CHR RAM pattern (8 KiB) when the board has no CHR ROM
  if (chrRam) {
    a.poke(0x2006, 0x00).poke(0x2006, 0x00).ldyI(32).ldxI(0);
    a.label('chr').txa().eorI(0x5A).sta(0x2007).inx().bne('chr').dey().bne('chr');
  }
  // Nametables $2000 and $2400 (tiles and attributes)
  a.poke(0x2006, 0x20).poke(0x2006, 0x00).ldyI(8).ldxI(0);
  a.label('nt').txa().sta(0x2007).inx().bne('nt').dey().bne('nt');
  // Sprites in page $0200
  a.ldxI(0).label('oam').txa().staX(0x0200).inx().bne('oam');
  // Built-in audio: all channels, DMC looping a sample at $F800
  a.poke(0x4015, 0x1F).poke(0x4000, 0xBF).poke(0x4004, 0x7F).poke(0x4008, 0xFF).poke(0x400C, 0x3F);
  a.poke(0x4003, 0x08).poke(0x4007, 0x09).poke(0x400B, 0x08).poke(0x400F, 0x08);
  a.poke(0x4010, 0x4F).poke(0x4012, 0xE0).poke(0x4013, 0x03).poke(0x4015, 0x1F);
  a.poke(0x2000, 0x80).poke(0x2001, 0x1E);
  a.cli().label('main').jmp('main');

  // NMI: one frame of work
  a.label('nmi').pha().txa().pha().tya().pha();
  a.incZ(0x00);
  a.poke(0x4014, 0x02);                                    // sprite DMA
  a.inc(0x0200).inc(0x0203).inc(0x0207).inc(0x0207);      // move some sprites
  // Read both controllers
  a.poke(0x4016, 1).poke(0x4016, 0).ldxI(8);
  a.label('pad').lda(0x4016).lsr().rolZ(0x01).lda(0x4017).lsr().rolZ(0x04).dex().bne('pad');
  // Scroll and PPU control follow the frame and pad 1
  a.pokeFrame(0x2005).ldaZ(0x01).sta(0x2005);
  a.pokeFrame(0x2000, { mask: 0x33, or: 0x80 });
  a.pokeFrame(0x2001, { shift: 2, mask: 0xE0, or: 0x1E });
  // Audio changes every frame; DMC restarts every 64 frames
  a.pokeFrame(0x4002).pokeFrame(0x4006, { shift: 1 }).pokeFrame(0x400A, { shift: 2 })
    .pokeFrame(0x400E, { mask: 0x0F });
  a.ldaZ(0x00).andI(0x3F).bne('noDmc').poke(0x4015, 0x1F).label('noDmc');
  // Battery RAM: a frame counter and both pads
  a.inc(0x6000).ldaZ(0x01).sta(0x6001).ldaZ(0x04).sta(0x6002).ldaZ(0x02).sta(0x6003);
  board.frame(a);
  a.pla().tay().pla().tax().pla().rti();

  // IRQ: acknowledge the board and count
  a.label('irq').pha();
  board.irq(a);
  a.incZ(0x02).lda(0x4015).pla().rti();
  const code = a.resolve();
  if (code.length > 0x1800) throw new Error('Program too large');

  // Last 8 KiB: code at $E000, DMC sample at $F800, palette at $FF00, vectors.
  const bank = new Uint8Array(0x2000);
  bank.set(code, 0);
  for (let i = 0; i < 0x100; i++) bank[0x1800 + i] = (i * 37 + 11) & 0xFF;
  bank.set(PALETTE, 0x1F00);
  const vec = (off, addr) => { bank[off] = addr & 0xFF; bank[off + 1] = addr >> 8; };
  vec(0x1FFA, a.labels.nmi); vec(0x1FFC, a.labels.reset); vec(0x1FFE, a.labels.irq);
  return bank;
}

// The iNES header, or NES 2.0 where a board needs its extra fields.
function header(board) {
  const h = new Uint8Array(16);
  h.set([0x4E, 0x45, 0x53, 0x1A, board.prg16, board.chr8]);
  h[6] = ((board.mapper & 0x0F) << 4) | (board.battery ? 2 : 0) | 1;
  h[7] = board.mapper & 0xF0;
  if (board.nes2) {
    h[7] |= 0x08;
    h[8] = (board.nes2.submapper || 0) << 4;
    h[10] = board.nes2.prgRam || 0;
    h[11] = board.chr8 ? 0 : 0x07;
  }
  return h;
}

// A whole cartridge file: the program in the last bank, patterns elsewhere.
export function buildRom(name) {
  const board = BOARDS[name];
  const prg = new Uint8Array(board.prg16 * 0x4000);
  for (let i = 0; i < prg.length; i++) prg[i] = (i >> 13) * 17 + (i & 0xFF);  // recognizable banks
  prg.set(program(board), prg.length - 0x2000);
  const chr = new Uint8Array(board.chr8 * 0x2000);
  for (let i = 0; i < chr.length; i++) chr[i] = ((i >> 4) ^ (i >> 10) * 29 ^ (i & 7) * 0x11) & 0xFF;
  const rom = new Uint8Array(16 + prg.length + chr.length);
  rom.set(header(board), 0);
  rom.set(prg, 16);
  rom.set(chr, 16 + prg.length);
  return rom;
}

export const ROM_NAMES = Object.keys(BOARDS);

if (import.meta.url === `file://${process.argv[1]}`) {
  const dir = process.argv[2];
  if (!dir) {
    console.error('Usage: node tests/nes_synthetic_roms.mjs <output-dir>');
    process.exit(2);
  }
  mkdirSync(dir, { recursive: true });
  for (const name of ROM_NAMES) {
    const path = join(dir, `synthetic-${name}.nes`);
    writeFileSync(path, buildRom(name));
    console.log(path);
  }
}
