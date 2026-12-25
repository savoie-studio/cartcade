# 0007: Review of the player (24 December 2026)

After the cores ([0004](0004-nes-review.md), [0006](0006-other-cores-review.md)), the player was read line by line with the same two questions: is it ours, and is it a good way to do it? This was done by reading, not with a new scan; the earlier scan ([0003](0003-code-comparison.md)) had listed no player part as too close.

**Ours:** yes, but for the picture filters below. The menus, library, saves, backups, controls, cheats and value search are our own designs, with no libraries. Cheat formats, their keys and ZIP and SHA-256 are published facts.

| Part | Found | Now |
|---|---|---|
| Sound on its way to the sound card | Straight lines between samples: at 32,000 a second (Super Nintendo), a 10,000 Hz note 2.9 dB too quiet with a false tone 14 dB below it | A windowed sinc over 48 samples: the same strength, false tones over 70 dB below. About 3 ms of work for each second of sound |
| Sound running out or starting | Cut to silence at once, a click | Fades over 4 ms |
| The sound queue | Written twice, for the sound thread and for pages opened from a file | Once, in `audio-queue.js` |
| "Sharp pixels" | The well-known "sharp bilinear" shader, with a slip: blends jumped halfway | Our own: each dot shows the exact share of the pixels it covers |
| "CRT" | Its curve, stripes and dark corners followed common shader recipes, and it lost a third of the light | Our own, about as bright as the plain picture |
| "LCD colors" | Two color mixes from other projects, not named | Kept and credited in [IDEAS](../IDEAS.md). Our own would need measurements of the screens; the public set found says its Game Boy Color and Advance data have issues |
| Library | Its help text left out the Nintendo 64, whose games had no color label | Added |

**Looked at and kept:** the frame timing locked to the display, the storage with its read-back of every save, the controller mapping, and the two ZIP readers (the library's reads only a file's end, to stay quick).

**Checks.** `tests/audio.mjs` measures tones at six pairs of rates, and that the sound never jumps when it runs dry, is cleared or starts again. The filters were compared side by side on one Super Mario World picture. The browser test covers the rest.
