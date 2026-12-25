// Sound of the Game Boy, Game Boy Advance and Nintendo 64 cores, with small
// programs that write a list of registers and stop, or for the Nintendo 64
// play samples from memory over and over: node tests/sound.mjs [core folder]
//   High notes must leave no false tones: a pulse's harmonics go far above
//   what the samples can hold, and without a filter come out as wrong, lower
//   tones. And the Advance's channels must be as loud as its mixer makes them.
import { readFileSync } from 'node:fs';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { Core } from '../player/js/core.js';

const cores = process.argv[2] ?? join(resolve(dirname(fileURLToPath(import.meta.url)), '..'),
  'player/cores');
let failures = 0;
const check = (ok, label, got) => {
  console.log(`${ok ? 'ok  ' : 'FAIL'} ${label}${ok ? '' : ` (${got})`}`);
  if (!ok) failures++;
};

// A Game Boy cartridge that writes [register, value] pairs and stops.
function gameBoy(writes) {
  const rom = new Uint8Array(0x8000), code = [0xF3];                    // DI
  for (const [r, v] of writes) code.push(0x3E, v, 0xE0, r);             // LD A,v; LDH (r),A
  rom.set([0xC3, 0x50, 0x01], 0x100);                                   // JP $0150
  rom.set([...code, 0x18, 0xFE], 0x150);                                // and round for ever
  for (let i = 0x134; i < 0x14D; i++) rom[0x14D] -= rom[i] + 1;
  return rom;
}
// The same for the Advance, with 16-bit registers; a register of 0 ends it.
function advance(writes) {
  const rom = new Uint8Array(0x400), v = new DataView(rom.buffer);
  // r0 = the registers, r1 = the list
  const code = [0xE3A00301, 0xE28F1010,
    // write each; at 0, stop
    0xE0D120B2, 0xE0D130B2, 0xE3520000, 0x0AFFFFFE, 0xE18030B2, 0xEAFFFFF9];
  v.setUint32(0, 0xEA00002E, true);                                     // to 0xC0
  rom[0xB2] = 0x96;
  code.forEach((c, i) => v.setUint32(0xC0 + i * 4, c, true));
  v.setUint32(0xC4, 0xE28F1000 | code.length * 4 - 12, true);
  writes.flat().forEach((h, i) => v.setUint16(0xC0 + code.length * 4 + i * 2, h, true));
  return rom;
}
// The left side of what a cartridge plays, and its samples a second.
function play(system, rom, frames = 60) {
  const core = new Core(new WebAssembly.Instance(new WebAssembly.Module(readFileSync(join(cores,
    `${system}.wasm`))),
    {}).exports);
  core.loadRom(rom);
  const sound = [];
  for (let i = 0; i < frames; i++) {
    core.runFrame();
    core.audio().forEach((s, k) => { if (!(k & 1)) sound.push(s); });
  }
  return { sound, rate: core.info.audio_rate };
}
// How strong a tone is in the last 16,384 samples, and in dB below another.
const level = ({ sound, rate }, hz) => {
  const s = sound.slice(-16384);
  let re = 0, im = 0;
  s.forEach((v, i) => {
    const w = 0.5 - 0.5 * Math.cos(2 * Math.PI * i / s.length), p = 2 * Math.PI * hz * i / rate;
    re += v * w * Math.cos(p);
    im += v * w * Math.sin(p);
  });
  return Math.hypot(re, im) * 4 / s.length;
};
// The harmonics too high for the samples come back mirrored around the sample
// rate: how loud each one is there, in dB below the note.
const falseTones = (p, f) => [5, 7, 9, 11, 13].map(n => n * f).filter(h => h > p.rate / 2 * 1.2)
  .map(h => Math.abs(h - Math.round(h / p.rate) * p.rate))
    .filter(h => h > 200 && Math.abs(h - f) > 200)
  .map(h => Math.round(20 * Math.log10(level(p, h) / level(p, f))));

// Pulse 2, half on and half off, at 131,072 / (2048 - x) Hz.
const x = 2023, f = 131072 / (2048 - x);
{
  const p = play('gb', gameBoy([[0x26, 0x80], [0x24, 0x77], [0x25, 0xFF], [0x16, 0x80],
    [0x17, 0xF0], [0x18, x & 255], [0x19, 0x80 | x >> 8]]));
  const t = falseTones(p, f);
  check(level(p, f) > 500 && t.length && t.every(d => d < -50),
    'Game Boy: high notes have no false tones (over 50 dB below the note)', t);
}
// Pulse 2 at x, with SOUNDCNT_H's share: 0 a quarter, 1 half, 2 full.
const pulse = (x, share) =>
  advance([[0x84, 0x80], [0x80, 0xFF77], [0x82, share], [0x68, 0xF080], [0x6C, 0x8000 | x],
  [0, 0]]);
{
  const p = play('gba', pulse(x, 2)), t = falseTones(p, f);
  check(level(p, f) > 500 && t.length && t.every(d => d < -50), 'Advance: high notes have no ' +
    'false tones', t);
}
{
  // A pulse at full volume swings +-120 of the mixer's +-512, the first tone
  // of a square wave being 4/pi of that; a full FIFO goes to 508.
  const low = 1792, hz = 131072 / (2048 - low),
    full = level(play('gba', pulse(low, 2)), hz) * Math.PI / 4;
  const fifo = [];
  for (let i = 0; i < 4; i++) fifo.push([0xA0, 0x7F7F], [0xA2, 0x7F7F]);
  const jump = Math.max(...play('gba',
    advance([[0x84, 0x80], [0x82, 0x0304], ...fifo, [0x100, 0xF000], [0x102, 0x80], [0, 0]]), 5)
      .sound);
  check(Math.abs(jump / full - 508 / 120) < 0.6, "Advance: a pulse is under a quarter as loud as " +
    "a FIFO's full range",
    (jump / full).toFixed(2));
  const shares = [0, 1].map(s => level(play('gba', pulse(low, s)), hz) * Math.PI / 4 / full);
  check(Math.abs(shares[0] - 0.25) < 0.02 && Math.abs(shares[1] - 0.5) < 0.02,
    "Advance: SOUNDCNT_H's quarter and half are that", shares);
}
// The Nintendo 64 plays samples at the game's own rate. Made into the player's
// 48,000 a second, a note must keep its strength, and leave none of the tones
// that mirror it around that rate.
function nintendo64(dac, cycles, samples = 4096) {
  const rom = new Uint8Array(0x1000), v = new DataView(rom.buffer);
  v.setUint32(0, 0x80371240);
  // t0 = the AI: its rate, on, 16 bits
  [0x3C08A450, 0x34090000 | dac, 0xAD090010, 0x34090001, 0xAD090008, 0x3409000F, 0xAD090014,
    0x3C0B0010, 0x356B0100, 0xAD0B0000,                                 // the samples are at 100100
    // whenever there's room, play them
    0x8D0A000C, 0x0540FFFE, 0, 0x34090000 | samples * 4, 0xAD090004, 0x1000FFFA, 0]
    .forEach((c, i) => v.setUint32(0x40 + i * 4, c));
  const e = new WebAssembly.Instance(new WebAssembly.Module(readFileSync(join(cores, 'n64.wasm'))),
    {}).exports,
    core = new Core(e);
  core.loadRom(rom);
  const ram = new Int16Array(e.memory.buffer, e.emu_ram_find(0x80100100 ^ 3), samples * 2);
  for (let i = 0; i < samples; i++)
    ram[i * 2] = ram[i * 2 + 1] = Math.round(16000 * Math.sin(2 * Math.PI * cycles * i / samples));
  const sound = [];
  for (let i = 0; i < 60; i++) {
    core.runFrame();
    core.audio().forEach((s, k) => { if (!(k & 1)) sound.push(s); });
  }
  const from = 48681812 / (dac + 1);
  return { p: { sound, rate: core.info.audio_rate }, from, hz: cycles * from / samples };
}
for (const [dac, name] of [[2207, '22,050'], [1520, '32,000']])
  for (const cycles of [400, 1000, 1600]) {
  const { p, from, hz } = nintendo64(dac, cycles), near = level(p, hz);
  const t = [from - hz, from + hz,
    2 * from - hz].map(h => Math.abs(h - Math.round(h / p.rate) * p.rate))
    .map(h => Math.round(20 * Math.log10(level(p, h) / near)));
  check(Math.abs(20 * Math.log10(near / 16000)) < 0.5 && t.every(d => d < -50),
    `Nintendo 64: ${Math.round(hz)} Hz played at ${name} keeps its strength, with no false tones`,
    `${(20 * Math.log10(near / 16000)).toFixed(1)} dB; ${t}`);
}
console.log(failures ? 'FAIL' : 'PASS');
process.exit(failures ? 1 : 0);
