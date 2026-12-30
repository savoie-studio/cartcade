# Systems

What is particular to each console, and the things you can plug into them. How exact each one is, and its known failures, is in its [own README](../README.md#systems) and the [pass lists](PASS_LISTS.md).

## BIOS files

Some consoles run a startup program of their own, the BIOS. It can't be included, so most have a built-in replacement.

| System | BIOS |
|---|---|
| Famicom Disk System | **Needed:** 8 KiB, often called `disksys.rom` |
| Game Boy, Color, Super Game Boy | Optional: a boot file for each console |
| Game Boy Advance | Optional: 16 KiB, shows the boot screen |
| Pokémon Mini | Optional |
| Super Nintendo | Optional files for the Cx4 and DSP-1 chips. **Needed** only by the few games with a DSP-2, DSP-3, DSP-4, ST010, ST011 or ST018 chip |
| NES, Nintendo 64, Virtual Boy, Game & Watch | None |

Add them in Settings under System, **BIOS**: choose a file, press **Add a BIOS folder…**, or drop files or a folder there.

- From a folder, each system takes what it recognizes. For a chip with both a whole file and halves, the whole one is kept. If several files would do, you choose. A system that already has a BIOS keeps it.
- A file is checked, kept in this browser, and used from the next game you open.
- **Remove** goes back to the built-in replacement.
- A save state remembers the BIOS it was made with, and is refused under another.

## Famicom Disk System

Add the drive's BIOS, then open a `.fds` file.

- **Changing sides:** the side a game asks for goes in by itself. To do it by hand, use the Disk panel or the big menu; **Change sides by itself** turns the automatic way off.
- **Saving:** games save to their disk. The changed disk is kept in the browser, and your file isn't changed. **Export save** gives the disk as a file without a header.

## NES

- **Run games on** chooses between the American or Japanese console and the European one. Automatic goes by the file.
- **Hide the picture's edges** (off at first) cuts 16 dots at the left and 8 at the other sides. Televisions hid them, and some games leave scraps there.

## Game Boy

**Run games on** plays any Game Boy game on a Game Boy, Super Game Boy, Game Boy Color or Game Boy Advance, instead of the one it was made for. It takes effect when a game is opened or power cycled. Saves inside games work on all of them; a save state doesn't.

## Virtual Boy

System, Virtual Boy chooses how to show the two pictures, one for each eye: flat, for red and cyan glasses, or side by side. It also sets the color.

## Game & Watch

Open a game's ZIP as MAME has it. For the printed background and the case, add its artwork ZIP in one of two ways:

- Put it in a folder called `artwork` beside the game in the library, with the same file name.
- Open it while the game runs.

System, Game & Watch shows the screen, the whole unit, or the bare screen.

## Link cable

For trades, battles and two-player games on the Game Boy, Game Boy Color and Game Boy Advance.

1. Open a game.
2. Under **Link cable**, choose a second game for the same console.
3. Both appear together, with a line under the one you control. **F9** changes over, and the sound follows. A second controller plays the other game.

**Saves:** each game uses its own save, so traded Pokémon are there when you next play it alone. A second copy of the same game has a save of its own. **Import its save** and **Export its save** are for the second game, and importing restarts only that one.

**While linked:**

- Save states and quicker controls wait until the cable is out.
- Cheats, tilt and rumble work in the first game.

**Not supported:** more than two consoles, the Wireless Adapter, sharing one cartridge between two consoles, and linking a Game Boy game to an Advance game.

## Game Boy Printer

Prints Game Boy Camera photos, the Pokédex, the Trading Card Game's cards, Super Mario Bros. Deluxe's calendar and others.

Under Link cable, choose **Plug in the printer**, then print from the game. **Save as PNG** keeps a print at four times its size; prints are gone when the page closes. The printer uses the link port, so it can't be used along with a second game. Save states work.

## Nintendo 64 controller paks

**Controller Paks and rumble** sets what is in each controller, for every game.

- **Controller Pak:** holds saves. Controller 1 only.
- **Rumble Pak:** shakes the controller.
- **Transfer Pak:** takes a Game Boy game.

Automatic puts a Controller Pak in controller 1 for games without save memory of their own, and Rumble Paks everywhere else.

### Transfer Pak

For games that read a Game Boy cartridge, such as Pokémon Stadium.

1. Choose **Transfer Pak** for a controller.
2. Choose a Game Boy game, from the library or a file.
3. Power cycle. Most games look for it only when they start.

The Game Boy game comes with the save this browser keeps for it, and what the Nintendo 64 game changes is there when you next play it. Loading a Nintendo 64 save state never brings back an older Game Boy save.

The choice is remembered, but a game opened as a file must be chosen again next time, unless the library has it too. Cartridges with the usual chips work: MBC1, 2, 3 and 5.
