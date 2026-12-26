// disk_system.mjs — checks the Famicom Disk System: the drive (reading,
// checksums, writing), its timer and sound, changing sides, and disks in
// saves and save states. The BIOS and the disk are our own (made_disk.mjs):
// this BIOS only waits for a routine in RAM, which the checks put there.
//
// Usage: node tests/disk_system.mjs [folder]   (writes made.fds and made.bios
// to the folder too, for core_contract.mjs)
// Node 26 can hang on exit without this (see core_contract.mjs).
import { setFlagsFromString } from 'node:v8';
setFlagsFromString('--no-concurrent-sparkplug');
import assert from 'node:assert/strict';
import { readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { Core } from '../player/js/core.js';
import { Asm } from './nes_synthetic_roms.mjs';
import { makeBios, makeDisk, text, SIDE } from './made_disk.mjs';

const LDA = 0xAD, STA = 0x8D, JSR = 0x20, BEQ = 0xF0, BNE = 0xD0, BPL = 0x10;
const same = (a, b, what) => assert.ok(Buffer.from(a).equals(Buffer.from(b)), what);

const bios = makeBios(), disk = makeDisk();
if (process.argv[2]) {
  writeFileSync(join(process.argv[2], 'made.fds'), disk);
  writeFileSync(join(process.argv[2], 'made.bios'), bios);
}
const module = new WebAssembly.Module(
  readFileSync(new URL('../player/cores/nes.wasm', import.meta.url)));
const fresh = () => new Core(new WebAssembly.Instance(module, {}).exports);
function boot(rom = disk) {
  const c = fresh();
  c.loadBios(bios);
  c.loadRom(rom);
  frames(c, 5);
  return c;
}
const frames = (c, n) => { for (let i = 0; i < n; i++) c.runFrame(); };
const ram = (c, at, n) => new Uint8Array(c.e.memory.buffer, c.e.emu_ram_find(at) >>> 0, n);
// Runs a routine; returns the frames it took.
function call(c, write, most = 400) {
  const p = new Asm(0x0400);
  write(p);
  p.b(0x60);                               // rts
  ram(c, 0x400, 0x300).set(p.resolve());
  ram(c, 0x10, 1)[0] = 1;
  for (let n = 1; n <= most; n++) {
    c.runFrame();
    if (!ram(c, 0x10, 1)[0]) return n;
  }
  throw new Error('the routine never ended');
}

// ---- Pieces of routines, as the real BIOS does them.
const CONTROL = 0x4025;
const start = p => p.ldaI(0x2E).w(STA, CONTROL).ldaI(0x2F).w(STA, CONTROL)
  .ldaI(0x2D).w(STA, CONTROL).label('ready').w(LDA, 0x4032).b(0x29, 2).br(BNE, 'ready');
const stop = p => p.ldaI(0x2E).w(STA, CONTROL);
let labels = 0;
const byte = p => {
  const l = `byte${labels++}`;
  p.label(l).w(LDA, 0x4030).br(BPL, l);
};
// Reads a block of up to 256 bytes to `to`, then its checksum; leaves $4030
// at `status`.
function readBlock(p, n, to, status) {
  const l = `block${labels++}`;
  p.ldaI(0x6D).w(STA, CONTROL).ldxI(0).label(l);
  byte(p);
  p.w(LDA, 0x4031).w(0x9D, to).inx().b(0xE0, n & 255).br(BNE, l);
  byte(p);
  p.w(LDA, 0x4031).ldaI(0x7D).w(STA, CONTROL);
  byte(p);
  p.w(LDA, 0x4030).w(STA, status).w(LDA, 0x4031).ldaI(0x2D).w(STA, CONTROL);
}
// Waits about 1,280 cycles, or 8.6 bytes, `times` over.
function pause(p, times) {
  const l = `pause${labels++}`;
  p.ldxI(times).label(l).ldyI(0).label(l + 'y').dey().br(BNE, l + 'y').dex().br(BNE, l);
}
// Writes a block of the bytes at `from`, its mark first, after a new gap as
// long as the old one, and erases a little behind it.
function writeBlock(p, n, from) {
  const l = `block${labels++}`;
  p.ldaI(0x29).w(STA, CONTROL).ldaI(0).w(STA, 0x4024);
  pause(p, 14);
  p.ldaI(0x69).w(STA, CONTROL).ldaI(0x80).w(STA, 0x4024).ldxI(0).label(l);
  byte(p);
  p.w(0xBD, from).w(STA, 0x4024).inx().b(0xE0, n).br(BNE, l);
  byte(p);
  p.ldaI(0x79).w(STA, CONTROL).w(STA, 0x4024);     // the last byte went in: the checksum
  byte(p);
  p.w(STA, 0x4024);
  byte(p);
  p.ldaI(0x29).w(STA, CONTROL);
  pause(p, 1);
  p.ldaI(0x2D).w(STA, CONTROL);
}

// ---- Files that can't run.
{
  assert.throws(() => fresh().loadRom(disk), /need.*BIOS/, 'no BIOS');
  assert.throws(() => fresh().loadBios(new Uint8Array(0x2000)), /BIOS/, 'not a BIOS');
  assert.throws(() => fresh().loadBios(new Uint8Array(0x4000)), /BIOS/, 'too long');
  const c = fresh();
  c.loadBios(bios);
  assert.throws(() => c.loadRom(disk.slice(0, 5000)), /incomplete/, 'half a side');
  assert.equal(boot(disk.slice(16)).diskSides(), 2, 'a disk without the header');
}

// ---- Reading.
const reader = p => {
  start(p);
  readBlock(p, 56, 0x6000, 0x40);
  readBlock(p, 2, 0x6100, 0x41);
  readBlock(p, 16, 0x6200, 0x42);
  readBlock(p, 40, 0x6300, 0x43);          // stops early: no checksum there
  stop(p);
};
const c = boot();
{
  assert.equal(c.diskSides(), 2);
  assert.equal(c.diskSide(), 0);
  const took = call(c, reader);
  // 3,872 bytes until block 1 and about 480 to the end, 149 and a third
  // cycles each, are 22 frames.
  assert.ok(took >= 21 && took <= 23, `the time a disk takes (${took} frames)`);
  assert.deepEqual([...ram(c, 0x6000, 56)], [...disk.slice(16, 72)], 'block 1');
  assert.deepEqual([...ram(c, 0x6100, 2)], [2, 1], 'block 2');
  assert.deepEqual([...ram(c, 0x6200, 16)], [...disk.slice(74, 90)], 'block 3');
  assert.deepEqual([...ram(c, 0x40, 4)].map(v => v & 0x10), [0, 0, 0, 0x10], 'checksums');
}

// ---- Writing: the number of files becomes 9, nothing else changes.
const before = c.saveRam().slice();
same(before, disk.slice(16), 'the save starts as the file');
const plainState = c.saveState().length;
{
  ram(c, 0x6400, 2).set([2, 9]);
  call(c, p => { start(p); readBlock(p, 56, 0x6000, 0x40); writeBlock(p, 2, 0x6400); stop(p); });
  const after = c.saveRam(), changed = [];
  after.forEach((v, i) => { if (v !== before[i]) changed.push([i, v]); });
  assert.deepEqual(changed.slice(0, 5), [[57, 9]], 'one byte of the disk is new');
  call(c, reader);
  assert.deepEqual([...ram(c, 0x6100, 2)], [2, 9], 'and reads back');
  assert.deepEqual([...ram(c, 0x40, 3)].map(v => v & 0x10), [0, 0, 0], 'with good checksums');
}

// ---- Saves and states.
{
  const save = c.saveRam().slice(), d = boot();
  d.setSaveRam(save);
  d.reset(true);
  frames(d, 5);
  call(d, reader);
  assert.equal(ram(d, 0x6101, 1)[0], 9, 'a save goes back into the drive');
  const state = c.saveState().slice(), e = boot();
  assert.ok(state.length > plainState + SIDE, 'a state holds a written side');
  e.loadState(state);
  same(e.saveRam(), save, 'and brings it back');
  same(e.saveState(), state, 'the same state');
  c.setDisk(1);
  frames(c, 60);
  c.loadState(state);
  assert.equal(c.diskSide(), 0, 'the side in the drive is part of a state');
  const old = boot().saveState().slice();
  e.loadState(old);
  same(e.saveRam(), before, 'an older state has the disk as it was');
  // Another BIOS, here one with a byte changed.
  const other = fresh(), bytes = bios.slice();
  bytes[0x1000] ^= 1;
  other.loadBios(bytes);
  other.loadRom(disk);
  const kept = other.saveState().slice();
  assert.throws(() => other.loadState(state), /different BIOS/);
  same(other.saveState(), kept, 'a refused state changes nothing');
  // Reset keeps what was written.
  c.reset(true);
  same(c.saveRam(), save, 'power off keeps the disk');
}

// ---- Changing sides.
{
  const d = boot();
  const inDrive = () => {
    call(d, p => p.w(LDA, 0x4032).w(STA, 0x40));
    return !(ram(d, 0x40, 1)[0] & 1);
  };
  assert.ok(inDrive());
  d.setDiskAuto(false);
  d.setDisk(1);
  assert.ok(!inDrive(), 'the disk comes out first');
  frames(d, 60);
  assert.ok(inDrive());
  call(d, reader);
  assert.equal(ram(d, 0x6015, 1)[0], 1, 'side B');
  d.setDisk(-1);
  frames(d, 60);
  assert.ok(!inDrive(), 'an empty drive');
  assert.equal(d.diskSide(), -1);

  // By itself: when a game waits for it, and when it names the side it wants.
  const poll = p => p.label('out').w(LDA, 0x4032).b(0x29, 1).br(BEQ, 'out')
    .label('in').w(LDA, 0x4032).b(0x29, 1).br(BNE, 'in');
  const auto = boot();
  call(auto, poll, 200);
  assert.equal(auto.diskSide(), 1, 'a game that waits gets the next side');
  const check = side => {
    ram(auto, 0x6500, 10).set([0x42, ...text('TST '), 0, side, 0, 0, 0xFF].slice(0, 10));
    call(auto, p => p.ldaI(0).w(STA, 0).ldaI(0x65).w(STA, 1).w(JSR, 0xE445));
    return auto.diskSide();
  };
  assert.equal(check(0), 0, 'the side a game names');
  assert.equal(check(1), 1);
  assert.equal(check(5), 1, 'one that isn\'t there changes nothing');
  auto.setDiskAuto(false);
  assert.equal(check(0), 1, 'nor does any with this off');
  assert.throws(() => call(auto, poll, 200), /never ended/);
}

// ---- The timer: 4,000 cycles, once and again and again.
{
  const irqs = again => {
    const d = boot();
    ram(d, 0x30, 1)[0] = 0;
    call(d, p => p.ldaI(0xA0).w(STA, 0x4020).ldaI(0x0F).w(STA, 0x4021)
      .ldaI(2 + again).w(STA, 0x4022).cli());
    frames(d, 10);
    return ram(d, 0x30, 1)[0];
  };
  assert.equal(irqs(0), 1, 'once');
  const many = irqs(1);
  assert.ok(many >= 74 && many <= 82, `every 4,000 cycles (${many} in 10 frames)`);
}

// ---- Sound: a square wave drawn in the wave memory.
{
  const loudest = (volume, master) => {
    const d = boot();
    call(d, p => {
      p.ldaI(0x80).w(STA, 0x4089).ldxI(31).ldaI(63);
      p.label('fill').w(0x9D, 0x4040).dex().br(BPL, 'fill');
      p.ldaI(master).w(STA, 0x4089).ldaI(0x80 | volume).w(STA, 0x4080);
      p.ldaI(0x80).w(STA, 0x4082).ldaI(0).w(STA, 0x4083);
    });
    let top = 0;
    for (let i = 0; i < 20; i++) {
      d.runFrame();
      if (i > 5) for (const v of d.audio()) top = Math.max(top, Math.abs(v));
    }
    return top;
  };
  const full = loudest(32, 0);
  assert.ok(full > 2000, `it plays (${full})`);
  assert.ok(loudest(0, 0) < 50, 'volume 0');
  assert.equal(Math.round(loudest(16, 0) / full * 10), 5, 'half the volume');
  assert.equal(Math.round(loudest(32, 3) / full * 10), 4, 'the lowest of the four levels');
  assert.equal(Math.round(loudest(63, 0) / full * 10), 10, 'nothing is louder than 32');
}
console.log('Famicom Disk System: all checks passed');
