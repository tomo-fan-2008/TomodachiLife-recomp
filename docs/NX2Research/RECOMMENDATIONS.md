# Recommendations for Applying mkw-recomp Insights to Tomodachi Life

**Updated 2026-12-19 after source audit at `98af418` and the mkw-recomp self-check comparison.**
Most recommendations from the original research pass were already implemented in the tree when
checked; they are listed below as shipped defaults, not open work. No default-on behavior changed in
this pass; it only adds opt-in `=3` / `=check` self-check modes for `SSBU_VK_RINGOFF` and
`SSBU_VK_CBNEGRING`.

## Shipped already (verified in source)

- **Deferred mutation (Phase 1):** `SSBU_VK_DEFER_MUT=1` default on (`=0` rollback) posts ordered
  `gl_post` jobs in `tex_finalize`/`tpool_register`/`spool_register` instead of draining with
  `gl_barrier`. Do not re-implement.
- **Invalidate deferral:** `TOMO_VK_INVAL_DEFER=1` is implemented with a `snap_fill` pending-check
  but remains **default 0**. It is the largest measured reserve win (instrumented A/B cut frames
  over 34 ms from 72.7% to 3.7% and removed invalidate-blocked hitch rows), but stays off pending
  lifted guest direct-read and menus/Edit Mii ordering evidence.
- **Texture/sampler memos:** `SSBU_VK_RESMEMO`, `SSBU_VK_RESMEMO_XB` default on; GPU ASTC decode
  `SSBU_VK_GPU_ASTC` default on (`=0` software decoder); `SSBU_VK_BXSKIP`/`SSBU_VK_BXWW` default on.
- **Buffers:** `SSBU_VK_CBKEEP`, `SSBU_VK_CBASM`, `SSBU_VK_CBASM2`, `SSBU_VK_CBASMBOUND`,
  `SSBU_VK_CBKEPTIDX`, `SSBU_VK_CBKEPTRANGE`, `SSBU_VK_CBNEG` default on. The earlier
  "implement bounded collect / kept index / negative cache" items are done.
- **Descriptors:** `SSBU_VK_SETRECYCLE`, `SSBU_VK_BSET0`, `SSBU_VK_BSET0FAST` default on.
- **Vertex input:** `SSBU_VK_VIDCACHE`, `SSBU_VK_VIDSPLIT` default on; repeat bind skips
  `SSBU_VK_FASTDRAW` default on.
- **Other default-on cuts:** `SSBU_VK_WWLE` (bounded write-watch validation), `SSBU_VK_PUSHSKIP`
  (push-constant repeat skip), `SSBU_VK_BLID` (bindless scan bounds filter), `SSBU_VK_LAYERED`,
  `SSBU_VK_RPLAST` (last-N repeat of consecutive `ring_put` lookups; `=0` rollback).
- **Submission splitting:** NVIDIA default disables draw-count splits based on the 2026-12-28 RTX 3070 replay; `SSBU_VK_SPLIT=250` restores the earlier threshold for workloads where earlier submission helps.

Use `=0` for the corresponding flag as the rollback for any default-on optimization above.

## New in this unit: `SSBU_VK_CBNEGRING`

- **Default on**, `SSBU_VK_CBNEGRING=0` restores the previous path, `=2` disables it in odd
  300-frame windows for in-run A/B.
- Extends the existing `CbNeg` kept-fallthrough negative cache in `runtime/nvn_vk_draw.c` to keep
  the stream-ring offset (`roff`) of each cached fallthrough.
- Existing cache key (`addr`, `size`, `align`, `g_cb_epoch`, `g_cb_landver`, `g_cb_batch`) is
  still fully validated every hit; the cached offset additionally requires matching `R.gen` and
  `R.ring_wraps`. Ring wraps wait for the GPU and bump both, so offsets cannot survive a mutation.
  On a mismatch the entry takes the normal `ring_put` path and is refreshed afterward.
- **Measured:** in-batch cached offsets hit ~2.5-3.7/draw. Directional instrumented runs:
  `CBNEGRING=0` -> `=1` gave all preparation median 4.055 -> 3.790 us/draw and `buf_ref` whole
  1.560 -> 1.250 us/draw (routes differed, so directional). Alternating in-run A/B measured on/off
  4.27/4.43 us/draw total and 1.80/1.96 `buf_ref` (route drifted; DRAWPROF adds overhead).
- **Validation:** clean uninstrumented default-on playtest `game_20261218_210647.log` (240 s,
  standard 1280x720 windowed, vsync off, active camera panning, pristine save, exit 0, 6,876
  frames, 0 Vulkan failures); README Vulkan row and performance-log entry (14) updated.
- **Scope:** Vulkan-only inside `runtime/nvn_vk_draw.c`; OpenGL path untouched.

## Opt-in self-check modes (this pass)

Following mkw-recomp's `=check` practice, both cached-offset fast paths can now recompute the answer
they bypassed and fail loudly through `vkd_fail` on divergence:

- `SSBU_VK_RINGOFF=3` (or `=check`): `ringoff_check_hit()` re-probes `R.acache` from `ring_hash()` and
  verifies that the direct `g_rslot` hit still names the current-generation entry with the same offset.
- `SSBU_VK_CBNEGRING=3` (or `=check`): `cbnegring_check_hit()` verifies the cached offset lies in the live ring and
  that its bytes equal the source `ring_put` would copy (the submission snapshot when present, else
  guest memory). It checks bytes rather than acache membership because a table entry can be evicted
  while its ring bytes remain valid until the wrap.
- Both modes keep the fast path active, leave defaults at `1`, print verified-hit totals at shutdown,
  and are Vulkan-only. They are diagnostics, not a performance optimization.
- **Validated:** `game_20261219_190826.log` re-probed 11.7M RINGOFF hits and byte-verified 6.6M
  CBNEGRING hits with no divergence; the `=check` alias smoke re-probed 666k / 161k hits with no
  divergence. The clean default-on playtest is `game_20261219_191817.log` (entry 17).

## Verified remaining work

1. **Stream-ring cost** outside cached repeat fallthroughs: `ring_put` probe/copy/validation on
   uncached ranges. Pure data copy is real work; look for skipped bookkeeping, not skipped copies.
   (Shipped this unit: last-N repeat of consecutive `ring_put` lookups, `SSBU_VK_RPLAST`, default
   on, `=0` rollback; validated by the `=check` self-check modes with no divergence.)
2. **Texture resolution**: genuine `vt_get` misses and resolve work (`textures` bucket still
   ~1.1-1.5 us/draw instrumented).
3. **Descriptor layout split / push descriptors**: the 66-binding universal layout blocks
   per-stage descriptors; high risk, requires OpenGL parity validation and extensive A/B.
4. **`TOMO_VK_INVAL_DEFER` default flip**: only after ordering evidence for lifted guest direct
   reads and menus/Edit Mii; keep default 0 until then.
5. **Pass/pipeline preparation**: attributed mostly to driver work; no safe code cut found yet.

## Validation rules (from PLAYTEST.md / project instructions)

- Build after every change (`scripts/stage.py`, then `build.py host` under VsDevCmd); test.
- Keep a default-on flag with a rollback (`=0`) for new optimizations; keep Vulkan changes behind
  `g_rb == &rb_vk` and never regress OpenGL.
- For README numbers: uninstrumented renderer-only run (`SSBU_RENDERER=vk`), pristine save copy,
  idle machine, visible window, busy-island gameplay with active camera movement, shader
  preparation finished, steady windows only from frame >= 3000, exit 0, 0 Vulkan failures.
- Update only the measured renderer's README row; append per-window numbers and caveats to
  `docs/RENDERER_PERFORMANCE_LOG.md`. Never present DRAWPROF runs or minimized/off-screen smoke
  runs as README fps, and never claim frame-matched attribution when routes/settings differ.
