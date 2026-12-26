# Nintendo 64 core (trial)

Written for this project, under its MIT licence, from public descriptions of the hardware, such as n64brew.dev. Why it is built this way is in [docs/decisions/0002-n64-core.md](../../docs/decisions/0002-n64-core.md).

## What it runs

- **Cartridges** up to 64 MiB in any of the three byte orders (`.z64`, `.n64`, `.v64`). European games run at 50 pictures a second.
- **No BIOS.** The console's startup program is replaced by the state it leaves behind; the game's own boot code then runs.
- **Saves:** EEPROM (4 or 16 kilobit), SRAM and flash. Nothing in a game's file says which it has, so `n64_pif.c` has a list by game code. A game that asks for an EEPROM it isn't listed with leaves a note (`emu_notes`). A 32 KiB Controller Pak follows it in the save.
- **Controllers:** four, with stick, each with a Rumble Pak or a Transfer Pak, or a Controller Pak in the first (`emu_set_accessory`).
- **Transfer Pak:** Game Boy cartridges with no chip or an MBC1, MBC2, MBC3 (with its clock) or MBC5.
- **Memory:** 8 MiB, as with the Expansion Pak.

## Design

| File | What it does |
|---|---|
| `n64.h` | The machine struct `g` (pointer-free: a save state is a copy of it) and the internal API |
| `n64_core.c` | The contract: loading, power and reset, the frame loop, save states, cheats |
| `n64_cpu.c` | The VR4300: 64-bit integer and floating-point instructions, the TLB, exceptions |
| `n64_mem.c` | The memory map, the filter that turns the game's sample rate into 48,000 a second, the cartridge, sound, serial and video registers, DMA, timed events |
| `n64_fpu.c` | The processor's sums with fractions, to the last bit, with every rounding and error the console reports |
| `n64_rsp.c` | The RSP: games' own graphics and sound programs run on it, with SIMD for its vectors |
| `n64_rdp.c` | The RDP, drawing in software: triangles, textures, blending, depth, coverage |
| `n64_rdp_four.h` | The same drawing, four pixels at a time. A change to what a pixel does goes in both (`draw_line` and `draw_four`); `tests/n64_draw.mjs` compares them |
| `n64_vi.c` | The picture the video interface makes: smoothing edges, undoing dither, scaling, gamma, interlace |
| `n64_pif.c` | Controllers, paks, EEPROM, and the list of save chips |
| `n64_gbpak.c` | The Transfer Pak and the Game Boy cartridges in it |

Memory and the cartridge are kept as swapped 32-bit words, so the byte at an address is at that address ^ 3. Time counts in 1/32 cycles of the 93.75 MHz processor.

## Known limits

- **Timing:** the processor's own is close. 1,611 of the 1,616 lengths nemu64-test measured on a console are the same here: instructions, waiting for loaded values, multiplies and divides, floating point, exceptions, and cache hits and misses. The time writes take was worked out from published console measurements, cartridge reads by the processor are an estimate, and the processor doesn't yet wait for memory while the other chips use it. What the caches hold isn't emulated, only their timing: they always agree with memory. Cartridge loads run at the speed the game's first bytes ask for and take the time measured on a console, within 2%, and the RSP's memory transfers their documented 3.7 bytes a cycle. The rest of the RSP's timing and the drawing's is rougher. Games that race the hardware can behave differently: the few found (BattleTanx, FIFA Soccer 64, Indiana Jones, Toy Story 2, Mega Man 64, Olympic Hockey 98, Wayne Gretzky's 3D Hockey '98 and two Top Gear games) were fixed by matching the timing they depend on. Donkey Kong 64 stops if two pictures end within one screen refresh, which its loading times here can lead to, so there a picture never ends in the refresh it was started in. When the first screen refresh comes is an estimate, between the limits games set (`vi_write` in `n64_mem.c`).
- **Overclock:** it speeds up the CPU, the RSP, cartridge loads and the controllers, from 3 seconds after power-on: some games stop if they start any faster (BattleTanx, Xena, NHL Breakaway 98 and 99). Off Road Challenge (its sounds pile up into noise), Donald Duck: Goin' Quackers (Donald can freeze after a conversation) and Starshot (it can stop on a black screen) always run at normal speed; Nagano Winter Olympics '98 (its sound can stop) and Milo's Astro Lanes (it makes more sparks than it has room for and stops with "MINI OUT") at 150% at most. Donkey Kong 64 runs at normal speed for the 6 ms before its sound timer goes off: faster, its songs can start seconds late (the DK Rap at 200%).
- **Not emulated:** the 64DD and the microphone. A Game Boy cartridge's own rumble motor, camera or rarer chip (MBC6, MBC7, HuC1, HuC3, MMM01, TAMA5) in the Transfer Pak.
- **Test programs:** of [PeterLemon's 331 with a picture to compare](https://github.com/PeterLemon/N64), 215 match it. The other 116 are listed in `tests/n64_test_roms.json`, each with its reason. Most have an outdated, stretched or moving picture. The real gaps are palettes loaded from 8-bit or 32-bit pictures, two unused RSP instructions, and what missing memory reads as.
- **Processor tests:** 4,548 of [nemu64-test's 4,689](https://github.com/thelemmy/nemu64-test) pass, and 3,620 of [n64-systemtest's 3,721](https://github.com/lemmy-64/n64-systemtest), which it replaced. The rest are listed in `tests/n64_systemtest.json`: what the caches hold, 64-bit addresses, user and supervisor mode, and the memory interface's repeat mode. No game in a library of 276 used the last three in its first 10 seconds.
