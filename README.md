# Cartcade

A game emulator for eleven Nintendo consoles and handhelds, in one HTML file. It runs in your browser, works offline, and uploads nothing.

![The player running its built-in test system, with the settings open beside the picture](docs/images/player.png)

## Play

1. Download `cartcade.html` from the [latest release](https://github.com/savoie-studio/cartcade/releases/latest).
2. Double-click it.
3. Choose **Open…** and pick a game, or drop one on the page.

No games are included. To look around without one, choose **Test system** under **More**.

## Systems

| System | BIOS file |
|---|---|
| [NES](cores/nes/README.md) | None |
| [Famicom Disk System](cores/nes/README.md) | **Needed** |
| [Game Boy, Game Boy Color, Super Game Boy](cores/gb/README.md) | Optional |
| [Game Boy Advance](cores/gba/README.md) | Optional |
| [Super Nintendo](cores/snes/README.md) | None, but [a few games](docs/SYSTEMS.md#bios-files) need a chip file |
| [Nintendo 64](cores/n64/README.md) | None |
| [Virtual Boy](cores/vb/README.md) | None |
| [Pokémon Mini](cores/pm/README.md) | Optional |
| [Game & Watch](cores/gw/README.md) | None |

## Features

- **Library** with box art, favorites, search and time played
- **Save states**, automatic game saves, and a full backup in one file
- **Link cable** between two games side by side, and the Game Boy Printer
- **Controllers**, light guns, mice, and touch buttons on phones and tablets
- **TV view**, worked entirely with a controller
- **Picture filters**, such as CRT, scanlines and handheld screens
- **Fast forward**, CPU overclock and quicker controls
- **Cheat codes**, screenshots and video clips

## Good to know

- Browsers can clear their storage. Export the saves you care about.
- Chrome on a Mac has had the most testing. Other browsers and slower computers have had less, above all with Nintendo 64 games.
- A controller appears only after you press a button on it.
- The e-Reader's cartridge starts, but [can't read cards](docs/IDEAS.md).

## Documentation

**Using it**

- [Playing](docs/PLAYING.md): opening games, the library, saves, speed, settings and backups
- [Controls](docs/CONTROLS.md): keys, controllers, light guns, TV view and touch
- [Systems](docs/SYSTEMS.md): BIOS files, disks, the link cable, the printer and the Transfer Pak
- [Picture and sound](docs/PICTURE_AND_SOUND.md): filters, screenshots, clips and box art
- [Cheats](docs/CHEATS.md): codes, and finding your own

**Working on it**

- [Building and testing](docs/BUILDING.md), and where everything is
- [The core interface](docs/CORE_INTERFACE.md): how a console plugs into the player
- [Pass lists](docs/PASS_LISTS.md): what each system is tested against, and its known failures
- [Goals and scope](docs/PURPOSE.md), [ideas and thanks](docs/IDEAS.md), and the [changelog](CHANGELOG.md)

## How it was made

Claude, an AI by Anthropic, wrote the code, the tests and these documents. savoie-studio decided what it should be, chose what went in and what came out, and found many of its bugs by playing.

It is a personal project: use it, change it and share it as you like, but no support is promised.

## License

[MIT](LICENSE). The third-party code inside is listed in [LICENSES.md](LICENSES.md).

Cartcade is an independent project. It is not affiliated with, endorsed by or sponsored by Nintendo or any other company. Console and game names are trademarks of their owners and are used only to say what the emulator works with. No games or BIOS files are included.
