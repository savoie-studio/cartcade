// n64_systemtest.mjs — runs two test programs by the same author, if they have
// been built; they are not part of this project. They check thousands of
// details of the processors against what a real console does.
//   n64/n64-systemtest/  https://github.com/lemmy-64/n64-systemtest (MIT)
//   n64/nemu64-test/     https://github.com/thelemmy/nemu64-test (MIT), which replaced it
// Each makes target/mips-nintendo64-none/release/n64-systemtest.z64.
//   n64/nemu64-timing-build/  the second's 1,616 measurements of how long
// things take on a console. In n64/nemu64-test, with its own folder for this:
//   cargo build --release --no-default-features --features timing
//     --target-dir ../nemu64-timing-build
//   nust64 --elf ../nemu64-timing-build/mips-nintendo64-none/release/n64-systemtest
//
// The programs keep what they print in memory, up to 10,000 characters; this
// lifts that limit in the copy it runs. It then looks there for the names of
// the tests that failed, and at the end for the totals. n64_systemtest.json
// lists the ones expected to fail, each with why.
//
// Usage: node tests/n64_systemtest.mjs [folder with n64/]
//        --text   prints everything found about the failed tests
import { setFlagsFromString } from 'node:v8';
setFlagsFromString('--no-concurrent-sparkplug');   // see core_contract.mjs
import { existsSync, readFileSync } from 'node:fs';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';

const args = process.argv.slice(2);
const folder = join(args.find(a => !a.startsWith('--')) ||
  fileURLToPath(new URL('../../test-roms', import.meta.url)),
  'n64');
const lists = JSON.parse(readFileSync(new URL('./n64_systemtest.json', import.meta.url), 'utf8'));
const module = new WebAssembly.Module(readFileSync(process.env.WASM ||
  new URL('../player/cores/n64.wasm', import.meta.url)));
const size = 8 << 20;
let bad = 0;

// Runs one program to its end and compares its failures with the list.
function run(program, known, path) {
  const reason = {}, seen = new Map(), before = bad;
  const fail = t => { bad++; console.log(`FAIL ${program}: ${t}`); };
  for (const [why, names] of Object.entries(known.tests)) for (const n of names) reason[n] = why;

  const rom = readFileSync(path);
  let limits = 0;
  for (let i = 0x1000; i < rom.length - 12; i += 4) {
    const w = rom.readUInt32BE(i), at = k => rom.readUInt32BE(i + k);
    // n64-systemtest: li v0, 10000, then sltu v0, v0, at.
    if (w === 0x24022710 && at(4) === 0x41102B) { rom.writeUInt32BE(0x3402FFFF, i); limits++; }
    // nemu64-test: sltu x, ... and soon after sb x, 0x38(...), the "full"
    // mark. It stores 0 instead.
    if (w >>> 26 === 40 && (w & 0xFFFF) === 0x38) for (let k = -48; k < 0; k += 4)
      if (at(k) >>> 26 === 0 && (at(k) & 0x7FF) === 0x2B &&
          (at(k) >>> 11 & 31) === (w >>> 16 & 31)) {
        rom.writeUInt32BE((w & ~(31 << 16)) >>> 0, i);
        limits++;
        break;
      }
  }
  if (!limits) return fail('this build keeps its text in another way');
  const e = new WebAssembly.Instance(module, {}).exports;
  new Uint8Array(e.memory.buffer, e.emu_rom_buffer(rom.length), rom.length).set(rom);
  if (e.emu_load_rom(rom.length) !== 0) return fail('refused');
  const ram = e.n64_debug(22);
  // "Test 'name' with 'value' failed: why" or "... failed with ...": the name,
  // then the start of the reason.
  const FAILED = new RegExp("Test '([\\x20-\\x7e]{1,120}?)'" +
    "(?: with '[\\x20-\\x7e]{1,300}?)? failed" + '(?=(?::| with)([\\x20-\\x7e\\n]{0,300}))', 'g');
  // Memory is held as 32-bit words with their bytes the other way round.
  function look() {
    const text = Buffer.from(new Uint8Array(e.memory.buffer, ram, size)).swap32()
      .toString('latin1');
    for (const m of text.matchAll(FAILED))
      if (!seen.has(m[1])) seen.set(m[1], m[0] + m[2].split('\n\n')[0]);
    return text.match(/(?:Base|Timing): Failed (\d+) of (\d+) tests/);
  }
  let end = null;
  for (let f = 1; f <= 3000 && !end; f++) { e.emu_run_frame(); if (f % 4 === 0) end = look(); }
  if (args.includes('--text')) for (const t of seen.values()) console.log(t, '\n');
  if (!end) fail('did not finish');
  for (const n of seen.keys()) if (!reason[n]) fail(`${n}: ${seen.get(n)}`);
  for (const n of Object.keys(reason))
    if (!seen.has(n)) fail(`${n} passes now: take it out of n64_systemtest.json`);
  if (end && +end[1] !== known.failures)
    fail(`${end[1]} failures, where ${known.failures} are listed`);
  if (end)
    console.log(`${program}: ${end[2] - end[1]} of ${end[2]} tests pass; the ${end[1]} others ` +
      `are ${Object.keys(reason).length} kinds, ${bad > before ? 'not all' : 'all'} listed with ` +
      `a reason`);
}

for (const [program, known] of Object.entries(lists)) {
  const path = join(folder, program, known.folder ?? 'target',
    'mips-nintendo64-none/release/n64-systemtest.z64');
  if (existsSync(path)) run(program, known, path);
  else console.log(`skipped: no ${path}`);
}
process.exit(bad ? 1 : 0);
