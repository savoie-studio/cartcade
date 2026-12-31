# Super Nintendo core

Written for this project, under its MIT licence, from public hardware documentation. Why it is our own code, and how it is built, are in [docs/decisions/0001-snes-core.md](../../docs/decisions/0001-snes-core.md).

## What it runs

- **Cartridges:** LoROM, HiROM and ExHiROM boards, found from the cartridge header (a copier's 512-byte header is skipped), with or without battery RAM (up to 128 KiB). NTSC and PAL: PAL games run at 50 frames a second with 312 lines.
- **Super FX** (GSU-1 and GSU-2): Star Fox, Yoshi's Island, Stunt Race FX, Doom, Vortex, Dirt Trax FX, Dirt Racer and Winter Gold run. The chip's RAM size comes from the extended header (32 KiB on the first boards), and the battery keeps all of it.
- **SA-1:** Super Mario RPG, Kirby Super Star, Kirby's Dream Land 3, PGA European Tour, PGA Tour 96 and Power Rangers Zeo: Battle Racers run. BW-RAM size comes from the header; type $35 carts keep it with a battery.
- **DSP-1:** Super Mario Kart, Pilotwings, Ballz 3D, Lock On, Michael Andretti's Indy Car Challenge, Super Bases Loaded 2 and Suzuka 8 Hours run. The chip's commands are our own re-implementation from their mathematics, so no firmware file is needed (see Known limits).
- **Cx4:** Mega Man X2 and X3 run. The chip is a processor that runs code from the game ROM; its instruction set follows public documentation, checked against the games' own programs. Its built-in table of constants is computed from the formulas that describe it (see Known limits): the games' boot self-test reports "IMMEDIATE ROM ERROR!" and goes on after a button press. The chip's own 3 KiB data ROM can be given instead, as the Super Nintendo's optional file in the player's BIOS panel: the core takes it only if its byte sum is the 054336h the games check (either byte order), and with it the self-test passes. Save states record which table was in use and refuse to load with the other.
- **DSP-1 to DSP-4 with the chip's firmware:** the four DSPs are one NEC uPD77C25 processor running different Nintendo programs. Given the program as a file (8 KiB, or its 6 KiB program and 2 KiB data halves; added in the player's BIOS panel, where the Super Nintendo row keeps a list of chip files), the core runs it on its own interpreter of the processor (`snes_necdsp.c`). Files are recognized by checksum; none is part of the core. DSP-2, 3 and 4 games need theirs and are refused, naming the file, without it. DSP-1 games use the DSP-1B file (the DSP-1 for Pilotwings, either if only one is given), and the computed commands above without one. DSP-2, 3 and 4 carts share the DSP-1's header code and are told apart by title (Dungeon Master is DSP-2, SD Gundam GX DSP-3, Top Gear 3000 DSP-4). With the firmware, Dungeon Master, Top Gear 3000 (its demo race) and the seven DSP-1 games played 5 minutes each with nothing flagged and save states round-tripping (19 December 2026); DSP-3 is untested, as no DSP-3 game is in the library. Save states record which firmware ran and refuse to load with another.
- **OBC1:** Metal Combat: Falcon's Revenge runs. The chip sits in front of the game's 8 KiB battery RAM and gives the game a window onto one entry of a sprite table there; its settings live in that RAM, so saves and save states hold them. The game is played with the Super Scope (below).
- **S-DD1:** Star Ocean's and Street Fighter Alpha 2's chip: its memory windows and its decompression during DMA.
- **ST010 and ST011 with the chip's firmware** (52 KiB): the DSPs' larger relative, run by the same interpreter.
- **Boards without a chip name:** the scrambling latch of the unlicensed Picachu and Pokemon Stadium carts, and files that hold the same game twice.
- **Mouse:** in either port (`emu_set_device(port, 2)`; `emu_set_pointer` then gives how far it moved). It sends its 32 bits as the real one does, and the game can change its three speeds; the faster two move half as far again and twice as far, where the real mouse has a table. The speed is in save states.
- **Multitap:** in port 2 (`emu_set_device(1, 3)`), for pads 2 to 5. $4201 bit 7 chooses which two are read, and the console's own reading gives two of them. All four read as connected.
- **Super Scope:** the light gun can be plugged into port 2 instead of a pad (`emu_set_device(1, 1)`, a host setting not kept in save states). `emu_set_pointer(x, y, buttons)` gives where it points in output pixels and its buttons (1 Fire, 2 Cursor, 4 the Turbo switch, 8 Pause). It sends its 8 bits through the port as the real one does, and when the beam reaches the aim point (dot x + 24 of the line that draws that row, as bsnes) it latches the H and V counters, if $4201 bit 7 allows. Checked with Metal Combat: its aim test puts the hit mark under the aim point.
- **SPC7110:** Tengai Makyou Zero (also its 7 MiB translation), Momotarou Dentetsu Happy and Super Power League 4 run: the memory windows, the decompressor, the data ROM reader and the multiplier/divider. Its answers are ready at once. The games start with a check of the chip on an empty save (press A, reset, press B, reset, as on the console), and it passes.
- **Cartridge clocks:** the S-RTC (Daikaijuu Monogatari II) and the RTC-4513 (Tengai Makyou Zero). The time is kept in 16 bytes after the battery RAM in the game save, and moves on by the time a game was closed (`emu_advance_clock`).
- **ST018 with the chip's firmware** (160 KiB, or its 128 KiB program and 32 KiB data): Hayazashi Nidan Morita Shougi 2. The chip is an ARM processor; the core runs its program (`snes_st018.c`). Without the file the game is refused, naming it.
- **No BIOS.** The console has none. The sound unit's 64-byte boot program is replaced by our own, which speaks the same upload protocol at the same addresses.
- **Controllers:** two pads, all 12 buttons.

## Design

| File | What it does |
|---|---|
| `snes.h` | The machine struct `g` (pointer-free: a save state is a copy of it) and the internal API |
| `snes_core.c` | The contract: header detection, power and reset, the frame loop, saves and save states |
| `snes_mem.c` | The CPU bus: the memory map in 8 KiB pages, access timing (6, 8 or 12 master cycles), the CPU-side registers, DMA and HDMA, and the line's timing events |
| `snes_cpu.c` | The 65C816, every opcode, with emulation mode and decimal arithmetic |
| `snes_ppu.c` | The PPU registers, and drawing a line: modes 0 to 7, offset-per-tile, mosaic, sprites with the 32-per-line and 34-tile limits, windows, color math, direct color, hi-res and pseudo-hi-res |
| `snes_fx.c` | The Super FX: its 16 registers and every instruction with the ALT prefixes and the one-byte pipeline, the 512-byte code cache, the pixel cache and PLOT/RPIX on the character bitmap, and its registers at $3000-$32FF |
| `snes_sa1.c` | The SA-1: its second 65C816 runs the code in `snes_cpu.c` on its own bus. Also the ROM mapper, I-RAM, BW-RAM and its bitmap view, interrupts and messages both ways, the timer, the multiplier/divider, the variable-length bit reader, DMA and both kinds of character conversion |
| `snes_dsp1.c` | The DSP-1: its data and status registers, and its commands (multiply, inverse, sine and cosine, rotations, three attitude matrices, vector lengths, and the ground-plane view: projection parameters, the Mode 7 matrix for each line, a point's place on screen and a screen point's place on the ground) |
| `snes_necdsp.c` | The DSPs' own processor, for the user's firmware: its ALU and flags, multiplier, stack, data RAM and data ROM, jumps, and the data and status registers the console sees. It runs at 7.6 MHz, catching up when the console touches it |
| `snes_spc7110.c` | The SPC7110: its registers and ROM windows, and the decompressor (an arithmetic decoder whose contexts are nearby pixels) |
| `snes_rtc.c` | The two cartridge clocks |
| `snes_st018.c` | The ST018: an ARMv3 interpreter, its memory and the ports to the console. It runs behind the main CPU and is caught up when the console reads or writes a port, and once a line |
| `snes_cx4.c` | The Cx4: its processor (24-bit registers, multiply, the call stack, reads from the game ROM, its 3 KiB of RAM), its ports, and the copy from ROM to its RAM. `snes_cx4_table.h` holds its table of constants, made by `tests/cx4_table.py` |
| `snes_apu.c` | The SPC700, its timers and ports, our boot program, and the S-DSP: BRR samples, ADSR and GAIN envelopes, pitch modulation, noise, echo with its 8-tap filter |

- **Timing.** Each bus access moves the master clock on by its cost. The points in a line where something happens (DRAM refresh, drawing, HDMA, H/V timer IRQs, the next line) fire as the clock passes them, so a game sees them at the right access. A frame ends when V-Blank starts.
- **The Super FX** runs for the master cycles each CPU access takes, at about one byte a cycle from its cache and five or six from ROM or RAM (half speed when CLSR is 0). While it runs with the ROM or RAM, the CPU reads its fixed interrupt vectors instead of ROM and can't reach its RAM; STOP raises an IRQ unless CFGR masks it.
- **The SA-1** runs alongside the main CPU, for the master cycles each main-CPU access takes: 2 a cycle for ROM and I-RAM, 4 for BW-RAM. Its waits for the main CPU's accesses aren't counted. While it runs an instruction, `snes_cpu.c` points at its registers and bus, and puts the main CPU back afterwards.
- **The DSP-1 without firmware** has its results ready at once, and its status register always reads "ready". It sits at $00-$1F:$6000-$7FFF on HiROM boards, $30-$3F:$8000-$FFFF on LoROM boards up to 1 MiB, and $60-$6F:$0000-$7FFF on larger LoROM boards (Super Bases Loaded 2).
- **The Cx4** runs a program to its end when the CPU starts it, then reads as busy for about as many master cycles as the program took (the games wait for it with interrupts off).
- **The sound unit** runs behind the main CPU and is caught up before the main CPU reads or writes a port, and at the end of each frame, so each sees the other's writes in order.
- **A line is put together** from numbers whose top bits are the pixel's rank among the layers and whose low bits are its color, so the front pixel is simply the largest, and eight pixels are compared at once. The sub screen is made only when color math needs it.
- **The picture** is drawn a line at a time, its layers from the registers as they are at dot 128, the middle of the line. On the console a write during a line changes only the pixels after it, so the middle keeps the error under half a line: a write late in a line (an IRQ handler setting up a split, say) waits for the next line, and HDMA, which writes in H-Blank, takes effect on the next line as it should. The registers that put the layers together (brightness, screens, windows, color math) do change partway along the line, at the pixel where they were written. It is 512 pixels wide (normal pixels doubled, aspect 4:7) and 224 or 239 lines tall, or twice that when interlaced: each frame draws one field's lines and keeps the other's.

## Verification

- `tests/snes_synthetic_rom.mjs` builds a small test cartridge of our own and checks it. The cartridge uploads a program to the sound CPU through the boot program; the screen turns green only if that program answers. It also writes battery RAM and reads the joypad. Then the cartridge goes through the core contract test (70 checks, including save states loaded into a fresh instance).
- `tests/snes_timing.mjs` checks multiply and divide step by step, what DMA and HDMA cost, and that the main and sound CPUs never miss a byte they echo to each other, with a cartridge of our own.
- `tests/snes_test_roms.mjs` runs public test programs from `../test-roms/snes`: [gilyon's](https://github.com/gilyon/snes-tests) (the CPU, emulation mode included, and the sound CPU) and [PeterLemon's](https://github.com/PeterLemon/SNES) CPU, sound CPU, Super FX and memory-map ones. All 69 pass.
- `tests/cartridges.mjs` checks the SPC7110 with a known text packed in each of its three modes, its registers, both clocks, and that the ST018 game asks for its file.
- `tests/snes_state_coverage.py`: every changeable variable is in `g` or listed, with its reason, in `SNES_STATE_EXCLUDED`.
- The core contract also passes with Super Mario World, A Link to the Past and F-Zero, and with the Super FX games Star Fox, Yoshi's Island, Stunt Race FX, Doom, Vortex, Dirt Trax FX, Dirt Racer and Winter Gold, with all six SA-1 games (6 to 8 times real time), with the seven DSP-1 games, and with Mega Man X2 and X3.
- `tests/snes_draw.mjs` draws 300 random scenes in every mode, with registers changing along the line, and compares them with a kept checksum. `tests/snes_gauss.py` checks the sound chip's interpolation table, which the core computes, against the 512 measured values.
- Speed: 1,000 to 1,700 frames a second in Node for most games, 17 to 28 times real time, and about 500 with an SA-1.

### Games

A run over the 803 games in the test library (`tests/game_smoke.mjs`, 20 seconds each with Start and A pressed in turn, then 45 seconds for those still blank), 17 December 2026, after Super FX, SA-1, DSP-1 and Cx4 support:

| Result | Games |
|---|---|
| Ran with no flags | 773 |
| Refused: an extra chip in the cartridge | 6 |
| Refused: unlicensed carts whose headers claim a chip | 2 |
| Flagged: blank, frozen or silent at the end | 22 |

Each of the 22 still flagged was looked at, and 19 run properly:

- **Frozen (9):** a menu, name entry or still scene waiting for a button the test doesn't press (The Humans, Kick Off, Mario's Time Machine, Micro Machines, The Pagemaster, SeaQuest DSV, Super Solitaire, Theme Park, War 3010).
- **Blank (10):** long black pauses in the intro, or a screen the test's button presses lead to. Bill Walsh College Football, F1 World Championship Edition, Harvest Moon, Justice League Task Force, NFL Quarterback Club 96, Operation Europe, RoboCop versus The Terminator, Super Black Bass, The Tick and World Soccer all reach menus or play when run longer or with other presses.
- **Not working then (3):** the unlicensed Picachu and Pokemon Stadium carts, and X-Men vs. Street Fighter, a pirate cart whose header claims a Super FX it doesn't use. All three run now.

Fixed while working through the flags (17 December 2026):

- The CPU looks for interrupts just before an instruction's last cycle. So one more instruction runs after CLI, PLP, REP or SEP lets IRQs in (Marko's Magic Football crashed without this), and after an NMI that comes in that last cycle, whose flag a read of $4210 in the same cycle still sees (Football Fury waits for that and stayed black).
- The DMA registers start as $FF, not 0. Super Soccer switches on HDMA channels it never set up, and as zeros they darkened the screen.
- An interrupt enabled by a write to $4200, or raised during a DMA started by a write to $420B, now waits one instruction, as on the console. Without this, War 2410, War 3010, WWF WrestleMania and Super Aleste hung in WAI, and Zool's NMI handler ran into the next NMI and overran its stack.
- The two PPU chips have their own open bus: Natsume Championship Wrestling polls $213D and hung on the CPU's.
- The sound CPU runs an instruction once its clock has reached the instruction's end, so a port it writes is seen at the right time. The Quintet sound driver (ActRaiser 2, Illusion of Gaia, Robotrek, Terranigma) reads a port three cycles after echoing a byte; before this its song data was corrupted and the games hung or were silent.
- Horizontal background scroll lost bit 2 of the low byte (the register kept 10 bits of the in-between value the second write reads back), so a scrolling background jumped back 4 pixels on some frames. Super Mario World's backgrounds shook while scrolling.
- Lines were drawn from the registers as they were at H-Blank, so a write late in a line changed the whole line. In Super Mario World's Yoshi's Island 4, the status-bar IRQ sets layer 3's horizontal scroll just before that point and the vertical scroll just after, and a black line slid across under the status bar. Lines are now drawn from the registers at mid-line. Super Tennis and Prehistorik Man lose a stray line too.
- Stunt Race FX (a Super FX cart whose header gives an unusual chip code) is now refused by name; since Super FX support it runs.
- A DMA still going when V-Blank starts now pauses there and goes on at the next frame's first step. Star Fox copies its picture with a DMA that runs past V-Blank, so the frame ended late and the next picture's top lines were drawn too early (they then also went missing from save states).

The test's output is a reason to look, not proof of a fault, and 45-second runs with fixed button presses can't show every problem.

## Known limits

- **The CPU overclock** (a player setting) makes the CPU's own reads, writes and internal cycles shorter, so it runs faster while the PPU, sound chip, timers, DMA and cartridge chips keep their speed. From any access to the sound chip's ports until 32 lines after the last one the CPU runs at its normal speed, because games time their talk with the sound chip by the CPU. Reads of the V-Blank, interrupt and beam-position registers ($4210-$4212, $2137, $213C-$213F) also run at normal speed for a moment: such loops only wait for the picture, and Nigel Mansell's World Championship Racing counts them through a V-Blank to tell which console it is on, and stops if the count is high. An IRQ handler runs at normal speed for its first 2 lines: games time mid-picture changes by IRQs, and faster, Super Mario World's status-bar IRQ wrote BG3's horizontal scroll before line 37 was drawn and its vertical scroll after, a line with half the new scroll under the item box (at 100% both land after the draw, from dot 249; with the hold, from dot 259 at 150% and 200%). It costs a little: The Lost Levels' late frames over 5 minutes went 190 → 119 → 95 at 100/150/200%, against 106 and 85 without it. It starts 10 seconds after power-on or a reset: many games send the sound chip its program, wait a set number of loops, and then ask for more, and when faster they ask before it listens and wait for ever (Zombies Ate My Neighbors, B.O.B., Tuff E Nuff, Super Valis IV, Earth Defense Force, Wings 2, Tecmo Secret of the Stars, Power Drive). Aero the Acro-Bat, Chester Cheetah: Wild Wild Quest and Super International Cricket stop later too, and always run at normal speed. The player offers up to 200%; at 300% Lord of the Rings's music upload still hangs. Pausing everything but the CPU for the extra time, as the other cores do, broke games' talk with the sound chip: Super Metroid gives up waiting for it after a count of loops, Lord of the Rings's music upload hangs, and Dirt Racer never starts its music. All 256 opcodes were checked against the 65816 cycle table (native 8- and 16-bit, direct page off a page boundary: 768 cases, none differ), so the slowdown games show at 100% is the console's own.
- **Cartridge chips** other than those listed under "What it runs" are not emulated (see above).
- **The DSP processor** runs one instruction per 7.6 MHz clock, a timing from other emulators rather than measured; its serial port is not emulated (the cartridges don't use it).
- **The Cx4's table of constants** is computed from the published formulas (rounded down, which matches each part's documented first and last values). The real table differs somewhere: its byte sum, which Mega Man X2 and X3 check at boot, is 054336h, and ours is 054533h. So, without the chip's data ROM file, the games show a self-test error at boot until a button is pressed, and a sine, square root or reciprocal can be one off in its last bit. Cx4 timing is approximate.
- **DSP-1 results** are worked out in floating point, not with the chip's own tables and approximations, so a result can differ from the chip's in the last bit or so. Where a view is clipped (a nearly flat view of the ground), the raster offset is an approximation. Its data-ROM dump (command 1Fh) returns zeros.
- **SA-1 timing** is approximate: bus conflicts between the two CPUs aren't counted.
- **Super FX timing** is approximate (per byte, not per bus cycle), and its RAM-buffer and multiply timings are simplified.
- **Mid-line changes** to scrolling, tile maps and backgrounds' settings, unlike those to brightness, windows and colors, apply to a whole line: a game that changes one partway along a line shows it a line early or late.
- **Interlace** shows both fields together, so moving objects have combed edges, which a TV's glow would hide.
- **Timing details** that few games depend on are simplified: the timer IRQ position is approximate, and HDMA's start-of-line overhead is close but not exact.
- **Sprite time-over** drops the later sprites on a line, which may not match the console in every case.
