# Pokémon Mini core

Written for this project, under its MIT licence, from [pokemon-mini.net's hardware documentation](https://www.pokemon-mini.net/documentation/) and from watching what the console's own startup program changes. No emulator's code was used.

## What it runs

- **Cartridges:** `.min` files of 8 KiB to 2 MiB. All eleven games that came out run.
- **BIOS:** optional. With the console's own 4 KiB file, games start through it. Without one, `pm_bios.c` leaves the machine as that program does and answers the calls games make: sleeping, switching off, contrast and drawing speed. The logo at the start is on the cartridge, so it shows either way. A save state only loads with the same choice.
- **Buttons:** the D-pad, A and B; C is R, shaking the console is L, and the power button is Select. Switching off is how games save and end, and the same button starts them again.
- **Saves:** the 8 KiB of serial EEPROM, which every game shares on a real console, and 8 bytes for the clock. Each game has its own here.
- **Clock:** the count of seconds goes on while the game isn't running.
- **Motor:** it reaches controllers through `emu_rumble()`.

## Design

| File | What it does |
|---|---|
| `pm.h` | The machine struct `pm` (a save state is a copy of it) and the internal API |
| `pm_core.c` | The contract, the buttons, the frame, save states, cheats |
| `pm_cpu.c` | The processor, a Seiko Epson S1C88 at 4 MHz |
| `pm_mem.c` | The memory map, registers and interrupts; the port with the save memory and the motor |
| `pm_time.c` | The three timers, the clocks, and the sound, which is the third timer's output |
| `pm_video.c` | The picture chip (map and sprites) and the screen's controller |
| `pm_bios.c` | Stands in for the BIOS |

A frame is one round of the picture chip's counter, 72 a second. Games draw in every second to twelfth round; the processor stands still while the chip draws and copies.

**The screen** knows only black and white. Games make gray by showing a dot in every second picture, which the real screen is too slow to follow. Copying that slowness alone smears everything that moves, so the core looks for dots that changed in each of the last three pictures and gives them a steady gray. All others follow quickly.

**Interrupts.** After the return from one, the next instruction always runs before another gets in. Pokémon Party Mini depends on it: its timer interrupt returns more slowly than the timer counts for a moment, and the game would never go on.

## What is missing or estimated

- **Infrared:** two consoles can't be connected. The receiver sees no light, so games say that nobody answered.
- **Estimated:** how long the drawing takes, the screen's speed and shades, and the loudness. Nothing was compared with a real console.
