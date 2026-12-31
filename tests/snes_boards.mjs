// snes_boards.mjs — checks two things a Super Nintendo cartridge's header
// decides: where the save memory of the largest layout (ExHiROM) is, and which
// chip SD Gundam GX has.
//
// Usage: node tests/snes_boards.mjs <snes.wasm>
//
// The cartridges are small and original.
import { setFlagsFromString } from 'node:v8';
setFlagsFromString('--no-concurrent-sparkplug');   // see core_contract.mjs
import { readFileSync } from 'node:fs';
import { Core } from '../player/js/core.js';

const wasmPath = process.argv[2];
if (!wasmPath) { console.error('Usage: node tests/snes_boards.mjs <snes.wasm>'); process.exit(2); }
const module = new WebAssembly.Module(readFileSync(wasmPath));

let failures = 0;
function check(ok, what, detail = '') {
  if (!ok) failures++;
  console.log(`${ok ? 'ok  ' : 'FAIL'}  ${what}${!ok && detail ? ' — ' + detail : ''}`);
}

// A cartridge of `size` bytes with its header at `at`, and `code` at $8000 of
// the 64 KiB (or 32 KiB) that the header ends.
function cartridge({ size, at, map, type, ramKb, title, code }) {
  const rom = new Uint8Array(size);
  rom.fill(0x20, at, at + 21);
  rom.set(title, at);
  rom.set([map, type, 12, ramKb, 0, 0x33, 0, 0xFF, 0xFF, 0, 0], at + 21);
  rom.set([0x00, 0x80], at + 0x3C);
  rom.set(code, at - 0x7FC0);
  return rom;
}
function load(rom) {
  const core = new Core(new WebAssembly.Instance(module, {}).exports);
  core.loadRom(rom);
  return core;
}
const text = (s) => [...s].map((c) => c.charCodeAt(0));

{
  const core = load(cartridge({ size: 0x600000, at: 0x40FFC0, map: 0x35, type: 2, ramKb: 3,
    title: text('LARGEST LAYOUT'), code: [
      0x78, 0xA9, 0x5A, 0x8F, 0x00, 0x60, 0x30,     // sei, $5A to $30:6000
      0xAF, 0x00, 0x60, 0xB0, 0x1A,                 // $B0:6000 plus 1
      0x8F, 0x01, 0x60, 0xA0,                       // to $A0:6001
      0xAF, 0x01, 0x60, 0x20, 0x1A,                 // $20:6001 plus 1
      0x8F, 0x02, 0x60, 0x3F,                       // to $3F:6002 (another 8 KiB, so the same)
      0x80, 0xFE] }));
  for (let i = 0; i < 4; i++) core.runFrame();
  const save = core.saveRam();
  check(save?.length === 0x2000, 'ExHiROM: an 8 KiB save', `${save?.length}`);
  check(`${[...save.slice(0, 3)]}` === `${[0x5A, 0x5B, 0x5C]}`,
    'ExHiROM: the save is in both halves of the banks', `${[...save.slice(0, 3)]}`);
}
{
  const dsp = (title) => cartridge({ size: 0x100000, at: 0x7FC0, map: 0x30, type: 5, ramKb: 3,
    title, code: [0x80, 0xFE] });
  let message = '';
  // SD, GANDAMU in half-width katakana, GX
  try { load(dsp([0x53, 0x44, 0xB6, 0xDE, 0xDD, 0xC0, 0xDE, 0xD1, 0x47, 0x58])); }
  catch (e) { message = e.message; }
  check(/DSP-3 firmware/.test(message), 'SD Gundam GX asks for the DSP-3', message || 'it loaded');
  load(dsp(text('ANOTHER GAME')));
  check(true, 'another game with a DSP runs without a file');
}
console.log(failures ? `${failures} failed` : 'SNES boards: all passed');
process.exit(failures ? 1 : 0);
