// gw_picture.mjs — checks how a Game & Watch game's picture is made: reading
// the game's ZIP, its drawing and its artwork (player/js/rom.js and gw.js),
// and what the core then shows (cores/gw/gw_picture.c). Everything is made up.
//
// Usage: node tests/gw_picture.mjs [core.wasm]
// Node 26 can hang on exit without this (see core_contract.mjs).
import { setFlagsFromString } from 'node:v8';
setFlagsFromString('--no-concurrent-sparkplug');
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { Core } from '../player/js/core.js';
import { fillShapes, gwPicture, pathLines, readDrawing, readLayout } from '../player/js/gw.js';
import { readGameFile } from '../player/js/rom.js';
import { writeZip } from '../player/js/backup.js';
import { buildRom } from './gw_synthetic_rom.mjs';

const zip = async files => new Uint8Array(await (await writeZip(Object.entries(files)
  .map(([name, content]) => ({ name, bytes: new Uint8Array(Buffer.from(content)) }))))
  .arrayBuffer());
const file = async (name, files) => new File([await zip(files)], name);
const every = { x: 0, y: 0, w: 100, h: 100 };
const filled = (d, rule) => {
  const f = fillShapes([{ lines: pathLines(d), evenOdd: rule, opacity: 1 }], 1, 1, 0, 0, every);
  return { ...f, mask: [...f.mask] };
};

// ---- outlines: whole dots, half dots, holes, and both ways to write them ----
assert.deepEqual(filled('M1 2h2v1h-2z'), { x: 1, y: 2, w: 2, h: 1, mask: [255, 255] });
assert.deepEqual(filled('M 1.5,2 L 3,2 3,3 1.5,3 Z').mask, [128, 255]);
const hole = 'M0 0H3V3H0ZM1 1H2V2H1Z';
assert.equal(filled(hole, false).mask[4], 255);
assert.equal(filled(hole, true).mask[4], 0);
assert.equal(filled('M0 0H3V3H0ZM1 1V2H2V1Z', false).mask[4], 0);      // wound the other way
const round = filled('M10 0C15.52 0 20 4.48 20 10S20 20 10 20z'.replace('S20 20 10 20',
  'C20 15.52 15.52 20 10 20')).mask.reduce((a, b) => a + b) / 255;
assert.ok(Math.abs(round - Math.PI * 50) < 1.5, `half a circle of ${round} dots`);

// ---- the drawing: two segments, one by a style and a turned group ----
const SVG = `<?xml version="1.0"?><!-- <g> --><svg viewBox="0 0 20 10" width="1">
  <style>.a{fill:#000;fill-opacity:0.5}</style><rect width="20" height="10" fill="#fff"/>
  <g><title>0.3.0</title><path d="M2 2h4v4h-4z"/></g>
  <g transform="translate(12 2)">
    <rect class="a" width="4" height="4"><title>0.3.2</title></rect></g>
  <path d="M0 0h1v1z"><title>nothing</title></path></svg>`;
const drawing = readDrawing(SVG, 'sm510');
assert.deepEqual([drawing.width, drawing.height, drawing.light], [20, 10, false]);
assert.deepEqual(drawing.shapes.map(s => [s.segment, s.opacity, s.lines[0][0]]),
  [[12, 1, 2], [14, 0.5, 12]]);
assert.equal(readDrawing(SVG.replaceAll('#000', '#fff')
  .replace('<path d="M2', '<path fill="#fff" d="M2'), 'sm510').light, true);

// ---- the artwork: a green back, a case with a red button when Game A is down
const LAY = `<mamelayout version="2"><!-- made up -->
  <element name="Back"><image file="back.png"/></element>
  <element name="Red" defstate="2"><image state="1" file="red.png" /></element>
  <view name="Unit Only"><bounds x="0" y="0" width="40" height="20"/>
    <element ref="Back"><bounds x="0" y="0" width="40" height="20"/></element>
    <screen index="0" blend="multiply"><bounds left="10" top="5" right="30" bottom="15"/></screen>
    <element ref="Red" inputtag="IN.2" inputmask="0x04"><bounds x="0" y="0" width="8" height="8"/>
    </element></view>
  <view name="Background Only (No Shadow)"></view>
  <view name="Background Only"><screen index="0"><bounds x="0" y="0" width="20" height="10"/>
    </screen></view></mamelayout>`;
assert.equal(readLayout(LAY).views.length, 3);
const color = { 'back': [0, 200, 100, 255], 'red': [250, 0, 0, 255] };
const decode = async (bytes, w, h) => {
  const c = color[new TextDecoder().decode(bytes)], out = new Uint8Array(w * h * 4);
  for (let i = 0; i < w * h; i++) out.set(c, i * 4);
  return out;
};
const art = await zip({ 'default.lay': LAY, 'back.png': 'back', 'red.png': 'red' });

// ---- through the ZIP into the core ----
globalThis.fetch = async path => new Response(readFileSync(path));
const wasm = process.argv[2] ?? new URL('../player/cores/gw.wasm', import.meta.url);
const program = buildRom('sm510');
const game = await readGameFile(await file('Made up.zip', { 'xx-01': program, 'screen.svg': SVG,
  'other/xx-02': new Uint8Array(4096) }));
assert.deepEqual([game.system.id, game.name, game.bytes.length], ['gw', 'Made up.zip', 4096]);
await assert.rejects(readGameFile(await file('New.zip', { 'a.bin': new Uint8Array(99),
  'a.svg': SVG })), /2020 and 2021/);
await assert.rejects(readGameFile(new File([art], 'Art.zip')), /Start the game first/);

const core = await Core.create(wasm);
core.loadRom(game.bytes);
const run = (frames, held = 0) => {
  for (let i = 0; i < frames; i++) { core.setInput(0, held); core.runFrame(); }
};
// The color at a place given in shares of the picture.
const at = (x, y) => {
  const v = core.video(), p = Math.floor(y * v.height) * v.pitch + Math.floor(x * v.width) * 4;
  return [...v.data.subarray(p, p + 3)];
};
run(60);
const plainSize = core.video().width;
const show = async (view, artwork) => {
  const r = await gwPicture({ program, ...game.gw }, artwork, view, decode);
  core.setPicture(r.bytes);
  return r.artwork;
};
assert.equal(await show(1, art), true);
assert.ok(core.video().width > plainSize);
assert.deepEqual([core.video().width, core.video().height], [1600, 800]);
// The case, the back between the segments, a segment, and one of half ink.
assert.deepEqual([at(0.9, 0.9), at(0.5, 0.5), at(0.35, 0.45), at(0.6, 0.45)],
  [[0, 200, 100], [0, 200, 100], [0, 0, 0], [0, 100, 50]]);
assert.deepEqual(at(0.1, 0.2), [0, 200, 100]);
run(2, 0x400);
assert.deepEqual(at(0.1, 0.2), [250, 0, 0]);
run(2);
assert.deepEqual(at(0.1, 0.2), [0, 200, 100]);
// The screen alone is ink on white here, and without artwork on a gray.
assert.equal(await show(0, art), true);
assert.deepEqual([at(0.5, 0.5), at(0.2, 0.4), at(0.7, 0.4)],
  [[255, 255, 255], [0, 0, 0], [127, 127, 127]]);
assert.equal(await show(2, art), false);
const gray = at(0.5, 0.5);
assert.ok(gray.every(v => v > 150 && v < 230), `the bare screen is ${gray}`);
assert.deepEqual(at(0.2, 0.4), [0, 0, 0]);
assert.equal(await show(1, null), false);

// The picture is no part of a state, and a damaged one is refused.
const state = core.saveState();
await show(1, art);
assert.deepEqual(core.saveState(), state);
const { bytes } = await gwPicture({ program, ...game.gw }, art, 1, decode);
for (const [word, value] of [[0, 0], [2, 5000], [4, 1500], [8, 99], [9, 9]]) {
  const bad = bytes.slice();
  new DataView(bad.buffer).setUint32(word * 4, value, true);
  assert.throws(() => core.setPicture(bad), /damaged/, `word ${word}`);
}
assert.throws(() => core.setPicture(bytes.slice(0, bytes.length - 400)), /damaged/);
run(5);
assert.equal(core.video().width, plainSize);
console.log('PASS  drawings, artwork, buttons in the picture, and damaged pictures');
