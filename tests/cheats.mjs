// cheats.mjs — checks cheat codes and the value search (player/js/cheats.js).
//
// Usage: node tests/cheats.mjs [<core.wasm> <rom>]...
//
// Alone, it checks the code decoders against published codes, and the
// engine and search on a small made-up memory. For each core and ROM given
// it also checks the core's cheat interface: the RAM blocks are where
// emu_ram_find says, a ROM patch applies and comes off without a trace, a
// held value stays, and save states don't carry cheats.
// Node 26 can hang on exit without this (see core_contract.mjs).
import { setFlagsFromString } from 'node:v8';
setFlagsFromString('--no-concurrent-sparkplug');
import { readFileSync } from 'node:fs';
import { basename } from 'node:path';
import assert from 'node:assert/strict';
import { parseCodes, writeCht, readCht, CheatEngine, MemorySearch, addressText,
  holdCode } from '../player/js/cheats.js';
import { Core } from '../player/js/core.js';

// All writes of a code; the only write as [address, value, compare]; and a code
// that must be refused, with the reason.
const ops = (system, text, type) => parseCodes(system, text, type)
  .program.flatMap(s => s.ops ?? []);
const one = (system, text) => {
  const o = ops(system, text);
  assert.equal(o.length, 1);
  return [o[0].addr, o[0].value, o[0].compare];
};
const fails = (system, text, re, type) => assert.throws(() => parseCodes(system, text, type), re);

// ---- decoders ----
assert.deepEqual(one('nes', 'SXIOPO'), [0x91D9, 0xAD, -1]);          // the usual worked example
assert.deepEqual(one('nes', 'GOSSIP'), [0xD1DD, 0x14, -1]);
assert.deepEqual(one('nes', 'ZEXPYGLA'), [0x94A7, 0x02, 0x03]);
assert.deepEqual(one('nes', '00075A09'), [0x075A, 9, -1]);
assert.deepEqual(one('nes', '8123?AA:BB'), [0x8123, 0xBB, 0xAA]);
assert.deepEqual(one('gb', '010238CD'), [0xCD38, 2, undefined]);
assert.deepEqual(one('gb', '910238DD'), [0x1DD38, 2, undefined]);
assert.deepEqual(one('gb', '00CD38-02'), [0xCD38, 2, undefined]);
assert.deepEqual(one('gb', '3EA-0BD-E66').slice(0, 2), [0x2A0B, 0x3E]);
assert.deepEqual(one('snes', '7E0DBE63'), [0x7E0DBE, 0x63, -1]);
assert.equal(parseCodes('snes', '7E0DBE:0063 7E0DBE63').format, 'Address and value, Action Replay');
fails('nes', 'SXIOPQ', /isn't a code/);
fails('gb', '01020080', /isn't in RAM/);
fails('snes', '', /Enter a code/);

// The Super Nintendo's Game Genie, by encoding every address bit as the
// device does and reading it back.
for (let bit = 0; bit < 24; bit++) {
  const order = 'ijklqrstopabcduvwxefghmn', place = 'abcdefghijklmnopqrstuvwx';
  const r = 1 << (23 - order.indexOf(place[23 - bit]));
  const code = [0xA, 0x5, ...hexDigits(r, 6)].map(n => 'DF4709156BC8A23E'[n]).join('');
  assert.deepEqual(one('snes', `${code.slice(0, 4)}-${code.slice(4)}`), [2 ** bit, 0xA5, -1]);
}
function hexDigits(v, n) { return [...v.toString(16).padStart(n, '0')].map(c => parseInt(c, 16)); }

// Master codes published for Pokemon Emerald and Ruby decrypt to the
// games' own IDs, so they are recognized and hold nothing to run; the code
// after them does.
fails('gba', 'D8BAE4D9 4864DCE5\nA86CDBA5 19BA49B3', /only a master code/);
fails('gba', '9E6AC862 823AB7A8 46B7D9E4 A709E9E1', /only a master code/);
{
  const r = parseCodes('gba', 'D8BAE4D9 4864DCE5 A86CDBA5 19BA49B3 BFF956FA 2F9EC50D');
  assert.equal(r.format, 'Action Replay v3');
  assert.deepEqual([r.program[0].ops[0].addr, r.program[0].ops[0].size, r.program[0].ops[0].value],
    [0x02025EE0, 2, 0x44]);
}
// CodeBreaker's encryption: Ruby's encrypted master code.
fails('gba', '9266FA6C 97BD 905B5ED3 5F81', /only a master code/);
assert.deepEqual(ops('gba', '32001234 0063').map(o => [o.addr, o.size, o.value]),
  [[0x02001234, 1, 0x63]]);
assert.deepEqual(ops('gba', '82001234:0063').map(o => [o.addr, o.size]), [[0x02001234, 2]]);
assert.deepEqual(ops('gba', '02001234:0063').map(o => [o.op, o.addr, o.size]),
  [['auto', 0x02001234, 2]]);
assert.equal(parseCodes('gba', '02001234 00000063').format, 'GameShark (unencrypted)');
assert.equal(parseCodes('gba', '6000ABCD 10001234').program[0].ops[0].addr, 0x0801579A);
fails('gba', '12345678 9ABCDEF1', /doesn't look like/);
fails('gba', '12345', /isn't a whole code/);
fails('gba', '82001234', /isn't a whole code/);
fails('gba', '82001234 0063', /CodeBreaker/, 'gs');

// The Nintendo 64's GameShark: a byte, two bytes, a test and a repeat.
{
  const o = text => ops('n64', text).map(x => [x.op, x.addr, x.size, x.value]);
  assert.deepEqual(o('8033B21E 0008'), [['write', 0x8033B21E, 1, 8]]);
  assert.deepEqual(o('8133B176 0C00+A033B21E 0008'),
    [['write', 0x8033B176, 2, 0xC00], ['write', 0x8033B21E, 1, 8]]);
  assert.deepEqual(o('8133B176:0C00'), [['write', 0x8033B176, 2, 0xC00]]);
  assert.deepEqual(o('8033B21E:0008'), [['auto', 0x8033B21E, 2, 8]]);          // a plain address
  assert.deepEqual(o('8033B21E:08'), [['auto', 0x8033B21E, 1, 8]]);
  // as RetroArch writes it
  assert.deepEqual(o('8033B21E+0008'), o('8033B21E 0008'));
  assert.deepEqual(parseCodes('n64', 'D133AFA0 0020\n8133B1BC 4220').program[0],
    { if: { addr: 0x8033AFA0, size: 2, cmp: '=', value: 0x20 }, skip: 1 });
  const r = ops('n64', '50000402 FFFF\n81000010 0005')[0];
  assert.deepEqual([r.count, r.step, r.inc, r.size], [4, 2, -1, 2]);
  fails('n64', '8833B21E 0008', /waits for the button/);
  fails('n64', '50000402 0001', /repeats the code after it/);
  fails('n64', '8133B177 0C00', /even address/);
  fails('n64', '8033B21E', /isn't a whole code/);
  fails('n64', 'DE000400 0000', /only a master code/);
  assert.equal(holdCode('n64', 0x8033B21E, 2, 300), '8033B21E:012C');
}

// The Virtual Boy has plain addresses only.
assert.deepEqual(ops('vb', '05001234:0A').map(x => [x.addr, x.size, x.value]),
  [[0x05001234, 1, 10]]);
assert.equal(holdCode('vb', 0x05001234, 1, 10), '05001234:0A');
fails('vb', 'SXIOPO', /isn't a code/);
// And so does the Game & Watch.
assert.deepEqual(ops('gw', '0012:09').map(x => [x.addr, x.size, x.value]), [[0x12, 1, 9]]);
assert.equal(holdCode('gw', 0x12, 1, 9), '0012:09');

// And the Pokémon Mini.
assert.deepEqual(ops('pm', '1234:0A').map(x => [x.addr, x.size, x.value]), [[0x1234, 1, 10]]);
assert.equal(holdCode('pm', 0x1234, 1, 10), '1234:0A');

// ---- cheat files ----
{
  const list = [
    { name: 'Lives "99"', code: '010238CD\n00CD38-02', type: 'auto', on: true },
    { name: 'Müńze = 5', code: '02001234:0063', type: 'ar3', on: false },
  ];
  assert.deepEqual(readCht(writeCht(list)),
    { list: [{ ...list[0], name: "Lives '99'" }, list[1]], skipped: 0 });
  assert.deepEqual(readCht(writeCht([])), { list: [], skipped: 0 });
  // As RetroArch writes them, with Windows line ends and out of order.
  const r = readCht('cheats = "3"\r\n\r\ncheat1_desc = "B"\r\ncheat1_code = ' +
    '"82001234+0063+82001236+0001"\r\ncheat1_enable = false\r\ncheat0_desc = "A"\r\ncheat0_code ' +
    '= "SXIOPO+GOSSIP"\r\ncheat0_enable = "true"\r\ncheat2_desc = "C"\r\ncheat2_address = ' +
    '"5"\r\ncheat2_code = ""\r\n');
  assert.deepEqual([r.list.map(c => [c.name, c.on]), r.skipped], [[['A', true], ['B', false]], 1]);
  assert.equal(ops('nes', r.list[0].code).length, 2);
  assert.deepEqual(ops('gba', r.list[1].code).map(o => o.addr), [0x02001234, 0x02001236]);
  assert.throws(() => readCht('hello'), /isn't a cheat file/);
}

// ---- the engine, on a made-up GBA memory ----
function fake(size = 0x100) {
  const bytes = new Uint8Array(size + 1), romAt = {}, orig = { 0x08000100: 0x11 };
  return {
    bytes: () => bytes, aligned: true, buttons: 0x3FF, romAt,
    ram: a => (a >>> 24 === 2 && (a & 0xFFFFFF) < size ? (a & 0xFFFFFF) + 1 : 0),
    patchRom: (a, v, c) => { if (c >= 0 && orig[a] !== c) return 0; romAt[a] = v; return 1; },
    unpatchRom: () => { for (const k in romAt) delete romAt[k]; },
    keys() { return this.buttons; },
    at: a => bytes[a + 1], put: (a, v) => { bytes[a + 1] = v; },
  };
}
const play = (mem, text, type) => {
  const e = new CheatEngine(mem);
  e.set([parseCodes('gba', text, type).program]);
  e.run();
};
{
  let m = fake();
  play(m, '72000010 0001\n32000020 0005\n32000021 0006');      // if = , else skip one
  assert.deepEqual([m.at(0x20), m.at(0x21)], [0, 6]);
  m.put(0x10, 1);
  play(m, '72000010 0001\n32000020 0005\nE2000020 0002');
  assert.equal(m.at(0x20), 7);
  play(m, '42000040 0102\n00100003 0004');                      // a slide of 3, by 4, adding 10h
  assert.deepEqual([0x40, 0x44, 0x48, 0x4C].map(m.at), [0x02, 0x12, 0x22, 0]);
  play(m, '52000050 0008\n11223344 5566\n77880000 0000');
  assert.deepEqual([0x50, 0x55, 0x57, 0x58].map(m.at), [0x11, 0x66, 0x88, 0]);
  play(m, 'B2000060 0000\n32000061 0001');                       // signed: 0 > 0 is false
  assert.equal(m.at(0x61), 0);
  play(m, 'D0000020 0001\n32000062 0001');
  assert.equal(m.at(0x62), 0);
  m.buttons = 0x3FE;                                             // A held
  play(m, 'D0000020 0001\n32000062 0001');
  assert.equal(m.at(0x62), 1);

  m = fake();                                                    // Action Replay v3
  play(m, '00200010 00000307', 'ar3');
  assert.deepEqual([0x0F, 0x10, 0x13, 0x14].map(m.at), [0, 7, 7, 0]);
  const block = '88200020 00000001\n00200030 0000000A\n00000000 60000000\n00200030 ' +
    '0000000B\n00000000 40000000\n00200031 0000000C';
  play(m, block, 'ar3');
  assert.deepEqual([m.at(0x30), m.at(0x31)], [0x0B, 0x0C]);
  m.put(0x20, 1);
  play(m, block, 'ar3');
  assert.deepEqual([m.at(0x30), m.at(0x31)], [0x0A, 0x0C]);
  m.put(0x40, 0x50); m.put(0x43, 2);                             // a pointer to 02000050
  play(m, '40200040 00000209', 'ar3');
  assert.equal(m.at(0x52), 9);
  play(m, '80200052 00000003', 'ar3');
  assert.equal(m.at(0x52), 12);
  play(m, '30000002 000000EE 02000070 02000074\n02000078 00000001', 'gs');
  assert.deepEqual([0x70, 0x74, 0x78].map(m.at), [0xEE, 0xEE, 1]);

  const e = new CheatEngine(m);
  const patch = v => parseCodes('gba', `08000100?${v}:22`).program;
  assert.deepEqual(e.set([patch(11)]), ['']);
  assert.deepEqual(m.romAt, { 0x08000100: 0x22 });
  assert.match(e.set([patch(12)])[0], /doesn't match this game/);
  assert.deepEqual(m.romAt, {});
}

// ---- a big-endian memory kept in swapped words, as the Nintendo 64's ----
{
  const bytes = new Uint8Array(0x100 + 8), base = 8, patched = {};
  const m = { bytes: () => bytes, big: true, aligned: true, swap: 3,
    ram: a => a >>> 8 === 0x800000 ? base + ((a & 0xFF) ^ 3) : 0,
    patchRom: (a, v) => { patched[a] = v; return 1; }, unpatchRom: () => {} };
  const at = a => bytes[m.ram(0x80000000 + a)];
  const go = text => {
    const e = new CheatEngine(m);
    e.set([parseCodes('n64', text).program]);
    e.run();
  };
  go('81000010 1234\n80000013 0056\n50000304 0001\n81000020 00FE');
  assert.deepEqual([0x10, 0x11, 0x12, 0x13, 0x20, 0x21, 0x24, 0x25, 0x28, 0x29, 0x2C].map(at),
    [0x12, 0x34, 0, 0x56, 0, 0xFE, 0, 0xFF, 1, 0, 0]);
  go('D1000010 1234\n80000040 0001\nD3000010 1234\n80000041 0001\n80000042 0001');
  assert.deepEqual([0x40, 0x41, 0x42].map(at), [1, 0, 1]);
  go('B0000100:1122');
  assert.deepEqual(patched, { 0xB0000100: 0x11, 0xB0000101: 0x22 });
  const block = [{ address: 0x80000000, size: 0x100 }];
  const s = new MemorySearch(m, block, 2);
  assert.equal(s.narrow('eq', 0x1234), 1);
  assert.deepEqual(s.results(3), [{ address: 0x80000010, value: 0x1234, before: 0x1234 }]);
  assert.equal(new MemorySearch(m, block, 4).narrow('eq', 0x12340056), 1);
  const b = new MemorySearch(m, block, 1);
  assert.equal(b.narrow('eq', 0x56), 1);
  assert.equal(b.results(1)[0].address, 0x80000013);
}

// ---- the search ----
{                                       // several blocks: places are found in each
  const m = fake(), s = new MemorySearch(m,
    [{ address: 0x02000000, size: 0x10 }, { address: 0x02000020, size: 0x10 }], 1);
  m.put(0x0F, 3);
  m.put(0x10, 3);
  m.put(0x20, 3);
  m.put(0x2F, 3);
  assert.equal(s.narrow('up'), 3);
  assert.deepEqual(s.results(9).map(r => r.address), [0x0200000F, 0x02000020, 0x0200002F]);
  m.put(0x20, 4);
  assert.equal(s.narrow('same'), 2);
  assert.deepEqual(s.results(9).map(r => r.address), [0x0200000F, 0x0200002F]);
}
{
  const m = fake();
  m.put(0x10, 5);
  m.put(0x20, 5);
  m.put(0x31, 5);
  m.put(0x40, 0xFF);
  m.put(0x41, 0xFF);
  const s = new MemorySearch(m, [{ address: 0x02000000, size: 0x100 }], 1);
  assert.equal(s.count, 0x100);
  assert.equal(s.narrow('eq', 5), 3);
  m.put(0x10, 4); m.put(0x20, 6);
  assert.equal(s.narrow('by', -1), 1);
  assert.deepEqual(s.results(9), [{ address: 0x02000010, value: 4, before: 4 }]);
  const u = new MemorySearch(m, [{ address: 0x02000000, size: 0x100 }], 1);
  m.put(0x20, 7); m.put(0x31, 1);
  assert.equal(u.narrow('up'), 1);
  assert.equal(u.narrow('same'), 1);
  assert.equal(new MemorySearch(m, [{ address: 0x02000000, size: 0x100 }], 2).narrow('eq', -1), 1);
  assert.equal(holdCode('gba', 0x02000040, 2, -1), '02000040:FFFF');
  assert.equal(addressText('gb', 0x1D123), '1D123');
}
console.log('PASS  cheat codes: decoders, engine and value search');

// ---- real cores ----
const args = process.argv.slice(2);
for (let k = 0; k + 1 < args.length; k += 2) {
  const instance = async () => {
    const { instance: i } = await WebAssembly.instantiate(readFileSync(args[k]), {});
    i.exports._initialize?.();
    const core = new Core(i.exports);
    core.loadRom(new Uint8Array(readFileSync(args[k + 1])));
    for (let f = 0; f < 60; f++) core.runFrame();
    return core;
  };
  const core = await instance(), mem = core.cheatMemory(), system = core.info.system_id;
  const blocks = mem.blocks();
  assert.ok(blocks.length, 'no RAM blocks');
  for (const b of blocks) {
    const p = mem.ram(b.address) - mem.swap;
    assert.ok(p > 0 && b.size, `block ${addressText(system, b.address)} not found`);
    for (let i = 0; i < b.size; i++)
      assert.equal(mem.ram(b.address + i), p + (i ^ mem.swap),
        `address ${addressText(system, b.address + i)}`);
  }
  // A held value is there after the frame's writes, and off again when the
  // cheat is off.
  const engine = new CheatEngine(mem), first = blocks[0].address + blocks[0].size - 0x20;
  engine.set([parseCodes(system, `${addressText(system, first)}:A5`).program]);
  engine.run();
  assert.equal(mem.bytes()[mem.ram(first)], 0xA5);
  // ROM: change a byte, see it read back changed where the ROM is changed
  // in place, then undo it and check that the game runs on as if nothing
  // had happened.
  const plain = await instance(), patched = await instance(), pm = patched.cheatMemory();
  const at = { nes: 0xFFF0, gb: 0x3FF0, gba: 0x08000200, snes: 0x00FFB0, n64: 0xB0006000,
    vb: 0x07003000, gw: 0x1FF0, pm: 0x3000 }[system];
  assert.ok(pm.patchRom(at, 0x5A, -1), 'ROM patch refused');
  assert.ok(pm.patchRom(at, 0x5B, -1), 'second ROM patch refused');
  const state = patched.saveState();
  pm.unpatchRom();
  assert.deepEqual(patched.saveState(), state, 'a patch is in the save state');
  for (let f = 0; f < 120; f++) { plain.runFrame(); patched.runFrame(); }
  assert.deepEqual(Buffer.from(patched.saveState()), Buffer.from(plain.saveState()),
    'the game ran differently after a patch was undone');
  assert.equal(pm.patchRom(system === 'gba' ? 0x02000000 : system === 'snes' ? 0x7E0000
    : system === 'n64' ? 0x80000000 : system === 'vb' ? 0x05000000 : system === 'gw' || system === 'pm' ? 0
    : 0xC000 & (system === 'nes' ? 0 : 0xFFFF), 1, -1), 0);
  console.log(`PASS  ${system} ${basename(args[k + 1])}: ${blocks.length} RAM blocks, ROM patches`);
}
