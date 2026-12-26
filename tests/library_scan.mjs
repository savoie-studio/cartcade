// library_scan.mjs — checks the library's folder scan (player/js/library.js)
// with made-up files: each kind of game is found and named, a Color-only
// game in a .gb file counts as Game Boy Color, a ZIP is identified by the
// game inside it, and macOS leftovers, other files and damaged headers are
// left out.
//
// Usage: node tests/library_scan.mjs
import { deflateRawSync } from 'node:zlib';
import { scan, listPicked, listEntry, splitName } from '../player/js/library.js';

// Files with just enough of a header: a Game Boy game with this Color flag, a
// ZIP with one file, and the rest.
function gb(cgb) {
  const b = new Uint8Array(0x8000);
  b.set([0xCE, 0xED, 0x66, 0x66], 0x104);
  b[0x143] = cgb;
  return b;
}
function zip(name, data) {
  const body = deflateRawSync(data), n = Buffer.from(name);
  const local = Buffer.alloc(30);
  local.writeUInt32LE(0x04034b50, 0);
  local.writeUInt16LE(8, 8);
  local.writeUInt16LE(n.length, 26);
  const cen = Buffer.alloc(46); cen.writeUInt32LE(0x02014b50, 0); cen.writeUInt16LE(8, 10);
  cen.writeUInt32LE(body.length, 20);
  cen.writeUInt32LE(data.length, 24);
  cen.writeUInt16LE(n.length, 28);
  const head = Buffer.concat([local, n, body]), cd = Buffer.concat([cen, n]);
  const end = Buffer.alloc(22);
  end.writeUInt32LE(0x06054b50, 0);
  end.writeUInt16LE(1, 8);
  end.writeUInt16LE(1, 10);
  end.writeUInt32LE(cd.length, 12); end.writeUInt32LE(head.length, 16);
  return Buffer.concat([head, cd, end]);
}
const nes = new Uint8Array(0x6010); nes.set([0x4E, 0x45, 0x53, 0x1A]);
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
  ['Lib/zips/Zipped (USA).nes.zip', zip('Zipped (USA).nes', nes)],
  ['Lib/nes/._Hero (USA).nes', new Uint8Array(206)],
  ['Lib/__MACOSX/nes/Hero (USA).nes', nes],
  ['Lib/nes/notes.txt', new Uint8Array(10)],
  ['Lib/gb/Damaged.gb', new Uint8Array(0x8000)],
  ['Lib/snes/Tiny.smc', new Uint8Array(100)],
].map(([p, b]) => {
  const f = file(p, b);
  Object.defineProperty(f, 'webkitRelativePath', { value: p });
  return f;
});

const games = await scan(listPicked(files));
const got = games.map(g => `${g.path} ${g.kind}`).join('\n');
const want = [
  'gba/Advance (USA).gba gba', 'gbc/Both (Europe) (GB Compatible).gbc gbc',
  'nes/Hero (USA).nes nes', 'n64/Little (USA).n64 n64',
  'gb/Only Color (USA).gb gbc', 'gb/Pocket (Japan).gb gb', 'vb/Red (USA).vb vb',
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
console.log(bad ? `${bad} problem(s)` : 'library scan: PASS');
process.exit(bad ? 1 : 0);
