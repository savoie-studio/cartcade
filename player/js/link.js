// link.js — a link cable between two consoles: two instances of one core.
//
// A console may only run ahead of the other as far as nothing sent meanwhile
// could reach it. So the two take turns, a small part of a frame each, and
// when the one that clocks a transfer has shifted its last bit, the other is
// brought up to that moment and the data changes places. Nothing here depends
// on the computer's speed: the same buttons always give the same game.
// docs/CORE_INTERFACE.md describes the core's side (emu_link_*).

const ENDED = 1, DUE = 2;                       // what a turn can end with
// The picture: pixels between the two games, and under each for its line; and
// colors, 0xAABBGGRR.
const GAP = 8, BAR = 4, AROUND = 0xFF181410, MARK = 0xFFFFB46E;

export class LinkCable {
  // `first` is the game the player had open; its frames are the pair's.
  constructor(first, second) {
    this.cores = [first, second];
    this.due = [false, false];
    this.lines = [0, 0];
    // An e-Reader is always the second on the cable, whichever was open.
    const turned = first.extras().cards && !second.extras().cards;
    this.cores.forEach((core, i) => core.linkPlug(turned ? 2 - i : i + 1));
    this.pictures = [null, copyOf(second.video())];    // the first's is always at hand
    this.sounds = [[], []];
  }

  // Both games go on alone. Only between frames.
  unplug() { this.cores.forEach(core => core.linkPlug(0)); }

  // Runs both for one frame of the first. The second's frames begin and end
  // at other moments, so its last whole picture is copied, and it may finish
  // none or two.
  runFrame() {
    this.sounds = [[], []];
    for (;;) {
      if (this.#exchange()) continue;
      const [a, b] = this.cores.map(core => core.linkTime());
      const first = !this.due[0] && (this.due[1] || (a - b | 0) <= 0);
      if (this.#turn(first ? 0 : 1, first ? b - a | 0 : a - b | 0) && first) break;
    }
    // A transfer can be due in the same moment as the frame ends.
    while (this.due[0]) if (!this.#exchange()) this.#turn(1, this.#gap(0));
  }

  // How far the other console is behind this one.
  #gap(of) { return this.cores[of].linkTime() - this.cores[1 - of].linkTime() | 0; }

  // Both pictures in one frame for video.js, next to each other or one above
  // the other, with a line under the one the player controls.
  picture(controlled, stacked) {
    const shots = [this.cores[0].video(), this.pictures[1]];
    const w = Math.max(shots[0].width, shots[1].width);
    const h = Math.max(shots[0].height, shots[1].height) + BAR;
    const width = stacked ? w : 2 * w + GAP, height = stacked ? 2 * h + GAP : h;
    if (this.canvas?.width !== width || this.canvas.height !== height)
      this.canvas = { width, height, pitch: width * 4, interlaced: false,
        data: new Uint8Array(width * height * 4) };
    const pixels = new Uint32Array(this.canvas.data.buffer);
    pixels.fill(AROUND);
    shots.forEach((shot, i) => {
      const left = (stacked ? 0 : i * (w + GAP)) + (w - shot.width >> 1);
      const top = (stacked ? i * (h + GAP) : 0) + (h - BAR - shot.height >> 1);
      for (let y = 0; y < shot.height; y++)
        this.canvas.data.set(shot.data.subarray(y * shot.pitch, y * shot.pitch + shot.width * 4),
          ((top + y) * width + left) * 4);
      if (i !== controlled) return;
      for (let y = shot.height + 2; y < shot.height + BAR; y++)
        pixels.fill(MARK, (top + y) * width + left, (top + y) * width + left + shot.width);
    });
    return this.canvas;
  }

  // One console's turn: up to the other, and a slice further unless the other
  // waits for it. Returns whether that ended a frame.
  #turn(which, behind) {
    const core = this.cores[which], other = this.cores[1 - which];
    const slice = this.due[1 - which] ? 0 : Math.min(core.linkSlice(), other.linkSlice());
    const how = core.linkRun(Math.max(1, behind + slice));
    this.due[which] = !!(how & DUE);
    const lines = core.linkLines();
    if (lines !== this.lines[which]) other.linkSee(this.lines[which] = lines);
    if (!(how & ENDED)) return false;
    if (which) this.pictures[1] = copyOf(core.video());
    this.sounds[which].push(core.audio().slice());
    return true;
  }

  // Swaps the data of a finished transfer, once the other console has come as
  // far. Returns whether there was one.
  #exchange() {
    const from = [0, 1].find(i => this.due[i] && this.#gap(i) <= 0);
    if (from === undefined) return false;
    const sender = this.cores[from], other = this.cores[1 - from];
    sender.linkFinish(other.linkAnswer(sender.linkBits(), sender.linkSent()));
    this.due[from] = false;
    for (const i of [0, 1]) {
      const lines = this.cores[i].linkLines();
      if (lines !== this.lines[i]) this.cores[1 - i].linkSee(this.lines[i] = lines);
    }
    return true;
  }
}

const copyOf = frame => ({ ...frame, data: frame.data.slice() });
