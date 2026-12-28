// capture.mjs — checks the names and sizes of pictures and clips
// (player/js/capture.js). The recording itself is checked in the browser, by
// player_e2e.mjs.
//
// Usage: node tests/capture.mjs
import assert from 'node:assert/strict';
globalThis.HTMLCanvasElement = class {};
const { clipSize, captureName, clipType, canStream } = await import('../player/js/capture.js');

const at = new Date(2026, 0, 5, 9, 7, 3);
assert.equal(captureName('Kirby', 'png', at), 'Kirby 2026-01-05 09.07.03.png');
assert.equal(captureName('A/B: C?', 'mp4', at), 'A_B_ C_ 2026-01-05 09.07.03.mp4');
assert.equal(captureName(' ', 'mp4', at), 'Game 2026-01-05 09.07.03.mp4');

assert.deepEqual(clipSize(1440, 1080), { w: 1440, h: 1080 });
assert.deepEqual(clipSize(2880, 2160), { w: 1440, h: 1080 });   // no larger than players take
assert.deepEqual(clipSize(160, 144), { w: 534, h: 480 });       // no smaller than is clear
for (const [w, h] of [[333, 777], [2000, 301], [1, 1], [5000, 100], [901, 1601]]) {
  const size = clipSize(w, h);
  assert.ok(size.w % 2 === 0 && size.h % 2 === 0 && size.w <= 1920 && size.h <= 1080,
    `${w}x${h}: ${size.w}x${size.h}`);
}
// Without a recorder there are no clips, and nothing fails.
assert.equal(clipType(), null);
assert.equal(canStream, false);
console.log('pictures and clips: PASS');
