# Licences

MULTI_EMU is mostly code written for this project, under the MIT License ([LICENSE](LICENSE)), plus one short piece of someone else's. The single-file player, `dist/MULTI_EMU.html`, contains both, so `tools/build_single_player.mjs` puts the notices and licence texts at the top of that file, where they travel with every copy.

| Part | Where | Licence |
|---|---|---|
| The project's own code: cores, player, tools and tests | everything not listed below | MIT, [LICENSE](LICENSE) (chosen December 2026: short, widely understood, and compatible with the piece below). |
| The answer to the Nintendo 64's 6105 lock-out chip, by X-Scale | `challenge()` in `cores/n64/n64_pif.c` | BSD 2-clause, [cores/n64/LICENSE-cic-6105.txt](cores/n64/LICENSE-cic-6105.txt). Changed here: rewritten to work in place on the console's memory. |

The hardware these cores imitate was worked out over many years by other people, whose published findings and emulators were used as references: among them NESdev, Pan Docs, GBATEK and fullsnes, n64brew, bsnes, SameBoy, mGBA and Mesen. The S-DD1 and SPC7110 formats are known thanks to Andreas Naive and neviksti. No code from those emulators is included.

Test programs (Mooneye, Blargg, jsmolka's gba-tests and others) are used from outside the project and are not included in it. No games, BIOS files or firmware are included.
