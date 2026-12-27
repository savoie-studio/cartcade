# MULTI_EMU — Purpose

## Summary

MULTI_EMU is a multi-system game emulator. It runs in a browser, works offline, and plays NES, Famicom Disk System, Game Boy, Game Boy Color, Game Boy Advance, Super Nintendo, Virtual Boy, Pokémon Mini and Game & Watch games, with Nintendo 64 on trial. Every system plugs into one shared player, so save states, in-game saves, controller mapping, and visual and audio filters work the same way everywhere. Each system has to pass a defined list of test programs and games. No games or BIOS files are included.

It continues the work begun in NES_EMU, an earlier, unpublished NES emulator written in C, compiled to WebAssembly and run in a browser player.

## Systems

| System | Scope | Notes |
|---|---|---|
| NES | In scope | Started from the NES_EMU core. |
| Famicom Disk System | In scope | Part of the NES core. Needs the drive's own BIOS, which the user supplies. |
| Game Boy (GB) | In scope | The first new system, which proves that the shared player can host more than one console. |
| Game Boy Color (GBC) | In scope | Extends GB. |
| Game Boy Advance (GBA) | In scope | Has a BIOS: Nintendo's startup code is copyrighted and can't be included, so the core has its own replacement and games run without a BIOS file. Users can add their own copy to see the boot screen. There are three kinds of save memory, and each game's has to be detected. |
| Super Nintendo (SNES) | In scope | Most games with extra chips in the cartridge run too. Some of those chips need data copied from real hardware, which the user supplies. |
| Virtual Boy | In scope | Two pictures, one for each eye, which the player shows flat, for red and cyan glasses, or side by side. Needs no BIOS. |
| Pokémon Mini | In scope | Eleven games. The BIOS is optional: the core has its own replacement. Shaking the console is a button. |
| Game & Watch | In scope | The units from 1980 to 1991. The screen is a drawing, with the printed background and case from an artwork file of the user's own. |
| Nintendo 64 (N64) | On trial | Its picture is drawn by the processor, not the graphics card, so states and tests stay exact. |
| Nintendo DS (NDS) | Stretch goal | Considered only after SNES is done. It needs the console's own BIOS and firmware, and may run too slowly in a browser. |
| Nintendo 3DS | Out of scope | 3DS games are encrypted, so they need decryption keys taken from the user's own console, which is legally risky. It's also too heavy to run in a browser. |

## Features

These are shared across every system, not rebuilt for each one.

- **Controllers:** wired (USB) and Bluetooth controllers both work. The operating system handles pairing, and the player sees both kinds of controller the same way.
- **Controller mapping:** a mapping is stored for each controller and each system. Common controllers get sensible defaults.
- **Game saves:** the in-game save memory found on cartridges (battery, flash or EEPROM) is kept between sessions and can be exported and imported. Saves stored in the browser can be lost, so exporting must stay easy.
- **Save states:** you can save and restore the whole machine at any moment. This is a basic requirement: every system must be designed so its complete state can be saved and restored, from the first line of code.
- **Visual filters:** these run on the graphics card. Examples: scanlines, CRT effects, LCD grids, GBC/GBA color correction and sharp upscaling.
- **Audio filters:** tone filtering, resampling to the device's output rate, and turning individual sound channels up or down. Handheld speaker emulation is optional.

## Decisions

1. **The platform is a browser, with portable C at the core.** The emulation code for each system is plain C with no browser dependencies, and is compiled to WebAssembly for the browser player. A native desktop version can be added later if speed or save safety requires it.
2. **The NES and GB/GBC emulation code will be written for this project.** The GBA code will be too (decided December 2026): its core emulates the BIOS calls itself, so games run without a BIOS file, and the player can load the user's own BIOS to use instead. Most existing emulator code is GPL-licensed, so reusing it would make the whole project GPL. The project is MIT-licensed (decided December 2026), so SNES code is written for this project too (see [docs/decisions/0001-snes-core.md](docs/decisions/0001-snes-core.md)).
3. **"Done" means passing a defined checklist.** Each system is done when it passes a named list of public test programs and a short list of games. The lists are in [docs/PASS_LISTS.md](docs/PASS_LISTS.md). Known failures are recorded openly but don't block a release. This avoids the open-ended qualification process that kept NES_EMU's improved core from ever being released.
4. **No copyrighted material is included.** No games, BIOS files, firmware or decryption keys are included. The user supplies their own legally obtained files, which stay on their machine.

## Build order

Steps 1 to 6 are done, and step 7 is in version 1.0 on trial.

1. The shared player and the interface every system plugs into, with save states designed in.
2. NES, ported from NES_EMU.
3. GB and GBC.
4. Controller mapping, filters and save states, completed across all systems.
5. GBA.
6. SNES, starting with games that have no extra chips in the cartridge.
7. N64, on trial.
8. NDS, if it's ever attempted.
