// The player's resampler and sound queue, with a made-up sound card:
// node tests/audio.mjs
// Every sample sent must be a real number within the input's range. One that
// isn't silences the browser's filters until the page is reloaded.
const { Audio } = await import('../player/js/audio.js');
const { AudioQueue } = await import('../player/js/audio-queue.js');

let failures = 0;
const check = (ok, label, got) => {
  console.log(`${ok ? 'ok  ' : 'FAIL'} ${label}${ok ? '' : ` (${got})`}`);
  if (!ok) failures++;
};

// A fixed sequence, so a failure can be repeated.
let seed = 1;
const random = () => (seed = seed * 48271 % 2147483647) / 2147483647;

// A steady level through the resampler: every sample must come out as that
// level, and as many as are due.
for (const [from, to] of [[48000, 48000], [44100, 44100], [32768, 48000], [48000, 44100],
    [65536, 48000],
    [48000, 96000]]) {
  let bad = 0, sent = 0, due = 0;
  for (let run = 0; run < 50; run++) {
    const audio = new Audio();
    audio.ctx = { state: 'running', sampleRate: to };
    audio.node = { port: { postMessage({ left, right }) {
      sent += left.length;
      for (let i = 0; i < left.length; i++)
        if (!(Math.abs(left[i] - 0.5) < 1e-6 && Math.abs(right[i] + 0.25) < 1e-6))
        bad++;
    } } };
    for (let i = 0; i < audio.past.length; i++) audio.past[i] = i & 1 ? -8192 : 16384;
    for (let frame = 0; frame < 1200; frame++) {
      const n = Math.round(from / 60) + frame % 3 - 1, block = new Int16Array(n * 2);
      for (let i = 0; i < n; i++) { block[i * 2] = 16384; block[i * 2 + 1] = -8192; }
      // The rate is nudged as the queue's level is reported: often to one of
      // its limits, where it stays for many frames.
      if (frame % 40 === 0)
        audio.ratioNudge = [0.995, 1, 1.005, 1 + (random() - 0.5) * 0.01][Math.floor(random() * 4)];
      audio.push(block, from);
      due += n * to / from;
    }
  }
  check(bad === 0, `${from} to ${to} Hz: every sample is right`, `${bad} wrong`);
  check(Math.abs(sent / due - 1) < 0.001, `${from} to ${to} Hz: as many samples as due`,
    sent / due);
}

// Tones must keep their strength and leave none of those that mirror them
// around the core's sample rate.
const tones = (from, to, hz, nudge = 1.002) => {
  const audio = new Audio(), out = [];
  audio.ctx = { state: 'running', sampleRate: to };
  audio.node = { port: { postMessage: m => out.push(...m.left) } };
  audio.ratioNudge = nudge;
  for (let f = 0, t = 0; f < 60; f++) {
    const n = Math.round(from / 60), block = new Int16Array(n * 2);
    for (let i = 0; i < n; i++, t++)
      block[i * 2] = Math.round(16384 * Math.sin(2 * Math.PI * hz * t / from));
    audio.push(block, from);
  }
  const s = out.slice(-16384);
  const db = h => {
    let re = 0, im = 0;
    s.forEach((v, i) => {
      const w = 0.5 - 0.5 * Math.cos(2 * Math.PI * i / s.length), p = 2 * Math.PI * h * i / to;
      re += v * w * Math.cos(p);
      im += v * w * Math.sin(p);
    });
    return 20 * Math.log10(Math.hypot(re, im) * 8 / s.length);
  };
  return [hz, from - hz, from + hz, 2 * from - hz].map(h => h / nudge)
    .map(h => db(Math.abs(h - Math.round(h / to) * to)));
};
for (const [from, to] of [[32000, 48000], [44100, 48000], [48000, 48000], [48000, 44100],
    [32000, 44100],
    [48000, 96000]]) {
  const bad = [1000, 5000, 10000,
    14000].map(hz => [hz, ...tones(from, to, hz).map(d => +d.toFixed(1))])
    .filter(([, near, ...others]) => Math.abs(near) > 0.5 || others.some(d => d > -60));
  check(!bad.length, `${from} to ${to} Hz: tones keep their strength and bring no false ones`,
    bad.join(' / '));
}
{
  const [lost] = tones(48000, 32000, 20000);
  check(lost < -50, '48000 to 32000 Hz: a tone too high for the device is left out', lost);
}

// The queue: what goes in comes out, and running dry, clearing and starting
// again never jump.
{
  const reports = [], q = new AudioQueue(48000, m => reports.push(m)), out = [];
  const play = n => { for (; n > 0; n--) {
    const L = new Float32Array(128), R = new Float32Array(128);
    q.fill(L, R);
    out.push(...L);
    if (L.some((v, i) => v !== -R[i])) failures++;
  } };
  let t = 0;
  const send = n => {
    const l = new Float32Array(n), r = new Float32Array(n);
    for (let i = 0; i < n; i++, t++) { l[i] = 0.5 * Math.sin(t * 0.02) + 0.4; r[i] = -l[i]; }
    q.receive({ type: 'samples', left: l, right: r });
  };
  send(2000); play(10);
  check(Math.abs(out[1000] - (0.5 * Math.sin(20) + 0.4)) < 1e-6,
    'The queue plays what it was sent', out[1000]);
  play(10);
  send(100);
  play(3);
  send(3000);
  play(10);
  q.receive({ type: 'clear' });
  play(1);
  send(3000);
  play(5);
  const jump = Math.max(...out.map((v, i) => Math.abs(v - (out[i - 1] ?? 0))));
  check(jump < 0.05, 'It never jumps when it runs dry, is cleared or starts again', jump);
  check(q.underruns === 9 && reports.at(-1).underruns > 0, 'It counts how often it ran dry',
    q.underruns);
  send(60000);
  check(q.count === q.capacity, 'It keeps the newest half second', q.count);
  const from = out.length;
  play(10);
  check(q.count < 48000 * 0.08, 'Too much waiting is skipped, so sound is not late', q.count);
  const skip = Math.max(...out.slice(from).map((v, i) => Math.abs(v - out[from + i - 1])));
  check(skip < 0.05, 'and that does not click', skip);
}
process.exit(failures ? 1 : 0);
