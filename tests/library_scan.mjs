// library_scan.mjs — checks the library's folder scan (player/js/library.js)
// with made-up files: each kind of game is found and named, a Color-only
// game in a .gb file counts as Game Boy Color, a ZIP is identified by the
// game inside it, and macOS leftovers, other files and damaged headers are
// left out.
//
// Usage: node tests/library_scan.mjs
import { writeZip } from '../player/js/backup.js';
import assert from 'node:assert/strict';
import { artIndex, findPicture } from '../player/js/art.js';
import { scan, pictures, listPicked, listEntry, saveNameOf,
  splitName } from '../player/js/library.js';

// Files with just enough of a header: a Game Boy game with this Color flag,
// and the rest.
function gb(cgb) {
  const b = new Uint8Array(0x8000);
  b.set([0xCE, 0xED, 0x66, 0x66], 0x104);
  b[0x143] = cgb;
  return b;
}
const zip = async files => new Uint8Array(await (await writeZip(Object.entries(files)
  .map(([name, content]) => ({ name, bytes: new Uint8Array(Buffer.from(content)) }))))
  .arrayBuffer());
const nes = new Uint8Array(0x6010); nes.set([0x4E, 0x45, 0x53, 0x1A]);
const pm = new Uint8Array(0x4000); pm.set([0x4D, 0x4E], 0x2100);
const gba = new Uint8Array(0x200); gba[0xB2] = 0x96;
const n64 = (...first) => { const b = new Uint8Array(0x8000); b.set(first); return b; };
const file = (path, bytes) => new File([bytes], path.split('/').pop());
const files = [
  ['Lib/nes/Hero (USA).nes', nes],
  ['Lib/gb/Pocket (Japan).gb', gb(0x00)],
  ['Lib/gb/Only Color (USA).gb', gb(0xC0)],
  ['Lib/gbc/Both (Europe) (GB Compatible).gbc', gb(0x80)],
  ['Lib/gba/Advance (USA).gba', gba],
  ['Lib/snes/Super (USA).sfc', new Uint8Array(0x8000)],
  ['Lib/n64/Three (USA).z64', n64(0x80, 0x37, 0x12, 0x40)],
  ['Lib/n64/Swapped (USA).v64', n64(0x37, 0x80, 0x40, 0x12)],
  ['Lib/n64/Little (USA).n64', n64(0x40, 0x12, 0x37, 0x80)],
  ['Lib/n64/Damaged.z64', new Uint8Array(0x8000)],
  ['Lib/vb/Red (USA).vb', new Uint8Array(0x8000)],
  ['Lib/vb/Cut off.vb', new Uint8Array(0x7FFF)],
  ['Lib/pm/Mini (USA).min', pm], ['Lib/pm/Damaged.min', new Uint8Array(0x4000)],
  ['Lib/gw/Ball.zip', await zip({ 'ac-01': new Uint8Array(1856), 'ball.svg': new Uint8Array(40) })],
  ['Lib/gw/Not this one.zip', await zip({ 'new.bin': new Uint8Array(9000),
    'new.svg': new Uint8Array(40) })],
  ['Lib/gw/artwork/Ball.zip', await zip({ 'default.lay': new Uint8Array(60),
    'Case.png': new Uint8Array(4096) })],
  ['Lib/zips/Zipped (USA).nes.zip', await zip({ 'Zipped (USA).nes': nes })],
  ['Lib/nes/._Hero (USA).nes', new Uint8Array(206)],
  ['Lib/__MACOSX/nes/Hero (USA).nes', nes],
  ['Lib/nes/notes.txt', new Uint8Array(10)],
  ['Lib/nes/Hero (USA).sav', new Uint8Array(8192)],
  ['Lib/nes/._Hero (USA).sav', new Uint8Array(206)],
  ['Lib/gb/Damaged.gb', new Uint8Array(0x8000)],
  ['Lib/snes/Tiny.smc', new Uint8Array(100)],
  // Box art, and what is not: a game in its folder, a picture elsewhere.
  ['Lib/snes/boxart/Super (USA).png', new Uint8Array(100)],
  ['Lib/snes/boxart/Not a game here (USA).sfc', new Uint8Array(0x8000)],
  ['Lib/snes/boxart/._Super (USA).png', new Uint8Array(100)],
  ['Lib/snes/Super (USA).png', new Uint8Array(100)],
].map(([p, b]) => {
  const f = file(p, b);
  Object.defineProperty(f, 'webkitRelativePath', { value: p });
  return f;
});

const games = await scan(listPicked(files));
const got = games.map(g => `${g.path} ${g.kind}`).join('\n');
const want = [
  'gba/Advance (USA).gba gba', 'gw/Ball.zip gw', 'gbc/Both (Europe) (GB Compatible).gbc gbc',
  'nes/Hero (USA).nes nes', 'n64/Little (USA).n64 n64',
  'pm/Mini (USA).min pm', 'gb/Only Color (USA).gb gbc', 'gb/Pocket (Japan).gb gb',
  'vb/Red (USA).vb vb',
  'snes/Super (USA).sfc snes',
  'n64/Swapped (USA).v64 n64', 'n64/Three (USA).z64 n64', 'zips/Zipped (USA).nes.zip nes',
].join('\n');
let bad = 0;
if (got !== want) { console.log(`FAIL scan\n--- got\n${got}\n--- want\n${want}`); bad++; }
const s = splitName('Zipped (USA) (Rev 1).nes.zip');
if (s.title !== 'Zipped' || s.tags !== '(USA) (Rev 1)') { console.log('FAIL splitName', s); bad++; }
// A dropped folder, as the browser's FileSystemDirectoryEntry gives it (in
// batches, as readEntries does).
function entryTree(prefixLen, paths) {
  const dir = (name, kids) => ({ name, isDirectory: true, createReader() {
    let i = 0;
    return { readEntries(ok) { const b = kids.slice(i, i + 2); i += 2; setTimeout(() => ok(b)); } };
  } });
  const build = (base) => {
    const here = new Map();
    for (const f of files) {
      const p = f.webkitRelativePath;
      if (!p.startsWith(base)) continue;
      const rest = p.slice(base.length), seg = rest.split('/');
      if (seg.length === 1)
        here.set(seg[0], { name: seg[0], isDirectory: false, file: ok => setTimeout(() => ok(f)) });
      else if (!here.has(seg[0])) here.set(seg[0], dir(seg[0], build(base + seg[0] + '/')));
    }
    return [...here.values()];
  };
  return dir('Lib', build('Lib/'));
}
const dropped = await scan(await listEntry(entryTree()));
const gotDrop = dropped.map(g => `${g.path} ${g.kind}`).join('\n');
if (gotDrop !== want) {
  console.log(`FAIL dropped folder\n--- got\n${gotDrop}\n--- want\n${want}`);
  bad++;
}
// Save files are kept at hand for the games, and aren't games themselves.
for (const listed of [listPicked(files), await listEntry(entryTree())])
  assert.deepEqual(listed.map(it => it.path).filter(p => p.endsWith('.sav')),
    ['nes/Hero (USA).sav']);
assert.equal(saveNameOf('Hero (USA) (v1.1).nes'), 'Hero (USA) (v1.1).sav');

// Box art is found by the game's name, beside the game, and by nothing else.
assert.deepEqual(pictures(listPicked(files)), ['snes/boxart/Super (USA).png']);
assert.deepEqual(pictures(await listEntry(entryTree())), ['snes/boxart/Super (USA).png']);
const art = artIndex(['snes/BoxArt/Super (USA).PNG', 'gb/boxart/Pok\u00e9 (USA).jpg',
  'boxart/Top.webp', 'nes/boxart/This _ That_ (USA).png', 'nes/boxart/Mr. Hero.png']);
for (const [game, picture] of [
  ['snes/Super (USA).sfc', 'snes/BoxArt/Super (USA).PNG'],
  ['snes/Super (Europe).sfc', undefined], ['snes/Super.sfc', undefined],
  ['gb/Super (USA).gb', undefined], ['snes/old/Super (USA).sfc', undefined],
  ['gb/Poke\u0301 (USA).gb', 'gb/boxart/Pok\u00e9 (USA).jpg'], ['Top.nes', 'boxart/Top.webp'],
  ['nes/This & That? (USA).nes', 'nes/boxart/This _ That_ (USA).png'],
  ['nes/Mr. Hero.nes', 'nes/boxart/Mr. Hero.png'],
]) assert.equal(findPicture(art, game), picture, game);

console.log(bad ? `${bad} problem(s)` : 'library scan: PASS');
process.exit(bad ? 1 : 0);
