# Architecture Comparison: mkw-recomp vs Tomodachi Life

## Overview

Compares the mkw-recomp reference (NX2 / Switch 2) patterns with the Tomodachi Life recompilation
(NX1 / Switch 1) and records which patterns are already present in the current tree. Status verified
against `runtime/nvn_vk_draw.c` and `runtime/nvn_gl.c` at `98af418` plus the `SSBU_VK_CBNEGRING`
change.

## NX2 (mkw-recomp) reference patterns

- **Platform:** Switch 2, NVIDIA Ampere-class GPU, NVN2, LPDDR5.
- **Optimization themes:**
  1. Remove Vulkan queue drains: defer work with `gl_post()` instead of synchronous `gl_barrier()`.
  2. Cut render-thread draw preparation (memo, caches, bounded scans, recycling).
  3. Move texture work to first use with cross-batch memoization and GPU ASTC decode.
  4. Confirm GPU headroom with timestamps before spending effort on GPU-side changes.
  5. Protect the baseline renderer (keep changes Vulkan-only, A/B on identical saves).

## NX1 (Tomodachi Life) current tree

- **Platform:** Switch 1, NVIDIA Maxwell-class GPU, Vulkan 1.1 path via the lifted NVN front end,
  LPDDR4. OpenGL is the default renderer on NVIDIA and the performance baseline.
- **Largest bottleneck:** CPU per-draw preparation in the Vulkan path. Busy frames are CPU-bound,
  not GPU-saturated; OpenGL is faster at matched draw counts.
- **Phase 1 deferred mutation:** shipped (`SSBU_VK_DEFER_MUT` default on, `=0` rollback).
  `TOMO_VK_INVAL_DEFER=1` removes most invalidate stalls in an instrumented A/B but stays default 0
  pending ordering evidence; its `snap_fill` guard is implemented.
- **Phase 2 draw preparation:** mostly shipped as default-on flags (see table below).
- **Phase 3 texture work at use:** GPU ASTC decode shipped (`SSBU_VK_GPU_ASTC`, default on; `=0`
  software decoder); cross-batch sampler memo shipped (`SSBU_VK_RESMEMO_XB`, default on).
- **Phase 4 GPU headroom:** timestamps available via `SSBU_VK_GPUTIME` / `SSBU_VK_PASSTIME`;
  earlier captures showed GPU work at only a few ms/frame while preparation dominated, so work has
  stayed CPU-side.
- **Phase 5 baseline protection:** all Vulkan changes stay behind `g_rb == &rb_vk`; OpenGL
  performance changes reported in the README are separate OpenGL units.

## Pattern-to-status table

| Area | mkw-recomp pattern | Tomodachi Life status (2026-12-18) |
|---|---|---|
| Queue drains | `gl_post()` jobs instead of `gl_barrier()` | Shipped: `SSBU_VK_DEFER_MUT=1` default (`=0` rollback) |
| Invalidate batching | deferred invalidate | Implemented behind `TOMO_VK_INVAL_DEFER` but **default 0** not shipped |
| Sampler/texture memo | generation-aware cross-batch memo | Shipped: `SSBU_VK_RESMEMO`, `SSBU_VK_RESMEMO_XB` default on |
| Kept fallthroughs | negative cache | Shipped: `SSBU_VK_CBNEG` default on; **new** `SSBU_VK_CBNEGRING` caches the ring offset too |
| Kept-buffer collect | bounded walk + sorted kept window | Shipped: `SSBU_VK_CBASM2`, `SSBU_VK_CBASMBOUND`, `SSBU_VK_CBKEPTIDX`, `SSBU_VK_CBKEPTRANGE` default on |
| Descriptor sets | per-slot recycling; bindless/set-0 cuts | Recycling shipped: `SSBU_VK_SETRECYCLE`, `SSBU_VK_BSET0`, `SSBU_VK_BSET0FAST` default on; layout split / push descriptors still open |
| Vertex input | cached descriptions + repeat skip | Shipped: `SSBU_VK_VIDCACHE`, `SSBU_VK_VIDSPLIT` default on |
| Push constants | repeat skip | Shipped: `SSBU_VK_PUSHSKIP` default on |
| Write watch | bounded validation | Shipped: `SSBU_VK_WWLE` default on |
| Bindless scan | prefilter | Shipped: `SSBU_VK_BLID` default on |
| ASTC decode | GPU compute decode instead of CPU | Shipped: `SSBU_VK_GPU_ASTC` default on (`=0` rollback) |
| Submission | split command submits | Shipped: splitting default, `SSBU_VK_SPLIT=0` rollback |

## What remains to translate

1. **Stream-ring streaming cost** (`ring_put` copy/probe/revalidation on non-cached ranges) beyond
   the new `CBNEGRING` cached-offset repeat path.
2. **Texture resolution cost** (`vt_get` misses and resolve work) and descriptor-set preparation
   cuts that need a universal-layout split.
3. **Push descriptors** - blocked by the 66-binding universal layout; requires per-stage set split.
4. **Invalidate deferral default** - blocked on lifted guest direct-read and menus/Edit Mii
   ordering evidence, plus the already-implemented `snap_fill` pending-check.

Do not re-add the shipped items as new work without checking the source first.
