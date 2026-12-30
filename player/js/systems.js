// systems.js — the systems the player knows about, and which have a core.
// A system without a `core` is planned (see docs/PURPOSE.md) but not built yet.
// `lcdColors(bytes, model)`, where present, names the handheld screen a game is
// shown on (a key of LCD_COLORS in video.js), or null: it decides whether
// the "LCD colors" correction applies. `biosHint` describes the BIOS file a
// system takes, for systems whose core has info.bios set (see the BIOS panel).
// `biosMulti`: the system keeps several files (chip firmware), each named by
// the core when it accepts it; adding one of a kind replaces the old one.
// `biosNoun` is what those files are called.
// Where one core runs two systems, `needsBios` says for each whether it takes
// a BIOS, and `like` names the one whose controls and settings it shares.

// The consoles a Game Boy game can run on, as the core numbers them.
export const GB_MODELS = ['Automatic', 'Game Boy', 'Game Boy Color', 'Game Boy Advance',
  'Super Game Boy'];

// The consoles an NES game can run on, as the core numbers them.
export const NES_REGIONS = ['Automatic', 'American / Japanese (60 Hz)', 'European (50 Hz)'];

// The console for an NES game: the user's choice, else 0 where the core can
// tell from the file. Only the newer header (NES 2.0) says which one a game
// is for; for the rest a name like "Game (Europe).nes" does.
export function nesRegion(bytes, name, choice) {
  if (choice || (bytes[7] & 12) === 8) return choice;
  const tags = (name.match(/\([^)]*\)/g) || []).join(' ');
  const european = /\b(Europe|PAL|E|UK|Germany|France|Spain|Italy)\b/.test(tags) ||
    /\b(Sweden|Scandinavia|Netherlands|Australia)\b/.test(tags);
  return european && !/\b(USA|U|JU|UE|Japan|J|World|W|Korea|Brazil|Canada|NTSC)\b/.test(tags) ? 2
    : 0;
}

// How a Virtual Boy game's two pictures are shown, as the core numbers them.
export const VB_VIEWS = ['Flat (left eye)', 'Flat (right eye)', 'Red and cyan glasses',
  'Side by side', 'Side by side, cross-eyed'];
// The colors for them, brightest dot first in the console's own.
export const VB_COLORS = { ff0000: 'Red (as the console)', ffffff: 'White', '66ff66': 'Green',
  ffb347: 'Amber' };

export const SYSTEMS = [
  { id: 'nes', name: 'NES', extensions: ['nes'], core: 'cores/nes.wasm',
    needsBios: false },
  // The Famicom's disk drive, which starts every game with the program in its
  // own BIOS: there is no built-in replacement.
  { id: 'fds', name: 'Famicom Disk System', extensions: ['fds'], core: 'cores/nes.wasm',
    needsBios: true, like: 'nes',
    biosHint: 'The disk drive\'s own 8 KiB BIOS file, often called disksys.rom. Disk games ' +
      'can\'t start without it; NES cartridges don\'t need it.' },
  // One core runs both: Color games (header byte 0x143, bit 7) on Color
  // hardware and others on the original, unless the user chose one console
  // for all (GB_MODELS). A monochrome picture has no colors to correct.
  { id: 'gb', name: 'Game Boy / Color', extensions: ['gb', 'gbc', 'cgb'], core: 'cores/gb.wasm',
    lcdColors: (bytes, model) => model === 4 ? (bytes[0x143] === 0xC0 ? 'gbc' : null)
      : [null, 'gbc', 'gba'][model ? model - 1 : bytes[0x143] >> 7],
    biosMulti: true, biosNoun: 'boot file',
    biosHint: 'Optional, one for each console: the startup program of the Game Boy (256 bytes), ' +
      'Game Boy Color or Game Boy Advance\'s Game Boy mode (2,304 bytes each). It shows the logo ' +
      'at the start, and the Color one gives original games Nintendo\'s own colors: hold a ' +
      'direction, or a direction with A or B, during the logo for others. Without one, games ' +
      'start at once. The Super Game Boy needs none.' },
  // Runs without a BIOS file (the core stands in for the BIOS); with one, the
  // game starts through the console's own boot screen.
  { id: 'gba', name: 'Game Boy Advance', extensions: ['gba'], core: 'cores/gba.wasm',
    lcdColors: () => 'gba',
    biosHint: 'Optional. The console\'s own 16 KiB BIOS file, which shows the boot screen; ' +
      'without it games start at once.' },
  // Games with extra chips the core lacks are refused by chip name. Its
  // optional "BIOS" files are chip firmware: the Cx4 data ROM, and the
  // DSP-1 to DSP-4, ST010, ST011 and ST018 programs.
  { id: 'snes', name: 'Super Nintendo', extensions: ['sfc', 'smc'], core: 'cores/snes.wasm',
    biosMulti: true, biosNoun: 'chip file',
    biosHint: 'Optional chip files. The Cx4 data ROM (3 KiB) for Mega Man X2 and X3: without it ' +
      'a computed table is used, and the games show a self-test error at boot until a button is ' +
      'pressed. DSP firmware (8 KiB, or 6 KiB and 2 KiB halves): DSP-2 (Dungeon Master), DSP-3 ' +
      'and DSP-4 (Top Gear 3000) games need theirs; DSP-1 games (Super Mario Kart, Pilotwings, ' +
      '...) run the chip\'s own program with the DSP-1B or DSP-1 file, and computed commands ' +
      'without. ST010 (52 KiB) for F1 ROC II, ST011 (52 KiB) and ST018 (160 KiB, or 128 KiB and ' +
      '32 KiB halves) for the Hayazashi Nidan Morita Shougi games, which need theirs too.' },
  // Games come in three byte orders, which the core tells apart. The stick
  // and C buttons are input.js's; what is in each controller's slot is
  // chosen per game (applyPaks in app.js).
  { id: 'n64', name: 'Nintendo 64', extensions: ['z64', 'n64', 'v64'], core: 'cores/n64.wasm' },
  // Two pictures, one for each eye (the view is chosen in the settings), and
  // two D-pads: the right one uses the C buttons' places.
  { id: 'vb', name: 'Virtual Boy', extensions: ['vb', 'vboy'], core: 'cores/vb.wasm' },
  // Always a ZIP (see rom.js): the chip's program and drawings of its screen.
  // The printed background and case come from an artwork ZIP (gw.js).
  { id: 'gw', name: 'Game & Watch', extensions: [], core: 'cores/gw.wasm' },
  // Runs without a BIOS file, as pm_bios.c stands in for it.
  { id: 'pm', name: 'Pokémon Mini', extensions: ['min'], core: 'cores/pm.wasm',
    biosHint: 'Optional. The console\'s own 4 KiB BIOS file, often called bios.min. Games ' +
      'start and play the same without it.' },
  // Its optional BIOS is any file starting with "TBIO": it exists so the
  // player's BIOS handling can be checked.
  { id: 'test', name: 'Test system', extensions: ['test'], core: 'cores/test.wasm',
    biosHint: 'For checking the player: any file of 16 bytes to 64 KiB starting with TBIO.' },
];

export function extensionOf(name) {
  const m = /\.([a-z0-9]+)$/i.exec(name);
  return m ? m[1].toLowerCase() : '';
}

export function systemForFile(name) {
  const ext = extensionOf(name);
  return SYSTEMS.find(s => s.extensions.includes(ext)) || null;
}

export function systemById(id) {
  return SYSTEMS.find(s => s.id === id) || null;
}

export function allExtensions() {
  return SYSTEMS.flatMap(s => s.extensions);
}
