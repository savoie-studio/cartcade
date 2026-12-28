// features.js — the systems and features the user can turn off, and what
// depends on what. Nothing here touches the page or the storage.
//
// settings.off holds the ids the user turned off. Something that needs one of
// those is off too, but isn't added to the list: it comes back by itself, as
// it was, once what it needs is on again.

// name: in the list and in sentences. about: a line under it.
// needs: all of these must be on. any: at least one of these must be.
// less: what it can no longer do, though it stays on, without another one.
// title: for a feature that is a cartridge of its own, the names it goes by
// (library.js knows a game only by its name), with `system` it belongs to.
// settings: what goes back to the defaults when its data is deleted.
export const FEATURES = [
  { id: 'nes', name: 'NES', settings: ['nesRegion'] },
  { id: 'fds', name: 'Famicom Disk System', settings: ['diskAuto'] },
  { id: 'gb', name: 'Game Boy / Color', settings: ['gbModel'] },
  { id: 'gba', name: 'Game Boy Advance', settings: [] },
  { id: 'snes', name: 'Super Nintendo', settings: ['snesDevice', 'scopeTurbo'] },
  { id: 'n64', name: 'Nintendo 64', settings: ['n64Paks', 'n64GbGames'] },
  { id: 'vb', name: 'Virtual Boy', settings: ['vbView', 'vbColor'] },
  { id: 'pm', name: 'Pokémon Mini', settings: [] },
  { id: 'gw', name: 'Game & Watch', settings: ['gwView'] },

  { id: 'link', name: 'Link cable', about: 'Two handheld games side by side.',
    any: ['gb', 'gba'] },
  { id: 'printer', name: 'Game Boy Printer', about: 'Prints on paper you can save.',
    needs: ['gb', 'link'] },
  { id: 'camera', name: 'Game Boy Camera', about: 'The Camera cartridge and its pictures.',
    needs: ['gb'], system: 'gb', title: /^(game\s?boy|pocket) camera\b/i },
  { id: 'sgb', name: 'Super Game Boy', about: 'Borders and colors for Game Boy games.',
    needs: ['gb'] },
  { id: 'ereader', name: 'e-Reader', about: 'The e-Reader cartridge and its cards.',
    needs: ['gba'], system: 'gba', title: /^(card )?e-?reader\b/i,
    less: { link: 'The e-Reader can\'t send cards to Super Mario Advance 4 or Pokémon Ruby and ' +
      'Sapphire.' } },
  { id: 'transfer', name: 'Transfer Pak', about: 'Game Boy games in a Nintendo 64 controller.',
    needs: ['n64', 'gb'] },
  { id: 'guns', name: 'Light guns', about: 'The Zapper and the Super Scope.',
    any: ['nes', 'fds', 'snes'] },
  { id: 'paddle', name: 'Arkanoid paddle', about: 'For the NES.', any: ['nes', 'fds'] },
  { id: 'mouse', name: 'Super Nintendo mouse', about: 'For Mario Paint and others.',
    needs: ['snes'] },
  { id: 'multitap', name: 'Four Score and multitap', about: 'For three to five players.',
    any: ['nes', 'fds', 'snes'] },
  { id: 'autofire', name: 'Autofire', about: 'A button held counts as pressed again and again.' },
  { id: 'capture', name: 'Screenshots and clips',
    about: 'Saves the picture, or a video of the game, as a file.' },
  { id: 'cheats', name: 'Cheats', about: 'Cheat codes and the value search.' },
  { id: 'boxart', name: 'Box art', about: 'Pictures of the games in the library.',
    settings: ['covers', 'hiddenArt'] },
  { id: 'tv', name: 'TV view', about: 'Large text, for a controller from the couch.' },
];
// The first ones are systems, the rest features.
export const SYSTEM_COUNT = 9;

export const featureById = id => FEATURES.find(f => f.id === id);
export const nameOf = id => featureById(id).name;

// "A", "A and B", "A, B and C"; or with another word for "and".
export function listed(names, and = 'and') {
  return names.length < 2 ? names.join('')
    : `${names.slice(0, -1).join(', ')} ${and} ${names.at(-1)}`;
}

// Whether something is on: not turned off, and what it needs is on. Anything
// that isn't in the list (the test system) always is.
export function isOn(id, off) {
  const f = featureById(id);
  if (!f) return true;
  return !off.includes(id) && (f.needs ?? []).every(n => isOn(n, off)) &&
    (!f.any || f.any.some(n => isOn(n, off)));
}

// What is on now and goes off along with this one.
export function goesWith(id, off) {
  const after = [...off, id];
  return FEATURES.filter(f => f.id !== id && isOn(f.id, off) && !isOn(f.id, after))
    .map(f => f.id);
}

// What the ones that stay on can't do without it and what goes with it.
export function lessWithout(id, off) {
  const after = [...off, id];
  return FEATURES.filter(f => isOn(f.id, after)).flatMap(f => Object.entries(f.less ?? {})
    .filter(([other]) => isOn(other, off) && !isOn(other, after)).map(([, text]) => text));
}

// The ways to turn one on: for each, everything that must leave the list, this
// one included. There are several where any one of some systems will do.
export function waysOn(id, off) {
  const all = new Set();
  const add = i => {
    all.add(i);
    for (const n of featureById(i).needs ?? []) if (!all.has(n)) add(n);
  };
  add(id);
  const open = [...all].map(featureById)
    .find(f => f.any && !f.any.some(n => all.has(n) || isOn(n, off)));
  return open ? open.any.map(n => [...all, n]) : [[...all]];
}

// What it needs, in words, or ''.
export function needsText(id) {
  const { needs, any } = featureById(id);
  if (needs) return `Needs ${listed(needs.map(nameOf))}.`;
  return any ? `Needs ${listed(any.map(nameOf), 'or')}.` : '';
}

// ---- games ----

// The features a library game needs: its system, and the one that is this very
// cartridge. `kind` is library.js's, where Color games have one of their own.
export function featuresOfName(kind, name) {
  const system = kind === 'gbc' ? 'gb' : kind;
  const own = FEATURES.find(f => f.title && f.system === system && f.title.test(name));
  return own ? [system, own.id] : [system];
}

// The same for a game that was read, which is known by its header.
export function featuresOfGame({ system, bytes }) {
  const code = String.fromCharCode(...bytes.subarray(0xAC, 0xAF));
  if (system.id === 'gba' && code === 'PSA') return ['gba', 'ereader'];
  if (system.id === 'gb' && bytes[0x147] === 0xFC) return ['gb', 'camera'];
  return [system.id];
}

// ---- what is stored ----

const STORES = ['saves', 'states', 'cheats', 'bios', 'games'];

// The part of the stored data (lists of [key, record], as storage.js gives
// them) that belongs to a system or feature, in the same shape. A key starts
// with the core's name, and the disk system shares the NES's, so a disk game is
// told by its file's name. Cheats have no name of their own; where no save or
// state of the game has one either, and a disk BIOS is there, they are left
// alone and counted in `unsure`.
export function dataOf(id, data) {
  const out = { saves: [], states: [], cheats: [], bios: [], games: [], unsure: 0 };
  const f = featureById(id), names = new Map();
  const game = key => key.split(':').slice(0, 2).join(':');
  for (const [key, r] of [...data.states, ...data.games ?? [], ...data.saves])
    if (r.name) names.set(game(key), r.name);
  const disks = data.bios.some(([key]) => key === 'fds');
  const mine = (store, key) => {
    if (id === 'link') return store !== 'bios' && key.endsWith(':2');
    if (id === 'cheats') return store === 'cheats';
    if (store === 'bios') return key === id;
    const system = key.split(':')[0], name = names.get(game(key));
    if (f.title) return system === f.system && !!name && f.title.test(name);
    if (system !== 'nes' || (id !== 'nes' && id !== 'fds')) return system === id;
    if (!name && store === 'cheats' && disks) { out.unsure++; return false; }
    return (id === 'fds') === /\.fds$/i.test(name ?? '');
  };
  for (const store of STORES)
    out[store] = (data[store] ?? []).filter(([key]) => mine(store, key));
  return out;
}

// Puts the settings of a system or feature back to the defaults. The NES and
// the disk system share their buttons, sound channels and the rest, which stay
// while the other one is on.
export function forgetSettings(id, settings, defaults) {
  for (const key of featureById(id).settings ?? [])
    settings[key] = structuredClone(defaults[key]);
  delete settings.lcdColors[id];
  const pair = { nes: 'fds', fds: 'nes' }[id];
  if (pair && isOn(pair, settings.off)) return;
  const core = pair ? 'nes' : id;
  if (pair) Object.assign(settings, { nesDevice: defaults.nesDevice, nesEdges: defaults.nesEdges });
  for (const per of Object.values(settings.mappings)) delete per[core];
  delete settings.autofire[core];
  for (const key of Object.keys(settings.channelVolumes))
    if (key.startsWith(`${core}:`)) delete settings.channelVolumes[key];
}
