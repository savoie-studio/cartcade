// n64_gbpak.mjs — checks the Nintendo 64's Transfer Pak and the Rumble Paks
// in all four controllers, with cartridges made here.
//
// The Nintendo 64 cartridge runs one program: it takes 64 bytes from a
// mailbox in memory at 80300000, sends them to the controllers, and puts the
// answer at 80300080. The checks below use it to do what a game would: turn
// the pak on, read the Game Boy cartridge and switch its banks, write its
// save, read its clock, and start and stop motors.
//
// Usage: node tests/n64_gbpak.mjs [core.wasm]
import { setFlagsFromString } from 'node:v8';
setFlagsFromString('--no-concurrent-sparkplug');   // see core_contract.mjs
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { pathToFileURL } from 'node:url';
import { Core } from '../player/js/core.js';

// The program, small enough to be the cartridge's own start-up code:
// registers by number, instructions as in the CPU's manual.
export function buildRom() {
  const rom = new Uint8Array(0x8000), v = new DataView(rom.buffer);
  const I = (op, rs, rt, imm) => (op << 26 | rs << 21 | rt << 16 | imm & 0xFFFF) >>> 0;
  const li = (rt, x) => [I(15, 0, rt, x >>> 16), I(13, rt, rt, x)],
    lw = (rt, off, base) => I(0x23, base, rt, off),
    sw = (rt, off, base) => I(0x2B, base, rt, off);
  const [box, si, pi, a, b, buf, vi] = [8, 9, 10, 11, 12, 13, 14];
  const code = [
    li(box, 0xA0300000), li(si, 0xA4800000), li(pi, 0xBFC007C0), li(buf, 0x00300000),
    li(vi, 0xA4400000),
    li(a, 0x3202), sw(a, 0, vi), li(a, 0x20D), sw(a, 0x18, vi), li(a, 0xC15), sw(a, 0x1C, vi),
    li(a, 0x140), sw(a, 8, vi),
  ].flat();
  const wait = () => {
    const at = code.length;
    code.push(lw(b, 0x18, si), I(12, b, b, 3), I(5, b, 0, at - code.length - 3), 0);
  };
  const loop = code.length;
  // until there is something in the mailbox
  code.push(lw(a, 0x40, box), I(4, a, 0, loop - code.length - 2), 0);
  // 64 bytes to the PIF
  code.push(sw(buf, 0, si), ...li(b, 0x1FC007C0), sw(b, 0x10, si)); wait();
  // b is 0 here: replaced below
  code.push(I(9, buf, a, 0x80), sw(a, 0, si), sw(b, 0, si));
  // and its answer back
  code.splice(code.length - 1, 1, ...li(b, 0x1FC007C0), sw(b, 4, si)); wait();
  code.push(sw(0, 0x40, box), I(4, 0, 0, loop - code.length - 2), 0);
  v.setUint32(0, 0x80371240); v.setUint32(4, 0xF); v.setUint32(8, 0x80000400);
  rom.set(new TextEncoder().encode('TRANSFER PAK CHECK  '), 0x20);
  code.forEach((w, i) => v.setUint32(0x40 + i * 4, w));
  return rom;
}

// A Game Boy game whose banks start with their own number.
function gameBoy(type, banks, ram) {
  const rom = new Uint8Array(banks * 0x4000).fill(0x11);
  for (let i = 0; i < banks; i++) { rom[i * 0x4000] = i; rom[i * 0x4000 + 1] = i >> 8; }
  rom.set(new TextEncoder().encode('PAK CHECK'), 0x134);
  rom[0x147] = type; rom[0x149] = ram;
  return rom;
}

// A core running the program, and what to talk to its paks with.
export async function boot(path) {
  const { instance } = await WebAssembly.instantiate(readFileSync(path), {});
  instance.exports._initialize?.();
  const core = new Core(instance.exports);
  core.loadRom(buildRom());
  const mem = core.cheatMemory(), at = a => mem.ram(0x80300000 + a);
  for (let i = 0; i < 20; i++) core.runFrame();
  // Sends one command to a controller; the answer's bytes.
  const send = (port, bytes, want) => {
    const m = new Uint8Array(64);
    m.set([bytes.length, want, ...bytes], port);
    m[port + 2 + bytes.length + want] = 0xFE;
    m[63] = 1;
    m.forEach((x, i) => { mem.bytes()[at(i)] = x; });
    mem.bytes()[at(0x43)] = 1;
    for (let i = 0; i < 10 && mem.bytes()[at(0x43)]; i++) core.runFrame();
    assert.equal(mem.bytes()[at(0x43)], 0, 'the program answered');
    return { flags: mem.bytes()[at(0x80 + port + 1)] & 0xC0,
      bytes: Array.from({ length: want },
        (_, i) => mem.bytes()[at(0x80 + port + 2 + bytes.length + i)]) };
  };
  // A controller's pak by its own addresses, 32 bytes at a time.
  const pak = port => ({
    status: () => send(port, [0], 3).bytes,
    read: a => send(port, [2, a >> 8, a & 0xE0], 33).bytes.slice(0, 32),
    write: (a, data) => send(port,
      [3, a >> 8, a & 0xE0, ...(Array.isArray(data) ? data : Array(32).fill(data))], 1),
  });
  // The Game Boy cartridge by its own addresses, as a game reads it.
  const cart = port => {
    const p = pak(port), go = a => { p.write(0xA000, a >> 14); return 0xC000 | a & 0x3FFF; };
    return { ...p, on: () => {
      p.write(0x8000, 0x84);
      p.write(0xB000, 1);
    }, get: a => p.read(go(a)), put: (a, d) => p.write(go(a), d) };
  };
  return { core, pak, cart };
}

async function check(path) {
  const { core, pak, cart } = await boot(path);

  // The pak by itself: power, what it says of itself, and nothing in it.
  core.setAccessory(0, 4);
  const p = cart(0);
  assert.deepEqual(p.status(), [5, 0, 1], 'something is in the controller');
  assert.equal(p.read(0x8000)[31], 0, 'off at first');
  p.write(0x8000, 0x84);
  assert.equal(p.read(0x8000)[0], 0x84, 'on');
  assert.equal(p.read(0xB000)[0] & 0xC1, 0xC0, 'powered, with no cartridge');
  p.write(0x8000, 0xFE);
  assert.equal(p.read(0x8000)[0], 0, 'off again');

  // MBC5: nine bits of game bank, and four banks of save.
  core.setGbCart(0, gameBoy(0x1B, 512, 3));
  assert.equal(core.gbCartSaveSize(0), 0x8000);
  assert.deepEqual(p.get(0x4000).slice(0, 2), [0, 0], 'nothing is read while it is off');
  p.on();
  assert.equal(p.read(0xB000)[0], 0x8D, 'on, ready, and just reset');
  assert.equal(p.read(0xB000)[0] & 0xC9, 0x89, 'told once');
  assert.equal(String.fromCharCode(...p.get(0x120).slice(20, 29)), 'PAK CHECK', 'its title');
  p.put(0x2000, 0x34); p.put(0x3000, 1);
  assert.deepEqual(p.get(0x4000).slice(0, 2), [0x34, 1], 'bank 134h');
  const mark = Array.from({ length: 32 }, (_, i) => i + 1);
  p.put(0xA020, mark);
  assert.ok(core.gbCartSave(0).every(x => x === 0), 'the save is closed until it is opened');
  p.put(0x0000, 0x0A); p.put(0x4000, 2); p.put(0xA020, mark);
  assert.deepEqual(p.get(0xA020), mark);
  assert.deepEqual([...core.gbCartSave(0).subarray(0x4020, 0x4040)], mark,
    'the third bank of its save');

  // A state brings back the pak and the chip, not an older Game Boy save.
  const state = core.saveState();
  p.put(0xA040, mark); p.put(0x4000, 0); p.write(0x8000, 0xFE);
  core.loadState(state);
  assert.deepEqual(p.get(0xA020), mark, 'on, with the third bank open');
  assert.deepEqual(p.get(0xA040), mark, 'and what was written since still there');
  core.reset(true);
  for (let i = 0; i < 20; i++) core.runFrame();
  assert.equal(p.read(0x8000)[0], 0, 'off after a power cycle');
  assert.deepEqual([...core.gbCartSave(0).subarray(0x4020, 0x4040)], mark, 'the save is kept');

  // MBC3's clock: set, latched, and moved on by the page.
  core.setGbCart(1, gameBoy(0x10, 64, 3));
  core.setAccessory(1, 4);
  const q = cart(1);
  assert.equal(core.gbCartSaveSize(1), 0x8000 + 48, 'its save ends with the clock');
  q.on(); q.put(0x0000, 0x0A);
  const latch = () => {
    q.put(0x6000, 0);
    q.put(0x6000, 1);
    return [8, 9, 10, 11, 12].map(r => { q.put(0x4000, r); return q.get(0xA000)[0]; });
  };
  [58, 59, 23, 255, 1].forEach((x, i) => { q.put(0x4000, 8 + i); q.put(0xA000, x); });
  assert.deepEqual(latch(), [58, 59, 23, 255, 1]);
  assert.ok(core.advanceGbCart(1, 3));
  q.put(0x4000, 8);
  assert.equal(q.get(0xA000)[0], 58, 'held until latched');
  assert.deepEqual(latch(), [1, 0, 0, 0, 0x80], 'past day 511: the carry');
  q.put(0x4000, 12); q.put(0xA000, 0x40); core.advanceGbCart(1, 100);
  assert.equal(latch()[0], 1, 'stopped');
  assert.deepEqual(core.advanceGbCart(0, 5), false, 'the other has none');

  // MBC1 with its two modes, and MBC2's half bytes.
  core.setGbCart(0, gameBoy(0x03, 128, 3));
  p.on(); p.put(0x2000, 0); assert.equal(p.get(0x4000)[0], 1, 'bank 0 reads as 1');
  p.put(0x2000, 5); p.put(0x4000, 2); assert.equal(p.get(0x4000)[0], 0x45);
  p.put(0x6000, 1); assert.equal(p.get(0x0000)[0], 0x40, 'mode 1 moves the low bank too');
  p.put(0x0000, 0x0A);
  p.put(0xA000, 7);
  assert.equal(core.gbCartSave(0)[0x4000], 7, 'and the save\'s');
  core.setGbCart(0, gameBoy(0x06, 16, 0));
  p.on(); p.put(0x0000, 0x0A); p.put(0xA000, 0xA5);
  assert.deepEqual([core.gbCartSaveSize(0), p.get(0xA000)[0], p.get(0xA200)[0]], [512, 0xF5, 0xF5]);

  // What it can't take is refused, and leaves it empty.
  assert.throws(() => core.setGbCart(0, gameBoy(0xFC, 2, 0)), /chip isn't supported/);
  assert.throws(() => core.setGbCart(0, new Uint8Array(100)), /too small/);
  assert.equal(p.read(0xB000)[0] & 0x40, 0x40, 'no cartridge');

  // Four motors, each its own.
  for (let i = 0; i < 4; i++) core.setAccessory(i, 3);
  assert.ok(core.extras().rumble);
  const motors = () => { core.runFrame(); return [0, 1, 2, 3].map(i => core.rumble(i)); };
  assert.deepEqual(motors(), [0, 0, 0, 0]);
  for (let i = 0; i < 4; i++) assert.equal(pak(i).read(0x8000)[0], 0x80, 'a Rumble Pak says so');
  pak(2).write(0xC000, 1); assert.deepEqual(motors(), [0, 0, 255, 0]);
  pak(0).write(0xC000, 1); pak(3).write(0xC000, 1); assert.deepEqual(motors(), [255, 0, 255, 255]);
  const shaking = core.saveState();
  pak(2).write(0xC000, 0); assert.deepEqual(motors(), [255, 0, 0, 255]);
  core.loadState(shaking); assert.deepEqual(motors(), [255, 0, 255, 255], 'and in a state');
  core.setAccessory(3, 1);
  motors();
  assert.deepEqual(motors(), [255, 0, 255, 0], 'pulling it out stops it');
  console.log('PASS  Nintendo 64: Transfer Pak (power, banks, saves, clock, states) and four ' +
    'Rumble Paks');
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href)
  await check(process.argv[2] || new URL('../player/cores/n64.wasm', import.meta.url).pathname);
