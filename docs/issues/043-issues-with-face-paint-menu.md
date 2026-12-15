# #43: issues with face paint menu

- **State:** open
- **Author:** @myumichi
- **Created:** 2026-11-06 · **Last update:** 2026-11-07 · **Closed:** -
- **Labels:** none
- **URL:** https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/43
- **Comments:** 3

## Original report

the face paint menu in the mii creator takes a very long time to load, about 1:05 each time. the menu also seems to be hard capped at ~40fps compared to 60fps in the rest of the menus.

<img width="1703" height="982" alt="Image" src="https://github.com/user-attachments/assets/672b4d31-37bb-4bc3-8c02-70d52c88e010" />

## Comments

### @KirbyFighter — 2026-11-06

I'm having the same issue with the face paint menu on version 1.0.2.

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/43#issuecomment-6677886849>

### @josiahg2502-glitch — 2026-11-06

Thanks, this was a real port bug and you timed it well. When the canvas opens, the game tries an upscaler that the port doesn't run correctly, and it tried
again up to 1,000 times before going on without it. That was the wait: 20 seconds on my PC, a minute on yours. In 1.0.3 it opens at once, and what gets saved
is the same as before. The 40 fps is a separate question: the canvas holds 60 fps here. Which graphics card do you have, and does it stay at 40 fps in 1.0.3?

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/43#issuecomment-6684422424>

### @myumichi — 2026-11-07

my graphics card is an rtx 2060. load times are fine on 1.0.3 but the canvas fps is still the same. it is a bit nitpicky so i can close if its a hardware issue and not a software one

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/43#issuecomment-6702652241>

---
*Captured 2026-12-15 from https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/43 (GitHub API). Bodies and comments verbatim; images/links point at their original GitHub/Discord URLs.*
