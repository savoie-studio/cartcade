// A key tapped between two frames must reach the game, for one frame.
// node tests/input_taps.mjs
globalThis.window = new EventTarget();
globalThis.HTMLElement = class {};
Object.defineProperty(globalThis, 'navigator',
  { value: { getGamepads: () => [] }, configurable: true });
const { Input } = await import('../player/js/input.js');
const input = new Input({}, () => {});
input.active = input.hotkeysOn = true;
// Key events as a browser sends them, and the key a button has by default.
const send = (type, code) =>
  window.dispatchEvent(Object.assign(new Event(type, { cancelable: true }), { code }));
const code = (system, name) =>
  input.mappingFor('keyboard', system)[name].find(b => b.startsWith('key:')).slice(4);
const A = code('nes', 'A'), poll = () => input.poll('nes', 2)[0];
let failures = 0;
const ok = (name, good) => {
  console.log(`${good ? 'ok  ' : 'FAIL'} ${name}`);
  if (!good) failures++;
};
ok('nothing pressed', poll() === 0);
send('keydown', A); send('keyup', A);
ok('a tap counts for one frame', poll() !== 0 && poll() === 0);
send('keydown', A);
ok('a held key stays', poll() !== 0 && poll() !== 0 && poll() !== 0);
send('keyup', A);
ok('and ends when let go', poll() === 0);
send('keydown', A);
poll();
send('keyup', A);
send('keydown', A);
send('keyup', A);
ok('a second quick tap counts too', poll() !== 0 && poll() === 0);
send('keydown', A); send('keyup', A); window.dispatchEvent(new Event('blur'));
ok('leaving the window drops it', poll() === 0);
const right = code('n64', 'STICKRIGHT');
send('keydown', right); send('keyup', right); input.poll('n64', 4);
const pushed = input.stick('n64', 0).x; input.poll('n64', 4);
ok('the stick too', pushed > 0 && input.stick('n64', 0).x === 0);
console.log(failures ? 'FAIL' : 'PASS');
process.exit(failures ? 1 : 0);
