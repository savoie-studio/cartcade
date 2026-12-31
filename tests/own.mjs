// own.mjs — checks the settings a game keeps for itself (player/js/own.js):
// they stand in for the shared ones, changes go to the right place, and
// nothing of one game or system reaches another.
//
// Usage: node tests/own.mjs
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { OWN_GROUPS, keysOf, takeGroup, putOn, takeOff, sharedOf, ownOf } from
  '../player/js/own.js';

// Every setting named is one of the player's, and in one group only.
const app = readFileSync(new URL('../player/js/app.js', import.meta.url), 'utf8');
const defaults = /const DEFAULTS = \{(.*?)\n\};/s.exec(app)[1];
const named = OWN_GROUPS.flatMap(g => [...g.keys, ...Object.values(g.systems ?? {}).flat()]);
assert.equal(new Set(named).size, named.length);
for (const key of named) assert.match(defaults, new RegExp(`\\b${key}: `), key);

const start = () => ({ filter: 'sharp', handheldFilter: 'lcd', tvCable: 'off', ghosting: false,
  integerScale: false, trimEdges: false, brightness: 100, ownLook: {}, lcdColors: { gb: true },
  nesEdges: false, vbView: 0, vbColor: 'ff0000', gwView: 0, audioFilter: 'off',
  autofire: { gb: { buttons: ['A'], frames: 2 } },
  channelVolumes: { 'gb:Wave': 50, 'nes:Noise': 20 }, overclock: 100, runAhead: 0, gbModel: 0,
  nesRegion: 0, nesDevice: 'auto', snesDevice: 'auto', scopeTurbo: false, volume: 0.8,
  mappings: { keyboard: { gb: { A: ['key:KeyX'] }, nes: { A: ['key:KeyC'] } } } });

// A game with no groups changes nothing.
let s = start();
let held = putOn(s, {}, 'gb');
assert.deepEqual(s, start());
takeOff(s, held);
assert.deepEqual(s, start());

// Every group on, everything changed: the shared settings are as they were,
// but for what isn't the game's: the volume and other systems' parts.
for (const system of ['nes', 'gb', 'snes', 'vb', 'gw', 'n64']) {
  s = start();
  const own = Object.fromEntries(OWN_GROUPS.map(g => [g.id, takeGroup(g.id, s, system)]));
  held = putOn(s, own, system);
  assert.deepEqual(s, start(), `${system}: a copy changes nothing`);
  for (const g of OWN_GROUPS) for (const key of keysOf(g, system))
    if (typeof s[key] === 'string') s[key] = 'other';
    else if (typeof s[key] === 'number') s[key] += 1;
    else if (typeof s[key] === 'boolean') s[key] = !s[key];
  s.lcdColors[system] = false;
  s.autofire[system] = { buttons: ['B'], frames: 1 };
  s.channelVolumes[`${system}:Made up`] = 7;
  (s.mappings.pad ??= {})[system] = { B: ['btn:1'] };
  s.mappings.pad.made = { B: ['btn:2'] };             // another system's, mapped meanwhile
  s.volume = 0.1;
  const want = start();
  want.volume = 0.1;
  want.mappings.pad = { made: { B: ['btn:2'] } };
  assert.deepEqual(sharedOf(s, held), want, `${system}: shared`);
  const kept = ownOf(s, held), changed = structuredClone(s);
  takeOff(s, held);
  assert.deepEqual(s, want, `${system}: taken off`);
  // The next time the game has them all again.
  takeOff(s, putOn(s, kept, system));
  assert.deepEqual(s, want);
  putOn(s, JSON.parse(JSON.stringify(kept)), system);  // as a backup gives them back
  assert.deepEqual(s, changed, `${system}: on again`);
}

// One group leaves the others shared.
s = start();
held = putOn(s, { speed: { overclock: 200, runAhead: 1 } }, 'gb');
s.filter = 'crt';
s.overclock = 150;
assert.deepEqual(ownOf(s, held), { speed: { overclock: 150, runAhead: 1 } });
takeOff(s, held);
assert.deepEqual([s.filter, s.overclock, s.runAhead], ['crt', 100, 0]);

// Damaged values are left out. A part that is missing means the game has none.
s = start();
putOn(s, { speed: { overclock: 'x' }, controls: { mappings: 3 }, sound: null, picture: [],
  console: { gbModel: 2 } }, 'gb');
assert.deepEqual(s, { ...start(), gbModel: 2, autofire: {} });

console.log('settings of single games: PASS');
