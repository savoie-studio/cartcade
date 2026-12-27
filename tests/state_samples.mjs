// state_samples.mjs — small made-up cartridges for the save-state history
// checks (state_history.mjs). Their bytes must never change: the sample
// states in tests/states/ belong to exactly these games.
import { spawnSync } from 'node:child_process';
import { mkdtempSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { ROM_NAMES, buildRom } from './nes_synthetic_roms.mjs';
import { buildRom as nintendo64 } from './n64_synthetic_rom.mjs';
import { buildRom as virtualBoy } from './vb_synthetic_rom.mjs';
import { buildRom as gameAndWatch } from './gw_synthetic_rom.mjs';
import { buildRom as pokemonMini } from './pm_synthetic_rom.mjs';

const here = dirname(fileURLToPath(import.meta.url));

// Turns on the screen and pulse 1, then counts in work RAM, cartridge RAM,
// a tile and the scroll and pitch registers for ever.
function gameBoy(type, color) {
  const rom = new Uint8Array(0x8000);
  rom.set([0x00, 0xC3, 0x50, 0x01], 0x100);
  rom[0x143] = color ? 0xC0 : 0; rom[0x147] = type; rom[0x149] = 3;
  for (let i = 0x134; i < 0x14D; i++) rom[0x14D] = rom[0x14D] - rom[i] - 1 & 255;
  // di; sp; cartridge RAM on
  rom.set([0xF3, 0x31, 0xFE, 0xDF, 0x3E, 0x0A, 0xEA, 0x00, 0x00,
    0x3E, 0x80, 0xE0, 0x26, 0x3E, 0x77, 0xE0, 0x24, 0x3E, 0xFF, 0xE0, 0x25, // sound on
    0x3E, 0xF3, 0xE0, 0x12, 0x3E, 0x87, 0xE0, 0x14, 0x3E, 0x91, 0xE0, 0x40, // pulse 1; screen
    0x21, 0x00, 0xC0, 0x34, 0x2C, 0x20, 0xFC,                               // inc $C000-$C0FF
    0xFA, 0x00, 0xC0, 0xEA, 0x00, 0xA0, 0xE0, 0x43, 0xE0, 0x13, 0xEA, 0x10, 0x80,
    0x18, 0xEA], 0x150);
  return rom;
}

// The same for the Advance, with a counting word in work, video and save RAM.
function advance() {
  const code = [
    0xE3A00404, 0xE3A01B01, 0xE3811003, 0xE1C010B0,             // r0 = I/O; bitmap mode 3
    0xE3A01080, 0xE1C018B4, 0xE3A01CFF, 0xE3811077, 0xE1C018B0, // sound on, both sides
    0xE3A01A0F, 0xE1C016B2, 0xE3A01A08, 0xE3811C06, 0xE1C016B4, // pulse 1
    0xE3A02402, 0xE3A03406, 0xE3A0740E, 0xE3A04000,             // r2 work RAM, r3 VRAM, r7 save RAM
    // count for ever
    0xE2844001, 0xE20450FF, 0xE7824105, 0xE0836085, 0xE1C640B0, 0xE7C74005, 0xEAFFFFF8];
  const rom = new Uint8Array(0x400), v = new DataView(rom.buffer);
  v.setUint32(0, 0xEA00002E, true);                             // branch to $C0
  rom[0xB2] = 0x96;
  code.forEach((op, i) => v.setUint32(0xC0 + i * 4, op, true));
  rom.set(new TextEncoder().encode('SRAM_V113'), 0x200);
  return rom;
}

// snes_synthetic_rom.mjs is a script of its own, so it writes the file.
function superNintendo() {
  const dir = mkdtempSync(join(tmpdir(), 'multi-emu-snes-')), file = join(dir, 'rom.sfc');
  try {
    const r = spawnSync(process.execPath,
      [...process.execArgv, join(here, 'snes_synthetic_rom.mjs'), '--rom', file],
      { encoding: 'utf8' });
    if (r.status) throw new Error(r.stderr);
    return new Uint8Array(readFileSync(file));
  } finally { rmSync(dir, { recursive: true, force: true }); }
}

// [name, core, rom]; `counts` games change their work RAM all the time.
export const samples = () => [
  { name: 'test', core: 'test', rom: new Uint8Array(0) },
  { name: 'gb-mbc3-clock', core: 'gb', rom: gameBoy(0x10, false), counts: true },
  { name: 'gbc-mbc5', core: 'gb', rom: gameBoy(0x1B, true), counts: true },
  { name: 'gba-sram', core: 'gba', rom: advance(), counts: true },
  ...ROM_NAMES.map(name => ({ name: `nes-${name}`, core: 'nes',
    rom: new Uint8Array(buildRom(name)) })),
  { name: 'snes', core: 'snes', rom: superNintendo() },
  { name: 'n64', core: 'n64', rom: nintendo64(), counts: true },
  { name: 'vb', core: 'vb', rom: virtualBoy(), counts: true },
  { name: 'gw-sm5a', core: 'gw', rom: gameAndWatch('sm5a') },
  { name: 'gw-sm511', core: 'gw', rom: gameAndWatch('sm511') },
  { name: 'pm', core: 'pm', rom: pokemonMini(), counts: true },
];
