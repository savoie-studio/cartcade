// capture.js — pictures and clips of the game, as files. Nothing is kept in
// the browser: a clip goes straight to a file on the disk where the browser
// can do that, and otherwise is downloaded once it ends.

// What a clip can be recorded as, best first. MP4 plays in most programs.
const CLIP_TYPES = [
  { mime: 'video/mp4;codecs=avc1.64002A,mp4a.40.2', type: 'video/mp4', ext: 'mp4' },
  { mime: 'video/mp4', type: 'video/mp4', ext: 'mp4' },
  { mime: 'video/webm;codecs=vp9,opus', type: 'video/webm', ext: 'webm' },
  { mime: 'video/webm', type: 'video/webm', ext: 'webm' },
];
export const clipType = () => (typeof MediaRecorder === 'function'
  && HTMLCanvasElement.prototype.captureStream
  && CLIP_TYPES.find(t => MediaRecorder.isTypeSupported(t.mime))) || null;
// Whether a clip can go to the disk as it is made.
export const canStream = typeof showSaveFilePicker === 'function';

// The size of a clip for a picture of w x h: even, as video needs, and no
// larger than MP4 players are sure to take.
const MOST_W = 1920, MOST_H = 1080, LEAST_H = 480;
export function clipSize(w, h) {
  const scale = Math.min(MOST_W / w, MOST_H / h, Math.max(1, LEAST_H / h));
  const even = v => Math.max(2, Math.round(v * scale / 2) * 2);
  return { w: even(w), h: even(h) };
}

// "Kirby 2026-12-28 10.15.30.png": no characters a disk refuses.
export function captureName(title, ext, now = new Date()) {
  const two = n => String(n).padStart(2, '0');
  const day = [now.getFullYear(), two(now.getMonth() + 1), two(now.getDate())].join('-');
  const time = [now.getHours(), now.getMinutes(), now.getSeconds()].map(two).join('.');
  return `${title.replace(/[\\/:*?"<>|\x00-\x1f]/g, '_').trim() || 'Game'} ${day} ${time}.${ext}`;
}

// The picture as it is shown, as a PNG. picture: { canvas, x, y, w, h }, from
// Video.place(), just drawn.
export function screenshot(picture) {
  const { canvas, x, y, w, h } = picture, copy = document.createElement('canvas');
  copy.width = w;
  copy.height = h;
  copy.getContext('2d').drawImage(canvas, x, y, w, h, 0, 0, w, h);
  return new Promise((done, fail) => copy.toBlob(blob =>
    (blob ? done(blob) : fail(new Error('The picture could not be made.'))), 'image/png'));
}

// A clip being recorded. The caller gives it every picture shown (add), says
// when the game is paused (pause), and ends it with stop.
export class Clip {
  // picture: as for screenshot; it sets the clip's size. sound: a MediaStream,
  // or null. file: where to write it (a FileSystemWritableFileStream), or null
  // to keep it in memory. onError: told if the recording fails by itself.
  constructor(picture, sound, file, onError) {
    this.type = clipType();
    this.file = file;
    this.parts = [];                       // without a file
    this.bytes = 0;
    this.writes = Promise.resolve();       // each piece after the one before
    this.error = null;
    this.ms = 0;                           // recorded so far, up to `since`
    this.since = performance.now();
    const { w, h } = clipSize(picture.w, picture.h);
    this.canvas = Object.assign(document.createElement('canvas'), { width: w, height: h });
    this.ctx = this.canvas.getContext('2d', { alpha: false });
    this.add(picture);
    const stream = this.canvas.captureStream();
    for (const track of sound?.getAudioTracks() ?? []) stream.addTrack(track);
    this.recorder = new MediaRecorder(stream, { mimeType: this.type.mime,
      videoBitsPerSecond: Math.max(4e6, Math.min(16e6, w * h * 9)), audioBitsPerSecond: 192000 });
    this.recorder.ondataavailable = ev => this.#keep(ev.data);
    this.ended = new Promise(done => { this.recorder.onstop = done; });
    this.recorder.onerror = ev => {
      this.error ??= ev.error ?? new Error('The browser stopped recording.');
      onError(this.error);
    };
    this.onError = onError;
    this.recorder.start(1000);             // a piece every second
  }

  get seconds() {
    return (this.ms + (this.recorder.state === 'recording' ? performance.now() - this.since : 0))
      / 1000;
  }

  // Adds the picture shown, with black around it if its shape has changed.
  add({ canvas, x, y, w, h }) {
    const { width: cw, height: ch } = this.canvas, scale = Math.min(cw / w, ch / h);
    const dw = Math.round(w * scale), dh = Math.round(h * scale);
    this.ctx.fillRect(0, 0, cw, ch);
    this.ctx.drawImage(canvas, x, y, w, h, (cw - dw) >> 1, (ch - dh) >> 1, dw, dh);
  }

  pause(on) {
    const { recorder } = this;
    if (on && recorder.state === 'recording') {
      this.ms = this.seconds * 1000;
      recorder.pause();
    } else if (!on && recorder.state === 'paused') {
      this.since = performance.now();
      recorder.resume();
    }
  }

  // Ends it. Returns the clip as a Blob, or null if it is in its file. Throws if
  // it couldn't all be kept.
  async stop() {
    if (this.recorder.state !== 'inactive') this.recorder.stop();
    await this.ended;
    for (const track of this.recorder.stream.getTracks()) track.stop();
    await this.writes;
    if (this.file) {
      // What was written before an error still makes a clip.
      try { await this.file.close(); } catch (err) { this.error ??= err; }
      if (this.error) throw this.error;
      return null;
    }
    if (this.error && !this.bytes) throw this.error;
    return new Blob(this.parts, { type: this.type.type });
  }

  #keep(piece) {
    if (!piece.size) return;
    this.bytes += piece.size;
    if (!this.file) { this.parts.push(piece); return; }
    this.writes = this.writes.then(() => (this.error ? null : this.file.write(piece)))
      .catch(err => { this.error = err; this.onError(err); });
  }
}
