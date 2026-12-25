// snes_test_roms.mjs — runs public SNES processor test programs, if they have
// been downloaded (they are not part of this project).
//
//   snes/gilyon/     https://github.com/gilyon/snes-tests (release zip, extracted)
//   snes/peterlemon/ https://github.com/PeterLemon/SNES (.sfc files)
//
// Each shows its verdict as text and stops at the first failure. The CRC of
// the final screen is compared with one that was looked at and says that
// everything passed.
//
// Usage: node tests/snes_test_roms.mjs [folder with snes/]
//        --share=0/8  every eighth program, from the first
//        --show prints every CRC (to add a program: look at its screen first)
import { setFlagsFromString } from 'node:v8';
setFlagsFromString('--no-concurrent-sparkplug');
import { existsSync, readFileSync, readdirSync, statSync } from 'node:fs';
import { join, relative } from 'node:path';
import { crc32 } from 'node:zlib';
import { fileURLToPath } from 'node:url';

const args = process.argv.slice(2), show = args.includes('--show');
const folder = join(args.find(a => !a.startsWith('--')) ||
  fileURLToPath(new URL('../../test-roms', import.meta.url)),
  'snes');
if (!existsSync(folder)) { console.log(`skipped: no ${folder}`); process.exit(0); }
const passed = JSON.parse(readFileSync(new URL('./snes_test_roms.json', import.meta.url), 'utf8'));
const module = new WebAssembly.Module(readFileSync(new URL('../player/cores/snes.wasm',
  import.meta.url)));
const walk = d => readdirSync(d).sort().flatMap(n => {
  const p = join(d, n);
  return statSync(p).isDirectory() ? walk(p) : n.endsWith('.sfc') ? [p] : [];
});
const [part, parts] = (args.find(a => a.startsWith('--share='))?.slice(8) ?? '0/1').split('/')
  .map(Number);
let good = 0, bad = 0, k = 0;
// Run each processor test for 15 seconds, and judge its screen.
for (const path of walk(folder)) {
  const name = relative(folder, path).replaceAll('\\', '/');
  if (!/^gilyon|\/CPUTest\/|\/GSUTest\/|\/BANK\//.test(name)) continue;
  if (k++ % parts !== part) continue;
  const rom = readFileSync(path), e = new WebAssembly.Instance(module, {}).exports;
  e._initialize?.();
  new Uint8Array(e.memory.buffer, e.emu_rom_buffer(rom.length), rom.length).set(rom);
  if (e.emu_load_rom(rom.length) !== 0) { console.log(`FAIL ${name}: refused`); bad++; continue; }
  for (let f = 0; f < 900; f++) e.emu_run_frame();
  const crc = crc32(new Uint8Array(e.memory.buffer, e.emu_video_buffer(),
    e.emu_video_pitch ? e.emu_video_pitch() * e.emu_video_height() : 512 * 4 * 224));
  if (show) console.log(`  "${name}": ${crc},`);
  else if (passed[name] === crc) good++;
  else {
    bad++;
    const why = name in passed ? 'the final screen differs' : 'not in snes_test_roms.json';
    console.log(`FAIL ${name}: ${why}`);
  }
}
if (!show) { console.log(`${good} programs pass, ${bad} fail`); process.exit(bad ? 1 : 0); }
