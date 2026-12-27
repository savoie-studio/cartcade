// The e-Reader: a made-up cartridge films made-up cards, and this reads the
// dots off its pictures. With --cards <folder> and --game <file>, the real
// program reads real cards as well: every strip in the folder must do.
//   node tests/ereader.mjs [--game <e-Reader.gba> --cards <folder> [--share=0/4]]
import assert from 'node:assert/strict';
import { readFileSync, readdirSync } from 'node:fs';
import { join } from 'node:path';
import { Core } from '../player/js/core.js';
import { CardStack } from '../player/js/cards.js';

const WIDTH = 320, HEIGHT = 246, DOT = 3, LINE_BYTES = 40;
const SHORT = 1872, LONG = 2912, BLOCK = 104;

function start(rom) {
  const module = new WebAssembly.Module(readFileSync(new URL('../player/cores/gba.wasm',
    import.meta.url)));
  const core = new Core(new WebAssembly.Instance(module, {}).exports);
  core.loadRom(rom);
  return core;
}
const cartridge = code => {
  const rom = new Uint8Array(0x400), view = new DataView(rom.buffer);
  [0xEA00002E, ...Array(47).fill(0), ...code]           // branch to $C0
    .forEach((word, i) => view.setUint32(i * 4, word, true));
  rom.set(new TextEncoder().encode('PSAE'), 0xAC);
  rom.set(new TextEncoder().encode('FLASH1M_V103'), 0x200);     // the save's kind
  rom[0xB2] = 0x96;
  return rom;
};

// Turns the camera on and copies each line it sees to $02000000 on, or for
// every other picture to $02004000 on. $02010000 counts the whole ones.
export const camera = () => cartridge([
  0xE3A0040E, 0xE3800CFF, 0xE38000B0,           // r0 = $0E00FFB0
  0xE3A01040, 0xE5C01000, 0xE3A01058, 0xE5C01000,       // power; then light and scan too
  0xE3A04301, 0xE28440D4, 0xE3A0540D, 0xE385573F,       // r4 = DMA 3; r5 = $0DFC0000
  0xE3A06102, 0xE3866014, 0xE3A07000,           // r6 = 20 halfwords, go; r7 = 0
  0xE2071001, 0xE3A02402, 0xE0822701, 0xE3A030F6,       // picture: r2 = where, r3 = 246
  0xE5D01001, 0xE3110002, 0x0AFFFFFC,           // line: until one is ready
  0xE8840020, 0xE5842004, 0xE5846008,           // copy it
  0xE3A01000, 0xE5C01001,                       // seen
  0xE2822028, 0xE2533001, 0x1AFFFFF4,           // the next line
  0xE2877001, 0xE3A01402, 0xE2811801, 0xE5817000, 0xEAFFFFEB]);

// A strip whose bytes follow no pattern.
export function strip(size, seed = 1) {
  let x = seed;
  return Uint8Array.from({ length: size }, () => (x = Math.imul(x, 1103515245) + 12345) >>> 16);
}

// ---- reading the pictures ----

// Which half byte five dots mean.
const HALVES = [0x00, 0x01, 0x02, 0x12, 0x04, 0x05, 0x06, 0x16, 0x08, 0x09, 0x0A, 0x14, 0x0C,
  0x0D, 0x11, 0x10];

// Finds the blocks in a picture by their address columns and adds each to
// `found`: address -> the block's bytes.
function readPicture(black, found) {
  const clear = y => Array.from({ length: WIDTH }, (_, x) => black(x, y)).every(b => !b);
  let top = 0;
  while (top < HEIGHT && !(clear(top) && !clear(top + 1))) top++;
  if (++top + 40 * DOT > HEIGHT) return;
  const dot = (left, column, row) => black(left + column * DOT, top + row * DOT + 1);
  // The round marks: a run of 15 black in the middle row of one.
  for (let x = 1; x < WIDTH - 40 * DOT; x++) {
    if (black(x - 1, top + 7)) continue;
    let run = 0;
    while (black(x + run, top + 7)) run++;
    if (run !== 5 * DOT) continue;
    const middle = x + 2 * DOT + 1;
    if (![0, 35].every(c => dot(middle, c, 7) && dot(middle, c, 37))) continue;
    let address = 0;
    for (let i = 0; i < 16; i++) address = address << 1 | dot(middle, 0, 16 + i);
    const dots = [];
    for (let row = 4; row < 36; row++) {
      const long = row >= 7 && row < 33;
      for (let c = long ? 1 : 5; c <= (long ? 34 : 30); c++) dots.push(dot(middle, c, row));
    }
    const halves = [];
    for (let i = 0; i < dots.length; i += 5)
      halves.push(HALVES.indexOf(dots.slice(i, i + 5).reduce((v, d) => v << 1 | d, 0)));
    assert.ok(!halves.includes(-1), 'five dots that mean nothing');
    const bytes = Array.from({ length: BLOCK }, (_, i) => halves[i * 2] << 4 | halves[i * 2 + 1]);
    if (found.has(address)) assert.deepEqual(found.get(address), bytes);
    else found.set(address, bytes);
  }
}

// Films until the slot is empty. Returns the blocks found, in order.
function film(core) {
  const mem = core.cheatMemory(), found = new Map();
  let seen = 0;
  for (let i = 0; i < 600 && core.cardReader().busy; i++) {
    core.runFrame();
    const all = mem.bytes(), at = mem.ram(0x02000000), count = all[mem.ram(0x02010000)];
    if (count === seen) continue;
    seen = count;
    const picture = at + (count - 1 & 1) * 0x4000;
    // The first dot is the lowest bit of the last byte; black is 1.
    readPicture((x, y) => all[picture + y * LINE_BYTES + LINE_BYTES - 1 - (x >> 3)] >>
      (x & 7) & 1, found);
  }
  return found;
}

let checks = 0;
function check(name, body) {
  body();
  checks++;
  console.log('PASS', name);
}

function madeUp() {
  // The first and last numbers printed on each kind, from GBATEK's sum.
  for (const [name, size, first, last] of [['short', SHORT, 0x0496, 0x494E],
    ['long', LONG, 0x6619, 0xD2FE]])
    check(`a ${name} strip is seen whole`, () => {
      const core = start(camera()), bytes = strip(size);
      core.runFrame();
      assert.equal(core.scanCard(bytes), true);
      const found = film(core);
      const read = [...found.values()].flat();
      assert.equal(read.length, size);
      assert.deepEqual(read, [...bytes]);
      const addresses = [...found.keys()].map(a => a.toString(16));
      assert.deepEqual([addresses[0], addresses.at(-1)], [first.toString(16), last.toString(16)]);
    });

  check('only strips go in, and only here', () => {
    const core = start(camera());
    for (const size of [0, 100, SHORT + 1, LONG - 1, LONG + 1])
      assert.equal(core.scanCard(new Uint8Array(size)), false);
    assert.equal(core.extras().cards, true);
    const other = camera();
    other[0xAC] = 0x41;
    const plain = start(other);
    assert.equal(plain.extras().cards, false);
    assert.equal(plain.scanCard(strip(SHORT)), false);
  });

  check('a state in the middle of a card goes on the same', () => {
    const core = start(camera()), again = start(camera());
    core.runFrame();
    core.scanCard(strip(SHORT, 9));
    for (let i = 0; i < 40; i++) core.runFrame();
    again.loadState(core.saveState());
    assert.deepEqual([...film(again)], [...film(core)]);
    assert.deepEqual(again.saveState(), core.saveState());
  });

  check('cards wait their turn', () => {
    const core = start(camera()), stack = new CardStack(), went = [];
    stack.replace([1, 2, 3].map(n => ({ name: `${n}`, bytes: strip(SHORT, n) })));
    assert.equal(stack.feed(core), false);              // the camera is off
    for (let i = 0; i < 900; i++) {
      if (stack.feed(core)) went.push(i);
      core.runFrame();
    }
    assert.equal(went.length, 3);
    assert.ok(went.every((at, i) => !i || at - went[i - 1] > 100), String(went));
  });

  check('a strip the game gives up on goes again', () => {
    const states = [], sent = [];
    const reader = { cardReader: () => states.shift(), scanCard: bytes => sent.push(bytes) };
    const stack = new CardStack();
    stack.replace([{ bytes: 1 }, { bytes: 2 }]);
    const on = { filming: true, busy: false, whole: false }, inside = { ...on, busy: true };
    const off = { filming: false, busy: false, whole: false };
    states.push(on, inside, off, off, on, inside, { ...off, whole: true }, { ...on, whole: true });
    const changes = [];
    while (states.length) changes.push(stack.feed(reader));
    assert.deepEqual(sent, [1, 1, 2]);
    assert.deepEqual(changes, [true, false, true, false, true, false, false, true]);
  });

  check('a new reader is measured, a used one keeps its own', () => {
    const core = start(camera()), save = core.saveRam();
    assert.equal(new TextDecoder().decode(save.subarray(0xD000, 0xD012)), 'Card-E Reader 2001');
    let sum = 0;
    for (let i = 0; i < 0x1000; i += 2)
      if (i !== 0x14) sum += save[0xD000 + i] | save[0xD001 + i] << 8;
    assert.equal(save[0xD014] | save[0xD015] << 8, ~(sum + (sum >>> 16)) & 0xFFFF);
    save[0xD046] = 0x23;
    core.setSaveRam(save);
    core.reset(true);
    assert.equal(core.saveRam()[0xD046], 0x23);
  });
}

// ---- the real thing ----

const { BUTTONS } = await import('../player/js/input.js');
const press = name => 1 << BUTTONS.indexOf(name);

// Scans every strip from the game's menu. The program says what is wrong at
// the bottom of the screen, so a spoiled card shows what that looks like.
function real(game, folder, share, shares) {
  const core = start(new Uint8Array(readFileSync(game)));
  const run = (n, keys = 0) => {
    for (let i = 0; i < n; i++) { core.setInput(0, keys); core.runFrame(); }
  };
  run(300);
  run(8, press('A'));
  run(150);
  const menu = core.saveState();
  const message = bytes => {
    core.loadState(menu);
    core.scanCard(bytes);
    run(8, press('A'));
    for (let i = 0; i < 400 && (i < 60 || core.cardReader().filming); i++) run(1);
    run(100);
    const v = core.video();
    return Buffer.from(v.data.slice(v.pitch * 132, v.pitch * 154)).toString('base64');
  };
  const files = readdirSync(folder).filter(f => f.endsWith('.raw')).sort();
  const error = message(strip(LONG)), refused = [];
  const mine = files.filter((_, i) => i % shares === share);
  for (const file of mine)
    if (message(new Uint8Array(readFileSync(join(folder, file)))) === error) refused.push(file);
  assert.deepEqual(refused, []);
  console.log(`PASS the e-Reader's program reads ${mine.length} real strips`);
}

if (process.argv[1]?.endsWith('ereader.mjs')) {
  const option = name => process.argv[process.argv.indexOf(name) + 1];
  if (process.argv.includes('--cards')) {
    const share = process.argv.find(a => a.startsWith('--share='))?.slice(8) ?? '0/1';
    real(option('--game'), option('--cards'), ...share.split('/').map(Number));
  } else {
    madeUp();
    console.log(`All ${checks} e-Reader checks passed`);
  }
}
