# 0005: Faster Nintendo 64 drawing (24 December 2026)

The plan was to translate N64 code to WebAssembly as it runs. Measuring came first, and showed that drawing took the most time in most games: from a third to 70%, against 11 to 29% for the processor. So the drawing was made faster instead.

**What changed.** `n64_rdp_four.h` draws four neighboring pixels at once. The lines it covers are most of what games draw. `draw_line` in `n64_rdp.c` still draws lines of one to three pixels, video textures, 8-bit pictures, a first color cycle that uses the pixel before, and buffers at odd places (`four_can`). Nothing in the save states changed.

| Game | Before, ms a frame | After | Times as fast |
|---|---|---|---|
| F-Zero X | 7.77 | 4.47 | 1.74 |
| Perfect Dark | 7.34 | 4.75 | 1.55 |
| Banjo-Tooie | 4.11 | 3.09 | 1.33 |
| Donkey Kong 64 | 6.05 | 4.62 | 1.31 |
| Mario Kart 64 | 5.12 | 3.94 | 1.30 |
| Super Mario 64 | 4.02 | 3.11 | 1.29 |
| GoldenEye 007 | 6.22 | 5.07 | 1.23 |
| Conker's Bad Fur Day | 6.69 | 5.78 | 1.16 |

Measured on one Mac, 900 frames after the first 1,200, in Node. Over all 305 games, from power-on, the average is 1.2.

**Checks.** All 305 games, 700 frames each with buttons pressed: the picture is the same in every frame, and the whole save state at the end. `tests/n64_draw.mjs` draws random scenes both ways; 100,000 were run, with settings no game uses. It was tried on versions of the code broken on purpose, and noticed every one.

**The cost.** What a pixel does is now written twice, so a change must be made in both places. The test is there for that.

**Next, if ever.** The largest shares are now the processor's interpreter (20 to 37%) and the RSP's (17 to 28%).
