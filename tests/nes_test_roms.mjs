// nes_test_roms.mjs — runs the public NES test programs and reads their verdicts.
//
// Usage: node tests/nes_test_roms.mjs <nes-test-roms folder> [filter] [--quiet] [--all]
//
// The collection is https://github.com/christopherpow/nes-test-roms; it isn't
// part of this project. A program reports through memory at $6000 (Blargg's
// protocol) or in words on the screen. --all also lists the programs that give
// no verdict a machine can read. It fails if a test outside KNOWN_FAILURES
// fails, or if a known failure passes.
import { setFlagsFromString } from 'node:v8';
setFlagsFromString('--no-concurrent-sparkplug');
import { readFileSync, readdirSync, statSync } from 'node:fs';
import { join, relative } from 'node:path';
import { fileURLToPath } from 'node:url';

const MMC3 = 'for another revision of the MMC3 chip';
const KNOWN_FAILURES = new Map([
  ['blargg_ppu_tests_2005.09.15b/power_up_palette.nes', 'the colors its author\'s own console ' +
    'started with'],
  ['mmc3_irq_tests/5.MMC3_rev_A.nes', MMC3],
  ['mmc3_test/6-MMC6.nes', 'for the MMC6, but its header says MMC3 (passes when it says MMC6)'],
  ['mmc3_test_2/rom_singles/6-MMC3_alt.nes', MMC3],
]);

const args = process.argv.slice(2), quiet = args.includes('--quiet'), all = args.includes('--all');
// --share=0/8: every eighth, from the first
const share = args.find(a => a.startsWith('--share='))?.slice(8).split('/').map(Number);
const [dir, filter = ''] = args.filter(a => !a.startsWith('--'));
if (!dir) {
  console.error('Usage: node tests/nes_test_roms.mjs <folder> [filter] [--quiet] [--all]');
  process.exit(2);
}
const module = new WebAssembly.Module(readFileSync(fileURLToPath(new URL('../player/cores/nes.wasm',
  import.meta.url))));
const walk = d => readdirSync(d).sort().flatMap(n => {
  const p = join(d, n);
  return statSync(p).isDirectory() ? walk(p) : /\.nes$/i.test(n) ? [p] : [];
});

// Runs one program for up to a minute: its verdict and its words.
function run(path) {
  const rom = readFileSync(path), e = new WebAssembly.Instance(module, {}).exports;
  e._initialize?.();
  new Uint8Array(e.memory.buffer, e.emu_rom_buffer(rom.length), rom.length).set(rom);
  // written for the European console
  if (/pal/i.test(path.split('/').slice(-2).join())) e.emu_set_region(2);
  if (e.emu_load_rom(rom.length) !== 0) return { verdict: 'refused', text: '' };
  const bytes = (p, n) => new Uint8Array(e.memory.buffer, p, n);
  // The words on screen: tile numbers are mostly ASCII in these programs.
  const screen = () => {
    const v = bytes(e.nes_get_vram_ptr(), 0x800), rows = [];
    for (let y = 0; y < 60; y++) {
      const at = (y >= 30 ? 0x400 : 0) + (y % 30) * 32;
      const row = String.fromCharCode(...v.slice(at, at + 32)
        .map(c => c >= 32 && c < 127 ? c : 32)).trim();
      if (row && !rows.includes(row)) rows.push(row);
    }
    return rows.join(' / ');
  };
  let resetAt = 0, status = 0, running = false;
  // Start runs its tests; $00 is then what failed
  const nestest = /nestest\.nes$/.test(path);
  for (let f = 1; f <= 60 * 60; f++) {
    if (nestest) e.emu_set_input(0, f > 60 && f < 66 ? 0x400 : 0);
    e.emu_run_frame();
    if (nestest && f === 600 && process.env.SHOW) console.log(screen());
    if (nestest && f === 600) return { verdict: /OK/.test(screen()) &&
      !/[0-9A-F]{2} --/.test(screen()) ? 'pass' : 'fail', text: screen() };
    if (nestest) continue;
    if (f % 10) continue;
    const p = e.emu_ram_find(0x6000);
    if (p) {
      const m = bytes(p, 0x400);
      if (m[1] === 0xDE && m[2] === 0xB0 && m[3] === 0x61) {
        status = m[0];
        if (status === 0x80) running = true;
        // $81 asks for a press of Reset, a moment later.
        else if (status === 0x81) {
          if (!resetAt) resetAt = f + 20;
          else if (f >= resetAt) { resetAt = 0; e.emu_reset(0); }
        }
        else if (running || f > 60) return { verdict: status ? 'fail' : 'pass',
          text: String.fromCharCode(...m.slice(4, m.indexOf(0, 4))).trim()
            .replace(/\s*\n\s*/g, ' / ') };
        continue;
      }
    }
    if (f % 60) continue;
    const t = screen();
    if (/\bfail|\berror\b/i.test(t)) return { verdict: 'fail', text: t };
    if (/\bpassed\b|all tests complete|\bok$/i.test(t) && f >= 300)
      return { verdict: 'pass', text: t };
    // the 2005 programs: a number, 1 for a pass
    const code = t.match(/^\$([0-9A-F]{2})(?: \/|$)/);
    if (code && f >= 300) return { verdict: code[1] === '01' ? 'pass' : 'fail', text: t };
    if (f >= 1800 && !running && !/test|\d+\/\d+/i.test(t)) break;
  }
  return { verdict: running ? 'fail' : 'none',
    text: (running ? 'never finished ' : '') + screen() };
}

// The folder itself or the one GitHub's ZIP puts inside it.
const inner = readdirSync(dir)
  .filter(n => /^nes-test-roms/.test(n) && statSync(join(dir, n)).isDirectory());
const root = inner.length === 1 ? join(dir, inner[0]) : dir;
let passed = 0, judged = 0, wrong = 0, n = 0;
for (const path of walk(root)) {
  const name = relative(root, path);
  if (!name.includes(filter) || share && n++ % share[1] !== share[0]) continue;
  const { verdict, text } = run(path);
  if (verdict === 'none' || verdict === 'refused') {
    if (all) console.log(`${verdict.padEnd(8)}${name}: ${text.slice(0, 160)}`);
    continue;
  }
  judged++;
  const known = KNOWN_FAILURES.has(name), ok = verdict === 'pass';
  if (ok) passed++;
  if (ok === known) wrong++;
  if (!ok || known || !quiet)
    console.log(`${ok ? known ? 'NOW OK' : 'pass' : known ? 'known' : 'FAIL'}  ` +
      `${name}${ok ? '' : ': ' + (known ? KNOWN_FAILURES.get(name) : text.slice(0, 300))}`);
}
console.log(`${passed} of ${judged} NES test programs ` +
  `pass${wrong ? `; ${wrong} not as expected` : ''}`);
process.exit(wrong ? 1 : 0);
