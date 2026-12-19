# NX2 Research Notes

Research notes from comparing [mkw-recomp] (NX2 / Switch 2) ideas with the Tomodachi Life
recompilation (NX1 / Switch 1). These are background notes, not a task list.

## Freshness note (2026-12-19)

An audit of the source tree at `98af418` (`runtime/nvn_vk_draw.c`, `runtime/nvn_gl.c`) found that
most optimizations earlier notes in this directory proposed as "to do" are **already implemented and
default on**. The files here have been corrected to describe the current tree instead of repeating
those stale suggestions. Check the source and `docs/RENDERER_PERFORMANCE_LOG.md` before treating
anything here as open work.

## Current state in one page

- All Vulkan-only changes stay on the `g_rb == &rb_vk` path; the OpenGL renderer is untouched.
- **Deferred mutation (Phase 1)** is shipped: `SSBU_VK_DEFER_MUT` defaults to 1 (`=0` restores the
  old barrier path). Invalidate deferral (`TOMO_VK_INVAL_DEFER`) remains **default 0** (synchronous)
  pending ordering evidence for lifted guest direct reads and menus/Edit Mii; it is a measured
  reserve win, not shipped.
- **Draw preparation (Phase 2)** already has most of the proposed cuts, all default on with
  rollbacks: `SSBU_VK_FASTDRAW` (repeat bind skips), `SSBU_VK_RESMEMO` / `SSBU_VK_RESMEMO_XB`
  (sampler/cross-batch memos), `SSBU_VK_SETRECYCLE` (descriptor recycling), `SSBU_VK_VIDCACHE` /
  `SSBU_VK_VIDSPLIT` (vertex input), `SSBU_VK_CBASM` / `SSBU_VK_CBASM2` / `SSBU_VK_CBASMBOUND` /
  `SSBU_VK_CBKEPTIDX` / `SSBU_VK_CBKEPTRANGE` (cb_assemble/kept buffers), `SSBU_VK_CBNEG` (kept
  fallthrough negative cache), `SSBU_VK_BSET0` / `SSBU_VK_BSET0FAST` (set-0), `SSBU_VK_WWLE`
  (bounded write-watch validation), `SSBU_VK_PUSHSKIP` (push-constant repeat skip), `SSBU_VK_BLID`
  (bindless id-bounds prefilter), `SSBU_VK_BXSKIP` / `SSBU_VK_BXWW`, `SSBU_VK_GPU_ASTC`,
  `SSBU_VK_LAYERED`.
- **New in this unit:** `SSBU_VK_CBNEGRING` (default on, `=0` rollback, `=2` in-run A/B) extends
  the kept-fallthrough negative cache (`CbNeg`) with the ring offset it reached. A hit reuses the
  offset only while the same `R.gen` and `R.ring_wraps` stand; a mismatch takes the normal
  `ring_put` path and refreshes the entry. Repeat fallthroughs therefore skip `ring_put` hash,
  probe and revalidation. Vulkan-only, inside `runtime/nvn_vk_draw.c`.
- **New in this unit:** `SSBU_VK_RINGOFF` (default on, `=0` rollback, `=2` in-run A/B) caches the
  ring-offset slot for each `(addr, size)` in `R.acache`, so repeated `ring_put` calls skip the
  hash/probe loop and go straight to the cached offset while the entry's `gen`/`wraps` still match.
  Vulkan-only, inside `runtime/nvn_vk_draw.c`.
- **Opt-in correctness checks:** `SSBU_VK_RINGOFF=3` (or `=check`) re-probes the hash table on every
  cached hit; `SSBU_VK_CBNEGRING=3` (or `=check`) byte-verifies the cached offset against what
  `ring_put` would copy. Both keep the fast paths, fail loudly through `vkd_fail` on divergence,
  print verified-hit totals at shutdown, and leave the default values unchanged.
- **Newest clean capture:** `build/logs/game_20261219_191817.log`, 240 s, standard 1280x720
  windowed, vsync off, scale 1.00, scripted alternating camera pan, pristine save, defaults unchanged,
  exit 0, 10,871 frames presented, 10,003 battle frames, 0 Vulkan failures. Steady windows from frame
  3000 with >=2,400 draws and no >60 ms frame: **42.2-51.9 fps at 2,407-4,288 draws/frame**, worst
  steady p99 47.59 ms, 1% lows 21.0-37.1 fps. The route is not frame-matched to earlier captures;
  see `docs/RENDERER_PERFORMANCE_LOG.md` entry (17).
- **Still open:** stream-ring `ring_put` cost beyond the new cached-offset repeat path, texture
  resolution (`vt_get` misses / resolve work), descriptor-set layout split and push descriptors,
  and the ordering evidence needed to make `TOMO_VK_INVAL_DEFER` default-on.

## Documentation map

- `ARCHITECTURE.md` - side-by-side renderer structure and which mkw-recomp patterns are already shipped.
- `RECOMPILATION.md` - lifted-code/API translation notes and the flag audit.
- `CPU_ANALYSIS.md` - per-draw preparation buckets and the status of each proposed cut.
- `GPU_ANALYSIS.md` - GPU headroom and ASTC decode notes.
- `MEMORY_RUNTIME.md` - stream ring, pools, deferred deletion, job queue.
- `PERFORMANCE_ANALYSIS.md` - measured clean captures and bottleneck summary.
- `RECOMMENDATIONS.md` - verified remaining work and validation rules.
