# 0008: Slow controls and scenes in the Kirby games (24 December 2026)

The owner played six Kirby games at the default settings and found the controls, a few places with enemies and one doorway a little slow, and wrong colors at the left of the NES game. The games were replayed from the owner's save states.

**Buttons.** How many more pictures pass before a button shows, after the one it is pressed in:

| Game | Pictures |
|---|---|
| Kirby's Adventure, Dream Land 2, Nightmare in Dream Land | 1 to 2 |
| Kirby Super Star | 2 to 3 |
| Kirby 64 | 4 to 5 (it draws 30 pictures a second) |

This comes from the games. The player adds no picture of its own: it reads the buttons, runs the frame and draws it in the same screen refresh. "Quicker controls" now takes one or two pictures off.

**Slowdown.** Steps the game skipped in 1,500 pictures of scripted play:

| Game | As the console | Overclock 200% |
|---|---|---|
| Kirby's Adventure | 14 | 0 |
| Kirby's Dream Land 2 | 1 | 0 |
| Kirby Super Star | 159 | 63, mostly in two long stretches |
| Nightmare in Dream Land | 0 | 0 |

The computer was never the cause: a frame took 0.3 to 4 ms of the 16.7 there are. The games ran out of the console's processor time, which the overclock adds to. Kirby's Adventure's first door is dark for 19 pictures, and 13 at 200%. Which doorway the owner meant isn't known.

**Left edge.** The game's own copy of the color table in its memory holds the wrong colors, and the picture memory matches it, so the core shows what the game asks for. Televisions hid that edge; a setting now does.

**Found on the way.** With the Super Nintendo overclock on, two small counters were cleared just before a frame's last instruction ended, so a state saved then didn't go on exactly the same. They are now cleared as a frame starts.
