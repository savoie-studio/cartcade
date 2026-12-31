// app.js — the shared player: loads a game into its system's core, runs
// it, and provides saves, save states, controls, and video/audio filters
// the same way for every system.
import { Core, BIOS, tagState, stateForGame, untagState } from './core.js';
import { SYSTEMS, systemById, systemForFile, GB_MODELS, NES_REGIONS, nesRegion, VB_VIEWS,
  VB_COLORS } from './systems.js';
import { FEATURES, SYSTEM_COUNT, nameOf, listed, isOn, goesWith, waysOn, needsText,
  featuresOfName, featuresOfGame, dataOf, forgetSettings } from './features.js';
import { GW_VIEWS, gwPicture } from './gw.js';
import { CORE_INFO } from './cores.js';
import { readGameFile, hashBytes, listZip, isGwArtwork, crc32 } from './rom.js';
import { saves, states, biosFiles, library, cheats, loadSettings, saveSettings, download, eraseAll,
  everything, nothing, games, recent } from './storage.js';
import { OWN_GROUPS, ownGroup, keysOf, takeGroup, putOn, takeOff, sharedOf,
  ownOf } from './own.js';
import { writeBackup, readBackup } from './backup.js';
import { Clip, clipType, canStream, captureName, screenshot } from './capture.js';
import { Input, BUTTONS, RAPID_BUTTONS, buttonLabel, STICK_BITS, KEYBOARD, padKey, describeBinding,
  describePadButton } from './input.js';
import { TouchPad } from './touch.js';
import { ACCESSORIES, accessoryFor, Pointer } from './accessories.js';
import { BigMenu } from './menu.js';
import { Video, FILTERS, CABLES, PRESETS, thumbnail } from './video.js';
import { Audio, AUDIO_FILTERS } from './audio.js';
import { readTilt, Rumble, CameraFeed } from './extras.js';
import { LinkCable } from './link.js';
import { Printer, drawPaper } from './printer.js';
import { ART_FOLDER, artIndex, findPicture } from './art.js';
import { KINDS, scan, pictures, listHandle, listPicked, listEntry, fileFromHandle,
  saveNameOf, splitName } from './library.js';
import { parseCodes, writeCht, readCht, exampleCodes, GBA_FORMATS,
    CheatEngine, MemorySearch, SEARCH_TESTS, addressText, holdCode } from './cheats.js';

const SLOTS = 4;
// The slot that isn't for the user to save to: where the game was last left.
const LAST = 0;
// How long (seconds) a game must run before where it is counts as a place to
// come back to, so a quick look at a game doesn't replace the last one.
const LAST_AFTER = 10;
const KEEP_INTERVAL_MS = 60000;
const SAVE_INTERVAL_MS = 2000;
// The settings a new user starts with; what the user changed is read over them
// (storage.js). filter is for the consoles played on a television, and
// handheldFilter is empty until splitOldLook fills it. ownLook holds the
// user's own mixes of picture settings (tv, handheld) while presets are on.
// mappings is laid out as input.js says and hotkeys as Shortcuts below;
// lcdColors is kept for each system, channelVolumes for each sound channel,
// and the n64 ones for each game. off lists the systems and features that are
// turned off (features.js), and favorites the library's games as favoriteId
// names them.
const DEFAULTS = {
  filter: 'sharp', handheldFilter: '', integerScale: false, trimEdges: false, brightness: 100,
  lcdColors: {}, tvCable: 'off', ghosting: false, ownLook: {},
  audioFilter: 'off', volume: 0.8, muted: false, channelVolumes: {},
  slot: 1, mappings: {}, hotkeys: {}, panelOpen: true, overclock: 100,
  gbModel: 0, nesRegion: 0, nesDevice: 'auto', snesDevice: 'auto', scopeTurbo: false,
  diskAuto: true,
  tiltMouse: false, rumble: true, light: 96, n64Paks: {}, n64GbGames: {}, n64Wide: {},
  runAhead: 0,
  nesEdges: false, panelTab: 'game', touchButtons: 'auto', fastSpeed: 3,
  fastMute: false, vbView: 0, vbColor: 'ff0000', gwView: 0, off: [], resume: false,
  favorites: [], autofire: {}, clipToDisk: true, covers: true, hiddenArt: [],
};
// Fast forward's speeds, in times normal.
const FAST_MIN = 2, FAST_MAX = 10;

const $ = id => document.getElementById(id);
const settings = loadSettings(DEFAULTS);
// While a game with settings of its own runs, those are in `settings`, and this
// has the shared ones they stand in for (own.js); null otherwise.
let held = null;
const shared = () => (held ? sharedOf(settings, held) : settings);
// Stores the settings, each where it belongs. A game's record is written once
// its changes have settled.
let recordTimer = 0;
function persist() {
  saveSettings(shared());
  if (!held || !session?.record) return;
  session.record.own = ownOf(settings, held);
  clearTimeout(recordTimer);
  recordTimer = setTimeout(storeRecord, 500);
}
// Whether a system or feature is on.
const enabled = id => isOn(id, settings.off);
settings.fastSpeed = Math.max(FAST_MIN,
  Math.min(FAST_MAX, Math.round(settings.fastSpeed) || DEFAULTS.fastSpeed));
settings.brightness = Math.max(50,
  Math.min(200, Math.round(settings.brightness / 10) * 10 || DEFAULTS.brightness));

const video = new Video($('screen'));
const audio = new Audio();
const input = new Input(settings, () => {
  persist(); applyAccessory(); renderControls(); applyPaks();
});
const pointer = new Pointer($('screen'), video);

// The running game. null when nothing is loaded.
let session = null;
let paused = false;
// Paused because the tab was hidden, so it goes on when the tab returns.
let autoPaused = false;
// Time (ms) not yet run as frames, and when loop() last ran.
let acc = 0;
let last = 0;
// Display refresh, measured: when the game's frame rate matches it (or a
// whole fraction of it) closely enough for the sound to absorb the
// difference, one frame runs every N refreshes, so motion is even.
const refresh = { gaps: [], ms: 0, locked: false };
let vsyncs = 0;
let loading = false;           // a game or a backup is being opened
let fast = false;
let soundDue = 0;              // ms of sound to play, in fast forward
let tvView = false;            // see the big menu
let touchView = false;         // see touch
let touchPanel = false;        // the settings are open over the touch view
// Speed over the last second, for the badge: frames run / frames due.
const meter = { frames: 0, time: 0, pct: 100 };

// ------------------------------------------------------------- status
let statusTimer = 0, toastTimer = 0;
// Shows a message: kind is 'info', 'ok' or 'error'. An error stays in the
// panel.
function status(message, kind = 'info') {
  const el = $('status');
  el.textContent = message;
  el.className = kind;
  clearTimeout(statusTimer);
  if (kind !== 'error') statusTimer = setTimeout(() => { el.textContent = ''; }, 5000);
  // With the settings panel hidden, the message shows
  // over the game for a while.
  const toast = $('toast');
  clearTimeout(toastTimer);
  toast.textContent = message;
  toast.className = kind;
  toast.hidden = !message || !($('panel').hidden || menu.view);
  toastTimer = setTimeout(() => { toast.hidden = true; }, kind === 'error' ? 8000 : 4000);
}

function fail(err) {
  console.error(err);
  status(err?.message || String(err), 'error');
}

// ------------------------------------------------------------ loading
// Opens a file the user picked, dropped, or chose in the library (then `from`
// is its place there, and `beside` reads another file from the same folder).
async function openFile(file, from = null, beside = null) {
  if (loading) return;
  loading = true;
  try {
    if (session?.gw && await takeGwArtwork(file)) return;
    const game = await readGameFile(file);
    if (game.gw) game.gw.artwork = await beside?.(`artwork/${file.name}`) ?? null;
    if (!game.system.core) throw new Error(`${game.system.name} games aren't supported yet.`);
    if (!await allowGame(game)) return;
    await startGame({ ...game, from, saveFile: () => beside?.(saveNameOf(file.name)) });
  } catch (err) {
    fail(err);
  } finally {
    loading = false;
  }
}

// Starts a game: a new core with its BIOS, console and ROM, then the stored
// save, then everything the settings and the panel have to add. The game before
// it is closed only once this one has loaded. `saveFile` gives the save file
// beside the game, if any, for a game with no save stored yet.
async function startGame({ name, bytes, system, from, gw = null, saveFile = null }) {
  let core = await Core.create(system.core);
  const bios = await loadBios(core, system);
  core = bios.core;
  const biosNote = bios.note;
  const hash = await hashBytes(bytes);
  const gameKey = `${core.info.system_id}:${hash}`;
  const record = await readRecord(gameKey, name, from);
  // The game before this one may still run, with settings of its own on.
  const choices = { ...shared() };
  takeOwn(choices, record, core.info.system_id);
  core.setModel(gbModel(choices.gbModel));
  const setRegion = (region = settings.nesRegion) => {
    if (system.id === 'nes') core.setRegion(nesRegion(bytes, name, region));
  };
  setRegion(choices.nesRegion);
  core.loadRom(bytes);
  if (gw) {
    status(`Drawing ${splitName(name).title}…`);
    await drawGw(core, Object.assign(gw, { program: bytes }), choices.gwView);
  }

  if (!await closeGame()) {
    status(`Kept ${session.name} running: its save is not stored yet.`, 'error');
    return;
  }

  let lastSave = null, kept = null;
  let saveNote = '', clockAt = Date.now(), saveUnread = false, imported = false;
  if (core.saveRamSize()) {
    try {
      const rec = kept = await saves.get(gameKey);
      if (rec?.bytes) {
        const fit = fitSave(rec.bytes, core.saveRamSize());
        core.setSaveRam(fit.bytes);
        clockAt = rec.updated || clockAt;
        saveNote = 'Game save restored. ' + fit.note;
      } else {
        const own = await takeSaveFile(core, await saveFile?.());
        if (own) saveNote = own.note;
        if (own?.bytes) {
          imported = true;
          clockAt = own.clockAt;
          kept = { bytes: own.bytes, updated: Date.now() };   // newer than any place kept
        }
      }
    } catch (err) {
      const why = err.message.replace(/\.$/, '');
      if (!confirm(`The save for ${name} could not be read:\n${why}.\n\n` +
                   'OK plays without it. Nothing is written over it, so your progress is kept ' +
                     'only if you export it. Cancel doesn\'t open the game.')) {
        gameClosed();
        status(`${name} was not opened. ${why}.`, 'error');
        return;
      }
      saveUnread = true;
      saveNote = 'Playing without its save: use Export save to keep your progress. ';
    }
    lastSave = core.saveRam();
  }

  session = { core, system, name, from, gw, gameKey, hash, lastSave,
    features: featuresOfGame({ system, bytes }), undo: null, clockAt,
    ports: core.info.ports, setRegion,
    lcdFor: () => system.lcdColors?.(bytes, gbModel()) ?? null,
    record, ran: 0, resumed: false,
    saveFailed: false, saveUnread, link: null, printer: null,
    carts: [null, null, null, null] };
  if (settings.slot === LAST) settings.slot = 1;
  held = takeOwn(settings, record, core.info.system_id);
  showSettings();
  if (syncClock() >= 60) saveNote += 'Its clock caught up with the time since you last played. ';
  if (imported) await flushSave(true);
  chooseScreen();
  showSaveWarning();
  applyScreen();
  applyCrop();
  applyChannelVolumes();
  core.setOverclock(settings.overclock);
  core.setDiskAuto(settings.diskAuto);
  core.setView(settings.vbView, parseInt(settings.vbColor, 16));
  applyAccessory();
  if (core.hasPaks()) {
    paused = true;                      // not a frame before its Transfer Paks are filled
    for (let port = 0; port < core.info.ports; port++) saveNote += await restoreCart(port);
  }
  applyPaks();
  if (!$('library').hidden) { lib.pausedGame = false; showLibrary(false); }
  if (settings.resume && !saveUnread) saveNote += await goBack(kept);
  if (gw?.note) saveNote += gw.note + ' ';
  input.systemId = core.info.system_id;
  video.aspect = core.info.par_num / core.info.par_den;
  paused = false;
  fast = false;
  applyMute();
  resetMeter();
  acc = 0;
  last = 0;
  audio.clear();
  audio.resume();
  noteRecent();
  const cheatNote = await loadCheats();
  $('map-system').value = core.info.system_id;
  status(`${consoleName()}: ${name} loaded. ${biosNote}${saveNote}${cheatNote}`, 'ok');
  updateUi();
  renderControls();
  renderChannels();
  refreshSlots();
}

// Gives the core a Game & Watch game's picture. gw: { program, drawings,
// across } (readGwGame), artwork: a file or null; gets a note for the user. The
// game plays without its artwork, and even without its picture.
async function drawGw(core, gw, view = settings.gwView) {
  const use = async file => {
    const zip = file && new Uint8Array(await file.arrayBuffer());
    const { bytes, artwork } = await gwPicture(gw, zip, view);
    core.setPicture(bytes);
    return artwork;
  };
  try {
    gw.note = await use(gw.artwork) || view === 2 ? ''
      : 'No artwork for this game: see System, Game & Watch.';
  } catch (err) {
    console.error(err);
    gw.note = `Its artwork couldn't be used: ${err.message}`;
    try { await use(null); } catch (e) { gw.note = `Its picture couldn't be drawn: ${e.message}`; }
  }
}

// Draws it again, after a change of the view or the artwork.
async function redrawGw() {
  const s = session;
  if (!s?.gw) return;
  await drawGw(s.core, s.gw);
  if (s !== session) return;
  video.draw(s.core.video());
  updateUi();
}

// If a file opened while a Game & Watch game runs is artwork, puts it on.
async function takeGwArtwork(file) {
  if (!/\.zip$/i.test(file.name)) return false;
  let entries;
  try { entries = listZip(new Uint8Array(await file.arrayBuffer())); } catch { return false; }
  if (!isGwArtwork(entries)) return false;
  session.gw.artwork = file;
  await redrawGw();
  status(session.gw.note || `Artwork on: ${file.name}.`, session.gw.note ? 'error' : 'ok');
  return true;
}

// Whether a system takes a BIOS, which with a core for two systems differs.
function biosNeed({ core, needsBios }) {
  if (needsBios !== undefined) return needsBios ? BIOS.REQUIRED : BIOS.NONE;
  return CORE_INFO[core]?.bios ?? BIOS.NONE;
}

// The running game's console, as the core has it, or the disk drive.
function consoleName() {
  return session.system.like ? session.system.name : session.core.info.system_name;
}

// The files kept for a system: a list for systems with several chip files
// (older single records count as a list of one).
function biosList(rec) { return !rec ? [] : rec.files ?? [rec]; }

// Offers the user's BIOS file for this system, if they set one, to a core
// that takes a BIOS. A rejected file stops the load only when the BIOS is
// required; otherwise a fresh core runs with its built-in replacement. For
// a system with several chip files, each is offered in turn and a rejected
// one is left out (the core stays as if it hadn't been offered).
// Returns { core, note }.
async function loadBios(core, system) {
  const need = biosNeed(system);
  if (need === BIOS.NONE) return { core, note: '' };
  let rec = null;
  try { rec = await biosFiles.get(system.id); } catch { /* storage unavailable: as if none */ }
  const files = biosList(rec);
  if (!files.length) {
    if (need === BIOS.REQUIRED)
      throw new Error(`${system.name} games need a BIOS file. Add one in the BIOS panel.`);
    return { core, note: '' };
  }
  if (system.biosMulti) {
    const used = [], rejected = [];
    for (const f of files) {
      try { core.loadBios(f.bytes); used.push(f.name); } catch { rejected.push(f.name); }
    }
    const note = (used.length ? `Your ${system.biosNoun}s: ${used.join(', ')}. ` : '') +
      (rejected.length ? `Not accepted: ${rejected.join(', ')}. ` : '');
    return { core, note };
  }
  rec = files[0];
  try {
    core.loadBios(rec.bytes);
    return { core, note: `Using your BIOS file ${rec.name}. ` };
  } catch (err) {
    if (need === BIOS.REQUIRED)
      throw new Error(`Your ${system.name} BIOS file ${rec.name} was rejected: ${err.message}`);
    return { core: await Core.create(system.core), note: `Your BIOS file ${rec.name} was ` +
      `rejected, so the built-in one is used. ` };
  }
}

// Closes the running game after storing its save. If the save can't be
// stored, the user chooses: download it as a file and close, or keep the
// game running. Returns false when the game was kept.
async function closeGame() {
  if (!session) return true;
  if (!await flushSave(false)) {
    if (!confirm(`The save for ${session.name} could not be stored in this browser.\n\n` +
                 'OK downloads it as a file, then switches games. Cancel keeps this game ' +
                 'running.')) return false;
    if (session.saveFailed) exportSave();
    for (const cart of session.carts) if (cart?.saveFailed) exportCartSave(cart);
  }
  paused = true;                       // so it stays as its save has it
  await stopClip();
  noteRecent(true);
  await Promise.all([keepPlace(), storeRecord()]);
  clearTimeout(recordTimer);
  if (held) { takeOff(settings, held); held = null; showSettings(); }
  session = null;
  fast = false;
  applyMute();
  pointer.use('');
  $('extras').hidden = true;
  camera.stop();
  stopRumble();
  showSaveWarning();
  applyScreen();
  video.clear();
  audio.clear();
  renderCheats();
  return true;
}

// Puts the running game first in the TV view's list of games played lately,
// with a picture of where it is now if `picture`, else the one it had.
function noteRecent(picture = false) {
  const from = session?.from;
  if (!from) return;
  let thumb = recent.all().find(g => g.path === from.path && g.folder === from.folder)?.thumb ?? '';
  if (picture) try { thumb = thumbnail(session.core.video()); } catch { /* none drawn yet */ }
  recent.put({ ...from, thumb });
}

// ------------------------------------------------------------ main loop
// Quicker controls (settings.runAhead): games take a few pictures to show
// what a button does. After each real frame the core runs one or two more
// with the same buttons, their picture is shown, and it goes back, so the
// game itself goes on as ever. Not with a Game Boy game in a Transfer Pak:
// its save isn't part of the machine's state and wouldn't go back, nor would
// the other console at the end of a link cable. The idea is RetroArch's
// "run-ahead"; the code is our own.
function loop(t) {
  requestAnimationFrame(loop);
  input.active = !!session && !paused;
  input.hotkeysOn = !!session;
  input.pollShortcuts();
  if (menu.view) menu.poll(input.menuButtons(), t);
  if (!session || paused) { last = 0; return; }
  const { core, link } = session;
  runCartClocks(session);
  const behind = Date.now() - session.clockAt;
  if (Math.abs(behind) > 2000) syncClock();
  else if (!fast || behind < 0) session.clockAt = Date.now();
  // In fast forward the cartridge's clock follows real time, second by second.
  else if (behind >= 1000) {
    core.advanceClock(1);
    session.clockAt += 1000;
  }
  const dt = last ? Math.min(250, t - last) : 0;
  last = t;
  if (session.record) session.record.seconds += dt / 1000;
  if (dt > 4 && dt < 50) {
    refresh.gaps.push(dt);
    if (refresh.gaps.length > 60) refresh.gaps.shift();
    // The mean of the gaps near the median: one late refresh doesn't count,
    // and timestamp jitter averages out.
    const mid = [...refresh.gaps].sort((a, b) => a - b)[refresh.gaps.length >> 1];
    const near = refresh.gaps.filter(g => Math.abs(g - mid) < mid * 0.25);
    refresh.ms = near.reduce((a, b) => a + b, 0) / near.length;
  }
  // How many frames are due: by counting refreshes where the game's rate fits
  // the display's, else by the clock.
  const speed = fast ? settings.fastSpeed : 1;
  const frameMs = 1000 / (core.fps * speed);
  const every = refresh.ms ? Math.round(frameMs / refresh.ms) : 0;
  // Locks within 0.5% (what the sound can absorb); unlocks past 0.8%.
  refresh.locked = !fast && refresh.gaps.length >= 30 && every >= 1 &&
                   Math.abs(frameMs / (every * refresh.ms) - 1) < (refresh.locked ? 0.008 : 0.005);
  const locked = refresh.locked;
  let due;
  if (locked) {
    // Count refreshes, a late one as the several it stood for.
    vsyncs += Math.max(1, Math.round(dt / refresh.ms));
    due = Math.floor(vsyncs / every);
    vsyncs -= due * every;
    acc = 0;
  } else {
    vsyncs = 0;
    acc += dt;
    due = Math.floor(acc / frameMs);
    acc -= due * frameMs;
  }
  // Fast forward takes at most two thirds of each refresh, so a speed the
  // computer can't reach costs speed, not pictures or sound.
  const began = performance.now();
  const budget = Math.min(refresh.ms || 16, 16) * 0.66;
  soundDue = fast ? Math.min(soundDue + dt, 100) : 0;
  let ran = 0;
  const rapid = enabled('autofire') ? rapidOn(core.info.system_id) : null;
  while (ran < due && ran < 4 * speed && !(fast && ran && performance.now() - began > budget)) {
    let masks = input.poll(core.info.system_id, link ? 2 : core.info.ports);
    if (rapid) masks = input.repeat(masks, rapid);
    if (link) {
      if (link.second) masks.reverse();
      link.core.setInput(0, masks.pop() & core.info.buttons);
    }
    // A mouse in port 1 leaves port 2 to player 1.
    if (session.device === 'mouse') masks.splice(0, 2, 0, masks[0] | masks[1]);
    masks.forEach((mask, port) => core.setInput(port, mask & core.info.buttons & ~STICK_BITS));
    if (core.info.buttons & STICK_BITS)
      masks.forEach((_, port) => {
        const s = input.stick(core.info.system_id, port);
        core.setStick(port, s.x, s.y);
      });
    pointer.frame(core, settings.scopeTurbo);
    session.cheats?.engine.run();
    beforeFrame();
    if (link) link.cable.runFrame();
    else if (session.printer) session.printer.runFrame();
    else core.runFrame();
    if (session.extras.rumble) shaking.forEach((most, port) => {
      shaking[port] = Math.max(most, core.rumble(port));
    });
    // In fast forward only as many frames are heard as real time has room
    // for, so sound keeps its pitch and its queue neither fills nor empties.
    if (!fast || soundDue >= 1000 / core.fps) {
      const sounds = link ? link.cable.sounds[+link.second] : [core.audio()];
      for (const sound of sounds) audio.push(sound, core.info.audio_rate);
      soundDue -= 1000 / core.fps;
    }
    ran++;
    meter.frames++;
  }
  session.ran += ran / core.fps;
  if (due > ran) acc = 0; // fell far behind: skip rather than rush
  // Show the last frame, or the one after it with quicker controls.
  if (ran) {
    const show = () => video.draw(link ? linkedPicture() : core.video());
    if (settings.runAhead && !fast && !session.noAhead && !session.printer &&
        !session.carts.some(Boolean)) {
      try { core.peekAhead(settings.runAhead, () => { session.cheats?.engine.run(); }, show); }
      catch (err) { session.noAhead = true; fail(err); }
    } else show();
    clip?.add(video.place());
  }
  if (ran && session.extras.rumble) {
    if (settings.rumble) {
      const pads = input.pads();
      rumble.forEach((r, port) => r.drive(pads[port], shaking[port], t));
    }
    shaking.fill(0);
  }
  meter.time += dt;
  if (meter.time >= 1000) {
    meter.pct = meter.frames / (meter.time / 1000 * core.fps * speed) * 100;
    meter.frames = 0;
    meter.time = 0;
    showSpeed();
    showSound();
  }
}

// Starts measuring the speed anew, after a pause or a new game.
function resetMeter() {
  meter.frames = 0; meter.time = 0; meter.pct = 100;
  $('sound-badge').hidden = true;      // shown again after a second without sound
  showSpeed();
}

// The badge shows fast forward, or the real speed when the computer can't
// keep up (below 95% for a second), and nothing otherwise.
function showSpeed() {
  const badge = $('speed-badge');
  let text = '';
  if (session && !paused) {
    if (fast) {
      const { fastSpeed } = settings, real = (meter.pct / 100 * fastSpeed).toFixed(1);
      text = `Fast forward ×${meter.pct < 95 ? `${real} (set to ×${fastSpeed})` : fastSpeed}`;
    } else if (meter.pct < 95) text = `Running at ${Math.round(meter.pct)}% speed`;
  }
  badge.hidden = !text;
  badge.textContent = text;
}

// A game dropped on the page and played with a controller gives the browser
// no click or key press, so there is no sound: say what to do.
let soundFailed = false;
function showSound() {
  $('sound-badge').hidden = !session || paused || audio.running || settings.muted || soundFailed;
}

// Silent when muted, and in fast forward if the user wants that.
function applyMute() { audio.setMuted(settings.muted || (fast && settings.fastMute)); }

// Fast forward on or off.
function setFast(on) {
  if (!session) return;
  fast = on;
  session.core.holdClock(on);           // the linked game's always is
  applyMute();
  resetMeter();
  updateUi();
}
requestAnimationFrame(loop);

// Some cartridges hold a clock (Pokémon Gold and Ruby, Boktai). The core
// runs it with the game; session.clockAt is the real time (ms) up to which
// it has counted. When the game was closed, paused or asleep since, or a
// save state set the clock back, this gives the core the missing seconds.
// Returns the seconds the cartridge's clock was moved on.
function syncClock() {
  const now = Date.now(), gap = (now - session.clockAt) / 1000;
  session.clockAt = now;
  return gap >= 1 && session.core.advanceClock(gap) ? gap : 0;
}

// Stops or resumes the game; sound left from before is dropped on resuming.
function setPaused(p) {
  if (!session) return;
  paused = p;
  if (p) audio.suspend(); else { audio.clear(); audio.resume(); }
  if (p) pointer.release();
  clip?.pause(p);
  resetMeter();
  updateUi();
}

// ------------------------------------------------------------ game saves
// Whether two saves are the same.
function sameBytes(a, b) {
  if (!a || !b || a.length !== b.length) return false;
  for (let i = 0; i < a.length; i++) if (a[i] !== b[i]) return false;
  return true;
}

// Stores the game save if it changed, and those of the Game Boy games in its
// Transfer Paks, then reads each back to be sure. Returns true when the
// browser holds the current saves. A failure keeps a warning on screen until
// a later write succeeds.
let flushing = null;
async function flushSave(force) {
  while (flushing) await flushing;   // one write at a time
  const s = session;
  if (!s) return true;
  const due = [];
  // A stored save that couldn't be read is never written over.
  if (s.saveUnread) { s.saveFailed = !sameBytes(s.core.saveRam(), s.lastSave); showSaveWarning(); }
  else if (s.core.saveRamSize())
    due.push({ of: s, key: s.gameKey, now: s.core.saveRam(), name: s.name });
  for (const cart of s.carts) if (cart?.size)
    due.push({ of: cart, key: cart.key, now: cart.read(), name: cart.saveName });
  const changed = due.filter(d => (force && d.of === s) || d.of.saveFailed ||
    !sameBytes(d.now, d.of.lastSave));
  if (!changed.length) return !s.saveFailed;
  let done;
  flushing = new Promise(r => { done = r; });
  for (const { of, key, now, name } of changed) {
    try {
      await saves.put(key, now, `${s.core.info.system_id} ${s.core.info.core_version}`, name);
      const back = await saves.get(key);
      if (!sameBytes(back?.bytes, now))
        throw new Error('The stored save did not read back the same.');
      of.lastSave = now;
      of.saveFailed = false;
      if (of === s)
        renderSaveInfo('Saved to this browser ' + new Date().toLocaleTimeString() + '.');
    } catch (err) {
      console.error(err);
      of.saveFailed = true;
    }
  }
  if (s === session) showSaveWarning();
  flushing = null;
  done();
  return !s.saveFailed && changed.every(d => !d.of.saveFailed);
}
setInterval(() => { flushSave(false); }, SAVE_INTERVAL_MS);
// Leaving the page can't wait for a write to finish, so only warn when the
// last write failed.
window.addEventListener('pagehide', () => { flushSave(false); });
window.addEventListener('beforeunload', ev => { if (unsaved() || clip) ev.preventDefault(); });

// A save file whose size differs from the game's save memory. A shorter
// one is accepted and the rest filled with zeros: other emulators often
// leave out what this one stores after the game's data (a cartridge clock),
// or store only the 512 bytes of a small EEPROM chip. A longer one is
// refused, with both sizes.
function fitSave(bytes, size) {
  if (bytes.length === size) return { bytes, note: '' };
  if (bytes.length > size)
    throw new Error(`The save is ${bytes.length.toLocaleString()} bytes, but this game uses ` +
      `${size.toLocaleString()}. It may come from an emulator that lays saves out differently.`);
  const out = new Uint8Array(size);
  out.set(bytes);
  return { bytes: out, note: `The save was ${bytes.length.toLocaleString()} bytes and this game ` +
    `uses ${size.toLocaleString()}, so the rest was filled with zeros (a cartridge clock, if ` +
    `any, starts over). ` };
}

// A Nintendo 64 save here is the cartridge's own save memory, if it has any,
// then the Controller Pak. Other emulators keep those in separate files
// (.eep, .sra or .fla, and .mpk): one replaces its part and leaves the rest.
function fitN64Save(bytes, name, core) {
  const now = core.saveRam(), own = now.length - PAK_BYTES, n = bytes.length;
  const swap = /\.(sra|fla)$/i.test(name);    // these keep each four bytes the other way round
  if (n === now.length) return { bytes, note: '' };
  if (n >= PAK_BYTES && /\.mpk$/i.test(name)) now.set(bytes.subarray(0, PAK_BYTES), own);
  else if (own && (n === own || (own <= 2048 && (n === 512 || n === 2048)))) {
    for (let i = 0; i < Math.min(n, own); i++) now[i] = bytes[swap ? i ^ 3 : i];
  } else throw new Error(`The save is ${n.toLocaleString()} bytes, but this game uses ` +
    `${own ? `${own.toLocaleString()}, and ` : ''}32,768 for a Controller Pak (.mpk).`);
  return { bytes: now, note: '' };
}

// Where a Game Boy save with a clock says when it was made: seconds since
// 1970 in its last 8 bytes, 0 if unknown (other emulators keep it too).
function saveTime(core, bytes) {
  return core.hasClockFooter()
    ? new DataView(bytes.buffer, bytes.byteOffset + bytes.length - 8, 8) : null;
}

// Puts an imported save in a console and restarts it. Returns the time (ms)
// its clock goes on from: when the save was made, as it says itself, or the
// file's date. A save without a clock (`length`, the file's, is short of one)
// starts a new one.
function startWithSave(core, bytes, length, fileDate) {
  const time = saveTime(core, bytes), made = time?.getUint32(0, true) * 1000;
  time?.setBigUint64(0, 0n, true);
  core.setSaveRam(bytes);
  core.reset(true);
  return length < bytes.length - 4 ? Date.now() : made || fileDate || Date.now();
}

// Puts the save file found beside a game, if any, in its console. Returns
// null without one, else a note, and the save with its clock's time if it
// could be used. The game plays without one that can't be.
async function takeSaveFile(core, file) {
  if (!file?.size) return null;
  try {
    const given = new Uint8Array(await file.arrayBuffer());
    const fit = core.hasPaks() ? fitN64Save(given, file.name, core)
      : fitSave(given, core.saveRamSize());
    const clockAt = startWithSave(core, fit.bytes, given.length, file.lastModified);
    return { bytes: core.saveRam(), clockAt, note: `Save imported from ${file.name}. ${fit.note}` };
  } catch (err) {
    console.error(err);
    return { note: `${file.name} wasn't used: ${err.message} ` };
  }
}

const unsaved = () => !!session && (session.saveFailed || session.carts.some(c => c?.saveFailed));
function showSaveWarning() {
  $('save-warning').hidden = !unsaved();
}

// Downloads the save as a file, with the time in it where it has a clock.
function exportSave() {
  const bytes = session?.core.saveRam();
  if (bytes)
    saveTime(session.core, bytes)?.setBigUint64(0, BigInt(Math.floor(session.clockAt / 1000)),
      true);
  if (bytes) download(bytes, `${baseName()}.sav`);
}

// The line about the game's save memory; `extra` is what just happened to it.
function renderSaveInfo(extra = '') {
  const el = $('save-info');
  if (!session) { el.textContent = 'Load a game to see its save.'; return; }
  const n = session.core.saveRamSize();
  el.textContent = n ? `This game has ${n.toLocaleString()} bytes of save memory. ${extra}`
    : 'This game has no save memory.';
}

function baseName() {
  return (session?.name || 'game').replace(/\.[^.]+$/, '');
}

// ------------------------------------------------------------ what is kept about a game
// The game's record (storage.js) with its time played. null if the storage
// can't be read: then nothing is written over what may be there.
async function readRecord(key, name, from) {
  try {
    const { seconds = 0, own = {}, lib: at } = await games.get(key) ?? {};
    return { name, lib: from?.kind ? favoriteId(from) : at, seconds, own };
  } catch { return null; }
}

// Puts the settings a game's record has of its own into `into`, and returns what
// was there, as own.js needs it: null if there are none.
function takeOwn(into, record, system) {
  return Object.keys(record?.own ?? {}).length ? putOn(into, record.own, system) : null;
}

// Stores the running game's record.
async function storeRecord() {
  const { record, gameKey } = session ?? {};
  if (!record) return;
  try { await games.put(gameKey, record); } catch (err) { console.error(err); }
  $('played').textContent = playedText(record.seconds);
}

// "Played for 3 h 20 min", or '' for less than a minute.
function timeText(seconds) {
  const min = Math.floor(seconds / 60), h = Math.floor(min / 60);
  return !min ? '' : h ? `${h} h${min % 60 ? ` ${min % 60} min` : ''}` : `${min} min`;
}
const playedText = seconds => (timeText(seconds) ? `Played for ${timeText(seconds)}` : '');

// Keeps the place the game is at, in a slot of its own. With two consoles
// linked there is none, as a state holds one.
async function keepPlace() {
  const s = session;
  if (!s || s.link || (s.ran < LAST_AFTER && !s.resumed)) return;
  try {
    const { core } = s, save = core.saveRamSize() ? crc32(core.saveRam()) : 0;
    await states.put(`${s.gameKey}:slot${LAST}`, {
      bytes: tagState(core.saveState(), s.hash, s.clockAt), save,
      thumb: thumbnail(core.video()), created: Date.now(), name: s.name });
    if (s === session) refreshSlots();
  } catch (err) { console.error(err); }
}

// Goes back to that place as a game opens. Not if the game's save has changed
// since (`kept` is its record): it was imported, or played on elsewhere, and
// the older place would undo that. Returns a note for the user.
async function goBack(kept) {
  try {
    const place = await states.get(slotKey(LAST));
    if (!place) return '';
    if (kept?.bytes && place.save !== crc32(kept.bytes) && kept.updated > place.created)
      return 'Started from the beginning, because its save is newer than where you left off. ';
    loadStateBytes(place.bytes, 'where you left off', place.created);
    session.resumed = true;
    return 'Back where you left off. ';
  } catch (err) { return `It couldn't go back to where you left off: ${err.message} `; }
}
setInterval(() => { if (session && !paused) { keepPlace(); storeRecord(); } }, KEEP_INTERVAL_MS);

// -------------------------------------------------- screenshots and clips
let clip = null;                 // the Clip being recorded (capture.js)
let clipSound = null;            // its sound, from audio.share
let clipTimer = 0, clipBusy = false;

// The picture as a file.
async function takeScreenshot() {
  if (!session || !enabled('capture')) return;
  try {
    video.redraw();
    const name = captureName(splitName(session.name).title, 'png');
    download(await screenshot(video.place()), name);
    status(`Screenshot saved as ${name}.`, 'ok');
  } catch (err) { fail(err); }
}

// Starts a clip, or ends the one being recorded.
async function toggleClip() {
  if (clipBusy) return;
  if (clip) { await stopClip(); return; }
  if (!session || !enabled('capture')) return;
  if (!clipType()) { fail(new Error('This browser can\'t record clips.')); return; }
  const s = session, name = captureName(splitName(s.name).title, clipType().ext);
  clipBusy = true;
  let file = null;
  try {
    if (canStream && settings.clipToDisk) {
      const was = paused;
      setPaused(true);                     // while the question is open
      try { file = await clipFile(name); }
      finally { if (s === session && !was) setPaused(false); }
      if (file === false) { status('No clip was started.'); return; }
    }
    if (s !== session) { await file?.abort(); return; }
    video.redraw();
    clipSound = audio.share();
    clip = new Clip(video.place(), clipSound?.stream, file, () => stopClip());
    clip.pause(paused);
    clip.name = name;
    clipTimer = setInterval(showClip, 500);
    status(file ? 'Recording to the file you chose.' : 'Recording. The clip is saved as a file ' +
      'when you stop.', 'ok');
  } catch (err) {
    audio.unshare(clipSound);
    clipSound = null;
    file?.abort().catch(() => {});
    fail(err);
  } finally { clipBusy = false; showClip(); }
}

// Asks where the clip goes. false: the user chose nowhere. null: the browser
// didn't let the page ask, as after a controller's button, so the clip is
// downloaded at the end instead.
async function clipFile(name) {
  const { type, ext } = clipType();
  try {
    const handle = await showSaveFilePicker({ id: 'clips', suggestedName: name,
      types: [{ description: 'Video', accept: { [type]: [`.${ext}`] } }] });
    return await handle.createWritable();
  } catch (err) {
    if (err.name === 'AbortError') return false;
    if (err.name === 'SecurityError' || err.name === 'NotAllowedError') return null;
    throw err;
  }
}

// Ends the clip, if there is one, once all of it is in its file.
async function stopClip() {
  const c = clip;
  if (!c) return;
  clip = null;
  clearInterval(clipTimer);
  const time = clock(c.seconds);
  try {
    const blob = await c.stop();
    if (blob) download(blob, c.name);
    status(`Clip saved${blob ? ` as ${c.name}` : ''}: ${time}.`, 'ok');
  } catch (err) {
    fail(new Error(`The clip stopped early: ${err.message}. What was recorded before may still ` +
      'be in its file.'));
  }
  audio.unshare(clipSound);
  clipSound = null;
  showClip();
}
const clock = seconds => `${Math.floor(seconds / 60)}:` +
  String(Math.floor(seconds % 60)).padStart(2, '0');

// The badge over the picture, and the buttons.
function showClip() {
  $('clip-badge').hidden = !clip;
  if (clip) $('clip-badge').textContent = `Recording ${clock(clip.seconds)}`;
  const label = clip ? 'Stop the clip' : 'Record a clip';
  $('clip').textContent = $('more-clip').textContent = label;
  $('clip').disabled = $('more-clip').disabled = !session || !clipType();
  $('shot').disabled = $('more-shot').disabled = !session;
}

// ------------------------------------------------------------ save states
function slotKey(slot = settings.slot) { return `${session.gameKey}:slot${slot}`; }

// Lists the save slots with their dates, and the chosen one's picture.
// Reads all slots in one go, and draws nothing if the game or slot changed
// meanwhile (a later call draws instead).
let slotsDrawn = 0;
async function refreshSlots() {
  const call = ++slotsDrawn;
  const slots = [...Array.from({ length: SLOTS }, (_, i) => i + 1), LAST];
  const keys = session ? slots.map(slotKey) : [];
  const recs = keys.length ? await states.getMany(keys).catch(() => []) : [];
  if (call !== slotsDrawn) return;
  const sel = $('slot');
  const thumb = $('slot-thumb');
  sel.replaceChildren();
  slots.forEach((i, at) => {
    let label = slotName(i);
    if (session) {
      const rec = recs[at];
      label += rec ? ` — ${new Date(rec.created).toLocaleString()}` : ' — empty';
      if (i === settings.slot) {
        thumb.hidden = !rec?.thumb;
        if (rec?.thumb) thumb.src = rec.thumb;
      }
    }
    sel.add(new Option(label, String(i), false, i === settings.slot));
  });
  if (!session) thumb.hidden = true;
  $('state-delete').disabled = !recs[slots.indexOf(settings.slot)];
}

// A slot as the user reads it.
const slotName = slot => (slot === LAST ? 'Last played' : `Slot ${slot}`);

// Deletes the state in the chosen slot, after asking.
async function deleteState() {
  const key = session && slotKey(), slot = settings.slot;
  if (!key) return;
  const yes = await ask({ title: `Delete the state in ${slotName(slot)}?`,
    text: [slot === LAST && 'The next one is kept when you close the game.',
      'This can\'t be undone. The game\'s own save stays.'],
    buttons: [{ label: 'Delete', value: true, danger: true }] });
  if (!yes) return;
  try {
    await everything.remove({ ...nothing(), states: [[key]] });
    status(`${slotName(slot)} is empty now.`, 'ok');
  } catch (err) { fail(err); }
  refreshSlots();
}

// Puts the machine in the chosen slot, with a small picture of it.
// A state holds one console, so with two linked there are none.
function statesAllowed() {
  if (!session?.link) return !!session;
  status('Save states don\'t work while the link cable is in. Games still save by themselves.');
  return false;
}

async function saveState() {
  if (!statesAllowed()) return;
  if (settings.slot === LAST) {
    status('Nothing was saved: Last played is kept by itself. Choose another slot to save to.',
      'error');
    return;
  }
  try {
    const { core } = session;
    const bytes = tagState(core.saveState(), session.hash, session.clockAt);
    await states.put(slotKey(),
      { bytes, thumb: thumbnail(core.video()), created: Date.now(), name: session.name });
    status(`Saved state to slot ${settings.slot}.`, 'ok');
    refreshSlots();
  } catch (err) { fail(err); }
}

// Puts a state in the running game, keeping the one before for Undo.
// `made`: when, for states from before they carried their time.
function loadStateBytes(bytes, label, made) {
  const { core } = session;
  const raw = stateForGame(bytes, session.hash);  // throws for another game's state
  const undo = { bytes: core.saveState(), clockAt: session.clockAt };
  core.loadState(raw);         // throws and leaves the machine unchanged on failure
  session.undo = undo;
  session.clockAt = untagState(bytes).time || made || Date.now();
  syncClock();
  audio.clear();
  acc = 0;
  status(`Loaded ${label}.`, 'ok');
  updateUi();
}

async function loadState() {
  if (!statesAllowed()) return;
  try {
    const rec = await states.get(slotKey());
    if (!rec) { status(`${slotName(settings.slot)} is empty.`); return; }
    loadStateBytes(rec.bytes, settings.slot === LAST ? 'where you left off'
      : `slot ${settings.slot}`, rec.created);
  } catch (err) { fail(err); }
}

// Returns the machine to where it was when a state was last loaded.
function undoLoad() {
  if (!session?.undo || !statesAllowed()) return;
  try {
    session.core.loadState(session.undo.bytes);
    session.clockAt = session.undo.clockAt;
    syncClock();
    session.undo = null;
    audio.clear();
    status('Went back to before the load.', 'ok');
    updateUi();
  } catch (err) { fail(err); }
}

// ------------------------------------------------------------ controls UI
function mappingSystem() { return $('map-system').value || 'test'; }

function padLabel(pad) {
  return `${pad.id}${pad.mapping === 'standard' ? '' : ' (non-standard layout)'}`;
}

// System, then Device 1 (the keyboard or the first controller) and its
// buttons, then Device 2 where the system has a second port: the second
// controller or an accessory (accessories.js). A one-port system's only device
// is just "Device".
function renderControls() {
  const systemId = mappingSystem();
  const system = systemById(systemId);
  const live = session && session.core.info.system_id === systemId;
  const mask = live ? session.core.info.buttons
    : CORE_INFO[system?.core]?.buttons ?? 0;   // a system not built yet has no buttons to map
  const ports = live ? session.core.info.ports : CORE_INFO[system?.core]?.ports ?? 1;
  const pads = input.pads();
  const two = !!mask && ports >= 2;
  $('mapping-none').hidden = !!mask;
  $('device1-box').hidden = !mask;
  $('device2-box').hidden = !two;
  if (!mask) return;

  const d1 = $('device');
  const current = d1.value || KEYBOARD;
  d1.replaceChildren(new Option('Keyboard', KEYBOARD));
  if (pads[0]) d1.add(new Option(padLabel(pads[0]), padKey(pads[0])));
  d1.value = [...d1.options].some(o => o.value === current) ? current : KEYBOARD;
  $('device-label').textContent = two ? 'Device 1' : 'Device';
  $('device-note').hidden = !input.layoutUnknown(d1.value, systemId);
  renderMapping($('mapping'), d1.value, systemId, mask);
  renderAutofire(systemId, mask);
  if (!two) return;

  const d2 = $('device2');
  const second = pads[1] ? padLabel(pads[1]) : 'Second controller (not connected)';
  d2.replaceChildren(new Option(second, 'pad'));
  const all = ACCESSORIES[systemId], used = !all ? 'pad' : live ? session.device
    : accessoryFor(systemId, settings[`${systemId}Device`], 0, pads.length, enabled);
  if (all) {
    const chosen = settings[`${systemId}Device`];
    const now = used === 'pad' ? second : all[used].label;
    d2.prepend(new Option(`Automatic: ${now}`, 'auto'));
    for (const [id, a] of Object.entries(all))
      if (id !== 'pad' && enabled(a.feature)) d2.add(new Option(a.label, id));
    d2.value = all[chosen] && enabled(all[chosen].feature) ? chosen : 'auto';
  }
  // The Zapper and the paddle leave room for a pad (see nes.c).
  const taken = systemId === 'snes' && (used === 'gun' || used === 'mouse2');
  const pad2 = taken ? null : pads[1], note = all?.[used].note;
  $('scope-row').hidden = systemId !== 'snes' || used !== 'gun';
  $('accessory-note').hidden = !note;
  $('accessory-note').textContent = note ?? '';
  $('pad2-note').hidden = used !== 'pad' || !!pads[1];
  $('mapping2').hidden = $('mapping2-buttons').hidden = !pad2;
  $('device2-note').hidden = !pad2 || !input.layoutUnknown(padKey(pad2), systemId);
  if (pad2) renderMapping($('mapping2'), padKey(pad2), systemId, mask);
}

// A system's autofire, as Input.repeat needs it: null if no button has it.
function rapidOn(systemId) {
  const { buttons, frames } = settings.autofire[systemId] ?? {};
  return Array.isArray(buttons) && buttons.length ? { buttons, frames: frames > 0 ? frames : 3 }
    : null;
}

// Its checkboxes, one for each button that can have it, and the speed.
function renderAutofire(systemId, mask) {
  const now = settings.autofire[systemId] ?? {}, buttons = now.buttons ?? [];
  const change = to => {
    settings.autofire[systemId] = { buttons, frames: +$('autofire-speed').value, ...to };
    if (!settings.autofire[systemId].buttons.length) delete settings.autofire[systemId];
    persist();
    renderControls();
  };
  $('autofire-list').replaceChildren(...RAPID_BUTTONS
    .filter(name => mask >> BUTTONS.indexOf(name) & 1).map(name => {
      const label = document.createElement('label'), box = document.createElement('input');
      box.type = 'checkbox';
      box.checked = buttons.includes(name);
      box.dataset.button = name;
      box.onchange = () => change({ buttons: RAPID_BUTTONS.filter(n =>
        (n === name ? box.checked : buttons.includes(n))) });
      label.append(box, ` ${buttonLabel(name, systemId)}`);
      return label;
    }));
  $('autofire-speed').value = String(now.frames ?? 3);
  if ($('autofire-speed').selectedIndex < 0) $('autofire-speed').value = '3';
  $('autofire-speed').disabled = !buttons.length;
  $('autofire-speed').onchange = () => change({});
}

// One device's buttons as a table, each with what is mapped to it, Set to
// replace that and + to add to it.
function renderMapping(table, device, systemId, mask) {
  const mapping = input.mappingFor(device, systemId);
  table.replaceChildren();
  BUTTONS.forEach((name, bit) => {
    if (!(mask & (1 << bit))) return;
    const tr = table.insertRow();
    tr.dataset.button = name;
    tr.insertCell().textContent = buttonLabel(name, systemId);
    const binds = tr.insertCell();
    binds.className = 'binds';
    binds.textContent = (mapping[name] || []).map(describeBinding).join(', ') || '—';
    const actions = tr.insertCell();
    actions.className = 'actions';
    const set = document.createElement('button');
    set.textContent = 'Set';
    set.title = 'Replace with one new input';
    set.setAttribute('aria-label', `Set the input for ${buttonLabel(name, systemId)}`);
    set.onclick = () => capture(tr, device, systemId, name, false);
    const add = document.createElement('button');
    add.textContent = '+';
    add.title = 'Add another input for this button';
    add.setAttribute('aria-label', `Add another input for ${buttonLabel(name, systemId)}`);
    add.onclick = () => capture(tr, device, systemId, name, true);
    actions.append(set, ' ', add);
  });
}

// The second controller's device key, or null when there is none.
function pad2Key() { const p = input.pads()[1]; return p ? padKey(p) : null; }

// Waits for one input for a button and stores it. Returns false if cancelled.
// `step` ("3 of 8") is shown during Map all.
async function capture(row, device, systemId, name, append, step = '') {
  row.classList.add('capturing');
  const note = $('capture-note');
  note.hidden = false;
  $('capture-stop').hidden = false;
  const press = device === KEYBOARD ? 'key' : 'controller button or stick direction';
  note.textContent = `Press the ${press} for ${buttonLabel(name, systemId)}` +
    `${step ? ` (${step})` : ''}. Esc or Stop cancels.`;
  const binding = await input.captureNext(device);
  note.hidden = true;
  $('capture-stop').hidden = true;
  row.classList.remove('capturing');
  if (!binding) { renderControls(); return false; }
  const existing = input.mappingFor(device, systemId)[name] || [];
  input.setBinding(device, systemId, name,
    append ? [...new Set([...existing, binding])] : [binding]);
  return true;
}

// Asks for every button of the system in turn, each replaced by one input.
// Stopping part way keeps the buttons already set.
async function mapAll(table, button, device) {
  if (!device) return;
  const systemId = mappingSystem();
  const names = [...table.rows].map(r => r.dataset.button);
  button.disabled = true;
  try {
    for (let i = 0; i < names.length; i++) {
      const row = [...table.rows].find(r => r.dataset.button === names[i]);
      if (!row || !await capture(row, device, systemId, names[i], false,
        `${i + 1} of ${names.length}`)) break;
    }
  } finally {
    button.disabled = false;
  }
}

// ------------------------------------------------------------ audio UI
// The volume of each of the console's sound channels, 100 being normal.
function channelKey(name) { return `${session.core.info.system_id}:${name}`; }

function applyChannelVolumes() {
  if (!session) return;
  session.core.channels.forEach((name, i) => {
    const volume = (settings.channelVolumes[channelKey(name)] ?? 100) * 2.56;
    session.core.setChannelVolume(i, volume);
    session.link?.core.setChannelVolume(i, volume);
  });
}

// One volume slider for each sound channel of the running game's console.
function renderChannels() {
  const box = $('channels');
  box.replaceChildren();
  if (!session) return;
  session.core.channels.forEach((name, i) => {
    const row = document.createElement('div');
    row.className = 'row';
    const label = document.createElement('label');
    label.textContent = name;
    const range = document.createElement('input');
    range.type = 'range'; range.min = 0; range.max = 200;
    range.value = settings.channelVolumes[channelKey(name)] ?? 100;
    range.title = `${name} volume (100 = normal)`;
    range.id = label.htmlFor = `channel-${i}`;
    range.oninput = () => {
      settings.channelVolumes[channelKey(name)] = +range.value;
      session.core.setChannelVolume(i, +range.value * 2.56);
      persist();
    };
    row.append(label, range);
    box.append(row);
  });
}

// ------------------------------------------------------------ cheats
// session.cheats: { mem, engine, list: [{ name, code, type, on, program,
// format, problem }], search }, or absent where the core has no cheats.
const SEARCH_ROWS = 100;
let cheatEditing = null;       // the cheat in the form, or null for a new one

// A cheat with its code read: `program` stays null, and `problem` says why, if
// it can't be.
function readCheat(system, { name, code, type, on }) {
  const c = { name, code, type, on, program: null, format: '', problem: '' };
  try { Object.assign(c, parseCodes(system, code, type)); } catch (err) { c.problem = err.message; }
  return c;
}

// Reads this game's stored cheats and applies those that are on. Returns a
// note for the status line.
async function loadCheats() {
  const s = session;
  const mem = enabled('cheats') ? s.core.cheatMemory() : null;
  cheatEditing = null;
  if (mem) {
    s.cheats = { mem, engine: new CheatEngine(mem), list: [], search: null };
    let stored = [];
    try { stored = await cheats.get(s.gameKey) ?? []; } catch { /* storage unavailable: none */ }
    if (s !== session) return '';
    s.cheats.list = stored.map(c => readCheat(s.core.info.system_id, c));
    applyCheats();
  }
  clearCheatForm();
  renderCheats();
  const n = s.cheats?.list.filter(c => c.on && c.program).length ?? 0;
  return n ? `${n} cheat${n === 1 ? '' : 's'} on.` : '';
}

// Gives the cheats that are on to the core, and keeps what it says of each.
function applyCheats() {
  const { engine, list } = session.cheats;
  const used = list.filter(c => c.on && c.program);
  const problems = engine.set(used.map(c => c.program));
  used.forEach((c, i) => { c.problem = problems[i]; });
}

// After any change: use the cheats, show them and store them.
async function cheatsChanged() {
  const s = session;
  applyCheats();
  renderCheats();
  try {
    await cheats.put(s.gameKey,
      s.cheats.list.map(({ name, code, type, on }) => ({ name, code, type, on })));
  }
  catch (err) { fail(new Error(`The cheats could not be stored in this browser: ${err.message}`)); }
}

function clearCheatForm() {
  cheatEditing = null;
  $('cheat-name').value = $('cheat-code').value = '';
  $('cheat-type').value = 'auto';
  $('cheat-error').hidden = true;
  renderCheatForm();
}

// The form's words: it adds a cheat, or changes the one being edited.
function renderCheatForm() {
  $('cheat-form-title').textContent = cheatEditing ? 'Change this cheat' : 'Add a cheat';
  $('cheat-add').textContent = cheatEditing ? 'Save changes' : 'Add cheat';
  $('cheat-cancel').hidden = !cheatEditing;
}

// Fills the form, to change a cheat or to finish a new one.
function editCheat(name, code, type, cheat) {
  cheatEditing = cheat;
  $('cheat-name').value = name;
  $('cheat-code').value = code;
  $('cheat-type').value = type;
  $('cheat-error').hidden = true;
  renderCheatForm();
  $('cheat-form-title').scrollIntoView({ block: 'nearest' });
  $('cheat-name').focus();
}

// Adds the form's cheat, or puts it in place of the one being changed.
function submitCheat() {
  if (!session?.cheats) return;
  const code = $('cheat-code').value.trim();
  const c = readCheat(session.core.info.system_id, {
      name: $('cheat-name').value.trim() || code.split('\n')[0], code,
      type: $('cheat-type').value, on: true });
  $('cheat-error').textContent = c.problem;
  $('cheat-error').hidden = !c.problem;
  if (c.problem) return;
  const { list } = session.cheats;
  const at = list.indexOf(cheatEditing);
  if (at >= 0) list[at] = c; else list.push(c);
  clearCheatForm();
  cheatsChanged();
}

function exportCheats() {
  const list = session?.cheats?.list;
  if (list?.length) download(new TextEncoder().encode(writeCht(list)), `${baseName()}.cht`);
}

// Replaces the game's cheats with a file's, after asking if there are any.
// A file with nothing usable changes nothing.
async function importCheats(file) {
  const s = session;
  if (!s?.cheats) return;
  try {
    if (file.size > 1 << 20) throw new Error('This isn\'t a cheat file (.cht).');
    const { list, skipped } = readCht(await file.text());
    if (s !== session) return;
    const read = list.map(c => readCheat(s.core.info.system_id, c));
    const bad = read.filter(c => !c.program).length;
    if (!read.length) throw new Error(`${file.name} has no cheat codes in it.`);
    if (bad === read.length)
      throw new Error(`None of the codes in ${file.name} are for this system. The first problem: ` +
        `${read[0].problem}`);
    const count = n => `${n} cheat${n === 1 ? '' : 's'}`;
    const old = s.cheats.list.length;
    if (old && !confirm(`Replace this game's ${count(old)} with the ${count(read.length)} in ` +
        `${file.name}? The current list is deleted. To keep a copy, cancel and use Export cheats ` +
        `first.`)) {
      status('Import canceled. Your cheats are unchanged.');
      return;
    }
    s.cheats.list = read;
    clearCheatForm();
    await cheatsChanged();
    const notes = [];
    if (bad) notes.push(` ${bad} can't be used; the list says why.`);
    if (skipped)
      notes.push(` ${skipped} had no code and ${skipped === 1 ? 'was' : 'were'} left out.`);
    status(`${count(read.length)} imported from ` +
      `${file.name}${old ? ', replacing the old list' : ''}.${notes.join('')}`, 'ok');
  } catch (err) { fail(err); }
}

// The cheat list, each with a checkbox, Edit and Remove.
function renderCheats() {
  const state = session?.cheats;
  $('cheat-box').hidden = !state;
  $('cheat-none').hidden = !!state;
  $('cheat-none').textContent = session ? 'This system has no cheats.'
    : 'Load a game to use cheats.';
  if (!state) return;
  $('cheats-export').disabled = !state.list.length;
  $('cheat-type-row').hidden = session.system.id !== 'gba';
  $('cheat-examples').textContent = `For example ${exampleCodes(session.core.info.system_id)}.`;
  $('cheat-list').replaceChildren(...state.list.map(c => {
    const li = document.createElement('li');
    const label = document.createElement('label');
    const box = document.createElement('input');
    box.type = 'checkbox';
    box.checked = c.on;
    box.onchange = () => {
      c.on = box.checked;
      if (!c.on && c.program) c.problem = '';
      cheatsChanged();
    };
    const text = document.createElement('div');
    text.textContent = c.name;
    const about = document.createElement('p');
    about.className = c.problem ? 'cheat-problem' : 'hint';
    about.textContent = c.problem || c.format;
    text.append(about);
    label.append(box, text);
    const edit = document.createElement('button');
    edit.textContent = 'Edit';
    edit.setAttribute('aria-label', `Edit ${c.name}`);
    edit.onclick = () => editCheat(c.name, c.code, c.type, c);
    const remove = document.createElement('button');
    remove.textContent = 'Remove';
    remove.setAttribute('aria-label', `Remove ${c.name}`);
    remove.onclick = () => {
      state.list.splice(state.list.indexOf(c), 1);
      if (cheatEditing === c) clearCheatForm();
      cheatsChanged();
    };
    li.append(label, edit, remove);
    return li;
  }));
  renderSearch();
}

// The search. The first one can also be for an unknown number: it only
// remembers every value, to compare with later.
function renderSearch() {
  const search = session?.cheats?.search;
  const test = $('search-test');
  const chosen = test.value;
  test.replaceChildren(...(search ? [] : [new Option('is unknown', 'any')]),
    ...SEARCH_TESTS.filter(([, , number]) => search || number)
        .filter(([id]) => search || id !== 'by')
        .map(([id, label]) => new Option(label, id)));
  test.value = [...test.options].some(o => o.value === chosen) ? chosen : 'eq';
  $('search-number').hidden = !searchNeedsNumber();
  $('search-size').disabled = !!search;
  $('search-go').textContent = search ? 'Narrow down' : 'Search';
  $('search-new').hidden = !search;
  $('search-note').textContent = !search ? '' :
    !search.found ? 'Remembered every value. Play until the number changes, then narrow it down.' :
    !search.count ? 'No place matches. Start a new search, perhaps with another size.' :
    `${search.count.toLocaleString()} place${search.count === 1 ? '' : 's'} ` +
      `left${search.count > SEARCH_ROWS ? `; showing the first ${SEARCH_ROWS}` : ''}.`;
  const rows = search?.results(SEARCH_ROWS) ?? [];
  $('search-results').hidden = !rows.length;
  $('search-results').tBodies[0].replaceChildren(...rows.map(r => {
    const tr = document.createElement('tr');
    for (const v of [addressText(session.core.info.system_id, r.address), r.value, r.before])
      tr.insertCell().textContent = String(v);
    const use = document.createElement('button');
    use.textContent = 'Use';
    use.title = 'Make a cheat that holds this value';
    use.setAttribute('aria-label', `Make a cheat for ${tr.cells[0].textContent}`);
    use.onclick = () => editCheat('',
        holdCode(session.core.info.system_id, r.address, search.size,
          +tr.cells[1].textContent), 'auto',
          null);
    tr.insertCell().append(use);
    return tr;
  }));
}
function searchNeedsNumber() {
  return SEARCH_TESTS.some(([id, , number]) => id === $('search-test').value && number);
}

// Reads the search form, and starts the search or narrows it down.
function runSearch() {
  const state = session?.cheats;
  if (!state) return;
  const test = $('search-test').value;
  let number = 0;
  if (searchNeedsNumber()) {
    const text = $('search-number').value.trim().replace(/,/g, '').replace(/^\$/, '0x');
    number = /^-?\d+$|^0x[0-9a-f]+$/i.test(text) ? Number(text) : NaN;
    if (Number.isNaN(number)) {
      $('search-note').textContent = 'Enter a whole number (or a hexadecimal one starting with $).';
      return;
    }
  }
  const size = +$('search-size').value, range = 2 ** (size * 8);
  if (number >= range || number < -range / 2) {
    $('search-note').textContent = `That number doesn't fit in ${size} ` +
      `byte${size === 1 ? '' : 's'}. ${state.search ? 'Start a new search with' : 'Choose'} a ` +
      `larger size.`;
    return;
  }
  state.search ??= new MemorySearch(state.mem, state.mem.blocks(), size);
  if (test !== 'any') state.search.narrow(test, number);
  renderSearch();
}

// The values shown follow the game while the panel is open.
setInterval(() => {
  const search = session?.cheats?.search;
  if (!search?.found || !$('cheats').open || $('panel').hidden) return;
  const rows = $('search-results').tBodies[0].rows;
  search.results(rows.length).forEach((r, i) => {
    rows[i].cells[1].textContent = String(r.value);
  });
}, 250);

$('cheat-type').append(...GBA_FORMATS.map(([id, label]) => new Option(label, id)));
$('cheats-export').onclick = exportCheats;
$('cheats-import').onchange = ev => {
  const f = ev.target.files[0];
  ev.target.value = '';
  if (f) importCheats(f);
};
$('cheat-add').onclick = submitCheat;
$('cheat-cancel').onclick = clearCheatForm;
$('search-go').onclick = runSearch;
$('search-new').onclick = () => { session.cheats.search = null; renderSearch(); };
$('search-test').onchange = () => { $('search-number').hidden = !searchNeedsNumber(); };
$('search-number').onkeydown = ev => { if (ev.key === 'Enter') runSearch(); };

// ------------------------------------------------------------ video UI
// How the picture reached the player's eyes: the cable and the screen.
// LCD color correction is a per-system choice, offered only for games
// shown on a handheld color screen.
function applyScreen() {
  const box = $('lcd-colors'), gl = video.filtersAvailable;
  const lcd = session?.lcd, handheld = !!session?.handheld;
  const id = session?.system.id, wired = !!id && !handheld && id !== 'test';
  box.disabled = !lcd || !gl;
  // With no such game loaded, the box shows whether they are on for all.
  box.checked = !!(lcd ? settings.lcdColors[id]
    : SYSTEMS.every(s => !s.lcdColors || settings.lcdColors[s.id]));
  const color = [['gb', 'Game Boy Color'], ['gba', 'Game Boy Advance']]
    .filter(([sys]) => enabled(sys)).map(([, name]) => name);
  $('lcd-note').textContent = lcd ? '' : `For ${listed(color)} games.`;
  // A handheld's screen showed every line, so nothing of those is cut.
  $('trim-edges').disabled = !settings.integerScale || handheld;
  // A Game & Watch's picture is a drawing with far more dots than any screen
  // of the time, so the filters that show a screen's dots have no place.
  const drawing = id === 'gw';
  if (gl) video.filter = drawing ? 'smooth' : handheld ? settings.handheldFilter : settings.filter;
  video.integerScale = settings.integerScale && !drawing;
  video.lcdColors = lcd && box.checked ? lcd : null;
  video.trim = wired && settings.trimEdges;
  // Some Nintendo 64 games squeeze a wider view into the picture, for a
  // widescreen television to stretch from 4:3 to 16:9. Kept for each game.
  const wide = $('n64-wide'), n64 = id === 'n64';
  wide.disabled = !n64;
  wide.checked = n64 && !!settings.n64Wide[session.gameKey];
  $('n64-wide-note').textContent = n64 ? 'Only for this game, with its own widescreen mode on.'
    : 'For Nintendo 64 games. Open one first.';
  video.stretch = wide.checked ? 4 / 3 : 1;
  video.brightness = settings.brightness / 100;
  $('brightness').value = String(settings.brightness);
  $('brightness-value').textContent = `${settings.brightness}%`;
  // The Virtual Boy's lights are as quick as they come, and the cores of the
  // Game & Watch and the Pokémon Mini do their own slow screens.
  video.ghosting = handheld && !['vb', 'gw', 'pm'].includes(id) && settings.ghosting;
  video.cable = wired && settings.tvCable !== 'off' ? { kind: settings.tvCable, system: id } : null;
  renderPreset('tv');
  renderPreset('handheld');
  video.redraw();
}

// Which screen the running game is shown on. Handhelds had their own; the
// others, and the Super Game Boy, a television. Called when a game starts or
// changes consoles.
function chooseScreen() {
  const { id } = session.system;
  session.lcd = session.lcdFor();
  session.handheld = ['gba', 'vb', 'gw', 'pm'].includes(id) ||
    (id === 'gb' && (gbModel() !== 4 || !!session.lcd));
}

// The picture settings of a group, 'tv' or 'handheld', as they are now.
function currentLook(group) {
  if (group === 'tv') return { filter: settings.filter, cable: settings.tvCable };
  return { filter: settings.handheldFilter, ghosting: settings.ghosting,
    lcdColors: { ...settings.lcdColors } };
}

// A preset as such settings. LCD colors go to every system that has them.
function presetLook(group, name) {
  const { filter, cable, ghosting, lcd } = PRESETS[group][name];
  if (group === 'tv') return { filter, cable };
  return { filter, ghosting,
    lcdColors: Object.fromEntries(SYSTEMS.filter(s => s.lcdColors).map(s => [s.id, lcd])) };
}

// The preset a group's settings amount to, or 'own' if they match none.
function activePreset(group) {
  const now = currentLook(group);
  const same = look => look.filter === now.filter && look.cable === now.cable &&
    look.ghosting === now.ghosting &&
    Object.entries(look.lcdColors ?? {}).every(([id, on]) => !!now.lcdColors[id] === on);
  return Object.keys(PRESETS[group]).find(k => same(presetLook(group, k))) ?? 'own';
}

// The menu follows the settings. "Your own mix" is there once one was made.
function renderPreset(group) {
  const menu = $(`${group}-preset`), active = activePreset(group);
  menu.replaceChildren(...Object.entries(PRESETS[group]).map(([k, p]) => new Option(p.label, k)));
  if (active === 'own' || settings.ownLook[group]) menu.add(new Option('Your own mix', 'own'));
  menu.value = active;
  menu.disabled = !video.filtersAvailable;
}

// Changes a group to a preset, or back to the user's own mix. A mix that is
// on is kept first, so trying a preset never loses it.
function choosePreset(group, name) {
  if (activePreset(group) === 'own') settings.ownLook[group] = currentLook(group);
  const look = name === 'own' ? settings.ownLook[group] : presetLook(group, name);
  const picked = Object.hasOwn(FILTERS, look.filter) ? look.filter : 'sharp';
  if (group === 'tv') {
    settings.filter = $('filter').value = picked;
    settings.tvCable = Object.hasOwn(CABLES, look.cable) ? look.cable : 'off';
    $('tv-cable').value = settings.tvCable;
  } else {
    settings.handheldFilter = $('handheld-filter').value = picked;
    settings.ghosting = $('ghosting').checked = !!look.ghosting;
    settings.lcdColors = { ...look.lcdColors };
  }
  persist();
  applyScreen();
}

// Settings stored before the two groups had one filter for both, and one mix.
function splitOldLook() {
  if (!Object.hasOwn(FILTERS, settings.handheldFilter)) settings.handheldFilter = settings.filter;
  const { filter, tvCable, ghosting, lcdColors } = settings.ownLook;
  if (filter)
    settings.ownLook = { tv: { filter, cable: tvCable },
      handheld: { filter, ghosting, lcdColors } };
}

// Televisions hid the edges of the NES picture. The top and bottom 8 lines
// are never shown: games redraw there. The sides are, as some games use them
// (Castlevania's score starts at the very left), unless the player hides
// them for the scraps others leave: at the left up to 16 dots, as that side
// is often half blanked.
function applyCrop() {
  const side = settings.nesEdges;
  video.crop = session?.core.info.system_id === 'nes' ?
      { left: side ? 16 : 0, right: side ? 8 : 0, top: 8, bottom: 8 } : null;
}

// ------------------------------------------------------------ BIOS UI
// One added BIOS or chip file: its name, then size and date, and a Remove
// button on the right.
function biosFileCard(name, details) {
  const line = document.createElement('div');
  line.className = 'bios-file';
  const text = document.createElement('div');
  const nm = document.createElement('div');
  nm.className = 'bios-file-name';
  nm.textContent = name;
  const meta = document.createElement('div');
  meta.className = 'hint';
  meta.textContent = details;
  text.append(nm, meta);
  const remove = document.createElement('button');
  remove.textContent = 'Remove';
  line.append(text, remove);
  return { line, remove };
}

// One row for each built system whose core takes a BIOS (from cores.js, so
// no core has to be started to find out).
async function renderBios() {
  const rows = [];
  for (const sys of SYSTEMS.filter(s => s.core && enabled(s.id))) {
    const need = biosNeed(sys);
    if (need === BIOS.NONE) continue;
    const files = biosList(await biosFiles.get(sys.id).catch(() => null));
    const row = document.createElement('div');
    row.className = 'bios';
    const title = document.createElement('p');
    title.className = 'bios-title';
    title.textContent = sys.name;
    row.append(title);
    const fileInput = (onFile) => {
      const file = document.createElement('input');
      file.type = 'file'; file.hidden = true;
      file.onchange = ev => {
        const f = ev.target.files[0];
        ev.target.value = '';
        if (f) onFile(f);
      };
      return file;
    };
    if (sys.biosMulti) {
      for (const [i, f] of files.entries()) {
        const { line, remove } = biosFileCard(f.label || f.name,
          `${f.label ? f.name + ' · ' : ''}${f.bytes.length.toLocaleString()} bytes · added ` +
            `${new Date(f.added).toLocaleDateString()}`);
        remove.setAttribute('aria-label', `Remove ${f.name}`);
        remove.onclick = async () => {
          try {
            const left = files.filter((_, k) => k !== i);
            if (left.length) await biosFiles.put(sys.id, { files: left });
            else await biosFiles.delete(sys.id);
            status(`${f.name} removed. It applies from the next game you load.`, 'ok');
          } catch (err) { fail(err); }
          renderBios();
        };
        row.append(line);
      }
      if (!files.length) {
        const state = document.createElement('p');
        state.className = 'hint';
        state.textContent = `No ${sys.biosNoun}s added.`;
        row.append(state);
      }
      const buttons = document.createElement('div');
      buttons.className = 'row buttons';
      const add = document.createElement('label');
      add.className = 'button';
      add.textContent = 'Add file…';
      const input = fileInput(f => addChipFile(sys, f));
      input.id = `bios-file-${sys.id}`;
      add.append(input);
      buttons.append(add);
      row.append(buttons);
    } else {
      const rec = files[0];
      let state;
      const removeBios = async () => {
        try {
          await biosFiles.delete(sys.id);
          status(`${sys.name} BIOS removed. It applies from the next game you load.`, 'ok');
        }
        catch (err) { fail(err); }
        renderBios();
      };
      if (rec) {
        const card = biosFileCard(rec.name,
            `${rec.bytes.length.toLocaleString()} bytes · added ` +
              `${new Date(rec.added).toLocaleDateString()}`);
        card.remove.setAttribute('aria-label', `Remove ${rec.name}`);
        card.remove.onclick = removeBios;
        state = card.line;
      } else {
        state = document.createElement('p');
        state.className = 'hint';
        state.textContent = need === BIOS.REQUIRED ? 'Not set. Games for this system need one.'
          : 'Not set. The built-in replacement is used.';
      }
      const buttons = document.createElement('div');
      buttons.className = 'row buttons';
      const choose = document.createElement('label');
      choose.className = 'button';
      choose.textContent = rec ? 'Replace…' : 'Choose file…';
      const input = fileInput(f => setBios(sys, f));
      input.id = `bios-file-${sys.id}`;
      choose.append(input);
      buttons.append(choose);
      row.append(state, buttons);
    }
    if (sys.biosHint) {
      const hint = document.createElement('p');
      hint.className = 'hint';
      hint.textContent = sys.biosHint;
      row.append(hint);
    }
    rows.push(row);
  }
  $('bios-list').replaceChildren(...rows);
  $('bios-none').hidden = rows.length > 0;
}

// Tests every kept file with its system's core and deletes those the core
// won't take or that can't be read back. (The files are copies kept in this
// browser, so they don't depend on the folder they came from.) A core is
// started only for a system with files. Returns the names deleted.
async function checkBiosFiles() {
  const gone = [];
  for (const sys of SYSTEMS.filter(s => s.core)) {
    try {
      const files = biosList(await biosFiles.get(sys.id));
      if (!files.length) continue;
      const good = [];
      let core = await Core.create(sys.core);
      for (const f of files) {
        try { core.loadBios(new Uint8Array(f.bytes)); good.push(f); }
        catch { gone.push(f.name || `${sys.name} file`); core = await Core.create(sys.core); }
      }
      if (good.length === files.length) continue;
      if (!good.length) await biosFiles.delete(sys.id);
      else await biosFiles.put(sys.id, { files: good });
    } catch {
      /* no storage, or the core didn't load: nothing is known about the
       * files, so they stay */
    }
  }
  if (gone.length) renderBios();
  return gone;
}

// Checks the file with a fresh core before keeping it.
async function setBios(sys, file) {
  await biosReady;
  try {
    const bytes = new Uint8Array(await file.arrayBuffer());
    const core = await Core.create(sys.core);
    try { core.loadBios(bytes); }
    catch (err) {
      throw new Error(`${file.name} wasn't accepted as a ${sys.name} BIOS. ${err.message}`);
    }
    await biosFiles.put(sys.id, { bytes, name: file.name, added: Date.now() });
    status(`${sys.name} BIOS set to ${file.name}. It applies from the next game you load.`, 'ok');
  } catch (err) { fail(err); }
  renderBios();
}

// What a kept file is, whichever version: the core's name for it without
// the "(Nintendo)" that marks the console maker's own.
function biosKind(f) {
  return `${(f.label || f.name).replace(/ \([^)]*\)$/, '')}:${f.bytes.length}`;
}
function isOfficial(f) { return !!f.label?.endsWith('(Nintendo)'); }

// Adds a chip or boot file after a fresh core accepts it. A file the core
// names the same as one already kept (the same chip, or the same half of its
// firmware) replaces it.
async function addChipFile(sys, file) {
  await biosReady;
  try {
    const bytes = new Uint8Array(await file.arrayBuffer());
    const core = await Core.create(sys.core);
    let label;
    try { label = core.loadBios(bytes); }
    catch (err) {
      throw new Error(`${file.name} wasn't accepted as a ${sys.name} ${sys.biosNoun}. ` +
        `${err.message}`);
    }
    const entry = { bytes, name: file.name, label, added: Date.now() };
    const files = biosList(await biosFiles.get(sys.id).catch(() => null))
        .filter(f => biosKind(f) !== biosKind(entry));
    files.push(entry);
    await biosFiles.put(sys.id, { files });
    status(`${file.name} added${label ? ` (${label})` : ''}. It applies from the next game you ` +
      `load.`, 'ok');
  } catch (err) { fail(err); }
  renderBios();
}

// Offers every file in a chosen folder, or those dropped, to each system that
// takes a BIOS, and keeps what the cores accept:
// - a system with several chip files keeps each accepted one (a newer file
//   of the same kind replaces the old one). Files go largest first, and a
//   part whose name extends a kept file's (the "DSP-1 program" half of a
//   kept "DSP-1") is left out.
// - a system with one BIOS takes one only if it has none yet: the file its
//   core names as the console maker's own, else the only file it accepts.
//   Several others are listed for the user to choose from.
async function importBiosFolder(fileList) {
  await biosReady;
  const MAX = 1 << 20;   // BIOS and chip files are small; skip games and databases
  const files = [...fileList].filter(f => f.size > 0 && f.size <= MAX && !f.name.startsWith('.'))
    .sort((x, y) => y.size - x.size || x.name.localeCompare(y.name));
  if (!files.length) { status('No files of BIOS size were found there.', 'error'); return; }
  const bytesOf = new Map();
  const read = async f => {
    if (!bytesOf.has(f)) bytesOf.set(f, new Uint8Array(await f.arrayBuffer()));
    return bytesOf.get(f);
  };
  const lines = [];
  try {
    for (const sys of SYSTEMS.filter(s => s.core && s.id !== 'test' && enabled(s.id))) {
      if (biosNeed(sys) === BIOS.NONE) continue;
      const core = await Core.create(sys.core);
      const kept = biosList(await biosFiles.get(sys.id).catch(() => null));
      if (sys.biosMulti) {
        const added = [];
        let list = kept;
        for (const f of files) {
          const bytes = await read(f);
          let label;
          try { label = core.loadBios(bytes); } catch { continue; }
          const entry = { bytes, name: f.name, label, added: Date.now() };
          const old = list.find(e => biosKind(e) === biosKind(entry));
          if (old) {
            // Of several versions in the folder, the console maker's own is
            // kept, else the first; and it is never replaced by another's.
            if (!isOfficial(entry) && (isOfficial(old) || added.includes(old)) ||
                added.includes(old) && isOfficial(old)) continue;
            list = list.filter(e => e !== old);
            if (added.includes(old)) added.splice(added.indexOf(old), 1);
          } else if (label && added.some(e => label.startsWith(e.label + ' '))) continue;
          list = [...list, entry];
          added.push(entry);
        }
        if (added.length) {
          await biosFiles.put(sys.id, { files: list });
          const names = added.map(e => e.label ? `${e.label} (${e.name})` : e.name);
          lines.push(`${sys.name}: added ${names.join(', ')}.`);
        }
        continue;
      }
      const accepted = [];
      for (const f of files) {
        const bytes = await read(f);
        try {
          accepted.push({ f, bytes, label: core.loadBios(bytes) });
        } catch { /* not this system's */ }
      }
      if (!accepted.length) continue;
      if (kept.length) {
        lines.push(`${sys.name}: kept your current BIOS ${kept[0].name}.`);
        continue;
      }
      const unique = accepted.filter((a, i) =>
          accepted.findIndex(b => b.bytes.length === a.bytes.length &&
            b.bytes.every((v, k) => v === a.bytes[k])) === i);
      const pick = unique.find(a => /Nintendo/.test(a.label)) ?? (unique.length === 1 ? unique[0]
        : null);
      if (!pick) {
        lines.push(`${sys.name}: several possible BIOS files ` +
          `(${unique.map(a => a.f.name).join(', ')}); choose one below.`);
        continue;
      }
      await biosFiles.put(sys.id, { bytes: pick.bytes, name: pick.f.name, added: Date.now() });
      lines.push(`${sys.name}: set to ${pick.f.name}${pick.label ? ` (${pick.label})` : ''}.`);
    }
  } catch (err) { fail(err); }
  status(lines.length ? `${lines.join(' ')} This applies from the next game you load.`
      : 'None of those files is a BIOS, boot or chip file these systems take.',
      lines.length ? 'ok' : 'error');
  renderBios();
}

$('bios-folder').addEventListener('change', ev => {
  const list = ev.target.files;
  if (list?.length) importBiosFolder([...list]).finally(() => { ev.target.value = ''; });
});

// Folders and files dropped on the BIOS section go the same way.
const biosBox = $('bios');
biosBox.addEventListener('dragover', ev => {
  ev.preventDefault();
  biosBox.classList.add('dragging');
});
biosBox.addEventListener('dragleave', ev => {
  if (!biosBox.contains(ev.relatedTarget)) biosBox.classList.remove('dragging');
});
biosBox.addEventListener('drop', async ev => {
  ev.preventDefault();
  biosBox.classList.remove('dragging');
  // Entries and files must be taken during the event.
  const dirs = [...(ev.dataTransfer.items || [])].map(it => it.webkitGetAsEntry?.())
      .filter(e => e?.isDirectory);
  const names = new Set(dirs.map(d => d.name));
  // a folder is listed here too
  const files = [...ev.dataTransfer.files].filter(f => !names.has(f.name));
  if (!dirs.length && !files.length) return;
  biosBox.open = true;
  try {
    for (const dir of dirs) {
      status(`Reading ${dir.name}…`);
      files.push(...(await listEntry(dir, '', name => !name.startsWith('.'))).map(it => it.file));
    }
    await importBiosFolder(files);
  } catch (err) { fail(err); }
});

// ------------------------------------------------------------ UI state
// Shows on the page what can be done now: which buttons work, and the badges
// and labels.
function updateUi() {
  const on = !!session;
  for (const id of ['pause', 'reset', 'power', 'close-game', 'state-save', 'state-load',
      'state-export', 'state-import', 'quick-save', 'quick-load'])
    $(id).disabled = !on;
  $('state-import-label').classList.toggle('disabled', !on);
  const hasSave = on && session.core.saveRamSize() > 0;
  $('save-export').disabled = !hasSave;
  $('save-import').disabled = !hasSave;
  $('save-import-label').classList.toggle('disabled', !hasSave);
  $('state-undo').disabled = !session?.undo;
  $('pause').textContent = paused ? 'Resume' : 'Pause';
  $('fast').disabled = !on;
  $('fast').setAttribute('aria-pressed', String(on && fast));
  $('fast').classList.toggle('active', on && fast);
  $('touch-fast').setAttribute('aria-pressed', String(on && fast));
  applyTouch();
  $('paused-badge').hidden = !(on && paused);
  $('placeholder').hidden = on;
  $('gw-note').textContent = session?.gw?.note ?? '';
  $('game-title').textContent = on ? `${consoleName()} — ${session.name}` : '';
  $('now-playing').textContent = on ? splitName(session.name).title : '';
  $('played').textContent = playedText(session?.record?.seconds ?? 0);
  $('screen').setAttribute('aria-label',
      on ? `Game screen: ${session.core.info.system_name}, ` +
        `${session.name}${paused ? ', paused' : ''}`
      : 'Game screen: no game loaded');
  renderSaveInfo();
  renderOwn();
  showClip();
}

// Fills every setting's control with its stored value, and stores and applies
// what the user changes. A stored value no longer offered falls back to the
// default.
function initSettingsUi() {
  splitOldLook();
  for (const group of Object.keys(PRESETS))
    $(`${group}-preset`).onchange = ev => choosePreset(group, ev.target.value);
  for (const [id, key] of [['filter', 'filter'], ['handheld-filter', 'handheldFilter']]) {
    const menu = $(id);
    for (const [k, v] of Object.entries(FILTERS)) menu.add(new Option(v, k));
    menu.value = video.filtersAvailable ? settings[key] : 'sharp';
    menu.disabled = !video.filtersAvailable;
    menu.onchange = () => {
      settings[key] = menu.value;
      persist();
      applyScreen();
    };
  }
  if (!video.filtersAvailable) {
    video.filter = 'sharp';
    $('tv-cable').disabled = $('ghosting').disabled = true;
    $('video-note').textContent = 'This browser has no WebGL2, so filters are unavailable.';
  }

  const integer = $('integer-scale');
  integer.checked = settings.integerScale;
  integer.onchange = () => {
    settings.integerScale = integer.checked;
    persist();
    applyScreen();
  };
  const trim = $('trim-edges');
  trim.checked = settings.trimEdges;
  trim.onchange = () => { settings.trimEdges = trim.checked; persist(); applyScreen(); };

  $('n64-wide').onchange = ev => {
    if (session?.system.id !== 'n64') return;
    if (ev.target.checked) settings.n64Wide[session.gameKey] = true;
    else delete settings.n64Wide[session.gameKey];
    persist();
    applyScreen();
  };
  $('brightness').oninput = ev => {
    settings.brightness = +ev.target.value;
    persist();
    applyScreen();
  };

  const edges = $('nes-edges');
  edges.checked = settings.nesEdges;
  edges.onchange = () => { settings.nesEdges = edges.checked; persist(); applyCrop(); };

  const ahead = $('run-ahead');
  ahead.value = String(settings.runAhead);
  if (ahead.selectedIndex < 0) ahead.value = String(settings.runAhead = 0);
  ahead.onchange = () => {
    settings.runAhead = +ahead.value; persist();
    const sooner = settings.runAhead === 1 ? 'one picture' : 'two pictures';
    status(settings.runAhead ? `Controls answer ${sooner} sooner.`
      : 'Controls answer as on the console.', 'ok');
  };

  const cable = $('tv-cable');
  for (const [k, v] of Object.entries(CABLES)) cable.add(new Option(v, k));
  if (!Object.hasOwn(CABLES, settings.tvCable)) settings.tvCable = 'off';
  cable.value = settings.tvCable;
  cable.onchange = () => { settings.tvCable = cable.value; persist(); applyScreen(); };
  const ghosting = $('ghosting');
  ghosting.checked = settings.ghosting;
  ghosting.onchange = () => { settings.ghosting = ghosting.checked; persist(); applyScreen(); };

  $('lcd-colors').onchange = ev => {
    if (!session?.lcd) return;
    settings.lcdColors[session.system.id] = ev.target.checked;
    persist();
    applyScreen();
  };
  applyScreen();

  const af = $('audio-filter');
  for (const [k, v] of Object.entries(AUDIO_FILTERS)) af.add(new Option(v.label, k));
  af.value = settings.audioFilter;
  audio.setFilter(settings.audioFilter);
  af.onchange = () => { settings.audioFilter = af.value; audio.setFilter(af.value); persist(); };

  const vol = $('volume');
  vol.value = Math.round(settings.volume * 100);
  audio.setVolume(settings.volume);
  vol.oninput = () => {
    settings.volume = vol.value / 100;
    audio.setVolume(settings.volume);
    persist();
  };

  const mute = $('mute');
  mute.checked = settings.muted;
  applyMute();
  mute.onchange = () => { settings.muted = mute.checked; applyMute(); persist(); };
  const oc = $('overclock');
  oc.value = String(settings.overclock);
  if (oc.selectedIndex < 0) oc.value = '100';
  oc.onchange = () => {
    settings.overclock = +oc.value; persist();
    session?.core.setOverclock(settings.overclock);
    session?.link?.core.setOverclock(settings.overclock);
    status(settings.overclock > 100 ? `CPU overclock set to ${settings.overclock}%.`
      : 'CPU overclock off.', 'ok');
  };

  const ff = $('fast-speed');
  const showFast = () => {
    ff.value = String(settings.fastSpeed);
    $('fast-speed-value').textContent = `×${settings.fastSpeed}`;
  };
  showFast();
  ff.oninput = () => {
    settings.fastSpeed = +ff.value; persist();
    showFast();
    applyHotkeys();
    if (fast) resetMeter();
  };

  const ffMute = $('fast-mute');
  ffMute.checked = settings.fastMute;
  ffMute.onchange = () => { settings.fastMute = ffMute.checked; applyMute(); persist(); };

  // Said after a choice of console, if a game it matters for is running.
  const RESTART_NOTE = ' Press Power cycle to restart this game on it; save in the game first.';
  const gbm = $('gb-model');              // filled by applyFeatures
  gbm.onchange = () => {
    settings.gbModel = +gbm.value; persist();
    const model = settings.gbModel ? `a ${GB_MODELS[settings.gbModel]}`
      : 'the console each was made for';
    status(`Game Boy games will run on ${model}.${session?.system.id === 'gb' ? RESTART_NOTE : ''}`,
      'ok');
  };

  const nesr = $('nes-region');
  nesr.append(...NES_REGIONS.map((name, i) => new Option(name, i)));
  nesr.value = String(settings.nesRegion);
  if (nesr.selectedIndex < 0) nesr.value = '0';
  nesr.onchange = () => {
    settings.nesRegion = +nesr.value; persist();
    const region = ['the console each was made for', 'the American and Japanese console',
      'the European console'][settings.nesRegion];
    status(`NES games will run on ${region}.${session?.system.id === 'nes' ? RESTART_NOTE : ''}`,
      'ok');
  };

  const view = $('vb-view'), color = $('vb-color');
  view.append(...VB_VIEWS.map((name, i) => new Option(name, i)));
  color.append(...Object.entries(VB_COLORS).map(([rgb, name]) => new Option(name, rgb)));
  view.value = String(settings.vbView);
  if (view.selectedIndex < 0) view.value = '0';
  color.value = settings.vbColor;
  if (color.selectedIndex < 0) color.value = DEFAULTS.vbColor;
  const showView = () => {
    settings.vbView = +view.value;
    settings.vbColor = color.value;
    color.disabled = VB_VIEWS[settings.vbView].includes('glasses');   // those need red and cyan
  };
  showView();
  view.onchange = color.onchange = () => {
    showView();
    persist();
    if (session?.system.id !== 'vb') return;
    session.core.setView(settings.vbView, parseInt(settings.vbColor, 16));
    video.draw(session.core.video());
  };

  const unit = $('gw-view');
  unit.append(...GW_VIEWS.map((name, i) => new Option(name, i)));
  unit.value = String(settings.gwView);
  if (unit.selectedIndex < 0) unit.value = '0';
  unit.onchange = () => {
    settings.gwView = +unit.value;
    persist();
    redrawGw().catch(fail);
  };

  $('device2').onchange = () => {
    const systemId = mappingSystem(), choice = $('device2').value;
    if (systemId === 'nes') settings.nesDevice = choice;
    if (systemId === 'snes') settings.snesDevice = choice;
    persist();
    applyAccessory();
    renderControls();
  };
  const resume = $('resume');
  resume.checked = settings.resume;
  resume.onchange = () => { settings.resume = resume.checked; persist(); };

  $('clip-disk-box').hidden = !canStream;
  $('clip-disk').checked = settings.clipToDisk;
  $('clip-disk').onchange = () => { settings.clipToDisk = $('clip-disk').checked; persist(); };
  $('shot').onclick = $('more-shot').onclick = takeScreenshot;
  $('clip').onclick = $('more-clip').onclick = toggleClip;

  const da = $('disk-auto');
  da.checked = settings.diskAuto;
  da.onchange = () => {
    settings.diskAuto = da.checked;
    persist();
    session?.core.setDiskAuto(da.checked);
  };
  const tm = $('tilt-mouse');
  tm.checked = settings.tiltMouse;
  tm.onchange = () => { settings.tiltMouse = tm.checked; persist(); };
  const rm = $('rumble');
  rm.checked = settings.rumble;
  rm.onchange = () => { settings.rumble = rm.checked; persist(); if (!rm.checked) stopRumble(); };
  const light = $('light');
  light.value = String(settings.light);
  light.oninput = () => {
    settings.light = +light.value;
    if (session?.extras.light) session.core.setLight(settings.light);
  };
  light.onchange = persist;

  const turbo = $('scope-turbo');
  turbo.checked = settings.scopeTurbo;
  turbo.onchange = () => { settings.scopeTurbo = turbo.checked; persist(); };

  $('map-system').onchange = renderControls;
  $('device').onchange = renderControls;
  $('mapping-reset').onclick = () => input.resetMapping($('device').value, mappingSystem());
  $('mapping-all').onclick = () => mapAll($('mapping'), $('mapping-all'), $('device').value);
  $('mapping2-reset').onclick = () => {
    const k = pad2Key();
    if (k) input.resetMapping(k, mappingSystem());
  };
  $('mapping2-all').onclick = () => mapAll($('mapping2'), $('mapping2-all'), pad2Key());
  $('capture-stop').onclick = () => input.cancelCapture();

  $('file').accept = SYSTEMS.flatMap(s => s.extensions.map(e => '.' + e)).concat('.zip').join(',');
}

// ------------------------------------------------------------ events
$('file').onchange = ev => {
  const f = ev.target.files[0];
  ev.target.value = '';
  if (f) openFile(f);
};
$('test-system').onclick = async () => {
  try {
    await startGame({ name: 'Test system', bytes: new Uint8Array(0), system: systemById('test') });
  }
  catch (err) { fail(err); }
};
$('pause').onclick = () => setPaused(!paused);

// Shows the start screen again, once a game has closed.
function gameClosed() {
  paused = false;
  autoPaused = false;
  resetMeter();
  updateUi();
  refreshSlots();
  renderControls();
}
$('close-game').onclick = async () => {
  if (!session) return;
  const name = session.name;
  if (!await closeGame()) return;
  gameClosed();
  status(`Closed ${name}.`, 'ok');
};

// The settings panel opens and closes; closed, the game has the window.
function applyPanel() {
  const open = !tvView && (touchView ? touchPanel : settings.panelOpen);
  $('panel').hidden = !open;
  $('panel-toggle').setAttribute('aria-expanded', String(open));
  if (open) $('toast').hidden = true;
  requestAnimationFrame(() => video.redraw());
}
$('panel-toggle').onclick = () => {
  if (touchView) touchPanel = !touchPanel;
  else {
    settings.panelOpen = !settings.panelOpen;
    persist();
  }
  applyPanel();
};
applyPanel();
// Only shown in the touch view, where the settings cover the game.
$('panel-close').onclick = () => { touchPanel = false; applyPanel(); };

// The panel's tabs: one shows the parts of the panel that name it.
function showTab(name) {
  const buttons = [...$('panel-tabs').children];
  if (!buttons.some(b => b.dataset.show === name)) name = 'game';
  for (const b of buttons) b.setAttribute('aria-pressed', String(b.dataset.show === name));
  for (const part of $('panel').querySelectorAll('details'))
    part.classList.toggle('other-tab', part.dataset.tab !== name);
  $('panel').scrollTop = 0;
}
for (const b of $('panel-tabs').children) b.onclick = () => {
  settings.panelTab = b.dataset.show;
  persist();
  showTab(settings.panelTab);
};
showTab(settings.panelTab);

// The More menu closes after a choice, a click elsewhere or Escape.
function showMore(on) {
  $('more').hidden = !on;
  $('more-toggle').setAttribute('aria-expanded', String(on));
}
$('more-toggle').onclick = () => showMore($('more').hidden);
$('more').addEventListener('click', () => showMore(false));
window.addEventListener('pointerdown', ev => {
  if (!$('more-box').contains(ev.target)) showMore(false);
});
window.addEventListener('keydown', ev => {
  if (ev.key !== 'Escape' || $('more').hidden) return;
  showMore(false);
  $('more-toggle').focus();
});

// ------------------------------------------------------------ backup
const NOTE_KEY = 'multi-emu-note';     // a message to show after a restart
const counted = (n, one, many = one + 's') => `${n} ${n === 1 ? one : many}`;
const biosCount = data => data.bios.reduce((n, [, r]) => n + biosList(r).length, 0);
// What a backup holds, for the messages.
const contents = d => [
  counted(d.saves.length, 'game save'), counted(d.states.length, 'save state'),
  `cheats for ${counted(d.cheats.length, 'game')}`, counted(biosCount(d), 'BIOS file'),
].join(', ');

// Export everything.
$('backup-export').onclick = async ev => {
  const button = ev.currentTarget;
  button.disabled = true;
  try {
    if (!await flushSave(false))
      throw new Error(`Nothing was exported: the save for ${session.name} could not be stored ` +
        `first. Use Export save for it.`);
    status('Making the backup…');
    await Promise.all([keepPlace(), storeRecord()]);
    const data = await everything.read();
    data.cheats = data.cheats.filter(([, list]) => list.length);
    const zip = await writeBackup(data, shared());
    const d = new Date(), two = n => String(n).padStart(2, '0');
    const day = `${d.getFullYear()}-${two(d.getMonth() + 1)}-${two(d.getDate())}`;
    download(zip, `cartcade-backup-${day}.zip`);
    status(`Backup made (${(zip.size / 1048576).toFixed(1)} MB): ${contents(data)}, and your ` +
      `settings.`, 'ok');
  } catch (err) { fail(err); }
  button.disabled = false;
};

// Import a backup: says what it replaces and what here is newer, asks, writes
// it all and restarts the player.
$('backup-import').onchange = async ev => {
  const file = ev.target.files[0];
  ev.target.value = '';
  if (!file || loading) return;
  loading = true;                       // no game starts meanwhile
  try {
    if (file.size > 1 << 30) throw new Error('That file is too large to be a backup.');
    status('Reading the backup…');
    const data = await readBackup(new Uint8Array(await file.arrayBuffer()));
    await flushSave(false);             // so the running game's save is compared too
    const here = await everything.read();
    const replaced = [], newer = [];
    for (const [store, label, date] of [['saves', 'game save', 'updated'],
        ['states', 'save state', 'created'],
          ['cheats', 'cheat list'], ['bios', 'system\'s BIOS files'],
          ['games', 'game\'s time played and own settings']]) {
      const mine = new Map(here[store]);
      const same = data[store].filter(([k]) => mine.has(k));
      if (same.length)
        replaced.push(counted(same.length, label,
          { bios: 'systems\' BIOS files', games: 'games\' time played and own settings' }[store]));
      const later = date ? same.filter(([k, r]) => mine.get(k)[date] > r[date]).length : 0;
      if (later) newer.push(counted(later, label));
    }
    const when = data.created ? ` made ${new Date(data.created).toLocaleString()}` : '';
    if (!confirm(`Import this backup${when}?\n\nIt holds ` +
        `${contents(data)}${data.settings ? ', and settings' : ''}.\n\n` +
          (replaced.length ? `It replaces what is here now: ` +
            `${replaced.join(', ')}${data.settings ? ', and your settings' : ''}. This can't be ` +
            `undone.\n\n`
              : data.settings ? 'It replaces your settings.\n\n' : '') +
          (newer.length ? `Warning: ${newer.join(' and ')} here ` +
            `${newer.length === 1 && newer[0].startsWith('1 ') ? 'is' : 'are'} newer than the ` +
            `backup's.\n\n` : '') +
          `Other games keep theirs. The player then ` +
            `restarts${session ? `, closing ${session.name}` : ''}.`)) {
      status('Import canceled. Nothing was changed.');
      return;
    }
    if (!await closeGame()) { status('Import canceled. Nothing was changed.'); return; }
    updateUi();
    // Where a game was left goes with the save it had then.
    const places = new Set(data.states.map(([key]) => key));
    await everything.remove({ ...nothing(), states: data.saves
      .map(([key]) => [`${key}:slot${LAST}`]).filter(([key]) => !places.has(key)) });
    await everything.write(data);
    if (data.settings) {
      const known = Object.fromEntries(Object.entries(data.settings)
        .filter(([k]) => Object.hasOwn(DEFAULTS, k)));
      // An older backup's one filter was for the handhelds too.
      if (known.filter) known.handheldFilter ??= known.filter;
      saveSettings({ ...settings, ...known });
    }
    try {
      sessionStorage.setItem(NOTE_KEY,
        `Backup imported: ${contents(data)}${data.settings ? ', and settings' : ''}.`);
    } catch { /* only the message is lost */ }
    location.reload();
  } catch (err) { fail(err); }
  finally { loading = false; }
};

// Reset everything.
$('factory-reset').onclick = async () => {
  if (!confirm('Delete everything this player keeps in this browser?\n\n' +
               'Game saves, save states, cheats, time played, favorites, BIOS files, controller ' +
               'mappings, shortcuts and video and audio settings are all deleted, and the ' +
               'player starts over as new. ' +
               'This can\'t be undone.')) return;
  session = null;            // closes the game without storing its save
  try { await eraseAll(); }
  catch (err) { fail(err); return; }
  location.reload();
};
$('fast').onclick = () => setFast(!fast);
$('reset').onclick = () => { if (session) { session.core.reset(false); status('Reset.'); } };
$('power').onclick = () => {
  if (!session) return;
  flushSave(false);
  session.core.setModel(gbModel());     // a newly chosen console takes over here
  session.setRegion();
  session.core.reset(true);
  chooseScreen();
  applyScreen();
  if (session.cheats?.search && session.system.id === 'gb') {
    session.cheats.search = null;              // its memory may differ now
    renderSearch();
  }
  audio.clear();
  status('Power cycled.');
};

$('slot').onchange = ev => { settings.slot = +ev.target.value; persist(); refreshSlots(); };
$('state-save').onclick = $('quick-save').onclick = saveState;
$('state-load').onclick = $('quick-load').onclick = loadState;
$('state-undo').onclick = undoLoad;
$('state-delete').onclick = deleteState;
$('state-export').onclick = () => {
  if (!statesAllowed()) return;
  try {
    download(tagState(session.core.saveState(), session.hash, session.clockAt),
      `${baseName()}.${session.core.info.system_id}.mstate`);
  }
  catch (err) { fail(err); }
};
$('state-import').onchange = async ev => {
  const f = ev.target.files[0];
  ev.target.value = '';
  if (!f || !statesAllowed()) return;
  try { loadStateBytes(new Uint8Array(await f.arrayBuffer()), f.name); }
  catch (err) { fail(err); }
};

$('save-export').onclick = exportSave;
$('save-warning-export').onclick = () => {
  if (session?.saveFailed) exportSave();
  for (const cart of session?.carts ?? []) if (cart?.saveFailed) exportCartSave(cart);
};
$('save-import').onchange = async ev => {
  const f = ev.target.files[0];
  ev.target.value = '';
  if (!f || !session) return;
  try {
    const given = new Uint8Array(await f.arrayBuffer()), { core } = session;
    const fit = core.hasPaks() ? fitN64Save(given, f.name, core)
      : fitSave(given, core.saveRamSize());
    session.clockAt = startWithSave(core, fit.bytes, given.length, f.lastModified);
    session.saveUnread = false;             // the user chose this one instead
    syncClock();
    audio.clear();
    await flushSave(true);
    status(`Save imported; the game was restarted so it reads it. ${fit.note}`, 'ok');
  } catch (err) { fail(err); }
};

// ------------------------------------------------------------ shortcuts
// Player actions, each with a keyboard key or combination and, if the user
// sets one, a controller button or combination; changeable in Controls. The
// big menu starts with both sticks pressed in, which no game's buttons use.
// settings.hotkeys[id] = { keys: [codes], pad: [button numbers] | null };
// a missing entry means the defaults.
const ACTIONS = [
  { id: 'save', label: 'Save state', key: 'F5', run: () => saveState() },
  { id: 'load', label: 'Load state', key: 'F8', run: () => loadState() },
  { id: 'pause', label: 'Pause or resume', key: 'F3', run: () => setPaused(!paused) },
  { id: 'fast', label: 'Fast forward', key: 'F4', run: () => setFast(!fast) },
  { id: 'link', label: 'Control the other linked game', key: 'F9', feature: 'link',
    run: () => swapLinked() },
  { id: 'shot', label: 'Screenshot', key: 'F6', feature: 'capture', run: () => takeScreenshot() },
  { id: 'clip', label: 'Record or stop a clip', key: 'F7', feature: 'capture',
    run: () => toggleClip() },
  { id: 'menu', label: 'Big menu', key: 'F2', pad: [10, 11], run: () => toggleMenu() },
];
function shortcutFor(a) {
  const v = settings.hotkeys[a.id];
  if (typeof v === 'string') return { keys: [v], pad: null };   // older settings: one key
  const keys = Array.isArray(v?.keys) && v.keys.length
    ? v.keys.filter(k => typeof k === 'string') : [a.key];
  if (!v) return { keys, pad: a.pad ?? null };
  const pad = Array.isArray(v?.pad) && v.pad.length ? v.pad.filter(Number.isInteger) : null;
  return { keys, pad };
}
// Shortcuts as the user reads them.
const keysName = keys => keys.map(k => describeBinding('key:' + k)).join(' + ');
const shortcutName = id => keysName(shortcutFor(ACTIONS.find(a => a.id === id)).keys);
const padName = pad => (pad ? pad.map(describePadButton).join(' + ') : '—');

// Hands the shortcuts to input.js, and names them wherever the page does.
function applyHotkeys() {
  // With the big menu open, only its own shortcut works.
  input.shortcuts = ACTIONS.filter(a => enabled(a.feature)).map(a => ({ ...shortcutFor(a),
    run: () => { if (!menu.view || a.id === 'menu') a.run(); } }));
  const name = shortcutName;
  $('pause').title = `Pause or resume (${name('pause')})`;
  $('fast').title = `Run at ${settings.fastSpeed}× speed until pressed again (${name('fast')})`;
  $('state-save').title = name('save');
  $('state-load').title = name('load');
  $('quick-save').title = `Save state to the chosen slot (${name('save')})`;
  $('quick-load').title = `Load state from the chosen slot (${name('load')})`;
  $('state-hint').textContent = `${name('save')} saves, ${name('load')} loads the selected slot.`;
  renderHotkeys();
}

const combo = text => Object.assign(document.createElement('span'),
  { className: 'combo', textContent: text });

// The table of actions, with each one's keyboard and controller shortcut.
function renderHotkeys() {
  const table = $('hotkey-table');
  table.replaceChildren();
  const head = table.insertRow();
  for (const t of ['', 'Keyboard', 'Controller']) {
    const th = document.createElement('th');
    th.textContent = t;
    head.append(th);
  }
  for (const a of ACTIONS.filter(a => enabled(a.feature))) {
    const sc = shortcutFor(a);
    const tr = table.insertRow();
    tr.insertCell().textContent = a.label;
    const keyCell = tr.insertCell();
    keyCell.className = 'binds';
    const setKey = document.createElement('button');
    setKey.textContent = 'Set';
    setKey.setAttribute('aria-label', `Set the keyboard shortcut for ${a.label}`);
    setKey.onclick = () => captureShortcut(a, tr, 'key');
    keyCell.append(combo(keysName(sc.keys)), ' ', setKey);
    const padCell = tr.insertCell();
    padCell.className = 'binds';
    const setPad = document.createElement('button');
    setPad.textContent = 'Set';
    setPad.setAttribute('aria-label', `Set the controller shortcut for ${a.label}`);
    setPad.onclick = () => captureShortcut(a, tr, 'pad');
    padCell.append(combo(padName(sc.pad)), ' ', setPad);
    if (sc.pad) {
      const clear = document.createElement('button');
      clear.textContent = '×';
      clear.title = 'Remove the controller shortcut';
      clear.setAttribute('aria-label', `Remove the controller shortcut for ${a.label}`);
      clear.onclick = () => {
        settings.hotkeys[a.id] = { keys: sc.keys, pad: null };
        persist();
        applyHotkeys();
      };
      padCell.append(' ', clear);
    }
  }
}

// Records a key or controller combination for an action. One already used
// by another action moves to it from this one (the two swap), so no two
// actions share a combination.
async function captureShortcut(action, row, kind) {
  row.classList.add('capturing');
  const note = $('capture-note');
  note.hidden = false;
  $('capture-stop').hidden = false;
  note.textContent = kind === 'key'
    ? `Press the key, or hold the keys together, for ${action.label}, then let go. Esc or Stop ` +
      `cancels.`
    : `On a controller, press the button, or hold the buttons together, for ${action.label}, ` +
      `then let go. Esc or Stop cancels.`;
  const combo = await input.captureCombo(kind);
  note.hidden = true;
  $('capture-stop').hidden = true;
  row.classList.remove('capturing');
  if (!combo) return;
  const field = kind === 'key' ? 'keys' : 'pad';
  const mine = shortcutFor(action);
  const other = ACTIONS.find(a => a !== action && Input.sameCombo(shortcutFor(a)[field], combo));
  if (other) {
    const theirs = shortcutFor(other);
    theirs[field] = mine[field];
    settings.hotkeys[other.id] = theirs;
  }
  mine[field] = combo;
  settings.hotkeys[action.id] = mine;
  persist();
  applyHotkeys();
}
$('hotkeys-reset').onclick = () => { settings.hotkeys = {}; persist(); applyHotkeys(); };
applyHotkeys();

// ------------------------------------------------------------ touch
// On a phone or tablet: buttons on the screen while a game runs, with the bar
// and the panel out of the way. Left to itself this starts with a touch and
// ends when a key or a controller is used.
const touchPad = new TouchPad($('touch-pad'), input);
let touched = window.matchMedia('(hover: none) and (pointer: coarse)').matches;

// Shows what the touch view needs now, after a game or the choice changed.
function applyTouch() {
  const choice = settings.touchButtons, on = choice === 'on' || (choice !== 'off' && touched);
  const buttons = on && !!session;
  if (buttons) {
    const { system_id: id, buttons: mask } = session.core.info;
    touchPad.build(id, BUTTONS.filter((_, bit) => mask >> bit & 1));
  } else touchPad.release();
  $('touch').hidden = !buttons;
  document.body.classList.toggle('touch', on);
  document.body.classList.toggle('playing', buttons);
  if (on === touchView) return;
  touchView = on;
  touchPanel = false;
  applyPanel();
}
window.addEventListener('pointerdown', ev => {
  if (ev.pointerType !== 'touch' || touched) return;
  touched = true;
  applyTouch();
}, { capture: true });
input.onDevice = () => {
  if (!touched) return;
  touched = false;
  applyTouch();
};
$('touch-menu').onclick = () => openMenu('menu');
$('touch-fast').onclick = () => setFast(!fast);
$('touch-buttons').value = settings.touchButtons;
$('touch-buttons').onchange = ev => {
  settings.touchButtons = ev.target.value;
  persist();
  applyTouch();
};

// ------------------------------------------------- starting the sound
// Sound may only start after a user gesture.
const startAudio = () => {
  if (audio.running || (audio.ctx && paused)) return;
  audio.start().then(() => { soundFailed = false; $('audio-note').textContent = ''; showSound(); })
    .catch(err => {
      soundFailed = true;
      $('audio-note').textContent = 'Sound is unavailable: ' + err.message;
      showSound();
    });
};

// ------------------------------------------------- accessories
// Puts the chosen accessory in the console's ports, or the one that suits the
// game (accessories.js).
function applyAccessory() {
  const id = session?.core.info.system_id, all = ACCESSORIES[id];
  if (!all) { pointer.use(''); return; }
  const { core } = session;
  session.device = accessoryFor(id, settings[`${id}Device`], core.wantedDevice(),
    input.pads().length, enabled);
  const { ports, mouse } = all[session.device];
  ports.forEach((kind, port) => core.setDevice(port, kind));
  pointer.use(mouse ?? '');
}
const screenEl = $('screen');

// ------------------------------------------------- cartridge extras
// one for each controller
const rumble = [0, 1, 2, 3].map(() => new Rumble()), camera = new CameraFeed();
const stopRumble = () => {
  const pads = input.pads();
  rumble.forEach((r, port) => r.stop(pads[port]));
};
const shaking = [0, 0, 0, 0];           // each motor's strongest in the frames just run
const mouseTilt = { x: 0, y: 0, angle: 0, seen: 0 };
screenEl.addEventListener('pointermove', ev => {
  const r = screenEl.getBoundingClientRect(), half = Math.min(r.width, r.height) / 2;
  mouseTilt.x = Math.max(-1, Math.min(1, (ev.clientX - r.left - r.width / 2) / half));
  mouseTilt.y = Math.max(-1, Math.min(1, (ev.clientY - r.top - r.height / 2) / half));
});
screenEl.addEventListener('pointerleave', () => { mouseTilt.x = mouseTilt.y = 0; });

// Shows the panel's controls for what this cartridge or console has.
function setUpExtras() {
  const x = session.extras = session.core.extras(), paks = session.core.hasPaks();
  const sides = session.core.diskSides(), special = Object.values(x).some(Boolean);
  const cable = session.core.hasLink() && enabled('link');
  $('extras').hidden = !paks && !sides && !cable && !special;
  $('extras').querySelector('summary').textContent = paks ? 'Controller Paks and rumble'
    : sides ? 'Disk' : !cable ? 'Cartridge extras'
    : (special ? 'Cartridge extras, link cable' : 'Link cable') +
      (session.core.info.system_id === 'gb' && enabled('printer') ? ' and printer' : '');
  $('extras-link').hidden = !cable;
  showLink();
  $('extras-disk').hidden = !sides;
  $('disk-side').replaceChildren(new Option('No disk', -1),
    ...Array.from({ length: sides }, (_, i) => new Option(diskSideName(i, sides), i)));
  showDiskSide();
  $('extras-pak').hidden = !paks;
  $('extras-tilt').hidden = !x.tilt && !x.gyro;
  $('extras-rumble').hidden = !x.rumble;
  $('extras-light').hidden = !x.light;
  $('extras-camera').hidden = !x.camera;
  $('tilt-note').textContent = x.gyro
    ? 'This cartridge feels being turned like a steering wheel. Turn it with J and L or a ' +
      'controller\'s right stick.'
    : 'This cartridge feels how it is held. Tilt it with I, J, K and L or a controller\'s right ' +
      'stick.';
  if (x.light) session.core.setLight(settings.light);
  if (!x.camera) camera.stop();
  mouseTilt.seen = mouseTilt.x;
  showCamera();
}

// Two sides to a disk, as the labels have them.
function diskSideName(side, sides) {
  return (sides > 2 ? `Disk ${(side >> 1) + 1}, side ` : 'Side ') + 'AB'[side & 1];
}
// The core changes sides by itself too, so the choice follows it.
function showDiskSide() {
  if (!session?.core.diskSides()) return;
  const now = String(session.core.diskSide());
  if ($('disk-side').value !== now) $('disk-side').value = now;
}
setInterval(showDiskSide, 500);
$('disk-side').onchange = ev => {
  if (!session) return;
  session.core.setDisk(+ev.target.value);
  status(+ev.target.value < 0 ? 'The disk is out.'
    : `${ev.target.selectedOptions[0].text} goes into the drive.`, 'ok');
};

// What is in the Nintendo 64's controllers: one Pak each, the user's choice
// for this game. A Controller Pak (which some games save to) goes only in
// the first. Left to itself, that one gets a Rumble Pak where the cartridge
// saves by itself, else the Controller Pak; the others a Rumble Pak. They
// are plugged in while the browser shows a controller for them.
const PAK_BYTES = 0x8000;
const KEPT_NOTE = 'It uses the save kept in this browser, and the Nintendo 64 game can change it.';
const PAKS = { pak: ['Controller Pak', 2], rumble: ['Rumble Pak', 3],
  transfer: ['Transfer Pak', 4] };
const pakKey = port => session.gameKey + (port ? `#${port + 1}` : '');
// One row for each controller: which Pak, and the Transfer Pak's game.
const pakRows = [0, 1, 2, 3].map(port => {
  const make = (tag, props, ...inside) => {
    const el = Object.assign(document.createElement(tag), props);
    el.append(...inside);
    return el;
  };
  const id = port ? `n64-pak-${port + 1}` : 'n64-pak';
  const select = make('select', { id }, new Option('Automatic', 'auto'),
    ...Object.entries(PAKS).filter(([k]) => k !== 'pak' || !port)
      .map(([k, [name]]) => new Option(name, k)));
  const pick = make('button', { textContent: 'From the library…' });
  const file = make('input', { type: 'file', accept: '.gb,.gbc,.cgb,.zip', hidden: true });
  const out = make('button', { textContent: 'Take out' });
  const note = make('p', { className: 'hint' });
  const slot = make('div', { className: 'gb-slot', hidden: true }, note,
    make('div', { className: 'row buttons' }, pick,
      make('label', { className: 'button' }, 'Open a file…', file), out));
  const box = make('div', { className: 'pak-row' },
      make('div', { className: 'row' },
        make('label', { htmlFor: id, textContent: `Controller ${port + 1}` }), select),
      slot);
  $('pak-rows').append(box);
  select.onchange = () => choosePak(port, select.value).catch(fail);
  pick.onclick = () => pickGbGame(port);
  file.onchange = () => {
    const f = file.files[0];
    file.value = '';
    if (f) chooseGbGame(port, f, null);
  };
  out.onclick = async () => {
    const s = session;
    if (!s || !await removeCart(port)) return;
    delete settings.n64GbGames[pakKey(port)];
    persist();
    applyPaks();
    status(`Controller ${port + 1}'s Transfer Pak is empty.`, 'ok');
  };
  return { box, select, slot, note, out };
});

// The Pak in a controller: the user's choice, or the automatic one.
function pakOf(port) {
  const choice = settings.n64Paks[pakKey(port)];
  if (choice in PAKS && (choice !== 'pak' || !port) &&
    (choice !== 'transfer' || enabled('transfer'))) return choice;
  return port || session.core.saveRamSize() > PAK_BYTES ? 'rumble' : 'pak';
}
// Puts the Paks in the core, and shows them in the rows.
function applyPaks() {
  if (!session) return;
  const { core } = session, pads = input.pads();
  if (core.hasPaks()) pakRows.forEach((row, port) => {
    const here = !port || !!pads[port], pak = pakOf(port),
        cart = session.carts[port], wanted = settings.n64GbGames[pakKey(port)];
    core.setAccessory(port, here ? PAKS[pak][1] : 0);
    row.box.hidden = !here;
    const transfer = [...row.select.options].find(o => o.value === 'transfer');
    if (!enabled('transfer')) transfer?.remove();
    else if (!transfer) row.select.add(new Option(PAKS.transfer[0], 'transfer'));
    row.select.value = settings.n64Paks[pakKey(port)] ?? 'auto';
    if (row.select.selectedIndex < 0) row.select.value = 'auto';
    row.select.options[0].textContent =
      `Automatic (${port || core.saveRamSize() > PAK_BYTES ? 'Rumble' : 'Controller'} Pak)`;
    row.slot.hidden = pak !== 'transfer';
    row.out.hidden = !cart && !wanted;
    row.note.textContent = cart ? `${cart.name}. ${cart.size ? KEPT_NOTE : 'It has no save.'}`
      : wanted ? `${wanted.name} couldn't be read this time. Choose it again.`
      : 'Choose the Game Boy game to put in it.';
  });
  setUpExtras();
}
// The user picked a Pak. A game in a Transfer Pak is taken out first.
async function choosePak(port, v) {
  const s = session;
  if (!s) return;
  if (v !== 'transfer' && s.carts[port] && !await removeCart(port)) { applyPaks(); return; }
  if (s !== session) return;
  if (v === 'auto') delete settings.n64Paks[pakKey(port)]; else settings.n64Paks[pakKey(port)] = v;
  persist();
  if (pakOf(port) !== 'rumble') rumble[port].stop(input.pads()[port]);
  if (v === 'transfer') await restoreCart(port);
  if (s !== session) return;
  applyPaks();
  status(`${PAKS[pakOf(port)][0]} in ${port ? `controller ${port + 1}` : 'the controller'}.`, 'ok');
}

// ---- Game Boy cartridges in the Transfer Paks ----
// session.carts[port]: the game in it, with the save this browser keeps for
// it. That save is the same record the Game Boy player uses, so what a
// Nintendo 64 game writes is there when the Game Boy game is next opened.
// settings.n64GbGames remembers where the game was, to read it again.

// Puts a game file in. Throws, leaving the pak empty, if anything is wrong:
// above all if its save can't be read or doesn't fit, as it would then be
// overwritten.
async function insertCart(port, file) {
  const s = session, game = await readGameFile(file);
  if (game.system.id !== 'gb')
    throw new Error(`${game.name} isn't a Game Boy game. The Transfer Pak takes Game Boy and ` +
      `Game Boy Color games.`);
  const key = `gb:${await hashBytes(game.bytes)}`;
  if (s !== session) return;
  const other = s.carts.findIndex((c, i) => c?.key === key && i !== port);
  if (other >= 0)
    throw new Error(`${game.name} is already in controller ${other + 1}'s Transfer Pak.`);
  if (!await removeCart(port)) return;
  const rec = await saves.get(key);
  if (s !== session) return;
  try {
    s.core.setGbCart(port, game.bytes);
    const size = s.core.gbCartSaveSize(port);
    if (size && rec?.bytes) s.core.setGbCartSave(port, fitSave(rec.bytes, size).bytes);
    s.carts[port] = { port, key, size, name: game.name, saveName: rec?.name ?? game.name,
        lastSave: s.core.gbCartSave(port), clockAt: rec?.updated ?? Date.now(),
        saveFailed: false, read: () => s.core.gbCartSave(port),
        advance: seconds => s.core.advanceGbCart(port, seconds) };
  } catch (err) { s.core.setGbCart(port, null); throw err; }
  runCartClocks(s);
}
// Takes the game out once its save is stored. Returns false if it stays.
async function removeCart(port) {
  const s = session, cart = s?.carts[port];
  if (!cart) return true;
  await flushSave(false);
  if (s !== session) return false;
  if (cart.saveFailed) {
    if (!confirm(`The save for ${cart.name} could not be stored in this browser.\n\nOK downloads ` +
      `it as a file, then takes the game out. Cancel leaves it in.`)) return false;
    exportCartSave(cart);
  }
  s.core.setGbCart(port, null);
  s.carts[port] = null;
  showSaveWarning();
  return true;
}
function exportCartSave(cart) {
  download(cart.read(), `${cart.name.replace(/\.[^.]+$/, '')}.sav`);
}

// Puts back the game chosen before, where the library can read it without
// asking. Returns a note for the user if it couldn't.
async function restoreCart(port) {
  const s = session, wanted = settings.n64GbGames[pakKey(port)];
  if (s.carts[port] || !wanted || pakOf(port) !== 'transfer') return '';
  try {
    const file = await quietLibraryFile(wanted);
    if (s !== session) return '';
    if (file) { await insertCart(port, file); return ''; }
  } catch (err) { return `The Transfer Pak is empty: ${err.message} `; }
  return `The Transfer Pak is empty: ${wanted.name} couldn't be read. Choose it again. `;
}
// Finds that game in the library: in the folder and place it was, else any of
// the same name.
async function quietLibraryFile(wanted) {
  const all = lib.folders.flatMap(f =>
      f.games.filter(g => g.name === wanted.name)
      .map(g => ({ folder: f, path: g.path })));
  all.sort((a, b) => (b.folder.id === wanted.folder && b.path === wanted.path) -
      (a.folder.id === wanted.folder && a.path === wanted.path));
  for (const { folder, path } of all) {
    try {
      if (!folder.handle) {
        const f = lib.files.get(folder.id)?.get(path);
        if (f) return f;
        continue;
      }
      let state = await folder.handle.queryPermission?.({ mode: 'read' }) ?? 'granted';
      if (state === 'prompt') state = await folder.handle.requestPermission({ mode: 'read' });
      if (state === 'granted') return await fileFromHandle(folder.handle, path);
    } catch { /* not there, or not allowed now: try the next */ }
  }
  return null;
}
// Puts in the game the user chose, and remembers it for this N64 game. `from`
// is its entry in the library, if it came from there.
async function chooseGbGame(port, file, from) {
  const s = session;
  if (!s) return;
  try {
    await insertCart(port, file);
    if (s !== session || !s.carts[port]) return;
    settings.n64GbGames[pakKey(port)] = { name: file.name,
        folder: from?.folder.id ?? '', path: from?.path ?? '' };
    persist();
    status(`${s.carts[port].name} is in controller ${port + 1}'s Transfer Pak. Most games look ` +
      `for it when they start: use Power cycle if this one doesn't see it.`, 'ok');
  } catch (err) { fail(err); }
  if (s === session) applyPaks();
}
// Opens the library to choose it from.
function pickGbGame(port) {
  if (!session) return;
  lib.pick = { kinds: ['gb', 'gbc'], choose: (file, from) => chooseGbGame(port, file, from),
    title: `Choose the Game Boy game for controller ${port + 1}'s Transfer Pak.` };
  showLibrary(true);
}
// Their clocks run by the computer's, whole seconds at a time.
function runCartClocks(s) {
  for (const cart of s.carts) {
    const gap = cart ? Math.floor((Date.now() - cart.clockAt) / 1000) : 0;
    if (gap < 1) continue;
    cart.advance(gap);
    cart.clockAt += gap * 1000;
  }
}

// ------------------------------------------------- link cable
// session.link: { core, cable, second } while a second game is linked to the
// one that was opened. `second`: the first controller and the keyboard play
// that one, and a second controller plays the other. Its save is kept like a
// Transfer Pak game's, as one more of session.carts, so that all that looks
// after those (storing, warning, closing) looks after it too.
const LINKED = 4;                               // its place there

// Links a second game to the running one, which goes on where it was. Throws,
// leaving things as they were, if its save can't be read: it would then be
// written over.
async function linkGame(file) {
  const s = session, game = await readGameFile(file), { system } = game;
  if (system.id !== s.system.id)
    throw new Error(`${game.name} is for the ${system.name}. The cable links two games for the ` +
      `same console, the ${s.system.name} here.`);
  if (!await allowGame(game)) return;
  const hash = await hashBytes(game.bytes);
  // Two copies of one game are two cartridges, each with its own save.
  const twin = hash === s.hash, key = `${system.id}:${hash}${twin ? ':2' : ''}`;
  const { core } = await loadBios(await Core.create(system.core), system);
  core.setModel(gbModel());
  core.loadRom(game.bytes);
  core.setOverclock(settings.overclock);
  core.holdClock(true);                         // runCartClocks moves it on
  if (s !== session || !await unlinkGame()) return;
  const size = core.saveRamSize(), rec = await saves.get(key);
  if (s !== session) return;
  if (size && rec?.bytes) core.setSaveRam(fitSave(rec.bytes, size).bytes);
  unplugPrinter();
  s.carts[LINKED] = { key, size, name: game.name,
    saveName: rec?.name ?? (twin ? `Second copy of ${game.name}` : game.name),
    lastSave: core.saveRam(), clockAt: rec?.updated ?? Date.now(), saveFailed: false,
    read: () => core.saveRam(), advance: seconds => core.advanceClock(seconds) };
  s.link = { core, cable: new LinkCable(s.core, core), second: false, twin,
    features: featuresOfGame(game) };
  runCartClocks(s);
  applyChannelVolumes();
  audio.clear();
  showLink();
  status(`${game.name} is linked. ${swapHint()}`, 'ok');
}
const swapHint = () => `${shortcutName('link')} changes which game you control; a second ` +
  'controller plays the other.';

// Takes the second game away once its save is stored. Returns false if it
// stays.
async function unlinkGame() {
  const s = session, cart = s?.carts[LINKED];
  if (!cart) return true;
  await flushSave(false);
  if (s !== session) return false;
  if (cart.saveFailed) {
    if (!confirm(`The save for ${cart.name} could not be stored in this browser.\n\nOK downloads ` +
      `it as a file, then unplugs the cable. Cancel leaves it in.`)) return false;
    exportCartSave(cart);
  }
  s.link.cable.unplug();
  s.link = s.carts[LINKED] = null;
  audio.clear();
  video.draw(s.core.video());
  showSaveWarning();
  showLink();
  return true;
}

// Gives the second game a save from a file, and restarts it. The first goes
// on where it was: for it the cable was out for a moment.
async function importLinkedSave(file) {
  const s = session, link = s?.link;
  const given = new Uint8Array(await file.arrayBuffer());
  if (!link || s !== session || link !== s.link) return;
  const cart = s.carts[LINKED], fit = fitSave(given, cart.size);
  link.cable.unplug();
  cart.clockAt = Math.min(Date.now(),
    startWithSave(link.core, fit.bytes, given.length, file.lastModified));
  link.cable = new LinkCable(s.core, link.core);
  runCartClocks(s);
  audio.clear();
  if (!await flushSave(false) && cart.saveFailed) return;    // the warning says so
  status(`Save imported for ${cart.name}${link.twin ? ' (second copy)' : ''}, which was ` +
    `restarted so it reads it. ${fit.note}`, 'ok');
}

// The keyboard and first controller go to the other game, and its sound is
// heard instead.
function swapLinked() {
  const link = session?.link;
  if (!link) return;
  link.second = !link.second;
  audio.clear();
  video.draw(linkedPicture());
  showLink();
  const name = link.second ? session.carts[LINKED].name : session.name;
  const which = !link.twin ? '' : link.second ? ' (second copy)' : ' (first copy)';
  status(`You control ${splitName(name).title}${which}.`, 'ok');
}

// Both pictures: side by side, or one above the other in a tall window.
function linkedPicture() {
  return session.link.cable.picture(+session.link.second,
    screenEl.clientHeight > screenEl.clientWidth);
}

// The panel's part about it.
function showLink() {
  const link = session?.link, cart = session?.carts[LINKED];
  $('link-note').textContent = !link ? 'Links a second game to this one, for trades, battles ' +
      'and two-player games. Each keeps its own save, the same one as when it is played alone.'
    : `Linked with ${cart.name}. ` + (link.twin ? 'It is a second copy with a save of its own. '
      : cart.size ? 'It uses the save kept in this browser. ' : '') +
      `You control the ${link.second ? 'second' : 'first'} game. ${swapHint()}`;
  $('link-swap').hidden = $('link-out').hidden = !link;
  $('link-save').hidden = $('link-import').parentElement.hidden = !cart?.size;
  const printer = !!session?.printer;
  $('link-note').hidden = $('link-pick').hidden = $('link-file').parentElement.hidden = printer;
  $('extras-printer').hidden = session?.core.info.system_id !== 'gb' || !!link ||
    !enabled('printer');
  $('printer-note').textContent = printer
    ? 'The printer is ready. Print from the game; the paper comes out here.'
    : 'Prints Game Boy Camera photos, the Pokédex and more, in games made for it.';
  $('printer-plug').textContent = printer ? 'Unplug the printer' : 'Plug in the printer';
}

// ---- Game Boy Printer ----
// session.printer: a Printer (printer.js) in place of a second game. What it
// printed stays in `papers`, newest first, until the page is closed.
let papers = [];                                // { paper, name, box }

function unplugPrinter() {
  session?.printer?.unplug();
  if (session) session.printer = null;
}
$('printer-plug').onclick = () => {
  if (!session || session.link) return;
  if (session.printer) unplugPrinter();
  else session.printer = new Printer(session.core, showPaper);
  status(session.printer ? 'The printer is plugged in.' : 'The printer is unplugged.', 'ok');
  showLink();
};

// Shows a new piece of paper, or one that has grown.
function showPaper(paper) {
  let entry = papers.find(p => p.paper === paper);
  if (!entry) {
    const button = (text, title, run) => {
      const b = document.createElement('button');
      b.textContent = text;
      b.title = title;
      b.onclick = run;
      return b;
    };
    const box = document.createElement('div'), row = document.createElement('div');
    box.className = 'paper';
    row.className = 'row buttons';
    entry = { paper, name: session.name, box, canvas: document.createElement('canvas') };
    row.append(button('Save as PNG', 'Four times its size, so it stays sharp',
      () => savePaper(entry)),
    button('Throw away', 'Removes this print', () => {
      papers = papers.filter(p => p !== entry);
      box.remove();
      $('printer-keep').hidden = !papers.length;
    }));
    box.append(entry.canvas, row);
    papers.unshift(entry);
    $('papers').prepend(box);
    $('printer-keep').hidden = false;
    status('Printed. The paper is in the Game panel, under the link cable.', 'ok');
  }
  drawPaper(paper, entry.canvas);
}

function savePaper({ paper, name }) {
  const canvas = document.createElement('canvas');
  drawPaper(paper, canvas, 4);
  canvas.toBlob(blob => download(blob, `${splitName(name).title} - print.png`), 'image/png');
}

// Links the game the user chose, or says why not.
async function chooseLinked(file) {
  if (loading || !session) return;
  loading = true;
  try { await linkGame(file); } catch (err) { fail(err); } finally { loading = false; }
}
$('link-pick').onclick = () => {
  if (!session) return;
  const { id, name } = session.system;
  lib.pick = { kinds: id === 'gb' ? ['gb', 'gbc'] : [id], choose: chooseLinked,
    title: `Choose the ${name} game at the other end of the cable.` };
  showLibrary(true);
};
$('link-file').onchange = ev => {
  const f = ev.target.files[0];
  ev.target.value = '';
  if (f) chooseLinked(f);
};
$('link-swap').onclick = swapLinked;
$('link-save').onclick = () => exportCartSave(session.carts[LINKED]);
$('link-import').onchange = ev => {
  const f = ev.target.files[0];
  ev.target.value = '';
  if (f) importLinkedSave(f).catch(fail);
};
$('link-out').onclick = async () => {
  if (await unlinkGame()) status('The link cable is out.', 'ok');
};

// Gives the core what its sensors and camera see, before each frame.
function beforeFrame() {
  const { core, extras } = session;
  if (extras.tilt || extras.gyro) {
    const t = readTilt(input.freeKeys(), input.pads(),
      settings.tiltMouse && !extras.gyro ? mouseTilt : null);
    let spin = t.x;
    // The mouse is where the wheel is turned to, so how
    // far it moved is the turn.
    if (extras.gyro && !spin && settings.tiltMouse) spin = (mouseTilt.x - mouseTilt.seen) * 8;
    mouseTilt.seen = mouseTilt.x;
    // About 45 degrees at the furthest.
    core.setTilt(-t.x * 720, -t.y * 720, Math.max(-1, Math.min(1, spin)) * 700);
  }
  if (extras.camera) camera.fill(core.cameraPixels(), 128, 112);
}

// Says what the Game Boy Camera sees now.
function showCamera() {
  $('camera-note').textContent = { webcam: 'The game sees your webcam.',
    picture: 'The game sees your picture.' }[camera.kind]
      ?? 'The game sees black until you give it something.';
  $('camera-stop').hidden = !camera.kind;
}
$('camera-file').onchange = async ev => {
  const f = ev.target.files[0];
  ev.target.value = '';
  if (!f) return;
  try { await camera.usePicture(f); } catch (err) { fail(err); }
  showCamera();
};
$('camera-webcam').onclick = async () => {
  try { await camera.useWebcam(); } catch (err) { fail(err); }
  if (!session?.extras.camera) camera.stop();
  showCamera();
};
$('camera-stop').onclick = () => { camera.stop(); showCamera(); };

// ----------------------------------------------------- the page itself
// Clicks and keys that may start the sound.
// Every one is listened to, not only the first: the browser may not count the
// first, or may stop the sound later.
for (const type of ['pointerdown', 'pointerup', 'keydown'])
  window.addEventListener(type, startAudio, { capture: true });

// Pause while the tab is hidden; resume when it returns.
document.addEventListener('visibilitychange', () => {
  if (document.hidden) {
    if (session && !paused) { autoPaused = true; setPaused(true); }
    flushSave(false);
    noteRecent(true);
    keepPlace();
    storeRecord();
  } else if (autoPaused) {
    autoPaused = false;
    setPaused(false);
  }
});

// Drag and drop a game onto the screen.
const stage = $('stage');
stage.addEventListener('dragover', ev => { ev.preventDefault(); stage.classList.add('dragging'); });
stage.addEventListener('dragleave', () => stage.classList.remove('dragging'));
stage.addEventListener('drop', ev => {
  ev.preventDefault();
  stage.classList.remove('dragging');
  // A folder goes into the library (entries must be taken during the event).
  // Chrome and Edge also give a handle, which they can keep for later visits.
  const dirs = [...(ev.dataTransfer.items || [])].map(it => ({ entry: it.webkitGetAsEntry?.(),
      handle: it.getAsFileSystemHandle?.().catch(() => null) }))
    .filter(d => d.entry?.isDirectory);
  if (dirs.length) { addDroppedFolders(dirs); return; }
  const f = ev.dataTransfer.files[0];
  if (f) openFile(f);
});

// A drop that misses both places does nothing: otherwise the browser would
// leave the player to open the file. Text dragged into a field still works.
const dragsFiles = ev => ev.dataTransfer?.types.includes('Files');
window.addEventListener('dragover', ev => {
  if (!ev.defaultPrevented && dragsFiles(ev)) {
    ev.preventDefault();
    ev.dataTransfer.dropEffect = 'none';
  }
});
window.addEventListener('drop', ev => { if (dragsFiles(ev)) ev.preventDefault(); });

// Any change of the picture's room, such as a phone being turned.
new ResizeObserver(() => video.redraw()).observe(screenEl);

// ------------------------------------------------------------ library
// Folders the user adds (see library.js). lib.files: folder id -> Map of
// path -> File, for folders picked with the file input in this visit.
// pick: { kinds, choose, title } while choosing a Transfer Pak's or a linked game; pausedGame: the
// library paused the game, so closing it lets the game go on.
const lib = { folders: [], files: new Map(), kind: 'all', shown: 0, list: [], pausedGame: false,
  pick: null, played: new Map(), art: new Map(), covers: new Map() };
const LIB_PAGE = 300;
const KIND_SHORT = { nes: 'NES', fds: 'FDS', gb: 'GB', gbc: 'GBC', gba: 'GBA', snes: 'SNES',
  n64: 'N64', vb: 'VB', gw: 'G&W', pm: 'MINI' };
const canPickFolder = typeof window.showDirectoryPicker === 'function';
// A library game as settings.favorites and the records of games know it. Not by
// its place, so it stays one when the folder moves.
const favoriteId = g => `${g.kind}:${g.name}`;
const isFavorite = g => settings.favorites.includes(favoriteId(g));
function setFavorite(g, on) {
  settings.favorites = settings.favorites.filter(id => id !== favoriteId(g))
    .concat(on ? favoriteId(g) : []);
  persist();
}

// ---- box art ----
// lib.art: folder id -> its pictures (art.js). lib.covers: the address of each
// picture read in this visit. settings.hiddenArt names the games, as
// favoriteId does, whose picture the user doesn't want.

const artHidden = g => settings.hiddenArt.includes(favoriteId(g));

// The path of a game's picture, hidden or not; undefined if there is none.
function pictureOf(g) {
  const { id, art } = g.folder;
  if (!art?.length || !enabled('boxart')) return undefined;
  if (!lib.art.has(id)) lib.art.set(id, artIndex(art));
  return findPicture(lib.art.get(id), g.path);
}
const hasArt = () => enabled('boxart') && lib.folders.some(f => f.art?.length);

// The address of a game's picture, for an <img>, or '' if it can't be shown.
async function coverOf(g) {
  const path = pictureOf(g), f = g.folder, key = `${f.id}/${path}`;
  if (!path || artHidden(g)) return '';
  if (lib.covers.has(key)) return lib.covers.get(key);
  try {
    if (f.handle && await f.handle.queryPermission?.({ mode: 'read' }) === 'prompt') {
      $('lib-art-ask').hidden = false;
      return '';
    }
    const file = f.handle ? await fileFromHandle(f.handle, path) : lib.files.get(f.id).get(path);
    if (!lib.covers.has(key)) lib.covers.set(key, URL.createObjectURL(file));
    return lib.covers.get(key);
  } catch { return ''; }                    // moved or deleted: the title is shown
}

// Forgets the pictures of a folder that was looked through again or removed.
function forgetCovers(id) {
  lib.art.delete(id);
  for (const [key, url] of lib.covers) if (key.startsWith(`${id}/`)) {
    URL.revokeObjectURL(url);
    lib.covers.delete(key);
  }
}

$('lib-art-allow').onclick = async () => {
  for (const { handle } of lib.folders) try {
    if (handle && await handle.queryPermission?.({ mode: 'read' }) === 'prompt')
      await handle.requestPermission({ mode: 'read' });
  } catch { /* its games show their titles */ }
  renderGames();
};
$('lib-view').onclick = () => {
  settings.covers = !settings.covers;
  persist();
  renderLibrary();
};

// Asks what to do about a game's picture.
async function changePicture(g) {
  const { title } = splitName(g.name), hidden = artHidden(g);
  const path = pictureOf(g);
  const choice = await ask({ title: `Box art of ${title}`,
    text: [hidden ? 'The picture is hidden, and the game shows its title.'
      : 'Is it the wrong picture, or a bad one? You can hide it, and the game shows its title.',
    `To use a picture of your own, put it in place of ${path.split('/').pop()} in the folder ` +
      `${ART_FOLDER} beside the game, then press Rescan.`],
    buttons: [hidden ? { label: 'Show the picture', value: 'show' }
      : { label: 'Hide the picture', value: 'hide' }] });
  if (!choice) return;
  settings.hiddenArt = settings.hiddenArt.filter(id => id !== favoriteId(g))
    .concat(choice === 'hide' ? favoriteId(g) : []);
  persist();
  redrawInPlace();
}

// Whether a library game is shown: what it belongs to is turned on.
const shownGame = g => featuresOfName(g.kind, g.name).every(enabled);
$('lib-add').hidden = !canPickFolder;
$('lib-add-label').hidden = canPickFolder;

// Opens or closes the library. The game pauses while it is open.
function showLibrary(on) {
  if (!on) lib.pick = null;
  $('library').hidden = !on;
  $('library-toggle').setAttribute('aria-pressed', String(on));
  $('library-toggle').classList.toggle('active', on);
  if (on && session && !paused) { lib.pausedGame = true; setPaused(true); }
  if (!on && lib.pausedGame) { lib.pausedGame = false; if (session) setPaused(false); }
  if (on) { renderLibrary(); readPlayed(); }
}
// Fills lib.played: how long each library game was played, by favoriteId.
async function readPlayed() {
  const all = await games.all().catch(() => []);
  lib.played = new Map(all.filter(r => r.lib).map(r => [r.lib, r.seconds]));
}
$('library-toggle').onclick = () => { lib.pick = null; showLibrary($('library').hidden); };
$('lib-close').onclick = () => showLibrary(false);
$('lib-search').oninput = () => renderGames();

// Loads the library, leaving out folders this browser can no longer use:
// it gave no lasting access (then the files went with the last visit), it
// refuses to read the folder now, or the folder is gone. One it can still
// ask the user about stays. Returns the names left out.
async function loadLibrary() {
  const gone = [];
  try {
    for (const f of (await library.all()) || []) {
      if (lib.folders.some(x => x.id === f.id)) continue;      // added while this ran
      if (await folderUsable(f)) lib.folders.push(f);
      else { await library.delete(f.id); gone.push(f.name); }
    }
  } catch (err) { fail(err); }
  lib.folders.sort((a, b) => a.name.localeCompare(b.name));
  if (!session && lib.folders.some(f => f.games.length)) showLibrary(true);
  return gone;
}

// Whether a stored folder can still be read, or at least be asked for.
async function folderUsable({ handle }) {
  if (!handle) return false;
  try {
    const state = await handle.queryPermission?.({ mode: 'read' });
    if (state === 'denied') return false;
    if (state === 'prompt') return typeof handle.requestPermission === 'function';
    for await (const _ of handle.entries()) break;
    return true;
  } catch { return false; }
}

// Scans a folder and stores it, replacing an earlier copy of the same folder.
async function addFolder({ name, handle, items, files }) {
  const same = lib.folders.find(f => handle && f.handle ? false :
      f.name === name && !f.handle === !handle);
  let old = same;
  if (handle) for (const f of lib.folders)
    if (f.handle && await f.handle.isSameEntry(handle).catch(() => false))
      old = f;
  const id = old?.id || `f${Date.now().toString(36)}${Math.random().toString(36).slice(2, 6)}`;
  $('lib-note').textContent = `Looking through ${name}…`;
  let last = 0;
  const games = await scan(items, (done, total) => {
    const now = performance.now();
    if (now - last > 150 || done === total) {
      last = now;
      $('lib-note').textContent = `Looking through ${name}: ${done} of ${total} files…`;
    }
  });
  const art = pictures(items);
  const record = { id, name, handle: handle || null, games, art, scanned: Date.now() };
  await library.put(record);
  if (files) lib.files.set(id, files);
  forgetCovers(id);
  lib.folders = lib.folders.filter(f => f.id !== id).concat(record)
    .sort((a, b) => a.name.localeCompare(b.name));
  status(`${name}: ${games.length} game${games.length === 1 ? '' : 's'} ` +
    `found${old ? ' (looked through again)' : ''}.`, 'ok');
  renderLibrary();
}

// Makes sure a folder can be read, asking the user if the browser needs it.
// A folder that can't be used any more is taken out of the library; one
// whose question was only dismissed stays.
async function readable(f) {
  let state = 'denied';
  try {
    state = await f.handle.queryPermission?.({ mode: 'read' }) ?? 'granted';
    // The browser asks only after a click or a key; a controller's buttons
    // don't count, and asking anyway would look like a refusal.
    if (state === 'prompt' && navigator.userActivation?.isActive === false) {
      status(`Click or press a key, then try again: the browser has to ask before it reads ` +
        `${f.name}.`, 'error');
      return false;
    }
    if (state === 'prompt') state = await f.handle.requestPermission({ mode: 'read' });
  } catch { state = 'denied'; }
  if (state === 'prompt') {
    status(`The browser wasn't allowed to read ${f.name}.`, 'error');
    return false;
  }
  if (state === 'granted' && await folderUsable(f)) return true;
  await removeFolder(f);
  status(`${f.name} can't be read any more, so it was taken out of the library. Add it again to ` +
    `play its games.`, 'error');
  return false;
}

$('lib-add').onclick = async () => {
  let handle;
  try { handle = await window.showDirectoryPicker({ id: 'library', mode: 'read' }); }
  catch (err) { if (err.name !== 'AbortError') fail(err); return; }
  try { await addFolder({ name: handle.name, handle, items: await listHandle(handle) }); }
  catch (err) { fail(err); renderLibrary(); }
};
$('lib-add-input').addEventListener('change', async ev => {
  const all = [...(ev.target.files || [])];
  ev.target.value = '';
  if (!all.length) return;
  const name = (all[0].webkitRelativePath || '').split('/')[0] || 'Chosen files';
  const items = listPicked(all);
  try { await addFolder({ name, items, files: new Map(items.map(it => [it.path, it.file])) }); }
  catch (err) { fail(err); renderLibrary(); }
});

// Adds folders dropped on the page, with their handles where there are any.
async function addDroppedFolders(dirs) {
  showLibrary(true);
  for (const { entry: dir, handle: asked } of dirs) {
    try {
      $('lib-note').textContent = `Reading ${dir.name}…`;
      const handle = await asked;
      if (handle?.kind === 'directory') {
        await addFolder({ name: handle.name, handle, items: await listHandle(handle) });
        continue;
      }
      const items = await listEntry(dir);
      await addFolder({ name: dir.name, items,
        files: new Map(items.map(it => [it.path, it.file])) });
    } catch (err) { fail(err); renderLibrary(); }
  }
}

// Looks through a library folder again, for games added or removed since.
async function rescanFolder(f) {
  try {
    if (!await readable(f)) return;
    await addFolder({ name: f.name, handle: f.handle, items: await listHandle(f.handle) });
  } catch (err) { fail(err); renderLibrary(); }
}

// Forgets a library folder. The games on disk are left alone.
async function removeFolder(f) {
  try { await library.delete(f.id); } catch (err) { fail(err); return; }
  lib.folders = lib.folders.filter(x => x !== f);
  lib.files.delete(f.id);
  forgetCovers(f.id);
  status(`${f.name} removed from the library. Its files are untouched.`, 'ok');
  renderLibrary();
}

// The library: its folders, a button for each kind of game, and the list.
function renderLibrary() {
  const box = $('lib-folders');
  box.replaceChildren();
  for (const f of lib.folders) {
    const chip = document.createElement('div');
    chip.className = 'lib-folder';
    const label = document.createElement('span');
    label.textContent = f.name;
    const count = document.createElement('span');
    count.className = 'hint';
    count.textContent = counted(f.games.filter(shownGame).length, 'game');
    chip.append(label, count);
    if (f.handle) {
      const again = document.createElement('button');
      again.textContent = 'Rescan';
      again.title = `Look through ${f.name} again for added or removed games`;
      again.onclick = () => rescanFolder(f);
      chip.append(again);
    }
    const rm = document.createElement('button');
    rm.textContent = 'Remove';
    rm.title = `Take ${f.name} out of the library (its files are untouched)`;
    rm.onclick = () => removeFolder(f);
    chip.append(rm);
    box.append(chip);
  }
  const all = lib.folders.flatMap(f => f.games.map(g => ({ ...g, folder: f })))
      .filter(g => shownGame(g) && (!lib.pick || lib.pick.kinds.includes(g.kind)));
  const stars = all.filter(isFavorite).length;
  if (lib.kind === 'stars' ? !stars : !all.some(g => g.kind === lib.kind)) lib.kind = 'all';
  $('lib-pick').hidden = !lib.pick;
  $('lib-pick').textContent = lib.pick?.title ?? '';
  const kinds = $('lib-kinds');
  kinds.replaceChildren();
  const tab = (id, name, n) => {
    const b = document.createElement('button');
    b.textContent = `${name} (${n})`;
    b.setAttribute('aria-pressed', String(lib.kind === id));
    b.onclick = () => { lib.kind = id; renderLibrary(); };
    kinds.append(b);
  };
  if (all.length) {
    tab('all', 'All', all.length);
    if (stars) tab('stars', 'Favorites', stars);
    for (const k of KINDS) {
      const n = all.filter(g => g.kind === k.id).length;
      if (n) tab(k.id, k.name, n);
    }
  }
  lib.all = all;
  $('lib-view').hidden = !hasArt();
  $('lib-view').textContent = settings.covers ? 'List' : 'Covers';
  $('lib-view').title = settings.covers ? 'Show the games as a list' : 'Show the games\' box art';
  renderGames();
}

// The games of the chosen kind that have every word of the search.
function renderGames() {
  const q = $('lib-search').value.trim().toLowerCase();
  const words = q ? q.split(/\s+/) : [];
  lib.list = lib.all.filter(g => (lib.kind === 'all' || g.kind === lib.kind ||
      (lib.kind === 'stars' && isFavorite(g))) &&
    words.every(w => g.name.toLowerCase().includes(w)));
  if (lib.folders.length > 1)
    lib.list.sort((a, b) => a.name.localeCompare(b.name, undefined,
      { sensitivity: 'base', numeric: true }));
  $('lib-art-ask').hidden = true;
  arrivals.disconnect();
  $('lib-list').replaceChildren();
  $('lib-list').classList.toggle('covers', settings.covers && hasArt());
  lib.shown = 0;
  moreGames();
  const note = $('lib-note');
  if (!lib.folders.length)
    note.textContent = 'Add a folder of games, or drag one here from your files: it is looked ' +
      'through with its subfolders, and the games this player runs are listed (in ZIP files ' +
      'too). Other files are left out. ' +
      'Games stay where they are and are read only when played.' +
    (canPickFolder ? '' : ' This browser can\'t keep access to a folder, so add it again each ' +
      'time you open the player.');
  else if (!lib.all.length)
    note.textContent = lib.pick ? 'No such games in the library folders. Close this and use ' +
      'Open a file.' : lib.folders.some(f => f.games.length) ? 'All the games in the library ' +
      'folders are for systems that are turned off: see System, Systems and features.'
      : 'No games found in the library folders.';
  else note.textContent = lib.list.length ? '' : 'No games match.';
}

// Draws the library again and goes back to the same place in it.
function redrawInPlace() {
  const ul = $('lib-list'), at = ul.scrollTop, shown = lib.shown;
  renderLibrary();
  while (lib.shown < Math.min(shown, lib.list.length)) moreGames();
  ul.scrollTop = at;
}

// How far ahead of the user the library gets ready, in pixels: far enough for
// a fast scroll not to catch up with the pictures.
const LIB_AHEAD = 2500;

// Reads the pictures as they come near, and lets go of those far away.
const arrivals = new IntersectionObserver(entries => {
  for (const { target, isIntersecting } of entries) target.near(isIntersecting);
}, { root: $('lib-list'), rootMargin: `${LIB_AHEAD}px 0px` });

// The place of a game's picture: its title on a card until there is one.
function coverBox(g, title) {
  const box = document.createElement('span'), card = document.createElement('span');
  box.className = 'cover';
  card.className = `card kind-${g.kind}`;
  card.textContent = title;
  box.append(card);
  if (!pictureOf(g) || artHidden(g)) return box;
  let wanted = false;
  box.near = async on => {
    wanted = on;
    if (!on) { box.replaceChildren(card); return; }
    const url = await coverOf(g);
    if (!url) return;
    const img = document.createElement('img');
    img.alt = '';
    // Shown once it is ready to draw: put in the page sooner, it is blank for a
    // moment. A damaged file leaves the title.
    img.decoding = 'sync';
    img.src = url;
    try { await img.decode(); } catch { return; }
    if (wanted) box.replaceChildren(img);
  };
  arrivals.observe(box);
  return box;
}

// The star that makes a game a favorite.
function starButton(g, title) {
  const star = document.createElement('button'), on = isFavorite(g);
  star.className = 'star';
  star.setAttribute('aria-label', `Favorite: ${title}`);
  star.textContent = on ? '★' : '☆';
  star.title = on ? 'Take it out of the favorites' : 'Add it to the favorites';
  star.setAttribute('aria-pressed', String(on));
  star.onclick = () => {
    setFavorite(g, !isFavorite(g));
    redrawInPlace();                        // the count, and the list of favorites
  };
  return star;
}

// One game of the library, as a line or as a cover.
function libraryItem(g, covers) {
  const { title, tags } = splitName(g.name);
  const li = document.createElement('li'), b = document.createElement('button');
  b.className = 'game';
  b.onpointerenter = () => {
    b.title = [`${g.folder.name}/${g.path}`, playedText(lib.played.get(favoriteId(g)) ?? 0)]
      .filter(Boolean).join('\n');
  };
  const part = (className, text) => Object.assign(document.createElement('span'),
    { className, textContent: text });
  const kind = part(`kind kind-${g.kind}`, KIND_SHORT[g.kind]);
  b.append(part('t', title), part('tags', tags));
  b.onclick = () => playFromLibrary(g);
  li.append(b);
  if (!covers) {
    b.append(kind);
    li.append(starButton(g, title));
    return li;
  }
  b.prepend(coverBox(g, title));
  const tools = document.createElement('div');
  tools.className = 'cover-tools';
  tools.append(kind);
  if (pictureOf(g)) {
    const change = document.createElement('button');
    change.textContent = 'Picture…';
    change.setAttribute('aria-label', `Box art of ${title}`);
    change.onclick = () => changePicture(g);
    tools.append(change);
  }
  tools.append(starButton(g, title));
  li.append(tools);
  return li;
}

// Adds the next LIB_PAGE games to the list, as the user scrolls down.
function moreGames() {
  const ul = $('lib-list'), covers = ul.classList.contains('covers');
  const end = Math.min(lib.list.length, lib.shown + LIB_PAGE);
  ul.append(...lib.list.slice(lib.shown, end).map(g => libraryItem(g, covers)));
  lib.shown = end;
}
$('lib-list').addEventListener('scroll', ev => {
  const el = ev.target;
  if (lib.shown < lib.list.length &&
      el.scrollTop + el.clientHeight > el.scrollHeight - 2 * LIB_AHEAD)
    moreGames();
});

// Reads a game from its folder and starts it, or hands it to whoever asked
// for one (lib.pick).
async function playFromLibrary(g) {
  const f = g.folder, dir = g.path.slice(0, g.path.lastIndexOf('/') + 1);
  const read = path => f.handle ? fileFromHandle(f.handle, path) : lib.files.get(f.id).get(path);
  const beside = async path => { try { return await read(dir + path); } catch { return null; } };
  let file;
  try {
    if (f.handle && !await readable(f)) return;
    file = await read(g.path);
  } catch (err) {
    status(`${g.name} couldn't be read: it may have been moved or deleted. Rescan the folder.`,
      'error');
    return;
  }
  if (lib.pick) {
    const { choose } = lib.pick;
    showLibrary(false);
    await choose(file, g);
    return;
  }
  // Hides the library once the game starts.
  await openFile(file, { folder: g.folder.name, path: g.path, name: g.name, kind: g.kind },
    beside);
}

// ------------------------------------------------------- the big menu
// Large text over the whole window (menu.js), and the TV view: the game alone
// on the screen, with the big menu for everything else.
const menu = new BigMenu($('big-menu'), { title: menuTitle, rows: menuRows, games: menuGames,
  hasGame: () => !!session, closed: menuClosed });
// Whether the menu paused the game, so closing it lets the game go on.
let menuPaused = false;

function openMenu(view) {
  touchPad.release();
  $('toast').hidden = true;
  noteRecent(true);
  if (session && !paused && !menu.view) { menuPaused = true; setPaused(true); }
  if (!menu.view) refreshSlots().then(() => menu.refresh());
  menu.open(view);
}
function toggleMenu() { if (menu.view) menu.close(); else openMenu('menu'); }
function menuClosed() {
  input.waitForRelease = true;
  document.activeElement?.blur();
  if (menuPaused && session && paused) setPaused(false);
  menuPaused = false;
}

// Turns the TV view on or off. Asking to read the library's folders comes
// first: the browser asks only right after a click, and not for a controller.
async function setTvView(on) {
  tvView = on;
  document.body.classList.toggle('tv', on);
  if (!on) {
    if (!session) menu.close();
    if (document.fullscreenElement) document.exitFullscreen().catch(() => {});
    applyPanel();
    return;
  }
  if (!$('library').hidden) showLibrary(false);
  applyPanel();
  if (!session) openMenu('games');
  for (const { handle } of lib.folders) try {
    if (handle && await handle.queryPermission?.({ mode: 'read' }) === 'prompt')
      await handle.requestPermission({ mode: 'read' });
  } catch { /* asked again when one of its games is chosen */ }
  // Filling the screen may be refused, for instance after a slow answer above.
  // The view then fills the window.
  if (tvView) document.documentElement.requestFullscreen?.().catch(() => {});
}
$('tv-view').onclick = () => setTvView(true);

function menuTitle() { return session ? splitName(session.name).title : 'Cartcade'; }

// The value `by` places on from this one in a <select>, going around.
function otherChoice(select, by) {
  const n = select.options.length;
  return select.options[(select.selectedIndex + by + n) % n].value;
}

// What the menu offers now.
function menuRows() {
  const rows = [], done = run => () => { run(); menu.close(); };
  const preset = (label, group) => {
    const box = $(`${group}-preset`);
    if (!box.disabled) rows.push({ label, value: box.selectedOptions[0]?.text ?? '',
      change: by => choosePreset(group, otherChoice(box, by)) });
  };
  if (session) {
    const slot = $('slot');
    rows.push({ label: 'Continue', run: done(() => { menuPaused = true; }) },
      { label: 'Save state', run: done(saveState) },
      { label: 'Load state', run: done(loadState) },
      { label: 'Slot', value: slot.selectedOptions[0]?.text.replace(/^Slot /, '') ?? '',
        change: by => {
          settings.slot = +otherChoice(slot, by);
          slot.value = String(settings.slot);
          persist();
          refreshSlots();
        } },
      ...(session.core.diskSides() ? [{ label: 'Disk',
        value: $('disk-side').selectedOptions[0]?.text ?? '',
        change: by => {
          $('disk-side').value = otherChoice($('disk-side'), by);
          $('disk-side').dispatchEvent(new Event('change'));
        } }] : []),
      { label: 'Fast forward', value: fast ? 'On' : 'Off', run: done(() => setFast(!fast)) },
      { label: 'Fast forward speed', value: `×${settings.fastSpeed}`, change: by => {
        const range = $('fast-speed');
        range.value = String(settings.fastSpeed + by);
        range.dispatchEvent(new Event('input'));
      } });
  }
  if (!session || !session.handheld) preset(session ? 'Picture' : 'Picture, TV consoles', 'tv');
  if (!session || session.handheld) preset(session ? 'Picture' : 'Picture, handhelds', 'handheld');
  if (session?.system.id === 'n64')
    rows.push({ label: 'Stretch to 16:9', value: $('n64-wide').checked ? 'On' : 'Off',
      change: () => $('n64-wide').click() });
  rows.push({ label: 'Brightness', value: `${settings.brightness}%`, change: by => {
    const range = $('brightness');
    range.value = String(settings.brightness + by * 10);
    range.dispatchEvent(new Event('input'));
  } });
  rows.push({ label: 'Volume', value: settings.muted ? 'Muted' : `${$('volume').value}%`,
    change: by => {
      const box = $('volume');
      box.value = String(Math.max(0, Math.min(100, Math.round(+box.value / 10 + by) * 10)));
      box.dispatchEvent(new Event('input'));
      box.dispatchEvent(new Event('change'));
    } });
  const from = session?.from;
  if (from) rows.push({ label: 'Favorite', value: isFavorite(from) ? 'Yes' : 'No',
    change: () => setFavorite(from, !isFavorite(from)) });
  if (session && enabled('capture')) {
    rows.push({ label: 'Screenshot', run: done(takeScreenshot) });
    if (clipType()) rows.push({ label: clip ? 'Stop the clip' : 'Record a clip',
      run: done(toggleClip) });
  }
  if (session) rows.push({ label: 'Reset', run: done(() => $('reset').click()) });
  // A phone often has no library: Close game leads to Open there.
  if (!touchView || tvView || lib.folders.some(f => f.games.length))
    rows.push({ label: session ? 'Choose another game' : 'Choose a game',
      run: () => openMenu('games') });
  if (touchView && !tvView) {
    rows.push({ label: 'All settings', run: done(() => { touchPanel = true; applyPanel(); }) });
    // An iPhone lets no page fill the screen.
    if (document.fullscreenEnabled) rows.push({ label: 'Full screen',
      value: document.fullscreenElement ? 'On' : 'Off',
      run: done(() => (document.fullscreenElement ? document.exitFullscreen()
        : document.documentElement.requestFullscreen()).catch(() => {})) });
    if (session) rows.push({ label: 'Close game', run: done(() => $('close-game').click()) });
    return rows;
  }
  if (tvView || enabled('tv')) rows.push({ label: tvView ? 'Leave TV view' : 'TV view', run: () => {
    const leave = tvView;
    setTvView(!leave);
    if (leave || session) menu.close();
  } });
  return rows;
}

// The tabs of the list of games: those played lately, then each kind there is.
function menuGames() {
  const all = lib.folders.flatMap(f => f.games.map(g => ({ ...g, folder: f }))).filter(shownGame)
    .sort((a, b) => a.name.localeCompare(b.name, undefined, { sensitivity: 'base',
      numeric: true }));
  const tile = (g, thumb = '') => ({ ...splitName(g.name), thumb, play: () => playFromMenu(g),
    art: pictureOf(g) && !artHidden(g) ? () => coverOf(g) : null });
  const lately = recent.all().map(r => {
    const g = all.find(x => x.path === r.path && x.folder.name === r.folder);
    return g && tile(g, r.thumb);
  }).filter(Boolean);
  const note = all.length ? 'Games you play from the library are listed here.'
    : 'No games here yet. Leave the TV view and add a folder of games in the Library.';
  const stars = all.filter(isFavorite).map(g => tile(g));
  return [{ id: 'recent', name: 'Recent', note, games: lately },
    ...(stars.length ? [{ id: 'stars', name: 'Favorites', games: stars }] : []),
    ...KINDS.map(k => ({ id: k.id, name: k.name,
      games: all.filter(g => g.kind === k.id).map(g => tile(g)) })).filter(k => k.games.length)];
}

// Starts a game from the menu, which closes once the game runs.
async function playFromMenu(g) {
  const before = session;
  lib.pick = null;
  await playFromLibrary(g);
  if (session && session !== before) { menuPaused = false; menu.close(); }
}

// ------------------------------------------------------- systems and features
// Which are on is in settings.off, and what depends on what in features.js.

// The console Game Boy games run on. The Super Game Boy, while it is turned
// off, counts as Automatic.
const SGB_MODEL = 4;
function gbModel(chosen = settings.gbModel) {
  return chosen === SGB_MODEL && !enabled('sgb') ? 0 : chosen;
}

// Asks a question in the page, with the game paused meanwhile. text: a list
// of paragraphs. buttons: [{ label, value, danger, run }]; one with `run` calls
// it and leaves the question open. Returns the chosen value, or null after
// Escape or Cancel, which is always there and has the focus at first.
let endAsk = null;
function ask({ title, text, buttons }) {
  endAsk?.(null);
  const box = $('ask'), resume = !!session && !paused;
  if (resume) setPaused(true);
  $('ask-title').textContent = title;
  $('ask-note').textContent = '';
  $('ask-text').replaceChildren(...text.filter(Boolean).map(t =>
    Object.assign(document.createElement('p'), { textContent: t })));
  return new Promise(resolve => {
    endAsk = value => {
      endAsk = null;
      box.close();
      if (resume && session && paused) setPaused(false);
      resolve(value);
    };
    const cancel = Object.assign(document.createElement('button'),
      { textContent: 'Cancel', onclick: () => endAsk(null) });
    $('ask-buttons').replaceChildren(...buttons.map(({ label, value, danger, run }) =>
      Object.assign(document.createElement('button'), { textContent: label,
        className: danger ? 'danger' : '', onclick: () => (run ? run() : endAsk(value)) })),
    cancel);
    box.oncancel = ev => { ev.preventDefault(); endAsk(null); };
    box.showModal();
    cancel.focus();
  });
}

// Whether a game may be opened: if it belongs to something that is turned
// off, offers to turn that on.
async function allowGame(game) {
  const off = featuresOfGame(game).filter(id => !enabled(id));
  if (!off.length) return true;
  const names = listed(off.map(nameOf));
  const yes = await ask({ title: `${names} ${off.length === 1 ? 'is' : 'are'} turned off`,
    text: [`${game.name} needs ${off.length === 1 ? 'it' : 'them'}. Turn ` +
      `${off.length === 1 ? 'it' : 'them'} on and open the game?`],
    buttons: [{ label: 'Turn on and open', value: true }] });
  if (!yes) { status(`${game.name} was not opened.`); return false; }
  // A cartridge's own feature needs its system, so its way covers both.
  settings.off = settings.off.filter(id => !waysOn(off.at(-1), settings.off)[0].includes(id));
  persist();
  await applyFeatures();
  return true;
}

// Shows and hides everything that depends on what is on.
async function applyFeatures() {
  for (const el of document.querySelectorAll('[data-for]'))
    el.classList.toggle('turned-off', !el.dataset.for.split(' ').some(enabled));
  $('tv-view').hidden = !enabled('tv');
  const names = SYSTEMS.filter(s => s.core && s.id !== 'test' && enabled(s.id)).map(s => s.name);
  $('supported').textContent = names.length ? `Supported: ${names.join(', ')}.`
    : 'Every system is turned off: see Settings, System, Systems and features.';
  const some = list => listed(list.filter(([id]) => enabled(id)).map(([, name]) => name));
  $('tv-names').textContent = some([[enabled('nes') ? 'nes' : 'fds', 'NES'],
    ['snes', 'Super Nintendo'], ['n64', 'Nintendo 64'], ['sgb', 'Super Game Boy']]);
  $('handheld-names').textContent = some([['gb', 'Game Boy'], ['gb', 'Game Boy Color'],
    ['gba', 'Game Boy Advance'], ['vb', 'Virtual Boy'], ['pm', 'Pokémon Mini']]);
  $('gb-model').replaceChildren(...GB_MODELS.map((name, i) => new Option(name, i))
    .filter(o => +o.value !== SGB_MODEL || enabled('sgb')));
  $('gb-model').value = String(gbModel());
  if ($('gb-model').selectedIndex < 0) $('gb-model').value = '0';
  const mapped = $('map-system'), before = mapped.value;
  // The disk system's buttons are the NES's.
  const mappable = SYSTEMS.filter(s => !s.like &&
    (enabled(s.id) || SYSTEMS.some(o => o.like === s.id && enabled(o.id))));
  mapped.replaceChildren(...mappable.map(s => new Option(s.name, s.id)));
  mapped.value = before;
  if (mapped.selectedIndex < 0) mapped.value = 'test';
  applyHotkeys();
  applyScreen();
  if (session) { applyAccessory(); applyPaks(); }
  renderControls();
  if (!$('library').hidden) renderLibrary();
  renderSwitches();
  await renderBios();
}

// What is stored for one of them, in words: [] if nothing.
function storedText(data) {
  const cheatLists = data.cheats.filter(([, list]) => list.length).length;
  return [[data.saves.length, 'game save'], [data.states.length, 'save state'],
    [cheatLists, 'game\'s cheats', 'games\' cheats'], [biosCount(data), 'BIOS file'],
    [data.games.filter(([, r]) => timeText(r.seconds)).length, 'game\'s time played',
      'games\' time played']]
    .filter(([n]) => n).map(([n, one, many]) => counted(n, one, many));
}

// The checkboxes, with a line under each. What was turned off and still has
// data stored gets a button to delete that.
let switchesDrawn = 0;
function renderSwitches() {
  const turn = ++switchesDrawn;
  const row = ({ id, name, about }) => {
    const li = document.createElement('li'), label = document.createElement('label');
    const box = document.createElement('input'), text = document.createElement('div');
    const hint = document.createElement('p');
    li.dataset.feature = id;
    box.type = 'checkbox';
    box.checked = enabled(id);
    box.onchange = () => {
      box.checked = enabled(id);              // changes once the question is answered
      (enabled(id) ? turnOff(id) : turnOn(id)).catch(fail);
    };
    hint.className = 'hint';
    hint.textContent = [about, needsText(id)].filter(Boolean).join(' ');
    text.append(name);
    if (hint.textContent) text.append(hint);
    label.append(box, text);
    li.append(label);
    return li;
  };
  const rows = FEATURES.map(row);
  $('system-switches').replaceChildren(...rows.slice(0, SYSTEM_COUNT));
  $('feature-switches').replaceChildren(...rows.slice(SYSTEM_COUNT));
  if (!$('features').open || !settings.off.length) return;
  everything.read(true).then(all => {
    if (turn !== switchesDrawn) return;
    for (const li of rows) {
      const { feature } = li.dataset;
      if (!settings.off.includes(feature)) continue;
      const kept = storedText(dataOf(feature, all));
      if (!kept.length) continue;
      const button = document.createElement('button');
      button.textContent = 'Delete data…';
      button.title = `Still stored: ${listed(kept)}`;
      button.setAttribute('aria-label', `Delete the data of ${nameOf(feature)}`);
      button.onclick = () => deleteKept(feature).catch(fail);
      li.append(button);
    }
  }).catch(() => { /* storage unavailable: nothing to delete */ });
}
$('features').addEventListener('toggle', renderSwitches);

// Turns one off after asking, and what needs it with it. Their data stays,
// unless the user chooses to delete it (then only this one's own).
async function turnOff(id) {
  if (loading) return;
  loading = true;
  try {
    const name = nameOf(id), others = goesWith(id, settings.off), gone = [id, ...others];
    await flushSave(false);              // so the running game's save is counted
    // Without storage nothing is kept, and turning things off still works.
    const all = await everything.read(true)
      .catch(nothing);
    const data = dataOf(id, all), stored = storedText(data);
    const playing = session?.features.some(f => gone.includes(f));
    const answer = await ask({ title: `Turn off ${name}?`, text: [
      others.length && `This also turns off ${listed(others.map(nameOf))}, which ` +
        `${others.length === 1 ? 'needs' : 'need'} it.`,
      playing && `${session.name} will be closed. Its save is stored first.`,
      stored.length ? `Still stored: ${listed(stored)}. They are only hidden, and come back when ` +
        'you turn it on again, unless you delete them.'
        : 'It comes back as it was when you turn it on again.',
    ], buttons: [{ label: 'Turn off', value: 'off' },
      ...(stored.length ? [{ label: 'Turn off and delete its data…', value: 'delete',
        danger: true }] : [])] });
    if (!answer || (answer === 'delete' && !await confirmDelete(id, data))) return;
    if (!await letGo(gone)) { status(`${name} is still on.`, 'error'); return; }
    if (answer === 'delete') await deleteData(id);
    settings.off = [...settings.off.filter(i => i !== id), id];
    if (answer === 'delete') { forgetSettings(id, settings, DEFAULTS); showSettings(); }
    persist();
    await applyFeatures();
    const sgb = gone.includes('sgb') && session?.system.id === 'gb' &&
      settings.gbModel === SGB_MODEL;
    status(`Turned off: ${listed(gone.map(nameOf))}.` +
      (answer === 'delete' ? ` The data of ${name} was deleted.` : '') +
      (sgb ? ' Press Power cycle to restart this game without it; save in the game first.' : ''),
      'ok');
  } finally { loading = false; }
}

// Turns one on, asking first if something else has to be on for it.
async function turnOn(id) {
  if (loading) return;
  const { off } = settings;
  const ways = waysOn(id, off).map(ids => ({ ids,
    others: ids.filter(i => i !== id && off.includes(i)).map(nameOf) }));
  let way = ways[0];
  if (ways.some(w => w.others.length)) {
    way = await ask({ title: `Turn on ${nameOf(id)}?`, text: [ways.length > 1
      ? `${needsText(id)} ${ways.length === 2 ? 'Both' : 'All of them'} are turned off.`
      : `It needs ${listed(way.others)}, which ${way.others.length === 1 ? 'is' : 'are'} ` +
        'turned off.'],
    buttons: ways.map(w => ({ label: `Turn on ${listed(w.others)} too`, value: w })) });
    if (!way) return;
  }
  const after = settings.off.filter(i => !way.ids.includes(i));
  const back = FEATURES.filter(f => !enabled(f.id) && isOn(f.id, after)).map(f => f.id);
  settings.off = after;
  persist();
  if (session && back.includes('transfer'))
    for (let port = 0; port < session.ports; port++) await restoreCart(port);
  if (session && back.includes('cheats')) await loadCheats();
  await applyFeatures();
  status(`Turned on: ${listed(back.map(nameOf))}.`, 'ok');
}

// Closes, unplugs or stops whatever is in use of these. Returns false if a
// game stays because its save couldn't be stored.
async function letGo(gone) {
  if (session?.features.some(f => gone.includes(f))) {
    if (!await closeGame()) return false;
    gameClosed();
  }
  if (!session) return true;
  const linked = session.link && ['link', ...session.link.features];
  if (linked?.some(f => gone.includes(f)) && !await unlinkGame()) return false;
  if (gone.includes('printer')) unplugPrinter();
  if (gone.includes('transfer'))
    for (let port = 0; port < LINKED; port++) if (!await removeCart(port)) return false;
  if (gone.includes('cheats') && session.cheats) {
    session.cheats.engine.set([]);
    session.cheats = null;
    clearCheatForm();
    renderCheats();
  }
  return true;
}

// Asks whether to delete this data for good, with a button that exports it.
async function confirmDelete(id, data) {
  const name = nameOf(id);
  const copy = async () => {
    try {
      // Read again in full: `data` may hold packed states.
      const now = dataOf(id, await everything.read());
      download(await writeBackup(now, null), `cartcade-${id}.zip`);
      $('ask-note').textContent = `Exported as cartcade-${id}.zip. Check that it is in your ` +
        'downloads before you delete anything. Import backup puts it back.';
    } catch (err) { $('ask-note').textContent = `It couldn't be exported: ${err.message}`; }
  };
  return ask({ title: `Delete the data of ${name}?`, text: [
    `${listed(storedText(data))} will be deleted from this browser, and its settings go back to ` +
      'the defaults. This can\'t be undone.',
    data.unsure > 0 && `The cheats of ${counted(data.unsure, 'game')} stay, because they may be ` +
      `for ${id === 'fds' ? 'the NES' : 'the Famicom Disk System'}.`,
    'Your game files, and BIOS files on your computer, are not touched.',
  ], buttons: [{ label: 'Export a copy', run: copy },
    { label: 'Delete for good', value: true, danger: true }] });
}

// Deletes what is stored for one of them, and its games from those played
// lately.
async function deleteData(id) {
  await everything.remove(dataOf(id, await everything.read(true)));
  const kindOf = r => lib.folders.find(f => f.name === r.folder)?.games
    .find(g => g.path === r.path)?.kind ?? systemForFile(r.name)?.id ?? '';
  recent.keep(r => !featuresOfName(kindOf(r), r.name).includes(id));
}

// Shows on the page what the settings are now, after they were changed some
// other way than there: a game's own came or went, or some went back to the
// defaults.
function showSettings() {
  for (const [id, key] of [['filter', 'filter'], ['handheld-filter', 'handheldFilter'],
    ['tv-cable', 'tvCable'], ['audio-filter', 'audioFilter'], ['overclock', 'overclock'],
    ['run-ahead', 'runAhead'], ['nes-region', 'nesRegion'], ['vb-view', 'vbView'],
    ['vb-color', 'vbColor'], ['gw-view', 'gwView']]) {
    const menu = $(id);
    menu.value = String(settings[key]);
    if (menu.selectedIndex < 0) menu.selectedIndex = 0;
  }
  for (const [id, key] of [['integer-scale', 'integerScale'], ['trim-edges', 'trimEdges'],
    ['ghosting', 'ghosting'], ['nes-edges', 'nesEdges'], ['disk-auto', 'diskAuto'],
    ['scope-turbo', 'scopeTurbo']]) $(id).checked = settings[key];
  $('gb-model').value = String(gbModel());
  $('vb-color').disabled = !!VB_VIEWS[settings.vbView]?.includes('glasses');
  audio.setFilter(settings.audioFilter);
}

// ------------------------------------------------- settings of single games
// The checkboxes, one for each group of settings the running game can have of
// its own, and the line that says which it has.
function renderOwn() {
  const system = session?.core.info.system_id, own = session?.record?.own ?? {};
  $('own-none').hidden = !!session?.record;
  $('own-none').textContent = session ? 'The browser\'s storage can\'t be read, so nothing can ' +
    'be kept for this game.' : 'Load a game to choose.';
  $('own-list').replaceChildren(...(session?.record ? OWN_GROUPS : [])
    .filter(g => keysOf(g, system).length).map(g => {
      const label = document.createElement('label'), box = document.createElement('input');
      box.type = 'checkbox';
      box.checked = !!own[g.id];
      box.dataset.own = g.id;
      box.onchange = () => {
        box.checked = !!own[g.id];           // changes once the question is answered
        (own[g.id] ? shareGroup(g.id) : ownTheGroup(g.id)).catch(fail);
      };
      label.append(box, ` ${g.name}`);
      const li = document.createElement('li');
      li.append(label);
      return li;
    }));
  const on = OWN_GROUPS.filter(g => own[g.id]).map(g => g.name.toLowerCase());
  $('own-note').textContent = on.length ? `Only for this game: ${listed(on)}. Changes to these ` +
    'don\'t reach other games.' : '';
}

// Makes a group the running game's own, starting from what it is now.
async function ownTheGroup(id) {
  const s = session, system = s.core.info.system_id, now = takeGroup(id, settings, system);
  if (held) takeOff(settings, held);
  s.record.own = { ...s.record.own, [id]: now };
  held = takeOwn(settings, s.record, system);
  persist();
  renderOwn();
  status(`${ownGroup(id).name}: what you change now is kept for this game only.`, 'ok');
}

// Lets the game use the shared settings of a group again. Asks first where
// that changes any.
async function shareGroup(id) {
  const s = session, system = s.core.info.system_id, { name } = ownGroup(id);
  const mine = JSON.stringify(takeGroup(id, settings, system));
  if (mine !== JSON.stringify(takeGroup(id, shared(), system)) && !await ask({
    title: `${name}: use the shared settings again?`,
    text: ['What you set for this game alone is forgotten.'],
    buttons: [{ label: 'Use the shared ones', value: true }] })) return;
  if (s !== session) return;
  const model = gbModel(), region = settings.nesRegion;
  takeOff(settings, held);
  const { [id]: _, ...rest } = s.record.own;
  s.record.own = rest;
  held = takeOwn(settings, s.record, system);
  persist();
  await storeRecord();
  showSettings();
  chooseScreen();
  applyScreen();
  applyCrop();
  applyChannelVolumes();
  renderChannels();
  s.core.setOverclock(settings.overclock);
  s.link?.core.setOverclock(settings.overclock);
  s.core.setView(settings.vbView, parseInt(settings.vbColor, 16));
  applyAccessory();
  renderControls();
  renderOwn();
  await redrawGw();
  status(`${name}: this game uses the shared settings again.` +
    (model !== gbModel() || region !== settings.nesRegion ? ' Press Power cycle to restart it on ' +
      'that console; save in the game first.' : ''), 'ok');
}

// The same for one that is already off.
async function deleteKept(id) {
  if (loading) return;
  loading = true;
  try {
    if (!await confirmDelete(id, dataOf(id, await everything.read(true)))) return;
    await deleteData(id);
    forgetSettings(id, settings, DEFAULTS);
    showSettings();
    persist();
    await applyFeatures();
    status(`The data of ${nameOf(id)} was deleted.`, 'ok');
  } finally { loading = false; }
}

// ------------------------------------------------------- saved games
// What is stored for each game, under System, with a button to delete each
// part of it. storedGames.chosen: the keys of the games that are ticked.
const storedGames = { chosen: new Set(), drawn: 0, open: new Set() };

// Everything stored, game by game: [{ key, name, system, parts }]. parts:
// [{ label, what, data, busy }], where `data` is what to delete, as
// everything.remove takes it, or `record` the fields that go back to nothing.
// busy: it can't go while the game runs, as it would be written again.
function gamesStored(all) {
  const found = new Map(), date = ms => new Date(ms).toLocaleString();
  const running = new Set(session ? [session.gameKey,
    ...session.carts.filter(Boolean).map(c => c.key)] : []);
  const game = (key, name) => {
    if (!found.has(key)) found.set(key, { key, name: '', system: key.split(':')[0], parts: [] });
    const g = found.get(key);
    g.name ||= name ?? '';
    return g;
  };
  const add = (g, part) => { if (part.what) g.parts.push(part); };
  for (const [key, r] of all.saves) add(game(key, r.name), { label: 'Game save',
    what: r.updated ? date(r.updated) : 'stored', busy: running.has(key),
    data: { saves: [[key]], states: [[`${key}:slot${LAST}`]] } });
  for (const [key, r] of [...all.states].sort(([a], [b]) => (a < b ? -1 : 1))) {
    const [, of, slot] = /^(.*):slot(\d+)$/.exec(key);
    add(game(of, r.name), { label: slotName(+slot), what: date(r.created), thumb: r.thumb,
      data: { states: [[key]] } });
  }
  for (const [key, list] of all.cheats) if (list.length)
    add(game(key), { label: 'Cheats', what: counted(list.length, 'cheat'), busy: running.has(key),
      data: { cheats: [[key]] } });
  for (const [key, r] of all.games) {
    const own = OWN_GROUPS.filter(o => r.own?.[o.id]).map(o => o.name.toLowerCase());
    add(game(key, r.name), { label: 'Its own settings', what: listed(own), record: 'own',
      busy: running.has(key) });
    add(game(key, r.name), { label: 'Time played', what: timeText(r.seconds), record: 'seconds' });
  }
  return [...found.values()].filter(g => g.parts.length).map(g => ({ ...g,
    name: g.name || `A game without a name (${g.key.split(':')[1].slice(0, 8)})` }))
    .filter(g => featuresOfName(/\.fds$/i.test(g.name) ? 'fds' : g.system, g.name).every(enabled))
    .sort((a, b) => a.name.localeCompare(b.name, undefined, { sensitivity: 'base',
      numeric: true }));
}

// Draws the list. Only while it is open, as it reads the whole storage.
async function renderStored() {
  if (!$('stored').open) return;
  const turn = ++storedGames.drawn, { chosen, open } = storedGames;
  let list;
  try { list = gamesStored(await everything.read(true)); }
  catch (err) { $('stored-note').textContent = err.message; return; }
  if (turn !== storedGames.drawn) return;
  for (const key of chosen) if (!list.some(g => g.key === key)) chosen.delete(key);
  const el = (tag, props, ...inside) => {
    const e = Object.assign(document.createElement(tag), props);
    e.append(...inside);
    return e;
  };
  const words = $('stored-search').value.trim().toLowerCase().split(/\s+/);
  const shown = list.filter(g => words.every(w => g.name.toLowerCase().includes(w)));
  const showChosen = () => {
    $('stored-delete').disabled = !chosen.size;
    $('stored-delete').textContent = chosen.size
      ? `Delete ${counted(chosen.size, 'game')}'s data…` : 'Delete the ticked…';
  };
  $('stored-list').replaceChildren(...shown.map(g => {
    const { title, tags } = splitName(g.name);
    const tick = el('input', { type: 'checkbox', checked: chosen.has(g.key) });
    tick.setAttribute('aria-label', `Choose ${title}`);
    tick.onchange = () => {
      if (tick.checked) chosen.add(g.key); else chosen.delete(g.key);
      showChosen();
    };
    const parts = g.parts.map(p => {
      const button = el('button', { textContent: 'Delete…', disabled: !!p.busy,
        title: p.busy ? 'Close the game first' : '' });
      button.setAttribute('aria-label', `Delete ${p.label} of ${title}`);
      button.onclick = () => deleteStored([{ ...g, parts: [p] }]).catch(fail);
      return el('li', {}, ...(p.thumb ? [el('img', { src: p.thumb, alt: '' })] : []),
        el('span', {}, p.label, el('span', { className: 'hint', textContent: p.what })), button);
    });
    const box = el('details', { open: open.has(g.key) }, el('summary', {}, title, ' ',
      el('span', { className: 'hint', textContent: [KIND_SHORT[g.system], tags]
        .filter(Boolean).join(' ') })), el('ul', {}, ...parts));
    box.ontoggle = () => { if (box.open) open.add(g.key); else open.delete(g.key); };
    return el('li', {}, tick, box);
  }));
  $('stored-note').textContent = !list.length ? 'Nothing is stored for any game yet.'
    : shown.length ? '' : 'No games match.';
  $('stored-time').disabled = !list.some(g => g.parts.some(p => p.record === 'seconds'));
  $('stored-stars').disabled = !settings.favorites.length;
  showChosen();
}

// Asks, then deletes these parts of these games.
async function deleteStored(list) {
  const busy = list.filter(g => g.parts.some(p => p.busy)).map(g => g.name);
  if (busy.length) {
    status(`Nothing was deleted: ${listed(busy)} is running. Close it first.`, 'error');
    return;
  }
  const one = list.length === 1 ? list[0] : null, parts = list.flatMap(g => g.parts);
  const saved = parts.filter(p => p.data?.saves).length;
  const yes = await ask({ title: one ? `Delete from ${splitName(one.name).title}?`
    : `Delete the data of ${list.length} games?`, text: [
    one ? `${listed(one.parts.map(p => p.label))} will be deleted from this browser.`
      : `Their ${listed([...new Set(parts.map(p => p.label.replace(/^Slot \d+$/, 'save states')
        .toLowerCase()))])} will be deleted from this browser.`,
    one && saved && one.parts.length === 1 && 'Last played goes with it, as it holds that save ' +
      'too. States in the slots stay.',
    'This can\'t be undone. Export everything, under Backup, makes a copy first. Your game files ' +
      'are not touched.',
  ], buttons: [{ label: 'Delete', value: true, danger: true }] });
  if (!yes) return;
  const gone = nothing();
  for (const { data = {} } of parts)
    for (const [store, keys] of Object.entries(data)) gone[store].push(...keys);
  await everything.remove(gone);
  for (const g of list) for (const p of g.parts) if (p.record) await forgetRecord(g.key, p.record);
  storedGames.chosen.clear();
  status(`Deleted: ${one ? `${listed(one.parts.map(p => p.label))} of ${one.name}`
    : `the data of ${list.length} games`}.`, 'ok');
  refreshSlots();
  await renderStored();
}

// A game's time played starts again at nothing ('seconds'), or it goes by the
// shared settings again ('own').
async function forgetRecord(key, what) {
  const empty = { seconds: 0, own: {} }[what];
  if (key === session?.gameKey && session.record) {
    session.record[what] = empty;
    await storeRecord();
    return;
  }
  const record = await games.get(key);
  if (record) await games.put(key, { ...record, [what]: empty });
}

$('stored').addEventListener('toggle', renderStored);
$('stored-search').oninput = renderStored;
$('stored-delete').onclick = async () => {
  try {
    const all = gamesStored(await everything.read(true));
    await deleteStored(all.filter(g => storedGames.chosen.has(g.key)));
  } catch (err) { fail(err); }
};
$('stored-time').onclick = async () => {
  if (!await ask({ title: 'Clear the time played of every game?',
    text: ['Saves, save states and everything else stay. This can\'t be undone.'],
    buttons: [{ label: 'Clear', value: true, danger: true }] })) return;
  try {
    for (const [key] of (await everything.read(true)).games) await forgetRecord(key, 'seconds');
    lib.played.clear();
    status('Time played starts again at nothing.', 'ok');
  } catch (err) { fail(err); }
  renderStored();
};
$('stored-stars').onclick = async () => {
  if (!await ask({ title: `Clear all ${counted(settings.favorites.length, 'favorite')}?`,
    text: ['The games stay in the library. This can\'t be undone.'],
    buttons: [{ label: 'Clear', value: true, danger: true }] })) return;
  settings.favorites = [];
  persist();
  if (!$('library').hidden) renderLibrary();
  renderStored();
  status('There are no favorites now.', 'ok');
};

// ---- start ----

// A list from a newer version may name something this one doesn't have.
settings.off = settings.off.filter(id => FEATURES.some(f => f.id === id));
initSettingsUi();
applyFeatures();
refreshSlots();
updateUi();
// What was kept from earlier visits is tested once at the start, and what
// can't be used any more is cleared.
const biosReady = checkBiosFiles();
Promise.all([biosReady, loadLibrary()]).then(([badBios, badFolders]) => {
  const notes = [];
  try {
    const note = sessionStorage.getItem(NOTE_KEY);
    if (note) { notes.push(note); sessionStorage.removeItem(NOTE_KEY); }
  } catch { /* storage unavailable */ }
  if (badFolders.length)
    notes.push(`Taken out of the library, because this browser can't read ` +
      `${badFolders.length === 1 ? 'it' : 'them'} any more: ${badFolders.join(', ')}. Add ` +
      `${badFolders.length === 1 ? 'the folder' : 'the folders'} again to play; your saves are ` +
      `kept.`);
  if (badBios.length)
    notes.push(`BIOS files removed, because they no longer work: ${badBios.join(', ')}. Add them ` +
      `again to use them.`);
  if (notes.length) status(notes.join(' '), badFolders.length || badBios.length ? 'info' : 'ok');
});
