# 0003: Comparison with other emulators' code (24 December 2026)

Every core and the player were compared with 23 public emulator and sound-chip projects: bsnes, ares, Snes9x, Mesen2, SameBoy, Gambatte, mGBA, VBA-M, NanoBoyAdvance, Mooneye GB, FCEUX, Nestopia, puNES, JSNES, cen64, mupen64plus (core and the cxd4 RSP), angrylion RDP Plus, parallel-rdp, gopher64, n64js, r64emu and ymfm.

**How.** Two scans, one for longer exact or renamed stretches and one looser, function by function, ignoring names, types, casts and formatting. The functions and tables that scored highest were then read next to the other project's.

**Scan results.** Long stretches with the same structure make up less than 1% of each console core. Unrelated emulators share 0.1% to 2% with each other in the same scan, and it finds 88% where bsnes contains SameBoy. What our code shares is mostly tables of hardware values, register layouts and short formulas.

**Too close, and written again from the hardware's behavior:**

| Part | Resembled |
|---|---|
| Super FX: plotting, pixel rows, tile addresses | bsnes |
| S-DD1: reading the bit stream, choosing contexts | bsnes, after Andreas Naive |
| SA-1: both character conversions | bsnes |
| How a ROM of an odd size repeats | bsnes |
| GBA BIOS: ArcTan2 | mGBA |

The new code gives the same results as the old: on random inputs function by function, and frame by frame in 246 games.

**Kept, with credit:** the answer to the N64's 6105 lock-out chip is X-Scale's method (BSD license), see [LICENSES.md](../../LICENSES.md).

**Limits.** A scan can miss a thoroughly reworded port, and not every function was read by eye. The earlier versions of these parts were never published: this repository starts after they were replaced.
