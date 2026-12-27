# Game & Watch core

Written for this project, under its MIT licence. What the chips do, and how each game is wired, was learned from MAME's sources, read as a description; no code was copied.

## What it runs

- **Programs** of Sharp's 4-bit chips: the SM5A (1,856 bytes), SM510 (4,096 bytes), and SM511 and SM512 (4,096 bytes and 256 more for the tunes). A table in `gw_core.c` knows each game by its program's checksum, and says which chip it has and how its buttons are wired. The units from 2020 and 2021 are different machines, and are refused.
- **Files:** a ZIP as MAME has them, with the program, the tunes, and a drawing (SVG) of each screen whose shapes are named after the chip's outputs. Folders inside hold other versions and are left alone. The player reads the ZIP and hands the core the program.
- **Buttons:** the D-pad, A or B for the action button, Start for Game A, Select for Game B, L for Time and R for Alarm. In games with two buttons for each hand, up and down are the left hand's, and X and B or the right stick the right hand's. A soft reset is the ACL switch.
- **Two games can have one program:** Egg and Mickey Mouse, Donkey Kong Circus and the panorama Mickey Mouse, and the crystal and wide versions of three games. Those share save states.

## Design

| File | What it does |
|---|---|
| `gw.h` | The machine struct `gw` (a save state is a copy of it) and the internal API |
| `gw_core.c` | The contract, the table of games, the buttons, the speaker, the screen's slow liquid, save states, cheats |
| `gw_cpu.c` | The processors, their clock divider, screen outputs and tune player |
| `gw_picture.c` | Draws the segments between the layers of the artwork |
| `player/js/gw.js` | Turns the drawing and the artwork into what `gw_picture.c` needs |

One tick is one of the watch crystal's 32,768 a second, and a frame is 546 of them (60.01 a second).

**The screen.** The chip refreshes a segment's output 1,024 times a second. Liquid crystal is slower: a segment takes about 25 ms to go dark and twice that to clear. So each has a level that moves toward on or off, and what is drawn follows it. That is also what hides that some programs clear their screen for a moment while they redraw it.

**The picture.** Printed backgrounds, gradients, shadows and the case don't move, only the segments do. So the player works out, between each two layers of segments, one color to multiply by and one to add for every dot. The core then redraws only the 32 by 32 dot tiles where a segment or a button changed: around 0.1 ms for a frame, 5 at worst. Pictures go up to 1,600 by 1,200 dots.

The picture is not part of a save state, so states work with any view or artwork.

## What is estimated

The liquid's speed, and the loudness. Nothing was compared with a real unit.
