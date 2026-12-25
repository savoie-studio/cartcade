# 0009: Playtest of every picture and sound setting (24 December 2026)

28 Kirby, Castlevania, Mario and Mega Man games on every system, without overclock. Each was carried into real play once, then the same moves were made from there, with real key events, in the real player in Chrome (Apple M4 Max, 60 pictures a second, 3024 by 1532 dots): 6 seconds for each setting, 449 runs in all. The moves were scripted, so this finds faults, not whether a game feels good.

**What held in every run.** The games went exactly the same way whatever the setting. The sound never ran dry. Four pictures of about 160,000 came late, each alone. Work for a picture, of the 16.7 ms there are:

| Setting | Typical | Worst |
|---|---|---|
| Any filter, NES to GBA | 1.2 ms | 4.1 ms |
| Quicker controls 1 / 2, NES to GBA | 2.1 / 3.0 ms | 5.2 / 7.3 ms |
| Any filter, Nintendo 64 | 4.6 ms | 8.8 ms |
| Quicker controls 1 / 2, Nintendo 64 | 9.5 / 13.8 ms | 13.8 / 18.0 ms |

So on the Nintendo 64, two pictures ahead is at the limit even of a fast computer.

A press was drawn about 12 ms later (14 on the Nintendo 64), plus the game's own delay.

**Sound filters**, recorded from the player on 11 games: no gaps or clicks, and each filter as strong as its design says, within 3 dB in nearly every band.

**Light and color against the plain picture** (middle game; light as it is seen, not as numbers): smooth 99%, scanlines 100%, CRT 97%, S-Video and composite 99%, ghosting 101%. LCD colors keep 97% of the light and 62% of the color strength, as meant.

**Found and fixed.**
- The NES picture had a black frame of 8 dots painted over it. Castlevania's score starts in those dots.
- A key let go before the next picture was missed: about 6 of 10 taps of 6 ms. It now counts for one picture.
- After a busy start up to 0.23 seconds of sound could be waiting, and drained so slowly that it came late for half a minute. Past 0.15 seconds, the player now skips to 0.06 at once, with a 4 ms glide.
- The LCD grid kept only 67 to 86% of the light. It now keeps 90 to 99%: white can't be made brighter, so bright scenes still lose some.
