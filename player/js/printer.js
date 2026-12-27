// printer.js — the Game Boy Printer, at the other end of the link cable.
//
// The game sends packets: $88 $33, a command, whether the data is packed, its
// length, the data and a checksum. The printer answers 0 to all of it, then
// $81 ("here") and its status to the two empty bytes that follow. A picture
// comes in packets of two rows of 20 tiles, and prints with a command of its
// own. From Pan Docs ("Game Boy Printer"); docs/CORE_INTERFACE.md describes
// the core's side of the cable (emu_link_*).

const START = 1, PRINT = 2, DATA = 4, STOP = 8;                 // commands
const BAD_SUM = 1, PRINTING = 2, FULL = 4, READY = 8;           // the status bits
const WIDTH = 160, ROW = 40, MEMORY = 8192;     // dots; bytes to a line of dots; its RAM
const FRAME = 70224;                            // dots of time in a frame
// Our choices: how much paper a margin's unit is, in dots, and how long
// printing takes, in frames: long enough for games to see it, but quick.
const FEED = 8, paceOf = lines => 30 + (lines >> 1);
const PATIENCE = 7;             // frames (a tenth of a second) until a broken-off packet is dropped
const MOST = 100;               // pieces of paper kept

export class Printer {
  // `printed` is called with the piece of paper that is new or has grown.
  constructor(core, printed) {
    this.core = core;
    this.printed = printed;
    this.papers = [];           // { height, dots, open }: dots are 0 white to 3 black
    this.data = [];
    this.status = this.busy = this.quiet = 0;
    this.packet = [];
    core.linkPlug(1);
  }

  // Only between frames.
  unplug() { this.core.linkPlug(0); }

  // Runs the game for a frame, taking and answering what it sends.
  runFrame() {
    if (this.busy && !--this.busy) this.status = FULL;          // done
    if (++this.quiet > PATIENCE) this.packet = [];
    for (;;) {
      const how = this.core.linkRun(FRAME);
      if (how & 2) this.core.linkFinish(this.byte(this.core.linkSent()));
      if (how & 1) return;
    }
  }

  // Takes a byte. Returns the one that goes back in the same moment.
  byte(value) {
    const p = this.packet, at = p.length;
    this.quiet = 0;
    if (at === 0 && value !== 0x88) return 0;
    if (at === 1 && value !== 0x33) { this.packet = value === 0x88 ? [0x88] : []; return 0; }
    p.push(value);
    if (at < 6) return 0;
    const end = 8 + (p[4] | p[5] << 8);                         // where the checksum stops
    if (at < end) return 0;
    if (at === end) return 0x81;
    this.packet = [];
    return this.#obey(p, end);
  }

  // A whole packet is here. Returns the status, which is the one from before
  // the command, but for a start.
  #obey(p, end) {
    const sum = p.slice(2, end - 2).reduce((a, b) => a + b, 0) & 0xFFFF;
    if (sum !== (p[end - 2] | p[end - 1] << 8)) return this.status | BAD_SUM;
    const data = p[3] & 1 ? unpack(p.slice(6, end - 2)) : p.slice(6, end - 2);
    if (p[2] === START) {
      this.data = [];
      this.status = this.busy = 0;
    }
    const before = this.status;
    if (p[2] === DATA && data.length) {
      if (this.data.length + data.length <= MEMORY) this.data.push(...data);
      this.status = this.status & PRINTING | READY;
    } else if (p[2] === PRINT) this.#print(data);
    else if (p[2] === STOP) this.status = this.busy = 0;
    return before;
  }

  // What is in its memory goes on paper, after what was printed before if no
  // paper was fed in between.
  #print([sheets, margins, palette]) {
    const lines = Math.floor(this.data.length / 640) * 16;
    if (!sheets || !lines) return;              // paper feed only
    const above = (margins >> 4) * FEED, below = (margins & 15) * FEED;
    const dots = new Uint8Array(WIDTH * (above + lines + below));
    const shades = palette || 0xE4;             // 0: some games leave it out
    for (let y = 0; y < lines; y++)
      for (let x = 0; x < WIDTH; x++) {
        const at = (y >> 3) * ROW * 8 + (x >> 3) * 16 + (y & 7) * 2, bit = 7 - (x & 7);
        const color = this.data[at] >> bit & 1 | (this.data[at + 1] >> bit & 1) << 1;
        dots[(above + y) * WIDTH + x] = shades >> color * 2 & 3;
      }
    let paper = this.papers.at(-1);
    if (paper?.open && !above) {
      const longer = new Uint8Array(paper.dots.length + dots.length);
      longer.set(paper.dots);
      longer.set(dots, paper.dots.length);
      paper.dots = longer;
    } else {
      paper = { dots };
      this.papers = [...this.papers.slice(1 - MOST), paper];
    }
    paper.height = paper.dots.length / WIDTH;
    paper.open = !below;
    this.data = [];
    this.status = PRINTING | FULL;
    this.busy = paceOf(lines);
    this.printed(paper);
  }
}

// Packed data: a byte of $80 or more says how often the next one comes (less
// $7E); one below it, that this many and one more follow as they are.
function unpack(from) {
  const to = [];
  for (let i = 0; i < from.length;) {
    const n = from[i++];
    if (n & 0x80) to.push(...Array(n - 0x7E).fill(from[i++] ?? 0));
    else { to.push(...from.slice(i, i + n + 1)); i += n + 1; }
  }
  return to;
}

// Draws a piece of paper on a canvas, each dot `size` pixels wide.
export function drawPaper(paper, canvas, size = 1) {
  const width = WIDTH * size, height = paper.height * size;
  canvas.width = width;
  canvas.height = height;
  const context = canvas.getContext('2d'), image = context.createImageData(width, height);
  const pixels = new Uint32Array(image.data.buffer);
  for (let y = 0; y < height; y++)
    for (let x = 0; x < width; x++) {
      const dot = paper.dots[Math.floor(y / size) * WIDTH + Math.floor(x / size)];
      pixels[y * width + x] = (0xFF000000 | (3 - dot) * 0x555555) >>> 0;
    }
  context.putImageData(image, 0, 0);
}
