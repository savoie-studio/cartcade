// The picture on its way to the eye, in a real browser: the television
// cables and the slow screens, on patterns whose results are known.
// node tests/screen.mjs
// With files, draws them instead, to look at:
//   node tests/screen.mjs out.png job.json   (see `draw` below)
import { spawn } from 'node:child_process';
import { createServer } from 'node:http';
import { existsSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const [out, job] = process.argv.slice(2);
const chrome = [process.env.CHROME, '/Applications/Google Chrome.app/Contents/MacOS/Google Chrome',
                '/usr/bin/google-chrome', '/usr/bin/chromium'].find(p => p && existsSync(p));
if (!chrome) { console.log('SKIP: no Chrome found'); process.exit(0); }

// ---- runs in the page ----
// Every check, as [name, passed, what was seen].
async function checks(Video, wholeSize, brighter) {
  const results = [], ok = (name, good, detail) => results.push([name, !!good, detail]);
  const canvas = document.createElement('canvas');
  document.body.append(canvas);
  const video = new Video(canvas), gl = video.gl, error = () => {
    const e = gl.getError();
    if (e) throw new Error('WebGL error ' + e);
  };
  const frame = (width, height, color) => {
    const data = new Uint8Array(width * height * 4);
    for (let y = 0; y < height; y++) for (let x = 0; x < width; x++)
      data.set([...color(x, y), 255], (y * width + x) * 4);
    return { width, height, pitch: width * 4, data };
  };
  // Shows the pictures one after another, and reads the last from the screen.
  const see = (set, ...frames) => {
    video.clear();
    Object.assign(video, { filter: 'sharp', cable: null, ghosting: false, crop: null, ...set });
    const { width, height } = frames[0];
    const across = Math.max(1, Math.round(1024 / width));
    canvas.style.width = `${width * across / devicePixelRatio}px`;
    canvas.style.height = `${height * 2 / devicePixelRatio}px`;
    video.aspect = across / 2;
    for (const f of frames) video.draw(f);
    error();
    const w = canvas.width, h = canvas.height, all = new Uint8Array(w * h * 4);
    gl.readPixels(0, 0, w, h, gl.RGBA, gl.UNSIGNED_BYTE, all);
    error();
    // Source pixel x, y -> its middle on the screen.
    return (x, y) => [...all.subarray(((h - 1 - (y * 2 + 1)) * w +
      Math.floor((x + 0.5) * w / width)) * 4)
      .subarray(0, 3)];
  };
  // Two colors within `by` of each other; and the settings for a cable.
  const near = (a, b, by) => a.every((v, i) => Math.abs(v - b[i]) <= by);
  const cable = (kind, system) => ({ cable: { kind, system } });
  const grays = [0, 128, 255],
    colors = [[200, 60, 40], [40, 180, 60], [60, 80, 220], [250, 200, 170]];
  for (const [system, width] of [['nes', 256], ['snes', 256], ['snes', 512], ['gb', 256],
      ['n64', 320], ['n64', 640]]) {
    for (const kind of ['svideo', 'composite']) {
      const name = `${system} ${width} ${kind}`;
      const flat = [...grays.map(v => [v, v, v]), ...colors].map(c => {
        const at = see(cable(kind, system), frame(width, 8, () => c));
        return Math.max(...[40, 41, 42,
          width - 40].flatMap(x => [3,
            4].flatMap(y => at(x, y).map((v, i) => Math.abs(v - c[i])))));
      });
      ok(name + ': a plain color stays itself', Math.max(...flat) <= 5, flat.join());
      const edge = see(cable(kind, system),
        frame(width, 8, x => x < width / 2 ? [30, 30, 30] : [220, 220, 220]));
      ok(name + ': an edge stays in its place',
        edge(width / 2 - 8, 4)[1] < 60 && edge(width / 2 + 8, 4)[1] > 190,
        edge(width / 2 - 8, 4) + ' ' + edge(width / 2 + 8, 4));
    }
  }
  const stripes = see(cable('composite', 'snes'),
    frame(512, 8, x => x & 1 ? [200, 200, 200] : [40, 40, 40]));
  ok('snes: stripes one dot wide blend',
    near(stripes(200, 4), stripes(201, 4), 6) && Math.abs(stripes(200, 4)[1] - 120) < 10,
    stripes(200, 4) + ' ' + stripes(201, 4));
  const clean = see({}, frame(512, 8, x => x & 1 ? [200, 200, 200] : [40, 40, 40]));
  ok('without a cable they stay',
    near(clean(200, 4), [40, 40, 40], 1) && near(clean(201, 4), [200, 200, 200], 1),
    clean(200, 4) + ' ' + clean(201, 4));
  const spread = kind => {
    const at = see(cable(kind, 'nes'), frame(256, 8, x => x % 3 ? [40, 40, 40] : [220, 220, 220]));
    return Math.max(...[60, 61, 62, 63, 64, 65].map(x => {
      const c = at(x, 4);
      return Math.max(...c) - Math.min(...c);
    }));
  };
  ok('composite colors fine patterns, S-Video does not',
    spread('composite') > 40 && spread('svideo') <= 3,
    spread('composite') + ' ' + spread('svideo'));

  const row = (a, b) => frame(160, 8, (x, y) => (y < 4 ? a : b));
  const top = see({}, row([250, 0, 0], [0, 0, 250]));
  ok('the right way up', near(top(80, 0), [250, 0, 0], 1) && near(top(80, 7), [0, 0, 250], 1));
  for (const set of [cable('svideo', 'nes'), { ghosting: true },
      { ...cable('svideo', 'nes'), crop: { left: 8, right: 8, top: 2, bottom: 2 } }]) {
    const at = see(set, ...set.crop
      ? [frame(176, 12, (x, y) => (y < 6 ? [250, 0, 0] : [0, 0, 250]))]
      : [row([250, 0, 0], [0, 0, 250])]);
    ok('still the right way up: ' + JSON.stringify(set),
      at(60, 1)[0] > 200 && at(60, 1)[2] < 40 && at(60, 6)[2] > 200, at(60, 1) + ' ' + at(60, 6));
  }

  const g = v => frame(160, 8, () => [v, v, v]),
    slow = (...list) => see({ ghosting: true }, ...list.map(g))(80, 4)[1];
  const blink = Array.from({ length: 40 }, (_, i) => i & 1 ? 255 : 0);
  ok('ghosting: a still picture stays itself', Math.abs(slow(...Array(20).fill(100)) - 100) <= 1);
  ok('ghosting: the first picture is itself', slow(100) === 100);
  ok('ghosting: blinking turns see-through',
    Math.abs(slow(...blink) - slow(...blink, 0)) <= 2 && Math.abs(slow(...blink) - 186) <= 3,
    slow(...blink) + ' ' + slow(...blink, 0));
  const trail = [1, 2, 3, 4, 20].map(n => slow(255, 255, ...Array(n).fill(0)));
  ok('ghosting: a trail fades away',
    trail[0] > 150 && trail.every((v, i) => !i || v <= trail[i - 1]) && trail[2] < 100 &&
      trail[4] <= 2, trail.join());
  const at = see({ ghosting: true }, g(0), g(255)), once = at(80, 4)[1];
  for (let i = 0; i < 5; i++) video.redraw();
  const again = new Uint8Array(4);
  gl.readPixels(400, 8, 1, 1, gl.RGBA, gl.UNSIGNED_BYTE, again);
  ok('ghosting: drawing the same picture again changes nothing', Math.abs(again[1] - once) <= 1,
    once + ' ' + again[1]);
  see({ ghosting: true }, g(255), frame(240, 8, () => [0, 0, 0]));
  ok('ghosting: a new size starts afresh', true);
  see({ ...cable('composite', 'snes') }, frame(256, 8, () => [9, 9, 9]),
    frame(512, 16, () => [9, 9, 9]), frame(256, 8, () => [9, 9, 9]));
  ok('cable: the width can change', true);

  // No filter may make the picture much darker or brighter.
  const sizes = [[256, 224], [512, 224], [160, 144], [240, 160], [640, 240]];
  for (const [width, height] of sizes) for (const filter of ['smooth', 'scanlines', 'lcd', 'crt']) {
    video.clear();
    Object.assign(video, { filter, cable: null, ghosting: false, crop: null,
      aspect: 4 / 3 * height / width });
    canvas.style.cssText = `width:${1600 / devicePixelRatio}px;height:${1200 / devicePixelRatio}px`;
    video.draw(frame(width, height, () => [110, 110, 110]));
    const all = new Uint8Array(480 * 480 * 4); let sum = 0;
    gl.readPixels(560, 360, 480, 480, gl.RGBA, gl.UNSIGNED_BYTE, all);
    for (let i = 0; i < all.length; i += 4)
      sum += ((all[i] / 255) ** 2.2 + (all[i + 1] / 255) ** 2.2 + (all[i + 2] / 255) ** 2.2) / 3;
    const kept = sum / (480 * 480) / (110 / 255) ** 2.2;
    ok(`${filter} keeps the light at ${width} by ${height}`, kept > 0.9 && kept < 1.12,
      kept.toFixed(2));
  }

  // Brightness, with every filter: 1 changes nothing, up keeps black and white
  // where they are, and down dims all alike.
  const steps = [0, 20, 60, 128, 255];
  for (const filter of ['sharp', 'smooth', 'scanlines', 'lcd', 'crt']) {
    const at = brightness => {
      const shown = see({ filter, brightness }, frame(256, 224, (x, y) =>
        [0, 1, 2].map(() => steps[Math.min(4, Math.floor(y / 45))])));
      return steps.map((_, i) => shown(128, i * 45 + 20));
    };
    const plain = at(1), up = at(1.5), down = at(0.5);
    const want = by => plain.map(c => c.map(v => Math.round(brighter(v / 255, by) * 255)));
    ok(`${filter}: brightness up and down`, up.every((c, i) => near(c, want(1.5)[i], 2)) &&
      down.every((c, i) => near(c, want(0.5)[i], 2)) && up[0][0] === 0 && up[1][0] > plain[1][0],
      JSON.stringify([plain, up, down]));
  }
  video.brightness = 1;

  // Whole-number scaling, with and without trimming.
  // [room on screen, lines, height shown, height shown with trimming]
  for (const [room, lines, plain, trimmed] of [
    [1080, 224, 896, 1120], [1080, 240, 960, 960], [1080, 216, 1080, 1080], [2160, 224, 2016, 2240],
    [1440, 224, 1344, 1344], [1440, 240, 1440, 1440], [1039, 224, 896, 896], [1040, 224, 896, 1120],
    [900, 448, 896, 896], [200, 224, 200, 200], [210, 224, 210, 224],
  ])
    ok(`${lines} lines in ${room}`,
      wholeSize(room, lines, false) === plain && wholeSize(room, lines, true) === trimmed,
      wholeSize(room, lines, false) + ' ' + wholeSize(room, lines, true));
  const numbered = frame(256, 224, (x, y) => [y, 255 - y, x]), dpr = devicePixelRatio;
  for (const trim of [false, true]) {
    video.clear();
    Object.assign(video, { filter: 'sharp', cable: null, ghosting: false, crop: null,
      integerScale: true, trim, aspect: 8 / 7 });
    canvas.style.cssText = `width:${1500 / dpr}px;height:${1080 / dpr}px`;
    video.draw(numbered);
    const column = new Uint8Array(canvas.height * 4), tall = {};
    gl.readPixels(750, 0, 1, canvas.height, gl.RGBA, gl.UNSIGNED_BYTE, column);
    for (let i = 0; i < column.length; i += 4) if (column[i] + column[i + 1] === 255)
      tall[column[i]] = (tall[column[i]] ?? 0) + 1;
    const seen = Object.keys(tall).map(Number), first = Math.min(...seen), last = Math.max(...seen),
      size = trim ? 5 : 4;
    ok(`every line as tall as the next (trim ${trim})`,
      seen.every(y => tall[y] === size || trim && (y === first || y === last)) &&
        first === (trim ? 4 : 0) &&
      last === (trim ? 219 : 223), `${first}-${last} ${JSON.stringify(tall)}`);
    // The mouse and the light gun must still find the right line.
    const box = canvas.getBoundingClientRect(),
      spot = video.toPicture(box.left + 750 / dpr, box.top + 541 / dpr);
    ok(`a point finds its line (trim ${trim})`, spot?.y === 112, JSON.stringify(spot));
  }
  video.integerScale = video.trim = false;

  // The time a picture takes, with everything on.
  video.clear();
  Object.assign(video, { filter: 'crt', ...cable('composite', 'snes'), ghosting: true });
  canvas.style.cssText = 'width:1600px;height:1200px';
  const big = frame(512, 240, (x, y) => [x & 255, y, 90]), dot = new Uint8Array(4),
    start = performance.now();
  for (let i = 0; i < 60; i++) {
    video.draw(big);
    gl.readPixels(0, 0, 1, 1, gl.RGBA, gl.UNSIGNED_BYTE, dot);
  }
  results.push([`(${((performance.now() - start) / 60).toFixed(1)} ms a picture with everything ` +
    `on, here)`, true]);
  return results;
}

// job: [{ raw, size: [[w, h], ...], frames, x, y, w, h, set }]: the pictures in
// `raw`, shown in turn; then the part x, y, w, h of the canvas is kept.
async function draw(Video, jobs) {
  const sheet = document.createElement('canvas'), pen = sheet.getContext('2d');
  const shots = [];
  for (const j of jobs) {
    const canvas = document.createElement('canvas');
    canvas.style.cssText = `width:${j.width ?? 1168}px;height:${j.height ?? 896}px`;
    document.body.append(canvas);
    const video = new Video(canvas);
    Object.assign(video, j.set);
    const raw = new Uint8Array(await (await fetch('/raw?' + encodeURIComponent(j.raw)))
      .arrayBuffer());
    let at = 0;
    const frames = j.size.map(([width, height]) => {
      const data = raw.subarray(at, at += width * height * 4);
      return { width, height, pitch: width * 4, data };
    });
    video.aspect = (j.width ?? 1168) / (j.height ?? 896) * frames[0].height / frames[0].width;
    for (let i = 0; i < (j.count ?? 1); i++) video.draw(frames[i % frames.length]);
    const c = document.createElement('canvas');
    c.width = j.w; c.height = j.h;
    c.getContext('2d').drawImage(canvas, j.x * devicePixelRatio, j.y * devicePixelRatio,
      j.w * devicePixelRatio, j.h * devicePixelRatio, 0, 0, j.w, j.h);
    shots.push(c);
    canvas.remove();
  }
  const cols = 2, w = Math.max(...shots.map(s => s.width)),
    h = Math.max(...shots.map(s => s.height));
  sheet.width = cols * w + 8; sheet.height = Math.ceil(shots.length / cols) * (h + 8) - 8;
  shots.forEach((s, i) => pen.drawImage(s, i % cols * (w + 8), Math.floor(i / cols) * (h + 8)));
  return sheet.toDataURL();
}

const jobs = job && JSON.parse(readFileSync(job, 'utf8'));
// The page: the function above, the player's own video.js, and the answer sent
// back. The server gives it only those.
const page = `<!doctype html><body>
<script>navigator.getGamepads = () => [];</script>
<script type="module">
${checks}
${draw}
let answer;
try {
  const { Video, wholeSize, brighter } = await import('/video.js');
  answer = await ${jobs ? `draw(Video, ${JSON.stringify(jobs)})`
    : 'checks(Video, wholeSize, brighter)'};
}
catch (e) { answer = [['the page: ' + (e.stack ?? e), false]]; }
fetch('/done', { method: 'POST', body: JSON.stringify(answer) });
</script>`;
const profile = mkdtempSync(join(tmpdir(), 'cartcade-screen-'));
let browser, timer;
const answer = await new Promise(done => {
  const server = createServer((req, res) => {
    if (req.method === 'POST') {
      let body = '';
      req.on('data', d => body += d).on('end', () => {
        res.end();
        server.close();
        done(JSON.parse(body));
      });
      return;
    }
    if (req.url === '/') { res.setHeader('Content-Type', 'text/html'); res.end(page); }
    else if (req.url === '/video.js') {
      res.setHeader('Content-Type', 'text/javascript');
      res.end(readFileSync(join(root, 'player/js/video.js')));
    }
    else if (jobs && req.url.startsWith('/raw?'))
      res.end(readFileSync(decodeURIComponent(req.url.slice(5))));
    else { res.statusCode = 404; res.end(); }
  }).listen(0, '127.0.0.1', () => {
    // Muted, as no test may be heard.
    browser = spawn(chrome, ['--headless=new', '--mute-audio', '--no-first-run',
      '--window-size=1700,1300', '--user-data-dir=' + profile,
      `http://127.0.0.1:${server.address().port}/`], { stdio: 'ignore' });
    timer = setTimeout(() => done([['the page did not answer in 60 s', false]]), 60000);
  });
});
clearTimeout(timer);
browser.kill();
await new Promise(r => setTimeout(r, 300));
try {
  rmSync(profile, { recursive: true, force: true });
} catch { /* the browser may still be closing */ }
if (typeof answer === 'string') {
  writeFileSync(out, Buffer.from(answer.split(',')[1], 'base64'));
  process.exit(0);
}
for (const [name, good, detail] of answer)
  console.log(`${good ? 'ok  ' : 'FAIL'} ${name}${good || !detail ? '' : ': ' + detail}`);
const bad = answer.some(([, good]) => !good);
console.log(bad ? 'FAIL' : 'PASS');
process.exit(bad ? 1 : 0);
