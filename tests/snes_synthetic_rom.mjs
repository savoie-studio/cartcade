// snes_synthetic_rom.mjs — checks the Super Nintendo core with a small
// test cartridge built here, so the check needs no game file.
//
// The cartridge's program (65C816 code, assembled below):
//   1. waits for the sound CPU's boot program to signal ready ($AA in port 0),
//   2. uploads a 5-byte program to sound RAM $0200 with the boot program's
//      protocol, and runs it; that program writes $5A to port 0,
//   3. when $5A arrives, sets the backdrop color to green, writes $42 to
//      battery RAM, turns the screen on, and enables NMI and auto joypad,
//   4. then, every frame, copies the joypad's low byte to battery RAM.
// So a green screen proves the CPU, the boot program, the ports and the
// PPU's color path work, and battery RAM shows the joypad read.
//
// Then the cartridge goes through the core contract test.
//
// Usage: node tests/snes_synthetic_rom.mjs [core.wasm]
//        node tests/snes_synthetic_rom.mjs --rom <file>   only writes the cartridge
import { setFlagsFromString } from 'node:v8';
setFlagsFromString('--no-concurrent-sparkplug');   // see core_contract.mjs
import { readFileSync, writeFileSync, mkdtempSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, dirname, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { spawnSync } from 'node:child_process';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const wasm = process.argv[2] || join(root, 'player/cores/snes.wasm');

// ---- a tiny assembler: bytes, labels, 8-bit branches, 16-bit addresses
function assemble(origin, items) {
  const labels = {}, out = [];
  let pc = origin;
  for (const it of items) {                     // first pass: label addresses
    if (typeof it === 'number') pc++;
    else if (it.label) labels[it.label] = pc;
    else if (it.br) pc++;
    else if (it.abs) pc += 2;
  }
  pc = origin;
  for (const it of items) {
    if (typeof it === 'number') { out.push(it); pc++; }
    else if (it.br) {
      const d = labels[it.br] - (pc + 1);
      if (d < -128 || d > 127) throw new Error('branch ' + it.br);
      out.push(d & 0xFF);
      pc++;
    }
    else if (it.abs) { out.push(labels[it.abs] & 0xFF, labels[it.abs] >> 8); pc += 2; }
  }
  return { bytes: out, labels };
}

// A label, a branch to one, its address, and two instructions.
const L = label => ({ label }), BR = br => ({ br }), ABS = abs => ({ abs });
const sta = a => [0x8D, a & 0xFF, a >> 8];
const lda = v => [0xA9, v];
const spcProgram = [0x8F, 0x5A, 0xF4, 0x2F, 0xFE];   // mov $F4,#$5A ; bra self

const program = assemble(0x8000, [
  0x78, 0x18, 0xFB,                       // sei; clc; xce (native mode)
  0xC2, 0x30, 0xA2, 0xFF, 0x1F, 0x9A,     // rep #$30; ldx #$1FFF; txs
  0xE2, 0x30,                             // sep #$30 (8-bit A and index)
  ...lda(0x8F), ...sta(0x2100),           // forced blank
  L('ready'), 0xAD, 0x40, 0x21, 0xC9, 0xAA, 0xD0, BR('ready'),
  ...lda(0x00), ...sta(0x2142), ...lda(0x02), ...sta(0x2143),
  ...lda(0x01), ...sta(0x2141), ...lda(0xCC), ...sta(0x2140),
  L('kick'), 0xAD, 0x40, 0x21, 0xC9, 0xCC, 0xD0, BR('kick'),
  0xA2, 0x00,                             // ldx #0
  L('byte'), 0xBD, ABS('data'),           // lda data,x
  ...sta(0x2141), 0x8E, 0x40, 0x21,       // sta $2141; stx $2140
  L('echo'), 0xEC, 0x40, 0x21, 0xD0, BR('echo'),
  0xE8, 0xE0, spcProgram.length, 0xD0, BR('byte'),
  ...lda(0x00), ...sta(0x2142), ...lda(0x02), ...sta(0x2143),
  0x9C, 0x41, 0x21,                       // stz $2141: run
  ...lda(spcProgram.length + 1), ...sta(0x2140),
  L('reply'), 0xAD, 0x40, 0x21, 0xC9, 0x5A, 0xD0, BR('reply'),
  0x9C, 0x21, 0x21, ...lda(0xE0), ...sta(0x2122), ...lda(0x03), ...sta(0x2122),   // color 0 = green
  ...lda(0x42), 0x8F, 0x00, 0x00, 0x70,   // sta $700000
  ...lda(0x0F), ...sta(0x2100),           // screen on
  ...lda(0x81), ...sta(0x4200),           // NMI and auto joypad
  L('main'), 0xCB,                        // wai
  0xAD, 0x18, 0x42, 0x8F, 0x01, 0x00, 0x70,   // lda $4218; sta $700001
  0x80, BR('main'),
  L('nmi'), 0x40,                         // rti
  L('data'), ...spcProgram,
]);

// ---- the cartridge: 32 KiB LoROM with 2 KiB battery RAM
const rom = new Uint8Array(0x8000);
rom.set(program.bytes, 0);
const hdr = 0x7FC0;
const title = 'MULTI_EMU TEST CART  ';
for (let i = 0; i < 21; i++) rom[hdr + i] = title.charCodeAt(i);
rom[hdr + 0x15] = 0x20;                    // LoROM, slow
rom[hdr + 0x16] = 0x02;                    // ROM + RAM + battery
rom[hdr + 0x17] = 0x05;                    // 32 KiB
rom[hdr + 0x18] = 0x01;                    // 2 KiB RAM
rom[hdr + 0x19] = 0x01;                    // North America (NTSC)
const nmi = program.labels.nmi;
rom[0x7FEA] = nmi & 0xFF; rom[0x7FEB] = nmi >> 8;        // native NMI
rom[0x7FFC] = 0x00; rom[0x7FFD] = 0x80;                  // reset
let sum = 0;
for (const b of rom) sum += b;
sum += 0x1FE;   // the checksum fields themselves count as $FF $FF $00 $00
rom[hdr + 0x1C] = ~sum & 0xFF; rom[hdr + 0x1D] = (~sum >> 8) & 0xFF;
rom[hdr + 0x1E] = sum & 0xFF; rom[hdr + 0x1F] = (sum >> 8) & 0xFF;
if (process.argv[2] === '--rom') { writeFileSync(process.argv[3], rom); process.exit(0); }

// ---- run it
let failures = 0;
const check = (ok, what) => {
  console.log(`${ok ? 'ok  ' : 'FAIL'} ${what}`);
  if (!ok) failures++;
};
const { instance } = await WebAssembly.instantiate(readFileSync(wasm), {});
const e = instance.exports;
new Uint8Array(e.memory.buffer, e.emu_rom_buffer(rom.length), rom.length).set(rom);
check(e.emu_load_rom(rom.length) === 0, 'the cartridge loads');
check(e.emu_save_ram_size() === 2048, 'its battery RAM is 2 KiB');
for (let f = 0; f < 30; f++) { e.emu_set_input(0, 1 << 4); e.emu_run_frame(); }   // hold A
const px = new Uint8Array(e.memory.buffer, e.emu_video_buffer(), 4);
check(px[0] === 0 && px[1] === 255 && px[2] === 0,
  `the screen is green (the sound CPU answered): ${[...px.slice(0, 3)]}`);
const sram = new Uint8Array(e.memory.buffer, e.emu_save_ram(), 2);
check(sram[0] === 0x42, 'the program wrote battery RAM');
check(sram[1] === 0x80, `auto joypad read A held: ${sram[1].toString(16)}`);
check(e.emu_video_width() === 512 && e.emu_video_height() === 224, 'the picture is 512 x 224');
check(e.emu_audio_frames() > 500 && e.emu_audio_frames() < 560,
  `about 533 sound samples a frame: ${e.emu_audio_frames()}`);

// ---- and the contract
const dir = mkdtempSync(join(tmpdir(), 'snes-cart-'));
const file = join(dir, 'test.sfc');
writeFileSync(file, rom);
const r = spawnSync(process.execPath,
  [...process.execArgv, join(root, 'tests/core_contract.mjs'), wasm, file],
  { encoding: 'utf8' });
const cheats = spawnSync(process.execPath,
  [...process.execArgv, join(root, 'tests/cheats.mjs'), wasm, file],
  { encoding: 'utf8' });
rmSync(dir, { recursive: true, force: true });
const last = (r.stdout || '').trim().split('\n').pop();
check(r.status === 0, `core contract: ${last}`);
if (r.status !== 0) console.log(r.stdout, r.stderr);

check(cheats.status === 0, 'cheats: RAM blocks and ROM patches');
if (cheats.status !== 0) console.log(cheats.stdout, cheats.stderr);

console.log(failures ? `${failures} check(s) failed` : 'All SNES cartridge checks passed');
process.exit(failures ? 1 : 0);
