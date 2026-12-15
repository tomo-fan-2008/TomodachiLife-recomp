# #7: Perfomance issues on 30+ residents save

- **State:** closed
- **Author:** @nitram779
- **Created:** 2026-10-29 · **Last update:** 2026-11-06 · **Closed:** 2026-11-05
- **Labels:** none
- **URL:** https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/7
- **Comments:** 7

## Original report

Outside, I'm mostly getting 6-18 fps, and the loading screens for houses are very long.

GPU: NVIDIA GeForce RTX 5080 Laptop GPU
CPU: Intel Core Ultra 9 275HX
RAM: 32 GB

<img width="2344" height="1380" alt="Image" src="https://github.com/user-attachments/assets/accb62ed-e0ea-4d0f-91e1-75817e3b0424" />

## Comments

### @josiahg2502-glitch — 2026-10-29

Thanks for the report and the screenshot! My test islands are much smaller than yours, so a save like yours would help a lot to find what slows down with 30+ residents.

If you're OK sharing it, could you attach:
1. Your save: in the launcher go to **SAVE DATA > BACK UP NOW**, then zip the newest folder in `build\saves` (or zip `build\userdata\save`).
2. The newest `play_*.log` from `build\work` (it lists frames that took too long and what the game was waiting on).

Also useful: does it stay slow after a few minutes outside, or only right after loading?

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/7#issuecomment-6510979842>

### @josiahg2502-glitch — 2026-11-02

Thanks for the save, I have it now. 1.0.0 does not fix big-island performance yet: that is what I am working on next, with your island.

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/7#issuecomment-6566767299>

### @josiahg2502-glitch — 2026-11-05

1.0.1 is much lighter with many residents: at 70 residents on an RTX 3060 at 1080p, the title screen went from 34-36 ms to 26-28 ms a frame and the island from 22-30 ms to 17-21 ms. The busiest views can still dip below 60 fps.

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/7#issuecomment-6651289921>

### @nitram779 — 2026-11-05

@josiahg2502-glitch I can confirm that it runs better, but I'm still getting below 60 fps at problematic camera spots. (Auto 30 fps lock doesn't seem to work.) 
<img width="2559" height="1477" alt="Image" src="https://github.com/user-attachments/assets/08728274-7292-4cca-8fcd-c03b48f67856" />

Also, despite having compiled all 8,000+ shaders, I still getting stutters, and the launcher says that only quarter of the shaders are ready.

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/7#issuecomment-6656987495>

### @nitram779 — 2026-11-05

My logs:
[logs.zip](https://github.com/user-attachments/files/34423763/logs.zip)

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/7#issuecomment-6657111569>

### @josiahg2502-glitch — 2026-11-05

Thanks for testing. Two things you noticed were launcher bugs, fixed in 1.0.2:

- **The 30 fps lock:** the launcher's "60 fps (drops to 30 when needed)" was wrong: that setting stays at 60. FRAME RATE now has
  three choices, and the middle one, "60 fps, 30 when the PC falls behind", does what the old label said. The F1 menu has it too.
- **"Only a quarter of the shaders":** the launcher counted something else (the combinations drawn so far), not the 8,000+
  shaders the install compiled. All of those were ready. It now just says "Shaders ready".

Thanks for the logs too, here is what they show:

- **Frame rate:** most of the time a frame takes 16.7 ms (60 fps). The dips to 45-50 fps are the busiest views, up to about 7,300
  draw calls a frame on your island, about 2.5 times what I usually test with. There the limit is the CPU side (the thread that
  replays the game's draw calls and the graphics driver's own thread, about 15 ms each), so your GPU is not what holds it back. It
  is the next thing to optimize, but not a quick fix.
- **Stutters:** in your last session 7 frames took 0.4-0.75 s, all in the first 70 s, then none. None were first-time shaders (the
  log counts 0 slow first draws). The game was waiting inside the graphics driver, mostly while new render targets were made and
  while results were read back from the GPU. The session before that had two longer freezes (3.7 s and 9.6 s) while the game was
  loading its shader programs, during the first play after the install.

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/7#issuecomment-6669355660>

### @josiahg2502-glitch — 2026-11-06

The busiest views are slower because of the CPU, not the GPU: on my PC the 70-resident island runs about 45-50 fps there with the GPU at 40 %.
1.0.3 takes about 0.7 ms off a frame and makes the freezes when many render targets are created shorter. It doesn't reach 60 fps in those views yet.

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/7#issuecomment-6684424416>

---
*Captured 2026-12-15 from https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/7 (GitHub API). Bodies and comments verbatim; images/links point at their original GitHub/Discord URLs.*
