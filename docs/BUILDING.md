# Building and testing

For changing Cartcade. To play, [download the single file](../README.md#play) instead.

## Build

```sh
./build.sh          # everything
./build.sh gba      # one core, or several by name
```

This compiles each core in `cores/` to `player/cores/<name>.wasm`, then packs the player and every core into `dist/cartcade.html`.

**You need** a Bash shell, Python 3 and Node. The compiler is Zig 0.17.1, from the `ziglang` Python package. If it's missing, the script installs it into `.tools/venv` inside this folder, never globally.

Edit the files in `player/`, not the single file: every build makes that one again.

A core can have a `cores/<name>/core.conf`. `HOSTED=1` links the C library, and `EXTRA_EXPORTS=(...)` exports extra functions for test tools.

## Run the player from its source

`player/` must come from a local web server, because browsers block its modules and audio on `file://` pages:

```sh
python3 -m http.server 8642 --bind 127.0.0.1 --directory player
```

Then open <http://localhost:8642> and choose **Test system** under More. Opened as a file instead, it shows a note saying so and disables Open.

To try the BIOS panel, the Test system takes any file of 16 bytes to 64 KiB that starts with `TBIO`, and shows it as a colored square at the top of its screen.

## Versions

The top heading of `CHANGELOG.md` is the current version, and the line at the bottom of the settings panel (`player/index.html`) shows the same.

- **1.1 to 1.1.1:** only fixes.
- **1.1 to 1.2:** anything new, with or without fixes.
- **1.x to 2.0:** older saves, save states or backups stop working, or a major redesign.

After a release, the next version starts as `(unreleased)` in both places. To release it, put the date in the heading, take `(unreleased)` out of the player, build, and run every test.

## Test

```sh
tests/run_all.sh
```

This builds every core and runs every test. The groups run side by side, which takes about a minute and a half on a computer with 16 processor cores. With fewer than 8, they run one after another. A failure doesn't stop the others; the end lists the groups that failed.

**If a test hangs when run by itself:** Node 26 can hang while exiting. Add `--no-concurrent-recompilation --no-concurrent-sparkplug`, as `run_all.sh` does.

### Test programs from elsewhere

Some checks need these beside the project folder, and are skipped with a note without them.

| System | Test programs | Where |
|---|---|---|
| NES | [nes-test-roms](https://github.com/christopherpow/nes-test-roms) | `../test-roms/nes/extracted` |
| Game Boy | [game-boy-test-roms](https://github.com/c-sp/game-boy-test-roms) | `../test-roms/gb/extracted` |
| Game Boy Advance | [gba-tests](https://github.com/jsmolka/gba-tests) | `../test-roms/gba/src` |
| Nintendo 64 | [N64](https://github.com/PeterLemon/N64) | `../test-roms/n64/peterlemon` |
| Nintendo 64 | [nemu64-test](https://github.com/thelemmy/nemu64-test) (needs Rust) | `../test-roms/n64/nemu64-test` |
| Nintendo 64 | [n64-systemtest](https://github.com/lemmy-64/n64-systemtest) (needs Rust) | `../test-roms/n64/n64-systemtest` |

Build the last two as their READMEs say.

## Where things are

| Path | What it is |
|---|---|
| `cores/common/` | `emu_core.h`, the contract every core implements, and `emu_common.c`, shared helpers: memory, allocator, save-state format |
| `cores/nes/`, `gb/`, `gba/`, `snes/`, `n64/`, `vb/`, `pm/`, `gw/` | One core each, with its own README |
| `cores/test/` | The Test system |
| `player/` | The browser player: `index.html`, `style.css`, `js/`, and the built `cores/` |
| `dist/cartcade.html` | The single file |
| `tools/build_single_player.mjs` | Packs the single file |
| `tools/write_core_manifest.mjs` | Writes `player/js/cores.js`: each core's BIOS need, buttons, ports and channels, so the player needn't start every core on page load |
| `tools/box_art.py` | [Finds box art](PICTURE_AND_SOUND.md#finding-pictures) |
| `tests/` | [The tests](#the-tests) |
| `docs/` | [How cores and the player work together](CORE_INTERFACE.md), [what each system must pass](PASS_LISTS.md), [goals and scope](PURPOSE.md), [ideas and thanks](IDEAS.md), and reviews and decisions in `decisions/` |

Parts of the player, in `player/js/`:

| File | What it does |
|---|---|
| `accessories.js` | Mice, light guns, paddles and multitaps |
| `art.js` | Box art |
| `backup.js` | The backup ZIP, imported in one transaction. The settings, and the cheats Import backup uses, are in its `backup.json` |
| `capture.js` | Screenshots and clips |
| `cheats.js` | Cheats, applied once before every frame |
| `extras.js` | Sensors and motors in cartridges |
| `features.js` | Turning systems and features off. A core only starts with one of its games, so this doesn't change the speed |
| `link.js`, `printer.js` | The link cable and the Game Boy Printer |
| `menu.js` | The big menu and the TV view |
| `own.js` | Settings of single games, kept in the game's record with its time played |
| `storage.js` | Saves, states and settings. A save goes by the SHA-256 of its game file; Last played is slot 0. All of it is in IndexedDB, except the shared settings and the list of recent games, which are in localStorage |
| `touch.js` | Buttons on the screen |

## How the single file differs

- **Code:** the modules are inlined, each in its own scope.
- **Cores:** embedded as base64, and returned in place of `fetch`.
- **Audio:** the worklet loads from a blob. Chrome refuses that on a `file://` page, so there the sound plays from the main thread, through a ScriptProcessorNode with the same buffer.
- **Hashing:** if the browser has no `crypto.subtle` on `file://`, a built-in SHA-256 gives the same save keys. Chrome and Firefox have it.
- **Saves:** a page opened from disk keeps its saves under the browser's `file://` storage, apart from the served player's. Export and Import move them.

The packer stops with an error if a player file changes in a way it doesn't handle.

## How the CPU overclock works

It is a player setting, not part of save states: `emu_set_overclock`, an optional core export.

- **NES and Game Boy:** the extra time comes once a frame, around V-Blank, with the picture, sound, timers and cartridge paused. This is Mesen's method for the NES.
- **Game Boy Advance, Super Nintendo and Nintendo 64:** the CPU runs faster throughout, while everything else keeps its speed, as in bsnes and Snes9x.
- **Super Nintendo:** the CPU goes back to normal speed while it talks to the sound chip, which runs its own program, waits on the picture's status registers, or runs an interrupt handler. Games use those to change the picture partway down the screen, such as Super Mario World's status bar.

In Gradius III's attract demo, frames where the game hadn't finished its work fell from 28% to 19% at 150%, and 17% at 200%. Higher settings broke more games (Lord of the Rings hangs at 300%), so the player stops at 200%.

The Game Boy's **Run games on** is `emu_set_model`, another optional export.

## The tests

### Player and shared parts

| File | What it checks |
|---|---|
| `core_contract.mjs` | Contract test every core must pass |
| `bios_load.mjs` | Optional-BIOS loading, rejection, and BIOS checks on save states, with the Test system |
| `state_tag.mjs` | Save states are tagged with their game and refused by other games |
| `rom_zip.mjs` | The player's ZIP reader with good and damaged ZIP files |
| `box_art.py` | The box art tool against a made-up collection: exact, near and missing pictures, and that nothing of yours is replaced |
| `library_scan.mjs` | The library's folder scan: each kind of game found, ZIPs, and leftovers and other files left out |
| `cheats.mjs` | Cheat codes against published ones, the cheat engine and value search, and each core's cheat interface |
| `backup.mjs` | The backup ZIP: everything comes back the same, other programs can open it, damaged files are refused |
| `clock.mjs` | Cartridge clocks catch up exactly as if the game had kept running, with the calendar over years |
| `state_history.mjs` | Loads save states kept from earlier versions of the cores, and loads today's states into cores with rearranged structs |
| `player_e2e.mjs` | Drives the player and the single file in headless Chrome, with the Test system: loading, refused files, save states, the failed-save warning, keys, fast forward, shortcuts and key combinations, the panel toggle, Close game and save import. Needs no packages; skips without Chrome |
| `c_syntax_tree.py` | Gives the save-state coverage checks a C syntax tree, from clang or the Zig that `build.sh` installs; skips them if neither exists |
| `link.mjs` | The link cable: two consoles with made-up cartridges that send counting numbers at every speed and in every mode, pulled apart in the middle, and both pictures in one |
| `own.mjs` | Settings of single games: they stand in for the shared ones, and changes go to the right place |
| `capture.mjs` | Names and sizes of screenshots and clips |
| `features.mjs` | Turning systems and features off: what goes with what in every combination of two, and whose each stored save is |
| `printer.mjs` | The Game Boy Printer: a made-up game prints over the cable, and packed data, margins, palettes, damaged and broken-off packets |
| `version.mjs` | The player and the single file show the version at the top of the changelog, and the next number follows the last |

### Systems

| File | What it checks |
|---|---|
| `gb_models.mjs` | The Game Boy core's console choice, compatibility mode and boot files (`--boot <folder>` for your own) |
| `nes_*` | NES checks: save-state coverage, timing (`nes_timing.mjs`, with test cartridges of our own), the public test programs (`nes_test_roms.mjs`), synthetic test cartridges. `nes_equivalence.mjs` compared the core with NES_EMU 6.23 until 1.0 changed its timing on purpose; it is no longer run |
| `disk_system.mjs`, `made_disk.mjs` | Famicom Disk System checks, with a BIOS and a disk of our own |
| `cartridges.mjs` | Cartridge chips and sensors, Super Game Boy and mid-line pictures with cartridges it makes itself |
| `gb_*` | Game Boy checks: save-state coverage, the public test-ROM suites |
| `gba_*` | Game Boy Advance checks: save-state coverage, jsmolka's test ROMs, timing programs made on real consoles (`gba_timing_roms.mjs`) |
| `snes_*` | Super Nintendo checks: save-state coverage, a test cartridge built by the test, timing (`snes_timing.mjs`), and public test programs (`snes_test_roms.mjs`) |
| `vb_*` | Virtual Boy checks: save-state coverage, and a test cartridge of our own (`vb_synthetic_rom.mjs`) for the processor, both pictures, sound, timer, controller, saves, views and overclock |
| `pm_*` | Pokémon Mini checks: save-state coverage, and a test cartridge and a small BIOS of our own (`pm_synthetic_rom.mjs`) for the processor, picture, sound, timers, buttons, saves, clock and overclock |
| `gw_*` | Game & Watch checks: save-state coverage, test programs of our own for three kinds of chip (`gw_synthetic_rom.mjs`), and reading drawings and artwork (`gw_picture.mjs`) |
| `n64_*` | Nintendo 64 checks: save-state coverage, a test cartridge of our own (`n64_synthetic_rom.mjs`) for the processors, picture, sound, controllers, paks, saves, resets and overclock, another for the Transfer Pak and four Rumble Paks (`n64_gbpak.mjs`), and public test programs (`n64_test_roms.mjs`, `n64_systemtest.mjs`) |

### Whole games

These need games of your own, and run by hand.

| File | What it checks |
|---|---|
| `game_smoke.mjs` | Plays a folder of games headless with any core and flags problems |
| `playthrough.mjs` | Plays each licensed game in a folder for minutes with seeded scripted input, headless and silent (no speakers or controllers are touched). Checks save states mid-game, picture freezes and blank screens, and lists what each core noted it doesn't fully handle (`emu_notes`). Writes results, a notes summary and a picture each minute; `--frame` replays a run to any second |
