# #27: settings not synced, no controller gui, & time and date is apparently different or not right (time and date issues)

- **State:** closed
- **Author:** @Qwertypdeb
- **Created:** 2026-11-04 · **Last update:** 2026-11-05 · **Closed:** 2026-11-05
- **Labels:** none
- **URL:** https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/27
- **Comments:** 2

## Original report

- controller gui (so it's more user friendly to change controller settings)
- unsynced settings between launcher and f1 ingame menu (f1 menu doesn't save as a result)
- mouse controls toggle is missing from the launcher settings
- time and date problems (optionally, you could provide some time and date settings in the game, if you need to, like how there is in Eden, if there's pc time syncing issues, but idk if that's a me issue or an actual issue lol)
- probably disclose somewhere that parts of the game may lag until cached or something (as for if it's common sense, it depends on how tech savvy the person is... which will probably depend on your target audience.)

Here's what I said in the discord, but summarised.


Additional notes: For time and date, could you add in some kind of debug tool that lets us check what the game thinks the current time and date is? Then we can know if it's correct or not. (update: I forgot the game already shows you the time and date. The debug tool probably isn't needed. yeah idk what's going on here lmao)

Time and Date context:
I transfered my save from Eden Emulator, to your recomp. That might be related but idk how to get more details on this.

## Comments

### @Qwertypdeb — 2026-11-04

<img width="1920" height="1080" alt="Image" src="https://github.com/user-attachments/assets/2393db40-45a1-43bf-aa0e-3c2024bee74a" />

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/27#issuecomment-6639088539>

### @josiahg2502-glitch — 2026-11-05

Thanks, this was a useful list. In 1.0.2:

- **Settings not synced:** confirmed and fixed. The launcher kept its own copy of the settings and wrote it back at your next
  change, undoing what the F1 menu had saved. It now reads the file first, and shows what F1 changed.
- **Mouse controls:** now a row in the launcher's SETTINGS.
- **Controller GUI:** there is one, inside the game: press F1, then Controls, to rebind every button and key. It was easy to
  miss, so the launcher's CONTROLS screen now says so. Its keyboard list was also out of date, and is right now.
- **Lag until cached:** the README now says so.
- **Time and date:** this was a bug in the port, see #32. It is fixed in 1.0.2.

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/27#issuecomment-6669352623>

---
*Captured 2026-12-15 from https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/27 (GitHub API). Bodies and comments verbatim; images/links point at their original GitHub/Discord URLs.*
