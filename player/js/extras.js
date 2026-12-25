// extras.js — the unusual hardware inside some cartridges: tilt and gyro
// sensors, a rumble motor, a light sensor and the Game Boy Camera. Each
// core says which a game has (Core.extras()).

// Which way the console is tilted, from the I J K L keys, a controller's
// right stick, or the mouse over the picture: { x, y } from -1 to 1, right
// and down positive.
const DEAD_ZONE = 0.15;
export function readTilt(keys, pads, mouse) {
  let x = 0, y = 0;
  if (keys.has('KeyL')) x += 1;
  if (keys.has('KeyJ')) x -= 1;
  if (keys.has('KeyK')) y += 1;
  if (keys.has('KeyI')) y -= 1;
  if (x && y) { x *= Math.SQRT1_2; y *= Math.SQRT1_2; }
  const stick = v => Math.abs(v ?? 0) > DEAD_ZONE ? v : 0;
  if (!x && !y && pads[0]?.axes.length >= 4) {
    x = stick(pads[0].axes[2]);
    y = stick(pads[0].axes[3]);
  }
  if (!x && !y && mouse) { x = mouse.x; y = mouse.y; }
  return { x: Math.max(-1, Math.min(1, x)), y: Math.max(-1, Math.min(1, y)) };
}

// Runs one controller's motors, while the game keeps its own running.
export class Rumble {
  constructor() { this.until = 0; }
  // level: 0 to 255, for the frames just run.
  drive(pad, level, now) {
    const motor = pad?.vibrationActuator;
    if (!motor?.playEffect) return;
    if (!level) { if (this.until > now) this.stop(pad); return; }
    if (now < this.until - 40) return;            // still running from last time
    this.until = now + 120;
    const strength = Math.min(1, 0.35 + level / 255 * 0.65);
    motor.playEffect('dual-rumble', { duration: 120,
        strongMagnitude: strength, weakMagnitude: strength * 0.6 })
        ?.catch?.(() => {});
  }
  stop(pad) {
    this.until = 0;
    pad?.vibrationActuator?.reset?.()?.catch?.(() => {});
  }
}

// What the Game Boy Camera sees: a picture file or a webcam. Only the page
// uses it; it goes nowhere but into the game.
export class CameraFeed {
  #source = null; #stream = null;
  #canvas = null;
  get kind() { return this.#stream ? 'webcam' : this.#source ? 'picture' : null; }

  async usePicture(file) {
    let picture;
    try { picture = await createImageBitmap(file); }
    catch { throw new Error(`${file.name} isn't a picture this browser can read.`); }
    this.stop();
    this.#source = picture;
  }

  async useWebcam() {
    if (!navigator.mediaDevices?.getUserMedia)
      throw new Error('This browser gives this page no webcam. A picture file works instead.');
    let stream;
    try { stream = await navigator.mediaDevices.getUserMedia({
        video: { width: 320, height: 240 }, audio: false }); }
    catch (err) {
      throw new Error(err.name === 'NotAllowedError' ? 'The webcam was not allowed. A picture ' +
        'file works instead.' : 'No webcam could be used: ' + err.message);
    }
    this.stop();
    const v = document.createElement('video');
    v.muted = true; v.playsInline = true; v.srcObject = stream;
    this.#stream = stream;
    this.#source = v;
    await v.play();
  }

  stop() {
    this.#stream?.getTracks().forEach(t => t.stop());
    this.#source?.close?.();
    this.#stream = this.#source = null;
  }

  // Writes the picture, cut to fit, as shades of gray.
  fill(gray, width, height) {
    const s = this.#source;
    if (!s) { gray.fill(0); return; }
    const w = s.videoWidth ?? s.width, h = s.videoHeight ?? s.height;
    if (!w || !h) return;
    if (!this.#canvas) {
      this.#canvas = document.createElement('canvas');
      this.#canvas.width = width; this.#canvas.height = height;
    }
    const c = this.#canvas.getContext('2d', { willReadFrequently: true });
    const scale = Math.max(width / w, height / h), dw = w * scale, dh = h * scale;
    c.fillStyle = '#fff';
    c.fillRect(0, 0, width, height);
    c.drawImage(s, (width - dw) / 2, (height - dh) / 2, dw, dh);
    const px = c.getImageData(0, 0, width, height).data;
    // Brightness as the eye weighs red, green and blue, in parts of 256.
    for (let i = 0; i < width * height; i++)
      gray[i] = (px[i * 4] * 77 + px[i * 4 + 1] * 151 + px[i * 4 + 2] * 28) >> 8;
  }
}
