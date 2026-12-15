# #50: Bug: Unable to interact with buildings in the overworld

- **State:** open
- **Author:** @hockstatter
- **Created:** 2026-11-06 · **Last update:** 2026-11-20 · **Closed:** -
- **Labels:** none
- **URL:** https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/50
- **Comments:** 4

## Original report

I'm unable to interact with any buildings once I reach the overworld.

I'm able to get through the initial character creator without any issues. However, once I enter the overworld, clicking on buildings such as my Mii's house or the store does nothing.

The hand/finger cursor appears and gives the impression that the click is registering, but no interaction occurs. I'm unable to enter buildings or progress beyond the overworld.

**Steps to reproduce**
1. Launch the game.
2. Complete the initial character creator.
3. Enter the overworld.
4. Click on a Mii's house or the store.

**Expected behavior**

Clicking a building should open it and allow me to interact with it.

**Actual behavior**

The cursor responds visually to the click, but nothing happens. Buildings remain inaccessible.

**Environment**
- OS: Linux (CachyOS)
- Build: Native Linux recompilation
- GPU: NVIDIA RTX 4070 Super
- Rendering: Vulkan

I'm happy to provide logs or additional information if needed.

## Comments

### @hockstatter — 2026-11-06

## Update: Overworld interactions only work at maximum zoom

I did some additional testing and found that the issue is also present when loading an older save file, so it doesn't appear to be related to my save data or initial character creation.

I noticed something interesting while experimenting with the camera zoom:

- At normal zoom levels, I cannot interact with anything in the overworld. This includes both buildings and individual Miis.
- The hand cursor appears to register clicks, but nothing happens.
- When I zoom in all the way, the hand cursor changes into a circular cursor, and I can successfully click on both Miis and buildings.

This makes me wonder if there's an issue with mouse-coordinate handling or interaction hit detection when the overworld is zoomed out.

**Environment:**
- OS: CachyOS (Arch Linux)
- GPU: NVIDIA RTX 4070 Super
- Native Linux build
- Vulkan rendering

Hopefully this additional information helps narrow down the issue. It seems like interactions are working, but only at maximum camera zoom.

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/50#issuecomment-6695074799>

### @KawaiiTemDev — 2026-11-07

+1 on this issue but it only seems to happen sometimes?

Other times I can interact just fine from far away.

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/50#issuecomment-6700819906>

### @neyred05 — 2026-11-09

+1 on this issue but this time it doesnt even help zooming in. It just works the majority of times when I zoom, but sometimes it just doesn't.

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/50#issuecomment-6748548435>

### @maricelileo12 — 2026-11-20

Hello! I had the same issue, I fixed by changing the renderer. I don't know if that makes any sense, but it worked for me, and it was the only thing I did. I swiched from VULKAN to OPENGL. [English is not my first language so sorry if something cannot be understood]

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/50#issuecomment-7049442111>

---
*Captured 2026-12-15 from https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/50 (GitHub API). Bodies and comments verbatim; images/links point at their original GitHub/Discord URLs.*
