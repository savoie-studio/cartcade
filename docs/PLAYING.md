# Playing

Opening games, saving, and settings. See also [Controls](CONTROLS.md), [Systems](SYSTEMS.md), [Picture and sound](PICTURE_AND_SOUND.md) and [Cheats](CHEATS.md).

## Open a game

Choose **Open…**, or drop a file on the player. Nothing is uploaded.

| System | Files |
|---|---|
| NES | `.nes` |
| Famicom Disk System | `.fds` |
| Game Boy, Game Boy Color | `.gb`, `.gbc`, `.cgb` |
| Game Boy Advance | `.gba` |
| Super Nintendo | `.sfc`, `.smc` |
| Nintendo 64 | `.z64`, `.n64`, `.v64` |
| Virtual Boy | `.vb`, `.vboy` |
| Pokémon Mini | `.min` |
| Game & Watch | the game's ZIP, as MAME has it |

A ZIP with one of these inside works too.

No game at hand? The built-in **Test system**, under **More**, tries out the whole player:

- The arrow keys move the box.
- X, Z, S and A play tones. Q and W play noise on the left and right.
- Enter adds to the save counter at the top right, which is kept as the game's save.

## Library

**Library** lists the games in the folders you add.

- **Finding games:** subfolders are searched too. Each file is recognized by its contents, and anything that isn't a game is left out. A Color-only game counts as Game Boy Color whatever its file is called.
- **Browsing:** narrow the list by system, or search. A click plays the game.
- **Favorites:** the star goes by a game's system and file name, so it survives moving the folder.
- **Your files stay where they are.** Only names, places and systems are remembered.
- **Changes:** press **Rescan** after adding or removing games.

With no game running, the library opens by itself when it has games. A game with an unsupported cartridge chip is listed, but refused when played.

### After a reload

- **Chrome and Edge** keep the folder, and ask again before reading it.
- **Other browsers** never keep access, so add the folder again.
- **No "Add folder" window?** Drag the folder onto the player. Some browsers, such as DuckDuckGo on the Mac, only offer a window for files.

A folder the browser can no longer read is taken out of the library, with a message. Game saves are never touched.

## Game saves

What you save inside a game is kept in this browser, tied to that exact game file.

- **Stored** within two seconds of a change, and when the page is hidden. Each write is read back to check it.
- **If storing fails,** a warning with an Export button stays until it works again. Opening another game first asks whether to download the save or keep playing.
- **If a stored save can't be read,** the player asks before starting without it, and never writes over it.

**Browsers can clear their storage, so export the saves you care about.**

### Import and export

Saves are `.sav` files.

- **By itself:** a save file next to a game in a library folder, with exactly the game's name (`Game (USA).nes` and `Game (USA).sav`), is imported when you play the game and no save is stored for it yet. After that the stored save counts, and the file is never changed. A game opened as a single file can't do this: the browser doesn't show the player what is beside it.
- A file shorter than the game needs is filled out with zeros. Other emulators make these for some small saves and for games with a clock.
- A longer file is refused, and the message gives both sizes.
- **Nintendo 64:** a save is the cartridge's own memory followed by the 32 KiB Controller Pak. Importing another emulator's `.eep`, `.sra`, `.fla` or `.mpk` replaces only that part.

### Games with a clock

Pokémon Gold, Silver, Crystal, Ruby, Sapphire and Emerald, Boktai and others keep time while the game is closed or paused, or the computer sleeps. Loading a save state brings the clock up to now as well. An imported save goes on from the time it holds, or from its file's date.

## Save states

A save state keeps the whole console at one moment.

- Each game has four slots, each with a small picture.
- **F5** saves and **F8** loads the slot chosen in the settings.
- **Undo load** goes back to just before the last load.
- States can be exported and imported as `.mstate` files.
- A state from another game is refused. So is one made with a different BIOS, or on a different Game Boy console. States made before December 2026 don't say which game they are from, and still load.

States [stay good when the emulator changes](CORE_INTERFACE.md).

### Last played

Closing a game keeps your place in a slot of its own. It is also kept every minute, and when the page is hidden.

Turn on **Open games where you left off** to return there by itself; it's off at first. It isn't used if the game's own save is newer. Nothing is kept for a game played for less than ten seconds, or while two games are linked.

## Speed

**Fast forward** (F4) runs at 3 times normal speed, or 2 to 10 times with the slider. The sound keeps its pitch, and can be muted. A game too heavy for that speed runs as fast as it smoothly can, and a badge shows the real speed. Cartridge clocks keep to real time.

**Quicker controls** (off at first) shows what a button does one or two pictures sooner. The game plays the same, but the computer does two to three times the work. It rests during fast forward, with a Game Boy game in a Transfer Pak, and while two games are linked or the printer is plugged in.

**CPU overclock** (off at first) gives the console's processor 150% or 200% of its time, so crowded scenes slow down less. Sound and game speed stay the same.

- It starts a few seconds after the game does: 3 on the Nintendo 64, 10 on the NES and Super Nintendo. Many games stop if they start up any faster.
- A few games always run at normal speed, or at 150% at most. The [core READMEs](../README.md#systems) name them.
- Other games can still misbehave. Turn it off if one does.

[How the overclock works](BUILDING.md#how-the-cpu-overclock-works) is for the curious.

## Settings

The settings have four tabs: **Game**, **Picture and sound**, **Controls** and **System**. The Settings button hides them, so the game fills the window. Reset, Power cycle, Close game and the Test system are under **More**.

- **For one game only:** under Game, **Only for this game**, tick a group such as picture, sound or buttons. What you change there while the game runs stays with that game.
- **Hide what you don't use:** System, **Systems and features** turns off systems, and features such as the link cable or cheats. Nothing is deleted unless you ask, and it all comes back when turned on again. Something that needs another feature goes off with it. This doesn't make the player faster.
- **Saved games:** System, **Saved games** lists what is stored for each game, to delete in parts or for several games at once. A running game's save can't be deleted.
- **Time played** counts only while a game runs.
- **Reset everything,** at the bottom of the System tab, deletes all saves, states, BIOS files and settings, after asking.

## Backup

System, Backup, **Export everything** makes one ZIP of every game's saves, states, cheats, time played and own settings, plus the shared settings and BIOS files.

**Import backup** checks the whole file, says what it will replace, then writes it all at once and restarts the player. Games not in the backup keep what they have. Library folders can't be backed up.

The `.sav`, `.mstate` and `.cht` files in the ZIP also work one at a time with Import save, Import state and Import cheats.
