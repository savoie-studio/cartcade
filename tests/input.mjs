// Controller input, with a made-up controller: node tests/input.mjs [pokemon.gb]
// With a Pokemon Red, Blue or Yellow file, also checks its restart buttons.
import { setFlagsFromString } from 'node:v8';
setFlagsFromString('--no-concurrent-sparkplug'); // see core_contract.mjs
import { readFileSync } from 'node:fs';

let pads = [];
globalThis.window = new EventTarget();
Object.defineProperty(globalThis, 'navigator',
  { value: { getGamepads: () => pads }, configurable: true });
const { Input, BUTTONS, buttonLabel, stickValue } = await import('../player/js/input.js');

let failures = 0;
const check = (ok, label, got) => {
  console.log(`${ok ? 'ok  ' : 'FAIL'} ${label}${ok ? '' : ` (${got})`}`);
  if (!ok) failures++;
};

const input = new Input({});
input.active = true;
// Standard layout: 0 bottom, 1 right, 8 Select, 9 Start, 12 to 15 the D-pad.
const pad = (held, axes = [0, 0]) => ({ id: 'made up', mapping: 'standard', axes,
  buttons: Array.from({ length: 17 },
    (_, i) => ({ pressed: held.includes(i), value: +held.includes(i) })) });
// One frame with these buttons and stick, as the button mask a game gets; as
// names; and a check of them.
const read = (held, axes) => { pads = [pad(held, axes)]; return input.poll('gb', 1)[0]; };
const names = mask => BUTTONS.filter((_, i) => mask >> i & 1).join('+');
const expect = (held, axes, want, label) => {
  const got = names(read(held, axes));
  check(got === want, label, got);
};
const rest = () => { for (let i = 0; i < 60; i++) read([]); };

expect([], [-1, 0], 'LEFT', 'the stick steers');
expect([1, 9], [0, 0.8], 'DOWN+A+START', 'the stick steers with Start held');
rest();
expect([1, 8], [0.8, -0.8], 'UP+RIGHT+A+SELECT', 'the stick steers with Select held');
for (const axes of [[0.6, 0], [-0.6, 0], [0, 0.6], [0, -0.6]])
  expect([0, 1, 8, 9], axes, 'A+B+START+SELECT', `a nudged stick (${axes}) adds nothing to ` +
    `A+B+Start+Select`);
rest();
expect([4, 5, 8, 9], [1, 1], 'L+R+START+SELECT', 'nor to L+R+Start+Select');
rest();
expect([0, 1, 8, 9, 12], [0, 1], 'UP+A+B+START+SELECT', 'the D-pad still counts');
// All four pressed within a moment, never quite together,
// count as a held press.
const during = (steps, frames = 60) => { rest(); const seen = [];
  for (let i = 0; i < frames; i++) seen.push(names(read(steps(i))));
  return seen.filter(s => s === 'A+B+START+SELECT').length;
};
const quick = i => [i < 6 && 8, i >= 2 && i < 8 && 9, i >= 4 && i < 9 && 0,
  i >= 7 && i < 10 && 1].filter(b => b !== false);
check(during(quick) === 45, 'an untidy press is held for the game', during(quick));
check(during(i => [0, 1, 8, 9], 200) === 200, 'a long press stays a long press');
check(during(i => (i < 100 ? [0, 1, 8, 9] : []), 200) === 100, 'and ends when let go');
check(during(i => [[8], [9], [0], [1]][i >> 4] ?? []) === 0, 'buttons pressed one after another ' +
  'are left alone');
check(during(i => (i < 40 ? [0, 1, 9] : [])) === 0, 'and so are three of the four');
check(during(i => [0, 1, 8, 9, 12]) === 0, 'and all four while the D-pad is held');
rest();

// The Nintendo 64: the stick by how far it is pushed, the C buttons on the
// right stick, Z on ZL.
// The stick as a game reads it, and the buttons by name.
const stick = axes => {
  pads = [pad([], axes)];
  const s = input.stick('n64', 0);
  return `${s.x},${s.y}`;
};
const n64 = (held, axes) => { pads = [pad(held, axes)]; return names(input.poll('n64', 4)[0]); };
check(stick([1, 0]) === '80,0', 'full right is 80', stick([1, 0]));
check(stick([0, 1]) === '0,-80', 'full down is -80', stick([0, 1]));
check(stick([0.72, -0.72]) === '70,70', 'a corner is 70 on both', stick([0.72, -0.72]));
check(stick([1, 1]) === '70,-70', 'and no more on a square stick', stick([1, 1]));
check(stick([0.56, 0]) === '40,0', 'half way is half', stick([0.56, 0]));
check(stick([0.08, -0.08]) === '0,0', 'a resting stick is still', stick([0.08, -0.08]));
check(n64([6, 1, 12], [0, 0, 0.9, 0]) === 'UP+A+X+CRIGHT', 'Z, A, D-pad and C right',
  n64([6, 1, 12], [0, 0, 0.9, 0]));
check(n64([4, 5, 9], [0.9, 0]) === 'L+R+START+STICKRIGHT', 'the stick is no D-pad',
  n64([4, 5, 9], [0.9, 0]));
pads = [pad([], [0.5, 0]), pad([], [-1, 0])];
check(input.stick('n64', 1).x === -80 && input.stick('n64', 2).x === 0, 'each controller has its ' +
  'own stick');
pads = []; input.keys.add('ArrowUp'); input.keys.add('ArrowRight');
{
  const s = input.stick('n64', 0);
  check(s.x === 70 && s.y === 70, 'the arrow keys are the stick', JSON.stringify(s));
}
check(names(input.poll('gb', 1)[0]) === 'UP+RIGHT', 'and the D-pad elsewhere');
input.keys.clear();
// The Virtual Boy: two D-pads, the right one on the right stick.
const vb = (held, axes) => { pads = [pad(held, axes)]; return names(input.poll('vb', 1)[0]); };
check(vb([1, 12, 6], [0, 0, 0, 0.9]) === 'UP+A+L+CDOWN', 'both D-pads, A and L',
  vb([1, 12, 6], [0, 0, 0, 0.9]));
check(vb([2, 3], [-0.9, 0]) === 'LEFT', 'the left stick is the left D-pad', vb([2, 3], [-0.9, 0]));
pads = []; input.keys.add('KeyI'); input.keys.add('ArrowRight');
check(names(input.poll('vb', 1)[0]) === 'RIGHT+CUP', 'and on the keyboard');
input.keys.clear();
// Game & Watch: X and B, or the right stick, are the right hand.
{
  pads = [pad([12, 0, 9], [0, 0, 0, -0.9])];
  const got = names(input.poll('gw', 1)[0]);
  check(got === 'UP+B+START+CUP', 'both hands and Game A', got);
  pads = [];
  check(buttonLabel('START', 'gw') === 'Game A' && buttonLabel('START', 'gb') === 'Start',
    'its own names for buttons');
}
// Pokémon Mini: C is on the right shoulder and the left face button, and
// shaking on the left shoulder.
{
  const mini = pressed => { pads = [pad(pressed)]; return names(input.poll('pm', 1)[0]); };
  const got = [mini([1, 5]), mini([2]), mini([4])];
  check(got.join() === 'A+R,R,L', 'C and shaking', got);
  pads = [];
  check(buttonLabel('R', 'pm') === 'C' && buttonLabel('SELECT', 'pm') === 'Power', 'their names');
}
// All the way round, the stick reaches far enough and points the right way.
for (let i = 0; i < 360; i++) {
  const a = i * Math.PI / 180, s = stickValue(Math.max(0, Math.sin(a)), Math.max(0, -Math.sin(a)),
    Math.max(0, -Math.cos(a)), Math.max(0, Math.cos(a)));
  if (Math.hypot(s.x, s.y) < 78.4 || Math.hypot(s.x, s.y) > 100 ||
      Math.abs(Math.atan2(s.y, s.x) - Math.atan2(Math.sin(a),
        Math.cos(a))) % (2 * Math.PI - 0.02) > 0.02) {
    check(false, `the stick's direction at ${i} degrees`, JSON.stringify(s));
    break;
  }
}

if (process.argv[2]) {
  const rom = readFileSync(process.argv[2]);
  const module = new WebAssembly.Module(readFileSync(new URL('../player/cores/gb.wasm',
    import.meta.url)));
  let e;
  // The game's restart shows as a picture from its opening that play never
  // showed.
  const picture = () => Buffer.from(e.memory.buffer, e.emu_video_buffer(),
    e.emu_video_pitch() * e.emu_video_height()).toString('latin1');
  const load = () => {
    e = new WebAssembly.Instance(module, {}).exports;
    e._initialize?.();
    new Uint8Array(e.memory.buffer, e.emu_rom_buffer(rom.length), rom.length).set(rom);
    if (e.emu_load_rom(rom.length)) throw new Error('refused');
  };
  const run = (n, mask = 0, each) => { for (let i = 0; i < n; i++) {
    e.emu_set_input(0, mask);
    e.emu_run_frame();
    each?.();
  } };
  load();
  const opening = new Set(), later = new Set();
  run(400, 0, () => opening.add(picture()));
  const play = each => {
    run(1500);
    run(8, read([9]));
    run(200);
    run(8, read([9]));
    run(200);
    run(8, read([1]));
    run(500, 0, each);
  };
  load(); play(() => later.add(picture()));
  const restarts = mask => {
    let seen = false;
    load();
    play();
    run(30, mask);
    run(400, 0, () => {
      const p = picture();
      if (new Set(p).size > 3 && opening.has(p) && !later.has(p)) seen = true;
    });
    return seen;
  };
  // The whole way: an untidy press of a sixth of a second,
  // through the player's input.
  let seen = false;
  load();
  play();
  rest();
  for (let i = 0; i < 400; i++) {
    e.emu_set_input(0, read(quick(i)));
    e.emu_run_frame();
    const p = picture();
    if (new Set(p).size > 3 && opening.has(p) && !later.has(p)) seen = true;
  }
  check(seen, 'the game restarts on a quick, untidy press');
  rest();
  check(restarts(read([0, 1, 8, 9])), 'the game restarts on A+B+Start+Select');
  rest();
  check(restarts(read([0, 1, 8, 9], [0.7, 0])), 'and with the stick nudged');
  rest();
  check(!restarts(read([0, 1, 8, 9, 12])), 'but not with the D-pad held, as on the console');
}
// Autofire: at once, then again and again, apart for each player, and only for
// the chosen buttons. A is bit 4 and B bit 5.
const rapid = { buttons: ['A'], frames: 2 }, A = 16, B = 32;
const fired = (masks, n) => Array.from({ length: n }, () => input.repeat(masks, rapid));
const first = bits => bits.map(([one]) => (one & A ? 'A' : '-')).join('');
check(first(fired([A, 0], 8)) === 'AA--AA--', 'autofire presses a held button again and again');
input.repeat([0, 0], rapid);
check(first(fired([A, 0], 3)) === 'AA-', 'autofire starts with a press');
input.repeat([0, 0], rapid);
input.repeat([A, 0], rapid);
check(fired([A, A], 2).map(m => m.map(v => +!!v).join('')).join() === '11,01',
  'autofire counts for each player');
check(fired([B, B], 6).every(m => m[0] === B && m[1] === B), 'autofire leaves other buttons alone');
const restart = A | B | 0xC00;
check(fired([restart], 6).every(m => m[0] === restart), 'autofire lets a game be restarted');

console.log(failures ? `${failures} input check(s) failed` : 'Controller input: PASS');
process.exit(failures ? 1 : 0);
