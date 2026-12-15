# #10: Shader Precompilation Status Unknown.

- **State:** closed
- **Author:** @Scaw14001
- **Created:** 2026-10-30 · **Last update:** 2026-11-02 · **Closed:** 2026-11-02
- **Labels:** none
- **URL:** https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/10
- **Comments:** 1

## Original report

When first booting the game on windows it is unclear whether shaders are being recompiled or not as the game just sits on a black screen. Only when you hover your mouse over the window in the dock is there a counter, and it appears for less than a second. There should be a counter either on the game window, or in a seperate cmd, so it doesn't become confusing for the player.

## Comments

### @josiahg2502-glitch — 2026-11-02

Done in 1.0.0: the installer compiles all shaders at the end of the install and shows the progress in its window ("shaders: N of M ready"). If the game ever has to prepare them again (after a graphics driver update, or when you change widescreen or resolution scale), the loading screen shows "preparing shaders (once)" with the count, the time spent and the time left.

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/10#issuecomment-6566762087>

---
*Captured 2026-12-15 from https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/10 (GitHub API). Bodies and comments verbatim; images/links point at their original GitHub/Discord URLs.*
