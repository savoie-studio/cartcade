// accessories.mjs — checks what can be in the controller ports besides pads:
// the NES's Zapper, Arkanoid paddle and Four Score, and the Super Nintendo's
// mouse, multitap and Super Scope. Two small cartridges made here read the
// ports as games do and leave what they saw in work RAM. Also which accessory
// the player picks.
//
// Usage: node tests/accessories.mjs
// Node 26 can hang on exit without this (see core_contract.mjs).
import { setFlagsFromString } from 'node:v8';
setFlagsFromString('--no-concurrent-sparkplug');
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { Core, DEVICE } from '../player/js/core.js';
import { ACCESSORIES, accessoryFor, Pointer } from '../player/js/accessories.js';
import { Asm } from './nes_synthetic_roms.mjs';

const A = 16, B = 32, X = 64, START = 1024;            // EMU_BTN_*
const boot = async (name, rom) => {
  const file = new URL(`../player/cores/${name}.wasm`, import.meta.url);
  const { instance } = await WebAssembly.instantiate(readFileSync(file), {});
  const c = new Core(instance.exports);
  c.loadRom(rom);
  return c;
};
const run = (c, n) => { for (let i = 0; i < n; i++) c.runFrame(); };
// The first block of a core's RAM for cheats is the console's own.
const ram = (c, at, n) => {
  const start = c.e.emu_ram_find(c.e.emu_ram_address(0)) >>> 0;
  return [...new Uint8Array(c.e.memory.buffer, start + at, n)];
};
// Bits as they came, first one highest.
const number = bits => bits.reduce((v, b) => v * 2 + b, 0);
const bit = (list, n) => list.map(v => v >> n & 1);

// ---- NES. The screen is one color. Each frame: latch, 24 reads of $4016
// to $0200 and of $4017 to $0240, then $4017 is read until the next frame,
// counting in $10 how often it saw light.
function nesCart(color, expects = 0) {
  const p = new Asm(0x8000);
  const STA = 0x8D, LDA = 0xAD, STAX = 0x9D;
  p.sei().cld().ldxI(0xFF).txs();
  p.label('warm').w(0x2C, 0x2002).br(0x10, 'warm');    // bit $2002; bpl: V-Blank
  p.label('warm2').w(0x2C, 0x2002).br(0x10, 'warm2');
  p.ldaI(0x3F).w(STA, 0x2006).ldaI(0).w(STA, 0x2006).ldaI(color).w(STA, 0x2007);
  p.ldaI(0).w(STA, 0x2006).w(STA, 0x2006).w(STA, 0x2001);
  p.ldaI(0x80).w(STA, 0x2000);                         // NMI on
  p.label('frame').w(LDA, 0x20).w(STA, 0x21);
  p.ldaI(0).w(STA, 0x12).w(STA, 0x13);
  p.ldaI(1).w(STA, 0x4016).ldaI(0).w(STA, 0x4016).ldxI(0);
  p.label('bits').w(LDA, 0x4016).w(STAX, 0x200).w(LDA, 0x4017).w(STAX, 0x240);
  p.inx().b(0xE0, 24).br(0xD0, 'bits');                // cpx #24; bne
  p.label('watch').w(LDA, 0x4017).b(0x29, 8).br(0xD0, 'dark');
  p.w(0xEE, 0x12).br(0xD0, 'dark').w(0xEE, 0x13);      // inc
  p.label('dark').w(LDA, 0x20).w(0xCD, 0x21).br(0xF0, 'watch');
  p.w(LDA, 0x12).w(STA, 0x10).w(LDA, 0x13).w(STA, 0x11).ref(0x4C, 'frame');
  p.label('nmi').w(0xEE, 0x20).rti();
  const code = p.resolve(), rom = new Uint8Array(16 + 0x8000 + 0x2000);
  rom.set([0x4E, 0x45, 0x53, 0x1A, 2, 1, 0, 8]);       // an NES 2.0 header
  rom[15] = expects;
  rom.set(code, 16);
  const nmi = p.labels.nmi;
  rom.set([nmi & 255, nmi >> 8, 0, 0x80, nmi & 255, nmi >> 8], 16 + 0x7FFA);
  return rom;
}
const WHITE = 0x30, BLACK = 0x0F, GRAY = 0x10;
const light = c => { const [lo, hi] = ram(c, 0x10, 2); return lo | hi << 8; };

for (const [header, kind] of [[0, 0], [1, 0], [8, DEVICE.GUN], [42, DEVICE.GUN],
  [15, DEVICE.PADDLE]]) {
  const c = await boot('nes', nesCart(WHITE, header));
  assert.equal(c.wantedDevice(), kind, `header ${header}`);
}

const nes = await boot('nes', nesCart(WHITE));
nes.setInput(0, A | START);
nes.setInput(1, B);
run(nes, 10);
assert.deepEqual(bit(ram(nes, 0x200, 9), 0), [1, 0, 0, 1, 0, 0, 0, 0, 1], 'pad 1, then ones');
assert.deepEqual(ram(nes, 0x240, 3).map(v => v & 0x19), [0, 1, 0], 'only a pad in port 2');

// The Zapper: light where a white screen was just drawn, none in the dark,
// off the picture or without it; about 24 lines of 262, so a tenth of the time.
nes.setDevice(1, DEVICE.GUN);
nes.setPointer(120, 100, 1);
run(nes, 3);
assert.deepEqual(ram(nes, 0x240, 3).map(v => v & 0x19), [0x18, 0x19, 0x18],
  'trigger pulled, no light in V-Blank, and pad 2 still there');
const white = light(nes);
assert.ok(white > 100 && white < 260, `light for a moment: ${white} looks`);
nes.setPointer(-1, -1, 0);
run(nes, 3);
assert.equal(light(nes), 0, 'pointing away sees none');
assert.equal(ram(nes, 0x240, 1)[0] & 0x18, 8, 'trigger let go');
for (const [color, least, most] of [[BLACK, 0, 0], [GRAY, 60, white]]) {
  const c = await boot('nes', nesCart(color));
  c.setDevice(1, DEVICE.GUN);
  c.setPointer(120, 100, 0);
  run(c, 10);
  assert.ok(light(c) >= least && light(c) <= most, `color ${color}: ${light(c)}`);
}

// The paddle: 8 bits, inverted, highest first, on the fifth wire.
nes.setDevice(1, DEVICE.PADDLE);
const turn = x => {
  nes.setPointer(x, 0, 1);
  run(nes, 3);
  return number(bit(ram(nes, 0x240, 8), 4)) ^ 255;
};
assert.deepEqual([turn(0), turn(33), turn(34), turn(133), turn(255)],
  [0x62, 0x62, 0x63, 0xC6, 0x02], 'the paddle turns');
assert.equal(ram(nes, 0x240, 1)[0] & 8, 8, 'its button');

// The Four Score: pads 1 and 3, 2 and 4, each port with its own mark.
nes.setDevice(1, DEVICE.MORE_PADS);
nes.setInput(2, B);
nes.setInput(3, START);
run(nes, 3);
const four = at => {
  const b = bit(ram(nes, at, 24), 0);
  return [0, 8, 16].map(i => number(b.slice(i, i + 8)));
};
assert.deepEqual(four(0x200), [0x90, 0x40, 0x10], 'pads 1 and 3');
assert.deepEqual(four(0x240), [0x40, 0x10, 0x20], 'pads 2 and 4');
nes.setDevice(1, DEVICE.PAD);
run(nes, 3);
assert.equal(four(0x200)[1], 0xFF, 'unplugged');

// ---- Super Nintendo. Each frame, after the console's own reading: $4218 to
// $421F go to $0200, 17 more reads of $4016 to $0210 and of $4017 to $0230,
// 17 of $4017 with $4201 low to $0250. A number in $30 asks it to hold the
// latch once, for 8 reads of $4017 to $0270 and that many of $4016, which turn
// up a mouse's speed.
function snesCart(title = 'MULTI_EMU ACCESSORIES') {
  const p = new Asm(0x8000);
  const STA = 0x8D, LDA = 0xAD, STAX = 0x9D, STZ = 0x9C;
  p.b(0x78, 0x18, 0xFB, 0xC2, 0x30, 0xA2, 0xFF, 0x1F, 0x9A, 0xE2, 0x30);   // native, 8 bits
  p.ldaI(0x80).w(STA, 0x4201).ldaI(0x81).w(STA, 0x4200);
  p.label('main').b(0xCB);                              // wai
  p.label('begin').w(LDA, 0x4212).b(0x4A).br(0x90, 'begin');     // lsr; bcc
  p.label('done').w(LDA, 0x4212).b(0x4A).br(0xB0, 'done').ldxI(0);
  p.label('auto').w(0xBD, 0x4218).w(STAX, 0x200).inx().b(0xE0, 8).br(0xD0, 'auto').ldxI(0);
  p.label('more').w(LDA, 0x4016).w(STAX, 0x210).w(LDA, 0x4017).w(STAX, 0x230);
  p.inx().b(0xE0, 17).br(0xD0, 'more').w(STZ, 0x4201).ldxI(0);
  p.label('low').w(LDA, 0x4017).w(STAX, 0x250).inx().b(0xE0, 17).br(0xD0, 'low');
  p.ldaI(0x80).w(STA, 0x4201).w(LDA, 0x30).br(0xF0, 'main');
  p.ldaI(1).w(STA, 0x4016).ldxI(0);
  p.label('held').w(LDA, 0x4017).w(STAX, 0x270).inx().b(0xE0, 8).br(0xD0, 'held');
  p.w(0xAE, 0x30);                                      // ldx $30
  p.label('speed').w(LDA, 0x4016).dex().br(0xD0, 'speed').w(STZ, 0x30);
  p.w(STZ, 0x4016).ref(0x4C, 'main');
  p.label('nmi').w(0xAD, 0x4210).rti();
  const rom = new Uint8Array(0x8000), h = 0x7FC0, nmi = p.labels.nmi;
  rom.set(p.resolve());
  rom.set([...title.padEnd(21)].map(ch => ch.charCodeAt(0)), h);
  rom.set([0x20, 0, 5, 0, 1], h + 0x15);
  rom.set([nmi & 255, nmi >> 8], 0x7FEA);
  rom.set([0, 0x80], 0x7FFC);
  const sum = rom.reduce((a, b) => a + b, 0x1FE) & 0xFFFF;
  rom.set([~sum & 255, ~sum >> 8 & 255, sum & 255, sum >> 8], h + 0x1C);
  return rom;
}
const snes = await boot('snes', snesCart());
const auto = () => {
  const r = ram(snes, 0x200, 8);
  return [0, 2, 4, 6].map(i => r[i] | r[i + 1] << 8);
};
// Has it hold the latch in the next frame, with n reads of $4016.
const hold = n => {
  const at = snes.e.emu_ram_find(snes.e.emu_ram_address(0)) >>> 0;
  new Uint8Array(snes.e.memory.buffer)[at + 0x30] = n;
  run(snes, 2);
};
const later = (at, wire) => number(bit(ram(snes, at, 16), wire));
for (const [port, b] of [A, B, X, START, A | B].entries()) snes.setInput(port, b);
run(snes, 5);
assert.deepEqual(auto(), [0x80, 0x8000, 0, 0], 'two pads');
hold(1);
assert.equal(ram(snes, 0x270, 1)[0] & 3, 1, 'no multitap: held, a pad shows its first button');
snes.setDevice(1, DEVICE.MORE_PADS);
hold(1);
assert.deepEqual(auto(), [0x80, 0x8000, 0, 0x40], 'the multitap\'s first two pads');
assert.deepEqual([later(0x250, 0), later(0x250, 1)], [0x1000, 0x8080], 'and its other two');
assert.deepEqual(bit(ram(snes, 0x270, 8), 1), Array(8).fill(1), 'it says it is there');

// The mouse: 32 bits, of which the console reads the first 16.
const mouse = (port, x, y, buttons) => {
  snes.setPointer(x, y, buttons);
  run(snes, 1);
  snes.setPointer(0, 0, buttons);
  run(snes, 1);                                         // the program copies it a frame later
  return [auto()[port], later(port ? 0x230 : 0x210, 0)];
};
for (const port of [0, 1]) {
  snes.setDevice(port ^ 1, DEVICE.PAD);
  snes.setDevice(port, DEVICE.MOUSE);
  run(snes, 2);
  const speed = port ? 0x20 : 0;                         // kept from the round before
  assert.deepEqual(mouse(port, 0, 0, 0), [1 | speed, 0], 'a mouse at rest');
  assert.deepEqual(mouse(port, 5, 3, 1).map((v, i) => (i && port ? v / 2 : v)),
    [0x41 | speed, 0x0305], 'right and down, left button');
  if (port) continue;
  assert.deepEqual(mouse(port, -5, -3, 2), [0x81, 0x8385], 'left and up, right button');
  assert.deepEqual(mouse(port, 900, 0, 0), [1, 0x007F], 'no more than it can say');
  for (const [asked, bits, far] of [[1, 0x10, 15], [1, 0x20, 20]]) {
    hold(asked);
    assert.deepEqual(mouse(port, 10, 0, 0), [1 | bits, far], 'a faster mouse');
  }
}
const kept = snes.saveState();
snes.setPointer(9, 0, 0);
run(snes, 3);
const once = auto()[1];
snes.loadState(kept);
run(snes, 3);
assert.equal(auto()[1], once, 'its speed is in the save state');

// Pads again, and the games that need something else.
snes.setDevice(1, DEVICE.PAD);
run(snes, 3);
assert.deepEqual(auto(), [0x80, 0x8000, 0, 0], 'two pads again');
for (const [title, kind] of [['MARIOPAINT', DEVICE.MOUSE], ['METAL COMBAT', DEVICE.GUN],
  ['SUPER MARIOWORLD', DEVICE.PAD]])
  assert.equal((await boot('snes', snesCart(title))).wantedDevice(), kind, title);

// ---- what the player picks
const pick = (system, choice, wanted, pads) => accessoryFor(system, choice, wanted, pads);
assert.equal(pick('nes', 'auto', 0, 1), 'pad');
assert.equal(pick('nes', 'auto', DEVICE.GUN, 4), 'gun', 'the game comes first');
assert.equal(pick('nes', 'auto', 0, 3), 'more', 'a third controller needs the adapter');
assert.equal(pick('nes', 'pad', DEVICE.GUN, 3), 'pad', 'a choice stays');
assert.equal(pick('snes', 'auto', DEVICE.MOUSE, 0), 'mouse');
assert.equal(pick('snes', 'paddle', 0, 0), 'pad', 'another system\'s choice');
assert.equal(pick('gba', 'gun', 0, 4), 'pad');
for (const all of Object.values(ACCESSORIES))
  assert.ok(all.pad && Object.values(all).every(a => a.label && a.ports.length === 2));

// ---- the mouse, on a made-up page: the picture is 256 x 224 at the corner,
// each dot two pixels wide
const hears = () => ({ on: {}, addEventListener(name, f) { this.on[name] = f; } });
globalThis.document = Object.assign(hears(), { pointerLockElement: null,
  exitPointerLock() { this.pointerLockElement = null; this.on.pointerlockchange(); } });
const page = Object.assign(hears(), { classList: { toggle() {} } });
const pointer = new Pointer(page, {
  dotsPerPixel: () => ({ x: 0.5, y: 0.5 }),
  toPicture(x, y, beyond) {
    const p = { x: x >> 1, y: y >> 1 };
    return beyond || (p.x >= 0 && p.x < 256 && p.y >= 0 && p.y < 224) ? p : null;
  },
});
const event = (name, more) => page.on[name]({ button: 0, clientX: 100, clientY: 60, pointerId: 1,
  movementX: 0, movementY: 0, preventDefault() {}, ...more });
let sent;
const told = { setPointer: (...a) => { sent = a; } };
const frames = n => Array.from({ length: n }, () => { pointer.frame(told, false); return sent; });

pointer.use('gun');
event('pointermove');
event('pointerdown');
event('pointerleave');
const shot = frames(22);
assert.equal(shot.map(s => s[2]).join(''), '111' + '0'.repeat(19), 'a short pull of the trigger');
assert.deepEqual([shot[0], shot[18], shot[21]], [[50, 30, 1], [50, 30, 0], [-1, -1, 0]],
  'a finger that has left still aims for a moment');

pointer.use('scope');
event('pointerdown', { button: 2 });
event('pointerup', { button: 2 });
assert.deepEqual(frames(2).map(s => s[2]), [2, 0], 'a click between frames counts for one');
event('pointerdown', { shiftKey: true });
assert.equal(frames(1)[0][2], 8);
event('pointerup');
assert.equal(frames(2)[1][2], 0);

pointer.use('paddle');
event('pointermove', { clientX: 900 });
assert.equal(frames(1)[0][0], 450, 'the paddle follows past the edge');

pointer.use('mouse');
let refuse = false;
page.requestPointerLock = () => {
  if (refuse) return Promise.reject(new Error('refused'));
  document.pointerLockElement = page;
  document.on.pointerlockchange();
  return Promise.resolve();
};
event('pointermove', { movementX: 9 });
assert.deepEqual(frames(1)[0], [0, 0, 0], 'nothing before the mouse is handed over');
event('pointerdown');
event('pointerup');
assert.deepEqual(frames(1)[0], [0, 0, 0], 'nor the click that does it');
event('pointermove', { movementX: 5, movementY: -4 });
assert.deepEqual(frames(1)[0], [2, -2, 0]);
event('pointermove', { movementX: 1 });
event('pointerdown');
assert.deepEqual(frames(2), [[1, 0, 1], [0, 0, 1]], 'halves of a dot add up');
pointer.release();
assert.equal(frames(1)[0][2], 0, 'and giving it back lets go of the button');
refuse = true;
event('pointerdown');
await Promise.resolve();
await Promise.resolve();
event('pointermove', { movementX: 8 });
assert.deepEqual(frames(1)[0], [4, 0, 0], 'refused, it still works over the picture');
event('pointerdown');
assert.equal(frames(1)[0][2], 1);
console.log('accessories: PASS');
