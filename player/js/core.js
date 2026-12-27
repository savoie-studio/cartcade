// core.js — loads a system core (WebAssembly) and wraps the core contract
// described in cores/common/emu_core.h.

// The fields of EmuInfo in emu_core.h, in order: 32 bits each, some of them
// pointers to text.
const INFO_FIELDS = ['api_version', 'info_size', 'system_id', 'system_name',
  'core_version', 'extensions', 'max_width', 'max_height', 'fps_num', 'fps_den',
  'par_num', 'par_den', 'audio_rate', 'buttons', 'ports', 'bios'];
const STRING_FIELDS = ['system_id', 'system_name', 'core_version', 'extensions'];
export const API_VERSION = 1;
export const BIOS = { NONE: 0, OPTIONAL: 1, REQUIRED: 2 };

const CARD_BYTES = 2912;    // the longest strip of dots on an e-Reader card

const modules = new Map(); // url -> Promise<WebAssembly.Module>

// ---- tags on save states ----

// The player tags every save state it stores or exports with the game it
// was made from, so a state can't be loaded into a different game of the
// same system (the core's header only names the system). The tag is a
// 'GAME' chunk in the state container's own layout (see
// docs/CORE_INTERFACE.md) holding the game's SHA-256 as 64 hex characters.
// Cores never see it: stateForGame() removes it before a load.
const STATE_HEADER = 20;
const GAME_TAG = 'GAME', TIME_TAG = 'TIME';
const ascii = (b, at, n) => String.fromCharCode(...b.subarray(at, at + n));
const u32 = (b, at) => (b[at] | b[at + 1] << 8 | b[at + 2] << 16 | b[at + 3] << 24) >>> 0;

// `time` (ms) is when the state was made, for a cartridge clock to catch up
// from. It goes in a 'TIME' chunk of the same kind.
export function tagState(bytes, gameHash, time) {
  let out = bytes;
  const add = (tag, data) => {
    const next = new Uint8Array(out.length + 8 + data.length + ((4 - (data.length & 3)) & 3));
    next.set(out);
    next.set(new TextEncoder().encode(tag), out.length);
    new DataView(next.buffer).setUint32(out.length + 4, data.length, true);
    next.set(data, out.length + 8);
    out = next;
  };
  add(GAME_TAG, new TextEncoder().encode(gameHash));
  if (time) add(TIME_TAG, new Uint8Array(new Float64Array([time]).buffer));
  return out;
}

// Splits a state into the core's bytes, the game tag and the time (null if
// untagged, as in states made before tagging). Anything malformed is passed
// through unchanged for the core to reject.
export function untagState(bytes) {
  let game = null, time = null;
  if (bytes.length < STATE_HEADER || ascii(bytes, 0, 4) !== 'MEMS') return { bytes, game, time };
  for (let pos = STATE_HEADER; pos + 8 <= bytes.length;) {
    const len = u32(bytes, pos + 4);
    const next = pos + 8 + len + ((4 - (len & 3)) & 3);
    if (next > bytes.length) break;
    const tag = ascii(bytes, pos, 4);
    if ((tag === GAME_TAG && game === null) || (tag === TIME_TAG && len === 8 && time === null)) {
      const out = new Uint8Array(bytes.length - (next - pos));
      out.set(bytes.subarray(0, pos));
      out.set(bytes.subarray(next), pos);
      if (tag === GAME_TAG) game = ascii(bytes, pos + 8, len);
      else time = new DataView(bytes.buffer, bytes.byteOffset + pos + 8, 8).getFloat64(0, true);
      bytes = out;
      continue;
    }
    pos = next;
  }
  return { bytes, game, time };
}

// The bytes to load for the game with this hash; throws if the state is
// tagged with another game. Untagged states are allowed.
export function stateForGame(bytes, gameHash) {
  const { bytes: raw, game } = untagState(bytes);
  if (game !== null && game !== gameHash)
    throw new Error('This save state was made with a different game, so it was not loaded.');
  return raw;
}

// ---- the core ----

// Fetches and compiles a core the first time; later games use it again.
function compile(url) {
  if (!modules.has(url)) {
    modules.set(url, fetch(url).then(r => {
      if (!r.ok) throw new Error(`Could not load core ${url} (${r.status})`);
      return r.arrayBuffer();
    }).then(b => WebAssembly.compile(b)).catch(err => {
      modules.delete(url);
      throw err;
    }));
  }
  return modules.get(url);
}

// What emu_set_device can put in a controller port (see emu_common.h).
export const DEVICE = { PAD: 0, GUN: 1, MOUSE: 2, MORE_PADS: 3, PADDLE: 4 };

export class Core {
  // A new instance for every game: cores never unload or free memory.
  static async create(url) {
    const module = await compile(url);
    const instance = await WebAssembly.instantiate(module, {});
    // Cores that link the C library (wasm32-wasi reactors) must run their
    // initializer once before anything else.
    instance.exports._initialize?.();
    return new Core(instance.exports);
  }

  constructor(exports) {
    this.e = exports;
    this.info = this.#readInfo();
    if (this.info.api_version !== API_VERSION)
      throw new Error(`Core uses interface version ${this.info.api_version}; this player needs ` +
        `${API_VERSION}.`);
    this.fps = this.info.fps_num / this.info.fps_den;
    this.channels = [];
    for (let i = 0; i < this.e.emu_audio_channel_count(); i++)
      this.channels.push(this.#str(this.e.emu_audio_channel_name(i)));
  }

  // Views must be made fresh each time: memory can grow and detach them.
  #bytes(ptr, len) { return new Uint8Array(this.e.memory.buffer, ptr, len); }

  // Text in the core's memory, up to its closing zero.
  #str(ptr) {
    const b = new Uint8Array(this.e.memory.buffer, ptr);
    let end = 0;
    while (b[end]) end++;
    return new TextDecoder().decode(b.subarray(0, end));
  }

  #readInfo() {
    const p = this.e.emu_info();
    const v = new DataView(this.e.memory.buffer, p, INFO_FIELDS.length * 4);
    const info = {};
    INFO_FIELDS.forEach((name, i) => { info[name] = v.getUint32(i * 4, true); });
    for (const s of STRING_FIELDS) info[s] = this.#str(info[s]);
    info.extensions = info.extensions.split(',');
    return info;
  }

  error() { return this.#str(this.e.emu_error()); }

  // Turns a failure code into an Error with the core's own words.
  #check(rc, what) {
    if (rc < 0) throw new Error(`${what}: ${this.error() || 'error ' + rc}`);
  }

  // Returns what the core recognized the file as, where it says (a core
  // that takes several chip files names each), or ''.
  loadBios(bytes) {
    const ptr = this.e.emu_bios_buffer(bytes.length);
    if (!ptr) throw new Error(this.error() || 'This system does not take a BIOS.');
    this.#bytes(ptr, bytes.length).set(bytes);
    this.#check(this.e.emu_load_bios(bytes.length), 'BIOS rejected');
    return this.e.emu_bios_label ? this.#str(this.e.emu_bios_label()) : '';
  }

  // Gives the core a game and starts it; throws with the core's own reason if
  // it won't run.
  loadRom(bytes) {
    const ptr = this.e.emu_rom_buffer(bytes.length);
    if (!ptr) throw new Error(this.error() || 'Not enough memory for this game.');
    this.#bytes(ptr, bytes.length).set(bytes);
    this.#check(this.e.emu_load_rom(bytes.length), 'Game rejected');
    // A core may set the frame rate from the game (a PAL Super Nintendo
    // game runs at 50 frames a second).
    this.#readSpeed();
  }

  #readSpeed() {
    this.info = this.#readInfo();
    this.fps = this.info.fps_num / this.info.fps_den;
  }

  reset(hard) {
    this.e.emu_reset(hard ? 1 : 0);
    if (hard) this.#readSpeed();
  }
  setInput(port, buttons) {
    if (!port) this.pad = buttons;
    this.e.emu_set_input(port, buttons >>> 0);
  }
  // An analog stick, where the core has one: -80 to 80, right and up positive.
  setStick(port, x, y) { this.e.emu_set_stick?.(port, x, y); }
  // What a port holds (the Nintendo 64): 0 nothing, 1 a controller, 2 one
  // with a Controller Pak (port 1 only), 3 one with a Rumble Pak, 4 one
  // with a Transfer Pak.
  hasPaks() { return !!this.e.emu_set_accessory; }
  setAccessory(port, kind) { this.e.emu_set_accessory?.(port, kind); }
  // The Game Boy cartridge in a port's Transfer Pak: null takes it out. Its
  // save is laid out as the Game Boy core's, and kept by the page.
  setGbCart(port, rom) {
    if (rom) {
      const at = this.e.emu_gb_cart_buffer(port, rom.length);
      if (!at) throw new Error(this.error());
      this.#bytes(at, rom.length).set(rom);
    }
    if (this.e.emu_gb_cart_load(port, rom?.length ?? 0)) throw new Error(this.error());
  }
  gbCartSaveSize(port) { return this.e.emu_gb_cart_save_size(port); }
  gbCartSave(port) {
    return this.#bytes(this.e.emu_gb_cart_save(port), this.gbCartSaveSize(port)).slice();
  }
  setGbCartSave(port, bytes) {
    this.#bytes(this.e.emu_gb_cart_save(port), this.gbCartSaveSize(port)).set(bytes);
  }
  advanceGbCart(port, seconds) {
    return !!this.e.emu_gb_cart_advance(port,
      Math.max(0, Math.min(0xFFFFFFFF, Math.floor(seconds))));
  }
  // What is in a controller port, where the core has more than pads (a
  // DEVICE), and the one the game loaded is made for.
  setDevice(port, kind) { this.e.emu_set_device?.(port, kind); }
  wantedDevice() { return this.e.emu_wanted_device?.() ?? 0; }
  // x, y in the core's output pixels (-1: pointing away from the picture);
  // for a mouse, how far it moved.
  setPointer(x, y, buttons) { this.e.emu_set_pointer?.(x | 0, y | 0, buttons >>> 0); }
  runFrame() { this.e.emu_run_frame(); }
  // Runs frames that never happened, for a look at the picture they end
  // with: show() is called there, and then the machine is put back. The
  // state stays in the core's own buffer, which running doesn't touch.
  peekAhead(frames, beforeEach, show) {
    const size = this.e.emu_state_save();
    if (!size) throw new Error(`Could not look ahead: ${this.error()}`);
    try {
      for (let i = 0; i < frames; i++) { beforeEach(); this.runFrame(); }
      show();
    } finally { this.#check(this.e.emu_state_load(size), 'Could not look ahead'); }
  }

  // The last picture as RGBA bytes. They live in the core's memory, so the next
  // frame overwrites them.
  video() {
    const width = this.e.emu_video_width(), height = this.e.emu_video_height();
    const pitch = this.e.emu_video_pitch();
    // An interlaced picture has twice the lines in the same space.
    const interlaced = !!this.e.emu_video_interlaced?.();
    return { width, height, pitch, interlaced,
      data: this.#bytes(this.e.emu_video_buffer(), pitch * height) };
  }

  audio() {
    const frames = this.e.emu_audio_frames();
    return new Int16Array(this.e.memory.buffer, this.e.emu_audio_buffer(), frames * 2);
  }

  setChannelVolume(index, volume) { this.e.emu_audio_channel_volume(index, Math.round(volume)); }

  // Percent of the console's CPU time each frame (100 = as the console);
  // a core without the option ignores it.
  setOverclock(percent) { this.e.emu_set_overclock?.(percent); }

  // Which console to be, where one core covers several (the Game Boy's: 0
  // the one the game was made for, 1 Game Boy, 2 Color, 3 Advance). Takes
  // effect when a game is loaded or power cycled.
  setModel(which) { this.e.emu_set_model?.(which); }
  // 60 or 50 Hz console (the NES), from the next load or power cycle: 0 as
  // the game's file says, 1 American or Japanese, 2 European.
  setRegion(which) { this.e.emu_set_region?.(which); }

  // How the Virtual Boy's two pictures are shown (VB_VIEWS in systems.js)
  // and in what color, 0xRRGGBB. The picture changes at once.
  setView(which, color) { this.e.emu_set_view?.(which, color); }

  // A Game & Watch's picture, made by gw.js. It may change at any time.
  setPicture(bytes) {
    const ptr = this.e.emu_picture_buffer(bytes.length);
    if (!ptr) throw new Error('Not enough memory for the picture.');
    this.#bytes(ptr, bytes.length).set(bytes);
    this.#check(this.e.emu_load_picture(bytes.length), 'Picture rejected');
  }

  // The Famicom Disk System's disks. Sides are numbered from 0 and -1 is an
  // empty drive. With `on`, the side a game asks for goes in by itself.
  diskSides() { return this.e.emu_disk_sides?.() ?? 0; }
  diskSide() { return this.e.emu_disk_side(); }
  setDisk(side) { this.e.emu_set_disk(side); }
  setDiskAuto(on) { this.e.emu_set_disk_auto?.(on ? 1 : 0); }

  // The link cable, for link.js (see docs/CORE_INTERFACE.md).
  hasLink() { return !!this.e.emu_link_plug; }
  linkPlug(end) { this.e.emu_link_plug(end); }
  linkTime() { return this.e.emu_link_time(); }
  linkSlice() { return this.e.emu_link_slice(); }
  linkRun(time) { return this.e.emu_link_run(time); }
  linkBits() { return this.e.emu_link_bits(); }
  linkSent() { return this.e.emu_link_sent(); }
  linkAnswer(bits, value) { return this.e.emu_link_answer(bits, value); }
  linkFinish(value) { this.e.emu_link_finish(value); }
  linkLines() { return this.e.emu_link_lines(); }
  linkSee(lines) { this.e.emu_link_see(lines); }

  // What cheats.js needs of the game's memory, or null where the core has
  // no cheats: the RAM blocks to search, and reading, writing and patching.
  cheatMemory() {
    const { e } = this;
    if (!e.emu_ram_find) return null;
    const mem = {
      ram: addr => e.emu_ram_find(addr) >>> 0,
      bytes: () => new Uint8Array(e.memory.buffer),
      patchRom: (addr, value, compare) => e.emu_rom_patch(addr, value, compare),
      unpatchRom: () => e.emu_rom_unpatch(),
      blocks: () => Array.from({ length: e.emu_ram_count() },
          (_, i) => ({ address: e.emu_ram_address(i) >>> 0, size: e.emu_ram_size(i) })),
    };
    // A big-endian console: values are read and written high byte first, and
    // the core may keep the byte at offset i of a block at i ^ swap.
    mem.swap = e.emu_ram_swapped?.() ?? 0;
    if (this.info.system_id === 'n64') mem.big = mem.aligned = true;
    if (this.info.system_id === 'vb') mem.aligned = true;
    if (this.info.system_id === 'gba') {
      mem.aligned = true;
      // KEYINPUT, for codes that wait for a button: 0 is pressed. The bits
      // are A B Select Start Right Left Up Down R L.
      mem.keys = () => [4, 5, 11, 10, 3, 2, 0, 1, 9, 8]
          .reduce((v, from, to) => v & ~(((this.pad ?? 0) >> from & 1) << to), 0x3FF);
    }
    return mem;
  }

  // The game's save: the memory a cartridge keeps without power.
  saveRamSize() { return this.e.emu_save_ram_size(); }
  saveRam() {
    const n = this.saveRamSize();
    return n ? this.#bytes(this.e.emu_save_ram(), n).slice() : null;
  }
  setSaveRam(bytes) {
    const n = this.saveRamSize();
    if (bytes.length !== n) throw new Error(`Save is ${bytes.length} bytes; this game uses ${n}.`);
    this.#bytes(this.e.emu_save_ram(), n).set(bytes);
  }

  // Unusual hardware in the cartridge (see extras.js).
  extras() {
    const bits = this.e.emu_cart_extras?.() ?? 0;
    return { tilt: !!(bits & 1), gyro: !!(bits & 2), rumble: !!(bits & 4), camera: !!(bits & 8),
      light: !!(bits & 16), cards: !!(bits & 32) };
  }
  // 1024 is one g: positive x with the left side down, positive y with the
  // top down. spin: turning like a wheel, clockwise positive.
  setTilt(x, y, spin) { this.e.emu_set_tilt(Math.round(x), Math.round(y), Math.round(spin)); }
  setLight(level) { this.e.emu_set_light(level); }
  // port matters where controllers hold the motors (the Nintendo 64).
  rumble(port = 0) {
    return this.e.emu_port_rumble ? this.e.emu_port_rumble(port) : port ? 0 : this.e.emu_rumble();
  }
  // What the camera's sensor sees: 128 x 112 shades, 0 black.
  cameraPixels() { return this.#bytes(this.e.emu_camera_buffer(), 128 * 112); }

  // The e-Reader's cards: puts a strip of dots in the slot. Returns whether
  // it is one, from its size.
  scanCard(bytes) {
    if (bytes.length > CARD_BYTES) return false;
    this.#bytes(this.e.emu_card_buffer(), bytes.length).set(bytes);
    return !!this.e.emu_card_scan(bytes.length);
  }
  // Whether the reader's camera is on, whether a card is in the slot, and
  // whether the last one was seen to its end.
  cardReader() {
    const state = this.e.emu_card_state();
    return { filming: !!(state & 1), busy: !!(state & 2), whole: !!(state & 4) };
  }

  // Moves a cartridge's clock on by time the game wasn't running. Returns
  // whether this cartridge has a clock.
  advanceClock(seconds) {
    return !!this.e.emu_advance_clock?.(Math.max(0, Math.min(0xFFFFFFFF, Math.round(seconds))));
  }
  // On, the cartridge's clock leaves its time to advanceClock (fast forward).
  holdClock(on) { this.e.emu_hold_clock?.(on ? 1 : 0); }
  // Whether the save ends with the clock's time in the layout Game Boy
  // emulators share (other clock cartridges answer 2).
  hasClockFooter() { return this.info.system_id === 'gb' && this.e.emu_advance_clock?.(0) === 1; }

  // The whole machine, as emu_common.h describes.
  saveState() {
    const len = this.e.emu_state_save();
    if (!len) throw new Error(`Could not save state: ${this.error()}`);
    return this.#bytes(this.e.emu_state_buffer(), len).slice();
  }
  loadState(bytes) {
    if (bytes.length > this.e.emu_state_max_size())
      throw new Error('Save state is too large for this core.');
    this.#bytes(this.e.emu_state_buffer(), bytes.length).set(bytes);
    this.#check(this.e.emu_state_load(bytes.length), 'Could not load state');
  }
}
