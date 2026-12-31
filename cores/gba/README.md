# Game Boy Advance core

Written from scratch for Cartcade. It's freestanding C with no C library, built to `player/cores/gba.wasm`.

## What it runs

- **BIOS:** optional. Without a BIOS file, the core starts the game directly, in the state the BIOS leaves behind, and handles the BIOS calls itself (`gba_bios.c`). A jump to the reset vector restarts the game. With the user's own 16 KiB BIOS file, loaded in the player's BIOS panel, the game starts through the console's boot screen and the BIOS's own code runs. A save state records which BIOS it was made with, or none, and is refused under a different one.
- **Game saves:** the save type is found by searching the game file for the library tag that Nintendo's SDK puts there (`SRAM_V`, `FLASH_V`, `FLASH512_V`, `FLASH1M_V`, `EEPROM_V`). SRAM is 32 KiB, Flash is 64 or 128 KiB, and EEPROM is always 8 KiB here: a game with the 512-byte chip uses the first 512 bytes. The EEPROM chip size is taken from the first transfer the game makes, and storing a block takes 6.5 ms, as on the chip.
- **Sound:** 6 channels (Pulse 1, Pulse 2, Wave, Noise, Direct A, Direct B), each with its own volume control in the player, filtered to 48 kHz so that high notes leave no false tones (`cores/common/emu_sound.h`). The mix follows GBATEK: a Direct channel can fill the mixer's 10 bits, each of the others a quarter, and what doesn't fit is cut off.
- **Cartridge clock and light sensor** (`gba_gpio.c`): the S-3511 real-time clock, and Boktai's solar sensor, on the cartridge port at 0x080000C4. Turned on by game code for Pokémon Ruby, Sapphire and Emerald, Boktai 1 to 3, Rockman EXE 4.5 and Sennen Kazoku. The clock counts emulated time, so play stays repeatable; a new clock starts at 1 January 2000, 00:00, and the game can set it. Its 16 bytes (the time, the control register, then `RTC1`) follow the game's own save data, so the save file is 16 bytes larger than the game's data alone. The sensor's light level is set by the player (`emu_set_light`).
- **64 MiB cartridges** (`gba_gpio.c`): five GBA Videos are twice the size of the console's cartridge space. Registers at 0x08800180 choose which 512-byte blocks of the ROM show below 0x08002000, and three words at 0x100 say what is there at power-on. Worked out from the cartridges' own programs and [an article on dumping one](https://mgba.io/2015/10/20/dumping-the-undumped/). Cheats that patch the ROM don't work on them.
- **Motion and rumble:** the tilt sensor of Yoshi Topsy-Turvy and Koro Koro Puzzle, and the gyro sensor and motor of WarioWare: Twisted!, and Drill Dozer's motor. The player gives the motion (`emu_set_tilt`) and plays the rumble.
- **Input:** one port with 10 buttons. If opposite directions are pressed together, they cancel out.
- **Video:** 240×160. In the player, "LCD colors" shows the paler colors of the console's own screen.

## Design

- **Files:**
  - `gba_cpu.c`: the ARM7TDMI processor, both ARM and Thumb.
  - `gba_mem.c`: the memory map, waitstates, DMA, timers, interrupts, keypad and save chips.
  - `gba_ppu.c`: graphics.
  - `gba_apu.c`: sound.
  - `gba_bios.c`: the built-in BIOS replacement.
  - `gba_gpio.c`: the cartridge port: clock, light, tilt and gyro sensors, and motor.
  - `gba_link.c`: the link cable.
  - `gba_core.c`: the Cartcade interface.
- **One struct holds the whole machine.** All machine state is in `GBA g` (`gba.h`), which contains no pointers. A save state is a ROM hash, the BIOS checksum, and a copy of that struct. Loading checks its index fields before use. `tests/gba_state_coverage.py` checks that every other changeable variable is listed with the reason it isn't machine state.
- **Timing:**
  - **One clock:** every bus access and internal cycle of the CPU, and every DMA access, takes its cycles when it happens, with the waitstates set in WAITCNT. A run of sequential cartridge accesses starts again after a data access, after DMA, and at each 128 KiB.
  - **Pipeline:** the pipeline holds two prefetched opcodes. This matters for self-modifying code and for reads of unmapped memory.
  - **Prefetch buffer:** the cartridge reads up to 8 halfwords ahead whenever the CPU leaves it alone. Once full, or at a 128 KiB edge, it stops until the CPU has used them all.
  - **Other hardware:** graphics, timers and sound catch up when something in them is about to happen, and whenever their registers are used, so nothing sees them late (`time_sync` and `time_plan` in `gba_mem.c`). A halted CPU skips to the next such moment, and so does one that waits by going round a few instructions: when a round leaves everything as it was, with no event in it, nothing written and nothing read that changes by itself, the rounds that fit before the next event are counted without being run (`loop_back`).
  - **DMA** starts 2 cycles after its trigger (3 for the sound FIFOs), before the CPU's next bus access, with one cycle to take the bus and one to give it back. A lower-numbered channel cuts in. The CPU's internal cycles go on meanwhile.
  - **Interrupts:** the flag shows in IF 1 cycle after its cause, and the CPU sees the interrupt after 3. While DMA holds up the CPU, it doesn't notice new ones.
  - **Timers:** a register write acts 1 cycle later, and a started timer counts from 1 cycle after that. The prescaler never stops.
- **Graphics:**
  - Each line is drawn in one pass at its start. When a display register changes while the line is being shown, the rest of the line is drawn again from that pixel with the new value.
  - **Supported:** text, affine and bitmap backgrounds; normal, affine and double-size sprites; both sprite mapping modes; the two windows and the sprite window; semi-transparent sprites; alpha blending; brightness fades; and mosaic, for backgrounds and sprites.
- **Frames:** a frame runs from one V-Blank to the next. Without a BIOS the game starts at cycle 826 of line 126, where the real BIOS hands over (measured by the test programs; the core running the real BIOS arrives there too).

## Verification

Uses [jsmolka's gba-tests](https://github.com/jsmolka/gba-tests) (MIT). They aren't part of this project. `tests/run_all.sh` looks for them in `../test-roms/gba/src` (or use `--gba-roms <folder>`), and skips these checks if they aren't there.

```sh
node tests/gba_test_roms.mjs ../test-roms/gba/src [--png <out folder>]
```

Timing is checked with test programs made on real consoles, [alyosha's gba-tests](https://github.com/alyosha-tas/gba-tests) and [nba-emu's hw-test](https://github.com/nba-emu/hw-test), in `../test-roms/gba/alyosha` and `../test-roms/gba/nba-hw-test`:

```sh
node tests/gba_timing_roms.mjs [--bios <file>] [--all]
```

| | Version 1.0 | Now |
|---|---|---|
| alyosha (132 programs with a verdict), built-in BIOS | 29 | 80 |
| alyosha, real BIOS file | 29 | 88 |

Of the 14 nba-hw-test programs with a verdict, 12 pass. `cancel-irq-ie` and `haltcnt` each have one line that doesn't. `tests/gba_timing_roms.json` lists the programs that pass, and those must keep passing.

Results as of version 1.0.0, without a BIOS file:

| Test | Result |
|---|---|
| arm, thumb | pass: every ARM and Thumb instruction test |
| memory | pass: mirrors, open bus and access widths |
| bios | pass: reads of the protected BIOS after start-up, a BIOS call and an interrupt |
| nes | pass: code running from video memory, pipeline, STM order |
| unsafe | pass |
| save: none, sram, flash64, flash128 | pass |
| ppu: hello, shades, stripes | pictures checked by eye: correct |

The contract test (`tests/core_contract.mjs`) passes with the Flash and SRAM test cartridges, the ARM test, and a real game. On this computer the core runs 13 to 20 times faster than real time.

### Games

A run of `tests/game_smoke.mjs` over 594 Game Boy Advance games (December 2026, 30 seconds each, pressing Start and A in turn) had no load failures or crashes.

- **Most games:** 535 had no flags in the last run.
- **Flagged, but showing a picture:** nearly all of the rest were caught on a black frame during a fade, or were still in a silent intro at 30 seconds. Each one showed a picture during a 60-second run, and the silent ones checked played sound within 60 seconds.
- **Fixed during the runs:** eight core bugs, and two missing features (the cartridge clock and mosaic).

| Bug | Games it fixed |
|---|---|
| A game's interrupt handler may set the "interrupt happened" flags through r12, which the real BIOS's wait loop leaves at 0x04000000 | Bubble Bobble - Old & New |
| Interrupts were taken on the very next instruction. On the console a newly raised interrupt arrives a few cycles later, so a loop polling VCOUNT for line 160 sees it before the V-Blank handler runs | James Pond - Codename Robocod |
| Without a BIOS file the game started at line 0, not at V-Blank as after the real BIOS. The changed start timing cured a crash that depended on timing | Space Invaders |
| A jump to address 0 (the reset vector) ran into empty memory. It now restarts the game, as the BIOS reset code does | Prince of Persia (then restarting instead of locking up) |
| A word read or write at an address that isn't a multiple of 4 used the halfwords at the address and the address + 2, not the word that contains the address, in cartridge, palette, video and sprite memory. A misaligned `ldr` in the game's animation engine read a frame count of 15 instead of 2 | Prince of Persia - The Sands of Time |
| The decompression calls took data from 0xFFFFFFFF, a table's end marker, and filled RAM with open-bus garbage. Like the BIOS, they now do nothing when the start or end of the source (start plus the length in its header) lies in the BIOS area | Riviera - The Promised Land |
| An EEPROM write was finished at once. The game holds its music back during a write, so the first V-Blank fell between two writes and ran the music before it was set up | BattleBots - Beyond the BattleBox |
| The clock games ran without a clock | Pokémon Ruby, Sapphire and Emerald (no dead-battery message), Boktai |

These showed nothing for longest:

| Game | What it needed |
|---|---|
| Diddy Kong Pilot (Beta 2) | Runs. It calls a printing routine that only Nintendo's development cartridges have, at $09FE209C; a routine that returns at once stands in for it |
| Digimon Sapphire, Digimon Rury (unlicensed) | Run. Vast Fame's cartridges have a lock on the save memory and answer past the end of the ROM (`cart_detect` in `gba_mem.c`), as mGBA's authors describe. Only the variant these two use is there; George Sango's and one Chinese Sapphire's differ |

## Known limits

- **The CPU overclock** (a player setting) makes the CPU's instructions take less time while the picture, timers, sound and DMA keep their speed. Pausing everything but the CPU once a frame for the extra time instead (as the NES and Game Boy cores do) left Kim Possible 2 with a looped object list and then a crash. While a transfer is about to start or an interrupt is on its way, a few cycles, the CPU runs at normal speed: Golden Sun: The Lost Age, Mario Golf: Advance Tour, Mario Tennis: Power Tour and others have DMA copy code to the stack and jump into it, and otherwise got there before the copy. Iridion 3D always runs at normal speed: it uses one DMA channel both for the picture's lines and for copies, and when faster it could start a copy while the channel was taken and wait for ever.
- **The cartridge clock** runs on emulated time; the player adds the time a game was closed or paused (`emu_advance_clock`). In fast forward the player holds it (`emu_hold_clock`) and moves it on by real time.
- **Clock save files are 16 bytes longer** than the game's data, because the clock is stored after it. Other emulators lay out their clock data differently.
- **The link cable** (`gba_link.c`) joins two instances of this core (see [docs/CORE_INTERFACE.md](../../docs/CORE_INTERFACE.md)), in multi-player mode and in the 8- and 32-bit normal modes. The data changes places whole, when a transfer ends. In the normal modes it only goes from the first console to the second, as the real cable grounds the first one's input. UART, the JOY bus, the Wireless Adapter and more than two consoles aren't supported, and without a cable the port does nothing.
- **Without a BIOS file, the BIOS sound-driver calls are not provided** (0x1A to 0x1E and 0x20 to 0x2A, all but SoundBias and MidiKey2Freq), nor is multiboot. Most games bring their own sound driver. A few use the BIOS's and are silent without the file: Atari Anniversary Advance, Lizzie McGuire: On the Go!, Pocket Professor, Rampage: Puzzle Attack and X-Men: Reign of Apocalypse.
- **Mid-line changes** are placed to within a few pixels, because the picture is drawn a line at a time. Palette, video memory and sprite changes during a line, and affine registers, show from the next line.
- **Timing the test programs still catch:**
  - The prefetch buffer is 1 to 4 cycles off after several memory loads in a row, and at some 128 KiB edges.
  - Interrupts that arrive during DMA can be taken an instruction early.
  - Without a BIOS file, BIOS calls take no time of their own.
  - The CPU never waits for the picture to finish with video memory.
  - The CPU's LDM quirk with user-mode registers isn't modeled.
- **EEPROM saves are always 8 KiB.** A game with the 512-byte chip uses the start of it, so its exported `.sav` file is larger than other emulators'. The player accepts the shorter files other emulators make (512-byte EEPROM saves, or clock-game saves without the clock bytes) and fills the rest with zeros; the clock then starts over.
