# Cartcade

A browser-based, multi-system game emulator. See [PURPOSE.md](PURPOSE.md) for its goals and scope. It is MIT-licensed ([LICENSE](LICENSE)); [LICENSES.md](LICENSES.md) lists the third-party code it contains and their licences.

Cartcade is an independent project. It is not affiliated with, endorsed by or sponsored by Nintendo or any other company. Console and game names are trademarks of their owners and are used only to say what the emulator works with. No games or BIOS files are included.

**How it was made.** Claude, an AI by Anthropic, wrote the code, the tests and these documents. savoie-studio decided what it should be, chose what went in and what came out, and found many of its bugs by playing. It is a personal project: use it, change it and share it as you like, but no support is promised.

**Version 1.1.** It plays NES, Famicom Disk System, Game Boy, Game Boy Color, Super Game Boy, Game Boy Advance, Super Nintendo, Nintendo 64, Virtual Boy, Pokémon Mini and Game & Watch games. [CHANGELOG.md](CHANGELOG.md) says what's in it, and [docs/PASS_LISTS.md](docs/PASS_LISTS.md) is each system's list of tests and games that make it "done", with the known failures.

- **NES:** the core of an earlier, unpublished project, NES_EMU, with save states, more cartridge boards, closer timing and the Famicom Disk System. See [cores/nes/README.md](cores/nes/README.md).
- **Game Boy, Color and Super Game Boy:** written for this project. See [cores/gb/README.md](cores/gb/README.md).
- **Game Boy Advance:** written for this project; runs with or without the user's own BIOS file. See [cores/gba/README.md](cores/gba/README.md).
- **Super Nintendo:** written for this project, with the Super FX, SA-1, S-DD1, SPC7110, DSP-1, Cx4 and OBC1 chips and the cartridge clocks, and DSP-2 to 4, ST010, ST011 and ST018 with the user's own chip files. See [cores/snes/README.md](cores/snes/README.md).
- **Virtual Boy:** written for this project; needs no BIOS file. See [cores/vb/README.md](cores/vb/README.md).
- **Pokémon Mini:** written for this project; runs with or without the user's own BIOS file. See [cores/pm/README.md](cores/pm/README.md).
- **Game & Watch:** written for this project. See [cores/gw/README.md](cores/gw/README.md).
- **Nintendo 64:** written for this project; needs no BIOS file. See [cores/n64/README.md](cores/n64/README.md).

A built-in **Test system** exercises every part of the player without a game.

## Run it

The player comes in two forms. Both are here already built; `./build.sh` makes them again after a change.

- **`dist/cartcade.html`, single file.** Everything is inside it: the page, styles, code, the audio worklet and every built core. Copy it anywhere and open it by double-clicking. Each [release](https://github.com/savoie-studio/cartcade/releases) has it as a download. It needs no server and no other files.
- **`player/`, separated files.** The same player as editable source files plus `player/cores/*.wasm`. It must be served from `http://localhost`, because browsers block its modules and audio on `file://` pages. Opened as a file, it shows a note saying so and disables Open game.

```sh
./build.sh
```

To use the separated version:

```sh
python3 -m http.server 8642 --bind 127.0.0.1 --directory player
```

Then open <http://localhost:8642> and click **Test system**.

Test system controls (keyboard defaults, all remappable):
- arrow keys move the box
- X, Z, S and A play tones
- Q and W play noise on the left and right
- Enter (Start) increases the save counter, shown top right, which is kept as the game save
- F5 saves a state, F8 loads it, and F3 pauses

## Layout

| Path | What it is |
|---|---|
| `cores/common/emu_core.h` | The contract every system core implements |
| `cores/common/emu_common.c` | Shared freestanding helpers: memory functions, allocator, save-state format |
| `cores/nes/` | The NES core (from the earlier NES_EMU); see its README |
| `cores/gb/` | The Game Boy / Game Boy Color core; see its README |
| `cores/gba/` | The Game Boy Advance core; see its README |
| `cores/snes/` | The Super Nintendo core; see its README |
| `cores/vb/` | The Virtual Boy core; see its README |
| `cores/pm/` | The Pokémon Mini core; see its README |
| `cores/gw/` | The Game & Watch core; see its README |
| `cores/n64/` | The Nintendo 64 core; see its README |
| `cores/test/` | The test system |
| `player/` | The browser player: `index.html`, `style.css`, `js/` |
| `player/cores/` | Built cores (`*.wasm`, produced by `build.sh`) |
| `dist/cartcade.html` | The single-file player, produced by `build.sh` from `player/` |
| `tools/build_single_player.mjs` | Packs `player/` and its cores into `dist/cartcade.html` |
| `tools/write_core_manifest.mjs` | Writes `player/js/cores.js`: each built core's BIOS need, buttons, ports and channels, so the player needn't start every core on page load |
| `tests/run_all.sh` | Builds every core and runs every test |
| `tests/core_contract.mjs` | Contract test every core must pass |
| `tests/bios_load.mjs` | Checks optional-BIOS loading, rejection, and BIOS checks on save states, with the Test system |
| `tests/state_tag.mjs` | Checks that save states are tagged with their game and refused by other games |
| `tests/rom_zip.mjs` | Checks the player's ZIP reader with good and damaged ZIP files |
| `tests/box_art.py` | Checks the box art tool against a made-up collection: exact, near and missing pictures, and that nothing of yours is replaced |
| `tests/library_scan.mjs` | Checks the library's folder scan: each kind of game found, ZIPs, and leftovers and other files left out |
| `tests/cheats.mjs` | Checks cheat codes against published ones, the cheat engine and value search, and each core's cheat interface |
| `tests/backup.mjs` | Checks the backup ZIP: everything comes back the same, other programs can open it, damaged files are refused |
| `tests/clock.mjs` | Checks that cartridge clocks catch up exactly as if the game had kept running, with the calendar over years |
| `tests/state_history.mjs` | Loads save states kept from earlier versions of the cores, and loads today's states into cores with rearranged structs |
| `tests/gb_models.mjs` | Checks the Game Boy core's console choice, compatibility mode and boot files (`--boot <folder>` for your own) |
| `tests/player_e2e.mjs` | Drives the player and the single file in headless Chrome, with the Test system: loading, refused files, save states, the failed-save warning, keys, fast forward, shortcuts and key combinations, the panel toggle, Close game and save import. Needs no packages; skips without Chrome |
| `tests/c_syntax_tree.py` | Gives the save-state coverage checks a C syntax tree, from clang or the Zig that `build.sh` installs; skips them if neither exists |
| `tests/nes_*` | NES checks: save-state coverage, timing (`nes_timing.mjs`, with test cartridges of our own), the public test programs (`nes_test_roms.mjs`), synthetic test cartridges. `nes_equivalence.mjs` compared the core with NES_EMU 6.23 until 1.0 changed its timing on purpose; it is no longer run |
| `tests/disk_system.mjs`, `tests/made_disk.mjs` | Famicom Disk System checks, with a BIOS and a disk of our own |
| `tests/cartridges.mjs` | Checks cartridge chips and sensors, Super Game Boy and mid-line pictures with cartridges it makes itself |
| `tests/gb_*` | Game Boy checks: save-state coverage, the public test-ROM suites |
| `tests/gba_*` | Game Boy Advance checks: save-state coverage, jsmolka's test ROMs, timing programs made on real consoles (`gba_timing_roms.mjs`) |
| `tests/snes_*` | Super Nintendo checks: save-state coverage, a test cartridge built by the test, timing (`snes_timing.mjs`), and public test programs (`snes_test_roms.mjs`) |
| `tests/vb_*` | Virtual Boy checks: save-state coverage, and a test cartridge of our own (`vb_synthetic_rom.mjs`) for the processor, both pictures, sound, timer, controller, saves, views and overclock |
| `tests/pm_*` | Pokémon Mini checks: save-state coverage, and a test cartridge and a small BIOS of our own (`pm_synthetic_rom.mjs`) for the processor, picture, sound, timers, buttons, saves, clock and overclock |
| `tests/gw_*` | Game & Watch checks: save-state coverage, test programs of our own for three kinds of chip (`gw_synthetic_rom.mjs`), and reading drawings and artwork (`gw_picture.mjs`) |
| `tests/n64_*` | Nintendo 64 checks: save-state coverage, a test cartridge of our own (`n64_synthetic_rom.mjs`) for the processors, picture, sound, controllers, paks, saves, resets and overclock, another for the Transfer Pak and four Rumble Paks (`n64_gbpak.mjs`), and public test programs (`n64_test_roms.mjs`, `n64_systemtest.mjs`) |
| `tests/link.mjs` | The link cable: two consoles with made-up cartridges that send counting numbers at every speed and in every mode, pulled apart in the middle, and both pictures in one |
| `tests/own.mjs` | Settings of single games: they stand in for the shared ones, and changes go to the right place |
| `tests/capture.mjs` | Names and sizes of screenshots and clips |
| `tests/features.mjs` | Turning systems and features off: what goes with what in every combination of two, and whose each stored save is |
| `tests/printer.mjs` | The Game Boy Printer: a made-up game prints over the cable, and packed data, margins, palettes, damaged and broken-off packets |
| `tests/game_smoke.mjs` | Plays a folder of games headless with any core and flags problems |
| `tests/playthrough.mjs` | Plays each licensed game in a folder for minutes with seeded scripted input, headless and silent (no speakers or controllers are touched). Checks save states mid-game, picture freezes and blank screens, and lists what each core noted it doesn't fully handle (`emu_notes`). Writes results, a notes summary and a picture each minute; `--frame` replays a run to any second |
| `docs/CORE_INTERFACE.md` | How cores and the player work together |
| `docs/PASS_LISTS.md` | What each system has to pass, and what it still fails |
| `CHANGELOG.md` | What's new in each version |

## Build and test

`./build.sh` compiles every core in `cores/` (other than `common`) to `player/cores/<name>.wasm`, then runs `tools/build_single_player.mjs` to pack `player/` and every built core into `dist/cartcade.html`. `player/` is the source to edit; the single file is rebuilt from it on every build.

How the single file differs from the separated version:
- **Code:** the JS modules are inlined, each in its own scope.
- **Cores:** they are embedded as base64 and returned in place of `fetch`.
- **Audio:** the worklet loads from a blob. Chrome refuses a blob worklet on a `file://` page, so in that case the player plays sound from the main thread instead (a ScriptProcessorNode with the same buffer), which works when opened from disk.
- **Hashing:** if the browser offers no `crypto.subtle` (some do not on `file://`), it uses a built-in SHA-256 that gives the same save keys. Chrome and Firefox provide `crypto.subtle` on `file://`.
- **Saves:** a page opened from disk keeps its saves and states under the browser's `file://` storage, separate from the served player's. Moving between them needs Export and Import.

The packer stops with an error if a player file changes in a way it doesn't handle.

The build needs a Bash shell, Python 3 and Node. It uses Zig 0.17.1 from the `ziglang` Python package. If that package is missing, the script installs it into `.tools/venv` inside this folder, never globally.

```sh
tests/run_all.sh
```

Some checks need files from outside this project, and are skipped with a note if those aren't found. The NES test programs need [nes-test-roms](https://github.com/christopherpow/nes-test-roms) unpacked in `../test-roms/nes/extracted`. The Game Boy test-ROM checks need the [game-boy-test-roms](https://github.com/c-sp/game-boy-test-roms) collection unpacked in `../test-roms/gb/extracted`. The Game Boy Advance ones need [jsmolka's gba-tests](https://github.com/jsmolka/gba-tests) in `../test-roms/gba/src`. The Nintendo 64 ones need [PeterLemon's N64](https://github.com/PeterLemon/N64) in `../test-roms/n64/peterlemon`, and [nemu64-test](https://github.com/thelemmy/nemu64-test) and [n64-systemtest](https://github.com/lemmy-64/n64-systemtest) in `../test-roms/n64/nemu64-test` and `../test-roms/n64/n64-systemtest`, built as their READMEs say (they need Rust). The groups of tests run side by side: the whole run takes about a minute on a computer with 16 processor cores. With fewer than 8, the groups run one after another and take longer. A failure doesn't stop the other groups; the end lists the groups that failed.

Core settings live in an optional `cores/<name>/core.conf`: `HOSTED=1` links the C library, and `EXTRA_EXPORTS=(...)` exports extra functions for test tools.

## What the player does

- **Games:** opens `.nes`, `.gb`, `.gbc`, `.cgb`, `.gba`, `.sfc`, `.smc`, `.vb`, `.z64`, `.n64` and `.v64` files, or a ZIP containing one, by picking or dropping the file. Nothing is uploaded.
- **Library:** the Library button lists the games in folders you add. Each folder is searched with its subfolders; each file is identified from its header (a ZIP from the game file inside it) as NES, Game Boy, Game Boy Color (a Color-only game counts as one whatever its extension), Game Boy Advance, Super Nintendo or Nintendo 64, and anything else (other files, damaged headers, macOS `._` leftovers) is left out. The list can be narrowed by kind and searched; a click plays the game. Only names, paths and kinds are kept (in IndexedDB); games stay in place and are read when played. In Chrome and Edge the folder itself is kept, so the library plays after a reload once the browser is allowed to read it again, and Rescan picks up added or removed games. Each time the player opens, it tests what it kept: a folder the browser can no longer read (other browsers never keep access, so there it is every folder) is taken out of the library, and so is a BIOS file that its core no longer accepts, with a message naming them. Game saves are never touched. A folder can also be dragged onto the player from Finder or Explorer: some WebKit browsers (DuckDuckGo on the Mac) open only a file dialog for Add folder…, and dragging is their way in. With no game running, the library opens on its own when it has games. Library games still go through the core's checks, so a game with an unsupported cartridge chip is listed but refused when played.
- **Controllers:** keyboard, plus any controller the browser's Gamepad API sees, wired or Bluetooth. The keyboard and the first controller are player 1, and the second controller is player 2. Each controller can have its own mapping for each system, and a button can have several inputs (for example, both the D-pad and the stick). Controllers the browser reports with its standard layout (usually the case for Xbox, PlayStation and Switch Pro controllers in Chrome; not checked here with real controllers) get defaults that place the face buttons Nintendo style, by position. For any other controller the defaults are guesses, so the Controls panel says so; **Map all buttons** then asks for each button in turn (Esc or Stop ends it, keeping the buttons already set).
- **Nintendo 64 controllers:** the stick moves by how far it is pushed: a controller's left stick, or the arrow keys. The C buttons are the right stick or I, J, K and L; Z is ZL or ZR, or S; the D-pad is T, F, G and H on the keyboard. Up to four controllers count as plugged in once the browser shows them, which takes a button press on each; some games look only at the start, so press one before opening the game, or press Reset after. A panel chooses the Pak in each controller for every game: a Controller Pak (controller 1 only), a Rumble Pak or a Transfer Pak. Automatic picks the Controller Pak in controller 1 for games without their own save memory, and Rumble Paks for the rest.
- **Pokémon Mini:** C is R (W or C on the keyboard, a right shoulder or the left face button on a controller), shaking the console is L, and the power button is Select. Games made to be switched off that way wake with the same button.
- **Game & Watch:** opens the ZIP of a game as MAME has it. For the printed background and the case, put its artwork ZIP, with the same file name, in a folder called `artwork` beside the game in the library, or open it while the game runs. System → Game & Watch shows the screen, the whole unit, or the bare screen. Start is Game A, Select is Game B, L is Time and R is Alarm.
- **Virtual Boy:** the left D-pad is the arrow keys, or a controller's D-pad and left stick; the right one is I, J, K and L, or the right stick. System → Virtual Boy chooses how the two pictures are shown and in what color.
- **Transfer Pak:** for Nintendo 64 games that read a Game Boy cartridge, such as Pokémon Stadium. Under Controller Paks and rumble, choose Transfer Pak for a controller, then a Game Boy game from the library or a file. It comes with the save this browser keeps for it, and what the Nintendo 64 game changes is there when you next play the Game Boy game. Most games look for it only when they start, so power cycle after choosing. Loading a Nintendo 64 save state never brings back an older Game Boy save. The choice is remembered; a game opened as a file must be chosen again next time, unless the library has it too. Game Boy cartridges with the usual chips (MBC1, 2, 3 and 5) work.
- **Link cable:** for Game Boy, Game Boy Color and Game Boy Advance games: trades, battles and two-player games. Open a game, then under Link cable choose a second one for the same console, from the library or a file. Both are shown side by side (one above the other in a tall window), with a line under the one you control. F9 or the button changes over, and the sound follows; a second controller plays the other game. Each keeps the save this browser has for it, so Pokémon traded are there when you next play either game alone. A second copy of the same game has a save of its own. Export its save and Import its save work on the second game; importing restarts only that one. Save states and quicker controls wait until the cable is out, and cheats, tilt and rumble work in the first game. Up to two consoles; the Wireless Adapter, playing with one cartridge between two consoles, and linking a Game Boy game to an Advance game aren't supported.
- **Game Boy Printer:** for Game Boy Camera photos, the Pokédex, the Trading Card Game's cards, Super Mario Bros. Deluxe's calendar and others. Under Link cable, choose Plug in the printer, then print from the game. The paper appears there, and Save as PNG keeps it at four times its size; prints are gone when the page is closed. The printer and a second game share the port, so only one can be plugged in. Save states work.
- **Game saves:** kept in the browser's IndexedDB storage, tied to the exact game file by its SHA-256 hash. They're stored every 2 seconds when they change, and when the page is hidden, and each write is read back to check it. If a write fails, a warning with an Export button stays on screen until a later write succeeds, and opening another game first asks whether to download the save or keep playing. If a stored save can't be read when a game opens, the player asks before starting without it, and never writes over it. They can be exported and imported as `.sav` files; an imported file shorter than the game's save memory (as other emulators make for 512-byte EEPROM saves or clock games) is filled out with zeros, and a longer one is refused, naming both sizes. A Nintendo 64 save is the cartridge's own save memory followed by the 32 KiB Controller Pak; importing another emulator's `.eep`, `.sra`, `.fla` or `.mpk` replaces just that part.
- **Cartridge clocks** (Pokémon Gold, Silver, Crystal, Ruby, Sapphire and Emerald, Boktai) keep time while a game is closed, paused or the computer sleeps: the player measures the gap and moves the clock on. Loading a save state brings the clock up to now as well. An imported save goes on from the time it holds, or its file's date.
- **Famicom Disk System:** open a `.fds` file after adding the drive's BIOS (8 KiB, often called `disksys.rom`) in Settings under System, BIOS. *Change sides by itself* (on by default) puts in the side a game asks for; the Disk panel and the big menu change it by hand. Games save to their disk: the changed disk is kept in the browser as the game's save, and *Export save* gives it as a disk file without a header. The file you opened isn't changed.
- **Accessories** (`player/js/accessories.js`): Controls → Device 2. *Automatic* plugs in what the game is made for: the Zapper or Arkanoid's paddle by what an NES 2.0 file's header says, a mouse for Mario Paint and a Super Scope for the games that need one. It adds the Four Score or the multitap once a third controller is connected. Any of them can also be chosen by hand, such as a mouse for the many games where it is optional.
  - **Zapper and paddle:** the mouse over the picture aims or steers, and a click shoots. A second controller still works alongside.
  - **Super Scope:** left button Fire, right button Cursor, middle button (or Shift with the left button) Pause; a checkbox sets its Turbo switch. The game's own aim test lines the sight up.
  - **Super Nintendo mouse:** a click on the picture hands the mouse to the game, and Esc gives it back.
- **BIOS files:** the BIOS panel lists each built system whose core takes a BIOS: the Game Boy Advance (optional: its 16 KiB BIOS file shows the boot screen), the Game Boy (an optional boot file for each console: of several versions in a folder, Nintendo's main one is kept), the Super Nintendo (a list of optional chip files: the Cx4 data ROM and DSP-1 to DSP-4 firmware, each named by the core when added) and the Test system. "Add a BIOS folder…", or a folder or files dropped on the BIOS section, offers every small file in a folder and its subfolders to each system and keeps what the cores accept: every chip file (a firmware half is left out when its whole file is there), and for a system with one BIOS, only if it has none yet, the console maker's own file (the GBA core recognizes it by checksum) or else the only one accepted; several other candidates are listed for the user to choose. A chosen file is checked by the core, kept in this browser, and used from the next game loaded; Remove goes back to the core's built-in replacement. A save state records which BIOS (or none) it was made with and is refused under a different one. The Test system accepts any file of 16 bytes to 64 KiB starting with `TBIO`, shown as a colored square at the top of its screen.
- **Last played:** closing a game stores a save state in a slot of its own (slot 0), replaced each time, also every minute while playing and when the page is hidden. The setting `resume` ("Open games where you left off", off by default) loads it as the game opens; the player never asks. It isn't loaded if the game's save has changed since and is newer. Not kept for a game played under ten seconds, or while two games are linked.
- **Saved games:** Settings → System → Saved games lists everything stored for each game, to delete part by part or for several games at once. A running game's save can't be deleted.
- **Settings of single games** (`player/js/own.js`): a game can have groups of settings to itself (picture, sound, overclock and quicker controls, console, buttons and accessories). While it runs they stand in for the shared ones. They are in the game's record in the browser's storage, with its time played, and in backups.
- **Box art** (`player/js/art.js`): the library and the TV view show a picture for each game that has one in a folder called `boxart` beside it, with the game's file name: `snes/F-Zero (USA).sfc` has `snes/boxart/F-Zero (USA).png` (JPEG and WebP work too). After adding pictures, press Rescan. Only the exact name counts, so a picture is never a guess; a game without one shows its title on a card. Picture… under a cover hides a wrong or ugly one, and a file of your own in its place replaces it. `python3 tools/box_art.py <games folder>` says which pictures the [libretro collection](https://thumbnails.libretro.com) has for your games and how large they are; it downloads only with `--download`, and puts near matches aside with `--near` for you to judge. A picture you move into a folder inside `boxart`, such as `_wrong_`, is neither shown nor fetched again. The pictures belong to the games' publishers and aren't part of this project. The player itself never goes online for them.
- **Favorites and time played:** the star in the library goes by a game's kind and file name, so it survives moving the folder. Time counts only while a game runs.
- **Screenshots and clips** (`player/js/capture.js`): the picture as shown, filters and all, as a PNG; and video as MP4, or WebM where the browser can't make MP4. With "Choose where each clip goes" on (browsers with a save dialog for pages: Chrome and Edge), each second is written to the file as it is recorded. The browser puts the file in its place when the clip ends, so end it before closing the page. Otherwise the clip is held in memory and downloaded.
- **Autofire** (Controls, off by default): chosen buttons of a system repeat while held, counted in frames.
- **Save states:** 4 slots per game, each with a thumbnail. "Undo load" goes back to just before the last load. States can be exported and imported as `.mstate` files. They stay good when a core changes: each lists its values by name (see "States that outlive a core change" in [docs/CORE_INTERFACE.md](docs/CORE_INTERFACE.md)). Each state records which game it was made with, and a state from a different game is refused. States made before December 2026 carry no game record and still load.
- **Speed:** **Fast forward** runs the game faster until pressed again: 3 times normal speed, or 2 to 10 with the slider under Speed. It plays only as much of the sound as real time has room for, at its normal pitch, or none if you choose to mute it. When the computer can't go that fast, the game runs as fast as it can with a smooth picture and sound, and a badge shows the real speed. Cartridge clocks keep to real time.
- **Smooth motion:** when the display's refresh rate matches the game's frame rate within 0.5% (or is a whole multiple of it, such as 120 Hz), the player shows each game frame for the same number of refreshes, and the sound absorbs the small speed difference. Otherwise it keeps the game's exact speed, which can repeat or skip a frame now and then.
- **Shortcuts:** save state (F5), load state (F8), pause (F3), fast forward (F4), screenshot (F6), clip (F7), control the other linked game (F9) and the big menu (F2, or both sticks pressed in), changeable in the Controls panel. Each action can also have a controller shortcut, and either kind can be a combination held together (such as Select + R, or Shift + F5). A controller combination's buttons don't reach the game while all are held. Shortcuts work only while a game is loaded, so with no game the browser keeps those keys.
- **Picture presets** (Video): one for the consoles played on a television (Sharp, Old TV: CRT and composite cable, Good TV: CRT and S-Video) and one for handhelds (Sharp, or Handheld screen: LCD grid, LCD colors and ghosting). Each group has its own filter, and the player uses the one for the game's console; the Super Game Boy counts as a television console. Changing a setting of a preset makes it "Your own mix", which is kept while you try the presets. Scaling and edges are not part of a preset.
- **TV cable** (Video, off by default): S-Video softens colors a little; composite also blends fine patterns into colors and fringes, as most televisions showed them. For games of consoles played on a television; combine it with the CRT filter for the full look.
- **Whole-number scaling** and **Trim edges to fill** (Video, off by default): the first gives every line the same height, so scanlines come out even. The second lets it go one size up when that cuts at most a fourteenth of the picture (8 of 224 lines at the top and bottom). Handheld games are never trimmed.
- **Screen ghosting** (Video, off by default): blends each Game Boy or Game Boy Advance picture with the ones before.
- **Quicker controls** (Speed, off by default): most games take two or three pictures to show what a button does. This runs the game one or two pictures ahead, shows that picture, and goes back. The game plays the same; the computer does two to three times the work. It rests in fast forward, and while a Game Boy game is in a Transfer Pak.
- **Hide the picture's edges** (NES, off by default): cuts 16 dots at the left and 8 at the other sides, which televisions hid and some games leave scraps in.
- **CPU overclock** (Speed, off by default): gives the console's processor 150% or 200% of its time, so scenes where the original slowed down (many enemies on screen) run at full speed. Sound pitch and game speed don't change. On the NES and Game Boy the extra time comes once a frame, around V-Blank, with the picture, sound, timers and cartridge paused (Mesen's method for the NES). On the Game Boy Advance, Super Nintendo and Nintendo 64 the CPU instead runs faster throughout while everything else keeps its speed (as bsnes and Snes9x do); the Super Nintendo's CPU goes back to its normal speed while it talks to the sound chip, which runs its own program, waits on the picture's status registers, or runs an interrupt handler (the code games use to change the picture partway down the screen, such as Super Mario World's status bar). It is a player setting, not part of save states (`emu_set_overclock`, an optional core export). It starts a few seconds after a game does (3 on the Nintendo 64, 10 on the NES and Super Nintendo), because many games stop if they start up any faster. A few games always run at normal speed, or at 150% at most, because they stop or go wrong when faster; the core READMEs name them. Other games that time themselves by the processor can still misbehave with it; higher settings broke more games (Lord of the Rings hangs at 300%), so the player stops at 200%. Measured on Gradius III's attract demo: frames where the game hadn't finished its work fell from 28% to 19% at 150% and 17% at 200%.
- **Systems and features** (`player/js/features.js`): Settings → System → Systems and features turns off each system, and features such as the link cable, Game Boy Printer, Transfer Pak, light guns, cheats and the TV view. Their settings, library entries, saves, save states and BIOS files are hidden, not deleted, and come back when they are turned on. Something that needs another one goes off with it: without the link cable there is no printer. The question before each change says so, says what is stored, and offers to delete that data as well, with a button to export a copy first. Opening a game of something that is off offers to turn it on. A backup holds the data of everything, hidden or not. Turning things off doesn't make the player faster: a system's core only starts with one of its games.
- **Backup** (`player/js/backup.js`): Export everything puts every game's saves, save states, cheats, time played and own settings, the shared settings and the BIOS files in one ZIP; its `.sav`, `.mstate` and `.cht` files also work one by one with Import save, Import state and Import cheats (the settings, and the cheats Import backup uses, are in its `backup.json`). Import backup checks the whole file, says what it will replace, then writes it all in one transaction and restarts the player. Games not in the backup keep what they have. Library folders can't be backed up.
- **Game Boy console** (Game Boy, automatic by default): runs every Game Boy game on a Game Boy, Super Game Boy, Game Boy Color or Game Boy Advance instead of the one it was made for (`emu_set_model`, an optional core export). It applies when a game is loaded or power cycled. In-game saves work on all; a save state is refused on another console.
- **Cartridge extras** (`player/js/extras.js`): a panel that appears for games with a sensor or motor. Tilt and twist come from the I, J, K and L keys, a controller's right stick or, if ticked, the mouse; rumble goes to the controller; Boktai's sunlight has a slider; the Game Boy Camera takes a picture file or, after a click, the computer's camera.
- **Cheats** (`player/js/cheats.js`): each game keeps its own list, applied once before every frame.
  - NES: Game Genie (6 or 8 letters) and Action Replay. Game Boy and Color: Game Genie, GameShark and CodeBreaker. Super Nintendo: Game Genie and Action Replay. Nintendo 64: GameShark. Game Boy Advance: GameShark / Action Replay v1–v2, Action Replay v3 / GameShark SP and CodeBreaker, encrypted or not; the type is detected, or can be chosen.
  - Every system also takes a plain `ADDRESS:VALUE`, or `ADDRESS?COMPARE:VALUE` for a ROM byte.
  - Master codes aren't needed and are skipped. Not supported: GBA and Nintendo 64 codes that wait for the cheat device's own button, change its encryption (`DEADFACE`) or write to the console's registers.
  - **Find a value** searches the game's RAM for a number, or an unknown one by how it changes, and turns a result into a cheat.
  - Export cheats stores the game's whole list as a `.cht` file (RetroArch's format, plus a line for a chosen GBA code type). Import replaces the list with a file's cheats, on or off as the file says; it asks first if the game has any, and a file with no usable code changes nothing. RetroArch entries described by memory position instead of a code are skipped.
  - Cheats aren't part of save states, but what they change in RAM is, and a game can write it to its own save.
- **Layout:** the bar along the top has what is used while playing; Reset, Power cycle, Close game and the Test system are under More. Save and Load use the slot chosen in the settings. The settings panel has four tabs: Game, Picture and sound, Controls, and System. The Settings button hides it so the game fills the window; messages then show over the game. Close game stores the save and returns to the start screen. Reset everything (at the bottom of the System tab) deletes all saves, save states, BIOS files and settings after asking. A focused control keeps the keys it uses (a slider its arrows, a button Enter and Space); other keys still reach the game.
- **TV view** (`player/js/menu.js`): under More, for playing from the couch. It fills the screen with the game and leaves everything else to a big menu, which a controller, a keyboard or a mouse can work. Both sticks pressed in, or F2, opens the menu and pauses the game; both can be changed under Shortcuts, and the menu works outside the TV view too. The games are in tabs: those played lately from the library, each with a picture of where it was left, then one for each system. A starts a game, L and R change tabs and Y goes to a letter. A and B are the buttons the controller has for them on the Super Nintendo. Browsers ask before a kept folder is read, and only after a click or a key, so the TV view asks as it opens.
- **Touch** (`player/js/touch.js`): on a phone or a tablet a game gets its system's own buttons on the screen, below the picture when the screen is upright and over its sides when it is turned. A thumb can slide from button to button and press two at once. Menu opens the big menu, where All settings is too. The buttons come with the first touch and go when a key or a controller is used; Controls has a choice to always or never show them. The player has to be opened from a web address on such a device: most phones don't run an HTML file that is only stored on them.
- **Video filters:** sharp pixels, smooth, scanlines, LCD grid and CRT, using WebGL2. There's also an option for whole-number scaling, and "LCD colors", which shows Game Boy Color and Advance games in the paler colors of the console's own screen, as the games were drawn for. LCD colors is set for each system and is off at first. Save-state thumbnails show the raw colors.
- **Audio filters:** off, soft, warm (TV speaker) and handheld speaker. There's a master volume and mute, and a volume control for each sound channel the core reports.

## Known limits

- Browsers can clear IndexedDB storage, so export important saves.
- A controller only appears in the browser after one of its buttons is pressed. Controllers the browser doesn't recognize get raw button numbers and need mapping with Map all buttons.
- Tests run on Node 26, which can hang while exiting. `tests/run_all.sh` avoids it by turning off V8's background compilers (`--no-concurrent-recompilation --no-concurrent-sparkplug`); add those when running a test by itself if it hangs.
- The e-Reader's cartridge starts, but can't read cards ([why](docs/IDEAS.md)).
- Tried mostly in Chrome on a Mac. Other browsers and slower computers have had less testing, above all with Nintendo 64 games.
