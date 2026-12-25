// gba_test_roms.mjs — runs jsmolka's GBA test ROMs (github.com/jsmolka/gba-tests)
// on the Game Boy Advance core and reports each one.
//
// Usage: node tests/gba_test_roms.mjs <folder with the gba-tests checkout> [--png <out folder>]
//
// Each ROM runs many tests and, when done, writes "All tests passed" or the
// number of the first failure on screen; that number is also left in r12
// (r7 for thumb.gba). A ROM passes when the register is 0 and the result
// text has been drawn. The PPU ROMs only draw pictures, so with --png every
// ROM's last frame is saved for a look.
import { setFlagsFromString } from 'node:v8';
setFlagsFromString('--no-concurrent-sparkplug'); // see core_contract.mjs
import { readFileSync, writeFileSync, mkdirSync, existsSync } from 'node:fs';
import { join } from 'node:path';
import { deflateSync } from 'node:zlib';

const args = process.argv.slice(2);
const pngAt = args.indexOf('--png');
const pngDir = pngAt >= 0 ? args[pngAt + 1] : null;
if (pngAt >= 0) args.splice(pngAt, 2);
const [root] = args;
const wasmPath = new URL('../player/cores/gba.wasm', import.meta.url);
if (!root || !existsSync(root)) {
  console.error('Usage: node tests/gba_test_roms.mjs <gba-tests folder> [--png <out folder>]');
  process.exit(2);
}

// [path, result register, checked by register (false: picture only)]
const ROMS = [
  ['arm/arm.gba', 12, true],
  ['thumb/thumb.gba', 7, true],
  ['memory/memory.gba', 12, true],
  ['bios/bios.gba', 12, true],
  ['nes/nes.gba', 12, true],
  ['unsafe/unsafe.gba', 12, true],
  ['save/none.gba', 12, true],
  ['save/sram.gba', 12, true],
  ['save/flash64.gba', 12, true],
  ['save/flash128.gba', 12, true],
  ['ppu/hello.gba', 0, false],
  ['ppu/shades.gba', 0, false],
  ['ppu/stripes.gba', 0, false],
];

const wasm = readFileSync(wasmPath);
// The checksum of a PNG chunk, then a picture as a PNG file.
function crc32(buf) {
  let c, crc = ~0;
  for (const b of buf) {
    c = (crc ^ b) & 0xFF;
    for (let k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320 ^ (c >>> 1) : c >>> 1;
    crc = (crc >>> 8) ^ c;
  }
  return ~crc >>> 0;
}
function png(w, h, rgba) {
  const raw = Buffer.alloc((w * 4 + 1) * h);
  for (let y = 0; y < h; y++) Buffer.from(rgba.buffer, rgba.byteOffset + y * w * 4, w * 4)
    .copy(raw, y * (w * 4 + 1) + 1);
  const chunk = (type, data) => {
    const len = Buffer.alloc(4); len.writeUInt32BE(data.length);
    const td = Buffer.concat([Buffer.from(type), data]);
    const crc = Buffer.alloc(4); crc.writeUInt32BE(crc32(td));
    return Buffer.concat([len, td, crc]);
  };
  const ihdr = Buffer.alloc(13);
  ihdr.writeUInt32BE(w, 0);
  ihdr.writeUInt32BE(h, 4);
  ihdr[8] = 8;
  ihdr[9] = 6;
  return Buffer.concat([Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]), chunk('IHDR', ihdr),
    chunk('IDAT', deflateSync(raw)), chunk('IEND', Buffer.alloc(0))]);
}

let failed = 0;
for (const [rel, reg, checked] of ROMS) {
  const path = join(root, rel);
  if (!existsSync(path)) { console.log(`skip  ${rel} (not found)`); continue; }
  const { instance } = await WebAssembly.instantiate(wasm, {});
  const e = instance.exports;
  const rom = readFileSync(path);
  new Uint8Array(e.memory.buffer, e.emu_rom_buffer(rom.length), rom.length).set(rom);
  if (e.emu_load_rom(rom.length) !== 0) {
    console.log(`FAIL  ${rel}: not loaded`);
    failed++;
    continue;
  }
  for (let f = 0; f < 180; f++) e.emu_run_frame();
  const regs = new Uint32Array(e.memory.buffer, e.gba_debug_regs(), 17).slice();
  const frame = new Uint8Array(e.memory.buffer, e.emu_video_buffer(), 240 * 160 * 4).slice();
  // The result text is drawn in a second color on a plain background.
  const colors = new Set();
  for (let i = 0; i < frame.length; i += 4)
    colors.add(frame[i] << 16 | frame[i + 1] << 8 | frame[i + 2]);
  if (pngDir) {
    mkdirSync(pngDir, { recursive: true });
    writeFileSync(join(pngDir, rel.replace(/\//g, '_') + '.png'), png(240, 160, frame));
  }
  if (!checked) { console.log(`look  ${rel} (picture only; ${colors.size} colors)`); continue; }
  const result = regs[reg];
  const drawn = colors.size > 1;
  if (result === 0 && drawn) console.log(`pass  ${rel}`);
  else {
    failed++;
    console.log(`FAIL  ${rel}: ${drawn ? `first failing test ${result}` : 'no result drawn'} (pc ` +
      `${regs[15].toString(16)})`);
  }
}
console.log(failed ? `${failed} failed` : 'All checked GBA test ROMs passed');
process.exit(failed ? 1 : 0);
