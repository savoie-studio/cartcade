// gw.js — makes a Game & Watch game's picture for its core: where every
// segment of the screen is, from the drawing (SVG) that comes with the
// program, and the printed background and case around it, from an artwork ZIP
// where there is one.
//
// The core only darkens and lights segments (cores/gw/gw_picture.c), so
// everything that doesn't move is worked out here, once: between two layers
// of segments, all the pictures come down to one color to multiply by and
// one to add for each dot.
//
// Artwork ZIPs are in the layout format of MAME (default.lay and PNG
// pictures); this reads as much of it as those for these games use.
import { listZip, extract, GW_ARTWORK } from './rom.js';

// What the player offers to show, in order. The settings store the number.
export const GW_VIEWS = ['Screen', 'Whole unit', 'Screen without artwork'];

const MAX_WIDTH = 1600, MAX_HEIGHT = 1200;    // as in the core (gw.h)
const SUBTRACT = 0, MULTIPLY = 1, ADD = 2;    // what a layer of segments does there

// ---------------------------------------------------- reading the text

// Reads SVG and layout files into { tag, attrs, children, text }. It is
// easier to please than the browser's own reader, as many of these files
// were made by hand, and also works outside a page.
export function parseXml(text) {
  const root = { tag: '', attrs: {}, children: [], text: '' }, open = [root];
  const token = new RegExp([/<!--[\s\S]*?-->/, /<!\[CDATA\[([\s\S]*?)\]\]>/, /<[!?][^>]*>/,
    /<\/\s*([\w:-]+)\s*>/, /<([\w:-]+)((?:[^>"']|"[^"]*"|'[^']*')*)>/, /([^<]+)/]
    .map(r => r.source).join('|'), 'g');
  for (const [, cdata, close, tag, inside, words] of text.matchAll(token)) {
    const at = open[open.length - 1];
    if (tag) {
      const attrs = {};
      for (const [, name, a, b] of inside.matchAll(/([\w:-]+)\s*=\s*(?:"([^"]*)"|'([^']*)')/g))
        attrs[name] = (a ?? b).trim();
      const node = { tag, attrs, children: [], text: '' };
      at.children.push(node);
      if (!/\/\s*$/.test(inside)) open.push(node);
    } else if (close) {
      const i = open.findLastIndex(n => n.tag === close);
      if (i > 0) open.length = i;
    } else at.text += cdata ?? words ?? '';
  }
  return root;
}
const childrenOf = (node, tag) => node.children.filter(c => c.tag === tag);
const numbersIn = text =>
  (text?.match(/[-+]?(?:\d*\.\d+|\d+\.?)(?:e[-+]?\d+)?/gi) ?? []).map(Number);

// ------------------------------------------------- the screen's drawing

// Matrices are [a, b, c, d, e, f], as in SVG.
const times = (m, n) => [m[0] * n[0] + m[2] * n[1], m[1] * n[0] + m[3] * n[1],
  m[0] * n[2] + m[2] * n[3], m[1] * n[2] + m[3] * n[3],
  m[0] * n[4] + m[2] * n[5] + m[4], m[1] * n[4] + m[3] * n[5] + m[5]];

function readTransform(text) {
  let m = [1, 0, 0, 1, 0, 0];
  for (const [, kind, inside] of (text ?? '').matchAll(/(\w+)\s*\(([^)]*)\)/g)) {
    const n = numbersIn(inside);
    if (kind === 'matrix') m = times(m, n);
    if (kind === 'translate') m = times(m, [1, 0, 0, 1, n[0], n[1] ?? 0]);
    if (kind === 'scale') m = times(m, [n[0], 0, 0, n[1] ?? n[0], 0, 0]);
    if (kind === 'rotate') {
      const [a, x = 0, y = 0] = n, c = Math.cos(a * Math.PI / 180), s = Math.sin(a * Math.PI / 180);
      m = times(times(times(m, [1, 0, 0, 1, x, y]), [c, s, -s, c, 0, 0]), [1, 0, 0, 1, -x, -y]);
    }
  }
  return m;
}

// An outline as closed lines, each [x, y, x, y, ...]; curves become short
// straight pieces.
export function pathLines(d) {
  const out = [];
  let line = null, x = 0, y = 0, startX = 0, startY = 0;
  const begin = () => { if (!line) out.push(line = [x, y]); };
  const lineTo = (px, py) => { begin(); x = px; y = py; line.push(x, y); };
  for (const [, letter, inside] of d.matchAll(/([a-zA-Z])([^a-zA-Z]*(?:e[-+]?\d+[^a-zA-Z]*)*)/g)) {
    const n = numbersIn(inside), kind = letter.toUpperCase(), relative = letter !== kind;
    const ox = () => relative ? x : 0, oy = () => relative ? y : 0;
    if (kind === 'Z') { line = null; x = startX; y = startY; }
    if (kind === 'H') for (const v of n) lineTo(ox() + v, y);
    if (kind === 'V') for (const v of n) lineTo(x, oy() + v);
    if (kind === 'M' || kind === 'L')
      for (let i = 0; i + 1 < n.length; i += 2) {
        const px = ox() + n[i], py = oy() + n[i + 1];
        if (kind === 'M' && !i) { line = null; x = startX = px; y = startY = py; }
        else lineTo(px, py);
      }
    if (kind === 'C')
      for (let i = 0; i + 5 < n.length; i += 6) {
        const dx = ox(), dy = oy(), x0 = x, y0 = y;
        const [x1, y1, x2, y2, x3, y3] = n.slice(i, i + 6).map((v, k) => v + (k & 1 ? dy : dx));
        for (let k = 1; k <= 10; k++) {
          const t = k / 10, u = 1 - t, a = u * u * u, b = 3 * u * u * t, c = 3 * u * t * t,
            e = t * t * t;
          lineTo(a * x0 + b * x1 + c * x2 + e * x3, a * y0 + b * y1 + c * y2 + e * y3);
        }
      }
  }
  return out.filter(l => l.length > 4);
}

const rectLines = (x, y, w, h) => [[x, y, x + w, y, x + w, y + h, x, y + h]];

function shapeLines({ tag, attrs: a }) {
  if (tag === 'path') return pathLines(a.d ?? '');
  if (tag === 'rect') return rectLines(+(a.x ?? 0), +(a.y ?? 0), +a.width, +a.height);
  if (tag === 'polygon') return [numbersIn(a.points)];
  return null;
}

// A segment's number in the core (gw.h) from its name in the drawing, such
// as 3.2.1, or -1 for a title that names none.
function segmentNumber(title, chip) {
  const m = /^\s*(\d+)\.(\d+)\.(\d+)\s*$/.exec(title);
  if (!m) return -1;
  const [x, y, z] = m.slice(1).map(Number);
  if (chip === 'sm5a') return x < 9 && y < 4 && z < 2 ? x * 8 + y * 2 + z : -1;
  return x < 4 && y < 16 && z < 4 ? x * 64 + y * 4 + z : -1;
}

const isLight = color => {
  const hex = /^#([\da-f]{6}|[\da-f]{3})$/i.exec(color)?.[1];
  if (!hex) return color === 'white';
  return parseInt(hex.length === 3 ? hex[1] : hex.slice(2, 4), 16) > (hex.length === 3 ? 7 : 127);
};

// Reads a drawing: { width, height, light, shapes: [{ segment, lines, evenOdd,
// opacity }] }. `light`: its segments shine on a dark screen.
export function readDrawing(text, chip) {
  const svg = childrenOf(parseXml(text), 'svg')[0];
  if (!svg) throw new Error('The game\'s screen drawing is damaged.');
  const { attrs } = svg, shapes = [], classes = new Map();
  const box = numbersIn(attrs.viewBox);
  const [left, up, width, height] = box.length === 4 ? box
    : [0, 0, parseFloat(attrs.width), parseFloat(attrs.height)];
  if (!(width > 0 && height > 0)) throw new Error('The game\'s screen drawing has no size.');
  const styles = node => { if (node.tag === 'style')
    for (const [, name, inside] of node.text.matchAll(/\.([\w-]+)\s*\{([^}]*)\}/g))
      classes.set(name, (classes.get(name) ?? '') + inside + ';');
  node.children.forEach(styles); };
  styles(svg);

  let light = 0;
  // Goes down the groups with what each hands to those inside it.
  const visit = (node, given) => {
    const own = { ...given }, a = node.attrs;
    const css = Object.fromEntries((a.class ?? '').split(/\s+/).map(c => classes.get(c) ?? '')
      .concat(a.style ?? '').join(';').split(';').map(s => s.split(':').map(p => p.trim())));
    const value = name => css[name] ?? a[name];
    if (value('display') === 'none') return;
    own.fill = value('fill') ?? own.fill;
    own.rule = value('fill-rule') ?? own.rule;
    own.fillOpacity = +(value('fill-opacity') ?? own.fillOpacity);
    own.opacity *= +(value('opacity') ?? 1);
    if (a.transform) own.matrix = times(own.matrix, readTransform(a.transform));
    for (const t of childrenOf(node, 'title')) {
      const n = segmentNumber(t.text, chip);
      if (n >= 0) own.segment = n;
    }
    const lines = own.segment >= 0 && own.fill !== 'none' && shapeLines(node);
    if (lines) {
      const [ma, mb, mc, md, me, mf] = own.matrix;
      for (const l of lines)
        for (let i = 0; i < l.length; i += 2) {
          const x = l[i], y = l[i + 1];
          l[i] = ma * x + mc * y + me - left;
          l[i + 1] = mb * x + md * y + mf - up;
        }
      light += isLight(own.fill) ? 1 : -1;
      shapes.push({ segment: own.segment, lines, evenOdd: own.rule === 'evenodd',
        opacity: own.opacity * own.fillOpacity });
    }
    for (const c of node.children) if (c.tag !== 'defs' && c.tag !== 'clipPath') visit(c, own);
  };
  visit(svg, { fill: '#000000', rule: 'nonzero', opacity: 1, fillOpacity: 1, segment: -1,
    matrix: [1, 0, 0, 1, 0, 0] });
  return { width, height, light: light > 0, shapes };
}

const ROWS = 5;         // how many lines of a dot are looked at, for smooth edges

// How much of each dot the shapes cover, 0 to 255, in the box around them
// and within `limit`: { x, y, w, h, mask }, or null if that is empty.
// Coordinates are multiplied by `sx`, `sy` and moved by `dx`, `dy`.
export function fillShapes(shapes, sx, sy, dx, dy, limit) {
  let x0 = Infinity, y0 = Infinity, x1 = -Infinity, y1 = -Infinity;
  for (const s of shapes) for (const l of s.lines) for (let i = 0; i < l.length; i += 2) {
    const x = l[i] * sx + dx, y = l[i + 1] * sy + dy;
    x0 = Math.min(x0, x); x1 = Math.max(x1, x); y0 = Math.min(y0, y); y1 = Math.max(y1, y);
  }
  const x = Math.max(limit.x, Math.floor(x0)), y = Math.max(limit.y, Math.floor(y0));
  const w = Math.min(limit.x + limit.w, Math.ceil(x1)) - x,
    h = Math.min(limit.y + limit.h, Math.ceil(y1)) - y;
  if (!(w > 0 && h > 0)) return null;
  const total = new Float32Array(w * h), cover = new Float32Array(w * h);
  for (const s of shapes) {
    cover.fill(0);
    // Where the outlines cross each line looked at, and which way they go.
    const crossings = Array.from({ length: h * ROWS }, () => []);
    for (const l of s.lines) for (let i = 0; i < l.length; i += 2) {
      const k = (i + 2) % l.length;
      let ax = l[i] * sx + dx - x, ay = (l[i + 1] * sy + dy - y) * ROWS - 0.5,
        bx = l[k] * sx + dx - x, by = (l[k + 1] * sy + dy - y) * ROWS - 0.5, way = 1;
      if (ay > by) { [ax, ay, bx, by] = [bx, by, ax, ay]; way = -1; }
      for (let r = Math.max(0, Math.ceil(ay)); r < by && r < h * ROWS; r++)
        crossings[r].push([ax + (bx - ax) * (r - ay) / (by - ay), way]);
    }
    crossings.forEach((list, r) => {
      list.sort((a, b) => a[0] - b[0]);
      const row = Math.floor(r / ROWS) * w;
      let wound = 0;
      for (let i = 0; i + 1 < list.length; i++) {
        wound += list[i][1];
        if (!(s.evenOdd ? wound & 1 : wound)) continue;
        const from = Math.max(0, list[i][0]), to = Math.min(w, list[i + 1][0]);
        for (let p = Math.floor(from); p < to; p++)
          cover[row + p] += Math.min(to, p + 1) - Math.max(from, p);
      }
    });
    for (let i = 0; i < total.length; i++)
      total[i] += (1 - total[i]) * Math.min(1, cover[i] / ROWS) * s.opacity;
  }
  return { x, y, w, h, mask: Uint8Array.from(total, v => Math.round(v * 255)) };
}

// ------------------------------------------------------- the artwork

const readBox = node => {
  const a = childrenOf(node, 'bounds')[0]?.attrs;
  if (!a) return null;
  if (a.left !== undefined)
    return { x: +a.left, y: +a.top, w: a.right - a.left, h: a.bottom - a.top };
  return { x: +(a.x ?? 0), y: +(a.y ?? 0), w: +a.width, h: +a.height };
};
const readColor = node => {
  const a = childrenOf(node, 'color')[0]?.attrs ?? {};
  return { red: +(a.red ?? 1), green: +(a.green ?? 1), blue: +(a.blue ?? 1),
    alpha: +(a.alpha ?? 1) };
};

// A layout file: { elements: Map(name -> parts), views: [{ name, box, items }] }.
export function readLayout(text) {
  const file = childrenOf(parseXml(text), 'mamelayout')[0];
  if (!file) throw new Error('The artwork\'s layout is damaged.');
  const elements = new Map(childrenOf(file, 'element').map(e => [e.attrs.name, e.children
    .filter(c => c.tag === 'image' || c.tag === 'rect')
    .map(c => ({ file: c.attrs.file ?? null, state: c.attrs.state, color: readColor(c) }))]));
  const views = childrenOf(file, 'view').map(v => ({ name: v.attrs.name, box: readBox(v),
    items: v.children.filter(c => /^(element|screen|bezel|overlay|backdrop)$/.test(c.tag) &&
      c.attrs.name !== 'dummy').map(c => ({
      screen: c.tag === 'screen' ? +(c.attrs.index ?? 0) : -1,
      element: c.attrs.ref ?? c.attrs.element,
      blend: c.attrs.blend ?? (c.tag === 'overlay' ? 'multiply' : 'alpha'),
      box: readBox(c), color: readColor(c),
      turned: +(childrenOf(c, 'orientation')[0]?.attrs.rotate ?? 0) === 180,
      // Drawn only while a button is down; one that looks at no button is
      // always there.
      port: 'inputtag' in c.attrs && +c.attrs.inputmask ? c.attrs.inputtag : null,
      mask: +(c.attrs.inputmask ?? 0) })).filter(i => i.box) }));
  return { elements, views };
}

// The view for a choice in GW_VIEWS. Where a game has several of a kind the
// plainest name is the one its makers put forward.
export function chooseView(views, unit) {
  const wanted = unit ? /^unit only/i : /^backgrounds? only/i;
  const some = views.filter(v => wanted.test(v.name) && v.items.some(i => i.screen >= 0));
  const view = some.find(v => !/no shadow/i.test(v.name)) ?? some[0] ??
    views.find(v => v.items.some(i => i.screen >= 0)) ?? null;
  return view && mendView(view, views);
}

// Vermin's artwork has the screen of one view at the place it has in another,
// far too small for the background there. So when a screen leaves much of its
// background empty, and another view has it at the same size on a background
// that fits, it goes where it is there.
function mendView(view, views) {
  const find = v => ({ back: v.items.find(i => i.element === 'Background')?.box,
    screen: v.items.find(i => i.screen >= 0)?.box });
  const { back, screen } = find(view);
  if (!back || view.items.some(i => i.screen > 0) || screen.w > back.w * 0.8) return view;
  const right = views.map(find).find(o => o.back && o.screen && o.screen.w === screen.w &&
    o.screen.w > o.back.w * 0.9);
  if (!right) return view;
  const sx = back.w / right.back.w, sy = back.h / right.back.h;
  return { ...view, items: view.items.map(i => i.screen < 0 ? i : { ...i, box: {
    x: back.x + (i.box.x - right.back.x) * sx, y: back.y + (i.box.y - right.back.y) * sy,
    w: i.box.w * sx, h: i.box.h * sy } }) };
}

// A view without artwork: the screens alone, in the places they had.
function plainView(drawings, across) {
  const gap = 0.06, items = [], [first] = drawings;
  let x = 0, y = 0;
  drawings.forEach((d, i) => {
    const scale = across ? first.height / d.height : first.width / d.width;
    const box = { x, y, w: d.width * scale, h: d.height * scale };
    items.push({ screen: i, blend: 'alpha', box, color: { alpha: 1 } });
    if (across) x += box.w + first.width * gap; else y += box.h + first.height * gap;
  });
  return { name: '', box: null, items };
}

// ---------------------------------------------- putting it all together

const unite = boxes => {
  const x = Math.min(...boxes.map(b => b.x)), y = Math.min(...boxes.map(b => b.y));
  return { x, y, w: Math.max(...boxes.map(b => b.x + b.w)) - x,
    h: Math.max(...boxes.map(b => b.y + b.h)) - y };
};
const cut = (a, b) => {
  const x = Math.max(a.x, b.x), y = Math.max(a.y, b.y);
  return { x, y, w: Math.min(a.x + a.w, b.x + b.w) - x, h: Math.min(a.y + a.h, b.y + b.h) - y };
};

// What is between two layers of segments: for each dot and color, a number
// to multiply by and one to add. It starts as no change.
class Pane {
  constructor(size) {
    this.multiply = new Float32Array(size * 3).fill(1);
    this.add = new Float32Array(size * 3);
  }
  // One picture more on top: at dot `i`, color `c`.
  put(i, blend, r, g, b, alpha) {
    const at = i * 3, { multiply: m, add: d } = this;
    for (let c = 0; c < 3; c++) {
      const v = c === 0 ? r : c === 1 ? g : b;
      if (blend === 'add') { d[at + c] += v * alpha; continue; }
      const keep = blend === 'multiply' ? 1 - alpha + v * alpha : 1 - alpha;
      m[at + c] *= keep;
      d[at + c] = d[at + c] * keep + (blend === 'multiply' ? 0 : v * alpha);
    }
  }
}
const toBytes = floats =>
  Uint8Array.from(floats, v => Math.max(0, Math.min(255, Math.round(v * 255))));

const PLAIN = { dark: [0.78, 0.81, 0.76], light: [0.07, 0.08, 0.1] };   // a bare screen's color

// Makes the block the core loads (gw_picture.c).
//   drawings  from readDrawing
//   view      from chooseView, or null for the screens alone
//   elements  from readLayout
//   across    whether two screens are side by side, for that
//   picture   async (file, w, h) => the picture at that size, as RGBA bytes
//   most      { width, height } the whole may have at most
export async function makePicture({ drawings, across, view, elements, picture, most }) {
  const plain = !view;
  if (plain) view = plainView(drawings, across);
  const items = view.items.filter(i => i.screen < 0 ? elements?.has(i.element)
    : drawings[i.screen]);
  const screens = items.filter(i => i.screen >= 0);
  if (!screens.length) throw new Error('The artwork shows no screen.');
  // Without a size of its own a view is as large as its printed pictures.
  const printed = items.filter(i => i.screen < 0);
  const whole = view.box ?? unite((printed.length ? printed : screens).map(i => i.box));
  const limit = most ?? { width: MAX_WIDTH, height: MAX_HEIGHT };
  const scale = Math.min(limit.width / whole.w, limit.height / whole.h);
  const width = Math.max(1, Math.min(MAX_WIDTH, Math.round(whole.w * scale))),
    height = Math.max(1, Math.min(MAX_HEIGHT, Math.round(whole.h * scale)));
  const place = b => ({ x: (b.x - whole.x) * scale, y: (b.y - whole.y) * scale, w: b.w * scale,
    h: b.h * scale });
  const all = { x: 0, y: 0, w: width, h: height };
  const dots = b => {       // the whole dots a box covers, in the picture
    const x = Math.round(b.x), y = Math.round(b.y);
    return { x, y, w: Math.max(1, Math.round(b.x + b.w) - x),
      h: Math.max(1, Math.round(b.y + b.h) - y) };
  };

  // The segments' layers, with what they cover. The glass is the box around
  // all of them.
  const last = items.findLastIndex(i => i.screen >= 0);
  const layers = [], panes = [new Pane(width * height)], buttons = [];
  panes[0].multiply.fill(0);
  const each = (box, put) => {
    const b = cut(box, all);
    for (let y = b.y; y < b.y + b.h; y++)
      for (let x = b.x; x < b.x + b.w; x++) put(y * width + x, x - box.x, y - box.y);
  };
  for (const [n, item] of items.entries()) {
    const pane = panes[panes.length - 1], box = place(item.box), at = dots(box);
    const { red = 1, green = 1, blue = 1, alpha } = item.color;
    if (item.screen >= 0) {
      const drawing = drawings[item.screen], groups = new Map();
      for (const s of drawing.shapes) {
        if (!groups.has(s.segment)) groups.set(s.segment, []);
        groups.get(s.segment).push(s);
      }
      const shapes = [];
      for (const [segment, list] of groups) {
        const filled = fillShapes(list, box.w / drawing.width, box.h / drawing.height, box.x, box.y,
          all);
        if (filled) shapes.push({ segment, ...filled });
      }
      // A screen drawn over others hides what is under it, except where only
      // its segments count.
      let blend = drawing.light || item.blend === 'add' ? ADD : MULTIPLY;
      if (item.blend === 'alpha') {
        const [r, g, b] = plain ? PLAIN[drawing.light ? 'light' : 'dark']
          : drawing.light ? [0, 0, 0] : [1, 1, 1];
        each(at, i => pane.put(i, 'alpha', r, g, b, alpha));
        if (!drawing.light && !plain) blend = SUBTRACT;
      }
      layers.push({ blend, opacity: Math.round(alpha * 255), shapes });
      panes.push(new Pane(width * height));
      continue;
    }
    const parts = elements.get(item.element).filter(p => p.state === undefined ||
      +p.state === (item.port ? 1 : 0));
    for (const part of parts) {
      const r = red * part.color.red, g = green * part.color.green, b = blue * part.color.blue,
        a = alpha * part.color.alpha;
      if (!part.file) {
        if (!item.port) each(at, i => pane.put(i, item.blend, r, g, b, a));
        continue;
      }
      const rgba = await picture(part.file, at.w, at.h);
      if (!rgba) continue;
      const from = item.turned ? (x, y) => ((at.h - 1 - y) * at.w + at.w - 1 - x) * 4
        : (x, y) => (y * at.w + x) * 4;
      if (item.port) {
        if (n > last) buttons.push(cutButton(item, rgba, at, all));
        continue;
      }
      each(at, (i, x, y) => {
        const p = from(x, y);
        pane.put(i, item.blend, rgba[p] / 255 * r, rgba[p + 1] / 255 * g, rgba[p + 2] / 255 * b,
          rgba[p + 3] / 255 * a);
      });
    }
  }
  return pack(width, height, layers, panes, buttons.filter(Boolean));
}

const PINS = { BA: 8, B: 9 };     // the core's numbers for the two buttons with a pin of their own

// The part of a pressed button's picture that shows anything.
function cutButton(item, rgba, at, all) {
  const port = PINS[item.port] ?? +/^IN\.(\d)$/.exec(item.port)?.[1];
  if (!(port >= 0)) return null;
  const seen = cut(at, all);
  let x0 = Infinity, y0 = Infinity, x1 = -1, y1 = -1;
  for (let y = seen.y; y < seen.y + seen.h; y++)
    for (let x = seen.x; x < seen.x + seen.w; x++) {
      if (rgba[((y - at.y) * at.w + x - at.x) * 4 + 3] < 8) continue;
      x0 = Math.min(x0, x); x1 = Math.max(x1, x); y0 = Math.min(y0, y); y1 = Math.max(y1, y);
    }
  if (x1 < 0) return null;
  const w = x1 - x0 + 1, h = y1 - y0 + 1, image = new Uint8Array(w * h * 4);
  for (let y = 0; y < h; y++) {
    const p = ((y0 + y - at.y) * at.w + x0 - at.x) * 4;
    image.set(rgba.subarray(p, p + w * 4), y * w * 4);
  }
  return { port, mask: item.mask, x: x0, y: y0, w, h, image };
}

function pack(width, height, layers, panes, buttons) {
  const every = layers.flatMap(l => l.shapes);
  const glass = every.length ? unite(every) : { x: 0, y: 0, w: 1, h: 1 };
  const parts = [];
  const add = bytes => {
    parts.push(bytes);
    if (bytes.length & 3) parts.push(new Uint8Array(4 - (bytes.length & 3)));
  };
  const words = (...n) => add(new Uint8Array(new Int32Array(n).buffer));
  // The same dots of a pane, for the glass only.
  const inGlass = floats => {
    const out = new Float32Array(glass.w * glass.h * 3);
    for (let y = 0; y < glass.h; y++) {
      const p = ((glass.y + y) * width + glass.x) * 3;
      out.set(floats.subarray(p, p + glass.w * 3), y * glass.w * 3);
    }
    return toBytes(out);
  };
  // Everything with no segment on, which is all there is around the glass.
  const still = panes[0].add.slice();
  for (const p of panes.slice(1)) for (let i = 0; i < still.length; i++)
    still[i] = Math.min(1, still[i]) * p.multiply[i] + p.add[i];

  add(new TextEncoder().encode('GWPX'));
  words(1, width, height, glass.x, glass.y, glass.w, glass.h, layers.length, buttons.length, 0, 0);
  add(toBytes(still));
  add(inGlass(panes[0].add));
  layers.forEach((layer, k) => {
    words(layer.blend, layer.opacity, layer.shapes.length, 0);
    // The last number is where the core notes the place of the mask.
    for (const s of layer.shapes) words(s.segment, s.x - glass.x, s.y - glass.y, s.w, s.h, 0);
    for (const s of layer.shapes) add(s.mask);
    add(inGlass(panes[k + 1].multiply));
    add(inGlass(panes[k + 1].add));
    add(new Uint8Array(glass.w * glass.h));       // where the core works out how dark each dot is
  });
  for (const b of buttons) { words(b.port, b.mask, b.x, b.y, b.w, b.h); add(b.image); }
  let size = 0;
  for (const p of parts) size += p.length;
  const out = new Uint8Array(size);
  size = 0;
  for (const p of parts) { out.set(p, size); size += p.length; }
  return out;
}

// A picture from an artwork ZIP at a size, by the browser.
async function browserPicture(bytes, w, h) {
  const image = await createImageBitmap(new Blob([bytes]),
    { resizeWidth: w, resizeHeight: h, resizeQuality: 'high' });
  const canvas = new OffscreenCanvas(w, h), ctx = canvas.getContext('2d',
    { willReadFrequently: true });
  ctx.drawImage(image, 0, 0, w, h);
  image.close();
  return ctx.getImageData(0, 0, w, h).data;
}

// The picture for a game, as one of GW_VIEWS. program, drawings, across: from
// readGwGame (rom.js). artwork: the bytes of its artwork ZIP, or null. decode:
// for tests, which run outside a browser. Returns { bytes, artwork: whether it was used }.
export async function gwPicture({ program, drawings: texts, across }, artwork, choice,
    decode = browserPicture) {
  const chip = program.length === 1856 ? 'sm5a' : 'sm510';
  const drawings = texts.map(text => readDrawing(text, chip));
  if (choice !== 2 && artwork) {
    const entries = new Map(listZip(artwork).map(e => [e.name.toLowerCase(), e]));
    const lay = entries.get(GW_ARTWORK);
    if (!lay) throw new Error('That artwork ZIP has no default.lay.');
    const { elements, views } = readLayout(new TextDecoder().decode(await extract(artwork, lay)));
    const view = chooseView(views, choice === 1);
    if (view) {
      const picture = async (file, w, h) => {
        const e = entries.get(file.toLowerCase());
        return e ? decode(await extract(artwork, e), w, h) : null;
      };
      return { artwork: true, bytes: await makePicture({ drawings, view, elements, picture }) };
    }
  }
  return { artwork: false, bytes: await makePicture({ drawings, across, view: null }) };
}
