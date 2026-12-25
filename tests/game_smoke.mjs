// game_smoke.mjs — plays many games for a short time each and flags problems.
//
// Usage: node tests/game_smoke.mjs <core.wasm> <out folder> <rom or folder>...
//          [--seconds N] [--jobs N]
//
// Each game runs headless with a fixed button script: idle for 4 seconds,
// then Start and A taps in turn every 1.5 seconds, so most games get past
// their title screen. No game is changed or copied.
//
// Writes to the out folder:
//   results.csv          one row per game (see COLUMNS)
//   shots/<n>.png        the last frame of each game
//   sheet-<k>.png        contact sheets of 100 last frames, numbered in order
//
// Flags (the "flags" column):
//   load-failed   the core refused the file (the reason is in "detail")
//   crashed       the core trapped (a bug in the core)
//   cpu-locked    Game Boy: the game ran an illegal instruction
//   blank         the last frame is a single color
//   frozen        the picture didn't change in the last 10 seconds
//   silent        no sound at all during the run
// A flag is a reason to look, not proof of a fault: a game can be paused on
// a still screen, or silent on purpose.
import { setFlagsFromString } from 'node:v8';
setFlagsFromString('--no-concurrent-sparkplug');   // see core_contract.mjs
import { readFileSync, writeFileSync, mkdirSync, readdirSync, statSync } from 'node:fs';
import { join, extname, basename, resolve } from 'node:path';
import { deflateSync } from 'node:zlib';
import { Worker, isMainThread, parentPort, workerData } from 'node:worker_threads';
import { cpus } from 'node:os';
import { createHash } from 'node:crypto';

const COLUMNS = ['n', 'file', 'flags', 'detail', 'colors', 'changes_last_10s', 'audio_peak',
  'ms_per_frame'];
const BTN_A = 1 << 4, BTN_START = 1 << 10;

// ---------------------------------------------------------------- PNG
// The checksum at the end of each PNG chunk.
function crc32(buf) {
  let c, crc = 0xFFFFFFFF;
  for (let n = 0; n < buf.length; n++) {
    c = (crc ^ buf[n]) & 0xFF;
    for (let k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320 ^ (c >>> 1) : c >>> 1;
    crc = (crc >>> 8) ^ c;
  }
  return (crc ^ 0xFFFFFFFF) >>> 0;
}
// A picture as a PNG file, without any library.
function png(rgba, w, h) {
  const rows = Buffer.alloc((w * 3 + 1) * h);
  for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) {
    const s = (y * w + x) * 4, d = y * (w * 3 + 1) + 1 + x * 3;
    rows[d] = rgba[s]; rows[d + 1] = rgba[s + 1]; rows[d + 2] = rgba[s + 2];
  }
  const chunk = (t, b) => { const l = Buffer.alloc(4); l.writeUInt32BE(b.length);
    const tb = Buffer.concat([Buffer.from(t), b]);
    const c = Buffer.alloc(4);
    c.writeUInt32BE(crc32(tb));
    return Buffer.concat([l, tb, c]);
  };
  const ihdr = Buffer.alloc(13);
  ihdr.writeUInt32BE(w, 0);
  ihdr.writeUInt32BE(h, 4);
  ihdr[8] = 8;
  ihdr[9] = 2;
  return Buffer.concat([Buffer.from([0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A]),
    chunk('IHDR', ihdr), chunk('IDAT', deflateSync(rows)), chunk('IEND', Buffer.alloc(0))]);
}

// ---------------------------------------------------------------- one game
// Plays one game with the button script and returns what was measured.
function play(module, file, seconds) {
  const out = { flags: [], detail: '', colors: 0, changes: 0, peak: 0, ms: 0, frame: null, w: 0,
    h: 0 };
  let e;
  try {
    e = new WebAssembly.Instance(module, {}).exports;
    if (e._initialize) e._initialize();
    const mem = () => new Uint8Array(e.memory.buffer);
    const rom = readFileSync(file);
    const ptr = e.emu_rom_buffer(rom.length);
    if (!ptr) { out.flags.push('load-failed'); out.detail = 'too large'; return out; }
    mem().set(rom, ptr);
    if (e.emu_load_rom(rom.length) !== 0) {
      const p = e.emu_error(), m = mem();
      let s = '';
      for (let i = p; m[i]; i++) s += String.fromCharCode(m[i]);
      out.flags.push('load-failed'); out.detail = s; return out;
    }
    const info = new DataView(e.memory.buffer, e.emu_info());
    const fps = info.getUint32(32, true) / info.getUint32(36, true) || 60;  // fps_num / fps_den
    const frames = Math.round(seconds * (Number.isFinite(fps) && fps > 1 ? fps : 60));
    const tail = Math.round(10 * (fps > 1 ? fps : 60));
    const hashes = new Set();
    const t0 = performance.now();
    for (let f = 0; f < frames; f++) {
      // The button script described at the top.
      const t = f - Math.round(4 * fps);
      let btn = 0;
      if (t >= 0) {
        const phase = t % Math.round(3 * fps);
        if (phase < 6) btn = BTN_START;
        else if (phase >= Math.round(1.5 * fps) && phase < Math.round(1.5 * fps) + 6) btn = BTN_A;
      }
      e.emu_set_input(0, btn);
      e.emu_run_frame();
      const n = e.emu_audio_frames();
      if (n) {
        const a = new Int16Array(e.memory.buffer, e.emu_audio_buffer(), n * 2);
        for (let i = 0; i < a.length; i += 7) {
          const v = Math.abs(a[i]);
          if (v > out.peak) out.peak = v;
        }
      }
      // In the last 10 seconds, count the different pictures.
      if (f >= frames - tail && f % 6 === 0) {
        const w = e.emu_video_width(), h = e.emu_video_height();
        hashes.add(createHash('sha1')
          .update(new Uint8Array(e.memory.buffer, e.emu_video_buffer(), w * h * 4))
          .digest('base64'));
      }
    }
    out.ms = (performance.now() - t0) / frames;
    out.changes = hashes.size - 1;
    const w = out.w = e.emu_video_width(), h = out.h = e.emu_video_height(),
      pitch = e.emu_video_pitch();
    const src = new Uint8Array(e.memory.buffer, e.emu_video_buffer(), pitch * h);
    const fb = new Uint8Array(w * h * 4), colors = new Set();
    for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) {
      const s = y * pitch + x * 4, d = (y * w + x) * 4;
      fb[d] = src[s];
      fb[d + 1] = src[s + 1];
      fb[d + 2] = src[s + 2];
      fb[d + 3] = 255;
      colors.add((src[s] << 16) | (src[s + 1] << 8) | src[s + 2]);
    }
    out.frame = fb; out.colors = colors.size;
    if (e.gb_debug_cpu_locked && e.gb_debug_cpu_locked()) out.flags.push('cpu-locked');
    if (colors.size <= 1) out.flags.push('blank');
    if (out.changes === 0) out.flags.push('frozen');
    if (out.peak === 0) out.flags.push('silent');
  } catch (err) {
    out.flags.push('crashed'); out.detail = String(err.message || err);
  }
  return out;
}

// ---------------------------------------------------------------- workers
if (!isMainThread) {
  const module = new WebAssembly.Module(readFileSync(workerData.core));
  parentPort.on('message', ({ n, file }) => {
    const r = play(module, file, workerData.seconds);
    if (r.frame) writeFileSync(join(workerData.out, 'shots', `${n}.png`), png(r.frame, r.w, r.h));
    parentPort.postMessage({ n, file, flags: r.flags, detail: r.detail, colors: r.colors,
      changes: r.changes, peak: r.peak, ms: r.ms, w: r.w, h: r.h, frame: r.frame });
  });
} else {
  const args = process.argv.slice(2);
  const opt = (name, def) => {
    const i = args.indexOf(name);
    if (i < 0) return def;
    const v = args[i + 1];
    args.splice(i, 2);
    return Number(v);
  };
  const seconds = opt('--seconds', 30), jobs = opt('--jobs', Math.max(1, cpus().length - 2));
  const [core, out, ...inputs] = args;
  if (!core || !out || !inputs.length) {
    console.error('usage: node tests/game_smoke.mjs <core.wasm> <out folder> <rom or folder>... ' +
      '[--seconds N] [--jobs N]');
    process.exit(2);
  }
  const module = new WebAssembly.Module(readFileSync(core));
  const e = new WebAssembly.Instance(module, {}).exports;
  if (e._initialize) e._initialize();
  const m = new Uint8Array(e.memory.buffer);
  let ext = '';
  const p = new DataView(e.memory.buffer).getUint32(e.emu_info() + 20, true);
  for (let i = p; m[i]; i++) ext += String.fromCharCode(m[i]);
  // The file types the core says it plays.
  const exts = new Set(ext.split(',').map(s => '.' + s.trim().toLowerCase()));

  const files = [];
  const add = f => {
    const st = statSync(f);
    if (st.isDirectory()) { for (const c of readdirSync(f).sort()) add(join(f, c)); }
                     else if (exts.has(extname(f).toLowerCase())) files.push(resolve(f)); };
  inputs.forEach(add);
  mkdirSync(join(out, 'shots'), { recursive: true });
  console.log(`${files.length} games (${[...exts].join(' ')}), ${seconds} s each, ` +
    `${jobs} at a time`);

  // Each worker plays one game at a time and gets the next when it is done.
  const results = new Array(files.length);
  let next = 0, done = 0;
  const t0 = Date.now();
  await new Promise(finish => {
    for (let j = 0; j < Math.min(jobs, files.length); j++) {
      const w = new Worker(new URL(import.meta.url), { workerData: { core, seconds, out } });
      const feed = () => {
        if (next < files.length) {
          const n = next++;
          w.postMessage({ n, file: files[n] });
        } else w.terminate();
      };
      w.on('message', r => {
        results[r.n] = r; done++;
        if (r.flags.length)
          console.log(`${String(r.n).padStart(5)}  ${r.flags.join(',').padEnd(22)} ` +
            `${basename(r.file)}${r.detail ? '  — ' + r.detail : ''}`);
        if (done % 100 === 0)
          console.log(`  … ${done}/${files.length} (${Math.round((Date.now() - t0) / 1000)} s)`);
        if (done === files.length) finish();
        feed();
      });
      w.on('error', err => { console.error(err); });
      feed();
    }
  });

  // Contact sheets: 10 x 10 frames at half size, numbered by game.
  const cells = 100, cols = 10;
  for (let k = 0; k * cells < results.length; k++) {
    const part = results.slice(k * cells, (k + 1) * cells);
    const cw = Math.max(...part.map(r => r.w || 160)) >> 1,
      ch = Math.max(...part.map(r => r.h || 144)) >> 1;
    const W = cols * (cw + 2), H = Math.ceil(part.length / cols) * (ch + 2);
    const sheet = new Uint8Array(W * H * 4).fill(64);
    part.forEach((r, i) => {
      const ox = (i % cols) * (cw + 2), oy = Math.floor(i / cols) * (ch + 2);
      if (!r.frame) {
        for (let y = 0; y < ch; y++) for (let x = 0; x < cw; x++) {
          const d = ((oy + y) * W + ox + x) * 4;
          sheet[d] = 200;
          sheet[d + 1] = 0;
          sheet[d + 2] = 0;
        }
        return;
      }
      for (let y = 0; y < ch; y++) for (let x = 0; x < cw; x++) {
        const s = ((y * 2) * r.w + x * 2) * 4, d = ((oy + y) * W + ox + x) * 4;
        sheet[d] = r.frame[s]; sheet[d + 1] = r.frame[s + 1]; sheet[d + 2] = r.frame[s + 2];
      }
    });
    writeFileSync(join(out, `sheet-${k}.png`), png(sheet, W, H));
  }

  // Quotes a CSV value where it needs it.
  const q = v => /[",\n]/.test(v) ? `"${String(v).replace(/"/g, '""')}"` : String(v);
  writeFileSync(join(out, 'results.csv'), [COLUMNS.join(','), ...results.map(r =>
    [r.n, r.file, r.flags.join(' '), r.detail, r.colors, r.changes, r.peak, r.ms.toFixed(2)].map(q)
      .join(','))].join('\n') + '\n');
  const count = f => results.filter(r => r.flags.includes(f)).length;
  console.log(`\nDone in ${Math.round((Date.now() - t0) / 1000)} s. ` +
    ['load-failed', 'crashed', 'cpu-locked', 'blank', 'frozen',
      'silent'].map(f => `${f}: ${count(f)}`).join(', '));
  console.log(`No flags: ${results.filter(r => !r.flags.length).length}/${results.length}. ` +
    `Results in ${out}`);
}
