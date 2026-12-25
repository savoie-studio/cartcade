// gb_models.mjs — checks the Game Boy core's console choice and boot files.
//
// Usage: node tests/gb_models.mjs <game-boy-test-roms folder>
//          [--old-core <gb.wasm>] [--boot <folder>]
//
// Each console must start games in the documented state (mooneye's tests
// for the Color and Advance), monochrome games must run in the Color's
// compatibility mode, and save states must stay on their console.
// --old-core: a build from before the choice existed, whose states must
// still load. --boot: a folder (with subfolders) of the user's own boot
// files: each of Nintendo's must start games in the same state as the core
// does without it. None is part of this project.
// Node 26 can hang on exit without this (see core_contract.mjs).
import { setFlagsFromString } from 'node:v8';
setFlagsFromString('--no-concurrent-sparkplug');
import { existsSync, readFileSync, readdirSync } from 'node:fs';
import { join } from 'node:path';
import assert from 'node:assert/strict';
import { Core } from '../player/js/core.js';

const args = process.argv.slice(2);
const option = name => {
  const i = args.indexOf(name);
  return i < 0 ? null : args.splice(i, 2)[1];
};
const oldCore = option('--old-core'), bootDir = option('--boot');
const root = join(args[0], 'mooneye-test-suite');
const compile = path => new WebAssembly.Module(readFileSync(path));
const module = compile(new URL('../player/cores/gb.wasm', import.meta.url));
const AUTO = 0, DMG = 1, CGB = 2, AGB = 3;

// A core of one console, with boot files if any, running a ROM.
function start(rom, model, boots = [], from = module) {
  const core = new Core(new WebAssembly.Instance(from, {}).exports);
  for (const b of boots) core.loadBios(b);
  core.setModel(model);
  core.loadRom(rom);
  return core;
}
// Runs one of mooneye's tests, which send 3 5 8 13 21 34 on the link port when
// they pass and six times 42h when they fail.
function mooneye(file, model, boots) {
  const core = start(new Uint8Array(readFileSync(join(root, file))), model, boots);
  for (let f = 0; f < 700; f++) {
    core.runFrame();
    const n = core.e.gb_debug_serial_len();
    if (n < 6) continue;
    const tail = [...new Uint8Array(core.e.memory.buffer, core.e.gb_debug_serial(), n)].slice(-6)
      .join();
    if (tail === '3,5,8,13,21,34') return true;
    if (tail === '66,66,66,66,66,66') return false;
  }
  return false;
}
// The processor's registers, as text to compare.
const regs = core => Buffer.from(new Uint8Array(core.e.memory.buffer, core.e.gb_debug_regs(), 12))
  .toString('hex');

// ---- each console's starting state
for (const [file, model] of [
  ['acceptance/boot_regs-dmgABC.gb', DMG], ['acceptance/boot_div-dmgABCmgb.gb', DMG],
  ['acceptance/boot_hwio-dmgABCmgb.gb', DMG],
  ['misc/boot_regs-cgb.gb', CGB], ['misc/boot_div-cgbABCDE.gb', CGB], ['misc/boot_hwio-C.gb', CGB],
  ['misc/bits/unused_hwio-C.gb', CGB],
  ['misc/boot_regs-A.gb', AGB], ['misc/boot_div-A.gb', AGB], ['misc/boot_hwio-C.gb', AGB],
]) assert.ok(mooneye(file, model), `${file} on console ${model}`);

// ---- compatibility mode: colors, but no Color features
const mono = new Uint8Array(readFileSync(join(args[0], 'dmg-acid2/dmg-acid2.gb')));
const color = new Uint8Array(readFileSync(join(args[0], 'cgb-acid2/cgb-acid2.gbc')));
// The colors on screen after a second.
const picture = (rom, model, frames = 60) => {
  const core = start(rom, model);
  for (let f = 0; f < frames; f++) core.runFrame();
  const v = core.video(), out = [];
  for (let i = 0; i < 160 * 144; i++)
    out.push(v.data[i * 4] << 16 | v.data[i * 4 + 1] << 8 | v.data[i * 4 + 2]);
  return out;
};
const gray = p => p.every(c => (c >> 16) === (c & 255) && (c >> 8 & 255) === (c & 255));
const onDmg = picture(mono, AUTO), onCgb = picture(mono, CGB);
assert.ok(gray(onDmg) && !gray(onCgb));
assert.deepEqual(picture(mono, DMG), onDmg);
assert.deepEqual(picture(mono, AGB), onCgb);
// The same picture in other colors: every color stands for one gray.
const map = new Map();
onCgb.forEach((c, i) => {
  if (!map.has(c)) map.set(c, onDmg[i]);
  assert.equal(map.get(c), onDmg[i], 'the pictures differ in more than color');
});
assert.deepEqual(picture(color, AUTO), picture(color, CGB));

// ---- save states stay on their console
const run = (core, n) => { for (let i = 0; i < n; i++) core.runFrame(); return core; };
const state = run(start(mono, DMG), 30).saveState();
start(mono, AUTO).loadState(state);
assert.throws(() => start(mono, CGB).loadState(state), /running on a Game Boy\./);
assert.throws(() => start(mono, DMG).loadState(run(start(mono, AGB), 30).saveState()),
  /Game Boy Advance/);
const switched = start(mono, DMG);          // a power cycle takes the new choice
switched.setModel(CGB); switched.reset(true);
assert.deepEqual(run(switched, 40).saveState(), run(start(mono, CGB), 40).saveState());
if (oldCore) for (const rom of [mono, color]) {
  const old = run(start(rom, AUTO, [], compile(oldCore)), 90), now = start(rom, AUTO);
  now.loadState(old.saveState());
  run(old, 60); run(now, 60);
  assert.deepEqual(Buffer.from(now.video().data), Buffer.from(old.video().data),
    'an older state ran on differently');
}

// ---- boot files. A made-up one that only counts to 5 in B and hands over.
const boot = new Uint8Array(256);
boot.set([0x31, 0xFE, 0xFF, 0x06, 0x05]); boot.set([0x3E, 0x77, 0xE0, 0x50], 0xFC);
const hand = start(mono, DMG, [boot]);
assert.equal(hand.e.gb_debug_step_to(0x100, 1000), 1);
assert.equal(regs(hand).slice(0, 6), '770005');
const early = start(mono, DMG, [boot]).saveState();     // still inside the boot file
start(mono, DMG, [boot]).loadState(early);
assert.throws(() => start(mono, DMG).loadState(early), /during startup/);
// past it, the file doesn't matter
start(mono, DMG).loadState(run(start(mono, DMG, [boot]), 30).saveState());
// no logo: a real console would stop, so it is skipped
const broken = mono.slice(); broken[0x110] ^= 1;
assert.equal(regs(start(broken, DMG, [boot])).slice(-4), '0001');
for (const [bytes, why] of [[new Uint8Array(100), /256 bytes/],
    [new Uint8Array(256), /isn't a Game Boy boot file/]])
  assert.throws(() => start(mono, DMG, [bytes]), why);
console.log('PASS  Game Boy consoles: starting states, compatibility mode, save states, ' +
  'boot files');

// ---- the user's own boot files
if (bootDir && existsSync(bootDir)) {
  const files = readdirSync(bootDir, { recursive: true }).filter(f => /\.bin$/i.test(f))
    .map(f => [f, readFileSync(join(bootDir, f))])
      .filter(([, b]) => b.length === 256 || b.length === 2304);
  let n = 0;
  for (const [name, bytes] of files) {
    const probe = new Core(new WebAssembly.Instance(module, {}).exports);
    let label;
    // Super Game Boy files
    try { label = probe.loadBios(new Uint8Array(bytes)); } catch { continue; }
    if (!label.endsWith('(Nintendo)')) continue;
    const model = /Advance/.test(label) ? AGB : /Color/.test(label) ? CGB : DMG;
    for (const rom of [mono, color]) {
      const core = start(rom, model, [new Uint8Array(bytes)]);
      // a test ROM without the logo
      if (regs(core).slice(-4) !== '0000') { assert.equal(rom, color); continue; }
      assert.equal(core.e.gb_debug_step_to(0x100, 4e6), 1, `${name} didn't finish`);
      assert.equal(regs(core), regs(start(rom, model)), `${name} leaves other register values`);
    }
    n++;
  }
  console.log(`PASS  your boot files: ${n} checked`);
}
