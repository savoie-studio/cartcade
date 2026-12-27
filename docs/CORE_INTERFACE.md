# The core interface

Every system (NES, Game Boy, and so on) is a **core**: plain C compiled to its own WebAssembly module. The player knows nothing about any console; it talks to every core through the same set of functions. The exact definitions are in [`cores/common/emu_core.h`](../cores/common/emu_core.h). This page explains how they're used.

## Rules for a core

- **Freestanding C by default.** There's no libc and no browser API. [`cores/common/emu_common.c`](../cores/common/emu_common.c) provides `memcpy` and similar functions, a memory allocator (`emu_alloc`), error text and the save-state format.
- **The C library, when needed.** A core that needs it sets `HOSTED=1` in `cores/<name>/core.conf`. It's then built as a WASI "reactor", and the host calls its exported `_initialize` once before anything else. It must still **import nothing**, and `build.sh` fails if it does. No core needs it today.
- **Extra exports for test tools.** `EXTRA_EXPORTS=(name ...)` in `core.conf` exports more functions, such as the Game Boy core's serial log and "test finished" signal. The player never uses them.
- **One game per instance.** The player creates a fresh module instance for every game it loads. A core never unloads a game or frees memory.
- **Deterministic.** The same ROM and the same input on each frame must produce the same video, audio and save memory. Never read clocks or random sources.
- **Everything the machine is goes into the save state.** If a value affects future frames, it belongs in the state. Settings that the user controls, such as channel volumes, don't.
- **No pointers inside saved structs.** Store offsets or bank numbers, and rebuild pointers after loading.

## Call sequence

```
[_initialize()]                    only if the module exports it (hosted cores)
emu_info()                         read any time
[emu_bios_buffer(n) → write → emu_load_bios(n)]   only if info.bios ≠ NONE and the user set a BIOS file
emu_rom_buffer(n) → write ROM → emu_load_rom(n)
emu_info()                         read again: fps_num/fps_den may now match the game
[write emu_save_ram()]             restore a game save, before the first frame
loop:
  emu_set_input(port, buttons)     for each port
  emu_run_frame()
  read emu_video_* and emu_audio_*
  occasionally read emu_save_ram() to persist it
```

These can be called between frames at any point:
- `emu_reset(0)`: the console's reset button
- `emu_reset(1)`: a power cycle
- `emu_state_save()` and `emu_state_load(n)`
- `emu_audio_channel_volume(i, v)`
- the optional cheat functions: `emu_ram_count`, `emu_ram_address`, `emu_ram_size`, `emu_ram_find`, `emu_rom_patch` and `emu_rom_unpatch` (described in [`cores/common/emu_common.h`](../cores/common/emu_common.h)). ROM patches are a host setting, like channel volumes, so they never go in a save state.
- `emu_advance_clock(seconds)`, for a core whose cartridges can hold a clock: moves it on by time the game wasn't running and returns 1, or returns 0 if this cartridge has none. The core runs clocks on emulated time, so it stays deterministic; the player measures the real time a game was closed, paused or asleep and calls this between frames. Such a core also exports `emu_hold_clock(on)`: while on, frames don't move the clock. The player sets it in fast forward and gives the clock real time instead.
- `emu_set_model(which)`, for a core that covers several consoles (the Game Boy's): 0 the one each game was made for, else a console by number (1 Game Boy, 2 Color, 3 Advance, 4 Super Game Boy). It takes effect at the next load or reset, and the save state must record the console and refuse another's.

- `emu_set_device(port, kind)`, for a console with more than pads for its controller ports: puts a pad or an accessory in one (the kinds are in [`emu_common.h`](../cores/common/emu_common.h)). A host setting, not in save states. `emu_wanted_device()` returns the kind the loaded game is made for, or 0. Before a frame, `emu_set_pointer(x, y, buttons)` gives where a gun or a paddle points in output pixels (-1: away from the picture), or how far a mouse moved.
- a console with disks to turn over (the Famicom Disk System): `emu_disk_sides()` is how many sides the loaded game has, 0 for a cartridge, and `emu_disk_side()` the one in the drive or on its way in, from 0 (-1: none). `emu_set_disk(side)` takes the disk out and puts that side in a moment later. The side in the drive is part of save states. With `emu_set_disk_auto(1)`, a host setting, the side a game asks for goes in by itself. The save (`emu_save_ram`) is the whole disk as the game has changed it.
- `emu_set_region(which)`, for a console sold at two speeds whose games don't always say which they are for (the NES): 0 as the game's file says, 1 for 60 Hz, 2 for 50 Hz. It takes effect at the next load or power cycle, and `emu_info`'s frame rate changes with it. Save states load on either
- the optional cartridge extras: `emu_cart_extras()` says what the cartridge has (1 tilt sensor, 2 gyro sensor, 4 motor, 8 camera, 16 light sensor, 32 card reader). Before a frame, `emu_set_tilt(x, y, spin)` gives how the console is held (1024 is 1 g, or full twist) and `emu_set_light(level)` the light; after it, `emu_rumble()` is how much of the frame the motor ran (0 to 255). `CameraFeed` in `player/js/extras.js` fills the camera's picture. For the e-Reader's cards, the host puts what one strip of dots holds (1872 or 2912 bytes) in `emu_card_buffer()` and calls `emu_card_scan(size)`, which returns 0 if it isn't a strip; `emu_card_state()` says whether the game is filming (1) and a card is in the slot (2), and whether the last one was seen to its end (4). `CardStack` in `player/js/cards.js` does that.

- `emu_set_view(which, rgb)`, for a console with a picture for each eye (the Virtual Boy): 0 the left eye's, 1 the right eye's, 2 both in one for red and cyan glasses, 3 side by side, 4 side by side with the eyes swapped. `rgb` is the brightest dot's color, 0xRRGGBB. A host setting, and the video buffer changes at once.
- `emu_picture_buffer(size)` and `emu_load_picture(size)`, for a console whose screen is a drawing (the Game & Watch): a prepared picture from the player, at any time after the game. `cores/gw/gw_picture.c` describes it. It is a host setting, not part of a save state, and may change the video size.
- `emu_set_stick(port, x, y)`, for a system with an analog stick: -80 to 80, right and up positive, before each frame. Such a core sets bits 16–19 of `info.buttons`.
- `emu_set_accessory(port, kind)`, for a console that tells what each port holds (the Nintendo 64): 0 nothing, 1 a controller, 2 one with a Controller Pak (port 1 only), 3 one with a Rumble Pak, 4 one with a Transfer Pak. A host setting, not part of save states. `emu_port_rumble(port)` then stands in for `emu_rumble()`.
- the link cable, for handhelds that have one (Game Boy and Game Boy Advance). The other console is a second instance of the core, and `player/js/link.js` runs the two in turns. `emu_link_plug(end)` puts the cable in between frames (1 or 2: which end; on the Advance 1 is the parent) or takes it out (0). While it is in, `emu_link_run(time)` takes the place of `emu_run_frame`: it runs for about that long, beginning a frame if none is open, and returns 1 if the frame ended, 2 if a transfer this console clocks is due, or 3 for both. A core with one due doesn't run on until it is settled: once the other console has come as far (`emu_link_time`, in the console's own clock ticks, wrapping around), the player gives `emu_link_bits()` and `emu_link_sent()` of the first to `emu_link_answer(bits, data)` of the other, and what that returns to `emu_link_finish(data)`. `emu_link_slice()` is how far one console may run ahead of the other without missing anything. `emu_link_lines()` is what the other console can see between transfers, passed to its `emu_link_see(lines)` when it changes. None of this is in save states: the player makes none while two consoles are linked. With the printer (`player/js/printer.js`, which answers each byte itself) it does: a state made in the middle of a byte costs at most a packet, which games send again or report.
- the Game Boy cartridge in a port's Transfer Pak: write the game to `emu_gb_cart_buffer(port, size)`, then `emu_gb_cart_load(port, size)` puts it in (size 0 takes it out). Its save is at `emu_gb_cart_save(port)`, `emu_gb_cart_save_size(port)` bytes, laid out as the Game Boy core's; `emu_gb_cart_advance(port, seconds)` moves its clock on. The cartridge and its save are the host's, not part of save states.
- `emu_ram_swapped()`, for a core that keeps a big-endian console's memory in swapped words: the byte at offset i of a RAM block is at i ^ this value.

## Video and audio

- **Video** is in RGBA8888 format: the bytes in memory are R, G, B, A for each pixel, starting at the top-left. The frame size may change from one frame to the next (the SNES does this), but never exceeds `max_width` × `max_height`. `pitch` is the number of bytes per row. A core with an interlaced picture exports `emu_video_interlaced()`: 1 while the picture has two lines in the height of one, so the player keeps its shape.
- **Audio** is interleaved stereo signed 16-bit, at `info.audio_rate`. Each frame produces about `audio_rate ÷ fps` stereo samples. The player resamples to the device's rate and makes tiny adjustments so the two clocks never drift apart.
- **Channels**: a core names its sound sources, such as "Pulse 1" or "Noise", so the player can show a volume control for each. Volume runs from 0 (mute) to 512, and 256 is normal.

## Input

Every system uses one shared virtual controller with 12 buttons: Up, Down, Left, Right, A, B, X, Y, L, R, Start and Select. These are bits 0–11, in that order. Bits 12–15 are the Nintendo 64's C buttons (up, down, left, right), whose Z button is X, or the Virtual Boy's right D-pad, or, up and down, the right hand's buttons on a Game & Watch. Bits 16–19 only say that there is an analog stick; the player gives its position with `emu_set_stick`. `info.buttons` says which of them the system has. Controller mapping in the player targets these virtual buttons, so a mapping works the same way for every system.

## Save states

`emu_common` provides a container format:

```
"MEMS"  format=1  system_id[8]  core_state_version
chunk:  tag[4]  length  data  (padded to 4 bytes)
...
```

A core writes named chunks, such as `CPU `, `PPU ` and `SRAM`, and reads them back by tag. To load a state:

Use `emu_state_reserve` to fill a large chunk piece by piece.

1. `emu_state_open` checks the header, the system and that every chunk fits.
2. The core checks `core_state_version` (`emu_state_version`), reads its structs into a spare copy (`emu_state_values`) and checks the other chunks (`emu_state_need`) and every value used as an index.
3. **Only then** does it copy anything into the machine. A rejected state must leave the machine exactly as it was.

The player adds one chunk of its own after the core's: `GAME`, the game's SHA-256 as 64 hex characters, so a state can't be loaded into a different game of the same system. It removes the chunk before handing a state to the core, so cores never see it (`tagState` and `stateForGame` in `player/js/core.js`).

A core whose BIOS is optional runs with a built-in replacement when none is loaded. Its save state must record which BIOS it ran with (none, or a checksum of the file) and refuse a state made under a different one, because the machine's state depends on it. (The Game Boy core refuses only states made while the boot file is still running: once it has switched itself off, nothing depends on it.) A rejected BIOS (`emu_load_bios` failing) must leave the core as if none had been offered: the player then reports it and, for an optional BIOS, starts a fresh instance without one. `tests/bios_load.mjs` checks this with the Test system.

### States that outlive a core change

Each chunk that holds a struct is followed by a `LAYO` chunk: the name, type and place of every value in it. A core whose struct has changed since finds each value by name, so **adding, removing, moving or widening values needs nothing special, and `core_state_version` stays as it is.** `tools/write_state_layout.mjs` takes the lists from the compiler during `./build.sh` (`STATE_LAYOUT` in `core.conf`) and writes `state_layout.c`.

States from before 22 December 2026 have no `LAYO` chunk. `state_layout_base.txt` in each core's folder describes them; never change it.

When you change what a core saves:

- **Before the change**, run `node tests/state_history.mjs --record <label>` to keep states from the core as it was. `tests/run_all.sh` loads every kept state from then on. Never delete or replace one.
- **A new value** is 0 when an older state is loaded. If 0 is wrong, see the last point.
- **A renamed value or struct:** add a line `old new` to `state_renames.txt` in the core's folder. The name may be the start of a longer one (`apu` for `apu.nr50`).
- **A value with a new meaning** (other units, another range): give it a new name, so that the old one is never taken for it.
- **When older states need more than that:** raise the version, leave `..._VERSION_OLDEST` alone, and correct the spare copy after `emu_state_values` where `r.core_version` is below the new one.
- **When older states can't be made to work:** raise the version and `..._VERSION_OLDEST` to it. They are then refused with a clear message.

A state is also refused if a value no longer fits its type, or if a list got shorter and the lost places weren't empty.

## Proving a core keeps the contract

```sh
node tests/core_contract.mjs player/cores/<system>.wasm <rom> [--bios <file>]
```

The test checks:
- the exported functions and the info fields
- frame size and audio sample count
- determinism across two instances
- save-state round trips, including into a **fresh instance**, which proves the state is complete
- that damaged states are rejected without changing the machine
- save memory restore
- speed

Every core must pass it before it's added to `player/js/systems.js`.
