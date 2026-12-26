// clock.mjs — checks emu_advance_clock: a cartridge clock moved on by some
// seconds is where it would be if the game had kept running, and its
// calendar is right over years.
//
// Usage: node tests/clock.mjs
// Node 26 can hang on exit without this (see core_contract.mjs).
import { setFlagsFromString } from 'node:v8';
setFlagsFromString('--no-concurrent-sparkplug');
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { Core, tagState, untagState } from '../player/js/core.js';
import { samples } from './state_samples.mjs';

const rom = name => samples().find(s => s.name === name).rom;
const boot = async (core, bytes) => {
  const file = new URL(`../player/cores/${core}.wasm`, import.meta.url);
  const { instance } = await WebAssembly.instantiate(readFileSync(file), {});
  const c = new Core(instance.exports);
  c.loadRom(bytes);
  return c;
};
const frames = (c, n) => { for (let i = 0; i < n; i++) c.runFrame(); };

// ---- Game Boy: seconds, minutes, hours, day (9 bits), halt and carry flags
const gb = await boot('gb', rom('gb-mbc3-clock'));
const RAM = gb.saveRamSize() - 48;
// The save ends with the clock's registers, 4 bytes each: write a time there,
// and read it back.
const setGb = (c, [d, h, m, s], flags = 0) => {
  const ram = c.saveRam();
  [s, m, h, d & 255, d >> 8 | flags].forEach((v, i) => { ram[RAM + i * 4] = v; });
  c.setSaveRam(ram);
};
const getGb = c => {
  const r = c.saveRam();
  return [r[RAM + 12] | (r[RAM + 16] & 1) << 8, r[RAM + 8], r[RAM + 4], r[RAM]];
};
const flagsGb = c => c.saveRam()[RAM + 16] & 0xC0;
assert.equal(gb.advanceClock(0), true, 'it has a clock');

setGb(gb, [3, 23, 59, 40]);
const start = gb.saveState();
frames(gb, Math.ceil(30.5 * 59.7275));                    // half a minute of play
const played = getGb(gb);
gb.loadState(start);
gb.advanceClock(30);
assert.deepEqual(getGb(gb), played, 'as if it had kept running');
assert.deepEqual(played, [4, 0, 0, 10]);

for (const gap of [1, 59, 86399, 86400, 3 * 86400 + 4 * 3600 + 5 * 60 + 6, 400 * 86400]) {
  setGb(gb, [10, 12, 34, 56]);
  gb.advanceClock(gap);
  const t = 10 * 86400 + 12 * 3600 + 34 * 60 + 56 + gap;
  assert.deepEqual(getGb(gb),
    [Math.floor(t / 86400), Math.floor(t / 3600) % 24, Math.floor(t / 60) % 60, t % 60],
    `${gap} s`);
  assert.equal(flagsGb(gb), 0);
}
setGb(gb, [511, 23, 59, 59]);
gb.advanceClock(1);
assert.deepEqual([getGb(gb), flagsGb(gb)], [[0, 0, 0, 0], 0x80], 'past day 511 the carry flag is ' +
  'set');
setGb(gb, [1, 2, 3, 4], 0x40);
assert.equal(gb.advanceClock(5000), true);
assert.deepEqual([getGb(gb), flagsGb(gb)], [[1, 2, 3, 4], 0x40], 'a stopped clock stays');
setGb(gb, [0, 31, 63, 63]);
gb.advanceClock(0xFFFFFFFF);                               // impossible times end too
assert.ok(getGb(gb)[1] < 24);
assert.equal((await boot('gb', rom('gbc-mbc5'))).advanceClock(9), false, 'no clock in this one');

// ---- Game Boy Advance: a calendar in BCD, from 2000 to 2099
const cart = rom('gba-sram').slice();
cart.set(new TextEncoder().encode('BPEE'), 0xAC);          // a game code that has the clock
const gba = await boot('gba', cart);
const at = gba.saveRamSize() - 16;
const bcd = n => Math.floor(n / 10) << 4 | n % 10, un = b => (b >> 4) * 10 + (b & 15);
// The save ends with the clock's 16 bytes: write a time there, and read it
// back.
const setGba = (c, ms) => {
  const d = new Date(ms), ram = c.saveRam();
  ram.set([bcd(d.getUTCFullYear() - 2000), bcd(d.getUTCMonth() + 1), bcd(d.getUTCDate()),
    d.getUTCDay(),
    bcd(d.getUTCHours()), bcd(d.getUTCMinutes()), bcd(d.getUTCSeconds()), 0x40, 0x52, 0x54, 0x43,
      0x31], at);
  c.setSaveRam(ram);
};
const getGba = c => {
  const r = c.saveRam().subarray(at),
    ms = Date.UTC(2000 + un(r[0]), un(r[1]) - 1, un(r[2]), un(r[4]), un(r[5]), un(r[6]));
  assert.equal(r[3], new Date(ms).getUTCDay(), 'the weekday');
  return ms;
};
const eve = Date.UTC(2024, 1, 28, 23, 59, 40);
setGba(gba, eve);
const before = gba.saveState();
frames(gba, Math.ceil(30.5 * 59.7275));
const ran = getGba(gba);
gba.loadState(before);
gba.advanceClock(30);
assert.equal(getGba(gba), ran, 'as if it had kept running');
assert.equal(ran, Date.UTC(2024, 1, 29, 0, 0, 10), 'into a leap day');
for (const days of [0.001, 1, 2, 31, 366, 1000, 10000]) {
  setGba(gba, eve);
  gba.advanceClock(days * 86400);
  assert.equal(getGba(gba), eve + Math.round(days * 86400) * 1000, `${days} days`);
}
const blank = await boot('gba', cart);
blank.setSaveRam(new Uint8Array(blank.saveRamSize()));
blank.advanceClock(1e6);
assert.ok(blank.saveRam().every(b => b === 0), 'a save without a clock gets no time');
assert.equal((await boot('gba', rom('gba-sram'))).advanceClock(9), false, 'no clock in this one');
assert.equal((await boot('snes', rom('snes'))).advanceClock(9), false, 'a core without clocks');

// ---- fast forward: the player keeps the time, and the clock leaves it be
setGb(gb, [1, 2, 3, 4]);
gb.holdClock(true);
frames(gb, 180);
assert.deepEqual(getGb(gb), [1, 2, 3, 4], 'a held clock stands still');
gb.advanceClock(1);
assert.deepEqual(getGb(gb), [1, 2, 3, 5], 'and moves when told');
gb.holdClock(false);
frames(gb, 121);
assert.deepEqual(getGb(gb), [1, 2, 3, 7], 'and runs again');
setGba(gba, eve);
gba.holdClock(true);
frames(gba, 180);
assert.equal(getGba(gba), eve, 'the same on the Game Boy Advance');
gba.holdClock(false);
frames(gba, 121);
assert.equal(getGba(gba), eve + 2000);

// ---- the time a state carries
const state = gba.saveState(), hash = 'ab'.repeat(32),
  tagged = tagState(state, hash, 1766000000123);
const { bytes, game, time } = untagState(tagged);
assert.deepEqual([game, time], [hash, 1766000000123]);
assert.ok(Buffer.from(bytes).equals(Buffer.from(state)), 'the core gets its own bytes back');
assert.equal(untagState(tagState(state, hash)).time, null);
console.log('cartridge clocks: PASS');
