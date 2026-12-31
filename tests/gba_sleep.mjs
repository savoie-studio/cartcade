// gba_sleep.mjs — checks the built-in BIOS's waits with small cartridges made
// here: VBlankIntrWait gives r12 back, and Stop, the console's sleep, ends
// with the buttons chosen in KEYCNT and nothing else.
//
// Usage: node tests/gba_sleep.mjs [core.wasm]
import { readFileSync } from 'node:fs';
import { Core } from '../player/js/core.js';

const module = new WebAssembly.Module(readFileSync(process.argv[2] ??
  new URL('../player/cores/gba.wasm', import.meta.url)));
let failures = 0;
const check = (ok, what, saw) => {
  console.log(`${ok ? 'ok  ' : 'FAIL'} ${what}${ok ? '' : `: ${saw}`}`);
  if (!ok) failures++;
};
const START = 1024, A = 16;

/** Starts a cartridge with this program at $08000200. */
function start(program) {
  const rom = new Uint8Array(0x1000), view = new DataView(rom.buffer);
  view.setUint32(0, 0xEA00007E, true);                    // b $200
  rom[0xB2] = 0x96;
  program.forEach((w, i) => view.setUint32(0x200 + i * 4, w, true));
  const core = new Core(new WebAssembly.Instance(module, {}).exports);
  core.loadRom(rom);
  const run = (frames, buttons = 0) => {
    core.e.emu_set_input(0, buttons);
    for (let i = 0; i < frames; i++) core.runFrame();
  };
  return { core, run, result: () => core.e.gba_debug_peek16(0x02000000) };
}

{
  const { run, result } = start([
    0xE3A00301, 0xE28F103C, 0xE59F2050, 0xE5821000,       // the handler's address to $03007FFC
    0xE3A01008, 0xE1C010B4,                               // DISPSTAT: V-Blank interrupts
    0xE2803C02, 0xE3A01001, 0xE1C310B0, 0xE5C31008,       // IE, IME
    0xE3A0C055, 0xEF050000,                               // mov r12, #$55; VBlankIntrWait
    0xE3A04402, 0xE584C000, 0xEAFFFFFE,                   // r12 to $02000000
    0xE1A00000, 0xE1A00000, 0xE1A00000,
    // the handler: IF, and the BIOS's own flags at $03007FF8
    0xE2803C02, 0xE3A01001, 0xE1C310B2, 0xE59F2008, 0xE1C210B0, 0xE12FFF1E,
    0x03007FFC, 0x03007FF8]);
  run(4);
  check(result() === 0x55, 'r12 is the same after VBlankIntrWait', result().toString(16));
}
{
  const { core, run, result } = start([
    0xE3A00301, 0xE2803C01, 0xE3A01008, 0xE1C313B2,       // KEYCNT: Start, its interrupt off
    0xE2803C02, 0xE3A01A01, 0xE1C310B0,                   // IE: the keypad
    0xEF030000,                                           // Stop
    0xE3A04402, 0xE3A01077, 0xE5841000, 0xEAFFFFFE]);     // $77 to $02000000
  run(10);
  check(result() === 0, 'Stop sleeps', 'awake');
  run(5, A);
  check(result() === 0, 'another button leaves it asleep', 'awake');
  run(5);
  const e = core.e, n = e.emu_audio_frames();
  const heard = new Int16Array(e.memory.buffer, e.emu_audio_buffer(), n * 2);
  check(n > 0 && heard.every(v => v === heard[0]), 'it makes no sound', 'sound');
  run(2, START);
  check(result() === 0x77, 'the chosen button wakes it', 'asleep');
}
console.log(failures ? `${failures} check(s) failed` : 'All Game Boy Advance sleep checks passed');
process.exit(failures ? 1 : 0);
