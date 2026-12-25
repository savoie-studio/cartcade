// gb_test_roms.mjs — runs the public Game Boy test-ROM suites against the
// Game Boy core and reports which pass.
//
//   node tests/gb_test_roms.mjs <game-boy-test-roms folder> [filter] [--verbose]
//
// The folder is the unpacked game-boy-test-roms collection
// (https://github.com/c-sp/game-boy-test-roms, MIT). It isn't part of this
// project. A test passes when:
//   - Blargg: it prints "Passed" on the link port, and, where the collection
//     has an expected screenshot, the screen matches it;
//   - Mooneye: it sends 3 5 8 13 21 34 on the link port;
//   - screenshot tests: the screen matches exactly;
//   - AGE tests: B C D E H L hold 3 5 8 13 21 34 when LD B,B runs.
// Tests in KNOWN_FAILURES are expected to fail (see cores/gb/README.md).
// The exit code is 1 if any other test fails, or a known failure passes
// (so the list gets updated).
// The core runs games without the Color flag as a monochrome Game Boy, so
// only tests valid on that model (or for Color games, on a Color) are run.

// Node 26 can deadlock on exit while V8's background baseline compiler waits
// for a garbage collection (seen in this project: a finished test hung for
// over 10 minutes). Compiling on the main thread avoids it.
import { setFlagsFromString } from 'node:v8';
setFlagsFromString('--no-concurrent-sparkplug');
import { readFileSync, existsSync } from 'node:fs';
import { join } from 'node:path';
import { inflateSync } from 'node:zlib';

const args = process.argv.slice(2);
const verbose = args.includes('--verbose');
const quiet = args.includes('--quiet');   // print only failures
const [root, filter] = args.filter(a => !a.startsWith('--'));
if (!root) {
  console.error('usage: node tests/gb_test_roms.mjs <game-boy-test-roms folder> [filter] ' +
    '[--verbose] [--quiet]');
  process.exit(2);
}
const wasmPath = new URL('../player/cores/gb.wasm', import.meta.url);
const module = new WebAssembly.Module(readFileSync(wasmPath));
const FPS = 4194304 / 70224;

// Fails today, and why (details in cores/gb/README.md):
//   dmg_sound 09, 10, 12   monochrome wave-RAM access while the channel plays
//   oam_bug                monochrome OAM corruption bug, not emulated
//   mealybug m3_*, cgb-acid-hell, strikethrough
//                          register changes partway along a line that show a
//                          few pixels off
//   age                    revision-specific timing (window and sprite
//                          mode-3 lengths, Color line 153, speed switching)
const KNOWN_FAILURES = new Set([
  "blargg/dmg_sound/dmg_sound.gb",
  "blargg/oam_bug/oam_bug.gb",
  "cgb-acid-hell/cgb-acid-hell.gbc",
  "strikethrough/strikethrough.gb",
  "mealybug-tearoom-tests/ppu/m3_lcdc_bg_en_change.gb",
  "mealybug-tearoom-tests/ppu/m3_lcdc_obj_en_change.gb",
  "mealybug-tearoom-tests/ppu/m3_lcdc_obj_en_change_variant.gb",
  "mealybug-tearoom-tests/ppu/m3_lcdc_obj_size_change.gb",
  "mealybug-tearoom-tests/ppu/m3_lcdc_obj_size_change_scx.gb",
  "mealybug-tearoom-tests/ppu/m3_lcdc_win_en_change_multiple_wx.gb",
  "mealybug-tearoom-tests/ppu/m3_scx_high_5_bits.gb",
  "mealybug-tearoom-tests/ppu/m3_window_timing_wx_0.gb",
  "age-test-roms/halt/halt-m0-interrupt-dmgC-cgbBCE.gb",
  "age-test-roms/lcd-align-ly/lcd-align-ly-cgbE.gb",
  "age-test-roms/ly/ly-cgbE.gb",
  "age-test-roms/oam/oam-read-cgbE.gb",
  "age-test-roms/oam/oam-write-cgbBCE.gb",
  "age-test-roms/speed-switch/caution/spsw-interrupts-cgbE.gb",
  "age-test-roms/speed-switch/spsw-ch2-lc-delay-cgbBCE.gb",
  "age-test-roms/speed-switch/spsw-mode0-cgbBCE.gb",
  "age-test-roms/speed-switch/spsw-stop-prefetch-cgbBCE.gb",
  "age-test-roms/speed-switch/spsw-tima-cgbE.gb",
  "age-test-roms/stat-interrupt/stat-int-dmgC-cgbBCE.gb",
  "age-test-roms/stat-mode-sprites/stat-mode-sprites-dmgC-cgbBCE.gb",
  "age-test-roms/stat-mode-sprites/stat-mode-sprites-ds-cgbBCE.gb",
  "age-test-roms/stat-mode-window/stat-mode-window-cgbBCE.gb",
  "age-test-roms/stat-mode-window/stat-mode-window-dmgC.gb",
  "age-test-roms/stat-mode-window/stat-mode-window-ds-cgbBCE.gb",
  "age-test-roms/stat-mode/stat-mode-cgbE.gb",
  "age-test-roms/stat-mode/stat-mode-ds-cgbBCE.gb",
  "age-test-roms/vram/vram-read-cgbBCE.gb",
]);

// ---- Tests ---------------------------------------------------------------

const tests = [];
const blargg = (rom, seconds, png) => tests.push({ suite: 'blargg', rom: `blargg/${rom}`, seconds,
  png: png && `blargg/${png}`, kind: 'blargg' });
blargg('cpu_instrs/cpu_instrs.gb', 55, 'cpu_instrs/cpu_instrs-dmg-cgb.png');
blargg('instr_timing/instr_timing.gb', 2, 'instr_timing/instr_timing-dmg-cgb.png');
blargg('mem_timing/mem_timing.gb', 4, 'mem_timing/mem_timing-dmg-cgb.png');
// These newer Blargg tests report only on screen.
tests.push({ suite: 'blargg', rom: 'blargg/mem_timing-2/mem_timing.gb', seconds: 5,
  png: 'blargg/mem_timing-2/mem_timing-dmg-cgb.png', kind: 'screen' });
tests.push({ suite: 'blargg', rom: 'blargg/halt_bug.gb', seconds: 3,
  png: 'blargg/halt_bug-dmg-cgb.png',
  kind: 'screen' });
tests.push({ suite: 'blargg', rom: 'blargg/dmg_sound/dmg_sound.gb', seconds: 36,
  png: 'blargg/dmg_sound/dmg_sound-dmg.png', kind: 'screen' });
tests.push({ suite: 'blargg', rom: 'blargg/oam_bug/oam_bug.gb', seconds: 21,
  png: 'blargg/oam_bug/oam_bug-dmg.png',
  kind: 'screen' });
tests.push({ suite: 'acid2', rom: 'dmg-acid2/dmg-acid2.gb', seconds: 1,
  png: 'dmg-acid2/dmg-acid2-dmg.png',
  kind: 'screen' });
tests.push({ suite: 'acid2', rom: 'cgb-acid2/cgb-acid2.gbc', seconds: 1,
  png: 'cgb-acid2/cgb-acid2.png', kind: 'screen' });

// Mooneye: only tests that a DMG revision C passes.
const mooneye = [
  'acceptance', 'acceptance/bits', 'acceptance/instr', 'acceptance/interrupts',
  'acceptance/oam_dma', 'acceptance/ppu', 'acceptance/serial', 'acceptance/timer',
  'emulator-only/mbc1', 'emulator-only/mbc2', 'emulator-only/mbc5',
];
import { readdirSync } from 'node:fs';
// Whether a test is for our monochrome model, by the models in its file name.
function dmgCompatible(name) {
  const m = /-([A-Za-z0-9]+)\.gb$/.exec(name);
  if (!m) return true;
  const tag = m[1];
  if (/^dmg/.test(tag)) return /dmgABC/.test(tag);           // dmgABC, dmgABCmgb
  if (/^(mgb|sgb|sgb2|cgb|agb|ags)/.test(tag)) return false;
  return /G/.test(tag);                                       // GS, G: all monochrome models
}
for (const dir of mooneye) {
  for (const f of readdirSync(join(root, 'mooneye-test-suite', dir)).sort()) {
    if (!f.endsWith('.gb') || !dmgCompatible(f)) continue;
    tests.push({ suite: 'mooneye', rom: `mooneye-test-suite/${dir}/${f}`,
      seconds: dir.startsWith('emulator-only') ? 10 : 20, kind: 'mooneye' });
  }
}

// Screenshot suites: the expected image is chosen by the model the core runs
// the ROM on (Color hardware if the header has the Color flag, otherwise
// monochrome). They finish on LD B,B or after `seconds`.
function headerIsColor(path) { return (readFileSync(join(root, path))[0x143] & 0x80) !== 0; }
function expectedPng(dir, base, color) {
  const pngs = readdirSync(join(root, dir)).filter(f => f.endsWith('.png') && f.startsWith(base));
  const exact = pngs.find(f => f === base + '.png');
  const tag = f => f.slice(base.length, -4).toLowerCase();
  const prefs = color ? ['_cgb_d', '-cgb', 'cgb-dmg', 'dmg-cgb', 'cgbbce', '_cgb_c', 'cgb']
                      : ['_dmg_blob', '-dmgc', '-dmg', 'dmg-cgb', 'cgb-dmg', 'dmg'];
  for (const p of prefs) {
    const f = pngs.find(x => tag(x).includes(p));
    if (f) return `${dir}/${f}`;
  }
  return exact ? `${dir}/${exact}` : null;
}
// Adds every ROM in a folder that has an expected picture.
function addScreenSuite(suite, dir, seconds, filterFn = () => true) {
  const walk = d => readdirSync(join(root, d), { withFileTypes: true }).flatMap(e =>
    e.isDirectory() ? walk(`${d}/${e.name}`) : /\.gbc?$/.test(e.name) ? [`${d}/${e.name}`] : []);
  for (const rom of walk(dir).sort()) {
    const color = headerIsColor(rom);
    const slash = rom.lastIndexOf('/');
    const png = expectedPng(rom.slice(0, slash), rom.slice(slash + 1).replace(/\.gbc?$/, ''),
      color);
    if (!png || !filterFn(rom, color)) continue;
    tests.push({ suite, rom, seconds, png, kind: 'screen', color });
  }
}
addScreenSuite('cgb-acid-hell', 'cgb-acid-hell', 2);
addScreenSuite('scribbltests', 'scribbltests', 1, r => !r.includes('statcount/statcount.gb'));
addScreenSuite('turtle-tests', 'turtle-tests', 1);
addScreenSuite('strikethrough', 'strikethrough', 1);
// needs button presses
addScreenSuite('little-things', 'little-things-gb', 1, r => !r.includes('tellinglys'));
addScreenSuite('mbc3-tester', 'mbc3-tester', 1);
addScreenSuite('mealybug', 'mealybug-tearoom-tests', 3);
// rtc3test: pick a menu entry (Down presses), press A, let the timed tests run.
// It has no "finished" signal, so it runs for the full time.
// Its header marks it Color-compatible, so it runs on Color hardware here.
for (const [i, name] of ['basic-tests', 'range-tests', 'sub-second-writes'].entries()) {
  const color = headerIsColor('rtc3test/rtc3test.gb');
  tests.push({ suite: 'rtc3test', rom: 'rtc3test/rtc3test.gb', name, seconds: [20, 20, 30][i],
    kind: 'screen', color,
               png: `rtc3test/rtc3test-${name}-${color ? 'cgb' : 'dmg'}.png`, fullRun: true,
                 input: menuInput(i) });
}

// Buttons per frame: 1 s idle, then `downs` taps of Down, then a tap of A.
function menuInput(downs) {
  return f => {
    const t = f - 60;
    if (t < 0) return 0;
    const tap = Math.floor(t / 12), held = t % 12 < 6;
    if (tap < downs) return held ? 2 : 0;
    return tap === downs && held ? 16 : 0;
  };
}
// age-test-roms: Fibonacci registers on LD B,B; run those for this model.
for (const rom of (function walk(d) { return readdirSync(join(root, d), { withFileTypes: true })
    .flatMap(e =>
      e.isDirectory() ? walk(`${d}/${e.name}`) : e.name.endsWith('.gb') ? [`${d}/${e.name}`] : []);
    })('age-test-roms').sort()) {
  const color = headerIsColor(rom);
  const tag = /-([A-Za-z0-9]+)\.gb$/.exec(rom)?.[1] ?? '';
  // our Color model: a CGB E-like revision
  if (color ? !/cgb[A-Z]*[E]/.test(tag) : !/dmgC/.test(tag)) continue;
  if (existsSync(join(root, rom.replace(/\.gb$/, '.png')))) continue;
  tests.push({ suite: 'age', rom, seconds: 5, kind: 'fib', color });
}

// ---- PNG decoding (8-bit, non-interlaced) -------------------------------

function decodePng(buf) {
  let pos = 8, width = 0, height = 0, colorType = 0, depth = 0;
  const idat = [];
  let palette = null;
  while (pos < buf.length) {
    const len = buf.readUInt32BE(pos);
    const type = buf.toString('latin1', pos + 4, pos + 8);
    const data = buf.subarray(pos + 8, pos + 8 + len);
    if (type === 'IHDR') {
      width = data.readUInt32BE(0);
      height = data.readUInt32BE(4);
      depth = data[8];
      colorType = data[9];
      if (data[12]) throw new Error('interlaced PNG');
    }
    else if (type === 'PLTE') palette = data;
    else if (type === 'IDAT') idat.push(data);
    pos += 12 + len;
  }
  const channels = { 0: 1, 2: 3, 3: 1, 4: 2, 6: 4 }[colorType];
  if (depth > 8 || (depth < 8 && channels !== 1))
    throw new Error(`PNG bit depth ${depth} not supported`);
  const raw = inflateSync(Buffer.concat(idat));
  const stride = Math.ceil(width * channels * depth / 8);
  const bpp = Math.max(1, channels * depth / 8);
  // One palette index or gray, for pictures with less than 8 bits a dot.
  const sample = (row, x) => depth === 8 ? row[x]
    : (row[(x * depth) >> 3] >> (8 - depth - ((x * depth) & 7))) & ((1 << depth) - 1);
  const out = new Uint8Array(width * height * 3);
  let prev = new Uint8Array(stride), cur = new Uint8Array(stride);
  for (let y = 0; y < height; y++) {
    const f = raw[y * (stride + 1)];
    const line = raw.subarray(y * (stride + 1) + 1, (y + 1) * (stride + 1));
    for (let i = 0; i < stride; i++) {
      const a = i >= bpp ? cur[i - bpp] : 0, b = prev[i], c = i >= bpp ? prev[i - bpp] : 0;
      let v = line[i];
      // Undo the row's filter: left, above, average or Paeth, as PNG defines
      // them.
      if (f === 1) v += a; else if (f === 2) v += b; else if (f === 3) v += (a + b) >> 1;
      else if (f === 4) {
        const p = a + b - c, pa = Math.abs(p - a), pb = Math.abs(p - b), pc = Math.abs(p - c);
        v += pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
      }
      cur[i] = v & 255;
    }
    for (let x = 0; x < width; x++) {
      let r, g, b;
      if (colorType === 3) {
        const k = sample(cur, x) * 3;
        r = palette[k];
        g = palette[k + 1];
        b = palette[k + 2];
      }
      else if (channels === 1) { r = g = b = sample(cur, x) * 255 / ((1 << depth) - 1); }
      else if (channels === 2) { r = g = b = cur[x * 2]; }
      else { r = cur[x * channels]; g = cur[x * channels + 1]; b = cur[x * channels + 2]; }
      out.set([r, g, b], (y * width + x) * 3);
    }
    [prev, cur] = [cur, prev];
  }
  return { width, height, rgb: out };
}

// ---- Running -------------------------------------------------------------

// Runs one test and returns whether it passed, and why not.
function run(test) {
  const inst = new WebAssembly.Instance(module, {});
  const e = inst.exports;
  const mem = () => new Uint8Array(e.memory.buffer);
  const rom = readFileSync(join(root, test.rom));
  const ptr = e.emu_rom_buffer(rom.length);
  if (!ptr) return { ok: false, detail: 'rom_buffer failed' };
  mem().set(rom, ptr);
  if (e.emu_load_rom(rom.length) !== 0) {
    const p = e.emu_error();
    const m = mem();
    let s = '';
    for (let i = p; m[i]; i++) s += String.fromCharCode(m[i]);
    return { ok: false, detail: `load failed: ${s}` };
  }
  const serial = () => {
    const p = e.gb_debug_serial(), n = e.gb_debug_serial_len();
    return mem().slice(p, p + n);
  };
  const frames = Math.ceil(test.seconds * FPS);
  let text = '', result = null;
  for (let f = 0; f < frames; f++) {
    if (test.input) e.emu_set_input(0, test.input(f));
    e.emu_run_frame();
    if (test.fullRun) continue;
    if (f % 30 !== 29 && !((test.kind === 'screen' || test.kind === 'fib') &&
      test.suite !== 'blargg' &&
      test.suite !== 'acid2')) continue;
    const s = serial();
    if (test.kind === 'mooneye' && s.length >= 6) {
      // The result is the last 6 bytes sent (a test may use
      // the port itself first).
      const tail = Array.from(s.slice(-6));
      const pass = [3, 5, 8, 13, 21, 34].every((v, i) => tail[i] === v);
      if (pass || tail.every(v => v === 0x42)) { result = pass; text = tail.join(' '); break; }
    }
    if ((test.kind === 'screen' || test.kind === 'fib') && test.suite !== 'blargg' &&
        test.suite !== 'acid2' &&
        e.gb_debug_finished()) {
      if (test.kind === 'fib') {
        const r = new Uint8Array(e.memory.buffer, e.gb_debug_finish_regs(), 6);
        result = [3, 5, 8, 13, 21, 34].every((v, i) => r[i] === v);
        text = Array.from(r).join(' ');
      }
      break;
    }
    if (test.kind === 'blargg') {
      text = Buffer.from(s).toString('latin1');
      if (/Passed/.test(text) || /Failed/.test(text)) {
        result = /Passed/.test(text) && !/Failed/.test(text);
        // Let the screen settle before comparing it.
        for (let k = 0; k < 30; k++) e.emu_run_frame();
        break;
      }
    }
  }
  // Compare the screen with the expected picture, dot by dot.
  let screen = null;
  if (test.png && existsSync(join(root, test.png))) {
    const png = decodePng(readFileSync(join(root, test.png)));
    const fb = mem().slice(e.emu_video_buffer(), e.emu_video_buffer() + 160 * 144 * 4);
    let diff = 0;
    for (let i = 0; i < 160 * 144; i++) {
      if (fb[i * 4] !== png.rgb[i * 3] || fb[i * 4 + 1] !== png.rgb[i * 3 + 1] ||
        fb[i * 4 + 2] !== png.rgb[i * 3 + 2]) diff++;
    }
    screen = diff;
  }
  let ok;
  if (test.kind === 'screen') ok = screen === 0;
  else if (test.kind === 'blargg') ok = result === true && (screen === null || screen === 0);
  else ok = result === true;
  let detail = '';
  if (test.kind === 'blargg')
    detail = result === null ? 'no result printed' : text.trim().split('\n')
    .filter(l => /Failed|Passed|^\d\d:/.test(l)).slice(-4).join(' | ');
  if (test.kind === 'fib')
    detail = result === null ? 'did not finish' : (result ? '' : `got ${text}`);
  if (test.kind === 'mooneye')
    detail = result === null ? 'did not finish' : (result ? '' : `got ${text}`);
  if (screen !== null && screen !== 0) detail += ` (screen differs in ${screen} pixels)`;
  if (verbose && test.kind === 'blargg') detail += '\n' + text;
  return { ok, detail };
}

// ---- Results -------------------------------------------------------------

let pass = 0, total = 0, unexpected = 0;
const bySuite = {};
for (const t of tests) {
  if (filter && !t.rom.includes(filter)) continue;
  const r = run(t);
  total++; if (r.ok) pass++;
  bySuite[t.suite] ??= [0, 0];
  bySuite[t.suite][1]++; if (r.ok) bySuite[t.suite][0]++;
  const known = KNOWN_FAILURES.has(t.rom);
  if (r.ok === known) unexpected++;
  const label = r.ok ? (known ? 'PASS (was a known failure: update the list)' : 'PASS')
    : (known ? 'fail (known)' : 'FAIL');
  if (!quiet || !r.ok || known)
    console.log(`${label}  ${t.rom}${t.name ? ` (${t.name})` : ''}${t.color ? ' [Color]' : ''}` +
      (r.detail ? '  — ' + r.detail : ''));
}
console.log('');
for (const [s, [p, n]] of Object.entries(bySuite)) console.log(`${s}: ${p}/${n}`);
console.log(`total: ${pass}/${total}, ` +
  (unexpected ? `${unexpected} unexpected result(s)` : 'all as expected'));
process.exitCode = unexpected ? 1 : 0;
