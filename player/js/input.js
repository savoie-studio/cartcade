// input.js — keyboard and controllers (USB or Bluetooth: the browser's
// Gamepad API sees both the same way), mapped onto the shared virtual pad.
//
// A binding is a string: "key:<KeyboardEvent.code>", "btn:<index>" or
// "axis:<index>:<+|->". Mappings are stored per device and per system:
//   settings.mappings[deviceKey][systemId] = { A: [bindings], ... }

export const BUTTONS = ['UP', 'DOWN', 'LEFT', 'RIGHT', 'A', 'B', 'X', 'Y', 'L', 'R',
  'START', 'SELECT',
  // The Nintendo 64's C buttons (the Virtual Boy's right D-pad) and stick.
  // The stick's four directions go to the game as an amount (Input.stick),
  // not as buttons.
  'CUP', 'CDOWN', 'CLEFT', 'CRIGHT', 'STICKUP', 'STICKDOWN', 'STICKLEFT', 'STICKRIGHT'];
export const STICK_BITS = 0xF0000;
const BUTTON_LABELS = {
  UP: 'Up', DOWN: 'Down', LEFT: 'Left', RIGHT: 'Right', A: 'A', B: 'B', X: 'X', Y: 'Y',
  L: 'L', R: 'R', START: 'Start', SELECT: 'Select',
  CUP: 'C up', CDOWN: 'C down', CLEFT: 'C left', CRIGHT: 'C right',
  STICKUP: 'Stick up', STICKDOWN: 'Stick down', STICKLEFT: 'Stick left', STICKRIGHT: 'Stick right',
};
const N64_LABELS = { UP: 'D-pad up', DOWN: 'D-pad down', LEFT: 'D-pad left', RIGHT: 'D-pad right',
  X: 'Z' };
const VB_LABELS = { UP: 'Left pad up', DOWN: 'Left pad down', LEFT: 'Left pad left',
  RIGHT: 'Left pad right', CUP: 'Right pad up', CDOWN: 'Right pad down', CLEFT: 'Right pad left',
  CRIGHT: 'Right pad right' };
// Games with a button for each thumb use A for the right one; those with two
// for each have the right hand's on X and B.
const GW_LABELS = { UP: 'Up (left hand)', DOWN: 'Down (left hand)', A: 'Action, or right button',
  B: 'Action, or down (right hand)', X: 'Up (right hand)', CUP: 'Up (right hand)',
  CDOWN: 'Down (right hand)', START: 'Game A', SELECT: 'Game B', L: 'Time', R: 'Alarm' };
// Shaking the Pokémon Mini is a button here.
const PM_LABELS = { R: 'C', L: 'Shake', SELECT: 'Power' };
const OWN_LABELS = { n64: N64_LABELS, vb: VB_LABELS, gw: GW_LABELS, pm: PM_LABELS };
export function buttonLabel(name, systemId) {
  const own = OWN_LABELS[systemId] ?? {};
  return own[name] ?? BUTTON_LABELS[name];
}
const DIRECTIONS = BUTTONS.slice(0, 4);
const START_SELECT = 1 << BUTTONS.indexOf('START') | 1 << BUTTONS.indexOf('SELECT');
// The buttons many games restart on. Some want them all down together for a
// quarter of a second, which is hard on a controller where they are far apart.
// So when all four have been down within RESTART_WITHIN frames of each other,
// the game gets them held for RESTART_HOLD frames.
const RESTARTS = [['A', 'B'], ['L', 'R']].map(pair =>
  pair.reduce((mask, name) => mask | 1 << BUTTONS.indexOf(name), START_SELECT));
const RESTART_WITHIN = 8, RESTART_HOLD = 45;
const AXIS_THRESHOLD = 0.5;
const STICK_DEAD_ZONE = 0.12;

export const KEYBOARD = 'keyboard';

const DEFAULT_KEYBOARD = {
  UP: ['key:ArrowUp'], DOWN: ['key:ArrowDown'], LEFT: ['key:ArrowLeft'], RIGHT: ['key:ArrowRight'],
  A: ['key:KeyX'], B: ['key:KeyZ'], X: ['key:KeyS'], Y: ['key:KeyA'],
  L: ['key:KeyQ'], R: ['key:KeyW'], START: ['key:Enter'], SELECT: ['key:ShiftRight'],
};

// For controllers the browser reports with the "standard" layout. Face
// buttons are mapped by position, Nintendo style: right = A, bottom = B,
// top = X, left = Y. The left stick also drives the D-pad.
const DEFAULT_GAMEPAD = {
  UP: ['btn:12', 'axis:1:-'], DOWN: ['btn:13', 'axis:1:+'],
  LEFT: ['btn:14', 'axis:0:-'], RIGHT: ['btn:15', 'axis:0:+'],
  A: ['btn:1'], B: ['btn:0'], X: ['btn:3'], Y: ['btn:2'],
  L: ['btn:4'], R: ['btn:5'], START: ['btn:9'], SELECT: ['btn:8'],
};

// The Nintendo 64's arrow keys are the stick, as most of its games steer
// with it. On a controller the right stick is the C buttons.
const N64_KEYBOARD = {
  STICKUP: ['key:ArrowUp'], STICKDOWN: ['key:ArrowDown'], STICKLEFT: ['key:ArrowLeft'],
  STICKRIGHT: ['key:ArrowRight'],
  UP: ['key:KeyT'], DOWN: ['key:KeyG'], LEFT: ['key:KeyF'], RIGHT: ['key:KeyH'],
  CUP: ['key:KeyI'], CDOWN: ['key:KeyK'], CLEFT: ['key:KeyJ'], CRIGHT: ['key:KeyL'],
  A: ['key:KeyX'], B: ['key:KeyZ'], X: ['key:KeyS'], L: ['key:KeyQ'], R: ['key:KeyW'],
  START: ['key:Enter'],
};
const N64_GAMEPAD = {
  STICKUP: ['axis:1:-'], STICKDOWN: ['axis:1:+'], STICKLEFT: ['axis:0:-'], STICKRIGHT: ['axis:0:+'],
  UP: ['btn:12'], DOWN: ['btn:13'], LEFT: ['btn:14'], RIGHT: ['btn:15'],
  CUP: ['axis:3:-', 'btn:3'], CDOWN: ['axis:3:+'], CLEFT: ['axis:2:-', 'btn:2'],
  CRIGHT: ['axis:2:+'],
  A: ['btn:1'], B: ['btn:0'], X: ['btn:6', 'btn:7'], L: ['btn:4'], R: ['btn:5'], START: ['btn:9'],
};

// The Virtual Boy's right D-pad is on the C buttons' keys and the right stick.
const VB_RIGHT_KEYS = Object.fromEntries(['CUP', 'CDOWN', 'CLEFT', 'CRIGHT']
  .map(name => [name, N64_KEYBOARD[name]]));
const VB_GAMEPAD = { ...DEFAULT_GAMEPAD, X: [], Y: [],
  CUP: ['axis:3:-'], CDOWN: ['axis:3:+'], CLEFT: ['axis:2:-'], CRIGHT: ['axis:2:+'],
  L: ['btn:4', 'btn:6'], R: ['btn:5', 'btn:7'] };
// On a Game & Watch only up and down of these are used.
const GW_KEYBOARD = { ...DEFAULT_KEYBOARD, CUP: ['key:KeyI'], CDOWN: ['key:KeyK'] };
const GW_GAMEPAD = { ...DEFAULT_GAMEPAD, CUP: ['axis:3:-'], CDOWN: ['axis:3:+'] };
// The Pokémon Mini's C is on its right shoulder.
const PM_KEYBOARD = { ...DEFAULT_KEYBOARD, R: ['key:KeyW', 'key:KeyC'] };
const PM_GAMEPAD = { ...DEFAULT_GAMEPAD, X: [], Y: [], L: ['btn:4', 'btn:6', 'btn:3'],
  R: ['btn:5', 'btn:7', 'btn:2'] };
const OWN_DEFAULTS = {
  n64: [N64_KEYBOARD, N64_GAMEPAD],
  vb: [{ ...DEFAULT_KEYBOARD, ...VB_RIGHT_KEYS }, VB_GAMEPAD],
  gw: [GW_KEYBOARD, GW_GAMEPAD],
  pm: [PM_KEYBOARD, PM_GAMEPAD],
};

export function padKey(pad) { return 'pad:' + pad.id; }

// Names for a controller's buttons in the browser's "standard" layout
// (others show as numbers). Face buttons are named by position.
const PAD_BUTTON_NAMES = ['Bottom face', 'Right face', 'Left face', 'Top face',
  'L', 'R', 'ZL', 'ZR', 'Select', 'Start', 'Left stick press', 'Right stick press',
  'D-pad ↑', 'D-pad ↓', 'D-pad ←', 'D-pad →', 'Home'];
export function describePadButton(i) { return PAD_BUTTON_NAMES[i] ?? `Button ${i}`; }

// A shortcut runs a player action. It has an optional keyboard combination
// (key codes, all held, run when the last goes down) and an optional
// controller combination (button numbers on any controller, all held).
//   { keys: ['ShiftLeft', 'F5'] | null, pad: [8, 5] | null, run }

// Whether two combinations hold the same keys, in any order.
const same = (a, b) => a.length === b.length && a.every(x => b.includes(x));

// The buttons autofire is offered for, where a system has them.
export const RAPID_BUTTONS = ['A', 'B', 'X', 'Y', 'L', 'R'];

// A fresh copy of the buttons a keyboard or controller starts with.
export function defaultMapping(deviceKey, systemId) {
  const [keys, pad] = OWN_DEFAULTS[systemId] ?? [DEFAULT_KEYBOARD, DEFAULT_GAMEPAD];
  return structuredClone(deviceKey === KEYBOARD ? keys : pad);
}

// How far the stick is pushed, from the push toward each side (0 to 1): the
// numbers a Nintendo 64 controller gives, 80 straight along an axis and 70
// on both when held into a corner of its eight-sided gate.
export function stickValue(up, down, left, right) {
  const x = right - left, y = up - down, far = Math.hypot(x, y);
  if (far <= STICK_DEAD_ZONE) return { x: 0, y: 0 };
  const push = (Math.min(1, far) - STICK_DEAD_ZONE) / (1 - STICK_DEAD_ZONE);
  const big = Math.max(Math.abs(x), Math.abs(y)) / far,
    small = Math.min(Math.abs(x), Math.abs(y)) / far;
  const reach = push * 560 / (7 * big + small) / far;
  return { x: Math.round(x * reach), y: Math.round(y * reach) };
}

// A binding such as 'key:KeyX', 'btn:0' or 'axis:1:-' in words, for the
// settings.
export function describeBinding(b) {
  const [kind, a, dir] = b.split(':');
  if (kind === 'key') {
    const arrows = { ArrowUp: '↑', ArrowDown: '↓', ArrowLeft: '←', ArrowRight: '→' };
    if (arrows[a]) return arrows[a];
    const side = /^(Shift|Control|Alt|Meta)(Left|Right)$/.exec(a);
    if (side) return `${side[2]} ${side[1]}`;
    return a.replace(/^Key/, '').replace(/^Digit/, '');
  }
  if (kind === 'btn') return `Button ${a}`;
  if (kind === 'axis') return `Stick axis ${a}${dir}`;
  return b;
}

export class Input {
  constructor(settings, onChange) {
    this.settings = settings;            // settings.mappings is read and written
    this.settings.mappings ??= {};
    this.onChange = onChange;            // called after a mapping changes
    this.keys = new Set();               // keys held for the game
    // keys pressed since the last frame, even if already let go
    this.tapped = new Set();
    this.recent = this.tapped;           // those that count for this frame
    this.held = new Set();               // every key held, for shortcuts
    this.capture = null;                 // { resolve, baseline } or a combination capture
    this.shortcuts = [];                 // see above
    this.restarts = [];                  // for each port, see #holdRestart
    this.rapidFor = [];                  // for each port, see repeat
    this.padDown = new Set();            // "pad index:shortcut index" combinations held
    // After a menu, the controllers do nothing until all their buttons are up,
    // so the press that chose something there isn't a press in the game.
    this.waitForRelease = false;
    // What is pressed on the screen (touch.js), by name, what was tapped there
    // since the last frame, and the stick there, up and right positive.
    this.touch = { held: new Set(), tapped: new Set(), x: 0, y: 0 };
    this.onDevice = null;                // called when a key or a controller plays
    window.addEventListener('keydown', ev => this.#keydown(ev));
    window.addEventListener('keyup', ev => this.#keyup(ev));
    window.addEventListener('blur', () => {
      this.keys.clear();
      this.tapped.clear();
      this.held.clear();
    });
    window.addEventListener('gamepadconnected', () => this.onChange?.());
    window.addEventListener('gamepaddisconnected', () => this.onChange?.());
  }

  // True when the focused control uses this key itself, so the game must
  // not take it. Each control claims only the keys it uses: after clicking
  // a button, the arrow keys still steer the game.
  static uiWantsKey(t, code) {
    if (!(t instanceof HTMLElement)) return false;
    if (t.isContentEditable || t.tagName === 'TEXTAREA' || t.tagName === 'SELECT') return true;
    const press = code === 'Enter' || code === 'NumpadEnter' || code === 'Space';
    if (t.tagName === 'INPUT') {
      if (t.type === 'range') return /^(Arrow|Page|Home$|End$)/.test(code);
      if (t.type === 'checkbox' || t.type === 'radio' || t.type === 'button' || t.type === 'file')
        return press;
      return true;  // text, number and other typing fields
    }
    if (t.tagName === 'BUTTON' || t.tagName === 'SUMMARY' || t.tagName === 'A') return press;
    return false;
  }

  // Whether the key is being typed into a field.
  #typing(ev) {
    const t = ev.target;
    return t instanceof HTMLElement && (t.isContentEditable ||
        /^(INPUT|TEXTAREA|SELECT)$/.test(t.tagName) &&
        !['range', 'checkbox', 'radio', 'button'].includes(t.type));
  }

  #keyup(ev) {
    this.keys.delete(ev.code);
    this.held.delete(ev.code);
    const c = this.capture;
    if (c?.combo === 'key') {
      ev.preventDefault();
      c.down.delete(ev.code);
      if (!c.down.size && c.set.length) { this.capture = null; c.resolve(c.set); }
    }
  }

  // The keyboard shortcut this key completes: the one with the most keys,
  // so Shift+F5 wins over F5.
  #keyShortcut(code) {
    let best = null;
    for (const sc of this.shortcuts) {
      if (!sc.keys?.includes(code) || !sc.keys.every(k => this.held.has(k))) continue;
      if (!best || sc.keys.length > best.keys.length) best = sc;
    }
    return best;
  }

  #keydown(ev) {
    const c = this.capture;
    if (c?.combo === 'key') {
      // Recording a keyboard combination: every key pressed until all are
      // let go. Escape alone cancels.
      ev.preventDefault();
      if (ev.repeat) return;
      if (ev.code === 'Escape' && !c.set.length) { this.capture = null; c.resolve(null); return; }
      c.down.add(ev.code);
      if (!c.set.includes(ev.code) && c.set.length < 4) c.set.push(ev.code);
      return;
    }
    if (c?.combo === 'pad') {
      ev.preventDefault();
      if (ev.code === 'Escape') { this.capture = null; c.resolve(null); }
      return;
    }
    if (this.capture) {
      // While a controller is being mapped, keys only cancel (Escape): a key
      // binding on a controller's mapping could never be pressed.
      ev.preventDefault();
      if (ev.code !== 'Escape' && this.capture.deviceKey !== KEYBOARD) return;
      const done = this.capture.resolve;
      this.capture = null;
      done(ev.code === 'Escape' ? null : 'key:' + ev.code);
      return;
    }
    if (this.#typing(ev)) return;
    this.held.add(ev.code);
    const sc = this.#keyShortcut(ev.code);
    if (sc) {
      if (!this.hotkeysOn) return;   // no game: leave the key to the browser
      ev.preventDefault();
      if (!ev.repeat) sc.run(ev);
      return;
    }
    if (!this.active || Input.uiWantsKey(ev.target, ev.code)) return;
    // A key held since before the game could take it isn't a press for it.
    if (ev.repeat && !this.keys.has(ev.code)) {
      if (this.#isMappedKey(ev.code)) ev.preventDefault();
      return;
    }
    if (this.#isMappedKey(ev.code)) ev.preventDefault();
    this.keys.add(ev.code);
    this.tapped.add(ev.code);
  }

  // Keys held for the game that no button uses, so they are free for tilt.
  freeKeys() { return new Set([...this.keys].filter(k => !this.#isMappedKey(k))); }

  #isMappedKey(code) {
    const m = this.mappingFor(KEYBOARD, this.systemId);
    return Object.values(m).some(list => list.includes('key:' + code));
  }

  // The connected controllers, in the browser's order.
  pads() {
    return Array.from(navigator.getGamepads?.() || []).filter(Boolean);
  }

  // True when this device uses the built-in defaults for the system and the
  // browser doesn't report the controller's layout, so they may be wrong.
  layoutUnknown(deviceKey, systemId) {
    if (deviceKey === KEYBOARD || this.settings.mappings[deviceKey]?.[systemId]) return false;
    const pad = this.pads().find(p => padKey(p) === deviceKey);
    return !!pad && pad.mapping !== 'standard';
  }

  // The user's own mapping for a device and system, else the default one.
  mappingFor(deviceKey, systemId) {
    const per = this.settings.mappings[deviceKey];
    return per?.[systemId] ?? defaultMapping(deviceKey, systemId);
  }

  setBinding(deviceKey, systemId, button, bindings) {
    const per = (this.settings.mappings[deviceKey] ??= {});
    const m = (per[systemId] ??= this.mappingFor(deviceKey, systemId));
    m[button] = bindings;
    this.onChange?.();
  }

  resetMapping(deviceKey, systemId) {
    if (this.settings.mappings[deviceKey]) delete this.settings.mappings[deviceKey][systemId];
    this.onChange?.();
  }

  // Whether a binding is pressed. `pad` is null for the keyboard; `held` has
  // the buttons a shortcut is using.
  #pressed(binding, pad, held) {
    const [kind, a, dir] = binding.split(':');
    if (kind === 'key') return !pad && (this.keys.has(a) || this.recent.has(a));
    if (!pad) return false;
    if (kind === 'btn') return !!pad.buttons[+a]?.pressed && !held?.has(+a);
    if (kind === 'axis') {
      const v = pad.axes[+a] ?? 0;
      return dir === '-' ? v < -AXIS_THRESHOLD : v > AXIS_THRESHOLD;
    }
    return false;
  }

  // Like #pressed, but how far: a stick's own position, 1 for a button.
  #push(binding, pad, held) {
    const [kind, a, dir] = binding.split(':');
    if (kind !== 'axis' || !pad) return this.#pressed(binding, pad, held) ? 1 : 0;
    return Math.max(0, (pad.axes[+a] ?? 0) * (dir === '-' ? -1 : 1));
  }

  // The stick for a port, { x, y } with right and up positive: the first
  // controller's (port 1), or the keyboard's when that is left alone.
  stick(systemId, port) {
    if (this.capture || !this.active) return { x: 0, y: 0 };
    const read = (key, pad) => {
      const m = this.mappingFor(key, systemId), held = pad && this.#shortcutButtons(pad);
      return stickValue(...['STICKUP', 'STICKDOWN', 'STICKLEFT', 'STICKRIGHT']
        .map(name => Math.max(0, ...(m[name] || []).map(b => this.#push(b, pad, held)))));
    };
    const pad = this.waitForRelease ? null : this.pads()[port];
    const own = pad ? read(padKey(pad), pad) : { x: 0, y: 0 };
    if (port || own.x || own.y) return own;
    const { x, y } = this.touch;
    if (x || y) return stickValue(Math.max(0, y), Math.max(0, -y), Math.max(0, -x), Math.max(0, x));
    return read(KEYBOARD, null);
  }

  // A device's pressed buttons as bits, in the order of BUTTONS.
  #mask(mapping, pad, held) {
    let mask = 0;
    BUTTONS.forEach((name, bit) => {
      if ((mapping[name] || []).some(b => this.#pressed(b, pad, held))) mask |= 1 << bit;
    });
    // Many games restart on A+B+Start+Select (or L+R+Start+Select), but only
    // if no direction is held. Reaching for those buttons easily nudges the
    // stick, so it doesn't steer while Start and Select are both held. The
    // D-pad still does, as on the console.
    if (pad && (mask & START_SELECT) === START_SELECT) {
      DIRECTIONS.forEach((name, bit) => {
        const buttons = (mapping[name] || []).filter(b => !b.startsWith('axis:'));
        if (!buttons.some(b => this.#pressed(b, pad, held))) mask &= ~(1 << bit);
      });
    }
    return mask;
  }

  // Buttons of this controller that belong to a controller shortcut held
  // right now: they don't reach the game while it is held.
  #shortcutButtons(pad) {
    const out = new Set();
    for (const sc of this.shortcuts)
      if (sc.pad?.length && sc.pad.every(b => pad.buttons[b]?.pressed))
        sc.pad.forEach(b => out.add(b));
    return out;
  }

  // Runs controller shortcuts whose buttons have just all gone down. Called
  // once a screen refresh, paused or not. A combination held inside a
  // larger one that also just completed doesn't run (Select+R, not R).
  pollShortcuts() {
    if (this.capture || !this.hotkeysOn) { this.padDown.clear(); return; }
    this.pads().forEach((pad, p) => {
      const now = [];
      this.shortcuts.forEach((sc, i) => {
        const key = `${p}:${i}`;
        if (sc.pad?.length && sc.pad.every(b => pad.buttons[b]?.pressed)) {
          if (!this.padDown.has(key)) now.push(sc);
          this.padDown.add(key);
        } else this.padDown.delete(key);
      });
      for (const sc of now)
        if (!now.some(o => o !== sc && o.pad.length > sc.pad.length &&
          sc.pad.every(b => o.pad.includes(b)))) sc.run();
    });
  }

  // The buttons held on any controller, named as on a Super Nintendo one: what
  // a menu goes by. Someone who swapped A and B there has them swapped here.
  menuButtons() {
    const out = new Set();
    for (const pad of this.pads()) {
      const m = this.mappingFor(padKey(pad), 'snes');
      for (const name of BUTTONS)
        if ((m[name] || []).some(b => this.#pressed(b, pad, null))) out.add(name);
    }
    return out;
  }

  // Takes what is pressed on the screen's buttons.
  setTouch(names, x, y) {
    for (const n of names) if (!this.touch.held.has(n)) this.touch.tapped.add(n);
    Object.assign(this.touch, { held: names, x, y });
  }

  // Masks for each port. The keyboard and the first controller drive port
  // 1; the second controller drives port 2, and so on.
  // A key tapped between two frames counts as held for
  // one, or it would be lost.
  poll(systemId, ports) {
    this.recent = this.tapped;
    this.tapped = new Set();
    const out = new Array(ports).fill(0);
    if (this.capture) { this.#pollCapture(); this.restarts = []; return out; }
    if (!this.active) { this.restarts = []; return out; }
    out[0] |= this.#mask(this.mappingFor(KEYBOARD, systemId), null);
    if (this.waitForRelease) this.waitForRelease = this.menuButtons().size > 0;
    if (!this.waitForRelease) this.pads().forEach((pad, i) => {
      if (i < ports)
        out[i] |= this.#mask(this.mappingFor(padKey(pad), systemId), pad,
          this.#shortcutButtons(pad));
    });
    if (out[0]) this.onDevice?.();
    // A tap shorter than a frame counts for one, as with keys.
    BUTTONS.forEach((name, bit) => {
      if (this.touch.held.has(name) || this.touch.tapped.has(name)) out[0] |= 1 << bit;
    });
    this.touch.tapped.clear();
    return out.map((mask, port) => this.#holdRestart(port, mask));
  }

  // Autofire: presses the chosen buttons again and again while they are held.
  // Each counts from when it went down, so the first press comes at once. rapid:
  // { buttons: [names], frames: how many a press lasts, and the gap after it }.
  // Not with Start and Select held, which would spoil a restart (RESTARTS).
  repeat(masks, rapid) {
    return masks.map((mask, port) => {
      const down = (this.rapidFor[port] ??= {});
      for (const name of rapid.buttons) {
        const bit = 1 << BUTTONS.indexOf(name);
        if (!(mask & bit)) { down[name] = 0; continue; }
        const at = down[name] ?? 0;
        down[name] = at + 1;
        if ((mask & START_SELECT) !== START_SELECT && Math.floor(at / rapid.frames) % 2)
          mask &= ~bit;
      }
      return mask;
    });
  }

  // See RESTARTS. A direction held on the D-pad stops it, as on the console.
  #holdRestart(port, mask) {
    const r = (this.restarts[port] ??= { ages: BUTTONS.map(() => Infinity), held: 0, left: 0 });
    r.ages = r.ages.map((age, bit) => (mask >> bit & 1 ? 0 : age + 1));
    if (r.left) { r.left--; return r.held; }
    const all = RESTARTS.find(set =>
      r.ages.every((age, bit) => !(set >> bit & 1) || age < RESTART_WITHIN));
    if (!all) { r.held = 0; return mask; }
    if (mask & 15 || r.held === all) return mask;    // once for each press
    r.held = all;
    r.left = RESTART_HOLD - 1;
    return all;
  }

  // Waits for the next key, controller button or stick push on the given
  // device. Resolves to a binding, or null if cancelled with Escape.
  captureNext(deviceKey) {
    this.cancelCapture();
    return new Promise(resolve => {
      const pad = this.pads().find(p => padKey(p) === deviceKey);
      this.capture = {
        resolve, deviceKey,
        baseline: pad ? this.#snapshot(pad) : null,
      };
      if (deviceKey !== KEYBOARD) this.#startCapturePolling();
    });
  }

  // Records a combination for a shortcut: every key ('key') or controller
  // button ('pad', any controller) pressed until all are let go, up to
  // four. Resolves to key codes or button numbers, or null if cancelled.
  captureCombo(kind) {
    this.cancelCapture();
    return new Promise(resolve => {
      const c = { combo: kind, resolve, set: [], down: new Set(), baseline: null };
      this.capture = c;
      if (kind !== 'pad') return;
      const tick = () => {
        if (this.capture !== c) return;
        const pressed = new Set();
        this.pads().forEach((pad, p) => pad.buttons.forEach((b, i) => {
          if (b.pressed) pressed.add(`${p}:${i}`);
        }));
        // Buttons already held when recording began count only once let go.
        c.baseline ??= new Set(pressed);
        for (const k of [...c.baseline]) if (!pressed.has(k)) c.baseline.delete(k);
        for (const k of pressed) {
          const b = +k.split(':')[1];
          if (!c.baseline.has(k) && !c.set.includes(b) && c.set.length < 4) c.set.push(b);
        }
        const anyDown = c.set.some(b => [...pressed].some(k => +k.split(':')[1] === b));
        if (c.set.length && !anyDown) { this.capture = null; resolve(c.set); return; }
        requestAnimationFrame(tick);
      };
      requestAnimationFrame(tick);
    });
  }

  static sameCombo(a, b) { return !!a && !!b && same(a, b); }

  cancelCapture() {
    if (this.capture) { const r = this.capture.resolve; this.capture = null; r(null); }
  }

  #startCapturePolling() {
    const tick = () => {
      if (!this.capture) return;
      this.#pollCapture();
      if (this.capture) requestAnimationFrame(tick);
    };
    requestAnimationFrame(tick);
  }

  // What is pressed or pushed on a controller now, to tell what is new later.
  #snapshot(pad) {
    return {
      buttons: pad.buttons.map(b => b.pressed),
      axes: pad.axes.map(v => (v < -AXIS_THRESHOLD ? -1 : v > AXIS_THRESHOLD ? 1 : 0)),
    };
  }

  // Takes the first input that wasn't already held when the capture began.
  #pollCapture() {
    const c = this.capture;
    if (!c || c.combo || c.deviceKey === KEYBOARD) return;
    const pad = this.pads().find(p => padKey(p) === c.deviceKey);
    if (!pad) return;
    const now = this.#snapshot(pad);
    c.baseline ??= now;
    let found = null;
    now.buttons.forEach((p, i) => {
      if (!found && p && !c.baseline.buttons[i]) found = `btn:${i}`;
    });
    now.axes.forEach((d, i) => {
      if (!found && d && d !== c.baseline.axes[i]) found = `axis:${i}:${d < 0 ? '-' : '+'}`;
    });
    // Let go of a held input so it can be captured next time.
    now.buttons.forEach((p, i) => { if (!p) c.baseline.buttons[i] = false; });
    now.axes.forEach((d, i) => { if (!d) c.baseline.axes[i] = 0; });
    if (found) { this.capture = null; c.resolve(found); }
  }
}
