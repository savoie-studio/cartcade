// audio.js — resamples core audio to the device rate and plays it through
// an AudioWorklet, then through the audio filters and volume.
import { AudioQueue } from './audio-queue.js';

// The audio filters to choose from: the lowest and highest tones each lets
// through, in Hz.
export const AUDIO_FILTERS = {
  off: { label: 'Off', highpass: 10, lowpass: 22000 },
  soft: { label: 'Soft (trim harsh highs)', highpass: 10, lowpass: 12000 },
  warm: { label: 'Warm (TV speaker)', highpass: 40, lowpass: 6000 },
  handheld: { label: 'Handheld speaker', highpass: 400, lowpass: 4500 },
};

const TARGET_SECONDS = 0.06; // aim to keep about 60 ms queued

// Turning the core's sample rate into the device's: each sample sent is a
// weighted sum of the TAPS around its place, the weights a sinc under a
// Kaiser window. They are worked out for PHASES places between two samples,
// and in between lie on a straight line.
const TAPS = 48, PHASES = 256, KAISER = 5.65;
function makeWeights(from, to) {
  // The Bessel function a Kaiser window is made with, summed until what is left
  // no longer counts.
  const bessel = x => {
    let sum = 1, term = 1;
    for (let k = 1; term > 1e-10 * sum; k++) sum += term *= (x / 2 / k) ** 2;
    return sum;
  };
  const cut = Math.min(1, to / from);       // going down, tones the device can't hold are left out
  const w = new Float32Array((PHASES + 1) * TAPS);
  for (let p = 0; p <= PHASES; p++) {
    const row = w.subarray(p * TAPS, (p + 1) * TAPS);
    let sum = 0;
    for (let i = 0; i < TAPS; i++) {
      const x = i - (TAPS / 2 - 1) - p / PHASES, edge = Math.max(0, 1 - (x / (TAPS / 2)) ** 2);
      sum += row[i] = (x ? Math.sin(Math.PI * x * cut) / (Math.PI * x)
        : cut) * bessel(KAISER * Math.sqrt(edge));
    }
    for (let i = 0; i < TAPS; i++) row[i] /= sum;     // a steady level stays exactly as it is
  }
  return w;
}

// Stands in for the 'emu-output' worklet, on the main thread: the same
// queue, and a port that takes and sends the same messages.
function fallbackNode(ctx) {
  const node = ctx.createScriptProcessor(1024, 0, 2);
  const port = { onmessage: null, postMessage: m => queue.receive(m) };
  const queue = new AudioQueue(ctx.sampleRate, data => port.onmessage?.({ data }));
  node.onaudioprocess = ({ outputBuffer: out }) =>
    queue.fill(out.getChannelData(0), out.getChannelData(1));
  node.port = port;
  return node;
}

// The player's sound. push() takes each frame's samples; from there they go
// through the queue, the two filters and the volume to the speakers.
export class Audio {
  constructor() {
    this.ctx = null;
    this.ready = null;
    this.volume = 0.8;
    this.muted = false;
    this.filter = 'off';
    this.ratioNudge = 1;
    this.pos = 0;                              // read position carried between frames
    this.past = new Float32Array((TAPS - 1) * 2);   // the last samples of the frames before
    this.rates = '';                           // what the weights were made for
    this.underruns = 0;
  }

  // Must be called from a user gesture (click or key press) the first time.
  start() {
    if (!this.ready) {
      this.ready = (async () => {
        const ctx = new AudioContext({ latencyHint: 'interactive' });
        let node;
        try {
          await ctx.audioWorklet.addModule(new URL('./audio-worklet.js', import.meta.url));
          node = new AudioWorkletNode(ctx, 'emu-output',
            { numberOfInputs: 0, outputChannelCount: [2] });
        } catch {
          // Some pages can't load a worklet (Chrome refuses one from a blob
          // on a file:// page, as in the single-file player), so play from
          // the main thread instead, with the same buffer and messages.
          node = fallbackNode(ctx);
        }
        const highpass = ctx.createBiquadFilter();
        highpass.type = 'highpass';
        const lowpass = ctx.createBiquadFilter();
        lowpass.type = 'lowpass';
        const gain = ctx.createGain();
        // Start values are set directly: gliding there from the default
        // (350 Hz) makes Chrome warn about an unstable filter.
        const f = AUDIO_FILTERS[this.filter];
        highpass.frequency.value = f.highpass;
        lowpass.frequency.value = Math.min(f.lowpass, ctx.sampleRate / 2 - 100);
        node.connect(highpass).connect(lowpass).connect(gain).connect(ctx.destination);
        node.port.onmessage = ev => this.#level(ev.data);
        Object.assign(this, { ctx, node, highpass, lowpass, gain });
        this.#applyFilter(true);
        this.#applyVolume();
      })().catch(err => { this.ready = null; throw err; });
    }
    return this.ready.then(() => this.ctx.resume());
  }

  // The sound for a recording: as it is heard, but whatever the volume is. Give
  // it back with unshare.
  share() {
    if (!this.ctx) return null;
    const out = this.ctx.createMediaStreamDestination();
    this.lowpass.connect(out);
    return out;
  }
  unshare(out) { if (out) this.lowpass.disconnect(out); }

  get running() { return this.ctx?.state === 'running'; }

  suspend() { this.ctx?.suspend(); }
  resume() { if (this.ctx) this.ctx.resume(); }

  // Forgets the sound still waiting, when a game starts or its time jumps.
  clear() {
    this.node?.port.postMessage({ type: 'clear' });
    this.pos = 0;
    this.past.fill(0);
  }

  setVolume(v) { this.volume = v; this.#applyVolume(); }
  setMuted(m) { this.muted = m; this.#applyVolume(); }
  setFilter(name) { this.filter = AUDIO_FILTERS[name] ? name : 'off'; this.#applyFilter(); }

  // Volume and filters glide to a new setting, as a jump would click.
  #applyVolume() {
    if (this.gain)
      this.gain.gain.setTargetAtTime(this.muted ? 0 : this.volume, this.ctx.currentTime, 0.01);
  }

  #applyFilter(initial = false) {
    if (!this.ctx || initial) return;
    const f = AUDIO_FILTERS[this.filter];
    const t = this.ctx.currentTime;
    this.highpass.frequency.setTargetAtTime(f.highpass, t, 0.01);
    this.lowpass.frequency.setTargetAtTime(Math.min(f.lowpass, this.ctx.sampleRate / 2 - 100), t,
      0.01);
  }

  // Keep the queue near its target by resampling up to 0.5% faster or
  // slower, so the emulator's timing and the sound card's clock never drift
  // (the frame loop may run a game up to 0.5% off its own rate, locked to
  // the display).
  #level({ buffered, underruns }) {
    this.underruns = underruns;
    const target = this.ctx.sampleRate * TARGET_SECONDS;
    const error = (buffered - target) / target;
    this.ratioNudge = 1 - Math.max(-0.005, Math.min(0.005, error * 0.02));
  }

  // samples: interleaved stereo Int16Array at srcRate.
  push(samples, srcRate) {
    if (!this.running || !samples.length) return;
    const n = samples.length / 2, to = this.ctx.sampleRate;
    if (this.rates !== `${srcRate}:${to}`) {
      this.rates = `${srcRate}:${to}`;
      this.weights = makeWeights(srcRate, to);
    }
    const step = srcRate / to / this.ratioNudge, w = this.weights;
    // The earlier samples, then these. Position p takes the TAPS from p on,
    // so every position below n can be worked out; what is left over
    // (0 <= pos < step) is carried on.
    const input = new Float32Array(this.past.length + samples.length);
    input.set(this.past);
    input.set(samples, this.past.length);
    const count = Math.max(0, Math.ceil((n - this.pos) / step));
    const left = new Float32Array(count), right = new Float32Array(count);
    let pos = this.pos;
    for (let i = 0; i < count; i++, pos += step) {
      // Rounding can carry the last position just past the block; reading
      // outside it would give NaN, which silences the filters for good.
      const k = Math.min(Math.floor(pos), n - 1), place = Math.min(pos - k, 1) * PHASES;
      const phase = Math.min(Math.floor(place), PHASES - 1), f = place - phase;
      let l = 0, r = 0;
      for (let t = 0, a = phase * TAPS, b = k * 2; t < TAPS; t++, a++, b += 2) {
        const c = w[a] + (w[a + TAPS] - w[a]) * f;
        l += input[b] * c;
        r += input[b + 1] * c;
      }
      left[i] = l / 32768;
      right[i] = r / 32768;
    }
    this.pos = Math.max(0, pos - n);          // likewise just short of it
    this.past = input.slice(-this.past.length);
    this.node.port.postMessage({ type: 'samples', left, right }, [left.buffer, right.buffer]);
  }
}
