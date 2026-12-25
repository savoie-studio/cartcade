// Quicker controls must change nothing but the picture shown: every sample
// cartridge plays the same with and without looking ahead, and shows what
// will come. (The real frame's own picture isn't shown then, and isn't
// compared: one cut short, as when a console starts, keeps older lines.)
// node tests/run_ahead.mjs [core folder] [game file ...] [--share=i/n] [--frames=n]
import { readFileSync } from 'node:fs';
import { createHash } from 'node:crypto';
import { dirname, extname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { Core } from '../player/js/core.js';
import { samples } from './state_samples.mjs';

const args = process.argv.slice(2).filter(a => !a.startsWith('--'));
const [share, shares] = (process.argv.find(a => a.startsWith('--share='))?.slice(8) ?? '0/1')
  .split('/').map(Number);
const cores = args[0] ?? join(resolve(dirname(fileURLToPath(import.meta.url)), '..'),
  'player/cores');
const games = args.slice(1)
  .map(f => ({ name: f.split('/').pop(), rom: new Uint8Array(readFileSync(f)),
  core: { '.nes': 'nes', '.gb': 'gb', '.gbc': 'gb', '.gba': 'gba', '.sfc': 'snes',
    '.z64': 'n64' }[extname(f)] }));
const modules = {}, FRAMES = +(process.argv.find(a => a.startsWith('--frames='))?.slice(9) ?? 180);
const md5 = b => createHash('md5').update(b).digest('hex');
const buttons = f => (f * 2654435761 >>> 9 & 0xFFF) * (f % 24 < 8);
let failures = 0;
for (const { name, core: id, rom } of (games.length ? games : samples())
    .filter((_, i) => i % shares === share)) {
  modules[id] ??= new WebAssembly.Module(readFileSync(join(cores, `${id}.wasm`)));
  // Plays the game and notes each frame's sound, now and then its state, its
  // picture, and the pictures seen by looking ahead.
  const play = (ahead, percent) => {
    const { exports } = new WebAssembly.Instance(modules[id], {});
    exports._initialize?.();
    const core = new Core(exports), seen = { game: [], picture: [], ahead: [] };
    core.loadRom(rom);
    core.setOverclock(percent);
    const picture = () => { const v = core.video(); return md5(v.data) + v.width; };
    for (let f = 0; f < FRAMES; f++) {
      // The buttons stay for as long as is looked ahead, so what is
      // seen there comes true.
      core.setInput(0, buttons(f - f % 3));
      core.runFrame();
      const a = core.audio();
      seen.game.push(md5(new Uint8Array(a.buffer, a.byteOffset, a.byteLength)) +
        (f % 20 ? '' : md5(core.saveState())));
      seen.picture.push(picture());
      if (ahead) core.peekAhead(ahead, () => {}, () => seen.ahead.push(picture()));
    }
    seen.game.push(md5(core.saveState()));
    return seen;
  };
  const wrong = [];
  for (const percent of [100, 200]) {
    const plain = play(0, percent);
    for (const n of [1, 2]) {
      const looked = play(n, percent);
      if (looked.game.join() !== plain.game.join())
        wrong.push(`the game changed (${n} ahead, ${percent}%)`);
      if (looked.ahead.some((h, f) => f % 3 + n < 3 && f + n < FRAMES &&
          h !== plain.picture[f + n]))
        wrong.push(`not the picture to come (${n} ahead, ${percent}%)`);
    }
  }
  console.log(`${wrong.length ? 'FAIL' : 'ok  '} ` +
    `${name}${wrong.length ? ': ' + wrong.join(', ') : ''}`);
  if (wrong.length) failures++;
}
console.log(failures ? 'FAIL' : 'PASS');
process.exit(failures ? 1 : 0);
