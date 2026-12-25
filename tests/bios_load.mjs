// bios_load.mjs — checks optional-BIOS handling with the test system's
// core: a valid BIOS loads and changes the picture, a bad one is rejected
// and leaves the core usable without one, and a save state made with a BIOS
// is refused without one (and the other way round) without changing the
// machine.
//
// Usage: node tests/bios_load.mjs <test.wasm>
import { setFlagsFromString } from 'node:v8';
setFlagsFromString('--no-concurrent-sparkplug'); // see core_contract.mjs
import { readFileSync } from 'node:fs';
import { createHash } from 'node:crypto';
import { Core, BIOS } from '../player/js/core.js';

const wasmPath = process.argv[2];
if (!wasmPath) { console.error('Usage: node tests/bios_load.mjs <test.wasm>'); process.exit(2); }
const enc = s => new TextEncoder().encode(s);
const GOOD = enc('TBIO test BIOS for MULTI_EMU checks');
const OTHER = enc('TBIO a different test BIOS file....');
const BAD = enc('XXXX not a BIOS: the magic is wrong');

// A new core with this BIOS, or none, running the built-in game.
async function fresh(bios) {
  const { instance } = await WebAssembly.instantiate(readFileSync(wasmPath), {});
  instance.exports._initialize?.();
  const core = new Core(instance.exports);
  if (bios) core.loadBios(bios);
  core.loadRom(new Uint8Array(0));
  return core;
}

let failed = 0, passed = 0;
const check = (ok, what) => { if (ok) passed++; else { failed++; console.log('FAIL', what); } };
const throws = fn => { try { fn(); return false; } catch { return true; } };
const frame = core => {
  core.runFrame();
  return createHash('sha256').update(core.video().data).digest('hex');
};

const plain = await fresh(null);
check(plain.info.bios === BIOS.OPTIONAL, 'test core reports an optional BIOS');
const withBios = await fresh(GOOD);
check(frame(plain) !== frame(withBios), 'a loaded BIOS shows on screen');

// A rejected BIOS leaves the core as if none had been offered.
const { instance } = await WebAssembly.instantiate(readFileSync(wasmPath), {});
const rejected = new Core(instance.exports);
check(throws(() => rejected.loadBios(BAD)), 'wrong magic is rejected');
check(throws(() => rejected.loadBios(new Uint8Array(8))), 'too small is rejected');
rejected.loadRom(new Uint8Array(0));
const plain2 = await fresh(null);
check(frame(rejected) === frame(plain2), 'after a rejection the core runs as without a BIOS');

// States record the BIOS: refused across a mismatch, machine unchanged.
const sBios = withBios.saveState();
const sPlain = plain.saveState();
const before = plain.saveState();
check(throws(() => plain.loadState(sBios)), 'state made with a BIOS is refused without one');
check(Buffer.compare(Buffer.from(before), Buffer.from(plain.saveState())) === 0,
  'refused state leaves the machine unchanged');
check(throws(() => withBios.loadState(sPlain)), 'state made without a BIOS is refused with one');
const other = await fresh(OTHER);
check(throws(() => other.loadState(sBios)), 'state made with a different BIOS is refused');
const again = await fresh(GOOD);
again.loadState(sBios);
check(frame(again) === frame(withBios), 'state loads with the same BIOS and continues identically');

console.log(failed ? `${failed} failed, ${passed} passed` : `All ${passed} BIOS checks passed`);
process.exit(failed ? 1 : 0);
