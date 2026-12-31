# Picture and sound

All of this is under Settings, **Picture and sound**, unless it says otherwise.

## Presets

One choice for consoles played on a television, and one for handhelds. The player uses the one for the game you open. The Super Game Boy counts as a television console.

| For | Preset | What it looks like |
|---|---|---|
| Both | Sharp | Plain pixels |
| Television | Old TV | CRT with a composite cable |
| Television | Good TV | CRT with S-Video |
| Handhelds | Handheld screen | LCD grid, LCD colors and ghosting |

Changing one of a preset's settings makes it **Your own mix**, which is kept while you try the presets.

## Picture settings

- **Filters:** sharp, smooth, scanlines, LCD grid and CRT. They need a browser with WebGL2.
- **TV cable:** S-Video softens colors a little. Composite also blends fine patterns into colors and fringes, as most televisions showed them. Best with the CRT filter.
- **LCD colors:** shows Game Boy Color and Advance games in the paler colors of the console's own screen, which they were drawn for. Set for each system.
- **Screen ghosting:** blends each Game Boy or Game Boy Advance picture with the ones before.
- **Brightness:** 50% to 200%. Up brings out dark places while black stays black and white stays white; down dims the whole picture.
- **Stretch to 16:9:** for Nintendo 64 games with a widescreen mode, such as Donkey Kong 64 (Options, Screen size). Those squeeze a wider view into the picture for a widescreen television to stretch. Turn on the game's mode as well; without it everything looks too wide. Kept for each game.
- **Whole-number scaling:** gives every line the same height, so scanlines come out even.
- **Trim edges to fill:** lets whole-number scaling go one size up when that cuts at most a fourteenth of the picture. Handheld games are never trimmed.

The cable, LCD colors, ghosting, scaling and trimming are off at first. Save-state pictures always show the raw colors.

### Smooth motion

When the display's refresh rate is within 0.5% of the game's, or of a multiple of it (such as 120 Hz), each picture stays up for the same number of refreshes. The sound absorbs the small difference. Otherwise the game keeps its exact speed, and a picture may repeat or be skipped now and then.

## Sound

- **Filters:** off, soft, warm (a TV speaker) and handheld speaker
- **Volume:** a master volume and mute, plus one for each of the console's sound channels

## Screenshots and clips

**F6** saves a screenshot, as shown on screen with its filters. **F7** starts and stops a video clip, as MP4, or WebM where the browser can't make MP4.

With **Choose where each clip goes** on, in Chrome and Edge, a clip is written to its file as you play. End the clip before closing the page, because the file is only put in place then. Otherwise the clip is held in memory and downloaded at the end.

## Box art

The library and the TV view show a cover for each game that has a picture.

1. Make a folder called `boxart` beside your games.
2. Give each picture the game's exact file name. `snes/My Game (USA).sfc` goes with `snes/boxart/My Game (USA).png`. JPEG and WebP work too.
3. Press **Rescan** in the library.

Only the exact name counts, so a picture is never a guess. A game without one shows its title. **Picture…** under a cover hides it, or puts a file of your own in its place.

### Finding pictures

A small tool looks for your games in the [libretro collection](https://thumbnails.libretro.com):

```sh
python3 tools/box_art.py <games folder>
```

It only reports what it finds and the size. Add `--download` to fetch the pictures, and `--near` to put close matches aside for you to judge. A picture you move into a folder inside `boxart`, such as `_wrong_`, isn't shown or fetched again.

The pictures belong to the games' publishers and aren't part of this project. The player itself never goes online for them.
