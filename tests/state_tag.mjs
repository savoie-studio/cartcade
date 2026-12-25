// state_tag.mjs — checks the player's game tag on save states
// (tagState / untagState / stateForGame in player/js/core.js): a tagged state
// loads into the game it came from, is refused by any other game, and old
// untagged states still load.
//
// Usage: node tests/state_tag.mjs <core.wasm> [rom]
import { setFlagsFromString } from 'node:v8';
setFlagsFromString('--no-concurrent-sparkplug'); // see core_contract.mjs
import { readFileSync } from 'node:fs';
import { createHash } from 'node:crypto';
import { Core, tagState, untagState, stateForGame } from '../player/js/core.js';

const [wasmPath, romPath] = process.argv.slice(2);
if (!wasmPath) {
  console.error('Usage: node tests/state_tag.mjs <core.wasm> [rom]');
  process.exit(2);
}
const rom = romPath ? readFileSync(romPath) : new Uint8Array(0);
const hash = createHash('sha256').update(rom).digest('hex');
const other = createHash('sha256').update('another game').digest('hex');

async function fresh() {
  const { instance } = await WebAssembly.instantiate(readFileSync(wasmPath), {});
  instance.exports._initialize?.();
  const core = new Core(instance.exports);
  core.loadRom(rom);
  return core;
}

let failed = 0, passed = 0;
const check = (ok, what) => { if (ok) passed++; else { failed++; console.log('FAIL', what); } };
const same = (a, b) => a.length === b.length && a.every((v, i) => v === b[i]);
const frameHash = core => createHash('sha256').update(core.video().data).digest('hex');

const a = await fresh();
for (let i = 0; i < 60; i++) a.runFrame();
const raw = a.saveState();
const tagged = tagState(raw, hash);

check(tagged.length > raw.length && tagged.length % 4 === raw.length % 4,
  'tag adds a padded chunk');
const split = untagState(tagged);
check(split.game === hash, 'tag reads back the game hash');
check(same(split.bytes, raw), 'removing the tag gives back the exact core state');
check(untagState(raw).game === null && untagState(raw).bytes === raw, 'untagged state passes ' +
  'through');

// Load into a fresh instance: it must continue exactly like the original.
const b = await fresh();
b.loadState(stateForGame(tagged, hash));
for (let i = 0; i < 30; i++) { a.runFrame(); b.runFrame(); }
check(frameHash(a) === frameHash(b), 'tagged state loads into its own game');

let refused = false;
try { stateForGame(tagged, other); } catch { refused = true; }
check(refused, "another game's state is refused");

check(same(stateForGame(raw, other), raw), 'old untagged states still load');
check(same(stateForGame(new Uint8Array([1, 2, 3]), hash), [1, 2, 3]), 'non-states pass through ' +
  'for the core to reject');

console.log(failed ? `${failed} failed, ${passed} passed`
  : `All ${passed} state-tag checks passed`);
process.exit(failed ? 1 : 0);
