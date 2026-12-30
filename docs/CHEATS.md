# Cheats

Each game has its own list, under Settings, Game, **Cheats**.

## Codes

| System | Codes |
|---|---|
| NES | Game Genie (6 or 8 letters), Action Replay |
| Game Boy, Game Boy Color | Game Genie, GameShark, CodeBreaker |
| Super Nintendo | Game Genie, Action Replay |
| Nintendo 64 | GameShark |
| Game Boy Advance | GameShark / Action Replay v1–v2, Action Replay v3 / GameShark SP, CodeBreaker |
| Any system | `ADDRESS:VALUE`, or `ADDRESS?COMPARE:VALUE` for a byte in the game itself |

Game Boy Advance codes can be encrypted or not. Their type is detected, or you can choose it. Master codes aren't needed, and are skipped.

**Not supported:** Game Boy Advance and Nintendo 64 codes that wait for the cheat device's own button, change its encryption (`DEADFACE`) or write to the console's registers.

## Find a value

**Find a value** makes a cheat without a code. Search the game's memory for a number you can see, such as your lives. For something you can't see, search by how it changes. Then turn a result into a cheat.

## Import and export

Lists are `.cht` files, in RetroArch's format with an extra line for a chosen Game Boy Advance code type.

- Importing replaces the list, and asks first if the game already has cheats.
- Each cheat is on or off as the file says.
- A file with no usable code changes nothing.
- RetroArch entries described by a memory position instead of a code are skipped.

## Cheats and saves

Cheats aren't part of save states, but what they change in memory is. A game can also write it into its own save.
