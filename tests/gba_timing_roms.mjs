// gba_timing_roms.mjs — runs public GBA timing test programs, if they have
// been downloaded (they are not part of this project).
//
//   gba/alyosha/      https://github.com/alyosha-tas/gba-tests
//   gba/nba-hw-test/  https://github.com/nba-emu/hw-test
//
// They were made on real consoles and are strict: many fail on most
// emulators. gba_timing_roms.json lists the ones that pass here, with the
// built-in BIOS and with a real one; those must keep passing.
//   alyosha: "All tests passed" starts further left than "Failed test n".
//   nba-hw-test: the CRC of the final screen, which was looked at.
//
// Usage: node tests/gba_timing_roms.mjs [folder with gba/] [--bios <file>]
//        [--share=0/8]  every eighth program, from the first
//        [--all]        runs everything, and prints the new lists
import { setFlagsFromString } from 'node:v8';
setFlagsFromString('--no-concurrent-sparkplug'); // see core_contract.mjs
import { existsSync, readFileSync, readdirSync, statSync } from 'node:fs';
import { join, relative } from 'node:path';
import { crc32 } from 'node:zlib';
import { fileURLToPath } from 'node:url';

const args = process.argv.slice(2), all = args.includes('--all');
const at = args.indexOf('--bios'), biosFile = at >= 0 ? args.splice(at, 2)[1] : null;
const [part, parts] = (args.find(a => a.startsWith('--share='))?.slice(8) ?? '0/1').split('/')
  .map(Number);
const folder = join(args.find(a => !a.startsWith('--')) ||
  fileURLToPath(new URL('../../test-roms', import.meta.url)),
  'gba');
if (!existsSync(join(folder, 'alyosha'))) {
  console.log(`skipped: no ${join(folder, 'alyosha')}`);
  process.exit(0);
}
const bios = biosFile && readFileSync(biosFile);
const lists = all ? null : JSON.parse(readFileSync(new URL('./gba_timing_roms.json',
  import.meta.url), 'utf8'))[bios
  ? 'bios' : 'built-in'];
const module = new WebAssembly.Module(readFileSync(new URL('../player/cores/gba.wasm',
  import.meta.url)));
const walk = d => !existsSync(d) ? [] : readdirSync(d).sort().flatMap(n => {
  const p = join(d, n);
  return statSync(p).isDirectory() ? walk(p) : n.endsWith('.gba') ? [p] : [];
});

// Runs a program for a while; its last picture, or null if refused.
function screen(path) {
  const e = new WebAssembly.Instance(module, {}).exports, rom = readFileSync(path);
  e._initialize?.();
  if (bios) {
    const p = e.emu_bios_buffer(bios.length);
    new Uint8Array(e.memory.buffer, p, bios.length).set(bios);
    if (e.emu_load_bios(bios.length)) throw new Error('The BIOS file was refused.');
  }
  const p = e.emu_rom_buffer(rom.length);
  new Uint8Array(e.memory.buffer, p, rom.length).set(rom);
  if (e.emu_load_rom(rom.length)) return null;
  for (let f = 0; f < (bios ? 420 : 120); f++) e.emu_run_frame();
  return new Uint32Array(e.memory.buffer, e.emu_video_buffer(), 240 * 160);
}
// The verdict's first letter: at x 56 "All tests passed", at 60 "Failed test".
function passed(v) {
  for (let x = 40; x < 59; x++)
    for (let y = 76; y < 84; y++) if (v[y * 240 + x] !== v[0]) return true;
  return false;
}

let k = 0, good = 0, bad = 0;
const found = {};
for (const path of [...walk(join(folder, 'alyosha')), ...walk(join(folder, 'nba-hw-test'))]) {
  const name = relative(folder, path).replaceAll('\\', '/');
  if (!all && !(name in lists)) continue;
  if (k++ % parts !== part) continue;
  const v = screen(path), text = name.startsWith('alyosha');
  const result = !v ? 'refused' : text ? passed(v)
    : crc32(new Uint8Array(v.buffer, v.byteOffset, v.byteLength));
  if (all) { if (result !== false) found[name] = result; }
  else if (result === lists[name]) good++;
  else { bad++; console.log(`FAIL ${name}${text ? '' : ': the final screen differs'}`); }
}
if (all) console.log(JSON.stringify(found, null, 2));
else {
  console.log(`${good} timing programs pass, ${bad} fail${bios ? ' (with a real BIOS)' : ''}`);
  process.exit(bad ? 1 : 0);
}
