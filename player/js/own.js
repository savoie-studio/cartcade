// own.js — settings a game keeps for itself. Nothing here touches the page or
// the storage.
//
// The settings come in groups, and a game can have any of these groups of its
// own. While it runs, its values stand in the player's settings in place of the
// shared ones, which are held here meanwhile (putOn). So the rest of the player
// reads and changes `settings` as ever, and sharedOf and ownOf tell afterwards
// which value belongs where.

// keys: the settings in a group, and in `systems` those of one system alone (a
// core's id: the disk system's games go by 'nes').
export const OWN_GROUPS = [
  { id: 'picture', name: 'Picture', keys: ['filter', 'handheldFilter', 'tvCable', 'ghosting',
    'integerScale', 'trimEdges', 'brightness', 'ownLook', 'lcdColors'],
    systems: { nes: ['nesEdges'], vb: ['vbView', 'vbColor'], gw: ['gwView'] } },
  { id: 'sound', name: 'Sound', keys: ['audioFilter', 'channelVolumes'] },
  { id: 'speed', name: 'Overclock and quicker controls', keys: ['overclock', 'runAhead'] },
  { id: 'console', name: 'Which console it runs on', keys: [],
    systems: { gb: ['gbModel'], nes: ['nesRegion'] } },
  { id: 'controls', name: 'Buttons and accessories', keys: ['mappings', 'autofire'],
    systems: { nes: ['nesDevice'], snes: ['snesDevice', 'scopeTurbo'] } },
];
export const ownGroup = id => OWN_GROUPS.find(g => g.id === id);
export const keysOf = (group, system) => [...group.keys, ...group.systems?.[system] ?? []];

// A setting laid out as { system: its part }.
const BY_SYSTEM = {
  part: (value, system) => value[system],
  put: (value, system, part) => {
    if (part === undefined) delete value[system]; else value[system] = part;
  },
};
// Some settings hold every system's values. A game has only its own system's
// part of them. part: takes that out, undefined if there is none. put: writes it
// into such a setting.
const PER_SYSTEM = {
  lcdColors: BY_SYSTEM,
  autofire: BY_SYSTEM,
  channelVolumes: {
    part: (value, system) => {
      const mine = Object.entries(value).filter(([k]) => k.startsWith(`${system}:`));
      return mine.length ? Object.fromEntries(mine) : undefined;
    },
    put: (value, system, part) => {
      for (const k of Object.keys(value)) if (k.startsWith(`${system}:`)) delete value[k];
      Object.assign(value, part);
    },
  },
  mappings: {
    part: (value, system) => {
      const mine = Object.entries(value).filter(([, per]) => per[system]);
      return mine.length ? Object.fromEntries(mine.map(([device, per]) => [device, per[system]]))
        : undefined;
    },
    put: (value, system, part) => {
      for (const per of Object.values(value)) delete per[system];
      for (const [device, m] of Object.entries(part ?? {})) (value[device] ??= {})[system] = m;
    },
  },
};

// A setting's part for this system, or all of one that isn't split.
const partOf = (key, value, system) => {
  const part = PER_SYSTEM[key] ? PER_SYSTEM[key].part(value, system) : value;
  return part === undefined ? undefined : structuredClone(part);
};
// A setting with that part put in.
function withPart(key, value, part, system) {
  if (!PER_SYSTEM[key]) return structuredClone(part);
  const out = structuredClone(value);
  PER_SYSTEM[key].put(out, system, structuredClone(part));
  return out;
}

// The settings of a group as they are now, for a game to keep.
export function takeGroup(id, settings, system) {
  return Object.fromEntries(keysOf(ownGroup(id), system)
    .map(key => [key, partOf(key, settings[key], system)]).filter(([, v]) => v !== undefined));
}

const kind = v => (v === null ? 'null' : Array.isArray(v) ? 'array' : typeof v);
// Whether a kept value can stand for the setting: older or damaged records may
// hold something else.
const fits = (key, part, now) =>
  !PER_SYSTEM[key] ? kind(part) === kind(now)
    : part === undefined || kind(part) === (key === 'lcdColors' ? 'boolean' : 'object');

// Puts a game's own settings in place of the shared ones. own: { group id:
// what takeGroup gave }. Returns what the functions below need.
export function putOn(settings, own, system) {
  const held = { system, groups: [], shared: {} };
  for (const group of OWN_GROUPS) {
    const mine = own[group.id];
    if (kind(mine) !== 'object') continue;
    held.groups.push(group.id);
    for (const key of keysOf(group, system)) {
      held.shared[key] = settings[key];
      if (fits(key, mine[key], settings[key]))
        settings[key] = withPart(key, settings[key], mine[key], system);
    }
  }
  return held;
}

// The shared settings while a game's own are on. What was changed meanwhile for
// other systems is in them.
export function sharedOf(settings, held) {
  const out = { ...settings };
  for (const [key, before] of Object.entries(held.shared))
    out[key] = withPart(key, settings[key], partOf(key, before, held.system), held.system);
  return out;
}

// The game's own settings as they are now.
export const ownOf = (settings, held) =>
  Object.fromEntries(held.groups.map(id => [id, takeGroup(id, settings, held.system)]));

// Puts the shared settings back.
export function takeOff(settings, held) {
  Object.assign(settings, sharedOf(settings, held));
}
