// cheats.js — cheat codes and the value search.
//
// parseCodes() turns the text of a code (Game Genie, GameShark, Action
// Replay, CodeBreaker, or a plain ADDRESS:VALUE) into a program of steps;
// CheatEngine runs the programs of the cheats that are on, once before each
// frame, as the devices did once per V-Blank. MemorySearch narrows down
// where a game keeps a value. Both reach the game only through a small
// interface (Core in core.js), so tests can use them without a browser.
//
// A program is a list of steps:
//   { ops: [op...] }                    do these
//   { if: test, skip: n | 'block' | 'all' }
//                                       if the test fails, skip n steps, or
//                                       to the matching else/end, or stop
//   { else: true } / { end: true }      parts of a block
// Ops: { op: 'write'|'add'|'and'|'or', addr, size, value, count, step, inc }
//      { op: 'pointer', addr, offset, size, value }   *(addr) + offset
//      { op: 'rom', addr, size, value, compare }      while the cheat is on
// A test: { addr, size, cmp, value }, cmp one of = != < > s< s> & !&
//
// The GBA formats follow GBATEK (problemkaputt.de/gbatek.htm).

// Short ways to make text and steps.
const hex = (v, n) => (v >>> 0).toString(16).toUpperCase().padStart(n, '0');
const write = (addr, size, value, more) =>
  ({ op: 'write', addr: addr >>> 0, size, value: value >>> 0, ...more });
const rom = (addr, size, value, compare = -1) =>
  ({ op: 'rom', addr: addr >>> 0, size, value: value >>> 0, compare });

export const GBA_FORMATS = [
  ['auto', 'Detect automatically'],
  ['gs', 'GameShark / Action Replay v1–v2'],
  ['ar3', 'Action Replay v3 / GameShark SP'],
  ['cb', 'CodeBreaker'],
];

// ---- one code per word: NES, Game Boy, Super Nintendo ----

// ADDRESS:VALUE, or ADDRESS?COMPARE:VALUE for a ROM address whose byte
// must be COMPARE. Two hex digits of value per byte, up to four bytes.
// Whether an address is RAM or ROM is the core's to say ('auto').
function parseRaw(word) {
  const m = /^\$?([0-9A-F]{1,8})(?:\?([0-9A-F]{2}))?[:=]((?:[0-9A-F]{2}){1,4})$/.exec(word);
  if (!m || m[3].length === 6) return null;
  return { format: 'Address and value',
      op: { op: 'auto', addr: parseInt(m[1], 16), size: m[3].length / 2,
      value: parseInt(m[3], 16), compare: m[2] ? parseInt(m[2], 16) : -1 } };
}

// Game Genie letters stand for four bits each, spread over address, value and
// compare in an order of the device's own. So too for the other consoles below.
const NES_LETTERS = 'APZLGITYEOXUKSVN';
function parseNes(word) {
  if (/^[APZLGITYEOXUKSVN]+$/.test(word) && (word.length === 6 || word.length === 8)) {
    const n = [...word].map(c => NES_LETTERS.indexOf(c)), last = n[word.length - 1];
    const addr = 0x8000 | (n[3] & 7) << 12 | (n[5] & 7) << 8 | (n[4] & 8) << 8 |
                 (n[2] & 7) << 4 | (n[1] & 8) << 4 | (n[4] & 7) | (n[3] & 8);
    const value = (n[1] & 7) << 4 | (n[0] & 8) << 4 | (n[0] & 7) | (last & 8);
    const compare = word.length === 8 ? (n[7] & 7) << 4 | (n[6] & 8) << 4 | (n[6] & 7) |
      (n[5] & 8) : -1;
    return { format: 'Game Genie', op: rom(addr, 1, value, compare) };
  }
  const m = /^00([0-9A-F]{4})([0-9A-F]{2})$/.exec(word);
  return m && { format: 'Action Replay',
    op: { op: 'auto', addr: parseInt(m[1], 16), size: 1, value: parseInt(m[2], 16), compare: -1 } };
}

// Game Genie: value and address, then an optional compare that is turned and
// mixed with BA.
function parseGb(word) {
  let m = /^([0-9A-F]{3})-([0-9A-F]{3})(?:-([0-9A-F]{3}))?$/.exec(word) ||
      /^([0-9A-F]{3})([0-9A-F]{3})([0-9A-F]{3})$/.exec(word);
  if (m) {
    const d = [...(m[1] + m[2] + (m[3] ?? ''))].map(c => parseInt(c, 16));
    const addr = (d[5] ^ 15) << 12 | d[2] << 8 | d[3] << 4 | d[4];
    if (addr >= 0x8000)
      throw new Error(`${word} isn't a Game Genie code: its address is outside the game.`);
    let compare = -1;
    if (m[3]) {
      const c = d[6] << 4 | d[8];
      compare = ((c >> 2 | c << 6) & 0xFF) ^ 0xBA;
    }
    return { format: 'Game Genie', op: rom(addr, 1, d[0] << 4 | d[1], compare) };
  }
  // CodeBreaker: bank, address, value.
  m = /^([0-9A-F]{2})([0-9A-F]{4})-([0-9A-F]{2})$/.exec(word);
  if (m) return { format: 'CodeBreaker',
      op: write(gbBank(parseInt(m[1], 16), parseInt(m[2], 16)), 1, parseInt(m[3], 16)) };
  // GameShark: type, value, address low byte first. Types 9x choose work
  // RAM bank x; other types the cartridge RAM bank.
  m = /^([0-9A-F]{2})([0-9A-F]{2})([0-9A-F]{2})([0-9A-F]{2})$/.exec(word);
  if (!m) return null;
  const [type, value, lo, hi] = m.slice(1).map(x => parseInt(x, 16));
  const addr = hi << 8 | lo;
  if (addr < 0xA000) throw new Error(`${word} isn't a GameShark code: its address isn't in RAM.`);
  return { format: 'GameShark', op: write(gbBank(type, addr), 1, value) };
}
// Puts the bank a code names above its address, where the core looks for it.
function gbBank(type, addr) {
  if (addr >= 0xD000 && addr < 0xE000 && (type & 0xF0) === 0x90) return (type & 7) << 16 | addr;
  if (addr >= 0xA000 && addr < 0xC000) return (type & 0x0F) << 16 | addr;
  return addr;
}

// The Super Nintendo's Game Genie digits, by value.
const SNES_DIGITS = 'DF4709156BC8A23E';
function parseSnes(word) {
  let m = /^([0-9A-F]{4})-([0-9A-F]{4})$/.exec(word);
  if (m) {
    const r = [...(m[1] + m[2])].reduce((v, c) => v * 16 + SNES_DIGITS.indexOf(c), 0);
    const a = r & 0xFFFFFF;
    const addr = (a & 0x3C00) << 10 | (a & 0x3C) << 14 | (a & 0xF00000) >> 8 | (a & 3) << 10 |
                 (a & 0xC000) >> 6 | (a & 0xF0000) >> 12 | (a & 0x3C0) >> 6;
    return { format: 'Game Genie',
      op: { op: 'auto', addr, size: 1, value: Math.floor(r / 0x1000000), compare: -1 } };
  }
  m = /^([0-9A-F]{6})([0-9A-F]{2})$/.exec(word);
  return m && { format: 'Action Replay',
    op: { op: 'auto', addr: parseInt(m[1], 16), size: 1, value: parseInt(m[2], 16), compare: -1 } };
}

// ---- Nintendo 64 ----

// GameShark: a type and address (8 digits), then a value (4). 80 and 81
// write a byte or two, D0 to D3 test the next code's condition, and 50
// repeats the next code.
function parseN64(text) {
  const words = text.toUpperCase().replace(/[+,]/g, ' ')
      .replace(/([0-9A-F]{8})\s*:\s*(?=[0-9A-F])/g, '$1:')
      .split(/\s+/).filter(Boolean);
  const program = [], formats = new Set(), lines = [];
  for (let i = 0; i < words.length; i++) {
    let w = words[i];
    const raw = parseRaw(w);
    // With a colon, an address in memory or the cartridge is a plain one.
    const top = raw && raw.op.addr >>> 24;
    if (raw && (top === 0 || top === 0x80 || top >> 4 === 1 || top >> 4 === 0xB ||
        !/^[0-9A-F]{8}:[0-9A-F]{4}$/.test(w))) {
      lines.push(raw);
      continue;
    }
    if (/^[0-9A-F]{8}$/.test(w) && words[i + 1]) w += words[++i];
    w = w.replace(':', '');
    if (!/^[0-9A-F]{12}$/.test(w))
      throw new Error(`"${words[i]}" isn't a whole code: a line has 8 and then 4 digits. ` +
        `Example: ${EXAMPLES.n64}.`);
    lines.push([parseInt(w.slice(0, 8), 16), parseInt(w.slice(8), 16)]);
  }
  // 80 and 81, their uncached twins A0 and A1, and F0 and F1, which the
  // device wrote before the game started.
  const plain = ([a, v]) => {
    const type = a >>> 24, size = 1 + (type & 1), addr = (0x80000000 | a & 0xFFFFFF) >>> 0;
    if (![0x80, 0x81, 0xA0, 0xA1, 0xF0, 0xF1].includes(type)) return null;
    if (size === 2 && a & 1) throw bad(a, v, 4, 'a two-byte code needs an even address.');
    return write(addr, size, size === 1 ? v & 0xFF : v);
  };
  for (let i = 0; i < lines.length; i++) {
    if (lines[i].op) {
      formats.add(lines[i].format);
      program.push({ ops: [lines[i].op] });
      continue;
    }
    formats.add('GameShark');
    const [a, v] = lines[i], type = a >>> 24;
    const op = plain(lines[i]);
    if (op) program.push({ ops: [op] });
    else if (type >= 0xD0 && type <= 0xD3) {
      const size = 1 + (type & 1);
      program.push({ if: { addr: (0x80000000 | a & 0xFFFFFF) >>> 0, size,
          cmp: type < 0xD2 ? '=' : '!=', value: size === 1 ? v & 0xFF : v }, skip: 1 });
    } else if (type === 0x50) {
      const next = Array.isArray(lines[i + 1]) && plain(lines[i + 1]);
      if (!next)
        throw bad(a, v, 4, 'it repeats the code after it, which must start with 80 or 81.');
      i++;
      program.push({ ops: [{ ...next, count: a >> 8 & 0xFF, step: a & 0xFF,
        inc: v << 16 >> 16 }] });
    } else if (type === 0x88 || type === 0x89 || type === 0xA8 || type === 0xA9) throw bad(a, v, 4,
      buttonCode);
    else if (type !== 0xDE && type !== 0xFF && type !== 0x3C)
      throw bad(a, v, 4, 'this code type isn\'t supported.');
  }
  return { format: [...formats].join(', '), program };
}

// ---- all systems ----

// These never had a cheat device: only plain addresses.
const WORD_PARSERS = { nes: parseNes, gb: parseGb, snes: parseSnes, vb: () => null,
  gw: () => null, pm: () => null };
const EXAMPLES = {
  nes: 'SXIOPO (Game Genie), 00075A09 (Action Replay) or 075A:09',
  gb: '00A-17B-C49 (Game Genie), 010238CD (GameShark) or C0A0:09',
  snes: 'DD62-6DAD (Game Genie), 7E0DBE63 (Action Replay) or 7E0DBE:63',
  n64: '8033B21E 0008 (GameShark) or 8033B21E:08',
  vb: '05001234:09 (an address in memory and a value)',
  gw: '0012:09 (an address in memory and a digit)',
  pm: '1234:09 (an address in memory and a value)',
  gba: '82003228 0063 (CodeBreaker), or lines of two 8-digit numbers (GameShark, Action Replay)',
};
export const exampleCodes = system => EXAMPLES[system] ?? '';

// ---- Game Boy Advance ----

// The keys of the two GameShark and Action Replay generations.
const SEEDS_GS = [0x09F4FBBD, 0x9681884A, 0x352027E9, 0xF3DEE5A7];
const SEEDS_AR3 = [0x7AA9648F, 0x7FAE6994, 0xC0EFAAD5, 0x42712C57];

// Undoes their encryption: the TEA cipher, 32 rounds.
function decrypt([a, v], s) {
  for (let i = 32; i > 0; i--) {
    const d = Math.imul(i, 0x9E3779B9);
    v = (v - (((a << 4) + s[2]) ^ (a + d) ^ ((a >>> 5) + s[3]))) >>> 0;
    a = (a - (((v << 4) + s[0]) ^ (v + d) ^ ((v >>> 5) + s[1]))) >>> 0;
  }
  return [a, v];
}

// CodeBreaker's optional encryption, switched on by a line starting with 9
// for the lines after it.
function cbKey(a, v) {
  let r = 0;
  const step = () => { r = (Math.imul(r, 0x41C64E6D) + 0x3039) >>> 0; };
  const draw = () => {
    step(); let x = (r << 14 & 0xC0000000) >>> 0;
    step(); x += r >>> 1 & 0x3FFF8000;
    step(); return (x + (r >>> 16 & 0x7FFF)) >>> 0;
  };
  const table = Array.from({ length: 48 }, (_, i) => i);
  r = 0x1111 ^ (v & 0xFF);
  for (let i = 0; i < 80; i++) {
    const p = draw() % 48, q = draw() % 48;
    [table[p], table[q]] = [table[q], table[p]];
  }
  r = 0x4EFAD1C3;
  for (let i = (a >>> 24) - 0x91; i >= 0; i--) r = draw();
  const w2 = draw(), h6 = draw();
  r = 0xF254 ^ (v >> 8);
  for (let i = (v >> 8) - 1; i >= 0; i--) r = draw();
  return { table, lo: a & 0xFF, hi: a >> 8 & 0xFF, w2, h6, w8: draw(), h12: draw() };
}
// Undoes it for one line: swaps bits by the table, then mixes in the key.
function cbDecrypt([a, v], k) {
  const b = [a & 0xFF, a >> 8 & 0xFF, a >> 16 & 0xFF, a >>> 24, v & 0xFF, v >> 8],
    at = [3, 2, 1, 0, 5, 4];
  for (let i = 47; i >= 0; i--) {
    const j = k.table[i], p = at[i >> 3], q = at[j >> 3];
    if ((b[p] >> (i & 7) & 1) !== (b[q] >> (j & 7) & 1)) {
      b[p] ^= 1 << (i & 7);
      b[q] ^= 1 << (j & 7);
    }
  }
  const w = (b[0] | b[1] << 8 | b[2] << 16 | b[3] << 24) ^ k.w8,
    h = (b[4] | b[5] << 8) ^ (k.h12 & 0xFFFF);
  const c = [w & 0xFF, w >> 8 & 0xFF, w >> 16 & 0xFF, w >>> 24, h & 0xFF, h >> 8];
  const x = Math.imul(c[3], 0x01010000) + (c[0] << 8) + c[5] ^
    Math.imul(c[1] | c[2] << 8, 0x10001) ^ k.w2 ^
            Math.imul(k.lo, 0x01010101) ^ k.hi << 24;
  return [x >>> 0, (c[5] | (c[0] ^ c[4]) << 8) ^ k.lo * 0x101 ^ (k.h6 & 0xFFFF)];
}

// What is wrong with a code, starting with the code itself.
const bad = (a, v, n, why) => new Error(`${hex(a, 8)} ${hex(v, n)}: ${why}`);
const isRam = addr => addr >>> 24 === 2 || addr >>> 24 === 3;

// CodeBreaker lines as a program. The first digit is the type.
function cbProgram(lines) {
  const out = [];
  let key = null;
  const all = lines.map(l => {
    const d = key ? cbDecrypt(l, key) : l;
    if (!key && l[0] >>> 28 === 9) { key = cbKey(l[0], l[1]); return null; }
    return d;
  }).filter(Boolean);
  for (let i = 0; i < all.length; i++) {
    const [a, v] = all[i], addr = a & 0x0FFFFFFF;
    const test = (cmp, size = 2) => out.push({ if: { addr, size, cmp, value: v }, skip: 1 });
    const op = o => {
      if (!isRam(addr) && (addr >>> 24 < 5 || addr >>> 24 > 7))
        throw bad(a, v, 4, 'this address isn\'t in RAM.');
      out.push({ ops: [o] });
    };
    switch (a >>> 28) {
      case 0x0: case 0x1: break;               // the device's own start-up codes
      case 0x2: op({ op: 'or', addr, size: 2, value: v }); break;
      case 0x3: op(write(addr, 1, v & 0xFF)); break;
      case 0x4: {
        const next = all[++i];
        if (!next) throw bad(a, v, 4, 'its second line is missing.');
        op(write(addr, 2, v, { count: next[0] & 0xFFFF, step: next[1], inc: next[0] >>> 16 }));
        break;
      }
      case 0x5: {
        const ops = [];
        for (let k = 0; k < v; k += 6) {
          const p = all[++i];
          if (!p) throw bad(a, v, 4, 'some of its lines are missing.');
          [p[0] >>> 24, p[0] >> 16 & 255, p[0] >> 8 & 255, p[0] & 255, p[1] >> 8, p[1] & 255]
            .forEach((x, j) => { if (k + j < v) ops.push(write(addr + k + j, 1, x)); });
        }
        out.push({ ops });
        break;
      }
      case 0x6: op({ op: 'and', addr, size: 2, value: v }); break;
      case 0x7: test('='); break;
      case 0x8: op(write(addr, 2, v)); break;
      case 0xA: test('!='); break;
      case 0xB: test('s>'); break;
      case 0xC: test('s<'); break;
      case 0xD:
        out.push({ if: { addr: 0x04000130, size: 2, cmp: '!&', value: v }, skip: 1 }); break;
      case 0xE: op({ op: 'add', addr, size: 2, value: v }); break;
      case 0xF: test('&'); break;
      default: throw bad(a, v, 4, 'this code type isn\'t supported.');
    }
  }
  return out;
}

const buttonCode = 'this code waits for the button on the cheat device, which a player doesn\'t ' +
  'have.';

// GameShark and Action Replay v1 and v2, decrypted. The first digit is the
// type.
function gsProgram(lines) {
  const out = [];
  for (let i = 0; i < lines.length; i++) {
    const [a, v] = lines[i], addr = a & 0x0FFFFFFF;
    if (v === 0x001DC0DE) continue;            // which game it is for
    if (a === 0xDEADFACE) throw bad(a, v, 8, 'codes that change the encryption aren\'t supported.');
    const type = a >>> 28;
    if (type <= 2) {
      if (!isRam(addr)) throw bad(a, v, 8, 'this address isn\'t in RAM.');
      const size = 1 << type;
      out.push({ ops: [write(addr, size, size === 4 ? v : v & (size === 1 ? 0xFF : 0xFFFF))] });
    } else if (type === 3) {
      const ops = [];
      const looksRight = x => x === 0 || isRam(x);
      while (ops.length < (a & 0xFFFF) && lines[i + 1]?.every(looksRight)) {
        for (const x of lines[++i]) if (x) ops.push(write(x, 4, v));
      }
      if (!ops.length) throw bad(a, v, 8, 'its list of addresses is missing.');
      out.push({ ops });
    } else if (type === 6) {
      out.push({ ops: [rom(0x08000000 + (a & 0xFFFFFF) * 2, 2, v & 0xFFFF)] });
    } else if (type === 8) throw bad(a, v, 8, buttonCode);
    else if (type === 0xD)
      out.push({ if: { addr, size: 2, cmp: '=', value: v & 0xFFFF }, skip: 1 });
    else if (type === 0xE)
      out.push({ if: { addr: v & 0x0FFFFFFF, size: 2, cmp: '=', value: a & 0xFFFF },
        skip: a >> 16 & 0xFF });
    else if (type !== 0xF) throw bad(a, v, 8, 'this code type isn\'t supported.');
  }
  return out;
}

// Action Replay v3, decrypted. The first byte holds the action, the test and
// the size as bits; ar3Addr gets the address from the rest.
const AR3_TESTS = ['', '=', '!=', 's<', 's>', '<', '>', '&'];
const ar3Addr = x => (x & 0xFFFFF | x << 4 & 0x0F000000) >>> 0;
function ar3Program(lines) {
  const out = [];
  for (let i = 0; i < lines.length; i++) {
    const [a, v] = lines[i];
    if (v === 0x001DC0DE) continue;
    if (a === 0xDEADFACE) throw bad(a, v, 8, 'codes that change the encryption aren\'t supported.');
    if (a === 0) {
      const kind = v >>> 24;
      if (v === 0) break;                      // end of the list
      if (v === 0x40000000) { out.push({ end: true }); continue; }
      if (v === 0x60000000) { out.push({ else: true }); continue; }
      if (kind === 0x08) continue;             // slows the game down
      if (kind === 0x10 || kind === 0x12 || kind === 0x14) throw bad(a, v, 8, buttonCode);
      const next = lines[++i];
      if (!next) throw bad(a, v, 8, 'its second line is missing.');
      if (kind >= 0x18 && kind <= 0x1E && !(kind & 1)) {
        out.push({ ops: [rom(0x08000000 + (v & 0xFFFFFF) * 2, 2, next[0] & 0xFFFF)] });
      } else if (kind === 0x80 || kind === 0x82 || kind === 0x84) {
        const size = 1 << (kind >> 1 & 3), step = (next[1] & 0xFFFF) << 16 >> 16;
        out.push({ ops: [write(ar3Addr(v), size, next[0],
            { count: next[1] >> 16 & 0xFF, inc: next[1] >> 24, step: step * size })] });
      } else throw bad(a, v, 8, 'this code type isn\'t supported.');
      continue;
    }
    const top = a >>> 24, cond = top >> 3 & 7, width = top >> 1 & 3, sub = top >> 6,
      addr = ar3Addr(a);
    const size = 1 << width, mask = width === 0 ? 0xFF : width === 1 ? 0xFFFF : 0xFFFFFFFF;
    if (cond) {
      const test = width === 3 ? { cmp: 'never' }
        : { addr, size, cmp: AR3_TESTS[cond], value: (v & mask) >>> 0 };
      out.push({ if: test, skip: [1, 2, 'block', 'all'][sub] });
      continue;
    }
    if (sub === 3) {
      if (top === 0xC4 || top === 0xC5) continue;       // where the device hooked the game
      throw bad(a, v, 8, 'codes that write to the console\'s registers aren\'t supported.');
    }
    if (width === 3 || top & 1) throw bad(a, v, 8, 'this code type isn\'t supported.');
    const value = (v & mask) >>> 0, extra = width === 0 ? v >>> 8 : width === 1 ? v >>> 16 : 0;
    if (sub === 1) out.push({ ops: [{ op: 'pointer', addr, offset: extra * size, size, value }] });
    else if (!isRam(addr)) throw bad(a, v, 8, 'this address isn\'t in RAM.');
    else if (sub === 0)
      out.push({ ops: [write(addr, size, value, { count: extra + 1, step: size, inc: 0 })] });
    else out.push({ ops: [{ op: 'add', addr, size, value }] });
  }
  return out;
}

// How much decrypted lines look like real codes, in rough bits of
// evidence: fields that must be zero or an address in RAM. Lines read the
// wrong way look random and score below zero.
function scoreGs(lines) {
  return lines.reduce((s, [a, v]) => {
    const t = a >>> 28, addr = a & 0x0FFFFFFF;
    if (v === 0x001DC0DE) return s + 32;
    if (t === 0) return s + (isRam(addr) ? 3 : -8) + (v < 0x100 ? 24 : -8);
    if (t === 1 || t === 0xD)
      return s + (isRam(addr) || (t === 0xD && addr >>> 24 === 4) ? 3 : -8) +
        (v < 0x10000 ? 16 : -8);
    if (t === 2) return s + (isRam(addr) ? 7 : -8);
    if (t === 3) return s + (a >>> 16 === 0x3000 ? 12 : -8);
    if (t === 6) return s + (a >>> 24 === 0x60 && !(v & 0x0FFF0000) ? 12 : -8);
    if (t === 0xE) return s + (isRam(v) ? 8 : -8);
    if (t === 0xF) return s + (addr >>> 25 === 4 && v < 0x1000 ? 20 : -8);
    return s + (isRam(a) && isRam(v) ? 6 : -8);       // addresses of a type 3 code
  }, 0);
}

// The same for Action Replay v3: its special codes count most, and widths,
// addresses and values that fit count for it.
function scoreAr3(lines) {
  return lines.reduce((s, [a, v], i) => {
    if (v === 0x001DC0DE) return s + 32;
    if (a === 0) return s + 32;
    // a special code's second line
    if (i && lines[i - 1][0] === 0 && lines[i - 1][1]) return s;
    const top = a >>> 24, width = top >> 1 & 3, addr = ar3Addr(a);
    if (top === 0xC4 || top === 0xC5) return s + (v < 0x10000 ? 24 : -8);
    if (!isRam(addr) || a & 0x00C00000 || top & 1 || width === 3 || top >= 0xC0) return s - 8;
    const used = width === 0 ? 8 : width === 1 ? 16 : 32;
    return s + 6 + (v < 2 ** used ? (32 - used) : top === 0 || top === 2 || top >> 6 === 1 ? 0
      : -8);
  }, 0);
}

// Splits the text into lines of 8 and 4, or 8 and 8, digits.
function gbaLines(text) {
  const words = text.toUpperCase().split(/[\s,+:]+/).filter(Boolean), lines = [];
  for (let i = 0; i < words.length; i++) {
    let w = words[i];
    if (!/^[0-9A-F]+$/.test(w))
      throw new Error(`"${w}" isn't part of a code: codes use the digits 0–9 and A–F.`);
    if (w.length === 8 && words[i + 1]) w += words[++i];
    if (w.length !== 12 && w.length !== 16)
      throw new Error(`"${w}" isn't a whole code: a line has 8 and then 4 or 8 digits.`);
    lines.push({ n: w.length - 8, pair: [parseInt(w.slice(0, 8), 16), parseInt(w.slice(8), 16)] });
  }
  if (lines.some(l => l.n !== lines[0].n))
    throw new Error('Add CodeBreaker codes and GameShark or Action Replay codes separately.');
  return lines;
}

// Reads Advance codes. When the type isn't given, every way to read them is
// tried and the most likely one taken.
function parseGba(text, format) {
  // A CodeBreaker code written with a colon isn't a plain address: its
  // first digit is the code type.
  const raw = text.toUpperCase().split(/[\s,+]+/).filter(Boolean).map(parseRaw);
  if (raw.length && raw.every(r => r && (isRam(r.op.addr) || r.op.addr >>> 25 === 4)))
    return { format: raw[0].format, program: [{ ops: raw.map(r => r.op) }] };
  const lines = gbaLines(text), pairs = lines.map(l => l.pair);
  if (lines[0].n === 4) {
    if (format !== 'auto' && format !== 'cb')
      throw new Error('These are CodeBreaker codes (8 and then 4 digits); choose that type.');
    return { format: 'CodeBreaker', program: cbProgram(pairs) };
  }
  if (format === 'cb')
    throw new Error('CodeBreaker codes have 8 and then 4 digits on a line; these have 8 and 8.');
  const gs = pairs.map(p => decrypt(p, SEEDS_GS)), ar3 = pairs.map(p => decrypt(p, SEEDS_AR3));
  const readings = [
    { type: 'gs', format: 'GameShark', lines: gs, score: scoreGs(gs), make: gsProgram },
    { type: 'gs', format: 'GameShark (unencrypted)', lines: pairs, score: scoreGs(pairs),
      make: gsProgram },
    { type: 'ar3', format: 'Action Replay v3', lines: ar3, score: scoreAr3(ar3), make: ar3Program },
    { type: 'ar3', format: 'Action Replay v3 (unencrypted)', lines: pairs, score: scoreAr3(pairs),
      make: ar3Program },
  ].filter(r => format === 'auto' || r.type === format).sort((x, y) => y.score - x.score);
  if (format === 'auto' && readings[0].score <= 0)
    throw new Error('This doesn\'t look like a GameShark or Action Replay code. Check it for ' +
      'typing mistakes, or choose its type.');
  return { format: readings[0].format, program: readings[0].make(readings[0].lines) };
}

// Reads a cheat's text for a system ('nes', 'gb',
// 'gba', 'snes', 'n64', 'vb', 'gw', 'pm'). Returns
// { format, program }; throws, naming the part it can't read.
export function parseCodes(system, text, format = 'auto') {
  if (!text.trim()) throw new Error('Enter a code.');
  let result;
  if (system === 'gba') result = parseGba(text, format);
  else if (system === 'n64') result = parseN64(text);
  else {
    const parse = WORD_PARSERS[system];
    if (!parse) throw new Error('This system has no cheat codes.');
    const formats = new Set(), ops = [];
    for (const word of text.toUpperCase().split(/[\s,+]+/).filter(Boolean)) {
      const r = parse(word) || parseRaw(word);
      if (!r)
        throw new Error(`"${word}" isn't a code for this system. Examples: ${EXAMPLES[system]}.`);
      formats.add(r.format);
      ops.push(r.op);
    }
    result = { format: [...formats].join(', '), program: [{ ops }] };
  }
  if (!result.program.length)
    throw new Error('This is only a master code. The player doesn\'t need one: add the codes ' +
      'that go with it.');
  return result;
}

// ---- cheat files ----

// A game's cheats as a .cht file, the text format RetroArch uses: a count,
// then a name, code and on/off line for each. "+" joins the lines of a
// code. The _type line is this player's own; RetroArch ignores it.
export function writeCht(list) {
  const quote = s => `"${s.replace(/"/g, "'").replace(/[\r\n]+/g, ' ')}"`;
  const lines = [`cheats = ${list.length}`];
  list.forEach((c, i) => {
    const code = c.code.split(/\r?\n/).map(l => l.trim()).filter(Boolean).join('+');
    lines.push('', `cheat${i}_desc = ${quote(c.name)}`, `cheat${i}_code = ${quote(code)}`,
      `cheat${i}_enable = ${!!c.on}`);
    if (c.type && c.type !== 'auto') lines.push(`cheat${i}_type = ${quote(c.type)}`);
  });
  return lines.join('\n') + '\n';
}

// Reads a .cht file. Returns { list: [{ name, code, type, on }], skipped },
// where skipped counts entries with no code (RetroArch can also describe a
// cheat by a memory position of its own, which isn't a code).
export function readCht(text) {
  const entries = new Map();
  for (const line of text.replace(/^\uFEFF/, '').split(/\r?\n/)) {
    const m = /^\s*cheat(\d+)_(desc|code|enable|type)\s*=\s*(?:"([^"]*)"|(.*?))\s*$/.exec(line);
    if (!m) continue;
    if (!entries.has(+m[1])) entries.set(+m[1], {});
    entries.get(+m[1])[m[2]] = m[3] ?? m[4];
  }
  if (!entries.size && !/^\s*cheats\s*=\s*"?\d+/m.test(text))
    throw new Error('This isn\'t a cheat file (.cht).');
  const list = [];
  let skipped = 0;
  for (const [, e] of [...entries].sort(([a], [b]) => a - b)) {
    const code = (e.code ?? '').split('+').map(l => l.trim()).filter(Boolean).join('\n');
    if (!code) { skipped++; continue; }
    list.push({ name: e.desc?.trim() || code.split('\n')[0], code,
      type: GBA_FORMATS.some(([id]) => id === e.type) ? e.type : 'auto',
        on: /^(true|1)$/i.test(e.enable ?? '') });
  }
  return { list, skipped };
}

// ---- running ----

// The memory interface is { ram(addr) -> index or 0, bytes() -> Uint8Array,
// patchRom(addr, value, compare) -> count, unpatchRom(), keys() -> KEYINPUT,
// big: values are high byte first, swap: see Core.cheatMemory }.
const shift = (mem, i, size) => 8 * (mem.big ? size - 1 - i : i);
const readAt = (mem, addr, size) => {
  if (addr === 0x04000130 && mem.keys) return mem.keys();
  let v = 0;
  for (let i = 0; i < size; i++) {
    const p = mem.ram(addr + i);
    if (!p) return null;
    v |= mem.bytes()[p] << shift(mem, i, size);
  }
  return v >>> 0;
};
const writeAt = (mem, addr, size, value) => {
  for (let i = 0; i < size; i++) {
    const p = mem.ram(addr + i);
    if (p) mem.bytes()[p] = value >>> shift(mem, i, size);
  }
};
const signed = (v, size) => size === 4 ? v | 0 : v << (32 - size * 8) >> (32 - size * 8);

// Whether a test holds now.
function passes(mem, t) {
  if (t.cmp === 'never') return false;
  const v = readAt(mem, t.addr, t.size);
  if (v === null) return false;
  switch (t.cmp) {
    case '=': return v === t.value;
    case '!=': return v !== t.value;
    case '<': return v < t.value;
    case '>': return v > t.value;
    case 's<': return signed(v, t.size) < signed(t.value, t.size);
    case 's>': return signed(v, t.size) > signed(t.value, t.size);
    case '&': return (v & t.value) !== 0;
    default: return (v & t.value) === 0;
  }
}

// Does one op of a step.
function runOp(mem, o) {
  if (o.op === 'write') {
    for (let i = 0, a = o.addr, v = o.value; i < (o.count ?? 1); i++, a += o.step, v += o.inc)
      writeAt(mem, a, o.size, v);
    return;
  }
  const v = readAt(mem, o.addr, o.op === 'pointer' ? 4 : o.size);
  if (v === null) return;
  if (o.op === 'pointer') writeAt(mem, v + o.offset, o.size, o.value);
  else writeAt(mem, o.addr, o.size,
      o.op === 'add' ? v + o.value : o.op === 'and' ? v & o.value : v | o.value);
}

// Runs one cheat's steps in order.
function runProgram(mem, program) {
  // From a failed block test, the step after its else or end.
  const leave = (i, atElse) => {
    for (let depth = 0; ++i < program.length;) {
      if (program[i].skip === 'block') depth++;
      else if (program[i].end && !depth--) return i;
      else if (atElse && program[i].else && !depth) return i;
    }
    return i;
  };
  for (let i = 0; i < program.length; i++) {
    const s = program[i];
    if (s.ops) for (const o of s.ops) { if (o.op !== 'rom') runOp(mem, o); }
    else if (s.else) i = leave(i, false);
    else if (s.if && !passes(mem, s.if)) {
      if (s.skip === 'all') return;
      i = s.skip === 'block' ? leave(i, true) : i + s.skip;
    }
  }
}

export class CheatEngine {
  constructor(mem) { this.mem = mem; this.programs = []; }

  // Replaces the cheats in use. Returns, for each program, a problem to
  // show ('' if it applied): a code whose ROM bytes don't match belongs to
  // another version of the game.
  set(programs) {
    const { mem } = this;
    mem.unpatchRom();
    const problems = programs.map(program => {
      let note = '';
      for (const s of program) for (const o of s.ops ?? []) {
        if (o.op === 'pointer' || (o.op !== 'rom' && mem.ram(o.addr))) continue;
        if (o.op !== 'rom' && o.op !== 'auto') {
          note = 'This code\'s address isn\'t in this game\'s memory.';
          continue;
        }
        for (let i = 0; i < o.size; i++) {
          if (!mem.patchRom(o.addr + i, o.value >>> shift(mem, i, o.size) & 0xFF, o.compare))
            note = 'This code doesn\'t match this game; it may be for another version.';
        }
      }
      return note;
    });
    this.programs = programs.map(p => p.map(s => s.ops
      ? { ops: s.ops.filter(o => o.op !== 'rom')
        .map(o => (o.op === 'auto' ? { ...o, op: mem.ram(o.addr) ? 'write' : 'rom' } : o)) } : s));
    return problems;
  }

  // Before each frame.
  run() { for (const p of this.programs) runProgram(this.mem, p); }
}

// ---- the value search ----

// How a value now compares with what's asked: with a number, or with the
// value at the last search.
export const SEARCH_TESTS = [
  ['eq', 'is equal to', true], ['ne', 'is not equal to', true],
  ['gt', 'is greater than', true], ['lt', 'is less than', true],
  ['changed', 'has changed', false], ['same', 'has not changed', false],
  ['up', 'has gone up', false], ['down', 'has gone down', false],
  ['by', 'has changed by', true],
];

export class MemorySearch {
  // blocks: [{ address, size }] of RAM; mem as above.
  constructor(mem, blocks, size) {
    this.mem = mem;
    this.blocks = blocks;
    this.size = size;
    this.old = this.#snapshot();
    this.found = null;           // null: everywhere
    // Places are numbered through all blocks: block k starts at starts[k].
    this.total = 0;
    this.starts = blocks.map(b => (this.total += b.size) - b.size);
    this.read = this.#reader();
  }

  // A copy of all the blocks, to compare the next search with.
  #snapshot() {
    const { swap = 0 } = this.mem;
    return this.blocks.map(b => {
      const p = this.mem.ram(b.address) - swap;
      return this.mem.bytes().slice(p, p + b.size);
    });
  }

  // Reads the value at offset i of a block.
  #reader() {
    const { size } = this, { big, swap: s = 0 } = this.mem;
    const [a, b, c, d] = [0, 1, 2, 3].map(i => i < size ? shift(this.mem, i, size) : 0);
    if (!big && !s) {
      return size === 1 ? (m, i) => m[i] : size === 2 ? (m, i) => m[i] | m[i + 1] << 8
        : (m, i) => (m[i] | m[i + 1] << 8 | m[i + 2] << 16 | m[i + 3] << 24) >>> 0;
    }
    return size === 1 ? (m, i) => m[i ^ s] : size === 2 ? (m, i) => m[i ^ s] << a |
      m[i + 1 ^ s] << b
      : (m, i) => (m[i ^ s] << a | m[i + 1 ^ s] << b | m[i + 2 ^ s] << c | m[i + 3 ^ s] << d) >>> 0;
  }

  get count() { return this.found ? this.found.length : this.total; }

  // Keeps the places whose value passes the test. Values are unsigned; a
  // negative number is matched as the console stores it.
  narrow(test, number = 0) {
    const { size, read, starts } = this, now = this.#snapshot();
    const range = 2 ** (size * 8), want = ((number % range) + range) % range;
    const step = this.mem.aligned ? size : 1;
    const pass = {
      eq: v => v === want, ne: v => v !== want, gt: v => v > want, lt: v => v < want,
      changed: (v, o) => v !== o, same: (v, o) => v === o, up: (v, o) => v > o,
      down: (v, o) => v < o, by: (v, o) => (v - o + range) % range === want,
    }[test];
    // 32-bit numbers in one array: a console with 8 MB has millions of places.
    let next = this.found ? this.found.slice()
      : new Uint32Array(Math.ceil(this.total / step) + this.blocks.length),
        n = 0, at = 0;
    now.forEach((m, k) => {
      const old = this.old[k], start = starts[k], end = m.length - size;
      if (!this.found) for (let i = 0; i <= end; i += step) {
        if (pass(read(m, i), read(old, i))) next[n++] = start + i;
      }
      else for (; at < this.found.length && this.found[at] < start + m.length; at++) {
        const i = this.found[at] - start;
        if (pass(read(m, i), read(old, i))) next[n++] = this.found[at];
      }
    });
    next = next.slice(0, n);
    this.found = next;
    this.old = now;
    return n;
  }

  // The first n places left: { address, value (now), before }.
  results(n) {
    return [...(this.found ?? []).slice(0, n)].map(place => {
      const k = this.starts.findLastIndex(s => s <= place), i = place - this.starts[k];
      const address = this.blocks[k].address + i;
      return { address, value: readAt(this.mem, address, this.size),
        before: this.read(this.old[k], i) };
    });
  }
}

// An address as a code would write it, and the code that holds a value there.
export function addressText(system, address) {
  return hex(address, ['gba', 'n64', 'vb'].includes(system) ? 8 : system === 'snes' ? 6
    : address > 0xFFFF ? 5 : 4);
}
export function holdCode(system, address, size, value) {
  const range = 2 ** (size * 8);
  return `${addressText(system, address)}:${hex(((value % range) + range) % range, size * 2)}`;
}
