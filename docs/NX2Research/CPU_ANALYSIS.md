# CPU Analysis and Optimization Opportunities

## Overview

Per-draw CPU preparation is the main Vulkan bottleneck on busy islands. This note records the
measured buckets and the **current status** of each mkw-recomp-inspired optimization after the
2026-12-18 source audit.

## Per-draw preparation profile

Recent instrumented (`SSBU_VK_DRAWPROF=1`) runs report roughly **3.5-4.3 us/draw** total
preparation depending on scene (DRAWPROF itself adds ~1.7-2.0 us/draw). Bucket attribution from the
2026-12-15/16 logs:

| Bucket | Cost (us/draw) | Current status |
|---|---|---|
| Stages (shader variant resolution) | ~0.07 | Memoized; already small |
| Textures (resolve + sampler) | ~1.10-1.51 | `RESMEMO`/`RESMEMO_XB` default on; `vt_get` misses and resolves remain a target |
| Buffers (`buf_ref`, ring, kept walks) | ~2.07-2.42 | `CBNEG` + new `CBNEGRING`, `CBASM2`, `CBASMBOUND`, `CBKEPTIDX`, `CBKEPTRANGE` default on; non-cached `ring_put` work remains |
| Pass+pipeline | ~0.49-0.59 | Mostly driver work; pass-begin attribution found no safe cut |
| Vertex input | ~0.19-0.23 | `VIDCACHE` + `VIDSPLIT` default on |
| Descriptors | ~0.70-0.83 | `SETRECYCLE`, `BSET0`, `BSET0FAST` default on; layout split / push descriptors open |
| Push constants | ~0.03 | `PUSHSKIP` default on |

Per-frame accounting in the clean 2026-12-16 capture (`game_20261216_013503.log`) put median
per-draw preparation at about 2.00 us/draw at >=3,000 draws/frame (instrumented buckets include
timer overhead), with batch replay and GPU wait still leaving busy frames CPU-bound.

## What each proposed optimization became

### 1. Texture resolution memoization

- **Shipped:** `SSBU_VK_RESMEMO` (default on) and the cross-batch stamp-validated variant
  `SSBU_VK_RESMEMO_XB` (default on, `=0` rollback). The latter converted 0.36 generation-killed
  misses/draw into hits: textures -13%, total preparation -4% per draw in a same-run
  alternating-window A/B.
- **Still open:** misses where the sampler/view genuinely changed (`vt_get` creation/reupload),
  resolve work, and the real cost of texture creation at use.

### 2. Vertex input caching

- **Shipped:** `SSBU_VK_VIDCACHE` (description cache keyed on exact inputs) and
  `SSBU_VK_VIDSPLIT` (repeat description skip when only vertex-buffer offsets changed), both
  default on (`=0` rollback). Combined win was ~0.04 us/draw in same-run A/Bs. Descriptions are not
  rebuilt from scratch on every draw any more.

### 3. Buffer keep validation / `cb_assemble`

- **Shipped:** bounded `cb_assemble` scan with merged collect (`SSBU_VK_CBASM2`,
  `SSBU_VK_CBASMBOUND`), sorted kept-buffer index (`SSBU_VK_CBKEPTIDX`), bounded kept-range search
  (`SSBU_VK_CBKEPTRANGE`), and kept-fallthrough negative cache (`SSBU_VK_CBNEG`). Together these
  removed most stale kept-scan iterations and redundant kept walks.
- **New this unit:** `SSBU_VK_CBNEGRING` (default on, `=0` rollback, `=2` A/B) stores the
  stream-ring offset on cached fallthrough entries and reuses it while `R.gen` and `R.ring_wraps`
  are unchanged, skipping `ring_put` hash/probe/revalidation on repeats.
- **Reported instrumented evidence:** cached offsets hit ~2.5-3.7 times/draw; `buf_ref` whole fell
  from 1.56 to 1.25 us/draw in separate runs and total preparation from 4.055 to 3.790 us/draw
  (routes differed, so directional only). An alternating in-run A/B measured on vs off 4.27 vs
  4.43 us/draw total and 1.80 vs 1.96 us/draw `buf_ref` while its route drifted. Details in
  `docs/RENDERER_PERFORMANCE_LOG.md` entry (14).
- **Still open:** real data-copy and probe cost for ranges that are not cached repeats.

### 4. Descriptor set recycling

- **Shipped:** universal-layout descriptor set recycling after the slot's fence
  (`SSBU_VK_SETRECYCLE`, default on, `=0` rollback), set-0 cache (`SSBU_VK_BSET0`) and faster
  set-0 key/write-list construction from the built buffer lists (`SSBU_VK_BSET0FAST`), both default
  on. Allocations fell from hundreds-1,600 per frame to <=~1.1 recycled sets/draw after warm-up.
- **Still open:** the 66-binding universal layout forces all stages to share one set; splitting
  sets by stage and trying push descriptors is the larger structural change.

### 5. Submission splitting

- **Shipped:** split command-buffer submission at pass boundaries reduced wait-for-GPU from ~12.6
  ms/frame to ~2.4-3.5 ms/frame in the 2026-12-14 720p profile when enabled at 250 draws. On the
  RTX 3070 at 2560x1440 / scale 1.5, the 2026-12-28 replay measured ~13.6 ms/frame draw preparation
  with split 0 vs ~14.7-16.1 ms/frame at split 250, with roughly half as many submissions. Those
  runs were not frame-matched, so NVIDIA now defaults to 0; `SSBU_VK_SPLIT=250` remains an override.

### 6. Write-watch bounded validation

- **Shipped:** `SSBU_VK_WWLE` (default on, `=0` rollback) stops the walk at the first page past the
  remembered stamp; cross-batch validation cost fell 0.15 -> 0.11 us/draw in its A/B.

## Remaining focus

1. Stream-ring cost for non-cached ranges (`ring_put` copy/probe; pure data copy is small, the rest
   is bookkeeping/validation).
2. Texture resolve and genuine `vt_get` miss cost.
3. Descriptor layout split / push descriptors (high risk, needs OpenGL parity checks).
4. `TOMO_VK_INVAL_DEFER` remains default off until ordering evidence is complete; do not flip it
   as part of a small draw-prep change.
