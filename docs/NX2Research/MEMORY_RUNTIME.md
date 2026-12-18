# Memory and Runtime Analysis

## Overview

Notes on host-side memory, stream rings, texture pools, deferred deletion and the render-thread job
queue relevant to optimization work in this tree.

## Fixed guest addresses

Both mkw-recomp and Tomodachi Life use static recompilation with fixed guest addresses:

- The guest image is loaded at a fixed base address.
- Host structs store guest pointers/handles; objects are not freed immediately when the guest
  drops them.
- Host structs (textures/programs) are never freed while recorded command lists may reference
  them; renderer-side objects are released via deferred deletion.

## Stream ring (guest memory -> Vulkan buffer)

The stream ring is one mapped Vulkan buffer holding copies of guest ranges for a batch:

- At most one copy of a range per batch.
- Range reuse is tracked with generation/wrap counters and write-watch stamps.
- The kept-fallthrough negative cache (`SSBU_VK_CBNEG`) records fallthrough results; the new
  `SSBU_VK_CBNEGRING` (default on, `=0` rollback) also caches the ring offset (`roff`) reached by
  each fallthrough.
  - Cached offset reuse additionally requires the same `R.gen` and `R.ring_wraps`.
  - On a wrap, `ring_put` waits for the GPU (`cmd_wait_all`), resets the ring position and bumps
    both `R.gen` and `R.ring_wraps`, so stale offsets cannot be reused.
  - On a gen/wrap mismatch the entry takes the normal `ring_put` path and is refreshed with the
    new offset afterward.
- Pure data copy cost is small related to bookkeeping; `ring_put` on uncached ranges remains a
  target after the cached-repeat skip.

## Texture pool management

Textures live in host-side pools with per-entry views:

- `TexPool` entries hold `Tex *tex` and `View view`; `SamplerPool` holds `SamplerParams`.
- Pool generation counters / change stamps track modifications; cross-batch sampler memo
  (`SSBU_VK_RESMEMO_XB`) validates against them and `R.gen`.
- Entries are read at replay time under `g_pool_lock`.
- GPU ASTC decode (`SSBU_VK_GPU_ASTC`, default on): ASTC blocks are copied to the stream ring and
  a `astc_decode_vk.comp` compute dispatch writes RGBA8 texels; 3D ASTC textures keep the
  software decoder.

## Deferred deletion and jobs

- `defer_free(K_TEX, t)` schedules renderer-side object release; host `Tex`/program structs are
  kept while recorded lists may reference them.
- Job queue is FIFO on the render thread:
  - `gl_run()`: posts a job and waits synchronously.
  - `gl_post()`: posts a job without waiting (FIFO order).
  - `gl_barrier()`: posts a no-op and waits (drains the queue).
- Phase 1 deferred mutation (`SSBU_VK_DEFER_MUT=1` default on) uses ordered `gl_post` jobs in
  `tex_finalize()`, `tpool_register()` and `spool_register()`, capturing guest data synchronously
  (`TexRetireJob`, `Tex*` + `View`, `SamplerParams`, etc.).
- `TOMO_VK_INVAL_DEFER` (default 0) would defer invalidation work behind a pending-check in
  `snap_fill`/`snap_range`; lifted guest direct reads remain the reason the default is still
  synchronous.

## Runtime structures and instrumentation

- Frame pacing is a single 60 Hz clock in `display.c`; the render thread calls `display_pace()`
  and `g_display_holding` tracks hitch reporting.
- `SSBU_VK_DRAWPROF=1` tracks per-draw buckets:
  1. Stages (shader variant resolution)
  2. Textures (`bx_scan`, `resolve_stage`, `resolve_sampler`)
  3. Buffers (`buf_ref`, stream-ring lookups/copies, vertex streams)
  4. Pass+pipeline (`pass_begin`, `PKey`, `pipe_get`)
  5. Vertex input (`vkCmdSetVertexInputEXT`)
  6. Descriptors (set allocation/update/bind, texture-set cache)
  7. Push constants (`vkCmdPushConstants`)
- DRAWPROF adds measurable overhead (~1.7-2.0 us/draw); never quote it as README shipping fps.

## Memory-safety rules

- Vulkan-only changes stay behind `g_rb == &rb_vk`; the OpenGL path must not regress.
- Range removal/dead marking stays ordered on the render thread.
- Deferred jobs must stay idempotent for already-dead / out-of-range objects.
- Any new cache must be keyed on all state that can invalidate it (for `CBNEGRING`: existing
  `CbNeg` key plus `R.gen` and `R.ring_wraps`).

## Cross-reference

- `runtime/nvn_front.h` - shared object layouts (`Tex`, `TexPool`, `SamplerPool`, `View`).
- `runtime/nvn_vk_draw.c` - ring, `buf_ref`, `CbNeg`/`CBNEGRING`, draw prep caches.
- `runtime/nvn_gl.c` - deferred mutation, invalidation deferral, texture-range logic.
- `runtime/display.c` - window/pacing/input hooks.
