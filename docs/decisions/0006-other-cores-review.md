# 0006: Review of the other cores (24 December 2026)

After the [NES core](0004-nes-review.md), the other cores were read line by line with the same two questions: is it ours, and is it a good way to do it? The parts found too close to other emulators' code had been written anew before ([0003](0003-code-comparison.md)); this review compared by reading, not with a new scan.

## Game Boy and Game Boy Color

**Ours:** yes. The split of a machine cycle, the way a line is drawn whole or dot by dot, and the lengths fitted to test programs are our own designs. The cartridge chips are written from Pan Docs. Credits in the comments stay.

| Weak point | Now |
|---|---|
| Sound was a plain average over each sample, which let false tones through, 28 dB below a high note | Filtered as in the NES core: over 50 dB below |
| Every part of the console was run in every machine cycle | Cycles in which nothing happens are counted together; sound runs only when asked |
| A line looked up its tile again for every pixel, and sprites were sorted in three places | Tiles eight pixels at a time; one sort |
| Every ROM read worked out its bank with a division | The two banks in use are remembered |

Times as fast: Super Mario Land 2 2.1, Pokemon Red 1.8, Oracle of Ages 3.0, Shantae 2.3.

**Checks.** 1,144 games, 600 frames each with buttons pressed: the same picture in every frame and the same saved values, but for the sound on its way out. Also half of them on a Super Game Boy and a fifth with the overclock. Every test program gives the result it gave before.

## Game Boy Advance

**Ours:** yes. Bus timing, prefetch and DMA were fitted to test programs run on consoles.

| Weak point | Now |
|---|---|
| **The four Game Boy channels were four times too loud** beside the two Direct Sound channels | As GBATEK gives it: each a quarter of the range at most. The sum is cut to 10 bits, as on the console |
| Sound took the level of one moment for each sample, at 32,768 a second: false tones 23 dB below a high note | Filtered, at 48,000 a second: over 50 dB below. The console has some false tones of its own; those are left out on purpose |
| Backgrounds and sprites were looked up pixel by pixel, and each pixel searched all layers for the top two | Tiles eight pixels at a time, and layers put down from back to front |
| Waiting loops were run in full | Skipped when a round provably changes nothing (`loop_back`) |
| The built-in BIOS set the sound bias to 0 on a sound reset | To the middle |

Times as fast: Metroid Fusion 1.2, Golden Sun 1.2, Mario Kart 1.2, F-Zero 2.0, Pokemon Emerald 2.0.

**Checks.** Every game in the library, 400 frames: the same pictures and saved values, but for the sound and its bias. A fifth of them also with the overclock. All 92 timing programs and the other test programs pass.

`tests/sound.mjs` checks the filter and the balance; the old cores fail it.

## Super Nintendo

**Ours:** yes. Ideas taken from bsnes and Mesen are named in the comments where they are used, and the parts too close to others were rewritten in 0003.

| Weak point | Now |
|---|---|
| Every pixel went through every layer, window and color sum by itself: 65 to 75% of the time | Whole tiles, and lines put together eight pixels at a time |
| Each clock tick asked about every cartridge chip, and each read worked out its page | One flag, and a direct pointer for ROM and work RAM |
| The sound chip's interpolation table was an approximation, off by up to 20 of 1,305 | Computed exactly: all 512 values as measured |

| Game | Frames a second before | Now |
|---|---|---|
| Super Mario World | 488 | 1,185 |
| Super Metroid | 678 | 1,688 |
| Donkey Kong Country | 600 | 1,495 |
| F-Zero | 605 | 1,316 |
| Star Fox (Super FX) | 540 | 1,026 |
| Yoshi's Island (Super FX) | 424 | 877 |
| Kirby Super Star (SA-1) | 373 | 514 |
| Super Mario RPG (SA-1) | 318 | 495 |

**Checks.** All 782 games that load, 330 frames: the same pictures and saved values, and a fifth of them at 200%. After the new sound table, a third again for the pictures; the sound differs, as meant. `tests/snes_draw.mjs` catches each of ten mistakes put in on purpose. The 69 public test programs pass.

## Nintendo 64

**Ours:** yes. The one piece that isn't, the 6105 chip's answer, is credited with its license. The lists of which game has which save chip come from public lists.

| Weak point | Now |
|---|---|
| Sound went from the game's sample rate to ours in straight lines: false tones 8 to 39 dB below a high note, and high notes up to 4.7 dB too quiet | Filtered: over 50 dB below, and within half a dB |
| The picture's last step worked pixel by pixel | Four or eight at a time |
| The RSP's commonest memory moves went byte by byte | In one go |

About 5% faster (0 to 6% in six games). The processor and the RSP take most of what is left; the drawing was done before ([0005](0005-n64-drawing.md)).

**Checks.** A third of the library, 700 frames, and a fifth at 200%: the same pictures and saved values. The console's own analog stage isn't imitated; like the other cores, this one aims for clean sound. Memory transfers, drawing, and the public test programs are covered by the tests that were there.

`tests/sound.mjs` now covers the Nintendo 64 too, and the old core fails it.
