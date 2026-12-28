# Performance Analysis and Bottleneck Identification

## Overview

Measured Vulkan performance on busy islands, updated from the newest clean capture and the
instrumented logs. Full per-window tables live in `docs/RENDERER_PERFORMANCE_LOG.md`.

## Newest clean capture (2026-12-18)

Source: `build/logs/game_20261218_210647.log` (see log entry (14)).

- 240 s visible run, standard 1280x720 windowed, vsync off, resolution scale 1.00, docked,
  RTX 3070, pristine save copy, `SSBU_RENDERER=vk` only, active right-stick camera panning.
- Exit 0 after 243 s; 6,876 frames presented; 5,807 battle frames; 0 Vulkan call failures; clean
  shutdown.
- Menus: 59.8-60.0 fps at 10 draws/frame.
- Steady busy island from frame 3000 (12 windows): **26.1-29.4 fps at 5,257-6,088 draws/frame**;
  worst average 26.1 fps @ 5,932 draws; worst steady p99 57.91 ms; 1% lows 17.3-22.3 fps.
- This is a busier draw range than the previous 2026-12-16 ultrawide capture
  (`game_20261216_013503.log`: 37.1-59.1 fps at 936-5,163 draws/frame, borderless 3440x1440 with
  targets widened 1.344x) and uses different settings/route. They are not frame-matched, so the
  raw fps difference is not a clean regression or improvement claim.

## Bottleneck: CPU draw preparation, not GPU

- Earlier GPU-time data put GPU work at roughly 5-9 ms/frame in busy scenes, with batch replay
  and draw preparation accounting for most of the 34-38 ms busy frames.
- Instrumented `SSBU_VK_DRAWPROF=1` totals in recent builds are ~3.5-4.3 us/draw depending on
  scene (instrumentation adds ~1.7-2.0 us/draw). The clean 2026-12-16 capture's per-frame
  accounting put median preparation at ~2.0 us/draw at >=3,000 draws/frame.
- OpenGL's submit path remains faster (~1.5-2.2 us/draw instrumented range) and is the reference;
  busy Vulkan is still behind OpenGL.

## Main shipped cuts (all default on unless noted)

- Deferred texture/pool mutation: `SSBU_VK_DEFER_MUT=1` (`=0` rollback).
- Submission splitting at pass boundaries: NVIDIA default has no draw-count threshold; `SSBU_VK_SPLIT=250` restores the earlier threshold.
- Buffers: `SSBU_VK_CBASM2`, `SSBU_VK_CBASMBOUND`, `SSBU_VK_CBWW`,
  `SSBU_VK_CBKEPTIDX`, `SSBU_VK_CBKEPTRANGE`, `SSBU_VK_CBNEG`, and new `SSBU_VK_CBNEGRING`
  (cached kept-fallthrough ring offsets, `=0` rollback).
- Textures/samplers: `SSBU_VK_RESMEMO`, `SSBU_VK_RESMEMO_XB`, `SSBU_VK_GPU_ASTC`,
  `SSBU_VK_BXSKIP`, `SSBU_VK_BXWW`.
- Descriptors: `SSBU_VK_SETRECYCLE`, `SSBU_VK_BSET0`, `SSBU_VK_BSET0FAST`.
- Vertex input, push constants, bindless: `SSBU_VK_VIDCACHE`, `SSBU_VK_VIDSPLIT`,
  `SSBU_VK_PUSHSKIP`, `SSBU_VK_BLID`, `SSBU_VK_FASTDRAW`.
- Validation/render modes: `SSBU_VK_WWLE`, `SSBU_VK_LAYERED`.

## Remaining targets

1. `ring_put` cost beyond the cached-offset repeat path (probe/copy/revalidation on uncached
   ranges).
2. Texture resolution / `vt_get` miss and resolve work.
3. Descriptor-set layout split and push descriptors (larger structural change; needs parity
   validation).
4. `TOMO_VK_INVAL_DEFER=1` remains a measured reserve win but is **not shipped** (default 0)
   pending ordering evidence for lifted guest direct reads plus menus/Edit Mii.

## Cross-reference

- `docs/RENDERER_PERFORMANCE_LOG.md` - all per-window numbers, source logs, caveats.
- `docs/VULKAN_PERFORMANCE_VALIDATION.md` - build and pristine-save A/B procedure.
- `RECOMMENDATIONS.md` - verified remaining work and flag rollbacks.
