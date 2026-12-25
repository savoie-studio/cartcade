// playthrough.mjs — plays each licensed game for minutes with scripted,
// seeded input, headless, and flags what looks wrong.
//
// Usage:
//   node tests/playthrough.mjs <core.wasm> <out folder> <rom or folder>...
//     [--minutes N] [--jobs N] [--match TEXT]
//   node tests/playthrough.mjs <core.wasm> --frame <rom> <second> <out.png> [--minutes N]
//   --bios <file>[,<file>...]   BIOS or chip files to offer the core first, in order
//   --overclock <percent>      the CPU overclock setting (default 100: off)
//
// Nothing is played aloud and no controller is read: Node has neither.
// Sound is only measured, and input comes only from the script below.
//
// Input: idle 6 s; then Start and A taps in turn for 34 s (through title
// screens and menus); then random "play": short holds of a direction
// (mostly right) with A and B and now and then another button, and every
// 45 s Start twice (out of a pause or a game-over screen). The script is a
// function of the game file's SHA-1 alone, so a run can be replayed
// exactly: --frame shows the screen at any second of it.
//
// Skipped: games whose No-Intro name marks them unlicensed, pirate,
// aftermarket or homebrew, unreleased (prototype, beta, demo, sample,
// kiosk) or not a game (BIOS, test program).
//
// Writes to the out folder:
//   results.csv    one row per game (see COLUMNS)
//   notes.csv      what the core noted (see emu_notes), by how many games
//   sheet-<k>.png  20 games a sheet: a row each, a picture every minute
//   skipped.txt    the files left out, and why
//
// Flags:
//   load-failed      the core refused the file
//   crashed          the core trapped (a core bug)
//   cpu-locked       Game Boy: the game ran an illegal instruction
//   stuck-60s        the picture didn't change for 60 s or more of play
//   blank-30s        a screen of one or two colors for 30 s or more of play
//   silent           no sound during the whole run
//   state-mismatch   loading a save state and replaying the same input
//                    gave a different picture or sound (a state bug)
//   state-failed     a save state could not be made or loaded
//   noted            the core noted something it doesn't fully handle
// A flag is a reason to look, not proof of a fault.
import { setFlagsFromString } from 'node:v8';
setFlagsFromString('--no-concurrent-sparkplug');   // see core_contract.mjs
import { readFileSync, writeFileSync, mkdirSync, readdirSync, statSync } from 'node:fs';
import { join, extname, basename, resolve } from 'node:path';
import { deflateSync } from 'node:zlib';
import { Worker, isMainThread, parentPort, workerData } from 'node:worker_threads';
import { createHash } from 'node:crypto';

const COLUMNS = ['n', 'file', 'flags', 'notes', 'max_stuck_s', 'max_blank_s', 'audio_peak',
  'ms_per_frame'];
const UP = 1, DOWN = 2, LEFT = 4, RIGHT = 8, A = 16, B = 32, X = 64, Y = 128, L = 256, R = 512,
  START = 1024, SELECT = 2048;
const SKIP = new RegExp('\\((Unl|Pirate|Aftermarket|Homebrew|Proto[^)]*|Possible Proto|Beta[^)]*|' +
  'Demo[^)]*|Sample[^)]*|Kiosk[^)]*|Test Program|Program)\\)|\\[BIOS\\]|\\(BIOS\\)', 'i');
const ROUNDTRIP_FRAMES = 120;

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
function png(rgb, w, h) {   // rgb: 3 bytes a pixel
  const rows = Buffer.alloc((w * 3 + 1) * h);
  for (let y = 0; y < h; y++)
    rgb.copy ? rgb.copy(rows, y * (w * 3 + 1) + 1, y * w * 3, (y + 1) * w * 3)
    : rows.set(rgb.subarray(y * w * 3, (y + 1) * w * 3), y * (w * 3 + 1) + 1);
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

// ---------------------------------------------------------------- input script
// A small seeded generator (Marsaglia's xorshift32), so the script depends only
// on the seed.
function rng(seed) {
  let s = seed >>> 0 || 1;
  return () => {
    s ^= s << 13;
    s >>>= 0;
    s ^= s >>> 17;
    s ^= s << 5;
    s >>>= 0;
    return s / 4294967296;
  };
}
// The buttons held in every frame, as described at the top.
function script(seed, frames, fps) {
  const out = new Uint16Array(frames), r = rng(seed), sec = s => Math.round(s * fps);
  const menuEnd = sec(40), period = sec(3);
  for (let f = sec(6); f < Math.min(menuEnd, frames); f++) {
    const p = (f - sec(6)) % period;
    if (p < 6) out[f] = START; else if (p >= sec(1.5) && p < sec(1.5) + 6) out[f] = A;
  }
  let f = menuEnd;
  while (f < frames) {
    const len = sec(0.2 + r() * 1.3);
    const d = r();
    let m = d < 0.40 ? RIGHT : d < 0.55 ? LEFT : d < 0.65 ? UP : d < 0.75 ? DOWN : 0;
    if (r() < 0.4) m |= A;
    if (r() < 0.4) m |= B;
    for (const b of [X, Y, L, R]) if (r() < 0.08) m |= b;
    if (r() < 0.02) m |= SELECT;
    for (let i = 0; i < len && f < frames; i++, f++) {
      // Tap rather than hold the face buttons now and
      // then, for menus and jumps.
      out[f] = i > 10 && r() < 0.15 ? m & ~(A | B) : m;
    }
  }
  for (let t = menuEnd + sec(45); t + sec(1) + 6 < frames; t += sec(45))
    for (let i = 0; i < 6; i++) { out[t + i] = START; out[t + sec(1) + i] = START; }
  return out;
}

// ---------------------------------------------------------------- one game
// A text from the core's memory, up to its ending 0.
function cstr(e, p) {
  const m = new Uint8Array(e.memory.buffer);
  let s = '';
  for (let i = p; m[i]; i++) s += String.fromCharCode(m[i]);
  return s;
}

// Set from the command line, in the main thread and in each worker.
let biosFiles = [], overclock = 100;

// A new core with the BIOS files and the game loaded; { error } if it refuses.
function open(module, file) {
  const e = new WebAssembly.Instance(module, {}).exports;
  if (e._initialize) e._initialize();
  for (const b of biosFiles) {
    const bytes = readFileSync(b), p = e.emu_bios_buffer(bytes.length);
    if (!p) return { e, error: `BIOS ${b}: ${cstr(e, e.emu_error())}` };
    new Uint8Array(e.memory.buffer).set(bytes, p);
    if (e.emu_load_bios(bytes.length) !== 0)
      return { e, error: `BIOS ${b}: ${cstr(e, e.emu_error())}` };
  }
  const rom = readFileSync(file);
  const ptr = e.emu_rom_buffer(rom.length);
  if (!ptr) return { e, error: cstr(e, e.emu_error()) || 'too large' };
  new Uint8Array(e.memory.buffer).set(rom, ptr);
  if (e.emu_load_rom(rom.length) !== 0) return { e, error: cstr(e, e.emu_error()) };
  if (overclock !== 100) e.emu_set_overclock?.(overclock);
  const info = new Uint32Array(e.memory.buffer, e.emu_info(), 16);
  const fps = info[8] / info[9];
  return { e, fps: fps > 1 ? fps : 60, buttons: info[13],
    seed: createHash('sha1').update(rom).digest().readUInt32LE(0) };
}

// The screen as RGB bytes, at half size for the sheets.
function frameRgb(e, half) {
  const w = e.emu_video_width(), h = e.emu_video_height(), pitch = e.emu_video_pitch();
  const src = new Uint8Array(e.memory.buffer, e.emu_video_buffer(), pitch * h);
  const k = half ? 2 : 1, ow = Math.floor(w / k), oh = Math.floor(h / k);
  const out = Buffer.alloc(ow * oh * 3);
  for (let y = 0; y < oh; y++) for (let x = 0; x < ow; x++) {
    const s = y * k * pitch + x * k * 4, d = (y * ow + x) * 3;
    out[d] = src[s]; out[d + 1] = src[s + 1]; out[d + 2] = src[s + 2];
  }
  return { rgb: out, w: ow, h: oh };
}

// Whether the screen is blank, and a hash to see if it changed.
function frameInfo(e) {
  const w = e.emu_video_width(), h = e.emu_video_height(), pitch = e.emu_video_pitch();
  const px = new Uint32Array(e.memory.buffer, e.emu_video_buffer(), (pitch * h) >> 2);
  // Blank: at most two colors (a backdrop, and a border some consoles draw).
  const seen = new Set();
  for (let y = 0; y < h && seen.size <= 2; y += 2) for (let x = 0; x < w; x += 3) {
    seen.add(px[y * (pitch >> 2) + x] & 0xFFFFFF);
    if (seen.size > 2) break;
  }
  const single = seen.size <= 2;
  return { single, hash: createHash('sha1')
    .update(new Uint8Array(e.memory.buffer, e.emu_video_buffer(), pitch * h))
    .digest('base64') };
}

// Plays one game through its script and returns what was measured.
function play(module, file, minutes) {
  const out = { flags: [], notes: '', stuck: 0, blank: 0, peak: 0, ms: 0, thumbs: [], detail: '' };
  let g;
  try {
    g = open(module, file);
    if (g.error) { out.flags.push('load-failed'); out.detail = g.error; return out; }
    const { e, fps } = g;
    const frames = Math.round(minutes * 60 * fps), every = Math.round(60 * fps), sample = 6;
    const input = script(g.seed, frames, fps);
    const playFrom = Math.round(40 * fps);
    const checks = new Set([0.25, 0.5, 0.75].map(p => Math.round(frames * p / sample) * sample));
    let lastHash = '', same = 0, blankRun = 0;
    // One frame, keeping the loudest sound so far.
    const run = f => {
      e.emu_set_input(0, input[f] & g.buttons);
      e.emu_run_frame();
      const n = e.emu_audio_frames();
      if (n) {
        const a = new Int16Array(e.memory.buffer, e.emu_audio_buffer(), n * 2);
        for (let i = 0; i < a.length; i += 5) {
          const v = Math.abs(a[i]);
          if (v > out.peak) out.peak = v;
        }
      }
    };
    // Picture and sound for frames [from, from + count), to compare runs.
    const fingerprint = (from, count) => {
      const h = createHash('sha1');
      for (let f = from; f < from + count && f < frames; f++) {
        run(f);
        const n = e.emu_audio_frames();
        if (n) h.update(new Uint8Array(e.memory.buffer, e.emu_audio_buffer(), n * 4));
        if (f % 10 === 0) h.update(new Uint8Array(e.memory.buffer, e.emu_video_buffer(),
          e.emu_video_pitch() * e.emu_video_height()));
      }
      return h.digest('base64');
    };
    const t0 = performance.now();
    for (let f = 0; f < frames; f++) {
      if (checks.has(f) && !out.flags.includes('state-failed')) {
        // Save, play 2 s, load, play the same 2 s: both must match.
        const size = e.emu_state_save();
        if (!size) {
          out.flags.push('state-failed');
          out.detail ||= 'save: ' + cstr(e, e.emu_error());
        }
        else {
          const saved = new Uint8Array(e.memory.buffer, e.emu_state_buffer(), size).slice();
          const first = fingerprint(f, ROUNDTRIP_FRAMES);
          new Uint8Array(e.memory.buffer, e.emu_state_buffer(), size).set(saved);
          if (e.emu_state_load(size) !== 0) {
            out.flags.push('state-failed');
            out.detail ||= 'load: ' + cstr(e, e.emu_error());
          }
          else if (fingerprint(f, ROUNDTRIP_FRAMES) !== first &&
              !out.flags.includes('state-mismatch')) {
            out.flags.push('state-mismatch'); out.detail ||= `at ${Math.round(f / fps)} s`;
          }
          f += ROUNDTRIP_FRAMES - 1;
          continue;
        }
      }
      run(f);
      if (f % sample === 0) {
        const { single, hash } = frameInfo(e);
        same = hash === lastHash ? same + sample : 0;
        blankRun = single ? blankRun + sample : 0;
        lastHash = hash;
        if (f >= playFrom) {
          out.stuck = Math.max(out.stuck, same / fps);
          out.blank = Math.max(out.blank, blankRun / fps);
        }
      }
      if ((f + 1) % every === 0) out.thumbs.push(frameRgb(e, true));
    }
    out.ms = (performance.now() - t0) / frames;
    out.notes = e.emu_notes ? cstr(e, e.emu_notes()).trim() : '';
    if (e.gb_debug_cpu_locked && e.gb_debug_cpu_locked()) out.flags.push('cpu-locked');
    if (out.stuck >= 60) out.flags.push('stuck-60s');
    if (out.blank >= 30) out.flags.push('blank-30s');
    if (out.peak === 0) out.flags.push('silent');
    if (out.notes) out.flags.push('noted');
  } catch (err) {
    out.flags.push('crashed'); out.detail = String(err.message || err);
    try {
      if (g?.e?.emu_notes) out.notes = cstr(g.e, g.e.emu_notes()).trim();
    } catch { /* memory unusable */ }
  }
  return out;
}

// ---------------------------------------------------------------- workers
if (!isMainThread) {
  const module = new WebAssembly.Module(readFileSync(workerData.core));
  biosFiles = workerData.bios; overclock = workerData.overclock;
  parentPort.on('message', ({ n, file }) => {
    const r = play(module, file, workerData.minutes);
    parentPort.postMessage({ n, file, ...r });
  });
} else {
  const args = process.argv.slice(2);
  // Takes an option and its value out of the arguments.
  const opt = (name, def) => {
    const i = args.indexOf(name);
    if (i < 0) return def;
    const v = args[i + 1];
    args.splice(i, 2);
    return v;
  };
  biosFiles = opt('--bios', '').split(',').filter(Boolean);
  overclock = Number(opt('--overclock', 100));
  const minutes = Number(opt('--minutes', 5)), jobs = Number(opt('--jobs', 6)),
    match = opt('--match', '');
  const frameAt = args.indexOf('--frame');
  if (frameAt >= 0) {
    // Replays a game's run up to a second and writes that screen.
    const [core] = args, [rom, second, png_out] = args.slice(frameAt + 1);
    const g = open(new WebAssembly.Module(readFileSync(core)), rom);
    if (g.error) { console.error(g.error); process.exit(1); }
    const frames = Math.round(minutes * 60 * g.fps), input = script(g.seed, frames, g.fps);
    const upto = Math.min(frames, Math.round(Number(second) * g.fps));
    for (let f = 0; f < upto; f++) {
      g.e.emu_set_input(0, input[f] & g.buttons);
      g.e.emu_run_frame();
    }
    const { rgb, w, h } = frameRgb(g.e, false);
    writeFileSync(png_out, png(rgb, w, h));
    console.log(`Wrote ${png_out} (frame ${upto}; save-state checks are not replayed and don't ` +
      `change the game)`);
    process.exit(0);
  }
  const [core, out, ...inputs] = args;
  if (!core || !out || !inputs.length) {
    console.error('usage: node tests/playthrough.mjs <core.wasm> <out folder> <rom or folder>... ' +
      '[--minutes N] [--jobs N] [--match TEXT]');
    process.exit(2);
  }
  const module = new WebAssembly.Module(readFileSync(core));
  const probe = new WebAssembly.Instance(module, {}).exports;
  if (probe._initialize) probe._initialize();
  // The file types the core says it plays.
  const exts = new Set(cstr(probe, new Uint32Array(probe.memory.buffer, probe.emu_info(), 16)[5])
    .split(',')
    .map(s => '.' + s.trim().toLowerCase()));

  const files = [], skipped = [];
  // Finds the games in the files and folders given. Folders whose name starts
  // with _ are left out.
  const add = f => {
    const st = statSync(f);
    if (st.isDirectory()) {
      if (basename(f).startsWith('_')) return;
      for (const c of readdirSync(f).sort()) add(join(f, c));
      return;
    }
    if (!exts.has(extname(f).toLowerCase())) return;
    const m = SKIP.exec(basename(f));
    if (m) skipped.push(`${basename(f)}\t${m[0]}`);
    else if (!match || basename(f).toLowerCase().includes(match.toLowerCase()))
      files.push(resolve(f));
  };
  inputs.forEach(add);
  mkdirSync(out, { recursive: true });
  writeFileSync(join(out, 'skipped.txt'), skipped.join('\n') + '\n');
  console.log(`${files.length} games (${skipped.length} skipped), ${minutes} min each, ${jobs} ` +
    `at a time`);

  // Each worker plays one game at a time and gets the next when it is done.
  const results = new Array(files.length);
  let next = 0, done = 0;
  const t0 = Date.now();
  await new Promise(finish => {
    if (!files.length) finish();
    for (let j = 0; j < Math.min(jobs, files.length); j++) {
      const w = new Worker(new URL(import.meta.url),
        { workerData: { core, minutes, bios: biosFiles, overclock } });
      const feed = () => {
        if (next < files.length) {
          const n = next++;
          w.postMessage({ n, file: files[n] });
        } else w.terminate();
      };
      w.on('message', r => {
        results[r.n] = r; done++;
        const bad = r.flags.filter(f => f !== 'noted');
        if (bad.length)
          console.log(`${String(r.n).padStart(5)}  ${bad.join(',').padEnd(28)} ` +
            `${basename(r.file)}${r.detail ? '  — ' + r.detail : ''}`);
        if (done % 50 === 0)
          console.log(`  … ${done}/${files.length} ` +
            `(${Math.round((Date.now() - t0) / 60000)} min)`);
        if (done === files.length) finish();
        feed();
      });
      w.on('error', err => { console.error(err); });
      feed();
    }
  });

  // Sheets: 20 games each, a row a game, a picture each minute.
  const per = 20;
  for (let k = 0; k * per < results.length; k++) {
    const part = results.slice(k * per, (k + 1) * per);
    const cw = Math.max(80, ...part.flatMap(r => r.thumbs.map(t => t.w))),
      ch = Math.max(72, ...part.flatMap(r => r.thumbs.map(t => t.h)));
    const cols = Math.max(1, ...part.map(r => r.thumbs.length));
    const W = cols * (cw + 2), H = part.length * (ch + 2);
    const sheet = Buffer.alloc(W * H * 3, 48);
    part.forEach((r, row) => {
      // A game that didn't run gets a red row.
      if (!r.thumbs.length) {
        for (let y = 0; y < ch; y++) for (let x = 0; x < cw; x++) {
          const d = ((row * (ch + 2) + y) * W + x) * 3;
          sheet[d] = 160;
          sheet[d + 1] = 0;
          sheet[d + 2] = 0;
        }
        return;
      }
      r.thumbs.forEach((t, c) => {
        for (let y = 0; y < t.h; y++) sheet.set(t.rgb.subarray(y * t.w * 3, (y + 1) * t.w * 3),
          ((row * (ch + 2) + y) * W + c * (cw + 2)) * 3);
      });
    });
    writeFileSync(join(out, `sheet-${k}.png`), png(sheet, W, H));
  }

  // Quotes a CSV value where it needs it.
  const q = v => /[",\n]/.test(v) ? `"${String(v).replace(/"/g, '""')}"` : String(v);
  writeFileSync(join(out, 'results.csv'), [COLUMNS.join(','), ...results.map(r =>
    [r.n, r.file, r.flags.join(' ') + (r.detail ? ` (${r.detail})` : ''),
      r.notes.replace(/\n/g, '; '),
      r.stuck.toFixed(0), r.blank.toFixed(0), r.peak, r.ms.toFixed(2)].map(q)
        .join(','))].join('\n') + '\n');
  // What the cores noted, by how many games.
  const noteGames = new Map();
  for (const r of results) for (const line of r.notes ? r.notes.split('\n') : []) {
    const [kind, detail] = line.split(' '), key = `${kind} ${detail}`;
    const v = noteGames.get(key) ?? { games: 0, example: basename(r.file) };
    v.games++;
    noteGames.set(key, v);
  }
  writeFileSync(join(out, 'notes.csv'), ['kind,detail,games,example',
    ...[...noteGames].sort((a, b) => b[1].games - a[1].games)
      .map(([k, v]) => [...k.split(' '), v.games, v.example].map(q).join(','))].join('\n') + '\n');
  const count = f => results.filter(r => r.flags.includes(f)).length;
  console.log(`\nDone in ${Math.round((Date.now() - t0) / 60000)} min. ` +
    ['load-failed', 'crashed', 'cpu-locked', 'stuck-60s', 'blank-30s', 'silent', 'state-mismatch',
      'state-failed',
      'noted'].map(f => `${f}: ${count(f)}`).join(', '));
  console.log(`Results in ${out}`);
}
