// accessories.js — what can be in a console's controller ports besides its
// pads, and the mouse that works most of it.
import { DEVICE } from './core.js';

const MOUSE_NOTE = 'Click the picture to hand your mouse to the game, and press Esc to get it ' +
  'back. Both buttons work.';

// Each system's choices, by the name kept in the settings: the menu's label,
// what goes in which port, how the mouse works it (`mouse`), a note, and the
// feature it belongs to (features.js). The first choice, 'auto', goes by the
// game and the controllers connected.
export const ACCESSORIES = {
  nes: {
    pad: { label: 'Controller', ports: [0, 0] },
    gun: { feature: 'guns', label: 'Zapper (mouse)', ports: [0, DEVICE.GUN], mouse: 'gun',
      note: 'Aim with the mouse over the picture and click to shoot. A second controller works ' +
        'along with it.' },
    paddle: { feature: 'paddle', label: 'Arkanoid paddle (mouse)',
      ports: [0, DEVICE.PADDLE], mouse: 'paddle',
      note: 'Move the mouse left and right to steer, and click to fire.' },
    more: { feature: 'multitap', label: 'Four Score (four players)', ports: [0, DEVICE.MORE_PADS],
      note: 'For games for three or four players. Each needs a controller of their own; the ' +
        'keyboard shares player 1\'s.' },
  },
  snes: {
    pad: { label: 'Controller', ports: [0, 0] },
    gun: { feature: 'guns', label: 'Super Scope (mouse)', ports: [0, DEVICE.GUN], mouse: 'scope',
      note: 'Aim with the mouse over the picture. Left button: Fire. Right button: Cursor. ' +
        'Middle button, or Shift with the left button: Pause. The game\'s own aim test lines the ' +
        'sight up.' },
    mouse: { feature: 'mouse', label: 'Mouse in port 1', ports: [DEVICE.MOUSE, 0], mouse: 'mouse',
      note: `${MOUSE_NOTE} The keyboard and first controller move to port 2.` },
    mouse2: { feature: 'mouse', label: 'Mouse in port 2', ports: [0, DEVICE.MOUSE], mouse: 'mouse',
      note: MOUSE_NOTE },
    more: { feature: 'multitap', label: 'Multitap (up to five players)',
      ports: [0, DEVICE.MORE_PADS],
      note: 'For games for three or more players. Each needs a controller of their own; the ' +
        'keyboard shares player 1\'s. Most browsers see four controllers at most.' },
  },
};

// The accessory in use: the one chosen, or with 'auto' the one the game is
// made for, else the adapter once a third controller is connected. `on` says
// whether a feature is on.
export function accessoryFor(systemId, choice, wanted, pads, on = () => true) {
  const all = ACCESSORIES[systemId];
  if (!all) return 'pad';
  const usable = Object.keys(all).filter(k => k === 'pad' || on(all[k].feature));
  if (usable.includes(choice)) return choice;
  const own = usable.find(k => wanted && all[k].ports.includes(wanted));
  return own ?? (pads >= 3 && usable.includes('more') ? 'more' : 'pad');
}

// A real Zapper's trigger only makes contact for a moment, and games shoot as
// it lets go: frames it is held, and frames the aim stays for a finger that
// has left the screen (games look for the light a little later).
const PULL_FRAMES = 3, STAY_FRAMES = 20;

// The mouse, or a finger, as a gun, a paddle or the console's own mouse.
export class Pointer {
  constructor(screen, video) {
    this.screen = screen;
    this.video = video;
    this.kind = '';
    this.#clear();
    screen.addEventListener('pointermove', ev => this.#moved(ev));
    screen.addEventListener('pointerleave', () => { this.gone = true; });
    screen.addEventListener('pointerdown', ev => this.#pressed(ev));
    screen.addEventListener('pointerup', ev => this.#released(ev));
    screen.addEventListener('pointercancel', () => { this.buttons = 0; });
    screen.addEventListener('contextmenu', ev => { if (this.kind) ev.preventDefault(); });
    document.addEventListener('pointerlockchange', () => {
      if (this.#held()) this.free = false; else this.buttons = 0;
    });
  }

  #clear() {
    this.x = this.y = -1;
    this.dx = this.dy = 0;       // moved and not yet sent
    this.buttons = 0;            // held now
    this.tapped = 0;             // pressed since the last frame
    this.pull = this.stay = 0;   // frames left (see above)
    this.gone = false;           // off the picture
    this.free = false;           // the browser won't hand the mouse over
  }

  use(kind) {
    if (kind === this.kind) return;
    this.kind = kind;
    this.#clear();
    this.screen.classList.toggle('aiming', !!kind);
    if (kind !== 'mouse') this.release();
  }

  // Gives the mouse back to the computer.
  release() { if (this.#held()) document.exitPointerLock(); }
  #held() { return document.pointerLockElement === this.screen; }

  #moved(ev) {
    if (!this.kind) return;
    if (this.kind === 'mouse') {
      if (!this.#held() && !this.free) return;
      const scale = this.video.dotsPerPixel();
      this.dx += ev.movementX * scale.x;
      this.dy += ev.movementY * scale.y;
      return;
    }
    const p = this.video.toPicture(ev.clientX, ev.clientY, this.kind === 'paddle');
    this.x = p ? p.x : -1;
    this.y = p ? p.y : -1;
    this.gone = false;
  }

  // Left 1, right 2, and for the Super Scope the middle one, or Shift, 8.
  #bit(ev) {
    if (ev.button === 2) return 2;
    return this.kind === 'scope' && (ev.button === 1 || ev.shiftKey) ? 8 : 1;
  }

  #pressed(ev) {
    if (!this.kind) return;
    ev.preventDefault();
    if (this.kind === 'mouse' && !this.#held()) {
      // Browsers can refuse, such as for a second after Esc. Then the mouse
      // moves the game's while it is over the picture, and the next click asks
      // again. The click that hands the mouse over isn't the game's.
      const refused = () => { this.free = true; };
      if (this.screen.requestPointerLock) this.screen.requestPointerLock()?.catch(refused);
      else refused();
      if (!this.free) return;
    }
    this.#moved(ev);
    const bit = this.#bit(ev);
    this.buttons |= bit;
    this.tapped |= bit;
    if (bit === 1) this.pull = PULL_FRAMES;
    this.stay = STAY_FRAMES;
    if (!this.#held()) this.screen.setPointerCapture?.(ev.pointerId);
  }

  #released(ev) {
    // Shift may have been let go first.
    this.buttons &= ev.button === 2 ? ~2 : ev.button === 1 ? ~8 : ~(1 | 8);
  }

  // Tells the core where things are, before each frame.
  frame(core, turbo) {
    if (!this.kind) return;
    const pressed = this.buttons | this.tapped;
    this.tapped = 0;
    if (this.stay) this.stay--;
    if (this.kind === 'mouse') {
      const dx = Math.trunc(this.dx), dy = Math.trunc(this.dy);
      this.dx -= dx;
      this.dy -= dy;
      core.setPointer(dx, dy, pressed);
      return;
    }
    if (this.kind === 'paddle') { core.setPointer(this.x, this.y, pressed & 1); return; }
    const away = this.gone && !this.stay, x = away ? -1 : this.x, y = away ? -1 : this.y;
    if (this.kind === 'gun') core.setPointer(x, y, this.pull ? 1 : 0);
    else core.setPointer(x, y, pressed | (turbo ? 4 : 0));
    if (this.pull) this.pull--;
  }
}
