// audio-queue.js: the sound waiting to be played, in a ring buffer. Shared
// by the worklet and the main thread's stand-in for it (see audio.js).
// It imports nothing: build_single_player.mjs packs it into the worklet.

// How long sound takes to fade in, or to sink away.
const FADE_SECONDS = 0.004;
// After a hiccup more can be waiting than needed, and all sound would come
// that much late. Past the limit, what is too much is skipped at once;
// audio.js evens out the rest.
const LIMIT_SECONDS = 0.15, KEEP_SECONDS = 0.06;

export class AudioQueue {
  // send(message) gets { type: 'level', buffered,
  // underruns } 20 times a second.
  constructor(rate, send) {
    this.rate = rate;
    this.send = send;
    this.capacity = Math.ceil(rate * 0.5);   // half a second
    this.left = new Float32Array(this.capacity);
    this.right = new Float32Array(this.capacity);
    this.read = 0;
    this.count = 0;
    this.underruns = 0;
    this.sinceReport = 0;
    // When the sound runs out, or starts again, a jump to or from silence
    // would click: the last level sinks away, and new sound fades in.
    this.fade = Math.round(rate * FADE_SECONDS);
    this.gain = 0;                           // of new sound, in steps of 1 / fade
    this.lastL = this.lastR = 0;             // what was played last
    this.fromL = this.fromR = 0;             // where the fade in began
  }

  // A message from the main thread: new samples, or an order to forget the old.
  receive(m) {
    if (m.type === 'samples') this.push(m.left, m.right);
    else if (m.type === 'clear') { this.read = this.count = this.gain = 0; }
  }

  // Adds samples behind those waiting; when full, the oldest make room.
  push(l, r) {
    const n = l.length, over = this.count + n - this.capacity;
    // drop the oldest
    if (over > 0) { this.read = (this.read + over) % this.capacity; this.count -= over; }
    let w = (this.read + this.count) % this.capacity;
    for (let i = 0; i < n; i++) {
      this.left[w] = l[i];
      this.right[w] = r[i];
      if (++w === this.capacity) w = 0;
    }
    this.count += n;
  }

  // Fills one block for the sound card, which asks every few milliseconds.
  fill(L, R) {
    if (this.count > this.rate * LIMIT_SECONDS) {
      const skip = this.count - Math.round(this.rate * KEEP_SECONDS);
      this.read = (this.read + skip) % this.capacity;
      this.count -= skip;
      this.gain = 0;                         // glide from the last level to the new
    }
    const n = L.length, take = Math.min(n, this.count), sink = 1 - 5 / this.fade;
    for (let i = 0; i < take; i++) {
      let l = this.left[this.read], r = this.right[this.read];
      if (++this.read === this.capacity) this.read = 0;
      if (this.gain < this.fade) {
        if (!this.gain) { this.fromL = this.lastL; this.fromR = this.lastR; }
        const g = ++this.gain / this.fade;
        l = this.fromL + (l - this.fromL) * g;
        r = this.fromR + (r - this.fromR) * g;
      }
      L[i] = this.lastL = l;
      R[i] = this.lastR = r;
    }
    if (take < n) { this.underruns++; this.gain = 0; }
    for (let i = take; i < n; i++) {
      L[i] = this.lastL *= sink;
      R[i] = this.lastR *= sink;
    }
    this.count -= take;
    this.sinceReport += n;
    if (this.sinceReport >= this.rate / 20) {
      this.sinceReport = 0;
      this.send({ type: 'level', buffered: this.count, underruns: this.underruns });
    }
  }
}
