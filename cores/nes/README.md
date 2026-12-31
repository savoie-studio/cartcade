# NES core

The NES core began as the last release (build 6.23) of NES_EMU, an earlier, unpublished project, moved onto the shared core interface. Its timing was changed later (change 8 below), so it no longer matches 6.23 exactly.

- `src/nes.c`: the console, begun from NES_EMU's source.
- `src/sunsoft5b_sound.h`: our own Sunsoft 5B sound chip.
- `src/famicom_disk.h` and `src/famicom_disk_sound.h`: our own Famicom Disk System drive and sound channel.
- `src/vrc7_sound.h`: our own VRC7 sound chip, with tables written by `tools/make_vrc7_tables.py`.
- `src/palette.h`: our own colors, worked out from the console's video signal by `tools/make_nes_palette.py`.
- `nes_core.c`: the adapter. It includes `src/nes.c` in the same file, which gives it access to the core's internal variables.

## Changes to the copied sources

1. **`src/nes.c`, `apu_output`:** added a volume for each sound channel, for the player's audio controls. The channels are Pulse 1, Pulse 2, Triangle, Noise, DMC and Cartridge (expansion sound). At normal volume every multiplication is by exactly 1.0, in the original order, so the output is bit-for-bit unchanged. `tests/nes_equivalence.mjs` confirms this.
2. **VRC7 sound:** the emu2413 library that NES_EMU used is replaced by `src/vrc7_sound.h`.

3. **`src/nes.c`, added cartridge boards:** see "Supported cartridges" below. Each new board has its own flags (`mmc3_variant`, `mmc1_serom`, `mapper34_nina`, `chr_ram_1k`, `rc168_*`, `fcg_*`, `ee_*`, `m234_regs`, `m228_*`, `m389_regs`, `mmc3_a001`, `m529_prg`, `vrc4_chr`, `fcg_board`, `fcg_ram_en`, `ss_*`, `s4_*`, `m12_outer`, `m41_outer`, `m46_regs`, `rambo_tls`, `m156_*`, `m105_*`, `m173_*`, `m253_*`, `m47_block`), which stay at their 6.23 values for every board 6.23 already supported. CHR RAM grew from 8 KiB to 64 KiB, for Racermate. `mapper_id` is 16 bits, so NES 2.0 mapper numbers above 255 are read from header byte 8. Other boards still address only the first 8 KiB. `tests/nes_equivalence.mjs` still finds the 6.23 boards identical (see Verification).
4. **`src/nes.c`, `ROM_CAPACITY`:** raised from 2 MiB to the largest file a plain iNES header can describe (16 + 255 × 16 KiB + 255 × 8 KiB, about 6 MiB). 6.23's limit refused every 2 MiB game, because a 2 MiB ROM plus its 16-byte header is just over 2 MiB. The larger buffer needs more starting memory, so `core.conf` sets `INITIAL_MEMORY` (a per-core setting added to `build.sh`; other cores keep the 4 MiB default).
5. **`src/nes.c`, CPU overclock:** `nes_set_overclock` (called by the adapter's `emu_set_overclock`, a player setting) adds CPU cycles on the idle line after the picture (240), before V-Blank, with the PPU, APU and the cartridge's CPU-cycle counters paused, as Mesen's "extra scanlines before NMI" do. Inside V-Blank the flag would stay set all that time, and a game that rewrites $2000 then gets a second NMI (Burai Fighter crashed). It starts 10 seconds after power-on or a reset: Camerica's games measure the console as they start, and stop on one they don't know (Bee 52, both Dizzy games, Big Nose Freaks Out, Firehawk, MiG 29, Stunt Kids, The Ultimate Stuntman and Linus Spacehead's Cosmic Crusade). Super Cars always runs at normal speed: at 200% it can stop on the way into its shop. At the default (off) nothing changes, and `tests/nes_equivalence.mjs` still passes.
6. **`src/nes.c`, Game Genie codes:** `rom_cheats` changes what reads of $8000-$FFFF return, as the device did between cartridge and console. With no codes nothing changes.
7. **`src/nes.c`, struct names:** `Pulse`, `Triangle` and `Noise` have struct tags, for the save state's list of values. No code changes.
8. **`src/nes.c`, timing (version 1.0):** checked by `tests/nes_timing.mjs`.
   - A length counter's halt flag and reload take effect after that cycle's sound clock, and a reload is lost if the clock found the counter running.
   - Reads of addresses with nothing there return the last byte on the bus, and $4015 keeps its unused bit from there.
   - While the picture is drawn, $2004 reads show the sprite search and its writes are lost, the sprite address is cleared as each line's sprites are fetched, and a $2007 access moves the address the way drawing does. Burai Fighter's status bar now shows whole energy-meter edges.
   - Cartridge counters that count CPU cycles (VRC, FME-7, Bandai, Jaleco and others) run every cycle instead of after each instruction.
9. **`src/nes.c`, after running the public test programs:** a reset keeps the CPU's registers (3 off the stack pointer), $4017's last value and the triangle's halt flag; the sound frame counter starts as if $4017 had been written 9 cycles before the first instruction; two $4017 writes in a row both count; opcode $AB; and the MMC6 raises no interrupt when its counter reloads with 0 by itself.
10. **`src/nes.c`, review of December 2026** ([docs/decisions/0004-nes-review.md](../../docs/decisions/0004-nes-review.md)): filtered sound (`sound_run`, `sound_step`; the filter is written by `tools/make_sound_filter.py`), quiet dots and sound cycles skipped (`ppu_plan`, `apu_plan`), a map for cartridge reads, and board 234 and the scroll step written anew. The per-channel volumes of change 1 are now in `sound_mix`.
11. **`src/nes.c`, `fb_color` and `src/palette.h`:** the JSNES palette is replaced by one made from the measured video signal, with a table for each setting of the tint bits and one for European consoles.
12. **`src/nes.c`, layout:** split into even, shorter lines, with a comment on each part (December 2026). The compiled core is the same byte for byte.
13. **`src/nes.c`, graphics changed while a line is drawn:** a board's pattern banks, mirroring and other picture registers now take effect from the dot they are written at, on every board (`raster_flush_prefix`), and a line's sprites keep the patterns read during the line before (`sprite_keep`). Before, several boards, the MMC3 among them, applied a change to the whole line.
14. **`src/nes.c`, Famicom Disk System:** disks run as `mapper_id` 20, with the code in `src/famicom_disk.h`. Cartridges run exactly as before.

Nothing else in `src/` changed.

## What the adapter adds

- **Save states** cover the whole machine. `NES_STATE` in `nes_core.c` lists every variable that is saved. `tests/nes_state_coverage.py` reads the core's syntax tree and fails if any variable is neither saved nor excluded with a stated reason. Currently 349 are saved and 76 are excluded. The state format is version 17. States from earlier versions are refused with a message, because the machine state grew. A state is tied to the exact game file by its hash.
- **Game saves** are reported only for cartridges whose header says they have a battery. (The core itself reports memory for every cartridge; NES_EMU's player made the same check in its own code.) A power cycle keeps the battery memory.
- **Controllers:** both ports always have a standard controller. `emu_set_device(1, kind)` adds a Zapper (it sees light from bright dots near its aim for the 19 to 26 lines after the beam drew them), Arkanoid's paddle, or a Four Score with pads 3 and 4. The Zapper and the paddle leave pad 2 working, as on the Famicom. `emu_wanted_device` answers from byte 15 of an NES 2.0 header. Pressing opposite directions together (Up+Down or Left+Right) sends neither, because a real D-pad can't do it and some games break if it happens.
- **Picture:** 256×240, all of it; the player trims the lines a television hid. Where a game hides the left 8 dots, they are black. The pixel aspect ratio is 8:7, so the image is shown slightly wider, like an NTSC TV.
- **Sound:** 44,100 Hz mono, sent to the player as identical left and right channels.

## Famicom Disk System

- **Files:** `.fds`, with or without the 16-byte header, 1 to 8 sides of 65,500 bytes. The drive's BIOS (8 KiB) is needed, and never included.
- **Drive:** each side is kept as a track: the gaps, marks, blocks and checksums that pass the head, a byte every 149⅓ CPU cycles. So loading takes as long as it did, and fast forward shortens it. Writing changes the track.
- **Saves and states:** the save is every side in the file's form, made from the tracks. A state holds the sides that differ from the file, and which BIOS it was made with; one made with another is refused.
- **Changing sides:** when the BIOS is about to compare a disk's label with what the game wants, the side with that label goes in. A game that keeps looking at a stopped drive gets the disk taken out and the next side put in.
- **Left out:** the second controller's microphone, and the interrupt that warns of memory left without refresh.
- **Checked** with `tests/disk_system.mjs`, and by running 72 games for 90 seconds each with made-up button presses and looking at their pictures. All of them start and change sides, and nearly all reached play; none was played through.

## Supported cartridges

From BUILD 6.23: mappers 0, 1, 2, 3, 4 (including MMC6), 5, 7, 9, 10, 11, 19, 24, 26, 64, 66, 69, 71, 76 and 85. The Namco 163 (19) also runs without cartridge RAM, for Final Lap. NES 2.0 submappers 3 to 5 say how loud its sound is. A plain iNES header can't say how much RAM an MMC5 board has, so all 64 KiB of it is saved.

Added in Cartcade, chosen by how many games need them:

| Board | iNES / NES 2.0 | Notes |
|---|---|---|
| SEROM / SHROM / SH1ROM | MMC1 submapper 5 | 32 KiB PRG, not banked. A submapper 5 header with more PRG is refused. |
| MC-ACC (Acclaim) | MMC3 submapper 3 | The IRQ counter is clocked on the first of every 8 falling edges of PPU A12, with no A12 filter. |
| TxSROM | 118 | An MMC3 whose CHR registers' bit 7 selects the nametables. Runs on the MMC3 code. Four-screen headers are refused. |
| TQROM | 119 | An MMC3 with up to 64 KiB CHR ROM plus 8 KiB CHR RAM. A CHR register with bit 6 set selects a 1 KiB CHR RAM bank. Runs on the MMC3 code. |
| Namco 108 / Tengen DxROM | 206 | Up to 128 KiB PRG and 64 KiB CHR ROM, with no IRQ, PRG RAM or battery. Four-screen works. |
| NINA-03 / NINA-06 | 79 | Register at $4100–$5FFF where A8 = 1. |
| Racermate Challenge II | 168 | 64 KiB CHR RAM: 4 KiB fixed at $0000, 4 KiB switched at $1000. The upper 32 KiB is the battery save. That RAM is protected from power-on until the IRQ bit goes from 1 to 0. The IRQ follows bit 10 of an M2 counter, which is held at 0 while D2 of a $C000–$FFFF write is set. Only the NES 2.0 $99 CHR RAM layout is accepted. The exercise-bike hardware isn't emulated. |
| Bandai LZ93D50 (with X24C01 EEPROM) | 159 | 1 KiB CHR banks, a 16 KiB PRG bank at $8000 with the last bank fixed, and mirroring, decoded at $8000–$FFFF. Up to 256 KiB PRG; CHR ROM is required. The IRQ counter counts down every M2 cycle, and the IRQ fires while it holds 0 (checked before each decrement); writes go to a latch, copied to the counter on a $xA write. There's no PRG RAM. Runs internally as mapper 16. |
| Bandai FCG-1/2 (Famicom Jump, Dragon Ball - Daimaou Fukkatsu) | 16, submapper 4 or none, no save memory | The LZ93D50's registers at $6000–$7FFF, with the IRQ counter written directly. When the header doesn't name the submapper, $8000–$FFFF works too, as on the later board. |
| Camerica BF9096 (Quattro games) | 232 | $8000–$BFFF bits 3–4 pick a 64 KiB game, $C000–$FFFF bits 0–1 the 16 KiB bank at $8000; the game's last bank is fixed at $C000. 8 KiB CHR RAM. On the Aladdin version (submapper 1) the two game bits are swapped. |
| Sachen SA-008-A / Tengen 800008 | 148 | Mapper 79's register (bit 3 = 32 KiB PRG, bits 0–2 = 8 KiB CHR) at $8000–$FFFF, with bus conflicts. Up to 64 KiB PRG and 64 KiB CHR ROM. |
| AVE D1012 (Maxi 15) | 234 | Registers at $FF80–$FF9F (outer, locked once its low six bits are set) and $FFE8–$FFF8 (inner). Reads set them as well as writes. CNROM and NINA-03 bank modes, mirroring from the outer register. |
| Active Enterprises (Action 52, Cheetahmen II) | 228 | The address of a $8000–$FFFF write is the register: A12–A11 PRG chip (chip 3 is the file's third chip, because chip 2 is absent), A10–A7 32 KiB bank, A5 16 KiB mode with A6 choosing the half, A13 mirroring, A3–A0 with D1–D0 the 8 KiB CHR bank. Four 4-bit RAM cells at $4020–$5FFF. |
| Caltron 9-in-1 | 389 | Three address-latched registers: $8000 (outer PRG, mirroring), $9000 (NROM-256 or UNROM-064 mode, outer CHR), $A000–$FFFF (inner PRG and CHR). |
| T-230 (VRC4e clone) | 529 | $A000 selects the 16 KiB PRG bank at $8000 (the last is fixed at $C000); VRC4 CHR, mirroring and IRQ registers on A2/A3. CHR RAM. Writes with A11 set go to a 93C56 EEPROM port; boards with the EEPROM are refused. |
| Bandai LZ93D50 with WRAM (Famicom Jump II) | 153 | The LZ93D50 with 8 KiB unbanked CHR RAM. Bit 0 of the CHR registers selects a 256 KiB outer PRG bank, and $800D bit 5 enables the 8 KiB battery WRAM. New WRAM starts filled with $FF, because the game freezes on all-zero WRAM (it does on hardware too). |
| Jaleco SS88006 | 18 | Three 8 KiB PRG banks (last fixed) and eight 1 KiB CHR banks, each written as two 4-bit halves; WRAM enable and write enable at $9002; mirroring at $F002; a 16-bit CPU-cycle IRQ counter that counts down in 4, 8, 12 or 16 bits. The optional uPD7755/7756 ADPCM speech chip isn't emulated. |
| Sunsoft-4 | 68 | Four 2 KiB CHR banks, a 16 KiB PRG bank at $8000 (last bank fixed) with WRAM enable in bit 4, and mirroring at $E000. With $E000 bit 4 set, the nametables come from two 1 KiB CHR ROM banks ($C000/$D000, bit 7 forced on). *Nantettatte!! Baseball*'s option-ROM subcartridge isn't supported. |
| SL-5020B (Dragon Ball Z 5) | 12 | An MMC3A clone: a counter that reloads itself with 0 doesn't raise an IRQ. A register at $4100 (mask $E100) adds CHR A18 for each pattern table, taking effect at once, for 512 KiB CHR ROM. Reading it returns the language bit, set to 0 (English); real cartridges are wired to 1 (Chinese). Submapper 1 (FFE Magic Card 4M) isn't supported. |
| CPROM (Videomation) | 13 | 32 KiB PRG and 16 KiB CHR RAM: $0000 is fixed to the first 4 KiB and a write to $8000–$FFFF (with bus conflicts) selects the 4 KiB at $1000. Uses the existing `chr_bank` variable. |
| Caltron 6-in-1 | 41 | The address of a write to $6000–$67FF sets the 32 KiB PRG bank, the 32 KiB outer CHR bank, mirroring and an enable bit; while that bit is set, a write to $8000–$FFFF (with bus conflicts) picks the 8 KiB CHR bank inside the outer one. Power-on is all zero (vertical mirroring). |
| Rumble Station 15-in-1 | 46 | An outer register at $6000–$7FFF (bits 7–4 the 64 KiB CHR bank, bits 3–0 the 64 KiB PRG bank) and an inner Color Dreams-style register at $8000–$FFFF (bits 6–4 the 8 KiB CHR bank, bit 0 the 32 KiB PRG bank). Up to 1 MiB each of PRG and CHR. No bus conflicts and both registers cleared on reset, as in Nestopia and FCEUX. |
| Tengen 800037 | 158 | RAMBO-1 (mapper 64) with CHR A17 driving CIRAM A10, the way TLSROM changes the MMC3; $A000 mirroring is ignored. |
| Daou DIS23C01 | 156 | Eight 10-bit 1 KiB CHR banks at $C000–$C00F, a 16 KiB PRG bank at $C010 (last bank fixed), mirroring at $C014. One-screen mirroring until $C014 is written, for *Buzz & Waldog*, which never writes it. Optional 8 KiB PRG RAM. |
| Death Race board (50282) | 144 | Color Dreams where only ROM bit 0 wins bus conflicts: the value written is ROM AND (data OR 1), as in Nestopia. |
| NES-EVENT (Nintendo World Championships) | 105 | MMC1 with two 128 KiB PRG chips: the first 32 KiB is fixed until $A000 bit 4 goes 0 then 1; then $A000 bit 3 picks a 32 KiB bank of the first chip (bits 2–1) or normal MMC1 banking in the second. A 30-bit CPU-cycle counter raises an IRQ at (8 + DIP) × 2^25 cycles; `M105_DIP` is 4, about 6:15. The game waits for Start on controller 2. 8 KiB CHR RAM and PRG RAM. |
| Idea-Tek (TXC 05-00002-010) | 173 | The latch/adder chip at $4100–$4103 (read back at $4100); a write to $8000–$FFFF copies its output to CHR A13, and CHR A14 is the inverted Invert bit. 32 KiB PRG. |
| Waixing VRC4e clone | 253 | Two 8 KiB PRG banks at $8000/$A000, 9-bit 1 KiB CHR banks on A2/A3, mirroring at $9000, and the VRC IRQ. CHR registers holding 4 or 5 select 2 KiB of CHR RAM unless locked ($88 written to the first CHR register; $C8 unlocks). 8 KiB battery PRG RAM. |
| PAL-ZZ (Super Mario Bros. + Tetris + Nintendo World Cup) | 37 | MMC3 with a register at $6000–$7FFF, written as on 47. Bit 2 picks a 128 KiB half of PRG and CHR; within it, PRG is held to the first 64 KiB, or the second when bits 0 and 1 are both set, except that with bit 2 alone the MMC3 picks. Reset clears it, back to the menu. No PRG RAM. |
| NES-QJ (Super Spike V'Ball + Nintendo World Cup) | 47 | MMC3 with a register at $6000–$7FFF (written only while $A001 enables writes) choosing one of two 128 KiB PRG + 128 KiB CHR blocks. No PRG RAM. |
| SFC-02B (Thunderbolt Fighting Plane) | 115 | MMC3 with registers at $6000–$7FFF (mask $E003): $6000 picks a 256 KiB half of PRG, or takes over the PRG banks, 16 or 32 KiB at a time; $6001 bit 0 picks a 256 KiB half of CHR. $6002 reads the board's solder pads, taken as open. No PRG RAM. |
| SMD133 (Exploding Fist, River City Basketball) | 268, submapper 0 | An MMC3A clone with six registers at $6000–$6FFF that replace the upper address lines of its banks, or its smaller PRG and CHR banks too. PRG up to 2 MiB, CHR ROM up to 1 MiB or CHR RAM up to 256 KiB. The registers' rarer modes and other submappers aren't supported. No PRG RAM. |
| SMD172B (Hammerin' Harry 2) | 446, submapper 3 | A board that copies others: registers at $5000–$5006 choose the board, its part of PRG and of up to 256 KiB of CHR RAM, and whether that can be written. UNROM and the Irem H3001 (with its CPU-cycle interrupt) are copied; the rest aren't. CHR RAM over 64 KiB has a buffer and a save-state chunk (`CHRM`) of its own. No PRG RAM. |
| VRC2, VRC4 (Konami) | 23, 25, submappers 0–3 | Two 8 KiB PRG banks and eight 1 KiB CHR banks, each CHR number written in two halves; mirroring; on the VRC4 also PRG swapping, 2 KiB of WRAM turned on at $9002, and the VRC interrupt. The boards differ in which address lines reach the chip's two register pins: the submapper names it, and a header without one gets both of the mapper's wirings. The VRC2 has a one-bit memory at $6000 that some games check. |
| Sunsoft-3 | 67 | Four 2 KiB CHR banks, a 16 KiB PRG bank with the last fixed, mirroring, and a 16-bit counter that counts CPU cycles down, raises an IRQ after 0 and stops. |
| VRC1 (Konami) | 75 | Three 8 KiB PRG banks, two 4 KiB CHR banks whose top bits are at $9000 with the mirroring. |
| Holy Diver, Uchuusen: Cosmo Carrier | 78, submappers 3 and 1 | One register: 16 KiB PRG, 8 KiB CHR and one mirroring bit, which picks horizontal or vertical on the first and one of two single screens on the second. Bus conflicts. |
| Jaleco and Konami boards with a register at $6000 | 87 | An 8 KiB CHR bank whose two bits are swapped. |
| Sunsoft-2 on the 3R board | 93 | A 16 KiB PRG bank, and a bit that cuts off the CHR RAM. Bus conflicts. |
| Namco 3425 | 95 | Runs as 206, with bit 5 of the two 2 KiB CHR banks picking the nametables. |
| Bandai, one screen | 152 | 16 KiB PRG, 8 KiB CHR and a single-screen bit in one register. Bus conflicts. |
| UNROM the other way round | 180 | The first 16 KiB is fixed and the bank at $C000 changes. Bus conflicts. |
| Sunsoft-1 | 184 | Two 4 KiB CHR banks set by a write to $6000–$7FFF; the second is one of the upper four. |
| CNROM with a lock | 185, submappers 0 and 4–7 | The CHR chip answers only after the right value is written; until then the address's low byte is read. Submappers 4–7 say which value. Without one, the chip comes on after two $2007 reads. Bus conflicts. |
| Namco 175 and 340 | 210, submappers 1 and 2 | Namco 163 banks without its sound or interrupt. The 175 has fixed mirroring and optional RAM turned on at $C000; the 340 sets mirroring at $E000. |
| BNROM / NINA-001 | 34, submappers 0–2 | Submapper 0 is BNROM when CHR is 8 KiB or less, otherwise NINA-001. NINA-001 writes to $7FFD–$7FFF also reach PRG RAM. |


**Serial EEPROM saves (mapper 159 with the battery bit).** A 128-byte X24C01. The EEPROM is the game save, and it starts blank ($FF). The game drives the I²C lines through $800D (bit 5 = SCL, bit 6 = SDA, bit 7 = release SDA) and reads SDA in bit 4 of $6000–$7FFF. The chip takes a single byte (7-bit address, then R/W), shifts LSB first, and has 4-byte pages. Each byte is written at once. The address advances after every byte read, so a current-address read gets the next byte. A NES 2.0 header must give the EEPROM size ($10).

**Small programs.** An 8 KiB program chip (NROM, Galaxian), whose size an NES 2.0 header gives as a power of two, is stored twice in memory while loading. Other sizes given that way are refused.

Other board variants and save layouts are refused with a clear message rather than guessed at.

The new boards were checked by running real games headless (`tests/game_smoke.mjs`), by looking at their screens, and by the core contract (save states included) on one game per board. They have no reference emulator to compare against, so they're less proven than the 6.23 boards.

## Verification

Run everything with `tests/run_all.sh`.

| Check | Result |
|---|---|
| Save-state coverage (`tests/nes_state_coverage.py`) | All variables saved or excluded on purpose |
| Core contract on 8 synthetic cartridges (NROM, UxROM, MMC1, MMC3, MMC5, VRC6, VRC7, Namco 163) | All pass, including continuing identically after a state is loaded into a new instance |
| Timing (`tests/nes_timing.mjs`): V-Blank flag and NMI races, the sound frame counter, length-counter races, CLI and SEI, empty addresses, sprite memory while drawing, a cycle-counting interrupt, a bank changed while a line is drawn | All pass |
| Public test programs (`tests/nes_test_roms.mjs`, [nes-test-roms](https://github.com/christopherpow/nes-test-roms), not part of this project) | 177 of the 181 that give a verdict pass, among them every CPU, interrupt, V-Blank, sprite, DMA and sound program, those for the European console included. The others are for other MMC3 revisions (3, one of them the MMC6's, which passes when its header says MMC6) and one console's startup colors (1) |
| Before version 1.0: identical to NES_EMU 6.23 (`tests/nes_equivalence.mjs`): picture, sound and battery memory every frame | 1,200 frames identical on all 8 synthetic cartridges and NES_EMU's 7 timing fixtures |
| Before version 1.0: identical to 6.23 on real games (`nes_equivalence.mjs`, run by hand) | 1,200 frames identical on 65 games: up to 4 for each mapper and submapper 6.23 supports, after the new boards were added. |
| A run over 1,111 games (`tests/game_smoke.mjs`) | All load. |
| Core contract on one real game per new board, on every game of most boards as each was added | All pass, save states included |
| Test cartridges for the rarer boards (`tests/cartridges.mjs`): banks, mirroring, RAM, locks and interrupts, among them every wiring of the VRC2 and VRC4 | All pass |
| Serial EEPROM (`tests/nes_eeprom.mjs`, original test cartridge with an X24C01) | Writes, page wrap, and random, next-byte and sequential reads all work. The EEPROM survives a save state (loaded into a fresh instance) and a power cycle. |

NES 2.0 boards not added: mapper 408 (*Konami Collector's Series: Arcade Advanced*) is a VT02 "OneBus" plug-and-play system with an enhanced PPU, effectively a different console. *Dragon Ball Z: Gekitou Tenkaichi Budoukai* (529) is a conversion of a Datach barcode-reader game. Its menu works, but it asks for barcode cards, and the reader isn't emulated.

## Boards left out

Few licensed games, or none, use mappers 28, 29, 30, 91, 111, 142, 157, 163, 224, 290, 399 and 534, the 24C02 save chip (mapper 16 with save memory), or a file with a trainer. They are refused with a message.

The synthetic cartridges (`tests/nes_synthetic_roms.mjs`) are original test programs. They exercise each board's bank switching, interrupts, expansion sound and battery memory, but they test that the port behaves the same and that states are complete, not that the emulation is accurate. The checks with real games use files from outside the project.

## Known limits

- **Mapper 16 with save memory** (the later Dragon Ball games, with a 24C02 EEPROM) is refused.
- **European (PAL) console:** its speed, 312-line picture, 3.2 dots to a CPU cycle and sound timing are emulated, for games whose NES 2.0 header asks for it, or when the player chooses it (`emu_set_region`; it also goes by "(Europe)" in an older file's name). Its slightly different colors, and the black border its picture has, aren't. The Dendy, a third kind of console, runs as an American one.
- **MMC3 revisions:** every MMC3 board behaves like the common one. The test programs for the other revisions fail.
- Each line's background is drawn from the scroll position at its start, and again from the pixel where a game changes it, not fetched tile by tile.
- Sprite search always starts at sprite 0, whatever the sprite address was.
- The processor's "jam" opcodes don't stop it.
