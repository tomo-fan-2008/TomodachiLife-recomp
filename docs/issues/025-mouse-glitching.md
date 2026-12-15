# #25: Mouse Glitching

- **State:** closed
- **Author:** @helpthecrab
- **Created:** 2026-11-03 · **Last update:** 2026-11-05 · **Closed:** 2026-11-05
- **Labels:** none
- **URL:** https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/25
- **Comments:** 1

## Original report

Not sure if mouse support is intended or not but whenever I try to use mouse to move the camera around or use the face paint feature it just slowly stutters in a line until its off screen. Was wondering if that's not supposed to happen or if it just doesn't support mouse.

## Comments

### @josiahg2502-glitch — 2026-11-05

Mouse support is intended (PC Settings, Mouse controls). 1.0.1 fixes the most likely cause of what you saw: while the mouse moved, the left stick got a tiny push every frame with its sign flipping, and where the game read the pad out of step with that it only saw one sign, so what the stick moves crept off the screen in a line. If it still happens, please send `build\work\play_*.log` and say which screen it was.

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/25#issuecomment-6651289001>

---
*Captured 2026-12-15 from https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/25 (GitHub API). Bodies and comments verbatim; images/links point at their original GitHub/Discord URLs.*
