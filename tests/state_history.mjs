// state_history.mjs — checks that save states outlive changes to the cores.
//
// 1. Sample states kept in tests/states/ (made by earlier versions of the
//    cores, with the small cartridges of state_samples.mjs) load, with every
//    value where it belongs, and the game goes on.
// 2. Values that change type are converted, and refused if they don't fit.
//    Damaged layouts never crash a core.
// 3. Copies of the cores are built with their saved structs rearranged:
//    every list of values reversed, values added, widened and renamed. They
//    must load today's states and go on exactly as today's cores do, and
//    today's cores must load theirs.
//
// Usage: node tests/state_history.mjs             (needs ./build.sh's Zig)
//        node tests/state_history.mjs --record <label> [sample]
//   --record keeps states from the cores as they are now, as
//   tests/states/<sample>.<label>.mstate.gz. Do it before a change to what a
//   core saves; never replace a state that is there.
// Node 26 can hang on exit without this (see core_contract.mjs).
import { setFlagsFromString } from 'node:v8';
setFlagsFromString('--no-concurrent-sparkplug');
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { cpSync, existsSync, mkdtempSync, readFileSync, readdirSync, rmSync, symlinkSync,
  writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { gunzipSync, gzipSync } from 'node:zlib';
import { Core } from '../player/js/core.js';
import { samples } from './state_samples.mjs';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const states = join(root, 'tests/states');
const all = samples();

// A core with a sample's cartridge; `folder` holds the build to use.
async function boot(sample, folder = root) {
  const { instance } = await WebAssembly.instantiate(readFileSync(join(folder, 'player/cores',
    `${sample.core}.wasm`)), {});
  instance.exports._initialize?.();
  const core = new Core(instance.exports);
  core.loadRom(sample.rom);
  return core;
}
// Plays with a fixed pattern of buttons, so every run is the same.
function run(core, frames) {
  for (let i = 0; i < frames; i++) {
    core.setInput(0, i % 20 < 10 ? 0x10 : 0x801);
    core.runFrame();
  }
}

// ---- reading states ----

// A state's parts, after its 20-byte header: a 4-letter tag, a length and data.
function chunks(state) {
  const v = new DataView(state.buffer, state.byteOffset, state.byteLength), out = [];
  for (let p = 20; p < state.length;) {
    const len = v.getUint32(p + 4, true);
    out.push({ tag: String.fromCharCode(...state.subarray(p, p + 4)),
      data: state.subarray(p + 8, p + 8 + len) });
    p += 8 + (len + 3 & ~3);
  }
  return out;
}
// The layouts of states made before states carried their own
// (state_layout_base.txt): tag -> its lines.
const baseText = core => new Map(readFileSync(join(root, 'cores', core, 'state_layout_base.txt'),
  'utf8')
  .split(/^(?=\[.{4}\]$)/m).slice(1)
  .map(part => [part.slice(1, 5), part.slice(7)]));

// Every value of a state: "GB  apu.nr50" -> its bytes, as text.
function values(state, core) {
  const list = chunks(state), out = new Map(), layouts = baseText(core);
  for (const c of list) if (c.tag === 'LAYO')
    layouts.set(String.fromCharCode(...c.data.subarray(0, 4)),
      new TextDecoder().decode(c.data.subarray(4)));
  for (const c of list) {
    if (!layouts.has(c.tag)) {
      if (c.tag !== 'LAYO') out.set(c.tag, Buffer.from(c.data).toString('hex'));
      continue;
    }
    for (const line of layouts.get(c.tag).trim().split('\n').slice(1)) {
      const [, size, count, at, name] = /^[usf](\d)(?:\*(\d+))? (\d+) (.+)$/.exec(line);
      out.set(`${c.tag} ${name}`,
        Buffer.from(c.data.subarray(+at, +at + size * (count ?? 1))).toString('hex'));
    }
  }
  return out;
}
const number = hex => {                                    // the same at any width
  let n = hex.length;
  while (n && hex[n - 1] === '0' && hex[n - 2] === '0') n -= 2;
  return hex.slice(0, n);
};
// Checks that every value in both states is the same, under its new name.
function compare(a, b, what, rename = n => n) {
  let same = 0;
  for (const [name, bytes] of a) {
    const theirs = b.get(rename(name));
    if (theirs === undefined) continue;
    assert.equal(number(theirs), number(bytes), `${what}: ${name}`);
    same++;
  }
  assert.ok(same > 0.9 * a.size, `${what}: only ${same} of ${a.size} values have a match`);
  return same;
}

// The names values have now, from the core's state_renames.txt.
const currentName = core => {
  const path = join(root, 'cores', core, 'state_renames.txt');
  const now = new Map(!existsSync(path) ? [] : readFileSync(path, 'utf8').split('\n')
    .filter(l => /^[^#\s]/.test(l))
    .map(l => l.trim().split(' ')));
  return name => name.slice(0, 5) + (now.get(name.slice(5)) ?? name.slice(5));
};
// The first VRC7 sound chip's states also held what follows from its
// registers, three channels the VRC7 doesn't have, and its instruments. Ours
// needs only these, and all of them must be in place.
const oldChip = new RegExp('^OPLL (reg|eg_counter|pm_phase|am_phase|' +
  'slot\\[(\\d|1[01])\\]\\.(pg_phase|eg_out|eg_state)|slot\\[([02468]|10)\\]\\.output)$');
const stillThere = list => list.has('OPLL clk')
  ? new Map([...list].filter(([n]) => !n.startsWith('OPLL ') || oldChip.test(n))) : list;

if (process.argv[2] === '--record') {
  const label = process.argv[3], only = process.argv[4];     // a sample's name: just that one
  if (!/^[\w-]+$/.test(label ?? '')) {
    console.error('Usage: node tests/state_history.mjs --record <label>');
    process.exit(2);
  }
  for (const s of all) {
    const path = join(states, `${s.name}.${label}.mstate.gz`);
    if (only && s.name !== only) continue;
    if (existsSync(path)) throw new Error(`${path} exists already`);
    const core = await boot(s);
    run(core, 90);
    writeFileSync(path, gzipSync(core.saveState(), { level: 9 }));
  }
  console.log(`recorded ${only ?? `${all.length} states`} as ${label}`);
  process.exit(0);
}

// ---- 1. states from earlier versions ----

const kept = readdirSync(states).filter(f => f.endsWith('.mstate.gz'));
for (const s of all) {
  const mine = kept.filter(f => f.split('.')[0] === s.name);
  assert.ok(mine.length, `a kept state for ${s.name}`);
  for (const f of mine) {
    const old = new Uint8Array(gunzipSync(readFileSync(join(states, f))));
    const core = await boot(s);
    core.loadState(old);
    const now = core.saveState();
    compare(stillThere(values(old, s.core)), values(now, s.core), f, currentName(s.core));
    run(core, 60);
    const later = core.saveState();
    if (s.counts) {
      const ram = [...values(now, s.core).keys()]
        .find(k => /(wram|ewram|^N64  ram|^PM   ram)$/.test(k));
      assert.notEqual(values(later, s.core).get(ram), values(now, s.core).get(ram),
        `${f}: the game goes on`);
    }
  }
}
console.log(`earlier states: ${kept.length} load with every value in place`);

// ---- 2. conversion and damage ----

function build(state, tag, fields) {        // replaces a chunk with one laid out as `fields` says
  const parts = [state.subarray(0, 20)];
  const add = (t, data) => {
    const c = new Uint8Array(8 + (data.length + 3 & ~3));
    c.set(new TextEncoder().encode(t));
    new DataView(c.buffer).setUint32(4, data.length, true);
    c.set(data, 8);
    parts.push(c);
  };
  for (const c of chunks(state)) if (c.tag !== tag && c.tag !== 'LAYO') add(c.tag, c.data);
  let at = 0, text = '';
  const bytes = [];
  for (const [type, name, list] of fields) {
    const size = +type[1];
    text += `${type}${list.length > 1 ? `*${list.length}` : ''} ${at} ${name}\n`;
    for (const n of list) for (let i = 0; i < size; i++)
      bytes.push(Number(BigInt.asUintN(64, BigInt(n)) >> BigInt(8 * i) & 255n));
    at += size * list.length;
  }
  add(tag, Uint8Array.from(bytes));
  add('LAYO', new TextEncoder().encode(tag + `${at}\n` + text));
  return new Uint8Array(Buffer.concat(parts));
}
{
  const test = all.find(s => s.name === 'test'), core = await boot(test);
  run(core, 5);
  const state = core.saveState(), was = values(state, 'test');
  const u32 = name => Buffer.from(was.get(`MACH ${name}`), 'hex').readUInt32LE();
  const make = change => build(state, 'MACH',
    [['u4', 'rom_sum', [u32('rom_sum')]], ['u4', 'bios_sum', [0]], ['u2', 'gone_since', [7]],
      ...change]);
  core.loadState(make([['u8', 'frame', [5]], ['s2', 'box_x', [-3]], ['u1', 'box_y', [200]],
    ['u4', 'input', [1, 2, 0, 0]], ['u1', 'tone_phase', [255]]]));
  const got = values(core.saveState(), 'test');
  assert.deepEqual(['frame', 'box_x', 'box_y', 'input', 'tone_phase',
    'noise_phase'].map(n => got.get(`MACH ${n}`)),
    ['05000000', 'fdffffff', 'c8000000', '0100000002000000', 'ff000000', '00000000']);
  const before = Buffer.from(core.saveState());
  for (const [change, why] of [
    [[['u8', 'frame', [2 ** 40]]], /can't/], [[['s1', 'tone_phase', [-1]]], /can't/],
    [[['u8', 'box_x', [2 ** 31]]], /can't/],
    [[['f4', 'frame', [1]]], /can't/], [[['u4', 'input', [1, 2, 3]]], /more than/],
  ]) assert.throws(() => core.loadState(make(change)), why, JSON.stringify(change));
  assert.ok(before.equals(core.saveState()), 'refused states change nothing');
  const version = (n, layout) => {
    const c = layout ? state.slice() : build(state, 'none', []);
    c[16] = n;
    return c;
  };
  assert.throws(() => core.loadState(version(99, true)), /newer version/);
  assert.throws(() => core.loadState(version(1, true)), /too old/);
}
// Damaged layouts, from a fixed list of random numbers: refused or loaded, but
// never a crash, and a refusal changes nothing.
let seed = 1, refusals = 0, tries = 0;
const random = n => (seed = Math.imul(seed, 1103515245) + 12345 >>> 0, (seed >>> 8) % n);
for (const s of ['test', 'gbc-mbc5', 'gba-sram', 'nes-vrc7',
    'snes'].map(n => all.find(x => x.name === n))) {
  const core = await boot(s);
  run(core, 10);
  const good = core.saveState();
  const text = chunks(good).filter(c => c.tag === 'LAYO')
    .map(c => [c.data.byteOffset - good.byteOffset, c.data.length]);
  for (let i = 0; i < 200; i++) {
    const bad = good.slice(), [at, len] = text[random(text.length)];
    for (let k = random(4); k >= 0; k--)
      bad[at + random(len)] = i & 1 ? 48 + random(10) : random(256);
    const held = Buffer.from(core.saveState());
    tries++;
    try { core.loadState(bad); core.loadState(good); }
    catch (err) {
      if (err instanceof WebAssembly.RuntimeError)
        throw new Error(`${s.name}: a damaged layout crashed the core`);
      refusals++;
      assert.ok(held.equals(core.saveState()), `${s.name}: a refused state changed the machine`);
    }
  }
}
console.log(`conversion: types convert or are refused; ${tries} damaged layouts, ${refusals} ` +
  `refused, none crashed`);

// ---- 3. cores with rearranged structs ----

// "a; b, c; struct {..} d[2];" -> reversed, with an extra value
const flip = body => {
  const clean = body.replace(/\/\*[\s\S]*?\*\//g, ''), parts = [];
  let depth = 0, part = '';
  for (const ch of clean) {
    part += ch;
    if (ch === '{') depth++;
    if (ch === '}') depth--;
    if (ch === ';' && !depth) { parts.push(part.trim()); part = ''; }
  }
  return `\n    unsigned short new_value;\n    ${parts.reverse().join('\n    ')}\n`;
};
// flip on every struct in a source file. The EmuXxx ones are shared code's own.
const flipStructs = text =>
  text.replace(/typedef struct (\w+) \{((?:[^{}]|\{[^{}]*\})*)\} \1;/g, (m, name, body) =>
  /^Emu/.test(name) ? m : `typedef struct ${name} {${flip(body)}} ${name};`);
const swap = (a, b) => text => { assert.match(text, a); return text.replace(a, b); };
// What to change in each core: edits to its files, and values to rename.
const CHANGES = {
  test: { files: { 'test_core.c': [flipStructs, swap(/u32 frame;/, 'u64 frame;')] } },
  gb: { files: { 'gb.h': [flipStructs, swap(/\bu8 frame_done;/, 'u32 frame_done;')] },
    words: [['window_line', 'win_line']] },
  gba: { files: { 'gba.h': [flipStructs] }, words: [['cpu', 'arm']] },
  snes: { files: { 'snes.h': [flipStructs] } },
  n64: { files: { 'n64.h': [flipStructs] } },
  nes: { files: { 'src/nes.c': [flipStructs], 'src/vrc7_sound.h': [flipStructs],
    'nes_core.c': [text => text.replace(/(#define NES_STATE\(X\) \\\n)([\s\S]*?)(\n\n)/,
      (m, a, list, b) =>
    a + '    ' + [...list.matchAll(/X\(\w+\)/g)].map(x => x[0]).reverse().join(' ') + b)] } },
};
const temp = mkdtempSync(join(tmpdir(), 'multi-emu-altered-'));
try {
  const checked = await Promise.all(Object.entries(CHANGES)
    .map(async ([core, { files, words = [] }]) => {
    const dir = join(temp, core), at = join(dir, 'cores', core);
    for (const f of ['build.sh', 'tools', 'cores/common', `cores/${core}`, 'player'])
      cpSync(join(root, f), join(dir, f), { recursive: true });
    symlinkSync(join(root, '.tools'), join(dir, '.tools'));
    for (const [f, edits] of Object.entries(files))
      writeFileSync(join(at, f), edits.reduce((t, e) => e(t), readFileSync(join(at, f), 'utf8')));
    if (words.length) {
      for (const f of readdirSync(at).filter(f => /\.[ch]$/.test(f) && f !== 'state_layout.c'))
        writeFileSync(join(at, f),
          words.reduce((t, [a, b]) => t.replace(new RegExp(`(?<!")\\b${a}\\b(?!\\.h")`, 'g'),
          b), readFileSync(join(at, f), 'utf8')));
      writeFileSync(join(at, 'state_renames.txt'), words.map(w => w.join(' ')).join('\n') + '\n');
    }
    await new Promise((ok, no) => {
      let said = '';
      const p = spawn('./build.sh', [core], { cwd: dir });
      p.stdout.on('data', d => { said += d; }); p.stderr.on('data', d => { said += d; });
      p.on('close', () => said.includes(`Built player/cores/${core}.wasm`) ? ok()
        : no(new Error(`${core} with rearranged structs didn't build:\n${said.slice(-3000)}`)));
    });
    assert.notEqual(readFileSync(join(at, 'state_layout.c'), 'utf8'),
      readFileSync(join(root, 'cores', core, 'state_layout.c'), 'utf8'));
    const renamed = name => words.reduce((n, [a, b]) =>
      n.replace(new RegExp(`^(.{5})${a}(?=$|[.[])`), `$1${b}`), name);
    let n = 0;
    for (const s of all.filter(x => x.core === core)) {
      const now = await boot(s), altered = await boot(s, dir);
      run(now, 90);
      const state = now.saveState();
      altered.loadState(state);
      compare(values(state, core), values(altered.saveState(), core), `${s.name} in the altered ` +
        `core`, renamed);
      run(now, 120); run(altered, 120);
      compare(values(now.saveState(), core), values(altered.saveState(), core),
        `${s.name} 120 frames on`, renamed);
      assert.deepEqual(Buffer.from(altered.video().data).equals(Buffer.from(now.video().data)),
        true,
        `${s.name}: the same picture`);
      // The states kept from earlier versions, in the altered core.
      for (const f of kept.filter(x => x.split('.')[0] === s.name)) {
        const old = new Uint8Array(gunzipSync(readFileSync(join(states, f))));
        altered.loadState(old);
        const was = words.length ? n => n : currentName(core);
        compare(stillThere(values(old, core)), values(altered.saveState(), core),
          `${f} in the altered core`,
          n => renamed(was(n)));
      }
      // And back, where nothing was renamed (a core can't know a later name).
      if (!words.length) {
        const back = await boot(s), theirs = altered.saveState();
        back.loadState(theirs);
        compare(values(back.saveState(), core), values(theirs, core), `${s.name} back in today's ` +
          `core`);
      }
      n++;
    }
    return n;
  }));
  console.log(`altered cores: ${checked.reduce((a, b) => a + b)} games carry on from today's ` +
    `states in ${checked.length} rearranged cores`);
} finally { rmSync(temp, { recursive: true, force: true }); }
console.log('save-state history: PASS');
