# 0001: The Super Nintendo core

**Decided:** 17 December 2026. **Status:** accepted, work started.

## Decision

The SNES core is written for this project, under the project's MIT licence,
from public hardware documentation (the WDC 65C816 data sheet, nocash's
fullsnes, Anomie's timing and DSP notes, and the SNESdev wiki). No code is
taken from existing emulators. The widely used ones (bsnes/higan, Snes9x,
blargg's snes_spc) are GPL, LGPL or non-commercial, and any of those would
change the project's licence.

The first version runs games without extra chips in the cartridge (LoROM,
HiROM and ExHiROM boards, with or without battery RAM). Extra chips (DSP-1,
Super FX, SA-1 and others) are a later stage, as PURPOSE.md says.

## How it works

- **No BIOS.** The console has none. Its sound unit has a 64-byte boot
  program (IPL); the core uses its own program that speaks the same upload
  protocol, at the same addresses, rather than a copy of Nintendo's.
- **Timing.** Everything is counted in master clock cycles (21.477 MHz NTSC,
  21.281 MHz PAL). The CPU's memory accesses take 6, 8 or 12 cycles by
  address and the FastROM setting. The sound unit runs in step after every
  CPU instruction, so the CPU sees port writes within one instruction.
  DMA and HDMA run at their real points in the line and stall the CPU.
- **Picture.** The PPU draws each line whole, just before H-Blank, from the
  register values at that point, so a game's per-line (HDMA) effects work but
  changes in the middle of a line don't. The output is always 512 pixels
  wide (each normal pixel doubled), with a 4:7 pixel aspect ratio, so the
  high-resolution modes (5, 6 and pseudo-hires) show at full detail without
  the frame size changing. It is 224 or 239 lines tall. Interlaced frames
  are shown as non-interlaced.
- **Sound.** The S-DSP is emulated sample by sample at 32 kHz: BRR decoding,
  ADSR and GAIN envelopes, pitch modulation, noise, echo with its FIR filter.
  The hardware's interpolation uses a 512-entry table read from the chip.
  The core computes a Gaussian curve of the same shape instead of copying
  that table, so the sound can differ very slightly from a real console.
- **Saves.** Battery RAM size comes from the cartridge header.
- **State.** All machine state lives in one pointer-free struct, as in the
  other cores, so a save state is a copy of it.

## Consequences

- Mid-line effects, interlace and the cartridge chips are not supported at
  first; README lists the known limits.
- The interpolation difference is audible only in side-by-side comparison.
