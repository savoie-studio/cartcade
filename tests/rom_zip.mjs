// rom_zip.mjs — checks the player's ZIP reader (player/js/rom.js) against
// ZIP files built here: good stored and deflated entries, and damaged ones
// that must be refused with a readable message.
//
// Usage: node tests/rom_zip.mjs
import { deflateRawSync } from 'node:zlib';
import { readGameFile } from '../player/js/rom.js';

function crc32(b) {
  let c = ~0;
  for (const x of b) {
    c ^= x;
    for (let k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320 ^ (c >>> 1) : c >>> 1;
  }
  return ~c >>> 0;
}

// Builds a one-entry ZIP. `bend` can change fields to damage it.
function zip(name, data, { method = 8, bend = {} } = {}) {
  const body = method === 8 ? deflateRawSync(data) : Buffer.from(data);
  const f = { crc: crc32(data), csize: body.length, size: data.length, ...bend };
  const n = Buffer.from(name);
  const local = Buffer.alloc(30);
  local.writeUInt32LE(0x04034b50, 0);
  local.writeUInt16LE(method, 8);
  local.writeUInt32LE(f.crc, 14);
  local.writeUInt32LE(f.csize, 18);
  local.writeUInt32LE(f.size, 22);
  local.writeUInt16LE(n.length, 26);
  const cen = Buffer.alloc(46); cen.writeUInt32LE(0x02014b50, 0); cen.writeUInt16LE(method, 10);
  cen.writeUInt32LE(f.crc, 16);
  cen.writeUInt32LE(f.csize, 20);
  cen.writeUInt32LE(f.size, 24);
  cen.writeUInt16LE(n.length, 28);
  cen.writeUInt32LE(f.local ?? 0, 42);
  const head = Buffer.concat([local, n, body]);
  const end = Buffer.alloc(22);
  end.writeUInt32LE(0x06054b50, 0);
  end.writeUInt16LE(1, 8);
  end.writeUInt16LE(1, 10);
  end.writeUInt32LE(46 + n.length, 12); end.writeUInt32LE(head.length, 16);
  return Buffer.concat([head, cen, n, end]);
}

const file = (bytes, name = 'game.zip') => ({ name, size: bytes.length,
  arrayBuffer: async () => bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset + bytes.length) });
const game = Buffer.alloc(40000, 0); for (let i = 0; i < game.length; i++) game[i] = (i * 7) & 255;

// [label, file, a part of the message it is refused with, or null if it is
// good]
const cases = [
  ['stored entry', zip('a.gb', game, { method: 0 }), null],
  ['deflated entry', zip('a.gb', game), null],
  ['stored entry shorter than declared',
    zip('a.gb', game.subarray(0, 16), { method: 0, bend: { size: 0x4000 } }),
  'damaged'],
  ['deflated entry longer than declared', zip('a.gb', game, { bend: { size: 100 } }),
    'did not unpack'],
  ['deflated entry shorter than declared', zip('a.gb', game, { bend: { size: game.length + 5 } }),
    'did not unpack'],
  ['wrong CRC', zip('a.gb', game, { bend: { crc: 1 } }), 'did not unpack'],
  ['local header past the end', zip('a.gb', game, { bend: { local: 1e7 } }), 'damaged'],
  ['data past the end', zip('a.gb', game, { method: 0, bend: { csize: 1e7, size: 1e7 } }),
    'damaged'],
  ['no game inside', zip('readme.txt', game), 'no recognized game'],
];

let failed = 0;
for (const [label, bytes, expect] of cases) {
  let result;
  try {
    const g = await readGameFile(file(bytes));
    result = g.bytes.length === game.length && Buffer.from(g.bytes).equals(game) ? null
      : 'wrong bytes';
  }
  catch (err) { result = err.message; }
  const ok = expect === null ? result === null : (result ?? '').includes(expect);
  if (!ok) failed++;
  console.log(`${ok ? 'pass' : 'FAIL'}  ${label}${result ? `: ${result}` : ''}`);
}
console.log(failed ? `${failed} ZIP check(s) failed` : 'All ZIP checks passed');
process.exit(failed ? 1 : 0);
