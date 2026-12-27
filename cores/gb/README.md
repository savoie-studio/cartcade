# Game Boy / Game Boy Color core

Written from scratch for MULTI_EMU. It's freestanding C with no C library, built to `player/cores/gb.wasm`.

## What it runs

- **Consoles:** by default a game whose header has the Color flag (byte 0x143, bit 7) runs on Game Boy Color hardware, including double speed, VRAM and WRAM banks, color palettes and HDMA, and any other game on the original monochrome Game Boy. `emu_set_model` (from the next load or reset) puts every game on one console: Game Boy, Game Boy Color, Game Boy Advance or Super Game Boy. A monochrome game on Color hardware runs in its compatibility mode: Color features locked, and its shades shown through one background and two sprite palettes. The Advance is a Color that starts with 1 more in register B, which is how games detect it.
- **Super Game Boy** (`gb_sgb.c`): palettes, colored areas, borders, screen masks and up to 4 controllers. The picture is 256×224 once a game has sent its border. The unit's sound commands, its own menus and borders, and programs a game sends to the Super Nintendo's processor are not done. Color-only games still run on a Color.
- **Boot files are optional.** The core takes one for each console (256 bytes, or 2,304 for the Color and Advance) and names it by checksum; a Color one can stand in for the Advance's. Super Game Boy files are refused. Without a file the core starts in the state the boot ROM leaves behind, and compatibility mode uses palettes made for this project. A cartridge without the Nintendo logo or a right header checksum, which would stop a real console, skips the boot file. A save state depends on the boot file only while that file is still running.
- **Cartridges:** no mapper, MBC1 (including multicarts), MBC2, MBC3 with the real-time clock, MBC5, and Hudson's HuC1 (its infrared port always reads "no light", so the two-player infrared features find no partner). `gb_chips.c` adds MBC6 (four small windows and a flash chip), MBC7 (tilt sensor and EEPROM), HuC3 and TAMA5 (clocks) and the Game Boy Camera. MBC5 rumble works. The MMM01 (several games behind a menu) follows Pan Docs, including files with the menu first and menus that call themselves MBC3. MBC6 is refused with a message that names the type.
- **Game saves:** battery-backed cartridge RAM. For MBC3 with the clock, the clock registers follow the RAM in the common 48-byte footer that other emulators also use.
- **Sound:** 4 channels (Pulse 1, Pulse 2, Wave, Noise), each with its own volume control in the player, filtered to 48 kHz so that high notes leave no false tones (`cores/common/emu_sound.h`).
- **Input:** one port with 8 buttons. If opposite directions are pressed together, they cancel out.

## Design

- **Files:** `gb_cpu.c` (SM83 processor), `gb_bus.c` (memory map, timer, DMA, serial, MBC1 to MBC5, HDMA), `gb_chips.c` (the other cartridge chips), `gb_sgb.c` (Super Game Boy), `gb_link.c` (the link cable), `gb_ppu.c` (graphics), `gb_apu.c` (sound), `gb_core.c` (the MULTI_EMU interface).
- **One struct holds the whole machine.** All machine state is in `GB g` (`gb.h`), which contains no pointers. A save state is a ROM hash plus a copy of that struct, and loading checks its index fields before use. `tests/gb_state_coverage.py` checks that every other changeable variable is listed with the reason it isn't machine state.
- **Timing is per M-cycle.** Every memory access takes one M-cycle. The timer, DMA and serial port advance first, then the graphics, sound and clock chip advance 4 dots (2 in double speed). Reads of graphics registers, VRAM and OAM see the graphics state from before that cycle's dots. In most M-cycles nothing happens but counting; `count_quiet` in `gb_bus.c` works out how many of those come next, and they are counted together, when something happens or asks (`time_settle`). The sound runs only when its registers are used or a frame ends (`apu_sync`).
- **The link cable** joins two instances of this core (see [docs/CORE_INTERFACE.md](../../docs/CORE_INTERFACE.md)). The bits of a byte are timed one by one, but the two bytes change places whole, when the last bit is due. A console that isn't listening answers 0, and one that sends by its own clock at the same moment answers $FF, as in SameBoy; Pan Docs doesn't say, and it hasn't been checked on a console. In Pokémon Red and Blue, pressing A in the very same frame on both makes both send by their own clock, and they miss each other; any gap works.
- **Graphics:** the line timing is exact, including mode changes, the STAT interrupt line and its edges, the LYC latch, the monochrome STAT-write bug, and the mode 3 length with sprites, scroll and window. A line is drawn in one pass when mode 3 ends, unless the game writes a picture register while it is being drawn: then it is drawn again dot by dot, with each write taking effect at its own dot. In 40 real games both ways gave the same pictures, apart from two whose timing drifts by about a dot.

## Verification

Uses the public [game-boy-test-roms](https://github.com/c-sp/game-boy-test-roms) collection, v7.0 (MIT). It isn't part of this project: `tests/run_all.sh` looks for it unpacked in `../test-roms/gb/extracted` (or use `--gb-roms <folder>`), and skips these checks if it isn't there.

```sh
node tests/gb_test_roms.mjs ../test-roms/gb/extracted [filter] [--quiet]
```

The script knows which tests fail today. It exits with an error if any other test fails, or if a known failure starts passing, so the list stays current. Results as of version 1.0.0 (131 of 162):

| Suite | Passed | Notes |
|---|---|---|
| Blargg | 5/7 | cpu_instrs, instr_timing, mem_timing, mem_timing-2 and halt_bug pass. dmg_sound passes 9 of 12 parts. oam_bug fails. |
| dmg-acid2, cgb-acid2 | 2/2 | |
| Mooneye (all tests that apply to the monochrome model) | 94/94 | CPU, timer, interrupts, graphics timing, OAM DMA, serial, boot state, every MBC test and the multicart |
| rtc3test | 3/3 | Every clock test passes, including sub-second timing |
| scribbltests, turtle-tests, little-things, mbc3-tester | 8/8 | |
| Mealybug Tearoom | 16/24 | Registers changed in the middle of a line. Most of the rest differ by 2 to 100 pixels |
| cgb-acid-hell, strikethrough | 0/2 | 2 and 7 pixels differ |
| AGE | 3/22 | Exact timing on specific Color revisions |

The contract test (`tests/core_contract.mjs`) passes with a Color game, a monochrome game, MBC1 and MBC2 save RAM, and the MBC3 clock. On this computer the core runs 26 to 42 times faster than real time.

### Games

`tests/game_smoke.mjs` plays a whole folder of games headless, 30 seconds each, pressing Start and A in turn. It flags games that fail to load, lock the CPU, end on a blank screen or stop changing, and writes a contact sheet of every game's last frame. A flag is a reason to look, not proof of a fault.

```sh
node tests/game_smoke.mjs player/cores/gb.wasm <out folder> <game folder>...
```

A run over 2,870 Game Boy and Color games (December 2026) found five core bugs, all fixed. The table names games checked against each fix; the fixes together cured 32 games that used to lock up.

| Bug | Games affected (examples) |
|---|---|
| `EI` then `HALT` with an interrupt waiting damaged the interrupt handler's first instruction | Game & Watch Gallery 3, Spider-Man, Tail 'Gator |
| LYC=0 matched twice per frame (on line 153 and again on line 0), so line interrupts nested without end | Final Fantasy Legend |
| On the Color console, an OAM DMA from work RAM blocked reads from ROM, which is on a separate bus there | Wizardry I–III, Snow White, Woody Woodpecker, RoboCop |
| The HDMA source and destination restarted from the values last written instead of continuing | (found by reading the code during the run; no game flagged) |
| The sound mix could clip when all channels swung at once | Any loud game |

After the fixes, no licensed game locks up. Of the 2,870:
- **2,585 games** finish with no flags.
- **25 games** are refused because they use cartridge chips the core doesn't support (HuC1, HuC3, Camera, MBC7, TAMA5, MMM01). Since then all are supported. HuC1: its 12 games in the test library load and play for 5 minutes with save-state round trips and nothing flagged that wasn't checked by hand.
- **14 games** lock up, all unlicensed Taiwanese cartridges. Those usually use custom, copy-protected mappers.
- **The rest** end on a menu, a name entry screen or a slow logo when the 30 seconds run out. A sample of them was checked by eye.

Shrek - Fairy Tale Freakdown's black first 15 seconds, long unexplained, led to a sixth: a copy to the picture memory of $80 blocks, the largest, copied nothing (`tests/gb_copy.mjs`). Of 484 Color games, 56 look different with it fixed.

## Known limits

- **The CPU overclock** (a player setting) adds CPU time as line 0 begins, with the timer, link port, picture, sound and clock chip paused. OAM DMA keeps running, as the CPU sees its bytes on the bus while it runs. It stops while a Super Game Boy reads a border or palettes off the screen, and for 45 frames after a game asks for more controllers (how games detect it), as games time both by the CPU.
- **Mid-line effects** are drawn, but 8 Mealybug tests, cgb-acid-hell (2 pixels) and strikethrough (7) still differ slightly. A sprite table changed while a line is drawn isn't covered.
- **Monochrome-only hardware bugs aren't emulated:** the OAM corruption bug, and wave RAM access while the wave channel plays (dmg_sound parts 09, 10 and 12). No released game is known to depend on them.
- **Color revisions:** the core models one Color revision. It doesn't model the timing differences between revisions that the AGE tests check.
- **Consoles:** the Advance's own sound mixing isn't imitated. Mooneye's `vblank_stat_intr-C` fails, and `boot_div` for the Color and Advance passes without a boot file but not after the real one, which takes slightly longer here than on the console. Zerd no Densetsu locks up on a Color or Advance, as on the real ones: it relies on a monochrome-only quirk.
- **The clock runs on emulated time**, because a core must be deterministic and can't read the computer's clock. The player adds the time a game was closed or paused (`emu_advance_clock`), and writes the time into an exported save's footer. In fast forward the player holds the clock (`emu_hold_clock`) and moves it on by real time.
- **Unsupported cartridge types:** the custom mappers of unlicensed cartridges.
- **MBC6 (Net de Get):** the Mobile Adapter isn't emulated, so its minigame downloads aren't available; the 15 built in play. The game save holds the RAM and the whole flash chip (about 1 MiB).
