// nes_eeprom.mjs — checks the serial EEPROM on Bandai LZ93D50 boards:
// the X24C01 (mapper 159). program() also knows the 24C02's protocol (mapper
// 16), for when the core supports that chip.
//
// Usage: node tests/nes_eeprom.mjs <nes.wasm>
//
// Each chip gets a small original test cartridge whose program drives the
// I2C lines through $800D and reads SDA from bit 4 of $6000. At reset it:
//   1. writes $11 $22 $33 from address $10
//   2. reads address $10 back (random read)
//   3. reads the next address (24C02: current-address read; 24C01: random read)
//   4. reads $10-$12 in one sequential read
//   5. writes three bytes that run past the end of a page, which must wrap
//      to the start of that page (8 bytes on the 24C02, 4 on the 24C01)
//   6. writes the five bytes it read in steps 2-4 from address $20
// The EEPROM is the game save, so every result is checked there, then
// through a save state and a power cycle.
import { setFlagsFromString } from 'node:v8';
setFlagsFromString('--no-concurrent-sparkplug');   // see core_contract.mjs
import { readFileSync } from 'node:fs';
import { Asm } from './nes_synthetic_roms.mjs';

const wasmPath = process.argv[2];
if (!wasmPath) { console.error('Usage: node tests/nes_eeprom.mjs <nes.wasm>'); process.exit(2); }
const wasmBytes = readFileSync(wasmPath);

let failures = 0;
function check(ok, what, detail = '') {
  if (!ok) failures++;
  console.log(`${ok ? 'ok  ' : 'FAIL'}  ${what}${!ok && detail ? ' — ' + detail : ''}`);
}

// $800D: bit 5 = SCL, bit 6 = SDA, bit 7 = the mapper releases SDA (to read).
const REG = 0x800D;
const line = (scl, sda) => (scl ? 0x20 : 0) | (sda ? 0x40 : 0);
const RELEASE = 0xC0;

// The I2C steps as 6502 code: start, stop, and bytes sent and read.
function i2c(a, lsbFirst) {
  const start = () => a.poke(REG, line(1, 1)).poke(REG, line(1, 0)).poke(REG, line(0, 0));
  const stop = () => a.poke(REG, line(0, 0)).poke(REG, line(1, 0)).poke(REG, line(1, 1));
  const bit = (v) => a.poke(REG, line(0, v)).poke(REG, line(1, v)).poke(REG, line(0, v));
  const ackClock = () => a.poke(REG, RELEASE).poke(REG, RELEASE | 0x20).poke(REG, RELEASE);
  const sendConst = (byte) => {
    for (let i = 0; i < 8; i++) bit(lsbFirst ? (byte >> i) & 1 : (byte >> (7 - i)) & 1);
    ackClock();
  };
  // Send the byte in zero page $10 (destroyed).
  let n = 0;
  const sendZp = () => {
    const l = 'snd' + n++;
    a.ldxI(8).label(l);
    a.b(lsbFirst ? 0x46 : 0x06, 0x10);              // LSR/ASL $10: next bit into carry
    // ROL A, then ASL x6: carry -> bit 6
    a.ldaI(0).b(0x2A).b(0x0A).b(0x0A).b(0x0A).b(0x0A).b(0x0A).b(0x0A);
    a.staZ(0x12).sta(REG);                          // SCL low, SDA = bit
    a.ldaZ(0x12).oraI(0x20).sta(REG);               // SCL high
    a.ldaZ(0x12).sta(REG);                          // SCL low
    a.dex().bne(l);
    ackClock();
  };
  // Read a byte into zero page $11, then ACK (more = true) or NACK.
  const read = (more) => {
    const l = 'rcv' + n++;
    a.ldxI(8).label(l);
    a.poke(REG, RELEASE).poke(REG, RELEASE | 0x20);
    a.lda(0x6000).lsr().lsr().lsr().lsr().lsr();    // SDA (bit 4) -> carry
    a.b(lsbFirst ? 0x66 : 0x26, 0x11);              // ROR/ROL $11
    a.poke(REG, RELEASE);
    a.dex().bne(l);
    bit(more ? 0 : 1);
  };
  return { start, stop, sendConst, sendZp, read };
}

// The last 16 KiB of the cartridge, with the program and the vectors.
function program(chip) {
  const lsb = chip.c01;
  const a = new Asm(0xE000);
  const e = i2c(a, lsb);
  // 24C02: device byte $A0/$A1, then the word address.
  // X24C01: one byte, address in bits 0-6 and R/W in bit 7.
  const addressWrite = (addr) => {
    if (lsb) e.sendConst(addr);
    else { e.sendConst(0xA0); e.sendConst(addr); }
  };
  const addressRead = (addr) => {
    if (lsb) e.sendConst(addr | 0x80);
    else {
      e.sendConst(0xA0);
      e.sendConst(addr);
      e.start();
      e.sendConst(0xA1);
    }
  };
  const keep = (zp) => a.ldaZ(0x11).staZ(zp);
  a.label('reset').sei().cld().ldxI(0xFF).txs();
  a.poke(0x2000, 0).poke(0x2001, 0);
  // 1. write
  e.start();
  addressWrite(0x10);
  e.sendConst(0x11);
  e.sendConst(0x22);
  e.sendConst(0x33);
  e.stop();
  // 2. random read of $10
  e.start();
  addressRead(0x10);
  e.read(false);
  e.stop();
  keep(0x20);
  // 3. the next byte
  if (lsb) { e.start(); e.sendConst(0x11 | 0x80); }
  else { e.start(); e.sendConst(0xA1); }
  e.read(false); e.stop(); keep(0x21);
  // 4. sequential read of $10-$12
  e.start(); addressRead(0x10);
  e.read(true);
  keep(0x22);
  e.read(true);
  keep(0x23);
  e.read(false);
  keep(0x24);
  e.stop();
  // 5. a write that runs past the end of its page
  const wrapAt = lsb ? 0x12 : 0x16;
  e.start();
  addressWrite(wrapAt);
  e.sendConst(0xA1);
  e.sendConst(0xA2);
  e.sendConst(0xA3);
  e.stop();
  // 6. store what was read (in two writes on the 24C01, whose page is 4 bytes)
  const storeFrom = (addr, zps) => {
    e.start(); addressWrite(addr);
    for (const zp of zps) { a.ldaZ(zp).staZ(0x10); e.sendZp(); }
    e.stop();
  };
  if (lsb) { storeFrom(0x20, [0x20, 0x21, 0x22, 0x23]); storeFrom(0x24, [0x24]); }
  else storeFrom(0x20, [0x20, 0x21, 0x22, 0x23, 0x24]);
  a.label('done').jmp('done');
  a.label('vector').rti();
  const code = a.resolve();
  if (code.length > 0x1F00) throw new Error('Program too large');
  const top = new Uint8Array(0x4000);
  top.set(code, 0x2000);
  const vec = (off, addr) => { top[off] = addr & 0xFF; top[off + 1] = addr >> 8; };
  vec(0x3FFA, a.labels.vector); vec(0x3FFC, a.labels.reset); vec(0x3FFE, a.labels.vector);
  return top;
}

const CHIPS = {
  'X24C01 (mapper 159)': { mapper: 159, submapper: 0, nvram: 0x10, size: 128, c01: true },
};

function buildRom(chip) {
  const rom = new Uint8Array(16 + 2 * 0x4000 + 0x2000);
  rom.set([0x4E, 0x45, 0x53, 0x1A, 2, 1]);
  rom[6] = ((chip.mapper & 0x0F) << 4) | 2;
  rom[7] = (chip.mapper & 0xF0) | 0x08;
  rom[8] = chip.submapper << 4;
  rom[10] = chip.nvram;
  rom.set(program(chip), 16 + 0x4000);
  return rom;
}

async function boot(rom) {
  const { instance } = await WebAssembly.instantiate(wasmBytes, {});
  instance.exports._initialize?.();
  const e = instance.exports;
  new Uint8Array(e.memory.buffer, e.emu_rom_buffer(rom.length), rom.length).set(rom);
  if (e.emu_load_rom(rom.length) !== 0) return null;
  return e;
}
const saveRam = e => new Uint8Array(e.memory.buffer, e.emu_save_ram(), e.emu_save_ram_size());
const hex = (s, at, n) => [...s.subarray(at, at + n)].map(v => v.toString(16).padStart(2, '0'))
  .join(' ');

for (const [name, chip] of Object.entries(CHIPS)) {
  const rom = buildRom(chip);
  const e = await boot(rom);
  check(!!e, `${name}: loads`);
  if (!e) continue;
  check(e.emu_save_ram_size() === chip.size, `${name}: the EEPROM is the game save`,
    `${e.emu_save_ram_size()} bytes`);
  check(saveRam(e).every(v => v === 0xFF), `${name}: a new EEPROM is blank ($FF)`);
  for (let i = 0; i < 10; i++) e.emu_run_frame();
  const s = saveRam(e);
  const page = chip.c01 ? 'a3 22 a1 a2' : 'a3 22 33 ff ff ff a1 a2';
  check(hex(s, 0x10, chip.c01 ? 4 : 8) === page, `${name}: writes, and page wrap`,
    'got ' + hex(s, 0x10, 8));
  check(hex(s, 0x20, 5) === '11 22 11 22 33', `${name}: random, next-byte and sequential reads`,
    'got ' + hex(s, 0x20, 5));
  const before = saveRam(e).slice();

  const n = e.emu_state_save();
  const state = new Uint8Array(e.memory.buffer, e.emu_state_buffer(), n).slice();
  const f = await boot(rom);
  new Uint8Array(f.memory.buffer, f.emu_state_buffer(), n).set(state);
  check(f.emu_state_load(n) === 0 && saveRam(f).every((v, i) => v === before[i]),
    `${name}: a save state carries the EEPROM`);

  e.emu_reset(1);
  check(saveRam(e).every((v, i) => v === before[i]), `${name}: power cycle keeps the EEPROM`);
}

console.log(failures ? `${failures} check(s) failed` : 'All EEPROM checks passed');
process.exit(failures ? 1 : 0);
