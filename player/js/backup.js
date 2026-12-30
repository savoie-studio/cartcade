// backup.js — everything the player keeps, as one ZIP file, and back.
//
// backup.json lists every record with its key and points to the files beside
// it: saves/*.sav and states/*.mstate (each also works with Import save and
// Import state) and bios/*. Cheats, settings and what is kept about each game
// (its time played and own settings) are in backup.json itself;
// cheats/*.cht are copies for Import cheats and other emulators, and aren't
// read back.
// Library folders aren't included: a browser's access to a folder can't be
// written to a file.
import { SYSTEMS } from './systems.js';
import { listZip, extract, crc32 } from './rom.js';
import { writeCht } from './cheats.js';

const FORMAT = 1;
const MAX_FILE = 64 << 20;
const GAME_KEY = /^([a-z0-9]+):[0-9a-f]{64}(?::2)?$/;     // :2 is a second copy's (app.js)
const STATE_KEY = /^([a-z0-9]+:[0-9a-f]{64}):slot\d+$/;

// ---- writing a ZIP ----

// Packs with the browser's own Deflate; null where it has none.
async function deflate(bytes) {
  if (typeof CompressionStream === 'undefined') return null;
  const stream = new Blob([bytes]).stream().pipeThrough(new CompressionStream('deflate-raw'));
  return new Uint8Array(await new Response(stream).arrayBuffer());
}

// files: [{ name, bytes, date: ms }]. Returns a Blob.
export async function writeZip(files) {
  if (files.length > 0xFFFF) throw new Error('There are too many files for one ZIP.');
  const parts = [], directory = [];
  let at = 0;
  for (const { name, bytes, date } of files) {
    const packed = await deflate(bytes);
    const data = packed && packed.length < bytes.length ? packed : bytes;
    const label = new TextEncoder().encode(name), d = new Date(date || Date.now());
    // The file's entry in the directory at the ZIP's end. The fields:
    // signature, versions, flags, method, time, date, checksum, both sizes, the
    // name's length, and where the file starts.
    const h = new DataView(new ArrayBuffer(46));
    h.setUint32(0, 0x02014b50, true);
    h.setUint16(4, 20, true); h.setUint16(6, 20, true);
    h.setUint16(8, 0x800, true);                                    // names are UTF-8
    h.setUint16(10, data === bytes ? 0 : 8, true);
    h.setUint16(12, d.getHours() << 11 | d.getMinutes() << 5 | d.getSeconds() >> 1, true);
    h.setUint16(14, Math.max(0, d.getFullYear() - 1980) << 9 | d.getMonth() + 1 << 5 | d.getDate(),
      true);
    h.setUint32(16, crc32(bytes), true);
    h.setUint32(20, data.length, true); h.setUint32(24, bytes.length, true);
    h.setUint16(28, label.length, true);
    h.setUint32(42, at, true);
    // A local header is the directory's own bytes 6 to 31 after its magic.
    const local = new Uint8Array(30);
    new DataView(local.buffer).setUint32(0, 0x04034b50, true);
    local.set(new Uint8Array(h.buffer, 6, 26), 4);
    parts.push(local, label, data);
    directory.push(new Uint8Array(h.buffer), label);
    at += 30 + label.length + data.length;
    if (at > 0xF0000000) throw new Error('There is too much data for one ZIP.');
  }
  // The record that ends the ZIP: how many files, and where the directory is.
  const size = directory.reduce((n, p) => n + p.length, 0), end = new DataView(new ArrayBuffer(22));
  end.setUint32(0, 0x06054b50, true);
  end.setUint16(8, files.length, true); end.setUint16(10, files.length, true);
  end.setUint32(12, size, true); end.setUint32(16, at, true);
  return new Blob([...parts, ...directory, new Uint8Array(end.buffer)],
    { type: 'application/zip' });
}

// ---- the backup ----

// data: { saves, states, cheats, bios, games }, each a list of [key, record] as
// storage.js keeps them. Returns a Blob.
export async function writeBackup(data, settings) {
  const files = [], used = new Set(), names = new Map();
  // Saves from before names were kept take theirs from the game's states.
  for (const [key, r] of data.states) {
    const m = STATE_KEY.exec(key);
    if (m && r.name) names.set(m[1], r.name);
  }
  for (const [key, r] of [...data.games ?? [], ...data.saves]) if (r.name) names.set(key, r.name);
  // A game's name for its files, without the ending.
  const nameOf = key => (names.get(key) ??
      `${key.split(':')[0]} game ${key.split(':')[1]?.slice(0, 8)}`)
      .replace(/\.[^.]{1,4}$/, '');
  // Puts a file in the backup under a name every system allows, numbered if
  // taken. Returns the name.
  const add = (folder, base, ext, bytes, date) => {
    const clean = base.replace(/[\\/:*?"<>|\u0000-\u001f]/g, '_').replace(/^\.+/, '_')
      .slice(0, 150);
    let name, n = 1;
    do name = `${folder}/${clean}${n > 1 ? ` (${n})` : ''}${ext}`;
    while (++n && used.has(name.toLowerCase()));
    used.add(name.toLowerCase());
    files.push({ name, bytes, date });
    return name;
  };
  const place = slot => (slot === '0' ? 'last played' : `slot ${slot}`);
  const index = {
    app: 'Cartcade', format: FORMAT, created: Date.now(), settings,
    saves: data.saves.map(([key, { bytes, ...rest }]) =>
        ({ key, ...rest, file: add('saves', nameOf(key), '.sav', bytes, rest.updated) })),
    states: data.states.map(([key, { bytes, ...rest }]) => {
      const game = STATE_KEY.exec(key)?.[1] ?? key;
      return { key, ...rest,
          file: add('states', `${nameOf(game)} - ${place(key.split('slot')[1])}`,
            `.${key.split(':')[0]}.mstate`,
          bytes, rest.created) };
    }),
    cheats: data.cheats.map(([key, list]) => ({ key, name: names.get(key), list })),
    games: (data.games ?? []).map(([key, r]) => ({ key, ...r })),
    bios: data.bios.map(([key, r]) => ({ key, several: !!r.files,
      files: (r.files ?? [r]).map(({ bytes, ...rest }) =>
          ({ ...rest, file: add('bios', `${key} - ${rest.name}`, '', bytes, rest.added) })) })),
  };
  for (const [key, list] of data.cheats)
    add('cheats', nameOf(key), '.cht', new TextEncoder().encode(writeCht(list)), index.created);
  files.unshift({ name: 'backup.json',
      bytes: new TextEncoder().encode(JSON.stringify(index, null, 1)), date: index.created });
  return writeZip(files);
}

// Reads a backup back into { created, settings, saves, states, cheats, bios,
// games }; one from before games were kept has none of those.
// Every file is unpacked and checked first; anything wrong throws.
export async function readBackup(zip) {
  const wrong = why => new Error(`This backup can't be imported: ${why}.`);
  let entries;
  try {
    entries = new Map(listZip(zip).map(e => [e.name, e]));
  } catch {
    throw wrong('it isn\'t a ZIP file, or it is damaged');
  }
  // One of the files inside, unpacked.
  const file = async name => {
    const e = entries.get(name);
    if (!e) throw wrong(`${name} is missing from it`);
    if (e.size > MAX_FILE) throw wrong(`${name} is too large`);
    try { return await extract(zip, e); } catch { throw wrong(`${name} is damaged`); }
  };
  if (!entries.has('backup.json'))
    throw new Error('This ZIP isn\'t a backup from this player (it has no backup.json).');
  let index;
  try { index = JSON.parse(new TextDecoder().decode(await file('backup.json'))); }
  catch { /* reported below */ }
  // MULTI_EMU was the player's first name.
  if (!['Cartcade', 'MULTI_EMU'].includes(index?.app))
    throw wrong('its backup.json is damaged or from another program');
  if (!(index.format <= FORMAT)) throw wrong('it was made by a newer version of this player');
  // Parts of backup.json, checked to be what they should be.
  const list = name => {
    if (!Array.isArray(index[name])) throw wrong('its backup.json is damaged');
    return index[name];
  };
  const key = (k, pattern) => {
    if (typeof k !== 'string' || !pattern.test(k)) throw wrong('its backup.json is damaged');
    return k;
  };
  const out = { created: +index.created || 0, settings: index.settings, saves: [], states: [],
    cheats: [], bios: [], games: [] };
  if (typeof out.settings !== 'object' || !out.settings || Array.isArray(out.settings))
    out.settings = null;
  for (const { key: k, file: f, ...rest } of list('saves'))
    out.saves.push([key(k, GAME_KEY), { ...rest, bytes: await file(f) }]);
  for (const { key: k, file: f, ...rest } of list('states')) {
    if (!/^data:image\//.test(rest.thumb ?? '')) delete rest.thumb;
    out.states.push([key(k, STATE_KEY), { ...rest, bytes: await file(f) }]);
  }
  for (const { key: k, list: cheats } of list('cheats')) {
    if (!Array.isArray(cheats) ||
        cheats.some(c => typeof c?.name !== 'string' || typeof c.code !== 'string'))
      throw wrong('its backup.json is damaged');
    out.cheats.push([key(k, GAME_KEY),
        cheats.map(c => ({ name: c.name, code: c.code, type: String(c.type ?? 'auto'),
          on: !!c.on }))]);
  }
  for (const { key: k, name, lib, seconds, own } of index.games ? list('games') : []) {
    const text = v => (typeof v === 'string' ? v : undefined);
    out.games.push([key(k, GAME_KEY), { name: text(name), lib: text(lib),
      seconds: seconds > 0 ? +seconds : 0,
      own: own && typeof own === 'object' && !Array.isArray(own) ? own : {} }]);
  }
  for (const { key: k, several, files } of list('bios')) {
    if (!SYSTEMS.some(s => s.id === k) || !Array.isArray(files))
      throw wrong('its backup.json is damaged');
    const kept = [];
    for (const { file: f, ...rest } of files) kept.push({ ...rest, bytes: await file(f) });
    if (kept.length) out.bios.push([k, several ? { files: kept } : kept[0]]);
  }
  return out;
}
