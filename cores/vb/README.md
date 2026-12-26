# Virtual Boy core

Written for this project, under its MIT licence, from Guy Perfect's [Virtual Boy - Sacred Tech Scroll](http://perfectkiosk.net/stsvb.html), a public description of the hardware.

## What it runs

- **Cartridges** of 1 KiB to 16 MiB (`.vb`, `.vboy`). There is no BIOS.
- **Saves:** 16 KiB, for games whose code uses the place save memory is at. A few without saves look the same, and get a save that stays empty.
- **Controller:** both D-pads, A, B, L, R, Start and Select. The right D-pad has the places of the Nintendo 64's C buttons.
- **Views** (`emu_set_view`): either eye's picture, both for red and cyan glasses, or side by side.
- **Link port:** as with nothing connected.

## Design

| File | What it does |
|---|---|
| `vb.h` | The machine struct `vb` (pointer-free: a save state is a copy of it) and the internal API |
| `vb_core.c` | The contract: loading, reset, the frame loop, the views, save states, cheats |
| `vb_cpu.c` | The V810 processor: whole numbers, floats, bit strings, exceptions, and the time its instruction cache saves |
| `vb_mem.c` | The memory map and its waits, the timer, the controller, the link port |
| `vb_vip.c` | The picture chip: backgrounds, moving and bending worlds, objects, brightness |
| `vb_vsu.c` | The sound chip: five wave channels, one of which can slide or follow a table, and noise |

A frame of the contract is one of the console's display frames: 20 ms, 50 a second. Both eyes' pictures come from it, though the console shows them a few milliseconds apart. Drawing goes 8 lines at a time, in step with the processor, so a game that changes something while the picture is drawn sees it from the next 8 lines on.

## What is estimated

The document gives no exact times for drawing, for waits on the picture's memory, or for floats and bit strings within their ranges. The core uses values in the middle, and has not been compared with a real console. The lights' brightness goes through a square root, close to the curve that screens expect.
