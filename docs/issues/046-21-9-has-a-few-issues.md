# #46: 21:9 has a few issues

- **State:** open
- **Author:** @KawaiiTemDev
- **Created:** 2026-11-06 · **Last update:** 2026-11-09 · **Closed:** -
- **Labels:** urgent, 21:9
- **URL:** https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/46
- **Comments:** 1

## Investigation & Fix Plan (URGENT - Issue #1 / #46)

- **Issue Summary:** 21:9 ultrawide display has several visual bugs:
  1. Shadows in the water / water shadows flicker/offset when resizing or running in 21:9.
  2. Mii room/resident locator icons, and UI notifications/bubbles (like "NEW") are offset incorrectly or hidden in menus because UI elements remain centered or positioned for 16:9 while targets expand.
  3. Camera studio backdrop gets cut off at sides.
  4. Resizing from ultrawide to 16:9 causes shadow flickering until returning to 21:9.
- **Root Cause Analysis:**
  - Screen-class targets and vertex squeezing are scaled via `mx_wide` / `mx_fcs` / `wide_k()`, but UI projection/orthographic projection or menu scissor rects do not correctly transform or clamp the UI coordinate space across live aspect ratio switches, or render menus into unscaled 16:9 viewports while depth/stencil buffers or color targets get reused/desynchronized.
- **Action Plan:**
  - Investigate `runtime/nvn_gl.c`, `runtime/nvn_vk_draw.c`, and menu/UI layout scaling for 21:9.
  - Document the findings and apply robust fixes for viewport clipping, UI element positioning/scaling in ultrawide modes, and shadow buffer preservation on live resizes.

<img width="3440" height="1440" alt="Image" src="https://github.com/user-attachments/assets/2dc8a765-8467-48b5-8736-aa05bfab54a6" />

Shadows in the water are messed up?
The icons for whree miis are are offset incorrectly
The bubble for NEW is also offset incorrectly

## Comments

### @gubbywumpus — 2026-11-09

seconded

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/46#issuecomment-6734404118>

---
*Captured 2026-12-15 from https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/46 (GitHub API). Bodies and comments verbatim; images/links point at their original GitHub/Discord URLs.*
