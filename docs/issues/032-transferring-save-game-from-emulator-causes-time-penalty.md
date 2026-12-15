# #32: transferring save game from emulator causes time penalty

- **State:** closed
- **Author:** @Qwertypdeb
- **Created:** 2026-11-05 · **Last update:** 2026-11-05 · **Closed:** 2026-11-05
- **Labels:** none
- **URL:** https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/32
- **Comments:** 1

## Original report

this might be a non issue and could just be a difference in iOS time works between Eden and here. idk it saves from a real switch are also affected. just letting ya know just in case.

if people are affected, they can fix their save via a save editor or by waiting a full 24 hours.

## Comments

### @josiahg2502-glitch — 2026-11-05

You were right to report this: it is a real bug in the port, and it hits every save from a Switch or an emulator, whatever the
clocks say. The game compares a clock record in the save with the current clock at every start. The port could not compare one
written by another device and answered "unknown", so the game showed its time warning and charged its penalty.

Fixed in 1.0.2: such a save now starts with no warning and no penalty. A save that has already taken the penalty keeps it until
it runs out (about a day, as you found).

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/32#issuecomment-6669353305>

---
*Captured 2026-12-15 from https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/32 (GitHub API). Bodies and comments verbatim; images/links point at their original GitHub/Discord URLs.*
