// features.mjs — checks the rules for turning systems and features off
// (player/js/features.js): what goes with what, what comes back, whose a
// stored save is, and that the page and the modules name only what exists.
//
// Usage: node tests/features.mjs
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { FEATURES, SYSTEM_COUNT, isOn, goesWith, lessWithout, waysOn, listed, featuresOfName,
  featuresOfGame, dataOf, forgetSettings } from '../player/js/features.js';
import { SYSTEMS } from '../player/js/systems.js';
import { KINDS } from '../player/js/library.js';
import { ACCESSORIES, accessoryFor } from '../player/js/accessories.js';
import { DEVICE } from '../player/js/core.js';
import { writeBackup, readBackup } from '../player/js/backup.js';

const ids = FEATURES.map(f => f.id);
assert.equal(new Set(ids).size, ids.length);
assert.deepEqual(ids.slice(0, SYSTEM_COUNT).sort(),
  SYSTEMS.map(s => s.id).filter(id => id !== 'test').sort());
// Every name used anywhere is one of them.
for (const f of FEATURES)
  for (const id of [...f.needs ?? [], ...f.any ?? [], ...Object.keys(f.less ?? {})])
    assert(ids.includes(id), `${f.id} names ${id}`);
for (const k of KINDS) assert(ids.includes(featuresOfName(k.id, 'x')[0]), k.id);
for (const all of Object.values(ACCESSORIES))
  for (const [id, a] of Object.entries(all)) if (id !== 'pad') assert(ids.includes(a.feature), id);
const page = readFileSync(new URL('../player/index.html', import.meta.url), 'utf8');
for (const [, list] of page.matchAll(/data-for="([^"]*)"/g))
  for (const id of list.split(' ')) assert(ids.includes(id), `index.html names ${id}`);
const app = readFileSync(new URL('../player/js/app.js', import.meta.url), 'utf8');
for (const [, id] of app.matchAll(/(?:enabled|gone\.includes)\('(\w+)'\)/g))
  assert(ids.includes(id), `app.js names ${id}`);

// Whatever is turned off, in any order: what goes with it is exactly what was
// on and needs it, and the shortest way back turns it on.
assert(ids.every(id => isOn(id, [])));
assert(isOn('test', ids));
for (const a of ids) for (const b of ids) {
  const off = a === b ? [a] : [a, b];
  if (isOn(b, [a])) for (const id of ids) {
    const went = id === b || goesWith(b, [a]).includes(id);
    assert.equal(isOn(id, off), isOn(id, [a]) && !went, `${id} after ${off}`);
  }
  for (const id of ids) for (const way of waysOn(id, off))
    assert(isOn(id, off.filter(i => !way.includes(i))), `${id} on after ${off}`);
}
assert.deepEqual(goesWith('link', []), ['printer']);
assert.deepEqual(goesWith('gb', []), ['printer', 'camera', 'sgb', 'transfer']);
assert.deepEqual(goesWith('gba', []), ['ereader']);
assert.deepEqual(goesWith('gba', ['gb']), ['link', 'ereader']);
assert.equal(lessWithout('link', []).length, 1);
assert.equal(lessWithout('link', ['ereader']).length, 0);
assert.equal(lessWithout('gba', []).length, 0);         // the e-Reader goes too
assert.deepEqual(waysOn('link', ['gb', 'gba']), [['link', 'gb'], ['link', 'gba']]);
assert.deepEqual(waysOn('printer', ['gb', 'gba', 'link']), [['printer', 'gb', 'link']]);
assert.equal(listed(['A', 'B', 'C'], 'or'), 'A, B or C');

// Accessories that are off are neither chosen nor put in by themselves.
const without = id => f => f !== id;
assert.equal(accessoryFor('nes', 'gun', 0, 1, without('guns')), 'pad');
assert.equal(accessoryFor('nes', 'auto', DEVICE.GUN, 1, without('guns')), 'pad');
assert.equal(accessoryFor('snes', 'auto', 0, 3, without('multitap')), 'pad');
assert.equal(accessoryFor('snes', 'mouse2', 0, 1, without('guns')), 'mouse2');

// Cartridges that are a feature themselves, by name and by header.
assert.deepEqual(featuresOfName('gba', 'e-Reader (USA).gba'), ['gba', 'ereader']);
assert.deepEqual(featuresOfName('gba', 'Card e-Reader+ (Japan).zip'), ['gba', 'ereader']);
assert.deepEqual(featuresOfName('gba', 'Some Game (USA) (e-Reader).gba'), ['gba']);
assert.deepEqual(featuresOfName('gb', 'Game Boy Camera (USA, Europe).gb'), ['gb', 'camera']);
assert.deepEqual(featuresOfName('gbc', 'x.gbc'), ['gb']);
const header = (at, ...values) => {
  const rom = new Uint8Array(0x200);
  rom.set(values, at);
  return rom;
};
const game = (id, bytes) => featuresOfGame({ system: { id }, bytes });
assert.deepEqual(game('gba', header(0xAC, 0x50, 0x53, 0x41, 0x45)), ['gba', 'ereader']);
assert.deepEqual(game('gb', header(0x147, 0xFC)), ['gb', 'camera']);
assert.deepEqual(game('gb', header(0x147, 0x1B)), ['gb']);
assert.deepEqual(game('test', new Uint8Array(0)), ['test']);

// Whose the stored records are.
const key = (system, n) => `${system}:${String(n).repeat(64)}`;
const data = {
  saves: [[key('nes', 1), { name: 'Cart.nes' }], [key('nes', 2), { name: 'Disk.fds' }],
    [key('nes', 3), {}], [key('gba', 4), { name: 'e-Reader (USA).gba' }],
    [key('gba', 5), { name: 'Other.gba' }], [`${key('gb', 6)}:2`, { name: 'Second copy of A.gb' }],
    [key('gb', 7), { name: 'Pocket Camera (Japan).gb' }], [key('vb', 8), { name: 'V.vb' }]],
  states: [[`${key('nes', 2)}:slot1`, { name: 'Disk.fds' }], [`${key('vb', 8)}:slot2`, {}]],
  cheats: [[key('nes', 2), []], [key('nes', 9), []], [key('vb', 8), []]],
  bios: [['fds', {}], ['gb', {}]],
};
const count = id => {
  const d = dataOf(id, data);
  return [d.saves.length, d.states.length, d.cheats.length, d.bios.length, d.unsure];
};
assert.deepEqual(count('nes'), [2, 0, 0, 0, 1]);
assert.deepEqual(count('fds'), [1, 1, 1, 1, 1]);
assert.deepEqual(count('gb'), [2, 0, 0, 1, 0]);
assert.deepEqual(count('gba'), [2, 0, 0, 0, 0]);
assert.deepEqual(count('ereader'), [1, 0, 0, 0, 0]);
assert.deepEqual(count('camera'), [1, 0, 0, 0, 0]);
assert.deepEqual(count('link'), [1, 0, 0, 0, 0]);
assert.deepEqual(count('vb'), [1, 1, 1, 0, 0]);
assert.deepEqual(count('cheats'), [0, 0, 3, 0, 0]);
assert.deepEqual(count('mouse'), [0, 0, 0, 0, 0]);
assert.deepEqual(count('snes'), [0, 0, 0, 0, 0]);
data.bios = [];                                     // no disk games without one
assert.deepEqual(count('nes'), [2, 0, 1, 0, 0]);

// The settings that go back to the defaults.
const defaults = { nesRegion: 0, nesEdges: false, nesDevice: 'auto', diskAuto: true, vbView: 0,
  vbColor: 'ff0000' };
const settings = () => ({ nesRegion: 2, nesEdges: true, nesDevice: 'gun', diskAuto: false,
  vbView: 3, vbColor: 'ffffff', off: ['nes'], lcdColors: { gb: true },
  autofire: { nes: {}, vb: {} }, mappings: { keyboard: { nes: 1, vb: 2 } },
  channelVolumes: { 'nes:Noise': 5, 'vb:Wave 1': 6 } });
let s = settings();
forgetSettings('nes', s, defaults);
assert.deepEqual([s.nesRegion, s.nesEdges, s.mappings.keyboard.nes, s.vbView], [0, true, 1, 3]);
s = settings();
s.off.push('fds');
forgetSettings('nes', s, defaults);
assert.deepEqual([s.nesEdges, s.nesDevice, s.mappings, s.channelVolumes], [false, 'auto',
  { keyboard: { vb: 2 } }, { 'vb:Wave 1': 6 }]);
s = settings();
forgetSettings('vb', s, defaults);
assert.deepEqual([s.vbView, s.vbColor, s.mappings.keyboard, s.lcdColors, s.autofire],
  [0, 'ff0000', { nes: 1 }, { gb: true }, { nes: {} }]);

// The copy offered before deleting is a backup of that data alone. It has no
// settings, so importing it changes none.
const part = dataOf('vb', { saves: [[key('vb', 8), { name: 'V.vb', bytes: Uint8Array.of(1, 2) }],
  [key('nes', 1), { name: 'Cart.nes', bytes: Uint8Array.of(3) }]], states: [], cheats: [],
  bios: [] });
const zip = new Uint8Array(await (await writeBackup(part, null)).arrayBuffer());
const back = await readBackup(zip);
assert.equal(back.settings, null);
assert.deepEqual(back.saves.map(([k, r]) => [k, [...r.bytes]]), [[key('vb', 8), [1, 2]]]);

console.log('systems and features: PASS');
