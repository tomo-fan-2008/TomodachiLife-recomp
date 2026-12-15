# #18: 1fps performance on a previous savegame

- **State:** closed
- **Author:** @gcondezav
- **Created:** 2026-10-31 · **Last update:** 2026-11-05 · **Closed:** 2026-11-05
- **Labels:** none
- **URL:** https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/18
- **Comments:** 2

## Original report

Hi!,

on the first run for start a "new game" the game works OK, but when i tried to load my savegame with a big city and a lot of pj, the game becomes unplayable, i tried several times deleting shaders, recompiling, just waiting a couple of hours, but the performance doesn't improve.

PC Specs
Ryzen R5 3600
16 GB RAM
SSD Nvme
RX 6600 8GB

## Comments

### @josiahg2502-glitch — 2026-11-02

Big islands are slow on some PCs; this is the same as #7 and is the main thing I am working on after 1.0.0. If you can, please attach your save (launcher > SAVE DATA > BACK UP NOW, then zip the newest folder in `build\saves`) and the newest `build\work\play_*.log` from a slow session.

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/18#issuecomment-6566765007>

### @josiahg2502-glitch — 2026-11-05

1.0.1 runs on Vulkan on AMD and Intel cards: AMD's OpenGL driver is what crashed or crawled. The game picks by itself (PC Settings, Renderer). I have no AMD card here, so it was tested on an NVIDIA card with AMD's missing features simulated: please tell me how it runs for you, with `build\work\play_*.log` if something goes wrong. Your first start after the update prepares the shaders for Vulkan once. If it still happens, please reopen this issue.

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/18#issuecomment-6651288464>

---
*Captured 2026-12-15 from https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/18 (GitHub API). Bodies and comments verbatim; images/links point at their original GitHub/Discord URLs.*
