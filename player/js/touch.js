// touch.js — the buttons on the screen, for a phone or a tablet. They are the
// running system's own: a Game Boy game gets A and B, a Super Nintendo game
// all of its buttons, a Nintendo 64 game the stick and the C buttons too.
//
// A thumb doesn't have to hit a button exactly. Each finger presses the button
// nearest to it, and both when it lies between two, so one thumb can hold B to
// run and roll onto A to jump. A finger that began on the D-pad or the stick
// goes on steering wherever it slides.

const REACH = 1.4;            // how far around a button counts, in its own size
const BOTH = 1.35;            // the second nearest counts too up to this much farther away
const PAD_MIDDLE = 0.16;      // the middle of the D-pad that presses nothing
const DIAGONAL = 0.42;        // how far off an axis is a diagonal

const PAD_NAMES = new Set(['UP', 'DOWN', 'LEFT', 'RIGHT']);
const LABEL = { START: 'Start', SELECT: 'Select',
  CUP: '▲', CDOWN: '▼', CLEFT: '◀', CRIGHT: '▶' };
const OWN_LABEL = {
  gw: { START: 'Game A', SELECT: 'Game B', L: 'Time', R: 'Alarm' },
  pm: { SELECT: 'Power', L: 'Shake', R: 'C' },
};
const SPOKEN = { CUP: 'C up', CDOWN: 'C down', CLEFT: 'C left', CRIGHT: 'C right' };

// The directions of the D-pad under a point, from its middle, in half-widths.
export function padDirections(x, y) {
  const far = Math.hypot(x, y), out = [];
  if (far < PAD_MIDDLE) return out;
  if (Math.abs(x) > DIAGONAL * Math.abs(y)) out.push(x < 0 ? 'LEFT' : 'RIGHT');
  if (Math.abs(y) > DIAGONAL * Math.abs(x)) out.push(y < 0 ? 'UP' : 'DOWN');
  return out;
}

// The buttons a finger at x, y presses. boxes: [{ name, x, y (the middle), w,
// h, round }].
export function buttonsAt(x, y, boxes) {
  const near = boxes.map(b => {
    const dx = Math.abs(x - b.x) / (b.w / 2), dy = Math.abs(y - b.y) / (b.h / 2);
    return { b, d: b.round ? Math.hypot(dx, dy) : Math.max(dx, dy) };
  }).filter(n => n.d <= REACH).sort((a, b) => a.d - b.d);
  if (!near.length) return [];
  const [first, second] = near;
  const both = second && first.b.round && second.b.round && first.d > 0.6 &&
    second.d <= first.d * BOTH;
  return both ? [first.b.name, second.b.name] : [first.b.name];
}

export class TouchPad {
  // input: gets what is pressed (Input.setTouch).
  constructor(root, input) {
    this.root = root;
    this.input = input;
    this.fingers = new Map();            // pointer id -> { kind, names, x, y }
    this.made = '';
    root.addEventListener('pointerdown', ev => this.#down(ev));
    root.addEventListener('pointermove', ev => this.#move(ev));
    for (const type of ['pointerup', 'pointercancel', 'lostpointercapture'])
      root.addEventListener(type, ev => this.#up(ev));
    root.addEventListener('contextmenu', ev => ev.preventDefault());
  }

  // Makes the buttons a system has. names: those of input.js.
  build(systemId, names) {
    const key = systemId + names.join();
    if (key === this.made) return;
    this.made = key;
    this.release();
    const has = n => names.includes(n), n64 = systemId === 'n64',
      vb = systemId === 'vb';
    const button = (name, className) => {
      const el = document.createElement('div');
      el.className = `tp-button ${className} tp-${name.toLowerCase()}`;
      el.dataset.button = name;
      el.textContent = n64 && name === 'X' ? 'Z'
        : OWN_LABEL[systemId]?.[name] ?? LABEL[name] ?? name;
      if (SPOKEN[name]) el.setAttribute('aria-label', SPOKEN[name]);
      return el;
    };
    const group = (className, ...children) => {
      const el = document.createElement('div');
      el.className = className;
      el.append(...children.filter(Boolean));
      return el;
    };
    const some = (list, className) => list.filter(has).map(n => button(n, className));
    const pad = () => group('tp-dpad', group('tp-bar'), group('tp-bar tp-across'));
    this.dpad = pad();
    this.rightPad = vb ? pad() : null;   // stands for the C buttons
    this.knob = group('tp-knob');
    this.stick = has('STICKUP') ? group('tp-stick', this.knob) : null;
    const face = some(['A', 'B', ...(n64 ? [] : ['X', 'Y'])], 'tp-round');
    const left = group('tp-side tp-left', group('tp-top', ...some(['L', ...(n64 ? ['X'] : [])],
      'tp-wide')), this.stick, this.dpad, ...some(['SELECT'], 'tp-small'));
    const right = group('tp-side tp-right', group('tp-top', ...some(['R'], 'tp-wide')),
      n64 && group('tp-c', ...some(['CUP', 'CDOWN', 'CLEFT', 'CRIGHT'], 'tp-round tp-little')),
      this.rightPad, group(face.length > 2 ? 'tp-face tp-four' : 'tp-face', ...face),
      ...some(['START'], 'tp-small'));
    this.root.classList.toggle('tp-n64', n64 || vb);
    this.root.replaceChildren(left, right);
  }

  // Lets everything go: when a menu opens or the buttons are hidden.
  release() {
    this.fingers.clear();
    this.#send();
  }

  #down(ev) {
    ev.preventDefault();
    this.root.setPointerCapture?.(ev.pointerId);
    const inside = el => {
      if (!el) return false;
      const r = el.getBoundingClientRect(), slack = r.width * 0.12;
      return ev.clientX > r.left - slack && ev.clientX < r.right + slack &&
        ev.clientY > r.top - slack && ev.clientY < r.bottom + slack;
    };
    const kind = ['stick', 'dpad', 'rightPad'].find(k => inside(this[k])) ?? 'buttons';
    this.fingers.set(ev.pointerId, { kind, names: [], x: 0, y: 0 });
    this.#move(ev);
  }

  #move(ev) {
    const f = this.fingers.get(ev.pointerId);
    if (!f) return;
    if (f.kind === 'buttons') {
      const boxes = [...this.root.querySelectorAll('.tp-button')].map(el => {
        const r = el.getBoundingClientRect();
        return { name: el.dataset.button, x: r.left + r.width / 2, y: r.top + r.height / 2,
          w: r.width, h: r.height, round: el.classList.contains('tp-round') };
      });
      f.names = buttonsAt(ev.clientX, ev.clientY, boxes);
    } else {
      const r = this[f.kind].getBoundingClientRect();
      const x = (ev.clientX - r.left) / r.width * 2 - 1,
        y = (ev.clientY - r.top) / r.height * 2 - 1;
      if (f.kind === 'dpad') f.names = padDirections(x, y);
      else if (f.kind === 'rightPad') f.names = padDirections(x, y).map(n => 'C' + n);
      else { const far = Math.max(1, Math.hypot(x, y)); f.x = x / far; f.y = y / far; }
    }
    this.#send();
  }

  #up(ev) { if (this.fingers.delete(ev.pointerId)) this.#send(); }

  // Tells the game what all fingers press together, and shows it.
  #send() {
    const all = [...this.fingers.values()], names = new Set(all.flatMap(f => f.names));
    const stick = all.find(f => f.kind === 'stick') ?? { x: 0, y: 0 };
    this.input.setTouch(names, stick.x, -stick.y);
    for (const el of this.root.querySelectorAll('.tp-button'))
      el.classList.toggle('on', names.has(el.dataset.button));
    for (const [pad, c] of [[this.dpad, ''], [this.rightPad, 'C']])
      if (pad) pad.dataset.on = [...names].filter(n => PAD_NAMES.has(n.slice(c.length)) &&
        n.startsWith(c)).map(n => n.slice(c.length)).join(' ');
    if (this.knob) this.knob.style.transform = `translate(${stick.x * 50}%, ${stick.y * 50}%)`;
  }
}
