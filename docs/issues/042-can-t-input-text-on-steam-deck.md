# #42: Can't input text on Steam Deck

- **State:** open
- **Author:** @LanHikari64
- **Created:** 2026-11-06 · **Last update:** 2026-11-07 · **Closed:** -
- **Labels:** none
- **URL:** https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/42
- **Comments:** 3

## Original report

The in-game keyboard does not appear and using the Steam Deck's built-in keyboard doesn't do anything.

## Comments

### @josiahg2502-glitch — 2026-11-06

Thanks, and thanks for trying it on a real Deck: yours is the first report from one. This was a port bug. The keyboard is drawn with a Windows
library, so on Linux it never came up, and nothing you typed could reach the game. 1.0.3 draws the same keyboard on Linux, in the game's own
page: use the d-pad or stick and A, or a keyboard. I tested that drawing on Windows, not on a Deck, so please tell me if it comes up for you.
To update, run `scripts/linux/update.sh` in the container, or use "Update to the newest release" on the game's menu entry.

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/42#issuecomment-6684422681>

### @LanHikari64 — 2026-11-06

> To update, run `scripts/linux/update.sh` in the container, or use "Update to the newest release" on the game's menu entry.


Neither of those seem to work. the first one says no such file unless i copy the full location from the file browser at which point it takes the command and does nothing, and the  second one instantly stops and  tells me to  look at  an empty log file

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/42#issuecomment-6689850969>

### @LanHikari64 — 2026-11-07

i reinstalled and the keyboard appeared but now i am having the same issue as #50

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/42#issuecomment-6701780175>

---
*Captured 2026-12-15 from https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/42 (GitHub API). Bodies and comments verbatim; images/links point at their original GitHub/Discord URLs.*
