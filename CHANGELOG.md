# What's new

## 1.2.1 (31 December 2026)

- Library: box art no longer flickers while you scroll, in the TV view too. Pictures are read further ahead, and each is shown once it is ready to draw.

## 1.2 (31 December 2026)

- Brightness, under Picture and sound and in the big menu: up brings out dark places without washing out the rest, down dims the picture. A game can keep its own.
- Nintendo 64: Stretch to 16:9, under Picture and sound, for games with a widescreen mode of their own, such as Donkey Kong 64. It is remembered for each game.
- Library: a save file next to a game, with exactly its name and ending in `.sav`, is imported the first time you play the game.
- Game Boy Advance: BattleBots: Beyond the BattleBox no longer stays on a white screen. Writing to a cartridge's EEPROM save chip now takes the time it does on the console.
- Game Boy Advance: the GBA Videos on 64 MB cartridges play: Shrek, Shrek 2, Shark Tale, Shrek + Shark Tale, and Disney Channel Collection Volume 2.
- Nintendo 64: Dezaemon 3D keeps its saves. Its cartridge has three times the usual save memory.
- Game Boy Advance: Blades of Thunder plays without a BIOS file; it stayed on a black screen. The sleep mode of Spyro: Season of Ice and Cabbage Patch Kids: The Patch Puppy Rescue can be left again with a button. Rayman 3's sleep mode sleeps, instead of ending at once.
- NES: four more kinds of cartridge play, those of Mappy Kids, Thunderbolt Fighting Plane, Hammerin' Harry 2, and the later releases of Exploding Fist, River City Basketball and River City Fighting Legend.
- Super Nintendo: Trials of Mana no longer goes black after its opening, and SD Gundam GX asks for the chip file it needs, the DSP-3, and plays with it.
- Super Nintendo: Football Fury, which stayed black, Marko's Magic Football, which crashed, and Super Soccer, which went black after its menu, play.

## 1.1 (29 December 2026)

- A new name: Cartcade, which was MULTI_EMU. Saves, save states and settings in the browser stay where they were, and older backups can still be imported. The single file is now `dist/cartcade.html`.
- Pick up where you left off: closing a game keeps the place it was at, as Last played in the list of save-state slots. With "Open games where you left off" on, under Save states, games open there by themselves. A newer save you imported or played elsewhere always wins.
- Delete just what you want: Settings, System, Saved games lists what is stored for each game, and any save, save state, cheat list or time played can go by itself, or several games' at once.
- Settings for one game: under Game, Only for this game, tick picture, sound, overclock and quicker controls, console, or buttons and accessories. What you change there while the game runs then stays with it, and other games keep the shared settings.
- Box art: with pictures in a folder called `boxart` beside the games, the library and the TV view show covers. Only a picture with the game's exact name is used, a game without one shows its title, and any picture can be hidden or replaced. A small tool finds the pictures for your games and tells the size before it downloads anything.
- Favorites: a star beside each game in the library, with a list of their own there and in the TV view.
- Time played, shown quietly in the Game panel, the library's tooltips and Saved games. Pauses don't count. It can be cleared for one game or all.
- Screenshots (F6) and clips (F7), under Game, More and the big menu, saved as files and never kept in the browser. In Chrome and Edge a clip is written straight to the file you choose while you play; elsewhere it is downloaded when you stop. Clips have the sound even when the player is muted, and pause with the game.
- Autofire, under Controls: ticked buttons are pressed again and again while held, at a speed you choose. Off until you tick one.
- Turn off what you don't use: Settings, System, Systems and features has a switch for each system and for features such as the link cable, the Game Boy Printer or cheats. What is turned off disappears with its settings, games, saves and BIOS files, and is back when you turn it on again. The player asks first, says what else goes along, and deletes stored data only if you choose that.
- Link cable: two Game Boy, Game Boy Color or Game Boy Advance games side by side, for trades, battles and two-player games. Choose the second game under Link cable; F9 changes which one you control, or a second controller plays it. Each game keeps its own save, and you can import or export the second one's there.
- Game Boy Printer: plug it in under Link cable and print from the game. Camera photos, Pokédex pages and calendars come out as paper you can save as PNG.
- Pokémon Mini: all eleven games play, with sound, saves, the clock, rumble, save states and cheats. No BIOS file is needed. C is R, shaking the console is L, and the power button, which some games are ended with, is Select. The grays the games make by blinking are steady. Two consoles can't be connected by infrared.
- Game & Watch: 56 units play, from Ball to Mario the Juggler, with sound, save states and cheats. With an artwork ZIP they show the printed background behind the black figures, their shadows, or the whole unit with its buttons moving. Games for two hands use both sides of the controller, and the Micro Vs. games take a second one.
- Virtual Boy: all its games play, with both D-pads, sound, saves, save states and cheats. Choose under System how to see them: flat, with red and cyan glasses, or side by side with or without crossing your eyes, and in red as on the console, white, green or amber.
- Famicom Disk System: disk games (.fds) play, with the drive's extra sound channel and saving to disk. They need the drive's own BIOS file, added in Settings under System, BIOS. A game gets the disk side it asks for by itself, and you can change sides by hand in the Disk panel or the big menu.
- NES: the Zapper, aimed and fired with the mouse (Duck Hunt, Hogan's Alley, Wild Gunman and others), Arkanoid's paddle, and the Four Score for up to four players.
- Super Nintendo: the mouse (Mario Paint) and the multitap for up to five players (Super Bomberman and others).
- Accessories are plugged in by themselves for the games that need them, and can be chosen under Controls.
- Fast forward has a speed slider, 2 to 10 times normal, under Speed and in the big menu. A game too heavy for the chosen speed now runs as fast as it smoothly can, where the picture and sound used to break up. Its sound can be muted.
- Fast forward no longer speeds up a cartridge's clock: the time of day in Pokémon Gold, Silver and Crystal and others stays right.
- CPU overclock, from a check of every game at 150% and 200%:
  - Game Boy Advance: Golden Sun: The Lost Age, Mario Golf: Advance Tour and Mario Tennis: Power Tour no longer stop when it is on.
  - NES and Super Nintendo: it starts 10 seconds after the game does. Many games stopped on a black screen when they started up faster (Zombies Ate My Neighbors, B.O.B., Tuff E Nuff, Super Valis IV, both Dizzy games, Firehawk and others).
  - A few games that stop later when faster now always run at normal speed: Aero the Acro-Bat, Chester Cheetah: Wild Wild Quest, Super International Cricket, Super Cars, Iridion 3D and Starshot. Milo's Astro Lanes goes up to 150%.
- Nintendo 64 is no longer on trial: it is a full part of the player, like the other systems.
- Nintendo 64: Donkey Kong 64's story scenes after starting a new game no longer freeze. They could at any speed; fast forward only got there sooner.
- Nintendo 64: Donald Duck: Goin' Quackers always runs at normal speed. With the CPU overclock, Donald could freeze for good after a conversation.
- New layout: one slim bar with pause, fast forward, save and load, and settings in four tabs instead of one long list.
- TV view: large text and full screen for the couch, worked entirely with a controller. Press both sticks in (or F2) for the menu.
- Touch buttons for phones and tablets, with each system's own buttons, upright and sideways.
- A library folder is no longer dropped when the browser couldn't ask for access to it.
- NES: stray dashes and lines at the edge of status bars and split pictures are gone (Ufouria, Where's Waldo, Hammerin' Harry, Tiny Toon Adventures 2, Captain Skyhawk and many others).
- NES: many more Japanese games load, from thirteen more kinds of cartridge: Crisis Force, Bio Miracle Bokutte Upa, Arkanoid II, Crazy Climber, Choplifter, Dragon Buster, Galaxian and others.
- NES: the European cartridge with Super Mario Bros., Tetris and Nintendo World Cup now loads (mapper 37).
- Super Game Boy: a game that changes its border no longer shows a scrambled one for a moment first (Mario's Picross, Street Fighter II, Desert Strike and others).
- Super Nintendo: Rendering Ranger R2 no longer stays black after its opening logo. Its two processors could lose step while passing bytes to each other.

## 1.0 (25 December 2026)

The first numbered version. The project was called MULTI_EMU then.

**Plays** NES, Game Boy, Game Boy Color, Super Game Boy, Game Boy Advance and Super Nintendo games, and Nintendo 64 games on trial, from one page that works offline.

**Cartridges and extras**
- NES: about 50 kinds of cartridge board, and the sound chips of the VRC6, VRC7, Namco 163, MMC5 and Sunsoft 5B.
- Game Boy: the chips of licensed cartridges, with tilt, rumble, clocks and the Game Boy Camera, and Super Game Boy colors, borders and extra controllers.
- Game Boy Advance: tilt, twist, rumble and sunlight sensors, and clocks. No BIOS file is needed.
- Super Nintendo: Super FX, SA-1, S-DD1, SPC7110, DSP-1, Cx4 and OBC1 games, and the Super Scope, aimed with the mouse. DSP-2 to 4 and the ST010, ST011 and ST018 run with your own chip files.
- Nintendo 64: analog stick, four controllers, and a Controller Pak, Rumble Pak or Transfer Pak in each.

**The player**
- A library of game folders, with games recognized by their contents.
- Save states that stay good when a core changes, and in-game saves you can export.
- Cheat codes for every system, a value search, and cheat import and export.
- Backup of everything in one ZIP, and restore.
- Controller mapping for each controller and system, and quicker controls that show a press one or two pictures sooner.
- Picture presets, one choice for TV consoles and one for handhelds: sharp pixels, scanlines, CRT, TV cable, LCD grid, LCD colors and screen ghosting.
- CPU overclock, fast forward, smooth motion, sound filters, and shortcuts.

Known limits are in [README.md](README.md) and in each core's README. What each system is tested against is in [docs/PASS_LISTS.md](docs/PASS_LISTS.md).
