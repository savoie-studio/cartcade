// audio-worklet.js: plays the samples the main thread sends, on the
// browser's sound thread.
import { AudioQueue } from './audio-queue.js';

registerProcessor('emu-output', class extends AudioWorkletProcessor {
  constructor() {
    super();
    this.queue = new AudioQueue(sampleRate, m => this.port.postMessage(m));
    this.port.onmessage = ev => this.queue.receive(ev.data);
  }
  process(_inputs, [out]) {
    this.queue.fill(out[0], out[1] || out[0]);
    return true;
  }
});
