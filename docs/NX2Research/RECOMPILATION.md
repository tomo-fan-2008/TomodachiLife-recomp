# Recompilation Details and Optimization Strategies

## Overview

Notes on how mkw-recomp's static recompilation / optimization patterns map to Tomodachi Life, and
the verified flag state in the current tree (audited 2026-12-18).

## Recompilation approach

Both projects statically recompile AArch64 console code into C and run it on the host:

- Fixed guest addresses (Tomodachi Life loads its image at a fixed base).
- Host-side dispatch into lifted functions; NVN calls land in `runtime/nvn_gl.c` /
  `runtime/nvn_vk_draw.c` and shared runtime code.
- Renderer changes must preserve the OpenGL baseline: Vulkan-only paths are gated on
  `g_rb == &rb_vk`.

## mkw-recomp optimization themes

1. **Remove Vulkan queue drains:** replace synchronous `gl_barrier()` with ordered `gl_post()`
   jobs for texture/pool mutation.
2. **Cut draw preparation:** cross-batch memoization, vertex-input/descriptor caches, bounded scans,
   repeat skips, descriptor recycling.
3. **Texture work at use:** GPU compute ASTC decode, generation-aware memos.
4. **Confirm GPU headroom** with timestamps before optimizing the wrong side.
5. **Protect the baseline renderer** and validate with A/B runs on pristine saves.

## Tomodachi Life current state

### Completed optimizations (verified in source)

- **Phase 1 deferred mutations:** DONE. `SSBU_VK_DEFER_MUT=1` default on; `=0` restores the old
  barrier path.
- **Invalidate deferral:** `TOMO_VK_INVAL_DEFER=1` implemented (default **0**, not shipped). The
  `snap_fill` pending-check is in place; ordering evidence for lifted guest direct reads and
  menus/Edit Mii is still required before flipping the default.
- **Default-on draw-preparation flags:**
  - `SSBU_VK_FASTDRAW` (repeat bind skips)
  - `SSBU_VK_RESMEMO`, `SSBU_VK_RESMEMO_XB` (sampler / cross-batch memo)
  - `SSBU_VK_SETRECYCLE`, `SSBU_VK_BSET0`, `SSBU_VK_BSET0FAST` (descriptors)
  - `SSBU_VK_VIDCACHE`, `SSBU_VK_VIDSPLIT` (vertex input)
  - `SSBU_VK_CBASM`, `SSBU_VK_CBASM2`, `SSBU_VK_CBASMBOUND` (cb_assemble)
  - `SSBU_VK_CBKEPTIDX`, `SSBU_VK_CBKEPTRANGE`, `SSBU_VK_CBNEG` (kept buffers)
  - `SSBU_VK_CBNEGRING` (new: cached kept-fallthrough ring offsets; `=0` rollback; `=2` A/B;
    `=3` / `=check` self-check)
  - `SSBU_VK_RINGOFF` (`=0` rollback; `=2` A/B; `=3` / `=check` self-check)
  - `SSBU_VK_PUSHSKIP` (push-constant repeat skip)
  - `SSBU_VK_WWLE` (bounded write-watch validation)
  - `SSBU_VK_BLID` (bindless id-bounds prefilter)
  - `SSBU_VK_BXSKIP`, `SSBU_VK_BXWW` (bx_scan / write-watch memo)
  - `SSBU_VK_GPU_ASTC` (GPU ASTC decode; `=0` rollback to software decoder)
  - `SSBU_VK_LAYERED` (2D-array layered attachments)
  - Submission splitting at pass boundaries: NVIDIA default has no draw-count splits; `SSBU_VK_SPLIT=250` enables the earlier threshold
- **Correctness fixes tracked in the log:** Vulkan sampler parity (wrap 0 -> `CLAMP_TO_BORDER`,
  compare mode stripped for colour/compressed textures), SSBO barrier fixes, 3D slice attachment
  layer bindings (`SSBU_VK_LAYERED`).
- Note: flags with `=2` support disable the optimization in odd 300-frame windows for in-run A/B;
  the default value is `1` (on), not `2`.

### Performance impact (measured)

- Clean 2026-12-18 capture (`game_20261218_210647.log`): 26.1-29.4 fps at 5,257-6,088 draws/frame
  across steady windows from frame 3000, worst steady p99 57.91 ms, 1% lows 17.3-22.3 fps, under
  standard 1280x720 windowed / vsync off / scale 1.00 settings with active camera panning.
- Previous clean 2026-12-16 capture (`game_20261216_013503.log`, borderless 3440x1440 fitted live):
  37.1-59.1 fps at 936-5,163 draws/frame, per-frame preparation median ~2.00 us/draw at >=3,000
  draws, worst steady p99 74.28 ms. Routes/settings differ; not frame-matched.
- All runs exit 0 with 0 Vulkan call failures and clean shutdown.

## Recommendations for further work

1. **Stream-ring `ring_put`** cost on non-cached ranges (the new `CBNEGRING` already removes the
   cached-repeat probe/revalidation).
2. **Texture resolution / `vt_get` misses and resolve cost.**
3. **Push descriptors / descriptor layout split** (blocked by the 66-binding universal layout;
   high risk, needs OpenGL parity validation).
4. **`TOMO_VK_INVAL_DEFER` default flip** only after the remaining ordering evidence and visual
   validation on menus/Edit Mii; leave default 0 until then.
5. **Frame-end report block / look-ahead scan** were small remaining items in the plan; verify
   with instrumentation before changing.

## Cross-reference

- `docs/VULKAN_PERFORMANCE_PLAN.md` - phased plan and historical records.
- `docs/RENDERER_PERFORMANCE_LOG.md` - all raw per-window measurements.
- `docs/VULKAN_PERFORMANCE_VALIDATION.md` - build/capture/A-B procedure.
