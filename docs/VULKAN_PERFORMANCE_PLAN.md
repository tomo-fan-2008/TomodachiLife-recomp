# Vulkan performance plan

Status: Phase 1 implemented and smoke-tested; busy-scene A/B pending  
Last updated: 2026-12-08  
Audience: the next implementation agent, and anyone reviewing renderer performance work

Related documents:

- `docs/RENDERER_PERFORMANCE_HANDOFF.md` — historical log analysis and background. Its source snapshot is older than the current tree.
- `docs/VULKAN_PERFORMANCE_VALIDATION.md` — build, capture, A/B, and regression procedure.
- `docs/AGENT_HANDOFF.md` — short operational handoff for another agent.

## Goal

Make Vulkan perform at least as well as OpenGL on the same scene without changing game visuals, resolution, draw distance, frame pacing, or graphics options.

The first objective is not "make the GPU busier." It is to remove measured host-side stalls that make Vulkan slower than it should be, then use the draw profiler to attack the remaining per-draw cost.

## Short version

The busiest captured Vulkan window is not GPU-bound as far as the logs can prove. It is serialized by the guest thread waiting for the render thread:

- `tex_finalize()` calls `gl_barrier()` only on Vulkan. That posts a no-op job at the end of the render queue and waits for it, so the guest thread drains every queued submission and present.
- `tpool_register()` and `spool_register()` do the same.
- With asynchronous submit enabled (the default), this defeats the design where the guest runs ahead while the render thread replays commands.
- In the busiest window, `tex_finalize` alone accounts for **28.31 ms/frame** of guest-thread wait. Total frame time is **61.98 ms**. Batch replay is **44.24 ms**.

Removing the queue drain without breaking replay-time texture and pool resolution is Phase 1. It is the largest measured win and the clearest correctness story.

Phase 1 is in the tree now: `tex_finalize()`, `tpool_register()` and `spool_register()` post ordered jobs instead of draining the queue, behind `SSBU_VK_DEFER_MUT` (default on). See [Implementation record](#implementation-record-phase-1).

## Evidence

From `build/logs/play_20261129_030328.log` (Vulkan, 1280x720 windowed, vsync off, docked, resolution scale 1.00):

| Window | FPS | Draws/frame | Batch replay | Draw preparation | GPU wait | Descriptor sets allocated / reused |
|---|---:|---:|---:|---:|---:|---:|
| 300–600, menu/loading | 60 | 10 | 1.84 ms | 0.15 ms | 0.01 ms | 18 / 2 |
| 900–1200, scene becoming busy | 34.3 | 941 | 13.16 ms | 5.59 ms | 2.33 ms | 1,083 / 790 |
| 1200–1500, busy gameplay | 16.1 | 4,238 | 44.24 ms | 28.40 ms | 9.03 ms | 4,936 / 3,524 |

Barrier cost by caller in the same windows:

| Window | `tex_finalize` | `tpool_register` | `spool_register` |
|---|---:|---:|---:|
| 900–1200 | 3.90 ms/frame | 3.66 ms/frame | 0.06 ms/frame |
| 1200–1500 | **28.31 ms/frame** | 2.39 ms/frame | not reported |

Other relevant numbers from the busy window:

- 20.5 dispatches/frame, 4.5 submissions/frame.
- 12,446 texture creations or reads at use during fighter frames, 2,855 ms total, about 5.6 ms/frame.
- 1,924,802 texture descriptor sets reused after a full list comparison; 0 hash hits with a different list.
- No pipeline holds and no pipelines made ahead in the steady-state window.

The barrier cost scales with queue depth, not draw count. That is why it is small in menus and huge in busy scenes.

Important caveat: the capture is from 2026-11-29. The current tree is newer. Re-capture against the current executable before treating these numbers as the baseline.

## Why the barrier exists

Vulkan command batches resolve texture handles and pool entries when they replay, not when they are recorded:

- `nvn_front_handle()` in `runtime/nvn_gl.c` reads the current `TexPool` entry and returns the host `Tex *`.
- It treats `t->dead` as absent immediately.
- If `tex_finalize()` marked the texture dead before a queued batch replayed, that batch would sample the dummy texture.
- If `tpool_register()` changed a pool entry before a queued batch replayed, the queued draw would see the new texture instead of the old one.

OpenGL avoids the worst of this because its bindless path lets a dead texture keep being sampled while its GL object still exists (`handle_make`). Vulkan's front end checks `dead` directly.

So the barrier is a correctness workaround. **Do not simply delete it.** The replacement must preserve this order:

1. All commands submitted before the guest call resolve against the old state.
2. The state mutation happens.
3. All commands submitted after the guest call resolve against the new state.
4. The guest thread does not wait for unrelated render-thread work.

## Design rule for the fix

Split each finalize/register operation into:

- **Synchronous guest-visible part** — clear the guest object's tag, drop its debug label, copy guest-owned data that may be reused immediately, so the guest sees the same handle state it saw with the barrier.
- **Ordered render-thread part** — mark the host texture dead, remove its range, write the pool entry, bump pool generations, and queue deferred deletion.

The render-thread part must be posted through `gl_post()`, not `gl_run()`. `gl_post()` adds the job to the same FIFO as command submissions and returns immediately. That preserves replay order without blocking the guest.

## Phase 0 — Freeze a current baseline

Before changing code:

1. Record the current commit and executable stamp.
2. Run the same save and the same input route on Vulkan and OpenGL.
3. Keep one uninstrumented throughput run per renderer.
4. Run one Vulkan diagnostic run with `Profile Vulkan.bat profile`:
   - `SSBU_VK_GPUTIME=1`
   - `SSBU_VK_PASSTIME=1`
   - `SSBU_VK_DRAWPROF=1`
5. Keep the busy-island window and the menu/loading window separate.
6. Do not use F12 capture windows as performance samples; F12 pauses the game.

See `docs/VULKAN_PERFORMANCE_VALIDATION.md` for the exact procedure.

## Phase 1 — Remove the Vulkan-only queue drains

This is the first implementation task. Touch `runtime/nvn_gl.c`; do not change the draw path yet.

### 1.1 `tex_finalize()`

Current behavior, simplified:

```c
static void tex_finalize(Ctx *c) {
    if (g_rb == &rb_vk) gl_barrier();
    Tex *t = hobj(A0, K_TEX);
    if (!t) return;
    if (!t->dead) tex_range_remove(t);
    t->dead_frame = g_st.frames;
    InterlockedExchange(&t->dead, 1);
    wr32(A0 + 8, 0);
    nvn_label_drop(A0);
    defer_free(K_TEX, t);
}
```

Proposed split:

```c
typedef struct {
    Tex *t;
    uint64_t guest;
    long long frame;
} TexRetireJob;

static void job_tex_retire(void *arg) {
    TexRetireJob *j = arg;
    Tex *t = j->t;
    if (!t || t->dead) return;

    tex_range_remove(t);
    t->dead_frame = j->frame;
    InterlockedExchange(&t->dead, 1);
    defer_free(K_TEX, t);
}

static void tex_finalize(Ctx *c) {
    Tex *t = hobj(A0, K_TEX);
    if (!t) return;

    TexRetireJob j = { t, A0, g_st.frames };
    if (g_rb == &rb_vk && gl_async_on() && vk_defer_mut_on()) {
        /* Guest-visible release happens now, as it did after the barrier. */
        wr32(A0 + 8, 0);
        nvn_label_drop(A0);
        gl_post(job_tex_retire, &j, sizeof j);   /* ordered after earlier submissions */
        return;
    }

    if (g_rb == &rb_vk) gl_barrier();            /* old path, for A/B */
    wr32(A0 + 8, 0);
    nvn_label_drop(A0);
    job_tex_retire(&j);
}
```

Why this works:

- Earlier queued batches replay before `job_tex_retire`, so they still resolve the live texture.
- Later queued batches replay after `job_tex_retire`, so they see `dead` and use the dummy.
- The guest object tag is cleared immediately, so guest API calls after finalize behave as before.
- `tex_range_remove` and `defer_free` stay on the render thread, in queue order.
- The host `Tex` is never freed; `defer_free` only schedules the renderer-side object release.

Do not put `wr32(A0 + 8, 0)` only inside the job unless you have proved the game never observes the handle between finalize and job execution. Clearing it synchronously is the conservative choice.

### 1.2 `tpool_register()`

Current behavior, simplified:

```c
static void tpool_register(Ctx *c) {
    InterlockedIncrement(&g_pool_gen);
    g_tgen[A1 & 0xfffff]++;
    if (g_rb == &rb_vk) gl_barrier();
    TexPool *tp = hobj(A0, K_TPOOL);
    TexPoolEnt e;
    if (!tp || (uint32_t)A1 >= (uint32_t)tp->count) return;
    /* fill e, adjust pool_refs, write tp->e[A1] */
}
```

Proposed split:

```c
typedef struct {
    TexPool *tp;
    uint64_t id;
    Tex *tex;
    View view;
} TPoolRegJob;

static void job_tpool_register(void *arg) {
    TPoolRegJob *j = arg;

    /* Generations change in queue order, not at guest-call time. */
    InterlockedIncrement(&g_pool_gen);
    g_tgen[j->id & 0xfffff]++;

    if (!j->tp || j->id >= (uint32_t)j->tp->count) return;

    TexPoolEnt e;
    memset(&e, 0, sizeof e);
    e.tex = j->tex;
    e.view = j->view;

    AcquireSRWLockExclusive(&g_pool_lock);
    Tex *old = j->tp->e[j->id].tex;
    if (old != e.tex) {
        if (e.tex) InterlockedIncrement(&e.tex->pool_refs);
        if (old) InterlockedDecrement(&old->pool_refs);
    }
    j->tp->e[j->id] = e;
    ReleaseSRWLockExclusive(&g_pool_lock);
}
```

The important detail is that `g_pool_gen` and `g_tgen[]` must be bumped **inside the posted job**, after earlier submissions and before later ones. Bumping them synchronously allows an in-flight batch to re-resolve an old entry under the new generation and cache a stale result.

Capture synchronously:

- the `TexPool *` from `hobj(A0, K_TPOOL)`;
- the guest `id`;
- the `Tex *` from `hobj(A2, K_TEX)`;
- a copy of the 16-byte `View` from `P(A3)`, because guest memory may change before replay.

### 1.3 `spool_register()`

Same pattern as `tpool_register()`:

- copy `SamplerParams` synchronously;
- post a job that bumps `g_pool_gen` and `g_sgen[id]`, then writes the sampler entry under `g_pool_lock`.

Sampler entries are small and read at replay time, so the ordering requirement is identical.

### 1.4 Pool finalizers

`tpool_finalize()` and `spool_finalize()` also call `gl_barrier()` on Vulkan. They are not the top measured cost, so treat them as Phase 1b:

- The same ordered-job pattern applies.
- Be careful: `tpool_finalize()` sets `count = 0`, and the guest can query the pool size. Deferring that makes the guest see the old count until the job runs.
- If that guest-visible difference matters, keep the barrier for pool finalizers until a safe split is designed. Do not guess.

### 1.5 Safety flag

Add an environment flag, for example `SSBU_VK_DEFER_MUT=1`, defaulting to on for Vulkan:

- `SSBU_VK_DEFER_MUT=0` restores the old `gl_barrier()` path.
- Use it for A/B runs and as a rollback valve.
- Do not expose it in the launcher UI.

### 1.6 Expected result

The guest-thread stalls should mostly disappear:

- `tex_finalize` barrier time should fall to near zero.
- `tpool_register` and `spool_register` barrier time should fall to near zero.
- Busy-window frame time should move from about 62 ms toward the render-thread replay floor of about 44 ms, before any draw-path work. That is roughly 16 → 22 fps.
- It will not reach OpenGL's numbers yet, because draw preparation still costs about 28 ms/frame.

### 1.7 Phase 1 risks

- **Guest-visible handle timing.** Clearing the tag synchronously preserves the old API behavior. If any path depends on the tag still being set between finalize and job execution, this will surface quickly.
- **Texture storage reuse.** The old barrier also guaranteed that queued work reading the texture's guest memory had finished. The replacement relies on the game's own fence/`SyncWait` ordering, which should already separate finalize from reuse. Test the house texture-streaming case and long sessions.
- **Pool generation ordering.** Bumping generations synchronously is wrong. Keep the bump in the job.
- **Double finalize.** Return early if `t->dead` is already set.
- **Render-thread reentrancy.** `gl_post()` runs the function immediately when called on the render thread. Keep the job idempotent.

### 1.8 Implementation record (Phase 1)

All of this is in `runtime/nvn_gl.c`, Vulkan-only. OpenGL keeps its existing path.

| Function | Change |
|---|---|
| `vk_defer_mut_on()` (new, after `gl_async_on()`) | Reads `SSBU_VK_DEFER_MUT` once; on by default, `0` restores the old barrier path. |
| `spool_register()` | Validates the pool and id synchronously, copies `SamplerParams`, then posts `job_spool_register`. The job bumps `g_pool_gen` / `g_sgen[]` and writes the entry under `g_pool_lock`. |
| `tex_finalize()` | Clears the guest tag (`A0 + 8`) and drops the label synchronously, then posts `job_tex_retire`. The job removes the range, sets `dead_frame` and `dead`, and calls `defer_free`. |
| `tpool_register()` | Validates the pool and id synchronously, resolves `Tex *` and copies `View`, then posts `job_tpool_register`. The job bumps `g_pool_gen` / `g_tgen[]` and updates the entry and `pool_refs` under `g_pool_lock`. |

Deliberate differences from the first draft above:

- `TexRetireJob` carries only `{ Tex *t, long long frame }`; the guest address is not needed in the job because the tag is cleared synchronously.
- The jobs early-return on an already-dead texture or an out-of-range entry, so `gl_post()` running a job immediately on the render thread stays idempotent.
- The registration jobs resolve the `Tex *` and copy the `View` / `SamplerParams` on the guest thread, before posting, because guest memory can be rewritten before replay.
- Generation counters are bumped **inside** the jobs, never synchronously.
- `tpool_finalize()` and `spool_finalize()` still use `gl_barrier()` (Phase 1b, see 1.4).

Why the ordering is safe: `gl_post()` appends to the same FIFO the render thread replays. A batch recorded before the call still replays before the job, so it resolves the live texture or the old pool entry. A batch recorded after the call replays after the job, so it sees `dead` / the new entry. `nvn_front_handle()` reads `Tex::dead` and the pool entry under `g_pool_lock` at replay time, which is exactly what the job updates.

## Phase 2 — Cut render-thread draw preparation

After Phase 1, draw preparation is the largest measured render-thread cost: 28.40 ms/frame at 4,238 draws, about 6.7 µs/draw.

Use `SSBU_VK_DRAWPROF=1` before changing anything. The profiler prints every 20,000 prepared draws:

```text
nvn_vk_drawprof: us per draw over N draws: stages X, textures X, buffers X,
pass+pipeline X, vertex input X, descriptors X, push constants X; all X
```

Bucket mapping in `runtime/nvn_vk_draw.c`:

| Bucket | Marker | Covers |
|---|---|---|
| stages | `DPROF(0)` | shader variant resolution, `vstage_get` |
| textures | `DPROF(1)` | `bx_scan`, `resolve_stage`, `resolve_sampler` |
| buffers | `DPROF(2)` | `buf_ref`, stream-ring lookups/copies, vertex streams |
| pass+pipeline | `DPROF(3)` | `pass_begin`, `PKey`, `pipe_get`, pipeline bind, dynamic state |
| vertex input | `DPROF(4)` | building and binding `VkVertexInput*Description2EXT` |
| descriptors | `DPROF(5)` | set allocation/update/bind, texture-set cache |
| push constants | `DPROF(6)` | `vkCmdPushConstants` |

Likely targets, in order of evidence:

1. **Texture resolution** — `resolve_stage()` and `resolve_sampler()` already have `RsMemo`, and `bx_scan()` has `BxMemo`, but both are scoped to `R.gen` (one batch). If the texture list repeats across batches, extend the memo key with `g_pool_gen`, pool pointers, handle, view identity, and layout, while preserving target/feedback invalidation.
2. **Vertex input** — the code rebuilds the attribute and binding arrays on every draw and calls `vkCmdSetVertexInputEXT` even when the layout is unchanged. Cache the layout by stage/layout key and only rebind buffer offsets when needed.
3. **Descriptors** — busy frames allocate 4,936 sets and reuse 3,524. Find out which sets miss before changing limits. `cmd_begin()` resets the slot's pool and bumps its cache generation every command buffer, and the cache is per-slot with 3,000 sets and 32,768 list entries. A cross-slot cache may be safe only with fence-aligned lifetimes; do not raise memory limits without evidence.
4. **Buffers** — inspect stream-ring ranges, hits, fast repeats, kept ranges, and bytes copied. Avoid re-copying unchanged ranges inside a batch if the existing cache misses are avoidable.
5. **Push constants and primitive restart** — skip already-equal state if measurement shows it matters. Primitive restart already skips in fast mode.

Do not merge draws or change pass boundaries. Preserve draw order, blending, feedback, render-target transitions, and image layouts.

## Phase 3 — Texture work at use

The log reports 13,000 texture creations or reads at use, 3,023 ms total; 12,446 of those and 2,855 ms are in fighter frames, about 5.6 ms/frame.

First determine whether this cost is already inside the DRAWPROF "textures" bucket:

- If it is, Phase 2's texture work covers it.
- If it is not, trace the separate path: upload, view creation, layout transition, decode, or readback.

Look for repeated creation or upload of textures whose contents did not change. Preserve feedback correctness, render-target aliasing, and the deferred-free rules from commit `ea4d03e`.

## Phase 4 — Confirm GPU headroom

Do not infer GPU saturation from "wait for the GPU" alone. Enable timestamps:

- `SSBU_VK_GPUTIME=1`
- `SSBU_VK_PASSTIME=1`

Compare actual GPU execution time with the 44 ms replay window.

- If GPU time is well below replay time, Phase 2 is the right focus.
- If GPU time is near replay time, CPU work alone will not reach 30+ fps; report that with data.
- Check `nvn_vk_timeline`, `nvn_vk_perf`, and per-pass timings.

## Phase 5 — Protect OpenGL

OpenGL is the current usable baseline. It must not regress.

- Keep all Vulkan-only changes behind `g_rb == &rb_vk`.
- Run the same route on OpenGL before and after.
- Compare frame time, draw preparation, uploads, and visual output.
- Do not change shared code in a way that only helps Vulkan unless the OpenGL effect is understood and measured.

## Source map

Line numbers are approximate; use the function names.

| File | Symbol | Purpose |
|---|---|---|
| `runtime/nvn_gl.c` | `gl_run()` | queues a job and waits for it |
| `runtime/nvn_gl.c` | `gl_post()` | queues a job without waiting, in FIFO order |
| `runtime/nvn_gl.c` | `gl_barrier_from()` | posts a no-op and waits; drains the queue |
| `runtime/nvn_gl.c` | `tex_finalize()`, `job_tex_retire()` | ordered retire job; `gl_barrier()` only with `SSBU_VK_DEFER_MUT=0` |
| `runtime/nvn_gl.c` | `tpool_register()`, `job_tpool_register()` | ordered pool write; `gl_barrier()` only with `SSBU_VK_DEFER_MUT=0` |
| `runtime/nvn_gl.c` | `spool_register()`, `job_spool_register()` | ordered sampler write; `gl_barrier()` only with `SSBU_VK_DEFER_MUT=0` |
| `runtime/nvn_gl.c` | `tpool_finalize()`, `spool_finalize()` | still `gl_barrier()`: Phase 1b, lower priority |
| `runtime/nvn_gl.c` | `defer_free()`, `gl_housekeeping()` | deferred renderer-side deletion |
| `runtime/nvn_gl.c` | `hobj()`, `hnew()` | guest object to host struct mapping |
| `runtime/nvn_gl.c` | `nvn_front_handle()` | replay-time texture/sampler resolution; checks `dead` |
| `runtime/nvn_gl.c` | `nvn_front_take_dead()` | hands dead objects to the Vulkan back end |
| `runtime/nvn_vk_draw.c` | `draw_prepare()` | per-draw Vulkan preparation and recording |
| `runtime/nvn_vk_draw.c` | `resolve_stage()`, `resolve_sampler()`, `bx_scan()` | texture resolution |
| `runtime/nvn_vk_draw.c` | `cmd_begin()` | command buffer, descriptor pool, and cache reset |
| `runtime/nvn_vk_draw.c` | `set_alloc()` | descriptor set allocation |
| `runtime/nvn_vk_draw.c` | `vk_drop()` | destroys/frees a Vulkan texture object |
| `runtime/nvn_vk_draw.c` | `vk_housekeeping()` | applies deferred deletions |
| `runtime/nvn_front.h` | `Tex`, `TexPool`, `SamplerPool` | object layouts and lifetime notes |

## Rollback

If Phase 1 causes visual corruption or a crash:

1. Reproduce with `SSBU_VK_DEFER_MUT=0`. If the problem disappears, the deferred path is at fault.
2. Re-enable the barrier for the specific operation, not all three, to isolate it.
3. Check the house texture-streaming case and the island shadow/compute case.
4. Keep the failing log, the save, the route, and the frame numbers.

## Definition of done

Phase 1 is done when:

- The tree builds without new warnings or errors.
- Vulkan busy-window `tex_finalize` and register barrier times are effectively gone.
- Frame time in the same window improves materially and repeatably.
- `SSBU_VK_DEFER_MUT=0` still reproduces the old behavior.
- No new `nvn_vk_missing` calls, device loss, black/dummy textures, stale pool entries, or crashes appear.
- The same route on OpenGL is unchanged.
- A 10+ minute Vulkan session does not grow live images/views/memory abnormally.
- The log and screenshots are attached to the change description.

Do not claim success from barrier time alone. Report frame time, draw preparation, GPU wait, descriptor counts, and the visual regression checks together.
