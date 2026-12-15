# #64: Vulkan: a render target that is a slice of a 3D texture always renders into slice 0 (wishing fountain / unlock card background)

- **State:** open
- **Author:** @Heitorlopes-dev
- **Created:** 2026-11-12 · **Last update:** 2026-11-12 · **Closed:** -
- **Labels:** none
- **URL:** https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/64
- **Comments:** 1

## Original report

**Renderer:** Vulkan (any GPU; found on Intel UHD Ice Lake, the OpenGL path is correct). Version 1.0.3.

**What happens**
Behind the wishing-fountain menu ("What wish do you want to grant?", the gift lists) and the "You can now give this item" card, the background is hard-edged olive / purple blotches instead of the soft, full-colour blur with a yellow veil that the console shows.

**Cause**
The screen uses the layout `Menu_PointChangeBG` (capture pane with `MultiFilterFile "PointChangeBG"`), whose colour correction renders a 3D colour table, one slice per pass. In `runtime/nvn_vk_draw.c`, `target_view` builds the view with `eview_of`, which zeroes the layer of 3D textures, so every slice is drawn into slice 0 and the table is wrong. `nvn_gl.c` (`layered_rt`) already uses the slice the game asked for.

**Fix (3 lines, tested)**
```diff
 static VkImageView target_view(const TargetRef *r, VTex *vt) {
     EView e;
     eview_of(r->tex, vt, &r->view, &e);
+    /* a slice of a 3D texture as a render target (colour-correction tables: 8 slices per pass): eview_of zeroes the layer
+     * of 3D textures, so the slice the game asked for is taken from the view here, as nvn_gl.c layered_rt does */
+    if (vt->is3d && (r->view.set & 0x82) == 0x82 && r->view.lay0 > 0 && r->view.lay0 < lvl_(vt->d, e.lvl0)) e.lay0 = r->view.lay0;
     memset(e.swz, 0, 4); e.nlvl = 1; e.nlay = 1; e.format = r->tex->b.format; e.target = 1; e.dsmode = 0;
```

**Verified**
With the fix the wish menu and the unlock card match the console reference. Regression: island (day and night), Mii room, Mii face, Residents portraits, face editor, food mart, level-up gifts, 7 runs, 0 device losses; mean RGB difference of the other scenes against the build without the fix at most 2.1 / 255 with the game clock pinned.

(before / after / console screenshot will be added in a comment)

## Comments

### @Heitorlopes-dev — 2026-11-12

<img width="1940" height="768" alt="wish_fix_before_after" src="https://github.com/user-attachments/assets/8fbf03ab-7e33-4755-98f3-a801dbd6b7d2" />

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/64#issuecomment-6833722408>

---
*Captured 2026-12-15 from https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/64 (GitHub API). Bodies and comments verbatim; images/links point at their original GitHub/Discord URLs.*
