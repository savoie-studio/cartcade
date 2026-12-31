// library.js — the game library: folders the user adds, searched with their
// subfolders for games the player runs. Each file is identified from its
// name and the first bytes of its header (a ZIP from the names inside it),
// and anything else is left out. Only names, paths and the system are
// stored; games are read from the folder when played.
//
// Two ways to add a folder: where the browser offers it (Chrome, Edge), a
// folder handle that is kept, so the library still plays after a reload
// (the browser asks again for permission to read it); elsewhere, the files of
// a folder picked with a file input, which last until the page is closed.
import { extensionOf } from './systems.js';
import { MAX_ROM_BYTES, findGwGame } from './rom.js';
import { inArtFolder, isPicture } from './art.js';

// The kinds of game the library shows, in order. Game Boy Color is its own
// kind here, though one core runs both.
export const KINDS = [
  { id: 'nes', name: 'NES' },
  { id: 'fds', name: 'Famicom Disk System' },
  { id: 'gb', name: 'Game Boy' },
  { id: 'gbc', name: 'Game Boy Color' },
  { id: 'gba', name: 'Game Boy Advance' },
  { id: 'snes', name: 'Super Nintendo' },
  { id: 'n64', name: 'Nintendo 64' },
  { id: 'vb', name: 'Virtual Boy' },
  { id: 'pm', name: 'Pokémon Mini' },
  { id: 'gw', name: 'Game & Watch' },
];

const KIND_BY_EXT = {
  nes: 'nes', fds: 'fds', gb: 'gb', gbc: 'gbc', cgb: 'gbc', gba: 'gba',
  sfc: 'snes', smc: 'snes', z64: 'n64', n64: 'n64', v64: 'n64',
  vb: 'vb', vboy: 'vb', min: 'pm'
};
const MAX_ZIP_BYTES = 256 * 1024 * 1024;

// Files macOS and Windows leave next to real ones.
function junk(name) {
  return name.startsWith('._') || name.startsWith('.') || name === 'Thumbs.db';
}
// Whether a file's name makes it worth a look inside.
function candidate(name) {
  return !junk(name) && (extensionOf(name) in KIND_BY_EXT || extensionOf(name) === 'zip');
}
// The save file that belongs to a game file: the same name, ending in .sav.
export const saveNameOf = name => `${name.replace(/\.[^.]+$/, '')}.sav`;
const isSave = name => !junk(name) && name.endsWith('.sav');

// Whether the library wants a file: a game, a save that may belong to one, or
// a picture in a box art folder.
function wantedFile(path) {
  const name = path.split('/').pop();
  return inArtFolder(path) ? isPicture(name) : candidate(name) || isSave(name);
}

// The game kind of a file, from its header: null if it isn't a game the
// player runs. `file` is a File or Blob with a name.
export async function identify(file, name = file.name) {
  const ext = extensionOf(name);
  if (ext === 'zip') return identifyZip(file);
  const kind = KIND_BY_EXT[ext];
  if (!kind || file.size > MAX_ROM_BYTES) return null;
  const head = new Uint8Array(await file.slice(0, 0x150).arrayBuffer());
  switch (kind) {
    case 'nes': return head[0] === 0x4E && head[1] === 0x45 && head[2] === 0x53 &&
      head[3] === 0x1A ? 'nes' : null;
    // With a header, or straight away the text every disk side starts with.
    case 'fds': return ['FDS\x1A', '\x01*NINTENDO-HVC*'].some(mark =>
      [...mark].every((c, i) => head[i] === c.charCodeAt(0))) ? 'fds' : null;
    case 'gb': case 'gbc':
      // The start of the Nintendo logo every cartridge carries; a Color-only
      // game (byte 0x143 = 0xC0) is a Color game whatever its name says.
      if (head.length < 0x150 || head[0x104] !== 0xCE || head[0x105] !== 0xED ||
        head[0x106] !== 0x66) return null;
      return head[0x143] === 0xC0 ? 'gbc' : kind;
    case 'gba': return head.length > 0xB2 && head[0xB2] === 0x96 ? 'gba' : null;
    case 'snes': return file.size >= 0x8000 ? 'snes' : null;   // no fixed mark to check
    // No mark either, but every cartridge's memory doubles in size.
    case 'vb': return file.size >= 0x400 && !(file.size & file.size - 1) ? 'vb' : null;
    case 'pm': {      // two letters where the cartridge starts
      const mark = new Uint8Array(await file.slice(0x2100, 0x2102).arrayBuffer());
      return mark[0] === 0x4D && mark[1] === 0x4E ? 'pm' : null;
    }
    case 'n64': {     // the same first word in each of the three byte orders
      const w = (head[0] << 24 | head[1] << 16 | head[2] << 8 | head[3]) >>> 0;
      return file.size >= 0x1000 && [0x80371240, 0x37804012, 0x40123780].includes(w) ? 'n64' : null;
    }
  }
  return null;
}

// A ZIP: the game file inside it, chosen as the player does (rom.js), by its
// name. Only the ZIP's directory, at its end, is read.
async function identifyZip(file) {
  if (file.size > MAX_ZIP_BYTES || file.size < 22) return null;
  const tailStart = Math.max(0, file.size - 65557);
  const tail = new Uint8Array(await file.slice(tailStart).arrayBuffer());
  const v = new DataView(tail.buffer);
  // Its end record, then the directory it points to (see listZip in rom.js).
  let eocd = -1;
  for (let i = tail.length - 22; i >= 0; i--) if (v.getUint32(i, true) === 0x06054b50) {
    eocd = i;
    break;
  }
  if (eocd < 0) return null;
  const count = v.getUint16(eocd + 10, true),
      cdSize = v.getUint32(eocd + 12, true), cdAt = v.getUint32(eocd + 16, true);
  if (cdAt + cdSize > file.size) return null;
  const cd = new Uint8Array(await file.slice(cdAt, cdAt + cdSize).arrayBuffer());
  const d = new DataView(cd.buffer);
  let best = null;
  const entries = [];
  for (let i = 0, p = 0; i < count && p + 46 <= cd.length; i++) {
    if (d.getUint32(p, true) !== 0x02014b50) return null;
    const size = d.getUint32(p + 24, true), nlen = d.getUint16(p + 28, true);
    const name = new TextDecoder().decode(cd.subarray(p + 46, p + 46 + nlen));
    p += 46 + nlen + d.getUint16(p + 30, true) + d.getUint16(p + 32, true);
    entries.push({ name, size });
    const base = name.split('/').pop();
    if (name.endsWith('/') || name.startsWith('__MACOSX/') || junk(base) ||
      !(extensionOf(base) in KIND_BY_EXT)) continue;
    if (!best || size > best.size) best = { size, kind: KIND_BY_EXT[extensionOf(base)] };
  }
  if (findGwGame(entries)?.program) return 'gw';
  return best && best.size <= MAX_ROM_BYTES ? best.kind : null;
}

// Identifies many files, a few at a time. items: [{ path, file }] (file may
// be a function returning a promise of a File). Returns the games:
// [{ path, name, kind, size }]. onProgress(done, total) after each.
export async function scan(listed, onProgress = () => {}) {
  const items = listed.filter(it => !inArtFolder(it.path) && !isSave(it.path.split('/').pop()));
  const games = [];
  let next = 0, done = 0;
  async function worker() {
    while (next < items.length) {
      const it = items[next++];
      try {
        const file = typeof it.file === 'function' ? await it.file() : it.file;
        const kind = await identify(file, it.path.split('/').pop());
        if (kind)
          games.push({ path: it.path, name: it.path.split('/').pop(), kind, size: file.size });
      } catch { /* unreadable: left out */ }
      onProgress(++done, items.length);
    }
  }
  await Promise.all(Array.from({ length: 8 }, worker));
  games.sort((a, b) => a.name.localeCompare(b.name, undefined,
    { sensitivity: 'base', numeric: true }) ||
      a.path.localeCompare(b.path));
  return games;
}

// The paths of the box art among the files of a folder.
export const pictures = items => items.map(it => it.path).filter(inArtFolder);

// The files wanted under a folder handle, with paths from inside it.
export async function listHandle(dir, prefix = '') {
  const out = [];
  for await (const [name, h] of dir.entries()) {
    if (h.kind === 'directory') {
      if (name === '__MACOSX' || name.startsWith('.')) continue;
      out.push(...await listHandle(h, prefix + name + '/'));
    } else if (wantedFile(prefix + name)) {
      out.push({ path: prefix + name, file: () => h.getFile() });
    }
  }
  return out;
}

// The files wanted of a folder picked with <input webkitdirectory>:
// paths start below the folder itself.
export function listPicked(files) {
  return files
    .map(f => ({ path: (f.webkitRelativePath || f.name).split('/').slice(1).join('/') || f.name,
      file: f }))
    .filter(it => wantedFile(it.path) && !it.path.split('/').includes('__MACOSX'));
}

// The files under a folder dropped on the page that `wanted` takes (by
// name and path): the library's, unless the caller asks for others (a
// FileSystemDirectoryEntry from DataTransferItem.webkitGetAsEntry). Works in
// browsers whose file dialog can't pick folders (some WebKit browsers).
export async function listEntry(dir, prefix = '',
    wanted = (name, path) => wantedFile(path)) {
  const out = [];
  const reader = dir.createReader();
  for (;;) {
    const batch = await new Promise((res, rej) => reader.readEntries(res, rej));
    if (!batch.length) break;
    for (const e of batch) {
      if (e.isDirectory) {
        if (e.name === '__MACOSX' || e.name.startsWith('.')) continue;
        out.push(...await listEntry(e, prefix + e.name + '/', wanted));
      } else if (wanted(e.name, prefix + e.name)) {
        const file = await new Promise((res, rej) => e.file(res, rej));
        out.push({ path: prefix + e.name, file });
      }
    }
  }
  return out;
}

// Reads a library game from a folder handle by its path.
export async function fileFromHandle(dir, path) {
  const parts = path.split('/');
  let d = dir;
  for (const seg of parts.slice(0, -1)) d = await d.getDirectoryHandle(seg);
  return (await d.getFileHandle(parts[parts.length - 1])).getFile();
}

// "Title (USA) (Rev 1).sfc" -> { title: 'Title', tags: '(USA) (Rev 1)' }
export function splitName(name) {
  const base = name.replace(/\.[^.]+$/, '').replace(/\.(nes|gbc?|gba|sfc|smc)$/i, '');
  const i = base.search(/\s[([]/);
  return i > 0 ? { title: base.slice(0, i), tags: base.slice(i + 1) } : { title: base, tags: '' };
}
