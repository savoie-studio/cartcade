// storage.js — game saves and save states in IndexedDB, plus settings in
// localStorage. Browsers can clear this data, so export matters.

// The player was called MULTI_EMU at first. The names under which a browser
// keeps its data stay, or everyone's saves would seem to be gone.
const DB_NAME = 'multi-emu';
const DB_VERSION = 5; // 2 added the 'bios' store, 3 'library', 4 'cheats', 5 'games'
let dbPromise = null;

// A request can go unanswered for as long as another tab holds the storage,
// and then nothing would tell the user why a game doesn't open. So waiting
// ends after a while; if the answer still comes, later calls use it.
const WAIT_MS = 5000;
const NO_ANSWER = 'This browser\'s storage isn\'t answering. Close the player\'s other tabs, ' +
  'then reload this page; if that doesn\'t help, restart the browser';
let silent = false;

// The open database, made or brought up to date first where needed.
function open() {
  if (!dbPromise) {
    dbPromise = new Promise((resolve, reject) => {
      const req = indexedDB.open(DB_NAME, DB_VERSION);
      req.onupgradeneeded = () => {
        const db = req.result;
        if (!db.objectStoreNames.contains('saves')) db.createObjectStore('saves');
        if (!db.objectStoreNames.contains('states')) db.createObjectStore('states');
        if (!db.objectStoreNames.contains('bios')) db.createObjectStore('bios');
        if (!db.objectStoreNames.contains('library')) db.createObjectStore('library');
        if (!db.objectStoreNames.contains('cheats')) db.createObjectStore('cheats');
        if (!db.objectStoreNames.contains('games')) db.createObjectStore('games');
      };
      req.onsuccess = () => {
        const db = req.result;
        // Let go when another tab needs the storage to itself (to erase or
        // upgrade it), or it would wait for this one, and every tab with it.
        db.onversionchange = () => { db.close(); dbPromise = null; };
        db.onclose = () => { dbPromise = null; };
        silent = false;
        resolve(db);
      };
      req.onerror = () => reject(req.error);
      req.onblocked = () => reject(new Error('Storage is blocked by another open player tab.'));
    });
    dbPromise.catch(() => { dbPromise = null; silent = false; });
  }
  if (silent) return Promise.race([dbPromise, Promise.resolve().then(() => {
    throw new Error(NO_ANSWER);
  })]);
  return inTime(dbPromise, WAIT_MS, () => { silent = true; });
}

// The promise's own answer, or an error if it takes longer than `ms`.
function inTime(promise, ms, late) {
  let timer;
  const limit = new Promise((_, reject) => {
    timer = setTimeout(() => { late?.(); reject(new Error(NO_ANSWER)); }, ms);
  });
  return Promise.race([promise, limit]).finally(() => clearTimeout(timer));
}

// Writing a large state can take a while on a busy disk.
const WORK_MS = 20000;

// Runs one request on one store, and waits until it is safely written.
async function run(store, mode, fn) {
  const db = await open();
  return inTime(new Promise((resolve, reject) => {
    const tx = db.transaction(store, mode);
    let result;
    const req = fn(tx.objectStore(store));
    if (req) req.onsuccess = () => { result = req.result; };
    tx.oncomplete = () => resolve(result);
    tx.onerror = () => reject(tx.error);
    tx.onabort = () => reject(tx.error || new Error('Storage write was aborted.'));
  }), WORK_MS);
}

// Game saves: key -> { bytes: Uint8Array, updated: ms,
// core: 'gba 0.1.0', name }
// `core` names the core that wrote the save, and `name` the game's file
// (older records lack them).
export const saves = {
  get: key => run('saves', 'readonly', s => s.get(key)),
  put: (key, bytes, core, name) =>
    run('saves', 'readwrite', s => s.put({ bytes, updated: Date.now(), core, name }, key)),
};

// A Nintendo 64 state is 9 MB, mostly empty, so large states are kept
// compressed: `packed` is then the full length of `bytes`.
const PACK_OVER = 1 << 20;
const through = async (bytes, stream) =>
    new Uint8Array(await new Response(new Blob([bytes]).stream().pipeThrough(stream))
      .arrayBuffer());
async function pack(rec) {
  if (rec.bytes.length < PACK_OVER || typeof CompressionStream === 'undefined') return rec;
  return { ...rec, bytes: await through(rec.bytes, new CompressionStream('deflate-raw')),
    packed: rec.bytes.length };
}

// Undoes pack. Records from before states were packed come back as they are.
async function unpack(rec) {
  if (!rec?.packed) return rec;
  const { packed, ...rest } = rec,
    bytes = await through(rec.bytes, new DecompressionStream('deflate-raw'));
  if (bytes.length !== packed) throw new Error('That save state is damaged.');
  return { ...rest, bytes };
}

// Save states: key -> { bytes, thumb (data URL), created: ms, name }. Slot 0 is
// where the game was last left, which also has `save`: a checksum of the game
// save at that moment.
export const states = {
  get: async key => unpack(await run('states', 'readonly', s => s.get(key))),
  put: async (key, record) => {
    const r = await pack(record);
    return run('states', 'readwrite', s => s.put(r, key));
  },
  // Several records in one transaction, for listing them: a missing one is
  // undefined, and `bytes` are as stored.
  getMany: async keys => {
    const db = await open();
    return new Promise((resolve, reject) => {
      const tx = db.transaction('states', 'readonly');
      const store = tx.objectStore('states');
      const out = new Array(keys.length);
      keys.forEach((k, i) => { store.get(k).onsuccess = ev => { out[i] = ev.target.result; }; });
      tx.oncomplete = () => resolve(out);
      tx.onerror = () => reject(tx.error);
      tx.onabort = () => reject(tx.error || new Error('Storage read was aborted.'));
    });
  },
};

// BIOS files the user supplied: system id -> { bytes, name, added: ms }
export const biosFiles = {
  get: key => run('bios', 'readonly', s => s.get(key)),
  put: (key, record) => run('bios', 'readwrite', s => s.put(record, key)),
  delete: key => run('bios', 'readwrite', s => s.delete(key)),
};

// Library folders: id -> { id, name, handle (a folder handle, where the
// browser offers one), games: [{ path, name, kind, size }], scanned: ms }
export const library = {
  all: () => run('library', 'readonly', s => s.getAll()),
  put: record => run('library', 'readwrite', s => s.put(record, record.id)),
  delete: id => run('library', 'readwrite', s => s.delete(id)),
};

// Cheats: game key -> [{ name, code, type, on }]
export const cheats = {
  get: key => run('cheats', 'readonly', s => s.get(key)),
  put: (key, list) => run('cheats', 'readwrite', s => s.put(list, key)),
};

// What is kept about a game: key -> { name, lib, seconds, own }
// `lib` is its kind and name in the library, if it was opened from there;
// `seconds` how long it was played, and `own` its own settings (own.js).
export const games = {
  get: key => run('games', 'readonly', s => s.get(key)),
  put: (key, record) => run('games', 'readwrite', s => s.put(record, key)),
  all: () => run('games', 'readonly', s => s.getAll()),
};

// Everything a backup holds (backup.js): each store as a list of [key,
// record]. Library folders stay out: access to them can't be exported.
export const BACKUP_STORES = ['saves', 'states', 'cheats', 'bios', 'games'];
// Such data with nothing in it.
export const nothing = () => Object.fromEntries(BACKUP_STORES.map(name => [name, []]));
export const everything = {
  // With `packed`, large states stay as they are stored: quicker, for a count.
  read: async (packed = false) => {
    const db = await open();
    const found = await new Promise((resolve, reject) => {
      const tx = db.transaction(BACKUP_STORES, 'readonly'), out = {};
      for (const name of BACKUP_STORES) {
        const s = tx.objectStore(name), keys = s.getAllKeys(), all = s.getAll();
        all.onsuccess = () => { out[name] = keys.result.map((k, i) => [k, all.result[i]]); };
      }
      tx.oncomplete = () => resolve(out);
      tx.onerror = tx.onabort = () => reject(tx.error || new Error('Storage read was aborted.'));
    });
    if (!packed) for (const s of found.states) s[1] = await unpack(s[1]);
    return found;
  },
  // Deletes these records, given in the same shape: all or none.
  remove: async data => {
    const db = await open();
    return new Promise((resolve, reject) => {
      const tx = db.transaction(BACKUP_STORES, 'readwrite');
      for (const name of BACKUP_STORES)
        for (const [key] of data[name]) tx.objectStore(name).delete(key);
      tx.oncomplete = () => resolve();
      tx.onerror = tx.onabort = () => reject(tx.error || new Error('Nothing could be deleted.'));
    });
  },
  // Adds the records, replacing those with the same key: all or none.
  write: async given => {
    const data = { ...given, states: [] };
    for (const [key, r] of given.states) data.states.push([key, await pack(r)]);
    const db = await open();
    return new Promise((resolve, reject) => {
      const tx = db.transaction(BACKUP_STORES, 'readwrite');
      for (const name of BACKUP_STORES)
        for (const [key, record] of data[name]) tx.objectStore(name).put(record, key);
      tx.oncomplete = () => resolve();
      tx.onerror = tx.onabort = () => reject(tx.error || new Error('Storage write was aborted.'));
    });
  },
};

// ---- games played lately ----

const RECENT_KEY = 'multi-emu-recent', RECENT_MAX = 12;

// The library games played last, the latest first: [{ folder, path, name,
// thumb (data URL, or '') }]. The folder goes by its name, as it gets a new id
// when it is added again. The list is only a convenience, so a full or closed
// storage is no error.
export const recent = {
  all: () => {
    try {
      const list = JSON.parse(localStorage.getItem(RECENT_KEY) || '[]');
      return Array.isArray(list) ? list.filter(g => g?.path && g.name) : [];
    } catch { return []; }
  },
  put: game => {
    const others = recent.all().filter(g => g.path !== game.path || g.folder !== game.folder);
    try {
      localStorage.setItem(RECENT_KEY, JSON.stringify([game, ...others].slice(0, RECENT_MAX)));
    } catch { /* storage full or blocked */ }
  },
  // Keeps only the games `test` is true for.
  keep: test => {
    try {
      localStorage.setItem(RECENT_KEY, JSON.stringify(recent.all().filter(test)));
    } catch { /* storage blocked */ }
  },
};

// ---- settings ----

const SETTINGS_KEY = 'multi-emu-settings';

// Deletes every save, save state, cheat, BIOS file, library folder and setting
// this player keeps.
export async function eraseAll() {
  if (dbPromise) { try { (await open()).close(); } catch { /* never opened */ } dbPromise = null; }
  await inTime(new Promise((resolve, reject) => {
    const req = indexedDB.deleteDatabase(DB_NAME);
    req.onsuccess = () => resolve();
    req.onerror = () => reject(req.error);
    req.onblocked = () => reject(new Error('Close the player\'s other tabs first: they keep its ' +
      'storage open.'));
  }), WORK_MS);
  localStorage.removeItem(SETTINGS_KEY);
  localStorage.removeItem(RECENT_KEY);
}
// Reads the settings.
// Stored values replace the defaults only where they have the same kind
// (an object for an object, a number for a number...), so a damaged or
// older settings record can't leave a field unusable.
export function loadSettings(defaults) {
  const out = structuredClone(defaults);
  let stored = {};
  try {
    stored = JSON.parse(localStorage.getItem(SETTINGS_KEY) || '{}') ?? {};
  } catch { /* unreadable: defaults */ }
  if (typeof stored !== 'object' || Array.isArray(stored)) return out;
  const kind = v => (v === null ? 'null' : Array.isArray(v) ? 'array' : typeof v);
  for (const [k, v] of Object.entries(stored)) {
    if (!(k in defaults) || kind(v) === kind(defaults[k])) out[k] = v;
  }
  return out;
}
export function saveSettings(settings) {
  try {
    localStorage.setItem(SETTINGS_KEY, JSON.stringify(settings));
  } catch { /* storage full or blocked */ }
}

// Hands a file to the user, through the browser's download.
export function download(bytes, filename) {
  const url = URL.createObjectURL(
      bytes instanceof Blob ? bytes : new Blob([bytes], { type: 'application/octet-stream' }));
  const a = document.createElement('a');
  a.href = url;
  a.download = filename;
  document.body.append(a);
  a.click();
  a.remove();
  setTimeout(() => URL.revokeObjectURL(url), 1000);
}
