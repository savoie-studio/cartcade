// link.mjs — two consoles on a link cable (player/js/link.js), with made-up
// cartridges that send counting numbers and write down what comes back.
//
// Usage: node tests/link.mjs
//
// Every number must arrive, in order, at both ends and at every speed; the same
// games must give the same result twice; and pulling the cable out must leave
// both consoles running.
import { setFlagsFromString } from 'node:v8';
setFlagsFromString('--no-concurrent-sparkplug');    // see core_contract.mjs
import { readFileSync } from 'node:fs';
import assert from 'node:assert/strict';
import { Core } from '../player/js/core.js';
import { LinkCable } from '../player/js/link.js';

const module = name =>
  new WebAssembly.Module(readFileSync(new URL(`../player/cores/${name}.wasm`, import.meta.url)));
const modules = { gb: module('gb'), gba: module('gba') };

function start(system, rom) {
  const core = new Core(new WebAssembly.Instance(modules[system], {}).exports);
  core.loadRom(rom);
  return core;
}

// Sends `first`, `first` + 1 and so on, 256 bytes in all, by writing `control`
// to SC, and puts the answers at $C000. The side with the clock waits a little
// before each, so the other is ready. Then the last answer goes to the save
// with a $5A, and it all begins again. With `steady` every number sent is `first`.
export function gameBoy(first, control, color = false, steady = false) {
  const rom = new Uint8Array(0x8000);
  rom.set([0x00, 0xC3, 0x50, 0x01], 0x100);
  rom[0x143] = color ? 0xC0 : 0;
  rom[0x147] = 0x1B; rom[0x149] = 2;                    // with a save, for the player's test
  for (let i = 0x134; i < 0x14D; i++) rom[0x14D] = rom[0x14D] - rom[i] - 1 & 255;
  rom.set([0xF3, 0x31, 0xFE, 0xDF, 0x21, 0x00, 0xC0, 0x1E, 0x00,
    0x3E, first, steady ? 0 : 0x83, 0xE0, 0x01,                      // SB = first + count
    0x3E, control, 0xCB, 0x47, 0x28, 0x05, 0x16, 0x00, 0x15, 0x20, 0xFD,        // wait
    0xE0, 0x02, 0xF0, 0x02, 0xCB, 0x7F, 0x20, 0xFA,     // SC; until bit 7 is clear
    0xF0, 0x01, 0x22, 0x1C, 0x20, 0xE2,
    0x3E, 0x0A, 0xEA, 0x00, 0x00, 0xFA, 0xFF, 0xC0, 0xEA, 0x00, 0xA0,          // the save
    0x3E, 0x5A, 0xEA, 0x01, 0xA0, 0x21, 0x00, 0xC0, 0x18, 0xCD], 0x150);
  return rom;
}

// The same for the Advance: 512 words, with `control` for SIOCNT; the answers
// go to $02000000. Bit 0 of `waits` is the side that starts the transfers.
function advance(first, control, waits) {
  const code = [
    0xE3A00404, 0xE2808C01, 0xE2809C02,                 // r0, r8, r9: I/O, + $100, + $200
    0xE3A01000, 0xE1C813B4,                             // RCNT = 0
    0xE1A00000, 0xE1A00000, 0, 0, 0,                    // nothing; control, first, waits
    0xE1C812B8, 0xE3A02402, 0xE3A03000,                 // SIOCNT; r2 answers, r3 count
    0xE0856003, 0xE5886020, 0xE1C862BA,                 // loop: the number to send
    0xE3540000, 0x0A000002, 0xE3A07B01, 0xE2577001, 0x1AFFFFFD,         // the clock's side waits
    0xE1D872B8, 0xE3877080, 0xE1C872B8,                 // start
    0xE1D970B2, 0xE3170080, 0x0AFFFFFC,                 // until its interrupt flag is up
    0xE3A07080, 0xE1C970B2, 0xE5987020, 0xE4827004,     // clear it; the answer
    0xE2833001, 0xE3530C02, 0x1AFFFFEA, 0xEAFFFFFE];
  const rom = new Uint8Array(0x400), v = new DataView(rom.buffer);
  v.setUint32(0, 0xEA00002E, true);                     // branch to $C0
  rom[0xB2] = 0x96;
  // The three values follow the code, where the loads above look for them.
  [7, 8, 9].forEach((at, i) => {
    const offset = (code.length + i - at - 2) * 4;
    code[at] = [0xE59F1000, 0xE59F5000, 0xE59F4000][i] | offset;
  });
  [...code, control, first, waits].forEach((op, i) => v.setUint32(0xC0 + i * 4, op >>> 0, true));
  return rom;
}

const bytesAt = (core, at, n) => {
  const m = core.cheatMemory();
  return m.bytes().slice(m.ram(at), m.ram(at) + n);
};
const words = (core, n) => [...new Uint32Array(bytesAt(core, 0x02000000, n * 4).buffer)];
// Compares long lists, showing only where they part.
function same(got, want) {
  const at = want.findIndex((v, i) => v !== got[i]);
  assert.ok(at < 0, `number ${at} is ${got[at]}, not ${want[at]}`);
}
const count = (n, f) => Array.from({ length: n }, (_, i) => f(i));

// Runs two linked consoles for a number of frames.
function pair(system, one, two, frames) {
  const cores = [start(system, one), start(system, two)], cable = new LinkCable(...cores);
  for (let i = 0; i < frames; i++) cable.runFrame();
  return { cores, cable };
}

let checks = 0;
function check(name, body) {
  body();
  checks++;
  console.log('PASS', name);
}

if (process.argv[1]?.endsWith('link.mjs')) {
  for (const [name, clock, color] of [['normal speed', 0x81, false], ['Color, normal', 0x81, true],
    ['Color, fast', 0x83, true]])
    for (const swap of [false, true])
      check(`Game Boy, ${name}, ${swap ? 'second' : 'first'} has the clock`, () => {
        const games = [gameBoy(0, clock, color), gameBoy(0x80, 0x80, color)];
        const { cores } = pair('gb', ...swap ? games.reverse() : games, 60);
        const [a, b] = swap ? cores.reverse() : cores;
        same([...bytesAt(a, 0xC000, 256)], count(256, i => 0x80 + i & 255));
        same([...bytesAt(b, 0xC000, 256)], count(256, i => i));
      });

  check('a Game Boy whose partner isn\'t listening goes on', () => {
    const { cores } = pair('gb', gameBoy(0, 0x81), gameBoy(0, 0x00), 60);
    same([...bytesAt(cores[0], 0xC000, 256)], count(256, () => 0));
  });

  // Both ends hold what each sent.
  for (const [baud, frames] of [[3, 60], [2, 90], [1, 110], [0, 240]])
    check(`Advance, multi-player, speed ${baud}`, () => {
      const control = 0x6000 | baud;
      const { cores } = pair('gba', advance(0x1000, control, 1), advance(0x8000, control, 0),
        frames);
      const want = count(512, i => (0x80001000 + i * 0x10001) >>> 0);
      for (const core of cores) same(words(core, 512), want);
    });
  for (const [name, control] of [['32 bits', 0x5001], ['32 bits, fast', 0x5003],
    ['8 bits', 0x4001], ['8 bits, fast', 0x4003]])
    for (const swap of [false, true])
      check(`Advance, ${name}, ${swap ? 'second' : 'first'} has the clock`, () => {
        const wide = control & 0x1000, games = [advance(0x12340000, control, 1),
          advance(0x56780000, control & ~1, 0)];
        const { cores } = pair('gba', ...swap ? games.reverse() : games, 60);
        const [a, b] = swap ? cores.reverse() : cores;
        if (wide) {
          // The cable grounds the first console's input: it hears zeros.
          same(words(a, 512), count(512, i => swap ? 0x56780000 + i : 0));
          same(words(b, 512), count(512, i => swap ? 0 : 0x12340000 + i));
        }
        // An 8-bit answer is in SIODATA8, which the made-up game doesn't read:
        // that all 512 came to an end at both is the check.
        else for (const core of [a, b]) assert.notEqual(words(core, 512)[511], 0);
      });

  check('an e-Reader is the second on the cable, whichever was open', () => {
    const reader = advance(0x8000, 0x6003, 0), game = advance(0x1000, 0x6003, 1);
    reader.set(new TextEncoder().encode('PSAE'), 0xAC);
    const want = count(512, i => (0x80001000 + i * 0x10001) >>> 0);
    for (const games of [[reader, game], [game, reader]])
      for (const core of pair('gba', ...games, 60).cores) same(words(core, 512), want);
  });

  check('the same games give the same result', () => {
    const run = () => {
      const { cores, cable } = pair('gba', advance(1, 0x6003, 1), advance(2, 0x6003, 0), 20);
      return [...cores.map(c => c.linkTime()), ...cores.map(c => words(c, 512).join())].join();
    };
    assert.equal(run(), run());
  });

  check('the sound and frames of both keep pace', () => {
    const { cable } = pair('gb', gameBoy(0, 0x81), gameBoy(0, 0x80), 0);
    const heard = [0, 0];
    for (let i = 0; i < 120; i++) {
      cable.runFrame();
      cable.sounds.forEach((s, which) => { heard[which] += s.reduce((n, x) => n + x.length, 0); });
    }
    assert.ok(heard[0] > 180000 && Math.abs(heard[0] - heard[1]) < 4000, String(heard));
  });

  for (const [system, one, two, alone] of [
    ['gb', gameBoy(0, 0x81), gameBoy(0x80, 0x80), 0xFF],
    ['gba', advance(1, 0x5001, 1), advance(2, 0x5000, 0), null]])
    check(`${system}: unplugged in the middle and put back`, () => {
      const { cores, cable } = pair(system, one, two, 5);
      cable.unplug();
      for (const core of cores) for (let i = 0; i < 30; i++) core.runFrame();
      if (alone) {
        assert.equal(bytesAt(cores[0], 0xC0FF, 1)[0], alone);
        // Ended by the plug itself: no byte is left hanging.
        assert.equal(cores[0].saveState().length, cores[1].saveState().length);
      }
      const again = new LinkCable(...cores);
      for (let i = 0; i < 30; i++) again.runFrame();
      assert.ok(cores.every(c => c.video().data.length));
    });

  check('both pictures in one', () => {
    const { cable } = pair('gb', gameBoy(0, 0x81), gameBoy(0, 0x80), 3);
    const wide = cable.picture(1, false);
    assert.deepEqual([wide.width, wide.height], [328, 148]);
    const line = (x, y) => wide.data[(y * wide.width + x) * 4 + 2];
    assert.notEqual(line(4, 147), line(300, 147));      // the line is under the second only
    const tall = cable.picture(0, true);
    assert.deepEqual([tall.width, tall.height], [160, 304]);
  });
  console.log(`All ${checks} link cable checks passed`);
}
