// rom.js — reads a game file the user picked, including from a ZIP, and
// identifies it. Files never leave the browser.
import { systemForFile, systemById, extensionOf } from './systems.js';

export const MAX_ROM_BYTES = 64 * 1024 * 1024;
const MAX_ZIP_BYTES = 256 * 1024 * 1024;

// Returns { name, bytes, system } or throws a readable Error. A Game & Watch
// game has its screen's drawings in `gw` too.
export async function readGameFile(file) {
  if (extensionOf(file.name) === 'zip') return readFromZip(file);
  if (file.size > MAX_ROM_BYTES) throw new Error('That file is too large to be a game.');
  const system = systemForFile(file.name);
  if (!system) throw new Error(`"${file.name}" isn't a recognized game file.`);
  return { name: file.name, bytes: new Uint8Array(await file.arrayBuffer()), system };
}

// The game inside a ZIP.
async function readFromZip(file) {
  if (file.size > MAX_ZIP_BYTES) throw new Error('That ZIP file is too large.');
  const zip = new Uint8Array(await file.arrayBuffer());
  // macOS adds __MACOSX/._name copies (a few hundred bytes of file details)
  // with the game's own extension: skip them, and take the largest file.
  const all = listZip(zip), watch = findGwGame(all);
  if (watch) return { name: file.name, system: systemById('gw'), ...await readGwGame(zip, watch) };
  if (isGwArtwork(all))
    throw new Error('This ZIP is the artwork of a Game & Watch game. Start the game first, then ' +
      'open this again.');
  const entries = all.filter(e => !e.name.endsWith('/') && systemForFile(e.name) &&
    !e.name.startsWith('__MACOSX/') && !e.name.split('/').pop().startsWith('._'));
  if (!entries.length) throw new Error('The ZIP has no recognized game file.');
  if (entries.length > 1) entries.sort((a, b) => b.size - a.size || a.name.localeCompare(b.name));
  const entry = entries[0];
  if (entry.size > MAX_ROM_BYTES) throw new Error('The game in that ZIP is too large.');
  const bytes = await extract(zip, entry);
  const name = entry.name.split('/').pop();
  return { name, bytes, system: systemForFile(name) };
}

// ---- Game & Watch ----

// These come as a ZIP with the chip's program, for some the memory with its
// tunes, and a drawing (SVG) of each screen. The files have no extension of
// their own, so the sizes tell.
const GW_PROGRAMS = [1856, 4096], GW_TUNES = 256;
export const GW_ARTWORK = 'default.lay';     // the file every artwork ZIP has

// The program and drawings in a list of a ZIP's entries ({ name, size }), or
// null if it isn't such a game. Folders inside hold other versions of it.
export function findGwGame(entries) {
  const files = entries.filter(e => !e.name.includes('/') && !e.name.startsWith('._'));
  const drawings = files.filter(e => extensionOf(e.name) === 'svg');
  if (!drawings.length) return null;
  // With two screens, the top or left one is first.
  const second = e => /_(bottom|right)\./i.test(e.name);
  drawings.sort((a, b) => second(a) - second(b));
  return { drawings,
    program: files.find(e => GW_PROGRAMS.includes(e.size) &&
      !['svg', 'melody', 'txt'].includes(extensionOf(e.name))),
    tunes: files.find(e => extensionOf(e.name) === 'melody' && e.size === GW_TUNES) };
}

export const isGwArtwork = entries => entries.some(e => e.name === GW_ARTWORK);

// Reads such a game: what the core loads, and the drawings as text.
export async function readGwGame(zip, found) {
  if (!found.program)
    throw new Error('This ZIP has a Game & Watch screen but no program the player can run. The ' +
      'units from 2020 and 2021 are a different machine.');
  const parts = [await extract(zip, found.program)];
  if (found.tunes) parts.push(await extract(zip, found.tunes));
  const drawings = [];
  for (const e of found.drawings)
    drawings.push(new TextDecoder().decode(await extract(zip, e)));
  return { bytes: new Uint8Array(await new Blob(parts).arrayBuffer()),
    gw: { drawings, across: /_left\./i.test(found.drawings[0].name) } };
}

// ---- ZIP files ----

// The numbers below are the ZIP format's own signatures and field positions.
// Reads the ZIP central directory.
export function listZip(z) {
  const v = new DataView(z.buffer, z.byteOffset, z.byteLength);
  let eocd = -1;
  for (let i = z.length - 22; i >= Math.max(0, z.length - 65557); i--) {
    // The end record: 22 bytes, then a comment of up to 65,535.
    if (v.getUint32(i, true) === 0x06054b50) { eocd = i; break; }
  }
  if (eocd < 0) throw new Error('That ZIP file is damaged or unsupported.');
  const count = v.getUint16(eocd + 10, true);
  let p = v.getUint32(eocd + 16, true);
  const out = [];
  for (let i = 0; i < count; i++) {
    if (p + 46 > z.length || v.getUint32(p, true) !== 0x02014b50)
      throw new Error('That ZIP file is damaged or unsupported (ZIP64 is not supported).');
    const flags = v.getUint16(p + 8, true);
    const method = v.getUint16(p + 10, true);
    const csize = v.getUint32(p + 20, true);
    const size = v.getUint32(p + 24, true);
    const nlen = v.getUint16(p + 28, true), xlen = v.getUint16(p + 30, true),
      clen = v.getUint16(p + 32, true);
    const crc = v.getUint32(p + 16, true);
    const local = v.getUint32(p + 42, true);
    const name = new TextDecoder().decode(z.subarray(p + 46, p + 46 + nlen));
    out.push({ name, flags, method, csize, size, crc, local });
    p += 46 + nlen + xlen + clen;
  }
  return out;
}

// Unpacks one entry, checking its bounds, its length and its CRC-32. The
// output never grows past the size the directory declares.
export async function extract(z, e) {
  if (e.flags & 1) throw new Error('Encrypted ZIP files are not supported.');
  const damaged = () => new Error('That ZIP file is damaged.');
  const v = new DataView(z.buffer, z.byteOffset, z.byteLength);
  if (e.local + 30 > z.length || v.getUint32(e.local, true) !== 0x04034b50) throw damaged();
  const start = e.local + 30 + v.getUint16(e.local + 26, true) + v.getUint16(e.local + 28, true);
  if (start + e.csize > z.length) throw damaged();
  const data = z.subarray(start, start + e.csize);
  let out;
  // Stored as it is, or packed with Deflate, which the browser unpacks.
  if (e.method === 0) {
    if (e.csize !== e.size) throw damaged();
    out = data.slice();
  } else if (e.method === 8) {
    if (typeof DecompressionStream === 'undefined')
      throw new Error('This browser cannot unpack ZIP files; extract the game first.');
    out = await inflate(data, e.size);
  } else {
    throw new Error('That ZIP uses an unsupported compression method.');
  }
  if (crc32(out) !== e.crc) throw new Error('The game in that ZIP did not unpack correctly.');
  return out;
}

// Unpacks Deflate data that must come to exactly `size` bytes.
async function inflate(data, size) {
  const out = new Uint8Array(size);
  const reader = new Blob([data]).stream().pipeThrough(new DecompressionStream('deflate-raw'))
    .getReader();
  let n = 0;
  try {
    for (;;) {
      const { done, value } = await reader.read();
      if (done) break;
      if (n + value.length > size)
        throw new Error('The game in that ZIP did not unpack correctly.');
      out.set(value, n);
      n += value.length;
    }
  } catch (err) {
    reader.cancel().catch(() => {});
    throw err.message.startsWith('The game') ? err : new Error('The game in that ZIP did not ' +
      'unpack correctly.');
  }
  if (n !== size) throw new Error('The game in that ZIP did not unpack correctly.');
  return out;
}

// The checksum ZIP files carry, by a table made at first use.
let crcTable = null;
export function crc32(bytes) {
  if (!crcTable) {
    crcTable = new Uint32Array(256);
    for (let i = 0; i < 256; i++) {
      let c = i;
      for (let k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320 ^ (c >>> 1) : c >>> 1;
      crcTable[i] = c >>> 0;
    }
  }
  let crc = 0xFFFFFFFF;
  for (let i = 0; i < bytes.length; i++) crc = crcTable[(crc ^ bytes[i]) & 255] ^ (crc >>> 8);
  return (crc ^ 0xFFFFFFFF) >>> 0;
}

// SHA-256 hex of the game, used to key saves and states to the exact file.
export async function hashBytes(bytes) {
  if (!crypto?.subtle)
    throw new Error('Open the player from http://localhost, not a file, so saves can be keyed ' +
      'securely.');
  const d = new Uint8Array(await crypto.subtle.digest('SHA-256', bytes));
  return Array.from(d, b => b.toString(16).padStart(2, '0')).join('');
}
