# #30: Mii volume randomly goes loud and quiet, also sometimes changes ears too

- **State:** closed
- **Author:** @Qwertypdeb
- **Created:** 2026-11-04 · **Last update:** 2026-11-05 · **Closed:** 2026-11-05
- **Labels:** none
- **URL:** https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/30
- **Comments:** 1

## Original report

Mii volume randomly goes loud and quiet, also sometimes changes ears too.

For context: I hear headphones. I was in the restaurant and it constantly moved between the left and right ear.

FOR SOME REASON PEOPLE FLICKERING TORCHES/FLASHLIGHTS IS REALLY FREAKING LOUD

## Comments

### @josiahg2502-glitch — 2026-11-05

I found two real bugs behind this. Both are fixed in 1.0.2:

- Sounds the game had turned all the way down (too far away, or a muted layer) were played at full volume in both ears
  instead of not at all. About a fifth of the sound updates in my test run went that way.
- Some of the game's volume and left/right updates were lost, so a sound could keep the volume and the ear of the sound
  played before it.

Together those let a sound jump between its real level and full volume, and between ears. I could not trigger the torches
in a test run, so please tell me if they are still too loud in 1.0.2. The game does pan some sounds by position itself, so
a little movement is normal. If a voice still jumps between ears, tell me where it happened (the restaurant?).

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/30#issuecomment-6669350616>

---
*Captured 2026-12-15 from https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/30 (GitHub API). Bodies and comments verbatim; images/links point at their original GitHub/Discord URLs.*
