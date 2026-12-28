# Pass lists

What each system has to pass to count as done (decision 3 in [PURPOSE.md](../PURPOSE.md)), and what it is known to fail. A known failure doesn't block a release; a new one does. `tests/run_all.sh` runs everything marked **auto**.

## Every system

- **auto** The core contract: same input, same result; save states restored into a fresh instance; damaged states refused.
- **auto** Every changeable variable is saved, or listed with the reason it isn't.
- **auto** Save states kept from earlier versions still load.
- **auto** The player in a real browser: loading, saves, states, keys, backup, cheats, extras, going back to where a game was left, deleting single saves, favorites, box art, settings of single games, and clips that play back with picture and sound.
- **auto** `features.mjs`: whatever two systems or features are turned off, exactly what needs them goes too, and the way back works; stored saves are told apart by system. `player_e2e.mjs` checks the switches, questions, hiding and deleting on the page.
- **auto** `link.mjs`: two Game Boys or Advances on a link cable exchange every number at every speed and in every mode, with the same result each time.
- **auto** `ereader.mjs`: a made-up cartridge films made-up e-Reader cards, and every dot is right.
- **by hand** `ereader.mjs --game --cards`: the e-Reader's own program accepts all 906 American strips. Its saved games agree with dumps of real cartridges' memory, but for spare bytes past their end. Played: all 13 NES games, Air Hockey, Kirby's puzzle, Manhole and two Mario Party cards. Over the link cable: a mushroom and two levels in Super Mario Advance 4, and a trainer and the Eon Ticket in Pokémon Ruby.
- **auto** `printer.mjs`: a made-up game prints on the Game Boy Printer, and every answer and dot is right.
- **by hand** The Game Boy Printer in real games: a photo from the Game Boy Camera, a Pokédex page in Pokémon Yellow and in Crystal, Super Mario Bros. Deluxe's calendar, a card from the Pokémon Trading Card Game, which packs its data, and a photo from Link's Awakening DX's album.
- **by hand** The link cable in real games: a trade and a whole battle, with Pokémon changed and knocked out, in Pokémon Red and Blue (one Pokémon each), Gold and Silver, and Ruby and Sapphire (the trade at 200% overclock too); a trade between two Emeralds; Tetris (Mario and Luigi); and a two-player race in Mario Kart: Super Circuit. In the battles both consoles showed the same hits and health.
- **auto** `audio.mjs`: the sound sent to the sound card holds no invalid or missing sample, at six pairs of rates.
- **auto** `overclock_rules.mjs`: with the CPU overclock on, code that DMA copies is in place before the CPU jumps to it (Game Boy Advance), and a game's first 10 seconds go exactly as at normal speed (NES, Super Nintendo).
- **by hand** Every game of the library with the CPU overclock against normal speed, with the same button presses: a minute at 200% (NES, Super Nintendo and Game Boy Advance at 150% too), a minute and a half at both on the Nintendo 64. In these runs no game stops any more only because of it.
- **by hand** A run over a library of games with `tests/game_smoke.mjs`: every licensed game loads or is refused by name, and every flagged game is looked at.

## NES

- **auto** `nes_timing.mjs`: V-Blank and NMI races, the sound frame counter, length-counter races, CLI and SEI, empty addresses, sprite memory while drawing, cycle-counting interrupts, the European console's speed, a pattern bank changed while a line is drawn.
- **auto** The public nes-test-roms programs: 177 of the 181 that give a verdict.
- **auto** The X24C01 save chip.
- **Games:** Super Mario Bros. 3, Castlevania III, Punch-Out!!, Burai Fighter, Uncharted Waters.
- **Known failures:** 3 programs for other MMC3 revisions, and 1 that expects one console's startup colors.

## Game Boy, Color and Super Game Boy

- **auto** Blargg, both acid2 pictures, Mooneye (94 of 94), rtc3test and the other suites listed in [cores/gb/README.md](../cores/gb/README.md): 131 of 162.
- **auto** Consoles, compatibility mode and boot files; cartridge chips and Super Game Boy.
- **Games:** Pokémon Red, Yellow, Gold and Crystal, Donkey Kong, Kirby's Dream Land 2, Final Fantasy Legend, Wizardry.
- **Known failures:** 8 Mealybug pictures (a few pixels each), cgb-acid-hell (2 pixels), strikethrough (7), 19 AGE tests of exact Color revisions, dmg_sound parts 09, 10 and 12, and oam_bug.

## Game Boy Advance

- **auto** jsmolka's arm, thumb, memory, bios, nes, unsafe and save tests.
- **auto** Timing: 80 of alyosha's 132 programs with the built-in BIOS and 88 with a real one, and 12 of nba-emu's 14.
- **auto** Tilt, gyro, light and motor; mid-line pictures.
- **Games:** Pokémon Ruby and Emerald, Mario Kart: Super Circuit, Kingdom Hearts: Chain of Memories, Boktai, WarioWare: Twisted!, Yoshi Topsy-Turvy.
- **Known failures:** the timing programs not in `tests/gba_timing_roms.json`.

## Super Nintendo

- **auto** Our test cartridge: sound upload, battery RAM, joypad, cheats, cartridge boards.
- **auto** `snes_timing.mjs`: multiply and divide steps, DMA and HDMA cost, and 2,400 bytes echoed between the main and sound CPUs.
- **auto** The gilyon and PeterLemon processor programs: 69 of 69.
- **auto** S-DD1 windows, mid-line pictures, interlace.
- **Games:** Super Mario World, Super Mario All-Stars, Yoshi's Island, Star Fox, Super Mario RPG, Super Mario Kart, Mega Man X2, Metal Combat, Air Strike Patrol, Power Drive.
- **Known failures:** none among the games.
- **Not measured:** no public Super Nintendo test ROMs are in the list yet.

## Virtual Boy

- **`tests/vb_synthetic_rom.mjs`** A test cartridge of our own: 35 sums and floats and 2 bit strings with their flags, the timer, all 14 buttons, both pictures and the 5 views, a tone's pitch, saves, overclock and save states.
- **`tests/vb_state_coverage.py`** Everything that can change is in save states.
- **by hand** 28 games, all the released ones and five finished or unfinished ones that never came out, run for one to two and a half minutes with scripted buttons, and pass the core contract. 17 of them also at 150% and 200% overclock.
- **not checked** Against a real console: drawing times, waits for memory, and the times of floats and bit strings are estimates.

## Pokémon Mini

- **`tests/pm_synthetic_rom.mjs`** A test cartridge of our own, without a BIOS and with a small made-up one: 26 sums, jumps and calls, the save memory, a timer, interrupts, all buttons, shaking, the motor, the clock, the picture and its grays, pitch, overclock, saves, save states, sleeping and switching off.
- **`tests/pm_state_coverage.py`** Everything that can change is in save states.
- **by hand** All eleven games started and played for a minute and a half, four times with different scripted buttons, with and without the console's own BIOS, and switched off and on again.
- **not checked** Against a real console, and infrared.

## Game & Watch

- **`tests/gw_synthetic_rom.mjs`** Test programs of our own for the SM5A, SM510 and SM511: 15 sums, skips and calls each, the buttons, the second's tick, the screen, pitch and tunes, and save states.
- **`tests/gw_picture.mjs`** Drawings, artwork, the views, buttons that move in the picture, and damaged pictures.
- **`tests/gw_state_coverage.py`** Everything that can change is in save states.
- **by hand** 56 units started and played for a minute with scripted buttons, with every play button checked for an effect, and drawn in both views with their artwork.
- **not checked** Against a real unit.

## Nintendo 64 (trial)

- **auto** Our test cartridge (`n64_synthetic_rom.mjs`): 24 cases for the CPU, FPU, TLB, RSP, EEPROM and cartridge, then the picture (with its blanked edges), sound, controller, paks, states, resets and overclock.
- **auto** A second one (`n64_gbpak.mjs`): the Transfer Pak's power, banks, saves and clock with four kinds of Game Boy chip, what a save state keeps of it, and a motor in each controller.
- **auto** Drawing four pixels at a time against one by one (`n64_draw.mjs`): 1,500 lists of random triangles and rectangles, with random settings, give the same picture, depths and ninth bits.
- **auto** A third (`n64_sound.mjs`): sound buffers that end on and off an 8 KB boundary (Twisted Edge Extreme Snowboarding).
- **auto** A fourth (`n64_overclock.mjs`): Donkey Kong 64's overclock waits while a timer is about to go off; every game starts at normal speed; Off Road Challenge, Goin' Quackers and Starshot stay there; Nagano Winter Olympics '98 and Milo's Astro Lanes go no faster than 150%.
- **auto** A fifth (`n64_whole_fields.mjs`): in Donkey Kong 64 a picture started and finished within one screen refresh ends with it; in other games it ends at once.
- **by hand** Donkey Kong 64: the story after a new game plays through to the tree house at 100%, 150% and 200%, and with the speed changing on the way (18 runs).
- **by hand** Donkey Kong 64: the DK Rap's music starts with its words at every overclock from 100% to 400%.
- **by hand** Pokémon Stadium with Red in the Transfer Pak: the game shows the trainer and the party, and the GB Tower plays Red and saves to it; the save then loads in the Game Boy core. Pokémon Stadium 2 with Gold: the trainer is shown. Each of these with its own Game Boy game: Mario Golf sends its records, Mario Tennis finds the game and transfers characters, Mickey's Speedway USA adds Huey, Perfect Dark opens the Cloaking Device cheat.
- **auto** Save-state coverage, the core contract, cheats, and states in a rearranged core.
- **By hand:** 335 cartridges run for three minutes each at 100% and 200%, with the same button presses: none crashes, and what stood still at the end was a pause menu, except Virtual Chess 64 (Europe). That freeze is the game's own bug: pressing A with the cursor one square off the board overwrites the value it divides by. Chameleon Twist's first version refuses a Controller Pak, on purpose; with a Rumble Pak it plays.
- **Games:** Super Mario 64, Ocarina of Time, Majora's Mask, GoldenEye 007, Star Wars: Rogue Squadron, Turok 2, Conker's Bad Fur Day, Pokémon Stadium 2, Indiana Jones.
- **Known failures:** the 64DD and the microphone aren't emulated.
- **auto** PeterLemon's public test programs (`n64_test_roms.mjs`, if downloaded): 215 match their picture, 116 differ for a listed reason (`n64_test_roms.json`), and 5 have no picture.
- **auto** nemu64-test and the older n64-systemtest (`n64_systemtest.mjs`, if built): 4,548 of 4,689 and 3,620 of 3,721 tests of the processors pass. The others are listed with reasons in `n64_systemtest.json`: what the caches hold, and 64-bit addresses, user mode and one memory mode, which no game in the library used in its first 10 seconds.
- **auto** nemu64-test's timing set (same script, if built): 1,611 of 1,616 lengths measured on a console are the same. The other 5 are listed.
- **Not measured:** no game has been played far past its start.
