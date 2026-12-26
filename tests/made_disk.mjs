// made_disk.mjs — a BIOS for the Famicom Disk System and a two-sided disk, both
// made here for the checks: this BIOS only waits for a routine in RAM.
import { Asm } from './nes_synthetic_roms.mjs';

const LDA = 0xAD, STA = 0x8D, INC = 0xEE, JSR = 0x20, BEQ = 0xF0;
export const SIDE = 65500;
export const text = s => [...s].map(c => c.charCodeAt(0));

// ---- The BIOS. $10 starts the routine at $0400 and is 0 when it is done.
export function makeBios() {
  const p = new Asm(0xE000);
  p.label('start').sei().cld().ldxI(0xFF).txs();
  p.ldaI(0x40).w(STA, 0x4017).w(LDA, 0x4015);          // no interrupts from the sound chip
  p.ldaI(3).w(STA, 0x4023).ldaI(0).w(STA, 0x10);
  p.label('wait').w(LDA, 0x10).br(BEQ, 'wait').w(JSR, 0x0400);
  p.ldaI(0).w(STA, 0x10).ref(0x4C, 'wait');
  p.label('irq').pha().w(INC, 0x30).w(LDA, 0x4030).pla().rti();
  const bios = new Uint8Array(0x2000), code = p.resolve();
  bios.set(code);
  bios.set([0x20, 0xE3, 0xE6, 0xA2, 0x04, 0x86, 0x08, 0x60], 0x445);  // where labels are checked
  bios[0x6E3] = 0x60;
  bios.set(text('*CVH-ODNETNIN*'), 0x6D5 - 0x20);
  for (const [at, to] of [[0x1FFA, 'irq'], [0x1FFC, 'start'], [0x1FFE, 'irq']])
    bios.set([p.labels[to] & 255, p.labels[to] >> 8], at);
  return bios;
}

// ---- The disk: on each side a label, the number of files, and one file.
const label = side => [1, ...text('*NINTENDO-HVC*'), 0x42, ...text('TST '), 0, side, 0, 0];
const FILE = 300;
export function makeDisk() {
  const disk = new Uint8Array(16 + 2 * SIDE);
  disk.set([...text('FDS'), 0x1A, 2]);
  for (const side of [0, 1]) {
    let at = 16 + side * SIDE;
    disk.set(label(side), at);
    disk.set([2, 1], at += 56);
    disk.set([3, 0, 0, ...text('MADEFILE'), 0, 0x60, FILE & 255, FILE >> 8, 0], at += 2);
    disk.set([4, ...Array.from({ length: FILE }, (_, i) => (i * 7 + side) & 255)], at += 16);
  }
  return disk;
}
