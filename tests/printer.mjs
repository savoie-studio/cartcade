// printer.mjs — the Game Boy Printer (player/js/printer.js): a made-up game
// sends it packets over the link cable, and what comes out is compared.
//
// Usage: node tests/printer.mjs
import { setFlagsFromString } from 'node:v8';
setFlagsFromString('--no-concurrent-sparkplug');    // see core_contract.mjs
import { readFileSync } from 'node:fs';
import assert from 'node:assert/strict';
import { Core } from '../player/js/core.js';
import { Printer } from '../player/js/printer.js';

const START = 1, PRINT = 2, DATA = 4, STATUS = 15;

// A packet, with the two empty bytes that ask for the answer.
export function packet(command, data = [], packed = 0) {
  const body = [command, packed, data.length & 255, data.length >> 8, ...data];
  const sum = body.reduce((a, b) => a + b, 0) & 0xFFFF;
  return [0x88, 0x33, ...body, sum & 255, sum >> 8, 0, 0];
}

// Two rows of tiles, with the color of every dot one more than the last's.
export const rows = () => Array.from({ length: 640 }, (_, i) => i & 1 ? 0x33 : 0x55);

// A cartridge that sends these bytes by its own clock, puts the answers at
// $C000 and stops.
export function sender(bytes) {
  const rom = new Uint8Array(0x8000);
  rom.set([0x00, 0xC3, 0x50, 0x01], 0x100);
  for (let i = 0x134; i < 0x14D; i++) rom[0x14D] = rom[0x14D] - rom[i] - 1 & 255;
  rom.set([0xF3, 0x31, 0xFE, 0xDF, 0x21, 0x00, 0x02, 0x11, 0x00, 0xC0,
    0x01, bytes.length & 255, bytes.length >> 8,
    0x2A, 0xE0, 0x01, 0x3E, 0x81, 0xE0, 0x02,           // the next byte, and go
    0xF0, 0x02, 0xCB, 0x7F, 0x20, 0xFA,                 // until it is sent
    0xF0, 0x01, 0x12, 0x13, 0x0B, 0x78, 0xB1, 0x20, 0xEA, 0x18, 0xFE], 0x150);
  rom.set(bytes, 0x200);
  return rom;
}

let checks = 0;
function check(name, body) {
  body();
  checks++;
  console.log('PASS', name);
}

// A printer with no console: `send` gives it a packet and returns the last
// answer, and `wait` lets frames pass.
function alone() {
  const papers = [];
  const core = { linkPlug() {}, linkRun: () => 1 };
  const printer = new Printer(core, p => { if (!papers.includes(p)) papers.push(p); });
  return { printer, papers,
    send: (...p) => packet(...p).map(b => printer.byte(b)).at(-1),
    wait: n => { for (let i = 0; i < n; i++) printer.runFrame(); } };
}
const plain = [1, 0x00, 0xE4, 0x40], fed = [1, 0x13, 0xE4, 0x40];      // print commands' data

if (process.argv[1]?.endsWith('printer.mjs')) {
  check('a game prints over the cable, and gets every answer', () => {
    const bytes = [...packet(START), ...packet(DATA, rows()), ...packet(DATA),
      ...packet(PRINT, fed), ...packet(STATUS)];
    const wasm = readFileSync(new URL('../player/cores/gb.wasm', import.meta.url));
    const core = new Core(new WebAssembly.Instance(new WebAssembly.Module(wasm), {}).exports);
    core.loadRom(sender(bytes));
    const papers = [], printer = new Printer(core, p => papers.push(p));
    for (let i = 0; i < 80; i++) printer.runFrame();
    const m = core.cheatMemory(), at = m.ram(0xC000);
    const got = m.bytes().slice(at, at + bytes.length);
    const want = [[START], [DATA, rows()], [DATA], [PRINT, fed], [STATUS]].flatMap((p, i) =>
      [...Array(packet(...p).length - 2).fill(0), 0x81, [0, 0, 8, 8, 6][i]]);
    assert.deepEqual([...got], want);
    assert.equal(papers.length, 1);
    assert.equal(papers[0].height, 8 + 16 + 24);        // the margins and two rows
    const line = [...papers[0].dots.slice(8 * 160, 8 * 160 + 8)];
    assert.deepEqual(line, [0, 1, 2, 3, 0, 1, 2, 3]);
    assert.ok(papers[0].dots.slice(24 * 160).every(d => d === 0));
  });

  check('it is busy for a while, then done', () => {
    const { send, wait } = alone();
    send(START); send(DATA, rows()); send(DATA); send(PRINT, plain);
    assert.equal(send(STATUS), 6);
    wait(200);
    assert.equal(send(STATUS), 4);
    assert.equal(send(START), 0);
  });

  check('packed data', () => {
    const { send, papers } = alone();
    // 128 and 128 and 128 and 128 and 126 the same, then two as they are
    const packed = [...[1, 2, 3, 4].flatMap(() => [0xFE, 0xFF]), 0xFC, 0xFF, 0x01, 0x00, 0xFF];
    send(START);
    assert.equal(send(DATA, packed, 1), 0);
    send(DATA); send(PRINT, plain);
    assert.equal(papers[0].height, 16);
    assert.ok(papers[0].dots.slice(0, -8).every(d => d === 3));
    assert.deepEqual([...papers[0].dots.slice(-8)], Array(8).fill(2));
  });

  check('prints without a margin between them are one paper', () => {
    const { send, papers } = alone();
    for (const margins of [0x10, 0x00, 0x03, 0x00]) {
      send(START); send(DATA, rows()); send(DATA); send(PRINT, [1, margins, 0xE4, 0x40]);
    }
    assert.deepEqual(papers.map(p => p.height), [8 + 16 + 16 + 16 + 24, 16]);
  });

  check('the palette chooses the shades', () => {
    const { send, papers } = alone();
    send(START); send(DATA, rows()); send(DATA); send(PRINT, [1, 0, 0x1B, 0x40]);
    assert.deepEqual([...papers[0].dots.slice(0, 4)], [3, 2, 1, 0]);
  });

  check('a damaged packet is refused', () => {
    const { send, printer, papers } = alone();
    send(START);
    const bad = packet(DATA, rows());
    bad[100] ^= 1;
    assert.equal(bad.map(b => printer.byte(b)).at(-1), 1);
    send(DATA); send(PRINT, plain);
    assert.equal(papers.length, 0);
  });

  check('a packet that breaks off is forgotten', () => {
    const { send, wait, printer } = alone();
    packet(DATA, rows()).slice(0, 50).forEach(b => printer.byte(b));
    wait(20);
    assert.equal(send(STATUS), 0);
    assert.deepEqual([0x12, 0x88, 0x88].map(b => printer.byte(b)), [0, 0, 0]);
    assert.deepEqual(packet(START).slice(1).map(b => printer.byte(b)).slice(-2), [0x81, 0]);
  });
  console.log(`All ${checks} printer checks passed`);
}
