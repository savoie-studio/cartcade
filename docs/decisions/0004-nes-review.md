# 0004: Review of the NES core (24 December 2026)

The NES core began as NES_EMU's, written by another AI, so where its code came from wasn't certain. All 3,029 lines of `cores/nes/src/nes.c` were read with two questions: is this ours, and is this a good way to do it? Each function, and each stretch of ten lines, was also compared by a scan with FCEUX, Nestopia, puNES, Mesen2, ares and JSNES. The closest matches were read next to the other project's code. `emu2413.c`, a credited library, wasn't part of this; it has been replaced since.

## Is it ours?

| Part | Finding |
|---|---|
| Processor | Own design: one bus access at a time through `cpu_read` and `cpu_write`. The instruction list and its timing table are facts of the 6502. |
| Picture | Own design: whole lines, with the part already drawn kept when a game changes something mid-line. Unlike the dot-by-dot emulators. |
| Sound | Own design. Shares the console's tables (lengths, noise and DMC periods, duty) and the mixer formula published on NESdev. |
| DMA | Own design. |
| Cartridge boards | One chain of conditions by board number; the others have a class or file for each board. The register layouts are facts. |
| Board 234's bank switching | **Too close to Mesen2**, down to two comments. Written anew. |
| Scrolling down a line | **NESdev's published example**, as in most emulators. Written anew, as arithmetic on a line number. |
| From JSNES | The palette (since replaced by our own, see below) and the pattern in memory at power-on, an often-described property of consoles. |

## Is it good?

| Weakness | Now | Result |
|---|---|---|
| Sound was read off at one instant for each sample, so high notes brought false tones. | The level is averaged over eighths of a sample, then filtered (`sound_run`, `sound_step`). | False tones of a 5 kHz note: from 17 dB below it to more than 50 dB. No pop at power-on. |
| Every one of 89,000 dots a frame was checked for things to do. | `ppu_plan` works out the next dot that matters, and the ones before it only pass. The sprite search runs when its result is looked at. | With the two below, about twice the speed. |
| Every sound timer was counted every cycle. | `apu_plan` does the same for sound. Quiet cycles are owed and paid at once. | |
| Each read of the cartridge went through the chain of boards. | A map of four windows, made again after writes. | |

**Checks.** On 796 games, 1,300 frames each with buttons pressed, the picture and the console's memory are the same as the old core's in every frame. The sound is the same as that of a build that skips nothing. `tests/nes_timing.mjs` has a check for false tones.

**Not done.** The sound of the Sunsoft 5B chip (the Japanese Gimmick!) is missing.

**Colors.** The JSNES palette is gone. `tools/make_nes_palette.py` works out each color, for each setting of the tint bits, from the voltages the console sends, as measured by the NESdev community. The owner chose it over the old palette and over one adjusted for an American TV's phosphors. Two values are choices, not measurements of one true NES: brighter rows turn 5 degrees each (consoles vary), and a color beyond a screen's range is made 30% of the way paler before it is cut off. On a European console the hues are 15 degrees lower and don't turn. European voltages weren't found, so the American ones are used.

**VRC7 sound.** `cores/nes/src/vrc7_sound.h` replaces emu2413, and with it went the C library. It was written from descriptions and measurements of the chip; emu2413 was read for the points these leave open, and used as the yardstick. On 93 million samples of random notes and a minute of Lagrange Point the two are the same, once three deliberate differences are taken out:
- With key scaling, high notes are quieter by the amounts measured on the chip; emu2413 rounds them down by up to 0.75 dB.
- The vibrato goes on through a reset of the chip, as NESdev describes.
- emu2413 slipped by a sample every 9 seconds, because its clock was set 8 Hz off.

Older VRC7 states load through `cores/nes/state_renames.txt`. On a European console the chip runs slow with the processor, though a real one has its own clock; the one game that uses the sound is Japanese.

**Limits.** A scan can miss a thoroughly reworded port, and only these six emulators were compared.
