// backup.mjs — checks the backup ZIP (player/js/backup.js): everything
// comes back the same, other ZIP tools can open it, and a damaged or
// foreign file is refused before anything is changed.
//
// Usage: node tests/backup.mjs
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { writeBackup, readBackup, writeZip } from '../player/js/backup.js';

// Records as the player stores them, with awkward names: signs a file name
// can't have, no name, and two that differ only in case.
const key = (system, n) => `${system}:${String(n).repeat(64).slice(0, 64)}`;
const bytes = (n, f) => Uint8Array.from({ length: n }, (_, i) => f(i) & 255);
let seed = 1;
const noise = bytes(5000, () => (seed = Math.imul(seed, 1103515245) + 12345 >>> 0) >>> 16);
const data = {
  saves: [
    [key('gb', 1), { bytes: bytes(8192, i => i >> 8), updated: 1766000000000, core: 'gb 0.1.0',
    name: 'Pokémon: A/B?.gb' }],
    // no name, and won't compress
    [key('gba', 2), { bytes: noise, updated: 1766000001000 }],
    [key('n64', 6), { bytes: bytes(33280, i => i >> 5), updated: 4, core: 'n64 0.1.0',
      name: 'Three.z64' }],
    [key('nes', 3), { bytes: new Uint8Array(0), updated: 1, name: 'Same.nes' }],
    // the same file name but for case
    [key('nes', 4), { bytes: bytes(9, i => i), updated: 1, name: 'same.nes' }],
  ],
  states: [
    [`${key('gba', 2)}:slot1`, { bytes: noise, created: 1766000002000, name: 'From State.gba',
    thumb: 'data:image/png;base64,AAAA' }],
    [`${key('gb', 1)}:slot4`, { bytes: bytes(70000, () => 7), created: 5,
      name: 'Pokémon: A/B?.gb' }],
    [`${key('n64', 6)}:slot2`,
      { bytes: bytes(9 << 20, i => i >> 12), created: 6, name: 'Three.z64' }],
  ],
  cheats: [[key('gb', 1), [{ name: 'Lives "99"', code: '010238CD\n00CD38-02', type: 'auto',
    on: true },
    { name: 'x', code: 'C100:05', type: 'auto', on: false }]]],
  games: [[key('gb', 1), { name: 'Pokémon: A/B?.gb', lib: 'gb:Pokémon: A/B?.gb', seconds: 61.5,
    own: { speed: { overclock: 150 } } }]],
  bios: [
    ['gba', { bytes: bytes(16384, i => i * 3), name: 'gba_bios.bin', added: 7 }],
    ['snes', { files: [{ name: 'a.rom', label: 'DSP-1', added: 8, bytes: noise },
    { name: 'a.rom', label: 'DSP-2', added: 9, bytes: bytes(5, i => i) }] }],
  ],
};
// Every setting the player uses must be in its DEFAULTS list: an import
// drops settings that aren't.
const app = readFileSync(new URL('../player/js/app.js', import.meta.url), 'utf8');
const input = readFileSync(new URL('../player/js/input.js', import.meta.url), 'utf8');
const defaults = /const DEFAULTS = \{(.*?)\n\};/s.exec(app)[1];
const listed = new Set([...defaults.matchAll(/(\w+): /g)].map(m => m[1]));
const usedSettings = new Set([...(app + input).matchAll(/\bsettings\.(\w+)/g)].map(m => m[1]));
assert.ok(usedSettings.size >= 15, 'the settings were found');
assert.deepEqual([...usedSettings].filter(k => !listed.has(k)), [],
  'settings missing from DEFAULTS');

const settings = { volume: 0.3, mappings: { gb: { a: 'KeyQ' } } };
const zip = new Uint8Array(await (await writeBackup(data, settings)).arrayBuffer());
const back = await readBackup(zip);
assert.ok(Math.abs(back.created - Date.now()) < 60000);
assert.deepEqual(back.settings, settings);
for (const store of ['saves', 'states', 'cheats', 'bios', 'games'])
  assert.deepEqual(back[store], data[store], store);
const empty = await readBackup(new Uint8Array(await (await writeBackup({ saves: [], states: [],
  cheats: [], bios: [] }, {})).arrayBuffer()));
assert.deepEqual([empty.saves, empty.bios], [[], []]);

// Another program reads it, with names that say what each file is.
const dir = mkdtempSync(join(tmpdir(), 'cartcade-backup-'));
try {
  writeFileSync(join(dir, 'b.zip'), zip);
  const r = spawnSync('python3', ['-I', '-c',
    'import sys,zipfile\nz=zipfile.ZipFile(sys.argv[1])\nassert z.testzip() is ' +
      'None\nprint("\\n".join(sorted(z.namelist())))', join(dir, 'b.zip')],
      { encoding: 'utf8', env: { ...process.env, PYTHONIOENCODING: 'utf-8', PYTHONUTF8: '1' } });
  if (r.error)
    console.log('note: python3 not found, so the ZIP was not opened with another program');
  else {
    assert.equal(r.status, 0, r.stderr);
    assert.deepEqual(r.stdout.trim().split('\n'),
      ['backup.json', 'bios/gba - gba_bios.bin', 'bios/snes - a.rom', 'bios/snes - a.rom (2)',
      'cheats/Pokémon_ A_B_.cht',
      'saves/From State.sav', 'saves/Pokémon_ A_B_.sav', 'saves/Same.sav', 'saves/Three.sav',
      'saves/same (2).sav',
      'states/From State - slot 1.gba.mstate', 'states/Pokémon_ A_B_ - slot 4.gb.mstate',
        'states/Three - slot 2.n64.mstate']);
  }
} finally { rmSync(dir, { recursive: true, force: true }); }

// Refusals.
const refused = async (z, why) => assert.rejects(() => readBackup(z), why);
await refused(new Uint8Array(50), /isn't a ZIP file/);
await refused(zip.slice(0, zip.length / 2), /isn't a ZIP file/);
const flipped = zip.slice(), at = Buffer.from(zip).indexOf(Buffer.from(noise.slice(0, 40)));
assert.ok(at > 0, 'the noise was stored as it is');
flipped[at + 20] ^= 1;
await refused(flipped, /is damaged/);
// A ZIP with this list of contents, right or wrong.
const made = async (index, files = []) =>
  new Uint8Array(await (await writeZip([{ name: 'backup.json',
  bytes: new TextEncoder().encode(typeof index === 'string' ? index : JSON.stringify(index)) },
    ...files]))
  .arrayBuffer());
const base = { app: 'Cartcade', format: 1, saves: [], states: [], cheats: [], bios: [] };
await refused(new Uint8Array(await (await writeZip([{ name: 'game.gb', bytes: noise }]))
  .arrayBuffer()),
  /isn't a backup from this player/);
await refused(await made('{'), /another program/);
await refused(await made({ ...base, app: 'Other' }), /another program/);
// One from when the player was called MULTI_EMU still opens.
await readBackup(await made({ ...base, app: 'MULTI_EMU' }));
await refused(await made({ ...base, format: 2 }), /newer version/);
await refused(await made({ ...base, saves: undefined }), /damaged/);
await refused(await made({ ...base, saves: [{ key: key('gb', 1), file: 'saves/x.sav' }] }),
  /is missing/);
await refused(await made({ ...base, saves: [{ key: 'nonsense', file: 'backup.json' }] }),
  /damaged/);
await refused(await made({ ...base, bios: [{ key: 'other', files: [] }] }), /damaged/);
console.log('backup ZIP: PASS');
