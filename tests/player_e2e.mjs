// player_e2e.mjs — drives the player in a real browser and checks what a
// user would see, using the Test system as the game. It runs against the
// separated player (player/) or the single file (dist/cartcade.html).
//
// It needs no packages: it starts Google Chrome (or Chromium) headless and
// talks to it over the DevTools protocol with Node's own WebSocket. Without
// a browser it skips with a note. Set CHROME to the browser's path if it
// isn't found.
//
// Usage: node tests/player_e2e.mjs [player|dist] [section]
//   (default: both builds, every section; a section is one of SECTIONS below)
import { samples } from './state_samples.mjs';
import { buildRom as nintendo64 } from './n64_synthetic_rom.mjs';
import { buildRom as virtualBoy } from './vb_synthetic_rom.mjs';
import { buildRom as gameAndWatch } from './gw_synthetic_rom.mjs';
import { buildRom as pokemonMini } from './pm_synthetic_rom.mjs';
import { writeZip } from '../player/js/backup.js';
import { buildRom as pakCheck } from './n64_gbpak.mjs';
import { makeBios, makeDisk } from './made_disk.mjs';
import { gameBoy as linkedGame } from './link.mjs';
import { packet, rows, sender } from './printer.mjs';
import { spawn } from 'node:child_process';
import { createServer } from 'node:http';
import { existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, extname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
// Runs in every page before its own scripts, so no real controller is seen.
const NO_PADS = 'navigator.getGamepads = () => [];';
const which = process.argv[2];
const targets = which ? [which] : ['player', 'dist'];

// ---- the browser, and a small web server for the player ----

const CANDIDATES = [
  process.env.CHROME,
  '/Applications/Google Chrome.app/Contents/MacOS/Google Chrome',
  '/Applications/Chromium.app/Contents/MacOS/Chromium',
  '/usr/bin/google-chrome', '/usr/bin/chromium', '/usr/bin/chromium-browser',
  'C:/Program Files/Google/Chrome/Application/chrome.exe',
].filter(Boolean);
const chrome = CANDIDATES.find(p => existsSync(p));
if (!chrome) {
  console.log('SKIP player checks: no Chrome or Chromium found (set CHROME to its path)');
  process.exit(0);
}

// A made-up Game & Watch game with one segment (it is on in the test program),
// and artwork for it: a green rectangle around the screen, as big again.
const zipped = async files => new Uint8Array(await (await writeZip(Object.entries(files)
  .map(([name, content]) => ({ name, bytes: new Uint8Array(Buffer.from(content)) }))))
  .arrayBuffer());
const GW_GAME = Buffer.from(await zipped({ 'xx-01': gameAndWatch('sm510'),
  'xx.svg': '<svg viewBox="0 0 40 20"><rect width="20" height="20"><title>0.3.0</title></rect>' +
    '</svg>' })).toString('base64');
const GW_ART = Buffer.from(await zipped({ 'default.lay': '<mamelayout version="2">' +
  '<element name="Case"><rect><color red="0" green="0.8" blue="0"/></rect></element>' +
  '<view name="Unit Only"><element ref="Case"><bounds x="0" y="0" width="80" height="40"/>' +
  '</element><screen index="0" blend="multiply"><bounds x="20" y="10" width="40" height="20"/>' +
  '</screen></view></mamelayout>' })).toString('base64');
const PM_GAME = Buffer.from(pokemonMini()).toString('base64');

const MIME = { '.html': 'text/html', '.js': 'text/javascript', '.css': 'text/css',
  '.wasm': 'application/wasm' };
// Serves a folder on a free local port; nothing outside it.
function serve(dir) {
  const server = createServer((req, res) => {
    const path = join(dir, decodeURIComponent(new URL(req.url, 'http://x').pathname));
    if (!path.startsWith(dir) || !existsSync(path)) { res.writeHead(404); res.end(); return; }
    res.writeHead(200, { 'Content-Type': MIME[extname(path)] || 'application/octet-stream' });
    res.end(readFileSync(path));
  });
  return new Promise(r => server.listen(0, '127.0.0.1', () => r(server)));
}

// Starts the browser with a new, empty profile and connects to its page.
// Returns send(method, params), which calls the DevTools protocol, and close().
// Every start is muted, so no test is ever heard.
async function launch(sound = '--autoplay-policy=no-user-gesture-required') {
  const profile = mkdtempSync(join(tmpdir(), 'cartcade-e2e-'));
  const proc = spawn(chrome,
    ['--headless=new', '--remote-debugging-port=0', `--user-data-dir=${profile}`,
    '--no-first-run', '--no-default-browser-check', sound, '--mute-audio',
    // no downloads of the browser's own extra parts, 80 MB for each start
    '--disable-component-update', '--disable-background-networking', 'about:blank'],
    { stdio: ['ignore', 'ignore', 'pipe'] });
  const port = await new Promise((res, rej) => {
    let err = '';
    proc.stderr.on('data', d => {
      err += d;
      const m = /DevTools listening on ws:\/\/[^:]+:(\d+)\//.exec(err);
      if (m) res(+m[1]);
    });
    proc.on('exit', () => rej(new Error('the browser exited: ' + err.slice(0, 300))));
  });
  const pages = await (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
  const ws = new WebSocket(pages.find(p => p.type === 'page').webSocketDebuggerUrl);
  await new Promise(r => ws.addEventListener('open', r, { once: true }));
  let id = 0;
  const pending = new Map();
  ws.addEventListener('message', ev => {
    const msg = JSON.parse(ev.data);
    if (msg.id && pending.has(msg.id)) { pending.get(msg.id)(msg); pending.delete(msg.id); }
  });
  const send = (method, params = {}) => new Promise(r => {
    pending.set(++id, r);
    ws.send(JSON.stringify({ id, method, params }));
  });
  // What a test saves goes with the profile, never to the user's Downloads.
  const kept = await send('Browser.setDownloadBehavior',
    { behavior: 'allow', downloadPath: profile });
  if (kept.error) throw new Error('downloads: ' + kept.error.message);
  const close = async () => {
    ws.close();
    // Ended outright: nothing in its profile is worth a tidy shutdown.
    const gone = new Promise(r => proc.on('exit', r));
    proc.kill('SIGKILL');
    await gone;
    rmSync(profile, { recursive: true, force: true, maxRetries: 10, retryDelay: 100 });
  };
  return { send, close };
}

// Waits until the player on the page has started: near the end of its start
// it makes the BIOS fields. On a busy computer that can take a while, and what
// is given to the page before is lost.
async function started(send) {
  await new Promise(r => setTimeout(r, 1500));
  for (let tries = 0; tries < 150; tries++) {
    const r = await send('Runtime.evaluate',
      { expression: `!!document.getElementById('bios-file-fds')`, returnByValue: true });
    if (r.result?.value ?? r.result?.result?.value) return;
    await new Promise(done => setTimeout(done, 200));
  }
  throw new Error('the player did not start');
}

// ---- checks in the page ----

// Runs an async function body in the page and returns its result. With
// `userGesture` the browser takes it for the user's own click.
async function inPage(send, body, userGesture = false) {
  const r = await send('Runtime.evaluate', {
    expression: `(async () => { const $ = id => document.getElementById(id);
      const sleep = ms => new Promise(r => setTimeout(r, ms));
      const key = (el, code, type = 'keydown') => {
        const ev = new KeyboardEvent(type, { code, key: code, bubbles: true, cancelable: true });
        el.dispatchEvent(ev);
        return ev.defaultPrevented;
      };
      // Changes a setting as the user would.
      const set = (id, v) => {
        const el = $(id);
        if (el.type === 'checkbox') el.checked = v; else el.value = v;
        el.dispatchEvent(new Event('change'));
      };
      // Whether a filter menu changes the picture on screen. All in one turn, so
      // no new frame comes between.
      const shows = id => {
        const old = $(id).value;
        set(id, 'sharp'); const plain = $('screen').toDataURL();
        set(id, 'crt'); const crt = $('screen').toDataURL();
        set(id, old);
        return plain !== crt;
      };
      ${body} })()`,
    awaitPromise: true, returnByValue: true, userGesture,
  });
  if (r.result?.exceptionDetails)
    throw new Error(r.result.exceptionDetails.exception?.description ||
      r.result.exceptionDetails.text);
  return r.result?.result?.value;
}

// The checks that need nothing but the page, in order: each goes on from where
// the last one left the player. A body passes if it returns true.
const checks = [
  ['page starts without starting any core', `
    return performance.getEntriesByType('resource').filter(e => e.name.endsWith('.wasm'))
      .length === 0;`],
  ['player keys leave the browser alone with no game',
    `return key(document.body, 'F5') === false;`],
  ['controls show 12 SNES buttons and 8 NES buttons', `
    const ms = $('map-system');
    ms.value = 'snes'; ms.dispatchEvent(new Event('change'));
    const snes = $('mapping').rows.length === 12 && $('mapping-none').hidden;
    ms.value = 'nes'; ms.dispatchEvent(new Event('change'));
    return snes && $('mapping').rows.length === 8;`],
  ['the Test system loads', `
    $('test-system').click(); await sleep(800);
    return $('status').textContent.includes('loaded') && $('screen').getAttribute('aria-label')
      .includes('Test system');`],
  ['picture presets set their group\'s settings, and keep your own mix', `
    const stored = () => JSON.parse(localStorage.getItem('multi-emu-settings'));
    const tv = () => [$('tv-preset').value, $('filter').value, $('tv-cable').value].join();
    const hand = () => [$('handheld-preset').value, $('handheld-filter').value,
      $('ghosting').checked, !!stored().lcdColors.gb, !!stored().lcdColors.gba].join();
    const got = [tv(), $('tv-preset').options.length, $('handheld-preset').options.length];
    set('tv-preset', 'oldtv'); got.push(tv(), hand());
    set('handheld-preset', 'handheld'); got.push(tv(), hand());
    set('filter', 'smooth'); got.push(tv(), hand());
    set('tv-preset', 'goodtv'); got.push(tv());
    set('ghosting', false); set('handheld-preset', 'sharp'); got.push(hand());
    set('tv-preset', 'own'); set('handheld-preset', 'own'); got.push(tv(), hand());
    set('tv-preset', 'sharp'); set('handheld-preset', 'sharp'); got.push(tv(), hand());
    const want = ['sharp,sharp,off', 3, 2, 'oldtv,crt,composite', 'sharp,sharp,false,false,false',
      'oldtv,crt,composite', 'handheld,lcd,true,true,true',
      'own,smooth,composite', 'handheld,lcd,true,true,true', 'goodtv,crt,svideo',
      'sharp,sharp,false,false,false', 'own,smooth,composite', 'own,lcd,false,true,true',
      'sharp,sharp,off', 'sharp,sharp,false,false,false'];
    if (got.join(' ') !== want.join(' ')) throw new Error(got.join(' '));
    return true;`],
  ['the Test system is shown with the television filter', `
    return shows('filter') && !shows('handheld-filter');`],
  ['controls keep their own keys; other keys reach the game', `
    $('volume').focus(); const range = key($('volume'), 'ArrowRight');
    $('pause').focus(); const enter = key($('pause'), 'Enter'), arrow = key($('pause'), 'ArrowUp');
    document.activeElement.blur();
    return range === false && enter === false && arrow === true;`],
  ['save state, then load it', `
    $('state-save').click(); await sleep(600);
    const saved = !$('slot').options[0].text.includes('empty');
    $('state-load').click(); await sleep(300);
    return saved && $('status').textContent.startsWith('Loaded slot');`],
  ['fast forward turns on and off', `
    $('fast').click(); await sleep(1300);
    const on = $('fast').getAttribute('aria-pressed') === 'true' && $('speed-badge')
      .textContent.startsWith('Fast forward');
    $('fast').click(); await sleep(100);
    return on && $('fast').getAttribute('aria-pressed') === 'false';`],
  ['fast forward can be silent, and sound comes back after it', `
    // The volume the page asks for, seen where it is set.
    const real = AudioParam.prototype.setTargetAtTime, asked = [];
    AudioParam.prototype.setTargetAtTime = function (v, ...rest) {
      asked.push(v); return real.call(this, v, ...rest);
    };
    const muted = $('mute').checked, last = () => asked.at(-1);
    set('mute', false); set('fast-mute', true);
    const before = last();
    $('fast').click(); const during = last();
    set('fast-mute', false); const heard = last();
    set('fast-mute', true); $('fast').click(); const after = last();
    set('fast-mute', false); set('mute', muted);
    AudioParam.prototype.setTargetAtTime = real;
    return before > 0 && during === 0 && heard === before && after === before;`],
  ['fast forward runs at the speed the slider says', `
    const slide = v => {
      $('fast-speed').value = v; $('fast-speed').dispatchEvent(new Event('input'));
    };
    slide(5); $('fast').click(); await sleep(1300);
    const badge = $('speed-badge').textContent, label = $('fast-speed-value').textContent;
    const title = $('fast').title;
    $('fast').click(); slide(3);
    // A busy computer may fall short; the badge then says of what.
    return /^Fast forward ×(5$|.*set to ×5)/.test(badge) && label === '×5' &&
      title.includes('5×');`],
  ['a player key can be changed, and works', `
    const row = () => [...$('hotkey-table')
      .rows].find(r => r.cells[0].textContent === 'Pause or resume');
    row().querySelector('button').click(); await sleep(50);
    key(window, 'KeyP');
    await sleep(100);
    key(window, 'KeyP', 'keyup');
    await sleep(50);
    const shown = row().cells[1].querySelector('.combo').textContent === 'P';
    key(window, 'KeyP'); await sleep(100); key(window, 'KeyP', 'keyup');
    const paused = $('pause').textContent === 'Resume';
    key(window, 'KeyP'); await sleep(100); key(window, 'KeyP', 'keyup');
    $('hotkeys-reset').click();
    return shown && paused && $('pause').textContent === 'Pause';`],
  ['a shortcut can be a key combination, and a key of it alone does nothing', `
    const row = () => [...$('hotkey-table')
      .rows].find(r => r.cells[0].textContent === 'Pause or resume');
    row().querySelector('button').click(); await sleep(50);
    key(window, 'ShiftLeft'); key(window, 'KeyO'); await sleep(50);
    key(window, 'KeyO', 'keyup'); key(window, 'ShiftLeft', 'keyup'); await sleep(50);
    const shown = row().cells[1].querySelector('.combo').textContent === 'Left Shift + O';
    key(window, 'KeyO'); await sleep(50); key(window, 'KeyO', 'keyup');
    const alone = $('pause').textContent === 'Pause';
    key(window, 'ShiftLeft');
    key(window, 'KeyO');
    await sleep(50);
    key(window, 'KeyO', 'keyup');
    key(window, 'ShiftLeft', 'keyup');
    const paused = $('pause').textContent === 'Resume';
    key(window, 'F3'); await sleep(50); key(window, 'F3', 'keyup');
    const oldGone = $('pause').textContent === 'Resume';
    key(window, 'ShiftLeft');
    key(window, 'KeyO');
    await sleep(50);
    key(window, 'KeyO', 'keyup');
    key(window, 'ShiftLeft', 'keyup');
    $('hotkeys-reset').click();
    return shown && alone && paused && oldGone && $('pause').textContent === 'Pause';`],
  ['the settings panel closes and opens, and messages show over the game while it is closed', `
    $('panel-toggle').click(); await sleep(50);
    const closed = $('panel').hidden && $('panel-toggle').getAttribute('aria-expanded') === 'false';
    $('reset').click(); await sleep(50);
    const toast = !$('toast').hidden && $('toast').textContent === 'Reset.';
    $('panel-toggle').click(); await sleep(50);
    return closed && toast && !$('panel').hidden && $('toast').hidden;`],
  ['each settings tab shows its own parts, and every part has a tab', `
    const parts = [...$('panel').querySelectorAll('details')].filter(d => !d.hidden), seen = [];
    for (const b of [...$('panel-tabs').children].reverse()) {
      b.click();
      const now = parts.filter(d => getComputedStyle(d).display !== 'none');
      if (!now.length || now.some(d => d.dataset.tab !== b.dataset.show)) return false;
      seen.push(...now);
    }
    return seen.length === parts.length && new Set(seen).size === parts.length;`],
  ['the More menu opens, and closes after a choice, Escape or a click elsewhere', `
    const open = () => { $('more-toggle').click(); return !$('more').hidden; };
    const got = [$('more').hidden, open()];
    $('reset').click(); got.push($('more').hidden, open());
    window.dispatchEvent(new KeyboardEvent('keydown', { key: 'Escape' }));
    got.push($('more').hidden, open());
    $('screen').dispatchEvent(new PointerEvent('pointerdown', { bubbles: true }));
    return got.concat($('more').hidden).every(Boolean);`],
  ['a shorter save file is filled out; a longer one is refused with both sizes', `
    const importSave = async n => {
      const dt = new DataTransfer();
      dt.items.add(new File([new Uint8Array(n)], 'x.sav'));
      $('save-import').files = dt.files;
      $('save-import').dispatchEvent(new Event('change'));
      await sleep(400);
      return $('status').textContent;
    };
    const shorter = await importSave(32), longer = await importSave(100);
    return shorter.includes('filled with zeros') && longer.includes('100 bytes') &&
      longer.includes('64');`],
  ['a damaged game file is refused and the game keeps running', `
    const dt = new DataTransfer();
    dt.items.add(new File([new Uint8Array(100)], 'broken.gb'));
    $('stage').dispatchEvent(new DragEvent('drop',
      { dataTransfer: dt, bubbles: true, cancelable: true }));
    await sleep(800);
    return $('status').className === 'error' && $('game-title')
      .textContent.includes('Test system');`],
  ['loading another game while one runs switches to it', `
    $('test-system').click(); await sleep(800);
    return $('status').className === 'ok' && $('status').textContent.includes('loaded') &&
           $('game-title').textContent.includes('Test system');`],
  ['a failed save write warns, and switching games asks first', `
    const put = IDBObjectStore.prototype.put;
    IDBObjectStore.prototype.put = function () {
      throw new DOMException('full', 'QuotaExceededError');
    };
    for (let i = 0; i < 3; i++) {
      key(window, 'Enter');
      await sleep(200);
      key(window, 'Enter', 'keyup');
      await sleep(200);
    }
    await sleep(2600);
    const warned = !$('save-warning').hidden;
    let asked = false;
    window.confirm = () => { asked = true; return false; };
    $('test-system').click(); await sleep(800);
    const kept = $('status').textContent.startsWith('Kept');
    IDBObjectStore.prototype.put = put;
    await sleep(2600);
    return warned && asked && kept && $('save-warning').hidden;`],
  ['storage that does not answer is reported, and a save that could not be read is never written ' +
    'over', `
    // raw opens the player's storage, all lists every save in it, play starts
    // the Test system, and count plays until its save has changed and been
    // written.
    const raw = () => new Promise(r => {
      const q = indexedDB.open('multi-emu');
      q.onsuccess = () => r(q.result);
    });
    const all = async () => {
      const db = await raw(), q = db.transaction('saves').objectStore('saves').getAll();
      const v = await new Promise(r => { q.onsuccess = () => r(q.result); });
      db.close();
      return JSON.stringify(v.map(x => [x.updated, [...x.bytes].slice(0, 64)]));
    };
    const play = async () => { $('test-system').click(); await sleep(900); };
    const count = async () => {
      for (let i = 0; i < 3; i++) {
        key(window, 'Enter');
        await sleep(200);
        key(window, 'Enter', 'keyup');
        await sleep(200);
      }
      await sleep(2600);
    };
    const got = [], asked = [], ask = window.confirm; let answer = true;
    window.confirm = m => { asked.push(m); return answer; };
    await play();
    await count();
    $('close-game').click();
    await sleep(600);
    // The save is there but can't be read; then it can again.
    const before = await all(), get = IDBObjectStore.prototype.get; asked.length = 0;
    IDBObjectStore.prototype.get = function (...x) {
      if (this.name === 'saves') throw new Error('made up');
      return get.apply(this, x);
    };
    await play(); IDBObjectStore.prototype.get = get;
    got.push(before.length > 20, asked.length === 1 && asked[0].includes('could not be read'),
      $('status').textContent.includes('without its save'));
    await count(); got.push(await all() === before, !$('save-warning').hidden);
    answer = false;
    $('close-game').click();
    await sleep(500);
    got.push($('game-title').textContent !== '');
    const click = HTMLAnchorElement.prototype.click;
    let file = '';
    HTMLAnchorElement.prototype.click = function () { file = this.download; };
    answer = true;
    $('close-game').click();
    await sleep(500);
    HTMLAnchorElement.prototype.click = click;
    got.push(file.endsWith('.sav'), $('game-title').textContent === '', await all() === before);
    // Another tab holds the storage while it is being erased.
    const other = await raw(), gone = new Promise(r => {
      indexedDB.deleteDatabase('multi-emu').onsuccess = r;
    });
    asked.length = 0;
    answer = false;
    await sleep(200);
    $('test-system').click();
    await sleep(6500);
    got.push(asked.length === 1 && asked[0].includes("isn't answering"),
      $('game-title').textContent === '',
      $('status').textContent.includes('was not opened'));
    other.close();
    await gone;
    await sleep(300);
    asked.length = 0;
    await play();
    await count();
    got.push(!asked.length, $('game-title').textContent !== '', (await all()).length > 20);
    window.confirm = ask;
    if (!got.every(Boolean))
      throw new Error(got.join() + ' ' + asked.join('|') + ' ' + $('status').textContent);
    return true;`],
  ['Close game shows the start screen again', `
    $('close-game').click(); await sleep(400);
    return !$('placeholder').hidden && $('game-title').textContent === '' && $('close-game')
      .disabled &&
           $('pause').disabled && $('status').textContent.startsWith('Closed');`],
  ['cheats export to a file, and an import replaces the list after asking', `
    const rom = new Uint8Array(32768); rom.set([0x18, 0xFE], 0x100);   // an endless loop
    let sum = 0; for (let i = 0x134; i < 0x14D; i++) sum = sum - rom[i] - 1 & 255;
    rom[0x14D] = sum;
    const give = async (id, name, data, event) => {
      const dt = new DataTransfer(); dt.items.add(new File([data], name));
      if (event === 'drop') $(id).dispatchEvent(new DragEvent('drop',
        { dataTransfer: dt, bubbles: true, cancelable: true }));
      else { $(id).files = dt.files; $(id).dispatchEvent(new Event('change')); }
      await sleep(700);
    };
    await give('stage', 'made up.gb', rom, 'drop');
    const noneYet = $('cheats-export').disabled;
    const add = async (name, code) => {
      $('cheat-name').value = name;
      $('cheat-code').value = code;
      $('cheat-add').click();
      await sleep(200);
    };
    await add('Lives', '010238CD\\n020239CD'); await add('Coins', 'C100:05');
    $('cheat-list').querySelectorAll('input')[1].click(); await sleep(200);
    const shown = () => [...$('cheat-list').children].map(li => li.querySelector('label > div')
      .firstChild.data + li.querySelector('input').checked).join();
    const before = shown();
    let blob, name; const make = URL.createObjectURL, click = HTMLAnchorElement.prototype.click;
    URL.createObjectURL = b => { blob = b; return make.call(URL, b); };
    HTMLAnchorElement.prototype.click = function () { name = this.download; };
    $('cheats-export').click();
    URL.createObjectURL = make; HTMLAnchorElement.prototype.click = click;
    const file = await blob.text();
    let asked = 0, answer = false; window.confirm = () => { asked++; return answer; };
    $('cheat-list').querySelectorAll('button')[1].click(); await sleep(200);
    await add('Extra', 'C200:07');
    const changed = shown();
    await give('cheats-import', name, file);
    const canceled = asked === 1 && shown() === changed;
    answer = true;
    await give('cheats-import', name, file);
    const after = shown(), said = $('status').textContent;
    await give('cheats-import', 'other.cht', 'cheats = 1\\ncheat0_code = "7E0DBE63"\\n');
    const refused = $('status').className === 'error' && shown() === before && asked === 2;
    while ($('cheat-list').children.length) {
      $('cheat-list').querySelectorAll('button')[1].click();
      await sleep(150);
    }
    await give('cheats-import', name, file);
    const intoEmpty = shown() === before && asked === 2;
    $('close-game').click(); await sleep(400);
    await give('stage', 'made up.gb', rom, 'drop');
    const stored = shown() === before;
    $('close-game').click(); await sleep(400);
    const good = noneYet && name === 'made up.cht' && before === 'Livestrue,Coinsfalse' &&
      changed === 'Coinsfalse,Extratrue' && canceled && after === before &&
        said.startsWith('2 cheats imported') &&
      refused && intoEmpty && stored;
    if (!good)
      throw new Error(JSON.stringify({ noneYet, name, before, changed, canceled, after, said,
        refused, intoEmpty, stored, asked }));
    return true;`],
];

// ---- files dropped from the disk ----

// Drops real files and folders from the disk on an element, as a drag from
// the file manager does. Only the DevTools protocol can: a page can't make
// folder entries itself.
async function dropOn(send, id, paths) {
  const [x, y] = await inPage(send, `
    const box = document.getElementById('${id}'), el = box.querySelector('summary') ?? box;
    if (box.dataset.tab) $('panel-tabs').querySelector(\`[data-show=\${box.dataset.tab}]\`).click();
    el.scrollIntoView({ block: 'center' });
    await sleep(100);
    const b = el.getBoundingClientRect(); return [b.x + b.width / 2, b.y + b.height / 2];`);
  const data = { items: [], files: paths, dragOperationsMask: 1 };
  for (const type of ['dragEnter', 'dragOver', 'drop'])
    await send('Input.dispatchDragEvent', { type, x, y, data });
  await new Promise(r => setTimeout(r, 1500));
}

// Made-up files a core accepts as a GBA BIOS (16 KiB, starting with a
// branch), in a folder's subfolder beside files to leave out.
async function dropChecks(send) {
  const dir = mkdtempSync(join(tmpdir(), 'cartcade-drop-'));
  const bios = new Uint8Array(16384); bios[3] = 0xEA;
  const folder = join(dir, 'My BIOS');
  mkdirSync(join(folder, 'gba'), { recursive: true });
  writeFileSync(join(folder, 'gba', 'made up.bin'), bios);
  writeFileSync(join(folder, 'notes.txt'), 'not a BIOS');
  writeFileSync(join(folder, 'gba', '.hidden.bin'), bios.map((v, i) => i === 9 ? 1 : v));
  writeFileSync(join(dir, 'loose.bin'), bios);
  // Two made-up Game Boy boot files: they only switch themselves off. (The
  // second is another version of the first; one is kept.)
  const boot = new Uint8Array(256);
  boot.set([0x31, 0xFE, 0xFF]);
  boot.set([0x3E, 0x01, 0xE0, 0x50], 0xFC);
  mkdirSync(join(dir, 'boot'));
  writeFileSync(join(dir, 'boot', 'a.bin'), boot);
  boot[8] = 0x3C;
  writeFileSync(join(dir, 'boot', 'b.bin'), boot);
  const card = `[...document.querySelectorAll('.bios-file-name')].map(e => e.textContent)`;
  const results = [];
  const check = async (label, body) => {
    try {
      results.push([label, await inPage(send, body) === true]);
    } catch (err) { results.push([`${label}: ${err.message}`, false]); }
  };
  try {
    await inPage(send, `$('bios').open = false; return true;`);
    await dropOn(send, 'bios', [folder]);
    await check('a folder dropped on the closed BIOS section adds its BIOS', `
      return $('bios').open && !$('bios').classList.contains('dragging') && $('status')
        .textContent.includes('Game Boy Advance: set to made up.bin') &&
             ${card}.join() === 'made up.bin' && $('library').hidden;`);
    await inPage(send,
      `$('bios').querySelector('.bios-file button').click(); await sleep(400); return true;`);
    await dropOn(send, 'bios', [join(dir, 'loose.bin')]);
    await check('a file dropped on the BIOS section is added too',
      `return ${card}.join() === 'loose.bin';`);
    await dropOn(send, 'bios', [join(folder, 'notes.txt')]);
    await check('a file that is no BIOS is refused, and the BIOS kept',
      `return $('status').className === 'error' && ${card}.join() === 'loose.bin';`);
    await dropOn(send, 'test-system', [join(folder, 'notes.txt')]);
    await check('a drop elsewhere leaves the player open',
      `return !!$('stage') && ${card}.join() === 'loose.bin';`);
    await inPage(send,
      `$('bios').querySelector('.bios-file button').click(); await sleep(400); return true;`);
    await dropOn(send, 'bios', [join(dir, 'boot')]);
    await check('a boot file is added once, and Game Boy games use the chosen console', `
      const cards = ${card}.join(), meta = document.querySelector('.bios-file').textContent;
      // monochrome, an endless loop
      const rom = new Uint8Array(32768); rom.set([0x18, 0xFE], 0x100);
      let sum = 0; for (let i = 0x134; i < 0x14D; i++) sum = sum - rom[i] - 1 & 255;
      rom[0x14D] = sum;
      const drop = async () => {
        const dt = new DataTransfer();
        dt.items.add(new File([rom], 'made up.gb'));
        $('stage').dispatchEvent(new DragEvent('drop',
          { dataTransfer: dt, bubbles: true, cancelable: true }));
        await sleep(700);
      };
      const choose = v => {
        $('gb-model').value = v;
        $('gb-model').dispatchEvent(new Event('change'));
      };
      await drop();
      const loaded = $('status').textContent, gray = $('lcd-colors').disabled;
      $('state-save').click(); await sleep(400);
      choose('2');
      const told = $('status').textContent;
      $('power').click();
      await sleep(300);
      const color = !$('lcd-colors').disabled;
      $('state-load').click(); await sleep(400);
      const refused = $('status').textContent;
      choose('0'); $('power').click(); await sleep(300);
      $('state-load').click(); await sleep(400);
      const back = $('status').className === 'ok' && $('lcd-colors').disabled;
      const screens = [shows('handheld-filter'), shows('filter')];
      choose('4'); screens.push(shows('handheld-filter'));       // not before the power cycle
      $('power').click(); await sleep(300);
      screens.push(shows('handheld-filter'), shows('filter'));
      choose('0');
      $('close-game').click(); await sleep(300);
      document.querySelector('.bios-file button').click(); await sleep(300);
      const good = cards === 'Game Boy boot file' && meta.includes('a.bin') &&
        loaded.includes('a.bin') && gray &&
        told.includes('Power cycle') && color &&
        refused.includes('running on a Game Boy.') && back &&
        screens.join() === 'true,false,true,false,true';
      if (!good)
        throw new Error(JSON.stringify({ cards, meta, loaded, gray, told, color, refused, back,
          screens }));
      return true;`);
    await check('a European NES game runs at 50 Hz, and the setting changes that at a power cycle',
      `
      const rom = new Uint8Array(16 + 0x8000 + 0x2000); rom.set([0x4E, 0x45, 0x53, 0x1A, 2, 1]);
      rom.set([0x4C, 0x00, 0x80], 16); rom.set([0, 0x80, 0, 0x80, 0, 0x80], 16 + 0x7FFA);
      const dt = new DataTransfer(); dt.items.add(new File([rom], 'made up (Europe).nes'));
      const kept = { instantiate: WebAssembly.instantiate };
      let e;                                                     // the running core's exports
      WebAssembly.instantiate = async (...x) => {
        const r = await kept.instantiate.apply(WebAssembly, x);
        e = (r.instance || r).exports;
        return r;
      };
      const speed = () => {
        const v = new DataView(e.memory.buffer, e.emu_info());
        return Math.round(v.getUint32(32, true) / v.getUint32(36, true));
      };
      $('stage').dispatchEvent(new DragEvent('drop',
        { dataTransfer: dt, bubbles: true, cancelable: true }));
      await sleep(700);
      const loaded = $('status').textContent, first = speed();
      const choose = v => {
        $('nes-region').value = v;
        $('nes-region').dispatchEvent(new Event('change'));
      };
      choose('1');
      const told = $('status').textContent;
      $('power').click();
      await sleep(300);
      const cycled = $('status').textContent, second = speed();
      choose('0');
      WebAssembly.instantiate = kept.instantiate;
      $('close-game').click(); await sleep(300);
      if (!(loaded.includes('loaded') && told.includes('Power cycle') &&
        cycled.includes('Power cycled') &&
        first === 50 && second === 60)) throw new Error(JSON.stringify({ loaded, told, cycled,
          first, second }));
      return true;`);
    await check('a light-gun game gets its Zapper by itself, and the choice is the user\'s', `
      const rom = new Uint8Array(16 + 0x8000 + 0x2000);
      rom.set([0x4E, 0x45, 0x53, 0x1A, 2, 1, 0, 8]); rom[15] = 8;
      rom.set([0x4C, 0x00, 0x80], 16); rom.set([0, 0x80, 0, 0x80, 0, 0x80], 16 + 0x7FFA);
      const dt = new DataTransfer(); dt.items.add(new File([rom], 'made up gun.nes'));
      $('stage').dispatchEvent(new DragEvent('drop',
        { dataTransfer: dt, bubbles: true, cancelable: true }));
      await sleep(700);
      const seen = () => [$('device2').selectedOptions[0].text,
        $('screen').classList.contains('aiming'), !$('accessory-note').hidden].join();
      const own = seen();
      set('device2', 'more'); const four = seen();
      set('device2', 'pad'); const pad = seen();
      set('device2', 'auto'); const again = seen();
      $('close-game').click(); await sleep(300);
      const closed = $('screen').classList.contains('aiming');
      if (!(own === 'Automatic: Zapper (mouse),true,true' && again === own && !closed &&
        four.endsWith(',false,true') && pad.endsWith(',false,false')))
        throw new Error(JSON.stringify({ own, four, pad, again, closed }));
      return true;`);
    await check('a Virtual Boy game: both D-pads, its views and color', `
      const rom = Uint8Array.from(atob('${Buffer.from(virtualBoy()).toString('base64')}'),
        c => c.charCodeAt(0));
      const kept = WebAssembly.instantiate; let e;
      WebAssembly.instantiate = async (...x) => {
        const r = await kept.apply(WebAssembly, x);
        e = (r.instance || r).exports;
        return r;
      };
      const dt = new DataTransfer(); dt.items.add(new File([rom], 'made up.vb'));
      $('stage').dispatchEvent(new DragEvent('drop',
        { dataTransfer: dt, bubbles: true, cancelable: true }));
      await sleep(1200);
      WebAssembly.instantiate = kept;
      const kept2 = () => JSON.parse(localStorage.getItem('multi-emu-settings'));
      // the color of a dot both eyes light
      const dot = () => [...new Uint8Array(e.memory.buffer,
        e.emu_video_buffer() + 53 * e.emu_video_pitch() + 108 * 4, 3)].map(v => +(v > 0)).join('');
      const got = { loaded: $('status').textContent, rows: $('mapping').rows.length,
        right: $('mapping').textContent.includes('Right pad up') };
      for (const k of ['ArrowLeft', 'KeyI', 'KeyX']) key(window, k);
      await sleep(200);
      got.pad = new DataView(e.memory.buffer).getUint32(e.emu_ram_find(0x05000008), true)
        .toString(16);
      for (const k of ['ArrowLeft', 'KeyI', 'KeyX']) key(window, k, 'keyup');
      $('pause').click(); await sleep(100);
      got.dots = [dot()];
      set('vb-color', 'ffffff'); got.dots.push(dot());
      set('vb-view', '2'); got.dots.push(dot(), $('vb-color').disabled);
      set('vb-view', '3'); got.dots.push(e.emu_video_width(), kept2().vbView, kept2().vbColor);
      set('vb-view', '0'); set('vb-color', 'ff0000');
      $('close-game').click(); await sleep(300);
      if (!(got.loaded.startsWith('Virtual Boy: made up') && got.rows === 14 && got.right &&
        got.pad === '246' && got.dots.join() === '100,111,111,true,768,3,ffffff'))
        throw new Error(JSON.stringify(got));
      return true;`);
    await check('a Game & Watch game: its buttons, and artwork opened while it runs', `
      const drop = async (data, name) => {
        const dt = new DataTransfer();
        dt.items.add(new File([Uint8Array.from(atob(data), c => c.charCodeAt(0))], name));
        $('stage').dispatchEvent(new DragEvent('drop',
          { dataTransfer: dt, bubbles: true, cancelable: true }));
        await sleep(1500);
        return $('status').textContent;
      };
      const got = { early: await drop('${GW_ART}', 'art.zip') };
      const kept = WebAssembly.instantiate; let e;
      WebAssembly.instantiate = async (...x) => {
        const r = await kept.apply(WebAssembly, x);
        e = (r.instance || r).exports;
        return r;
      };
      got.loaded = await drop('${GW_GAME}', 'made up.zip');
      WebAssembly.instantiate = kept;
      // the color at a place given in shares of the picture
      const at = (x, y) => [...new Uint8Array(e.memory.buffer, e.emu_video_buffer() +
        Math.floor(y * e.emu_video_height()) * e.emu_video_pitch() +
        Math.floor(x * e.emu_video_width()) * 4, 3)];
      got.rows = $('mapping').rows.length;
      got.names = $('mapping').textContent.includes('Game A');
      key(window, 'Enter'); await sleep(200);
      got.pressed = new Uint8Array(e.memory.buffer)[e.emu_ram_find(0x1B)];
      key(window, 'Enter', 'keyup');
      got.bare = [at(0.25, 0.5).join(), at(0.75, 0.5)[0] > 150];
      set('gw-view', '1'); await sleep(500);
      got.note = $('gw-note').textContent.startsWith('No artwork');
      got.art = await drop('${GW_ART}', 'art.zip');
      got.unit = [at(0.05, 0.05), at(0.3, 0.5), at(0.7, 0.5)].map(c => c.join()).join(' ');
      set('gw-view', '0'); await sleep(200);
      $('close-game').click(); await sleep(300);
      if (!(/Start the game first/.test(got.early) && got.rows === 13 && got.names &&
        got.loaded.startsWith('Game & Watch: made up') && got.pressed === 4 && got.note &&
        got.bare.join() === '0,0,0,true' && got.art === 'Artwork on: art.zip.' &&
        got.unit === '0,204,0 0,0,0 0,204,0'))
        throw new Error(JSON.stringify(got));
      return true;`);
    await check('a Pokémon Mini game: its buttons, their names, and its clock', `
      const dt = new DataTransfer();
      dt.items.add(new File([Uint8Array.from(atob('${PM_GAME}'), c => c.charCodeAt(0))],
        'made up.min'));
      const kept = WebAssembly.instantiate; let e;
      WebAssembly.instantiate = async (...x) => {
        const r = await kept.apply(WebAssembly, x);
        e = (r.instance || r).exports;
        return r;
      };
      $('stage').dispatchEvent(new DragEvent('drop',
        { dataTransfer: dt, bubbles: true, cancelable: true }));
      await sleep(1500);
      WebAssembly.instantiate = kept;
      const byte = at => new Uint8Array(e.memory.buffer)[e.emu_ram_find(at)];
      const got = { loaded: $('status').textContent, rows: $('mapping').rows.length,
        names: ['Shake', 'Power'].every(n => $('mapping').textContent.includes(n)) };
      for (const code of ['KeyX', 'KeyC', 'KeyQ']) {
        key(window, code); await sleep(150);
        key(window, code, 'keyup'); await sleep(100);
      }
      got.pressed = [0x1910, 0x1911, 0x1912, 0x1918].map(byte).join();
      got.rumble = !$('extras-rumble').hidden;
      $('close-game').click(); await sleep(300);
      if (!(got.loaded.startsWith('Pokémon Mini: made up') && got.rows === 9 && got.names &&
        got.pressed === '1,0,1,1' && got.rumble)) throw new Error(JSON.stringify(got));
      return true;`);
    await check('a Nintendo 64 game: its controls and stick, its paks, saves, states and cheats', `
      const rom = Uint8Array.from(atob('${Buffer.from(nintendo64()).toString('base64')}'),
        c => c.charCodeAt(0));
      const kept = WebAssembly.instantiate; let e;
      WebAssembly.instantiate = async (...x) => {
        const r = await kept.apply(WebAssembly, x);
        e = (r.instance || r).exports;
        return r;
      };
      const dt = new DataTransfer(); dt.items.add(new File([rom], 'made up.z64'));
      $('stage').dispatchEvent(new DragEvent('drop',
        { dataTransfer: dt, bubbles: true, cancelable: true }));
      await sleep(1500);
      WebAssembly.instantiate = kept;
      const got = {}, m = a => new Uint8Array(e.memory.buffer)[e.emu_ram_find(a)],
        word = a => [0, 1, 2, 3].map(i => m(a + i).toString(16).padStart(2, '0')).join('');
      got.loaded = $('status').textContent;
      got.rows = [...$('mapping')
        .rows].map(r => r.cells[0].textContent + ' ' + r.cells[1].textContent).join('; ');
      key(window, 'ArrowUp');
      key(window, 'KeyX');
      key(window, 'KeyS');
      key(window, 'KeyI');
      await sleep(200);
      got.pad = word(0x80300104);
      for (const k of ['ArrowUp', 'KeyX', 'KeyS', 'KeyI']) key(window, k, 'keyup');
      await sleep(200); got.rest = word(0x80300104);
      // Stretched to 16:9, remembered for this game, and as it was again. The
      // last area drawn to is the picture's.
      const gl = $('screen').getContext('webgl2'), draw = gl.viewport, wide = $('n64-wide');
      let shape;
      gl.viewport = (x, y, w, h) => { shape = (w / h).toFixed(2); draw.call(gl, x, y, w, h); };
      const looks = () => [wide.checked, wide.disabled, shape,
        Object.keys(JSON.parse(localStorage.getItem('multi-emu-settings')).n64Wide ?? {}).length];
      got.wide = [];
      for (let i = 0; i < 2; i++) { wide.click(); await sleep(200); got.wide.push(looks().join()); }
      delete gl.viewport;
      // Another pak, chosen in the panel, is in the controller at once and is
      // remembered for this game.
      const pak = v => { $('n64-pak').value = v; $('n64-pak').dispatchEvent(new Event('change')); };
      got.pak = [!$('extras').hidden, $('n64-pak').selectedOptions[0].text,
        $('extras-rumble').hidden];
      pak('pak');
      got.swapped = [$('extras-rumble').hidden, $('status').textContent, e.emu_cart_extras(),
        Object.values(JSON.parse(localStorage.getItem('multi-emu-settings')).n64Paks).join()];
      pak('auto');
      got.auto = [e.emu_cart_extras(),
        JSON.stringify(JSON.parse(localStorage.getItem('multi-emu-settings')).n64Paks)];
      $('pause').click(); await sleep(100); const at = word(0x80300100);
      $('state-save').click(); await sleep(1500); got.saved = $('status').textContent;
      const db = await new Promise(r => {
        const q = indexedDB.open('multi-emu');
        q.onsuccess = () => r(q.result);
      });
      const all = await new Promise(r => {
        const q = db.transaction('states').objectStore('states').getAll();
        q.onsuccess = () => r(q.result);
      });
      db.close();
      // The state is packed small in the storage, and brings the game back.
      const rec = all.find(x => x.name === 'made up.z64');
      got.small = [rec.packed > 9e6, rec.bytes.length < 1e6];
      $('pause').click();
      await sleep(500);
      const on = word(0x80300100);
      $('pause').click();
      await sleep(100);
      $('state-load').click(); await sleep(1000);
      got.back = [$('status').textContent, on !== at,
        parseInt(word(0x80300100), 16) - parseInt(at, 16) < 60];
      if ($('pause').textContent === 'Resume') $('pause').click();
      got.size = [$('screen').width > 0, e.emu_video_width(), e.emu_video_height()];
      wide.click(); $('close-game').click(); await sleep(300);
      got.ended = [wide.checked, wide.disabled];
      const right = got.loaded.includes('Nintendo 64') && got.rows.includes('Z S;') &&
        got.rows.includes('C up I') &&
        got.rows.includes('Stick up ↑') && got.rows.split(';').length === 18 &&
        got.pad === 'a0080050' && got.rest === '00000000' &&
          got.pak.join() === 'true,Automatic (Rumble Pak),false' &&
          got.swapped[0] && got.swapped[2] === 0 && got.swapped[3] === 'pak' &&
        got.wide.join(' ') === 'true,false,1.78,1 false,false,1.33,0' && got.ended.join() ===
          'false,true' && got.auto.join() === '4,{}' &&
          got.saved.startsWith('Saved') && got.small.every(Boolean) &&
          got.back[0].startsWith('Loaded') && got.back[1] && got.back[2];
      if (!right) throw new Error(JSON.stringify(got));
      return true;`);
    await check('a Nintendo 64 game\'s Transfer Paks: Game Boy games, their saves kept safe, and ' +
      'rumble in each controller', `
      const rom = Uint8Array.from(atob('${Buffer.from(pakCheck()).toString('base64')}'),
        c => c.charCodeAt(0));
      const kept = WebAssembly.instantiate, pads = navigator.getGamepads;
      let e;
      const shook = [0, 0, 0];
      WebAssembly.instantiate = async (...x) => {
        const r = await kept.apply(WebAssembly, x);
        e = (r.instance || r).exports;
        return r;
      };
      const play = async () => {
        const dt = new DataTransfer();
        dt.items.add(new File([rom], 'paks.z64'));
        $('stage').dispatchEvent(new DragEvent('drop',
          { dataTransfer: dt, bubbles: true, cancelable: true }));
        await sleep(1200);
      };
      // gb makes a cartridge file, hash is its key in the storage, and save and
      // saved write and read its save there.
      const gb = (name, fill, ram = 2) => {
        const b = new Uint8Array(0x8000).fill(fill);
        b[0x104] = 0xCE;
        b[0x105] = 0xED;
        b[0x106] = 0x66;
        b[0x143] = 0;
        b[0x147] = 0x1B;
        b[0x149] = ram;
        return new File([b], name);
      };
      const hash = async f => 'gb:' + [...new Uint8Array(await crypto.subtle.digest('SHA-256',
        await f.arrayBuffer()))].map(x => x.toString(16).padStart(2, '0')).join('');
      const store = async (mode, use) => {
        const db = await new Promise(r => {
          const q = indexedDB.open('multi-emu');
          q.onsuccess = () => r(q.result);
        });
        const q = use(db.transaction('saves', mode).objectStore('saves'));
        const v = await new Promise(r => { q.onsuccess = () => r(q.result); });
        db.close();
        return v;
      };
      const save = (f, bytes) => hash(f)
        .then(k => store('readwrite',
          s => s.put({ bytes, updated: Date.now(), core: 'gb', name: f.name }, k))),
        saved = f => hash(f).then(k => store('readonly', s => s.get(k)));
      // One controller's row in the panel: pak chooses its pak, give chooses a
      // file, and mem reads the cartridge's save in the core.
      const row = port => $('pak-rows').children[port],
        note = port => row(port).querySelector('.hint').textContent;
      const pak = async (port, v) => {
        const s = row(port).querySelector('select');
        s.value = v;
        s.dispatchEvent(new Event('change'));
        await sleep(200);
      };
      const give = async (port, f) => {
        const dt = new DataTransfer();
        dt.items.add(f);
        const i = row(port).querySelector('input');
        i.files = dt.files;
        i.dispatchEvent(new Event('change'));
        await sleep(400);
      };
      const mem = (port, i) => new Uint8Array(e.memory.buffer, e.emu_gb_cart_save(port) + i, 1),
        want = (what, ok) => {
        if (!ok) throw new Error(what + ': ' + $('status').textContent + ' | ' + note(0));
      };
      const one = gb('one.gb', 1), two = gb('two.gb', 2), odd = gb('odd.gb', 3);
      await save(one, new Uint8Array(0x2000).fill(0x55));
      await save(odd, new Uint8Array(0x9000).fill(0x66));
      // Three pretend controllers that count how often they shake.
      const buttons = Array.from({ length: 17 }, () => ({ pressed: false, value: 0 }));
      navigator.getGamepads = () => [0, 1,
        2].map(i => ({ id: 'made up ' + i, index: i, mapping: 'standard', connected: true,
          axes: [0, 0, 0, 0], buttons,
        vibrationActuator: { playEffect: async () => { shook[i]++; }, reset: async () => {} } }));
      try {
        await play();
        want('rows', [0, 1, 2, 3].map(p => row(p).hidden).join() === 'false,false,false,true' &&
          row(1)
          .querySelector('select').options.length === 3);
        await pak(0, 'transfer');
        want('empty', !row(0).querySelector('.gb-slot').hidden && note(0).startsWith('Choose'));
        await give(0, one);
        want('its save is there', note(0)
          .startsWith('one.gb') && e.emu_gb_cart_save_size(0) === 0x2000 && mem(0, 5)[0] === 0x55);
        mem(0, 5)[0] = 0xAA; await sleep(2600);
        const back = await saved(one);
        want('and what the game writes is kept',
          back.bytes[5] === 0xAA && back.bytes[6] === 0x55 && back.name === 'one.gb');
        await pak(1, 'transfer');
        await give(1, one);
        want('one game, one pak', $('status')
          .textContent.includes('already in controller 1') && !e.emu_gb_cart_save_size(1));
        await give(1, odd);
        want('a save that does not fit',
          !e.emu_gb_cart_save_size(1) && (await saved(odd)).bytes.length === 0x9000);
        await give(1, new File([rom], 'x.z64'));
        want('not a Game Boy game', $('status').textContent.includes("isn't a Game Boy game"));
        // From the library, which finds it again next time.
        const dt = new DataTransfer();
        dt.items.add(two);
        $('lib-add-input').files = dt.files;
        $('lib-add-input').dispatchEvent(new Event('change'));
        await sleep(600);
        row(1).querySelector('.buttons button').click(); await sleep(200);
        want('the library offers it', !$('library').hidden && $('lib-pick')
          .textContent.includes('controller 2') && $('lib-list').children.length === 1);
        $('lib-list').querySelector('button').click(); await sleep(500);
        want('chosen', $('library').hidden && $('lib-pick').textContent && note(1)
          .startsWith('two.gb') && $('game-title').textContent.includes('paks'));
        mem(1, 9)[0] = 0x77; $('close-game').click(); await sleep(500);
        want('kept on closing', (await saved(two)).bytes[9] === 0x77);
        await play();
        want('put back', note(1).startsWith('two.gb') && mem(1, 9)[0] === 0x77 && note(0)
          .includes("couldn't be read"));
        // Rumble: the third controller's motor only.
        const at = i => e.emu_ram_find(0x80300000 + i), m = () => new Uint8Array(e.memory.buffer),
          bytes = [0, 0, 35, 1, 3, 0xC0, 0, ...Array(32).fill(1), 0, 0xFE];
        const s2 = async () => {
          bytes.forEach((x, i) => { m()[at(i)] = x; });
          m()[at(63)] = 1;
          m()[at(0x43)] = 1;
          await sleep(500);
        };
        if (!$('rumble').checked) $('rumble').click();
        await s2();
        want('rumble ' + shook + ' ' + e.emu_port_rumble(2),
          shook[2] > 1 && !shook[0] && !shook[1]);
        await pak(0, 'auto');
        await pak(1, 'auto');
        const chosen = JSON.parse(localStorage.getItem('multi-emu-settings')).n64Paks;
        want('settings cleared', JSON.stringify(chosen) === '{}');
        $('close-game').click(); await sleep(300);
        for (const b of [...$('lib-folders').querySelectorAll('button')])
          if (b.textContent === 'Remove') {
          b.click();
          await sleep(150);
        }
        for (const f of [one, two, odd])
          await hash(f).then(k => store('readwrite', s => s.delete(k)));
        if (!$('library').hidden) $('lib-close').click();
      } finally {
        WebAssembly.instantiate = kept;
        navigator.getGamepads = pads;
        window.dispatchEvent(new Event('gamepaddisconnected'));
      }
      return true;`);
  } finally { rmSync(dir, { recursive: true, force: true }); }
  return results;
}

// ---- storage from an earlier visit, backups, clocks and extras ----

// What was kept from an earlier visit is tested when the page opens.
async function reopenChecks(send) {
  const dir = mkdtempSync(join(tmpdir(), 'cartcade-lib-'));
  // an empty NES cartridge
  const rom = new Uint8Array(16 + 16384 + 8192); rom.set([0x4E, 0x45, 0x53, 0x1A, 1, 1]);
  mkdirSync(join(dir, 'Kept games')); writeFileSync(join(dir, 'Kept games', 'made up.nes'), rom);
  // Pasted into the checks below: opens the storage, and reads a whole store of
  // it.
  const db = `const db = await new Promise(r => {
      const q = indexedDB.open('multi-emu');
      q.onsuccess = () => r(q.result);
    });
    const all = (store, get) => new Promise(r => {
      const q = db.transaction(store).objectStore(store)[get]();
      q.onsuccess = () => r(q.result);
    });`;
  const reopen = async () => {
    await send('Page.reload');
    await new Promise(r => setTimeout(r, 2000));
  };
  const results = [];
  const check = async (label, body, click = false) => {
    try {
      results.push([label, await inPage(send, body, click) === true]);
    } catch (err) { results.push([`${label}: ${err.message}`, false]); }
  };
  try {
    // One folder that works, then records of a folder and BIOS files that
    // don't.
    await dropOn(send, 'stage', [join(dir, 'Kept games')]);
    await inPage(send, `${db}
      const t = db.transaction(['library', 'bios'], 'readwrite'), good = new Uint8Array(16384);
      good[3] = 0xEA;
      t.objectStore('library').put({ id: 'dead', name: 'Dead folder', handle: null,
        games: [{ path: 'x.gb', name: 'x.gb', kind: 'gb', size: 9 }], scanned: 1 }, 'dead');
      t.objectStore('bios').put({ bytes: good, name: 'good.bin', added: 1 }, 'gba');
      const boot = new Uint8Array(256); boot.set([0x31, 0xFE, 0xFF]); boot.set([0xE0, 0x50], 0xFE);
      t.objectStore('bios').put({ files: [{ name: 'broken.bin', bytes: new Uint8Array(7),
        added: 1 },
        { name: 'boot.bin', bytes: boot, label: 'Game Boy boot file', added: 1 }] }, 'gb');
      t.objectStore('bios').put({ name: 'empty.bin', added: 1 }, 'test');
      await new Promise(r => { t.oncomplete = r; });
      db.close();
      return true;`);
    await reopen();
    await check('reopening clears folders and BIOS files that no longer work, and keeps the rest',
      `${db}
      const folders = (await all('library', 'getAll')).map(f => f.name).join(),
        bios = (await all('bios', 'getAllKeys')).join(), said = $('status').textContent;
      const gb = await new Promise(r => {
        const q = db.transaction('bios').objectStore('bios').get('gb');
        q.onsuccess = () => r(q.result.files.map(f => f.name).join());
      });
      db.close();
      const shown = [...document.querySelectorAll('.lib-folder > span:first-child')].map(e =>
        e.textContent).join();
      const good = folders === 'Kept games' && shown === folders && bios === 'gb,gba' &&
        gb === 'boot.bin' &&
        said.includes('Dead folder') && said.includes('broken.bin, empty.bin') &&
          !said.includes('good.bin');
      if (!good) throw new Error(JSON.stringify({ folders, shown, bios, gb, said }));
      return true;`);
    await reopen();
    await check('with nothing to clear, reopening says nothing',
      `return $('status').textContent === '' && document.querySelectorAll('.lib-folder').length ` +
        `=== 1;`);
    rmSync(join(dir, 'Kept games'), { recursive: true });
    await reopen();
    await check('a folder the browser must ask about stays when it can\'t ask', `
      const at = document.querySelector('#lib-list button');
      if (!at) return true;                    // already cleared: nothing to ask about
      const wasAsked = navigator.userActivation.isActive;
      at.click(); await sleep(400);
      return !wasAsked && document.querySelectorAll('.lib-folder').length === 1 &&
        $('status').textContent.includes('Click or press a key');`);
    await check('a folder that was deleted is cleared too, or when next used', `
      // The user allows it: no one can answer the browser's own question here.
      const { prototype } = FileSystemHandle;
      let state = 'prompt';
      prototype.queryPermission = async () => state;
      prototype.requestPermission = async () => state = 'granted';
      const at = document.querySelector('#lib-list button');
      if (at) { at.click(); await sleep(600); }
      return document.querySelectorAll('.lib-folder').length === 0 && $('status')
        .textContent.includes('Kept games');`, true);
  } finally { rmSync(dir, { recursive: true, force: true }); }
  return results;
}

// Exports everything, wipes the player, and imports it again.
async function backupChecks(send) {
  const results = [];
  const check = async (label, body) => {
    try {
      results.push([label, await inPage(send, body) === true]);
    } catch (err) { results.push([`${label}: ${err.message}`, false]); }
  };
  // Pasted into the checks below: dump is everything stored, as text to
  // compare; give imports a file; zip is the backup made earlier, kept while
  // the page reloads.
  const helpers = `
    const dump = async () => {
      const db = await new Promise(r => {
        const q = indexedDB.open('multi-emu');
        q.onsuccess = () => r(q.result);
      });
      const get = (s, m) => new Promise(r => {
        const q = db.transaction(s).objectStore(s)[m]();
        q.onsuccess = () => r(q.result);
      });
      const out = {};
      for (const s of ['saves', 'states', 'cheats', 'bios', 'games']) {
        const k = await get(s, 'getAllKeys'), v = await get(s, 'getAll');
        out[s] = k.map((key, i) => [key, v[i]]).filter(([, v]) => !Array.isArray(v) || v.length); }
      db.close();
      // The time played went on after the export.
      return JSON.stringify(out, (k, v) => k === 'seconds' ? undefined :
        v instanceof Uint8Array ? [...v].join() :
        // fields in any order
        v && typeof v === 'object' && !Array.isArray(v)
          ? Object.fromEntries(Object.entries(v).sort(([a], [b]) => a < b ? -1 : 1)) : v);
    };
    const give = async (bytes, name) => {
      const dt = new DataTransfer();
      dt.items.add(new File([bytes], name));
      $('backup-import').files = dt.files;
      $('backup-import').dispatchEvent(new Event('change'));
      await sleep(900);
    };
    const zip = () => Uint8Array.from(atob(sessionStorage.zip), c => c.charCodeAt(0));`;
  const wait = ms => new Promise(r => setTimeout(r, ms));
  // Every setting away from its default, and cheats of every kind.
  const chosen = { filter: 'smooth', handheldFilter: 'lcd', integerScale: true, trimEdges: true,
    brightness: 140, lcdColors: { gb: true, gba: true },
    audioFilter: 'warm', volume: 0.35, muted: true,
    channelVolumes: { 'Pulse 1': 40 }, slot: 3,
    mappings: { keyboard: { gb: { A: ['KeyQ'] }, snes: { X: ['KeyU'] } } },
    hotkeys: { pause: { keys: ['KeyP'], pad: [8, 5] } }, panelOpen: false, overclock: 150,
    gbModel: 2, nesRegion: 2,
      nesDevice: 'paddle', snesDevice: 'gun', scopeTurbo: true, tiltMouse: true, rumble: false,
      diskAuto: false,
      light: 200,
      tvCable: 'composite', panelTab: 'system', touchButtons: 'off',
      ghosting: true, runAhead: 2, nesEdges: true, fastSpeed: 6, off: ['printer'],
      fastMute: true, resume: true, favorites: ['gb:made up.gb'],
      autofire: { gb: { buttons: ['A'], frames: 2 } },
      covers: false, hiddenArt: ['gb:made up.gb'],
      clipToDisk: false, vbView: 2, vbColor: 'ffffff', gwView: 1,
      ownLook: { tv: { filter: 'crt', cable: 'off' },
        handheld: { filter: 'lcd', ghosting: false, lcdColors: { gba: true } } },
      n64Paks: { 'n64:made-up': 'rumble' }, n64Wide: { 'n64:made-up': true },
      n64GbGames: { 'n64:made-up': { name: 'made up.gb', folder: 'f1', path: 'made up.gb' } } };
  await inPage(send, `${helpers}
    $('mute').click();                         // any change stores every setting
    const have = Object.keys(JSON.parse(localStorage.getItem('multi-emu-settings'))),
      chosen = ${JSON.stringify(chosen)};
    const missed = have.filter(k => !(k in chosen));
    if (have.length < 20 || missed.length)
      throw new Error(have.length + ' settings; this test leaves out: ' + missed);
    for (const [id, k] of [['filter', 'filter'], ['handheld-filter', 'handheldFilter'],
      ['audio-filter', 'audioFilter']])
      chosen[k] = [...$(id).options].at(-1).value;
    const db = await new Promise(r => {
      const q = indexedDB.open('multi-emu');
      q.onsuccess = () => r(q.result);
    });
    const t = db.transaction(['cheats', 'bios'], 'readwrite'), s = t.objectStore('cheats');
    const c = (name, code, type, on) => ({ name, code, type, on });
    s.put([c('Lives "99"', '010238CD', 'auto', true),
      c('Two lines', '00CD38\\n01FF56D3', 'auto', false)],
      'gb:' + '1'.repeat(64));
    s.put([c('GS', '12345678 9ABCDEF0', 'gs', true), c('AR', '12345678 9ABCDEF0', 'ar3', false),
      c('CB', '32001234 0063', 'cb', true)], 'gba:' + '2'.repeat(64));
    s.put([c('Genie', 'SXIOPO', 'auto', true)], 'nes:' + '3'.repeat(64));
    s.put([c('PAR', '7E0DBE63', 'auto', false)], 'snes:' + '4'.repeat(64));
    s.put([c('N64', '8133B176 0C00', 'auto', true)], 'n64:' + '5'.repeat(64));
    const bios = new Uint8Array(16384); bios[3] = 0xEA;
    t.objectStore('bios').put({ bytes: bios, name: 'made up.bin', added: 1 }, 'gba');
    await new Promise(r => { t.oncomplete = r; }); db.close();
    localStorage.setItem('multi-emu-settings', JSON.stringify(chosen));
    sessionStorage.settings = JSON.stringify(chosen);
    return true;`);
  await send('Page.reload'); await wait(2000);
  // Start changes the Test system's save, which is written within 2 seconds.
  await inPage(send, `
    window.confirm = () => true; $('test-system').click(); await sleep(800);
    key(window, 'Enter'); await sleep(200); key(window, 'Enter', 'keyup'); await sleep(2600);
    $('state-save').click(); await sleep(400);
    return true;`);
  await check('Export everything makes a ZIP of it all', `${helpers}
    let blob, name; const make = URL.createObjectURL, click = HTMLAnchorElement.prototype.click;
    URL.createObjectURL = b => { blob = b; return make.call(URL, b); };
    HTMLAnchorElement.prototype.click = function () { name = this.download; };
    $('backup-export').click(); for (let i = 0; i < 40 && !name; i++) await sleep(100);
    URL.createObjectURL = make; HTMLAnchorElement.prototype.click = click;
    $('close-game').click(); await sleep(500);
    let s = '';
    for (const b of new Uint8Array(await blob.arrayBuffer())) s += String.fromCharCode(b);
    sessionStorage.zip = btoa(s); sessionStorage.before = await dump();
    const n = JSON.parse(sessionStorage.before);
    const good = /^cartcade-backup-\\d{4}-\\d\\d-\\d\\d\\.zip$/.test(name) && n.saves.length &&
      n.states.length &&
      n.cheats.length >= 5 && n.bios.length;
    if (!good) throw new Error(JSON.stringify({ name, status: $('status').textContent,
      n: Object.values(n).map(v => v.length) }));
    return true;`);
  await inPage(send, `window.confirm = () => true; $('factory-reset').click(); return true;`);
  await wait(2000);
  await check('a canceled or damaged import changes nothing', `${helpers}
    const clean = await dump(); let text = '';
    window.confirm = t => { text = t; return false; };
    await give(zip(), 'b.zip');
    const canceled = $('status').textContent.includes('canceled') && text.includes('save state');
    const bad = zip(); bad.fill(0, 200, 400); text = '';
    await give(bad, 'b.zip');
    return canceled && $('status').className === 'error' && !text && await dump() === clean &&
      clean !== sessionStorage.before;`);
  await inPage(send, `${helpers} window.confirm = () => true; give(zip(), 'b.zip'); return true;`);
  await wait(3000);
  await check('an import after a reset brings everything back', `${helpers}
    const same = await dump() === sessionStorage.before, said = $('status').textContent;
    const want = JSON.parse(sessionStorage.settings),
      got = JSON.parse(localStorage.getItem('multi-emu-settings'));
    const lost = Object.keys(want).filter(k => JSON.stringify(want[k]) !== JSON.stringify(got[k]));
    if (lost.length)
      throw new Error('settings that changed: ' + lost.map(k => k + ' ' + JSON.stringify(got[k])));
    const shown = [$('filter').value, $('handheld-filter').value,
      $('audio-filter').value, $('overclock').value,
      $('gb-model').value,
      $('nes-region').value, $('mute').checked, $('integer-scale').checked, $('trim-edges').checked,
      $('scope-turbo').checked, $('run-ahead').value, $('tv-cable').value, $('ghosting').checked,
      $('nes-edges').checked, $('slot').value, $('panel').hidden, $('fast-speed').value,
      $('fast-mute').checked, $('disk-auto').checked, $('brightness').value,
      $('brightness-value').textContent];
    if (JSON.stringify(shown) !== JSON.stringify([want.filter, want.handheldFilter,
      want.audioFilter, '150', '2', '2', true, true, true,
      true, '2', 'composite', true, true, '3', true, '6', true, false, '140', '140%']))
      throw new Error(JSON.stringify(shown));
    $('test-system').click(); await sleep(900);
    const slot = !$('slot').options[2].text.includes('empty'),
      save = $('status').textContent.includes('Game save restored');
    if (!(same && slot && save && $('volume').value === '35' && said.startsWith('Backup imported')))
      throw new Error(JSON.stringify({ same, slot, save, volume: $('volume').value, said }));
    return true;`);
  await check('importing over existing data says what it replaces', `${helpers}
    let text = ''; window.confirm = t => { text = t; return false; };
    await give(zip(), 'b.zip');
    if (!(text.includes('replaces what is here now') && text.includes('closing')))
      throw new Error(text);
    return true;`);
  return results;
}

// A cartridge clock keeps time while its game is closed or paused, and after
// an older save state is loaded.
async function clockChecks(send) {
  const rom = Buffer.from(samples().find(s => s.name === 'gb-mbc3-clock').rom).toString('base64');
  const results = [];
  const check = async (label, body) => {
    try { results.push([label, await inPage(send, `
      const give = async (input, bytes, name, lastModified) => {
        const dt = new DataTransfer();
        dt.items.add(new File([bytes], name, { lastModified }));
        $(input).files = dt.files; $(input).dispatchEvent(new Event('change')); await sleep(900); };
      const play = () => give('file', Uint8Array.from(atob('${rom}'), c => c.charCodeAt(0)),
        'clock.gb');
      const record = async change => {
        const db = await new Promise(r => {
          const q = indexedDB.open('multi-emu');
          q.onsuccess = () => r(q.result);
        });
        const t = db.transaction('saves', 'readwrite'), s = t.objectStore('saves'); let out;
        const k = s.getAllKeys();
        k.onsuccess = () => {
          const key = k.result.find(x => x.startsWith('gb:'));
          const g = s.get(key);
          g.onsuccess = () => { out = g.result; if (change) { change(out); s.put(out, key); } };
        };
        await new Promise(r => { t.oncomplete = r; });
        db.close();
        return out;
      };
      const DAY = 86400, seconds = b => {
        const r = b.subarray(b.length - 48);
        return ((r[12] | (r[16] & 1) << 8) * 24 + r[8]) * 3600 + r[4] * 60 + r[0];
      };
      const stored = async () => {
        $('close-game').click();
        await sleep(700);
        return seconds((await record()).bytes);
      };
      const near = (got, want) => {
        if (Math.abs(got - want) > 15)
          throw new Error('clock at ' + got + ', expected about ' + want);
        return true;
      };
      const realNow = Date.now;
      ${body}`) === true]); } catch (err) { results.push([`${label}: ${err.message}`, false]); }
  };
  await inPage(send,
      `window.confirm = () => true; $('mute').checked || $('mute').click(); return true;`);
  await check('a clock catches up with the time its game was closed', `
    await play(); await sleep(1500); const first = await stored();
    await record(r => { r.updated -= 3 * DAY * 1000; });
    await play(); const said = $('status').textContent.includes('clock caught up');
    return near(await stored(), first + 3 * DAY) && said;`);
  await check('a clock catches up after a pause', `
    const first = seconds((await record()).bytes);
    await play(); $('pause').click(); await sleep(300);
    Date.now = () => realNow() + 2 * DAY * 1000; $('pause').click(); await sleep(400);
    Date.now = realNow; return near(await stored(), first + 2 * DAY);`);
  await check('a save state brings its clock up to now, and so does undoing the load', `
    await record(r => { r.updated = Date.now(); });
    const first = seconds((await record()).bytes);
    await play(); $('state-save').click(); await sleep(400);
    Date.now = () => realNow() + 5 * DAY * 1000;
    await sleep(300);
    $('state-load').click();
    await sleep(400);
    $('state-undo').click(); await sleep(300);
    Date.now = realNow; return near(await stored(), first + 5 * DAY);`);
  await check('an exported save says when it was made, and goes on from there', `
    let blob; const make = URL.createObjectURL, click = HTMLAnchorElement.prototype.click;
    await record(r => { r.updated = Date.now(); }); await play();
    URL.createObjectURL = b => { blob = b; return make.call(URL, b); };
    HTMLAnchorElement.prototype.click = () => {};
    $('save-export').click(); URL.createObjectURL = make; HTMLAnchorElement.prototype.click = click;
    const file = new Uint8Array(await blob.arrayBuffer()), v = new DataView(file.buffer),
      at = file.length - 8, first = seconds(file);
    if (Math.abs(v.getUint32(at, true) - Date.now() / 1000) > 5)
      throw new Error('time in the file: ' + v.getUint32(at, true));
    v.setUint32(at, v.getUint32(at, true) - 7 * DAY, true);
    await give('save-import', file, 'a.sav', Date.now());
    const byItself = near(await stored(), first + 7 * DAY);
    v.setUint32(at, 0, true);
    await play();
    await give('save-import', file, 'a.sav', Date.now() - 4 * DAY * 1000);
    return byItself && near(await stored(), first + 4 * DAY);`);
  return results;
}

// Cartridge extras: the panel shows what the cartridge has; the controller's
// right stick tilts it and its motor shakes the controller. The controller
// is a pretend one.
async function extrasChecks(send) {
  // A Game Boy cartridge with this type in its header, as a page can read it.
  const kind = type => {
    const r = samples().find(s => s.name === 'gb-mbc3-clock').rom.slice();
    r[0x147] = type;
    r[0x14D] = r.subarray(0x134, 0x14D).reduce((x, b) => (x - b - 1) & 255, 0);
    return Buffer.from(r).toString('base64');
  };
  const results = [];
  const check = async (label, type, body) => {
    try { results.push([label, await inPage(send, `
      const dt = new DataTransfer();
      dt.items.add(new File([Uint8Array.from(atob('${kind(type)}'), c => c.charCodeAt(0))],
        'extras.gb'));
      $('file').files = dt.files; $('file').dispatchEvent(new Event('change')); await sleep(900);
      // The first game can take longer to open on a busy computer.
      for (let i = 0; i < 50 && !$('game-title').textContent.includes('extras.gb'); i++)
        await sleep(100);
      const shown = ['tilt', 'rumble', 'light',
        'camera'].filter(n => !$('extras').hidden && !$('extras-' + n).hidden).join();
      ${body}`) === true]); } catch (err) { results.push([`${label}: ${err.message}`, false]); }
  };
  await inPage(send,
      `window.confirm = () => true; $('mute').checked || $('mute').click(); return true;`);
  await check('a plain cartridge shows only the link cable', 0x10, `
    const title = $('extras').querySelector('summary').textContent;
    if (shown || $('extras-link').hidden || title !== 'Link cable and printer')
      throw new Error([shown, title, $('status').textContent].join(' / '));
    return true;`);
  await check('a tilt cartridge shows its controls', 0x22, `return shown === 'tilt';`);
  await check('a rumble cartridge shows its switch', 0x1C, `return shown === 'rumble';`);
  await check('a camera sees a picture, and lets go of it', 0xFC, `
    const c = document.createElement('canvas');
    c.width = 40;
    c.height = 30;
    c.getContext('2d').fillRect(0, 0, 20, 30);
    const f = new DataTransfer();
    f.items.add(new File([await new Promise(r => c.toBlob(r))], 'p.png', { type: 'image/png' }));
    $('camera-file').files = f.files;
    $('camera-file').dispatchEvent(new Event('change'));
    await sleep(400);
    const saw = $('camera-note').textContent.includes('your picture') && !$('camera-stop').hidden;
    $('camera-stop').click();
    return shown === 'camera' && saw && $('camera-stop').hidden;`);
  return results;
}

// The big menu and the TV view, worked with a pretend controller and a library
// of three made-up games.
async function menuChecks(send) {
  const results = [], rom = Buffer.from(samples().find(s => s.name === 'gb-mbc3-clock').rom)
    .toString('base64');
  const tools = `
    const BUTTON = { A: 1, B: 0, Y: 2, L: 4, R: 5, L3: 10, R3: 11, UP: 12, DOWN: 13, LEFT: 14,
      RIGHT: 15 };
    const hold = names => {
      const on = names.map(n => BUTTON[n]);
      const pad = { id: 'made up', index: 0, mapping: 'standard', connected: true,
        axes: [0, 0, 0, 0],
        buttons: Array.from({ length: 17 }, (_, i) => ({ pressed: on.includes(i), value: 0 })) };
      navigator.getGamepads = () => [pad];
    };
    const press = async (...names) => { hold(names); await sleep(70); hold([]); await sleep(70); };
    const box = $('big-menu'), at = () => document.activeElement.textContent;
    const choose = async label => {
      for (let i = 0; i < 20 && !at().startsWith(label); i++) await press('DOWN');
      return at();
    };`;
  const check = async (label, body) => {
    try { results.push([label, await inPage(send, tools + body) === true]); }
    catch (err) { results.push([`${label}: ${err.message}`, false]); }
  };
  await check('the TV view lists the library in tabs, and a controller starts a game', `
    $('mute').checked || $('mute').click();
    const dt = new DataTransfer(), bytes = Uint8Array.from(atob('${rom}'), c => c.charCodeAt(0));
    for (const n of ['Alpha (USA).gb', 'Beta (Europe).gb', 'Zeta (USA).gb']) {
      const copy = bytes.slice(); copy[0x7FF0] = n.charCodeAt(0);
      copy.set([0xCE, 0xED, 0x66], 0x104);        // how the library knows a Game Boy game
      dt.items.add(new File([copy], n));
    }
    const files = [...dt.files];
    files.forEach(f => Object.defineProperty(f, 'webkitRelativePath',
      { value: 'Games/' + f.name }));
    Object.defineProperty($('lib-add-input'), 'files', { value: files, configurable: true });
    $('lib-add-input').dispatchEvent(new Event('change')); await sleep(700);
    $('tv-view').click(); await sleep(200);
    const got = [box.className === 'games', getComputedStyle(document.querySelector('header'))
      .display === 'none', $('panel').hidden, at() === 'Alpha(USA)'];
    await press('RIGHT'); got.push(at() === 'Beta(Europe)');
    await press('Y'); await press('RIGHT'); await press('A'); got.push(at() === 'Zeta(USA)');
    await press('LEFT'); await press('A'); await sleep(900);
    got.push(box.hidden, $('now-playing').textContent === 'Beta', $('pause').textContent ===
      'Pause');
    if (!got.every(Boolean)) throw new Error(got.join() + ' ' + at());
    return true;`);
  await check('both sticks pressed open the menu, which pauses, changes the slot and saves', `
    await press('L3', 'R3');
    const got = [box.className === 'menu', $('pause').textContent === 'Resume',
      at() === 'Continue'];
    await choose('Slot'); await press('RIGHT');
    got.push(at().startsWith('Slot2'), $('slot').value === '2');
    await press('UP'); await press('UP'); got.push(at() === 'Save state');
    await press('A'); await sleep(500);
    got.push(box.hidden, $('pause').textContent === 'Pause',
      !$('slot').selectedOptions[0].text.includes('empty'));
    if (!got.every(Boolean)) throw new Error(got.join() + ' ' + at());
    return true;`);
  await check('brightness goes up and down in the menu, as far as it can and no farther', `
    const stored = () => JSON.parse(localStorage.getItem('multi-emu-settings')).brightness;
    await press('L3', 'R3'); await choose('Brightness');
    const got = [at().startsWith('Brightness100%')];
    await press('RIGHT'); got.push(at().startsWith('Brightness110%'), stored() === 110,
      $('brightness').value === '110', $('brightness-value').textContent === '110%');
    for (let i = 0; i < 7; i++) await press('LEFT');
    got.push(at().startsWith('Brightness50%'), stored() === 50);
    for (let i = 0; i < 5; i++) await press('RIGHT');
    got.push(stored() === 100);
    await press('B');
    if (!got.every(Boolean)) throw new Error(got.join() + ' ' + at());
    return true;`);
  await check('keys work the menu too, and a game played is under Recent with its picture', `
    key(window, 'F2'); key(window, 'F2', 'keyup'); await sleep(200);
    const got = [box.className === 'menu'];
    key(window, 'F8'); got.push(!box.hidden && !$('toast').textContent.startsWith('Loaded'));
    key(window, 'F8', 'keyup');
    key(window, 'ArrowDown'); got.push(at() === 'Save state');
    await choose('Choose'); await press('A'); await sleep(100);
    [...box.querySelectorAll('.menu-tabs button')][0].click();
    got.push(at() === 'Beta(Europe)', box.querySelector('img').src.startsWith('data:image/png'));
    await press('B'); await press('B');
    got.push(box.hidden, $('now-playing').textContent === 'Beta',
      $('pause').textContent === 'Pause');
    if (!got.every(Boolean)) throw new Error(got.join() + ' ' + at());
    return true;`);
  await check('leaving the TV view brings the bar and the panel back', `
    await press('L3', 'R3'); await choose('Leave'); await press('A'); await sleep(200);
    return box.hidden && !$('panel').hidden && !document.body.classList.contains('tv') &&
      $('pause').textContent === 'Pause';`);
  return results;
}

// What is kept about each game: where it was left, its time played, whether it
// is a favorite, and deleting any of it.
async function keptChecks(send) {
  const results = [], rom = Buffer.from(samples().find(s => s.name === 'gb-mbc3-clock').rom)
    .toString('base64');
  const tools = `
    const want = (what, ok) => { if (!ok) throw new Error(what); };
    const press = async label => {
      const b = [...$('ask-buttons').children].find(b => b.textContent.startsWith(label));
      want('no question with ' + label, b); b.click(); await sleep(500);
    };
    const records = async store => {
      const db = await new Promise(r => {
        const q = indexedDB.open('multi-emu'); q.onsuccess = () => r(q.result);
      });
      const s = db.transaction(store).objectStore(store);
      const get = m => new Promise(r => { const q = s[m](); q.onsuccess = () => r(q.result); });
      const keys = await get('getAllKeys'), all = await get('getAll');
      db.close();
      return Object.fromEntries(keys.map((k, i) => [k, all[i]]));
    };
    // Runs the Test system for more than the ten seconds that count.
    const playOn = async () => {
      const slider = $('fast-speed');
      slider.value = 10; slider.dispatchEvent(new Event('input'));
      $('fast').click(); await sleep(2500); $('fast').click();
    };
    const close = async () => { $('close-game').click(); await sleep(700); };
    const open = async () => { $('test-system').click(); await sleep(700); };
    const part = (game, label) => {
      const li = [...$('stored-list').children].find(l => l.textContent.includes(game));
      return li && [...li.querySelectorAll('ul li')].find(l => l.textContent.includes(label));
    };
    const showStored = async () => {
      $('stored').open = false; await sleep(50); $('stored').open = true; await sleep(300);
    };`;
  const check = async (label, body) => {
    try { results.push([label, await inPage(send, tools + body) === true]); }
    catch (err) { results.push([`${label}: ${err.message}`, false]); }
  };
  await check('a quick look keeps no place, and playing on does, with the time played', `
    $('mute').checked || $('mute').click();
    await open(); await close();
    want('nothing yet', !Object.keys(await records('states')).length);
    await open(); await playOn(); await close();
    const [[at, place]] = Object.entries(await records('states'));
    want('a place ' + at, at.endsWith(':slot0') && place.thumb && place.save);
    want('time', Object.values(await records('games'))[0].seconds > 2);
    return true;`);
  await check('it is in the list of slots, and can be loaded but not saved over', `
    await open();
    const options = [...$('slot').options];
    want('listed', options.at(-1).text.startsWith('Last played — ') && options.length === 5 &&
      $('slot').value === '1');
    set('slot', '0'); await sleep(200);
    $('state-save').click(); await sleep(200);
    want('kept ' + $('status').textContent,
      $('status').textContent.startsWith('Nothing was saved'));
    $('state-load').click(); await sleep(300);
    want('loaded', $('status').textContent === 'Loaded where you left off.');
    await close();
    return true;`);
  await check('games open there only with the setting on, and not once a save is imported', `
    await open(); want('off', !$('status').textContent.includes('left off')); await close();
    set('resume', true);
    await open(); want('on', $('status').textContent.includes('Back where you left off') &&
      !$('state-undo').disabled);
    const dt = new DataTransfer(); dt.items.add(new File([new Uint8Array(64).fill(7)], 'x.sav'));
    $('save-import').files = dt.files; $('save-import').dispatchEvent(new Event('change'));
    await sleep(600);
    // As if the browser had been ended now, with the older place still there.
    const db = await new Promise(r => {
      const q = indexedDB.open('multi-emu'); q.onsuccess = () => r(q.result);
    });
    const states = await records('states'), at = Object.keys(states)[0];
    await close();
    const t = db.transaction('states', 'readwrite'); t.objectStore('states').put(states[at], at);
    await new Promise(r => { t.oncomplete = r; }); db.close();
    await open();
    want('newer save ' + $('status').textContent, $('status').textContent.includes('is newer'));
    return true;`);
  await check('the saved games list deletes one part at a time, not the running game\'s save', `
    $('state-save').click(); await sleep(500);
    $('panel-tabs').querySelector('[data-show=system]').click();
    await showStored();
    want('busy', part('Test system', 'Game save').querySelector('button').disabled);
    part('Test system', 'Slot 1').querySelector('button').click(); await sleep(100);
    await press('Cancel');
    want('still there', Object.keys(await records('states')).some(k => k.endsWith('slot1')));
    part('Test system', 'Slot 1').querySelector('button').click(); await sleep(100);
    await press('Delete');
    want('gone', !Object.keys(await records('states')).some(k => k.endsWith('slot1')) &&
      !part('Test system', 'Slot 1') && part('Test system', 'Game save'));
    await close(); await showStored();
    part('Test system', 'Game save').querySelector('button').click(); await sleep(100);
    want('says so', $('ask').textContent.includes('Last played goes with it'));
    await press('Delete');
    want('both gone', !Object.keys(await records('saves')).length &&
      !Object.keys(await records('states')).length);
    return true;`);
  await check('a state can be deleted from its slot, and every time played cleared', `
    await open(); $('state-save').click(); await sleep(500);
    want('ready', !$('state-delete').disabled);
    $('state-delete').click(); await sleep(100); await press('Delete');
    want('empty', $('slot').options[0].text.includes('empty') && $('state-delete').disabled);
    await close();
    const games = await records('games');
    for (const r of Object.values(games)) r.seconds = 4000;
    const db = await new Promise(r => {
      const q = indexedDB.open('multi-emu'); q.onsuccess = () => r(q.result);
    });
    const t = db.transaction('games', 'readwrite');
    for (const [k, r] of Object.entries(games)) t.objectStore('games').put(r, k);
    await new Promise(r => { t.oncomplete = r; }); db.close();
    await showStored();
    want('shown', part('Test system', 'Time played').textContent.includes('1 h 6 min'));
    $('stored-time').click(); await sleep(100); await press('Clear');
    want('cleared', Object.values(await records('games')).every(r => !r.seconds) &&
      !part('Test system', 'Time played'));
    return true;`);
  await check('ticking several games deletes all of theirs', `
    const db = await new Promise(r => {
      const q = indexedDB.open('multi-emu'); q.onsuccess = () => r(q.result);
    });
    const t = db.transaction(['saves', 'cheats'], 'readwrite');
    for (const n of [1, 2, 3]) {
      t.objectStore('saves').put({ bytes: new Uint8Array(8), updated: 1,
        name: 'Made ' + n + '.gb' }, 'gb:' + String(n).repeat(64));
      t.objectStore('cheats').put([{ name: 'x', code: '010238CD', type: 'auto', on: true }],
        'gb:' + String(n).repeat(64));
    }
    await new Promise(r => { t.oncomplete = r; }); db.close();
    await showStored();
    const tick = name => [...$('stored-list').children].find(l => l.textContent.includes(name))
      .querySelector('input').click();
    tick('Made 1'); tick('Made 3');
    want('counted ' + $('stored-delete').textContent,
      $('stored-delete').textContent.includes('2 games'));
    $('stored-delete').click(); await sleep(200); await press('Delete');
    want('the other stays', Object.keys(await records('saves')).join() === 'gb:' + '2'.repeat(64) &&
      Object.keys(await records('cheats')).length === 1);
    return true;`);
  await check('a game keeps settings of its own, and other games keep the shared ones', `
    await open();
    const own = id => $('own-list').querySelector('[data-own=' + id + ']');
    const stored = () => JSON.parse(localStorage.getItem('multi-emu-settings'));
    want('offered', own('picture') && own('controls') && !own('console'));
    own('picture').click(); own('speed').click(); await sleep(50);
    want('noted ' + $('own-note').textContent, $('own-note').textContent
      .startsWith('Only for this game: picture and overclock'));
    set('filter', 'crt'); set('overclock', '150'); set('audio-filter', 'warm');
    want('apart', stored().filter === 'sharp' && stored().overclock === 100 &&
      stored().audioFilter === 'warm');
    await close();
    want('shared again', $('filter').value === 'sharp' && $('overclock').value === '100' &&
      $('audio-filter').value === 'warm' && !$('own-note').textContent);
    set('filter', 'smooth');
    await open();
    want('back', $('filter').value === 'crt' && $('overclock').value === '150' &&
      shows('filter') && $('own-note').textContent && stored().filter === 'smooth');
    own('picture').click(); await sleep(100); await press('Cancel');
    want('still its own', own('picture').checked && $('filter').value === 'crt');
    own('picture').click(); await sleep(100); await press('Use');
    want('given up', !own('picture').checked && $('filter').value === 'smooth' &&
      own('speed').checked && $('overclock').value === '150');
    await close(); await showStored();
    part('Test system', 'own settings').querySelector('button').click(); await sleep(100);
    await press('Delete'); await open();
    want('forgotten', !own('speed').checked && $('overclock').value === '100');
    await close();
    return true;`);
  await check('autofire is chosen for each button, and can be a game\'s own', `
    await open(); await sleep(100);
    const box = name => $('autofire-list').querySelector('[data-button=' + name + ']');
    want('offered', box('A') && box('B') && !box('START') && !box('UP'));
    box('A').click(); await sleep(50);
    want('kept', JSON.stringify(JSON.parse(localStorage.getItem('multi-emu-settings')).autofire) ===
      '{"test":{"buttons":["A"],"frames":3}}');
    $('own-list').querySelector('[data-own=controls]').click(); await sleep(50);
    box('B').click(); await sleep(50);
    want('its own', JSON.parse(localStorage.getItem('multi-emu-settings')).autofire.test
      .buttons.join() === 'A');
    await close();
    want('shared again', box('A').checked && !box('B').checked);
    await open(); want('back', box('B').checked);
    $('own-list').querySelector('[data-own=controls]').click(); await sleep(100);
    await press('Use'); box('A').click(); await close();
    return true;`);
  await check('a Game Boy game can have a console of its own', `
    const give = async name => {
      const dt = new DataTransfer(), bytes = Uint8Array.from(atob('${rom}'), c => c.charCodeAt(0));
      bytes[0x7FF0] = name.charCodeAt(0);
      dt.items.add(new File([bytes], name));
      $('file').files = dt.files; $('file').dispatchEvent(new Event('change')); await sleep(900);
    };
    await give('one.gb');
    $('own-list').querySelector('[data-own=console]').click(); await sleep(50);
    set('gb-model', '4');                      // shown on a television
    await give('two.gb');
    want('the other', $('gb-model').value === '0' && !shows('filter'));
    await give('one.gb');
    want('its own', $('gb-model').value === '4' && shows('filter'));
    await close();
    want('shared', $('gb-model').value === '0');
    return true;`);
  await check('favorites are starred in the library, listed apart, and cleared', `
    const dt = new DataTransfer(), bytes = Uint8Array.from(atob('${rom}'), c => c.charCodeAt(0));
    bytes.set([0xCE, 0xED, 0x66], 0x104);
    const files = ['Alpha.gb', 'Beta.gb', 'Gamma.gb'].map(n => new File([bytes], n));
    files.forEach(f => Object.defineProperty(f, 'webkitRelativePath',
      { value: 'Games/' + f.name }));
    Object.defineProperty($('lib-add-input'), 'files', { value: files, configurable: true });
    $('lib-add-input').dispatchEvent(new Event('change')); await sleep(600);
    if ($('library').hidden) $('library-toggle').click();
    const star = n => $('lib-list').querySelectorAll('.star')[n];
    star(1).click(); star(2).click(); await sleep(50);
    const tab = () => [...$('lib-kinds').children].find(b => b.textContent.startsWith('Favorites'));
    want('counted', tab().textContent === 'Favorites (2)');
    tab().click();
    const names = () => [...$('lib-list').querySelectorAll('.t')].map(e => e.textContent).join();
    want('listed ' + names(), names() === 'Beta,Gamma');
    star(0).click(); want('taken out', names() === 'Gamma');
    await showStored();
    $('stored-stars').click(); await sleep(100); await press('Clear');
    want('none', !tab() && names() === 'Alpha,Beta,Gamma' &&
      !JSON.parse(localStorage.getItem('multi-emu-settings')).favorites.length);
    return true;`);
  await check('box art is shown for the games that have it, and can be hidden', `
    const bytes = Uint8Array.from(atob('${rom}'), c => c.charCodeAt(0));
    bytes.set([0xCE, 0xED, 0x66], 0x104);
    const c = document.createElement('canvas'); c.width = 60; c.height = 90;
    c.getContext('2d').fillRect(0, 0, 60, 90);
    const png = await new Promise(r => c.toBlob(r));
    const files = [['Alpha.gb', bytes], ['Beta.gb', bytes], ['Gamma.gb', bytes],
      ['boxart/Alpha.png', png], ['boxart/Beta.png', 'not a picture'],
      ['boxart/Gamma 2.png', png]].map(([path, data]) => {
      const f = new File([data], path.split('/').pop());
      return Object.defineProperty(f, 'webkitRelativePath', { value: 'Games/' + path });
    });
    Object.defineProperty($('lib-add-input'), 'files', { value: files, configurable: true });
    $('lib-add-input').dispatchEvent(new Event('change')); await sleep(800);
    if ($('library').hidden) $('library-toggle').click();
    await sleep(400);
    const covers = () => [...$('lib-list').children].map(li => li.querySelector('.cover img')
      ? li.querySelector('img').naturalWidth : li.querySelector('.cover .card').textContent);
    want('shown ' + covers(), covers().join() === '60,Beta,Gamma');
    const change = () => $('lib-list').children[0].querySelector('[aria-label^="Box art"]');
    change().click(); await press('Hide'); want('hidden', covers()[0] === 'Alpha');
    change().click(); await press('Show'); want('back', covers()[0] === 60);
    $('tv-view').click(); await sleep(400);
    const seen = [...document.querySelectorAll('#big-menu .menu-picture')].map(e =>
      e.querySelector('img')?.naturalWidth ?? '');
    want('in the TV view ' + seen, seen.join() === '60,0,');
    document.dispatchEvent(new KeyboardEvent('keydown', { code: 'Escape', bubbles: true }));
    await sleep(100);
    [...document.querySelectorAll('#big-menu .menu-item')].find(b =>
      /TV view/.test(b.textContent))?.click(); await sleep(300);
    if ($('library').hidden) $('library-toggle').click();
    $('lib-view').click(); await sleep(100);
    want('a list', !$('lib-list').querySelector('.cover') &&
      $('lib-list').children.length === 3 && $('lib-view').textContent === 'Covers');
    return true;`);
  return results;
}

// A save file beside a library game, with exactly its name, is taken the
// first time the game is played. Once with a folder from the disk, which
// Chrome gives a handle for, and once with the files of a picked folder.
async function saveFileChecks(send) {
  const rom = samples().find(s => s.name === 'gb-mbc3-clock').rom, results = [];
  const game = n => rom.map((v, i) => i === 0x7FF0 ? n : [0xCE, 0xED, 0x66][i - 0x104] ?? v);
  const save = n => new Uint8Array(200).fill(n);
  const files = { 'One.gb': game(1), 'One.sav': save(0x51), 'Two.gb': game(2),
    'Two (USA).sav': save(0x52), 'Three.gb': game(3), 'Three.sav': new Uint8Array(1 << 20) };
  const dir = mkdtempSync(join(tmpdir(), 'cartcade-saves-')), folder = join(dir, 'With saves');
  mkdirSync(join(folder, 'gb'), { recursive: true });
  for (const [name, bytes] of Object.entries(files)) writeFileSync(join(folder, 'gb', name), bytes);
  const tools = `
    const want = (what, ok) => { if (!ok) throw new Error(what); };
    const play = async title => {
      if ($('library').hidden) $('library-toggle').click();
      await sleep(200);
      const li = [...$('lib-list').children].find(l =>
        l.querySelector('.t')?.textContent === title);
      want('no ' + title, li);
      li.querySelector('.t').closest('button').click(); await sleep(1200);
      return $('status').textContent;
    };
    // The first bytes of every stored save.
    const stored = async () => {
      const db = await new Promise(r => {
        const q = indexedDB.open('multi-emu'); q.onsuccess = () => r(q.result);
      });
      const q = db.transaction('saves').objectStore('saves').getAll();
      const all = await new Promise(r => { q.onsuccess = () => r(q.result); });
      db.close();
      return all.map(s => s.name + ':' + s.bytes[150]).sort().join();
    };
    const close = async () => { $('close-game').click(); await sleep(700); };`;
  const check = async (label, body) => {
    try { results.push([label, await inPage(send, tools + body) === true]); }
    catch (err) { results.push([`${label}: ${err.message}`, false]); }
  };
  try {
    await dropOn(send, 'stage', [folder]);
    await check('a save file beside a game is imported the first time, and only then', `
      $('mute').checked || $('mute').click();
      want('listed', $('lib-list').children.length === 3);
      const said = await play('One');
      want('said ' + said, said.includes('Save imported from One.sav'));
      want('stored ' + await stored(), await stored() === 'One.gb:81');
      // Now the stored save counts, whatever the file holds.
      await close();
      const again = await play('One');
      want('again ' + again, again.includes('restored') && !again.includes('imported'));
      await close();
      return true;`);
    await check('one with another name is left alone, and one that is too long says so', `
      const two = await play('Two');
      want('two ' + two, !/sav/i.test(two)); await close();
      const three = await play('Three');
      want('three ' + three, three.includes('Three.sav wasn\\'t used') && $('close-game'));
      await close();
      want('stored ' + await stored(), !(await stored()).includes(':82'));
      return true;`);
    const picked = Object.entries({ 'Four.gb': game(4), 'Four.sav': save(0x54) })
      .map(([name, b]) => [name, Buffer.from(b).toString('base64')]);
    await check('a save file in a folder picked as files is imported too', `
      const files = ${JSON.stringify(picked)}.map(([name, data]) => {
        const f = new File([Uint8Array.from(atob(data), c => c.charCodeAt(0))], name);
        return Object.defineProperty(f, 'webkitRelativePath', { value: 'Picked/' + name });
      });
      Object.defineProperty($('lib-add-input'), 'files', { value: files, configurable: true });
      $('lib-add-input').dispatchEvent(new Event('change')); await sleep(600);
      const said = await play('Four');
      want('said ' + said, said.includes('Save imported from Four.sav'));
      want('stored ' + await stored(), (await stored()).includes('Four.gb:84'));
      await close();
      return true;`);
  } finally { rmSync(dir, { recursive: true, force: true }); }
  return results;
}

// Screenshots and clips: what is in the files, wherever they go. The question of
// where to save is answered here with a file of the browser's own.
async function captureChecks(send) {
  const results = [];
  const tools = `
    const want = (what, ok) => { if (!ok) throw new Error(what); };
    const said = () => $('status').textContent;
    if (!window.files) {
      window.files = [];
      const make = URL.createObjectURL.bind(URL);
      URL.createObjectURL = blob => { window.files.push(blob); return make(blob); };
      HTMLAnchorElement.prototype.click = function () { window.saved = this.download; };
    }
    // A clip's length, size and loudest sound, as a player finds them.
    const play = async blob => {
      const v = document.createElement('video');
      v.src = URL.createObjectURL(blob); window.files.pop();
      await new Promise((r, f) => { v.onloadeddata = r;
        v.onerror = () => f(new Error('unplayable: ' + v.error.message)); });
      v.currentTime = 0.5; await new Promise(r => { v.onseeked = r; });
      const c = document.createElement('canvas'); c.width = c.height = 32;
      const g = c.getContext('2d'); g.drawImage(v, 0, 0, 32, 32);
      const lit = g.getImageData(0, 0, 32, 32).data.some((p, i) => i % 4 < 3 && p > 60);
      const ctx = new OfflineAudioContext(2, 48000, 48000);
      const sound = await ctx.decodeAudioData(await blob.arrayBuffer());
      const loud = Math.max(...sound.getChannelData(0).map(Math.abs));
      return { w: v.videoWidth, h: v.videoHeight, seconds: sound.duration, lit, loud };
    };`;
  const check = async (label, body) => {
    try { results.push([label, await inPage(send, tools + body) === true]); }
    catch (err) { results.push([`${label}: ${err.message}`, false]); }
  };
  await check('a screenshot is a PNG of the picture alone', `
    $('mute').checked || $('mute').click();
    $('test-system').click(); await sleep(800);
    key(window, 'F6'); key(window, 'F6', 'keyup'); await sleep(500);
    want('named ' + window.saved, /^Test system .*\\.png$/.test(window.saved));
    const image = await createImageBitmap(window.files.pop());
    const c = document.createElement('canvas'); c.width = image.width; c.height = image.height;
    const g = c.getContext('2d'); g.drawImage(image, 0, 0);
    const pixels = g.getImageData(0, 0, c.width, c.height).data;
    want('a picture', pixels.some((p, i) => i % 4 < 3 && p > 60));
    want('not the whole stage', image.width < $('screen').width ||
      image.height < $('screen').height);
    return true;`);
  await check('a clip is downloaded when it ends, plays, and pauses with the game', `
    set('clip-disk', false);
    key(window, 'KeyX');                       // the Test system's tone
    $('clip').click(); await sleep(1600);
    want('badge', !$('clip-badge').hidden && $('clip').textContent === 'Stop the clip');
    $('pause').click(); await sleep(1500); $('pause').click(); await sleep(1000);
    $('clip').click(); await sleep(1000); key(window, 'KeyX', 'keyup');
    want('said ' + said(), said().startsWith('Clip saved as Test system'));
    const p = await play(window.files.pop());
    want('clip ' + JSON.stringify(p), p.w >= 320 && p.lit && p.seconds > 1.8 && p.seconds < 3.6);
    want('heard though muted ' + p.loud, p.loud > 0.01);
    want('badge gone', $('clip-badge').hidden);
    return true;`);
  await check('a clip goes straight to the file chosen, and closing the game ends it', `
    const dir = await navigator.storage.getDirectory();
    const handle = await dir.getFileHandle('clip', { create: true });
    let asked;
    window.showSaveFilePicker = async o => { asked = o.suggestedName; return handle; };
    set('clip-disk', true);
    $('clip').click(); await sleep(2300);
    want('asked ' + asked, asked?.startsWith('Test system'));
    want('running on', $('paused-badge').hidden && !$('clip-badge').hidden);
    window.files.length = 0;
    $('close-game').click(); await sleep(1200);
    want('nothing downloaded', !window.files.length && $('clip-badge').hidden);
    const p = await play(await handle.getFile());
    want('clip ' + JSON.stringify(p), p.lit && p.seconds > 1.2 && p.seconds < 3.5);
    return true;`);
  await check('choosing no file starts no clip, and a controller gets a download', `
    $('test-system').click(); await sleep(700);
    window.showSaveFilePicker = async () => { throw new DOMException('no', 'AbortError'); };
    $('clip').click(); await sleep(300);
    want('none', $('clip-badge').hidden && said() === 'No clip was started.' &&
      $('paused-badge').hidden);
    window.showSaveFilePicker = async () => { throw new DOMException('no', 'SecurityError'); };
    $('clip').click(); await sleep(1300); $('clip').click(); await sleep(800);
    want('downloaded ' + said(), window.files.length === 1 && window.files.pop().size > 1000);
    return true;`);
  await check('a full disk ends the clip and says so', `
    window.showSaveFilePicker = async () => ({ createWritable: async () => ({
      write: async () => { throw new Error('disk full'); }, close: async () => {},
      abort: async () => {} }) });
    $('clip').click(); await sleep(2500);
    want('said ' + said(), said().includes('stopped early: disk full') && $('clip-badge').hidden);
    $('close-game').click(); await sleep(300);
    return true;`);
  return results;
}

// The touch view on a made-up phone, with real touches from the browser and the
// built-in test system.
async function touchChecks(send) {
  const results = [];
  const tools = `
    // Waits for something to happen, however busy the computer is.
    const until = async test => { for (let i = 0; i < 100 && !test(); i++) await sleep(50); };
    const down = () => [...document.querySelectorAll('.tp-button.on')].map(e =>
      e.dataset.button).sort().join() + '|' + (document.querySelector('.tp-dpad').dataset.on ?? '');
    const middle = q => {
      const r = document.querySelector(q).getBoundingClientRect();
      return [r.left + r.width / 2, r.top + r.height / 2, r.width];
    };`;
  const page = body => inPage(send, tools + body);
  const check = async (label, run) => {
    try { results.push([label, await run() === true]); }
    catch (err) { results.push([`${label}: ${err.message}`, false]); }
  };
  const touch = (type, ...points) => send('Input.dispatchTouchEvent', { type,
    touchPoints: points.map(([x, y], id) => ({ x, y, id })) });
  const size = (width, height) => send('Emulation.setDeviceMetricsOverride',
    { width, height, deviceScaleFactor: 2, mobile: true });
  const tap = async q => {
    const [x, y] = await page(`return middle('${q}');`);
    await touch('touchStart', [x, y]);
    await touch('touchEnd');
    await new Promise(r => setTimeout(r, 250));
  };
  await size(390, 844);
  await send('Emulation.setTouchEmulationEnabled', { enabled: true, maxTouchPoints: 5 });
  try {
    await check('a touch brings the buttons of the running system', async () => {
      await page(`$('mute').checked || $('mute').click(); 
        const before = $('now-playing').textContent;
        $('test-system').click();
        await until(() => $('now-playing').textContent !== before);
        await sleep(600); return true;`);
      await touch('touchStart', [195, 200]);
      await touch('touchEnd');
      return page(`await until(() => document.querySelector('.tp-dpad'));
        await sleep(200);
        const names = [...document.querySelectorAll('.tp-button')].map(e => e.dataset.button);
        const box = q => document.querySelector(q).getBoundingClientRect();
        return names.sort().join() === 'A,B,L,R,SELECT,START,X,Y' && $('panel').hidden &&
          box('#stage').bottom <= box('.tp-side').top &&
          [...document.querySelectorAll('.tp-button, .tp-dpad')].every(e => {
            const r = e.getBoundingClientRect();
            return r.left >= 0 && r.right <= innerWidth && r.bottom <= innerHeight;
          }) && getComputedStyle(document.querySelector('header')).display === 'none';`);
    });
    await check('two thumbs steer diagonally and press two buttons, and sliding changes them',
      async () => {
        const [dx, dy, dw] = await page(`return middle('.tp-dpad');`);
        const [bx, by] = await page(`return middle('.tp-b');`);
        const [ax, ay] = await page(`return middle('.tp-a');`);
        const seen = [], look = async () =>
          seen.push(await page('await sleep(250); return down();'));
        const steer = [dx + dw * 0.3, dy + dw * 0.3];
        await touch('touchStart', steer, [bx, by]); await look();
        await touch('touchMove', steer, [(ax + bx) / 2, (ay + by) / 2]); await look();
        await touch('touchMove', [dx, dy - dw * 0.8], [ax, ay]); await look();
        await touch('touchEnd'); await look();
        if (seen.join(' ') !== 'B|RIGHT DOWN A,B|RIGHT DOWN A|UP |')
          throw new Error(seen.join(' '));
        return true;
      });
    await check('sideways the buttons lie over the sides of the picture', async () => {
      await size(844, 390);
      return page(`await until(() => $('stage').getBoundingClientRect().width === innerWidth &&
          innerWidth > innerHeight);
        await sleep(400);
        const s = $('stage').getBoundingClientRect();
        return s.width === innerWidth && s.height === innerHeight &&
          [...document.querySelectorAll('.tp-button, .tp-dpad')].every(e => {
            const r = e.getBoundingClientRect();
            return r.top >= 0 && r.bottom <= innerHeight && r.left >= 0 && r.right <= innerWidth;
          });`);
    });
    await check('the menu opens by touch, and all settings open from it and close again',
      async () => {
        await size(390, 844);
        await tap('#touch-menu');
        const open = await page(`const row = [...document.querySelectorAll('.menu-item')].find(e =>
          e.textContent === 'All settings'); row.id = 'wanted';
          row.scrollIntoView(); return !$('big-menu').hidden && $('pause').textContent ===
            'Resume';`);
        await tap('#wanted');
        const settings = await page(`return !$('panel').hidden && $('big-menu').hidden;`);
        await tap('#panel-close');
        return open && settings && page(`return $('panel').hidden && !$('touch').hidden;`);
      });
    await check('a key puts the buttons away, and the choice can keep them', () => page(`
      key(document.body, 'KeyX'); await sleep(100); key(document.body, 'KeyX', 'keyup');
      const got = [$('touch').hidden];
      set('touch-buttons', 'on'); got.push(!$('touch').hidden);
      set('touch-buttons', 'off'); got.push($('touch').hidden);
      if (!got.every(Boolean)) throw new Error(got.join());
      return true;`));
  } finally {
    await send('Emulation.setTouchEmulationEnabled', { enabled: false });
    await send('Emulation.clearDeviceMetricsOverride');
  }
  return results;
}

// A game opened without a click or key press, as with a dropped file and a
// controller: the browser allows no sound, so the player has to say so. This
// browser needs the usual rule about sound, which the main one is started
// without.
async function soundChecks(url) {
  const browser = await launch('--autoplay-policy=document-user-activation-required');
  try {
    await browser.send('Page.enable');
    await browser.send('Page.addScriptToEvaluateOnNewDocument',
      { source: `navigator.getGamepads = () => [];
      const connect = AudioNode.prototype.connect;
      AudioNode.prototype.connect = function (to, ...rest) {
        if (to instanceof AudioDestinationNode) {
          window.heard = this.context.createAnalyser();
          heard.fftSize = 32768;
          connect.call(this, heard);
        }
        return connect.call(this, to, ...rest);
      };` });
    await browser.send('Page.navigate', { url });
    await started(browser.send);
    const told = await inPage(browser.send, `$('test-system').click(); await sleep(2500);
      return !$('sound-badge').hidden && $('sound-badge').textContent.includes('Click');`);
    for (const type of ['mousePressed', 'mouseReleased'])
      await browser.send('Input.dispatchMouseEvent',
        { type, x: 5, y: 5, button: 'left', clickCount: 1 });
    const plays = await inPage(browser.send, `await sleep(2500);
      const a = new Float32Array(32768); heard.getFloatTimeDomainData(a);
      return $('sound-badge').hidden && heard.context.state === 'running' &&
        a.every(Number.isFinite);`);
    return [['a game opened without a click says how to turn on the sound', told === true],
      ['a click then turns it on', plays === true]];
  } finally { await browser.close(); }
}

// ---- run them all, on each build of the player ----

// Opens the player in a browser of its own, with nothing stored, runs a
// section's checks there and closes it.
async function inBrowser(url, section) {
  const browser = await launch();
  try {
    await browser.send('Page.enable');
    // The tests must not play sound (--mute-audio) or take a connected gamepad.
    await browser.send('Page.addScriptToEvaluateOnNewDocument', { source: NO_PADS });
    await browser.send('Page.navigate', { url });
    await started(browser.send);
    return await section(browser.send);
  } finally { await browser.close(); }
}

// The Famicom Disk System: no game without its BIOS, then the disk's sides,
// its save, and the settings it shares with the NES.
async function diskChecks(send) {
  const results = [], bios = Buffer.from(makeBios()).toString('base64'),
    disk = Buffer.from(makeDisk()).toString('base64');
  const check = async (label, body) => {
    try {
      results.push([label, await inPage(send, `
        const bytes = text => Uint8Array.from(atob(text), c => c.charCodeAt(0));
        const give = (id, data, name) => {
          const dt = new DataTransfer(); dt.items.add(new File([data], name));
          $(id).files = dt.files; $(id).dispatchEvent(new Event('change'));
        };
        const said = () => $('status').textContent, disk = bytes('${disk}');
        ${body}`) === true]);
    } catch (err) { results.push([`${label}: ${err.message.split('\n')[0]}`, false]); }
  };
  await check('a disk without its BIOS says what it needs', `
    $('mute').checked || $('mute').click();
    give('file', disk, 'made up.fds');
    const from = performance.now(), late = () => performance.now() - from;
    while (!said().includes('need a BIOS file') && late() < 8000) await sleep(50);
    if (!said().includes('need a BIOS file') || !$('extras').hidden)
      throw new Error('after ' + Math.round(late()) + ' ms: ' + said());
    return true;`);
  await check('the disk system takes its BIOS, and the NES asks for none', `
    give('bios-file-fds', bytes('${bios}'), 'made.bios'); await sleep(600);
    return !$('bios-file-nes') && said().includes('made.bios');`);
  await check('a disk plays, with its sides to choose from', `
    give('file', disk, 'made up.fds'); await sleep(900);
    const names = [...$('disk-side').options].map(o => o.text).join();
    if (!said().includes('loaded')) throw new Error(said());
    if (!$('game-title').textContent.startsWith('Famicom Disk System')) return false;
    return !$('extras').hidden && !$('extras-disk').hidden && names === 'No disk,Side A,Side B' &&
      $('disk-side').value === '0' && $('map-system').value === 'nes';`);
  await check('the disk can be turned over', `
    $('disk-side').value = '1'; $('disk-side').dispatchEvent(new Event('change'));
    await sleep(1600);
    return $('disk-side').value === '1' && said().includes('Side B');`);
  await check('a disk with changes is kept as its save', `
    const changed = disk.slice(16); changed[57] = 9;
    give('save-import', changed, 'made up.sav'); await sleep(900);
    if (!said().includes('Save imported')) throw new Error(said());
    give('file', disk, 'made up.fds'); await sleep(900);
    if (!said().includes('Game save restored')) throw new Error(said());
    return $('disk-side').value === '0';`);
  return results;
}

// The link cable: a second game beside the first, each with its own picture,
// buttons and save.
async function linkChecks(send) {
  const results = [], base64 = b => Buffer.from(b).toString('base64');
  const check = async (label, body) => {
    try {
      results.push([label, await inPage(send, `
        const bytes = text => Uint8Array.from(atob(text), c => c.charCodeAt(0));
        const one = bytes('${base64(linkedGame(0x35, 0x81, false, true))}'),
          two = bytes('${base64(linkedGame(0x94, 0x80, false, true))}');
        const give = async (id, data, name) => {
          const dt = new DataTransfer(); dt.items.add(new File([data], name));
          $(id).files = dt.files; $(id).dispatchEvent(new Event('change'));
          await sleep(1000);
        };
        const said = () => $('status').textContent, note = () => $('link-note').textContent;
        // Every save in the storage, by key, and its first byte.
        const kept = async () => {
          const db = await new Promise(r => {
            const q = indexedDB.open('multi-emu');
            q.onsuccess = () => r(q.result);
          });
          const s = db.transaction('saves').objectStore('saves'), out = {};
          const all = q => new Promise(r => { q.onsuccess = () => r(q.result); });
          const [keys, records] = await Promise.all([all(s.getAllKeys()), all(s.getAll())]);
          db.close();
          keys.forEach((k, i) => { out[k] = records[i].bytes[0]; });
          return out;
        };
        const want = (what, ok) => { if (!ok) throw new Error(what + ': ' + said()); };
        ${body}`) === true]);
    } catch (err) { results.push([`${label}: ${err.message.split('\n')[0]}`, false]); }
  };
  await check('a second game is linked, and what each sends reaches the other\'s save', `
    $('mute').checked || $('mute').click();
    await give('file', one, 'one.gb');
    want('offered', !$('extras').hidden && !$('extras-link').hidden && $('link-out').hidden);
    await give('link-file', two, 'two.gb');
    want('linked', said().includes('two.gb is linked') && note().includes('first game'));
    await sleep(3500);
    const saves = Object.values(await kept()).sort().join();
    want('saves ' + saves, saves === [0x35, 0x94].sort().join());
    return true;`);
  await check('a save imported for the second game restarts it alone, and is kept', `
    // Byte 5 is one the games leave alone; they write 0 and 1 as they trade.
    const all = async () => {
      const db = await new Promise(r => {
        const q = indexedDB.open('multi-emu'); q.onsuccess = () => r(q.result);
      });
      const q = db.transaction('saves').objectStore('saves').getAll();
      const records = await new Promise(r => { q.onsuccess = () => r(q.result); });
      db.close();
      return Object.fromEntries(records.map(r => [r.name, r.bytes]));
    };
    const before = await all(), save = before['two.gb'].slice();
    save[0] = save[1] = 0; save[5] = 0x77;
    await give('link-import', new Uint8Array(save.length + 1), 'long.sav');
    want('too long', said().includes('but this game uses') && (await all())['two.gb'][5] !== 0x77);
    await give('link-import', save, 'two.sav');
    want('imported', said().includes('Save imported for two.gb') && !$('link-out').hidden);
    await sleep(3500);
    const after = await all();
    want('kept', after['two.gb'][5] === 0x77 && after['one.gb'][5] === before['one.gb'][5]);
    want('still trading ' + after['two.gb'][0], after['two.gb'][0] === before['two.gb'][0] &&
      after['two.gb'][1] === 0x5A);
    return true;`);
  await check('F9 changes the game the player controls, and states wait', `
    key(window, 'F9'); key(window, 'F9', 'keyup');
    want('changed', said().includes('You control two') && note().includes('second game'));
    $('state-save').click(); await sleep(200);
    want('states', said().includes("don't work while the link cable is in"));
    return true;`);
  await check('unplugged, the first game goes on alone', `
    $('link-out').click(); await sleep(600);
    want('out', said().includes('cable is out') && $('link-out').hidden &&
      $('link-import').parentElement.hidden);
    $('state-save').click(); await sleep(400);
    want('states again', said().includes('Saved state'));
    return true;`);
  await check('a second copy of the same game has a save of its own', `
    const before = Object.keys(await kept()).length;
    await give('link-file', one, 'one.gb');
    want('a copy', note().includes('second copy'));
    await sleep(3500); $('close-game').click(); await sleep(600);
    const keys = Object.keys(await kept());
    want('its key ' + keys.length, keys.length === before + 1 &&
      keys.filter(k => k.endsWith(':2')).length === 1);
    return true;`);
  await check('a game for another console is refused, and the first stays', `
    await give('file', one, 'one.gb');
    const nes = new Uint8Array(16 + 16384 + 8192); nes.set([0x4E, 0x45, 0x53, 0x1A, 1, 1]);
    await give('link-file', nes, 'other.nes');
    return said().includes('two games for the same console') && $('link-out').hidden &&
      $('game-title').textContent.includes('one.gb');`);
  const pages = [...packet(1), ...packet(4, rows()), ...packet(4),
    ...packet(2, [1, 0x13, 0xE4, 64])];
  await check('the printer prints, its paper can be saved, and a linked game takes its place', `
    await give('file', bytes('${base64(sender(pages))}'), 'prints.gb');
    want('offered', !$('extras-printer').hidden && $('printer-keep').hidden);
    $('printer-plug').click(); $('power').click();
    want('plugged in', $('link-pick').hidden && $('printer-plug').textContent.startsWith('Unplug'));
    await sleep(2500);
    const paper = document.querySelector('.paper canvas');
    want('printed', said().startsWith('Printed') && paper?.width === 160 && paper.height === 48);
    $('state-save').click(); await sleep(400);
    want('states', said().includes('Saved state'));
    let saved = null;
    const real = URL.createObjectURL;
    URL.createObjectURL = blob => { saved = blob; return real.call(URL, blob); };
    document.querySelector('.paper button').click(); await sleep(600);
    URL.createObjectURL = real;
    const picture = saved && await createImageBitmap(saved);
    want('saved', saved?.type === 'image/png' && picture.width === 640 && picture.height === 192);
    await give('link-file', two, 'two.gb');
    want('replaced', said().includes('two.gb is linked') && $('extras-printer').hidden);
    $('link-out').click(); await sleep(400);
    want('back', !$('extras-printer').hidden && $('printer-plug').textContent.startsWith('Plug'));
    document.querySelectorAll('.paper button')[1].click();
    return !document.querySelector('.paper') && $('printer-keep').hidden;`);
  // A cartridge that is a feature of its own, by its header.
  const camera = Uint8Array.from(linkedGame(0x35, 0x81, false, true));
  camera.set([0xCE, 0xED, 0x66], 0x104);  // the mark the library looks for
  camera[0x147] = 0xFC;
  // Systems and features. The switches of the page, and its question.
  const switches = `
    const box = id => document.querySelector('[data-feature="' + id + '"] input');
    const turn = async id => { box(id).click(); await sleep(500); };
    const asked = () => ($('ask').open ? $('ask').textContent : '');
    const press = async label => {
      [...$('ask-buttons').children].find(b => b.textContent.startsWith(label)).click();
      await sleep(600);
    };
    const gone = el => !el.getClientRects().length;
    const stored = () => JSON.parse(localStorage.getItem('multi-emu-settings')).off.join();
    $('panel-tabs').querySelector('[data-show=system]').click();
    $('features').open = true;`;
  await check('turning off the link cable names what goes with it, and hides both', `${switches}
    await turn('link');
    want('asked ' + asked(), asked().includes('also turns off Game Boy Printer') &&
      $('ask-buttons').lastChild === document.activeElement);
    await press('Cancel');
    want('canceled', !asked() && box('link').checked && !$('extras-link').hidden);
    await turn('link'); await press('Turn off');
    want('off', !box('link').checked && !box('printer').checked && $('extras-link').hidden &&
      stored() === 'link');
    want('no shortcut', !$('hotkey-table').textContent.includes('linked'));
    await turn('printer');
    want('asked back ' + asked(), asked().includes('It needs Link cable'));
    await press('Turn on Link cable too');
    want('on', box('link').checked && box('printer').checked && !$('extras-link').hidden &&
      stored() === '');
    return true;`);
  await check('a game of something turned off closes, and opening it offers to turn it on', `
    ${switches}
    const camera = bytes('${base64(camera)}');
    await give('file', camera, 'camera.gb');
    await turn('camera');
    want('asked ' + asked(), asked().includes('camera.gb will be closed'));
    await press('Turn off');
    want('closed', !$('game-title').textContent && !box('camera').checked && box('gb').checked);
    await give('file', camera, 'camera.gb');
    want('offered ' + asked(), asked().includes('Game Boy Camera is turned off'));
    await press('Cancel');
    want('left', !$('game-title').textContent && !box('camera').checked);
    await give('file', camera, 'camera.gb'); await press('Turn on and open');
    want('opened', $('game-title').textContent.includes('camera.gb') && box('camera').checked);
    return true;`);
  await check('a system turned off is hidden with its data, which can be deleted then', `
    ${switches}
    await give('file', bytes('${base64(virtualBoy())}'), 'made up.vb');
    $('state-save').click(); await sleep(500);
    const states = async () => {
      const db = await new Promise(r => {
        const q = indexedDB.open('multi-emu'); q.onsuccess = () => r(q.result);
      });
      const keys = await new Promise(r => {
        const q = db.transaction('states').objectStore('states').getAllKeys();
        q.onsuccess = () => r(q.result);
      });
      db.close();
      return keys.filter(k => k.startsWith('vb:')).length;
    };
    const saves = Object.keys(await kept()).filter(k => !k.startsWith('vb:')).length;
    want('a state', await states() === 1);
    $('vb-view').value = '1'; $('vb-view').dispatchEvent(new Event('change'));
    want('shown', !gone($('vb-view').closest('details')));
    await turn('vb');
    want('counted ' + asked(), asked().includes('1 save state'));
    await press('Turn off');
    want('hidden', gone($('vb-view').closest('details')) && !$('game-title').textContent &&
      ![...$('map-system').options].some(o => o.value === 'vb') &&
      !$('supported').textContent.includes('Virtual Boy') &&
      !$('handheld-names').textContent.includes('Virtual Boy'));
    want('kept', await states() === 1 && stored() === 'vb');
    const remove = document.querySelector('[data-feature=vb] button');
    want('offered', remove?.title.includes('1 save state'));
    remove.click(); await sleep(400);
    want('asked ' + asked(), asked().includes("can't be undone"));
    await press('Cancel');
    want('still there', await states() === 1);
    document.querySelector('[data-feature=vb] button').click(); await sleep(400);
    await press('Export a copy');
    want('exported ' + asked(), asked().includes('Exported as cartcade-vb.zip') &&
      await states() === 1);
    await press('Delete for good');
    want('deleted', await states() === 0 && $('vb-view').value === '0' &&
      !document.querySelector('[data-feature=vb] button'));
    want('others kept',
      Object.keys(await kept()).filter(k => !k.startsWith('vb:')).length === saves);
    await turn('vb');
    want('back', box('vb').checked && !gone($('vb-view').closest('details')) && !stored() &&
      $('vb-view').value === '0');
    return true;`);
  const dir = mkdtempSync(join(tmpdir(), 'cartcade-games-')), folder = join(dir, 'Games');
  try {
    mkdirSync(folder);
    for (const [name, data] of [['Game Boy Camera (USA).gb', camera], ['Other.gb', camera],
      ['Depth.vb', virtualBoy()]]) writeFileSync(join(folder, name), data);
    await dropOn(send, 'stage', [folder]);
    await check('the library leaves out the games of what is turned off', `${switches}
      const listed = () => [...$('lib-list').querySelectorAll('.t')].map(t => t.textContent)
        .sort().join();
      want('all ' + listed(), listed() === 'Depth,Game Boy Camera,Other');
      await turn('vb'); await press('Turn off');
      await turn('camera'); await press('Turn off');
      want('fewer ' + listed(), listed() === 'Other' &&
        !$('lib-kinds').textContent.includes('Virtual Boy') &&
        $('lib-folders').textContent.includes('1 game'));
      await turn('gb'); await press('Turn off');
      want('none', !listed() && $('lib-note').textContent.includes('turned off'));
      await turn('camera'); await press('Turn on'); await turn('vb');
      want('back ' + listed(), listed() === 'Depth,Game Boy Camera,Other' && !stored());
      return true;`);
  } finally { rmSync(dir, { recursive: true, force: true }); }
  return results;
}

// The checks listed at the top, one after another in one page.
async function pageChecks(send) {
  const results = [];
  for (const [label, body] of checks) {
    try {
      results.push([label, await inPage(send, body) === true]);
    } catch (err) { results.push([`${label}: ${err.message.split('\n')[0]}`, false]); }
  }
  return results;
}

// The sections don't need each other, so they run side by side. A section that
// breaks off counts as one failure; the others still finish. linkChecks waits
// for the short diskChecks: with more browsers at once the waits in the checks
// are too short.
const SECTIONS = [pageChecks, dropChecks, reopenChecks, backupChecks, clockChecks, extrasChecks,
  menuChecks, touchChecks, diskChecks, keptChecks,
  captureChecks, saveFileChecks];
async function checkBuild(target) {
  const dir = target === 'dist' ? join(root, 'dist') : join(root, 'player');
  const page = target === 'dist' ? 'cartcade.html' : 'index.html';
  if (!existsSync(join(dir, page)))
    return { text: `SKIP ${target}: ${page} not built (run ./build.sh)`, failed: 0 };
  const server = await serve(dir), url = `http://127.0.0.1:${server.address().port}/${page}`;
  if (process.argv[3]) {
    const one = [...SECTIONS, linkChecks].find(s => s.name === process.argv[3]);
    const results = await inBrowser(url, one);
    server.close();
    return report(target, page, results);
  }
  const runs = [...SECTIONS.map(s => inBrowser(url, s)), soundChecks(url)];
  const link = () => inBrowser(url, linkChecks);
  runs.push(runs[SECTIONS.indexOf(diskChecks)].then(link, link));
  const done = await Promise.allSettled(runs);
  server.close();
  const results = done.flatMap((d, i) => d.status === 'fulfilled' ? d.value
    : [[`${[...SECTIONS, soundChecks, linkChecks][i].name} broke off: ` +
      `${d.reason?.stack ?? d.reason}`, false]]);
  return report(target, page, results);
}

// A build's results as text, and how many failed.
function report(target, page, results) {
  return { text: [`== ${target}/${page}`,
    ...results.map(([label, ok]) => `${ok ? 'pass' : 'FAIL'}  ${label}`)].join('\n'),
    failed: results.filter(([, ok]) => !ok).length };
}

let failed = 0;
for (const build of await Promise.all(targets.map(checkBuild))) {
  console.log(build.text);
  failed += build.failed;
}
console.log(failed ? `${failed} player check(s) failed` : 'All player checks passed');
process.exit(failed ? 1 : 0);
