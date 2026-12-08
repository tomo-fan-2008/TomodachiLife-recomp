# Agent handoff: Vulkan performance

Status: ready for implementation  
Last updated: 2026-12-08

Read these in order:

1. `docs/VULKAN_PERFORMANCE_PLAN.md` — diagnosis, phased plan, code-level design.
2. `docs/VULKAN_PERFORMANCE_VALIDATION.md` — build, capture, A/B, and regression procedure.
3. `docs/RENDERER_PERFORMANCE_HANDOFF.md` — historical log analysis and background. Its source snapshot is older than the current tree.

## Current state

- The source tree has no renderer changes from this planning task.
- Current `HEAD` when this was written: `fc362bf`.
- The performance captures in `build/logs` are from 2026-11-29 and predate the current tree.
- Vulkan is slower than OpenGL mainly because the guest thread drains the entire async render queue in Vulkan-only barriers.
- The largest measured stall is `tex_finalize`: 28.31 ms/frame in the busiest captured window, out of 61.98 ms/frame total.
- `tpool_register` and `spool_register` use the same barrier pattern.
- OpenGL is the protected baseline.

## First task

Implement Phase 1 in `runtime/nvn_gl.c`:

- Replace the Vulkan-only `gl_barrier()` in `tex_finalize()` with a synchronous guest-handle release plus an ordered `gl_post()` job that marks the texture dead, removes its range, and schedules deferred deletion.
- Do the same for `tpool_register()` and `spool_register()`, but move the pool-generation bumps **into** the posted job.
- Keep the old barrier path behind a new flag, for example `SSBU_VK_DEFER_MUT=0`.
- Do not touch `runtime/nvn_vk_draw.c` in Phase 1 unless a measured issue requires it.

Read the Phase 1 section of the plan before writing code. The ordering details matter more than the amount of code.

## Why the barrier cannot simply be deleted

Vulkan resolves texture handles and pool entries at replay time. Marking a texture dead immediately would make an earlier queued batch sample the dummy. Changing a pool entry immediately would make an earlier queued batch use the wrong texture.

The replacement must preserve:

- earlier submissions see old state;
- the mutation runs in queue order;
- later submissions see new state;
- the guest thread does not wait for unrelated replay work.

`gl_post()` preserves FIFO order. `gl_run()` waits, which is what we are removing.

## Files

| File | Role |
|---|---|
| `runtime/nvn_gl.c` | Front end, async job queue, `tex_finalize`, `tpool_register`, `spool_register`, deferred deletion, `nvn_front_handle` |
| `runtime/nvn_vk_draw.c` | Vulkan replay, `draw_prepare`, texture/pool resolution, descriptor cache, `vk_drop` |
| `runtime/nvn_vk.c` | Vulkan device, frame/present path, performance summaries |
| `runtime/nvn_front.h` | `Tex`, `TexPool`, `SamplerPool`, `RBackend`, front-end interface |
| `Profile Vulkan.bat` | Vulkan launch and profiling flags |
| `Profile OpenGL.bat` | OpenGL launch and `TOMO_PREPPROF` |
| `build/logs/` | Session logs |

## Commands

Build:

```powershell
.\compile_game.bat
```

or:

```powershell
bash scripts/dev_build.sh
```

Run Vulkan:

```powershell
.\Profile Vulkan.bat
```

Run Vulkan with diagnostics:

```powershell
.\Profile Vulkan.bat profile
```

Run OpenGL:

```powershell
.\Profile OpenGL.bat
```

Record the current commit and executable before measuring:

```powershell
git rev-parse --short HEAD
git status --short
Get-Item build\work\tomodachi_play.exe | Select-Object Length,LastWriteTime
```

## Useful flags

| Flag | Effect |
|---|---|
| `SSBU_VK_GPUTIME=1` | GPU command-buffer timestamps |
| `SSBU_VK_PASSTIME=1` | Per-pass GPU timestamps |
| `SSBU_VK_DRAWPROF=1` | Draw-preparation breakdown every 20,000 prepared draws |
| `SSBU_VK_DEFER_MUT=0` | Planned A/B switch: old Vulkan barrier path |
| `SSBU_SYNC_SUBMIT=1` | Makes submit/fence/flush wait, restoring the old serialized behavior |
| `SSBU_VK_FASTDRAW=0` | Disables the per-draw fast-repeat path |
| `SSBU_VK_RESMEMO=0` | Disables the texture-resolution memo |
| `SSBU_VK_BARRIER_ALL=1` | Old wide image barriers (test) |
| `SSBU_VK_IMGPOOL=0` | Disables Vulkan image pooling |
| `SSBU_VK_FLASHLOG=1` | White-flash detector; adds work every frame |
| `TOMO_PREPPROF=1` | OpenGL draw-preparation timing |

Profiler runs add overhead. Keep a separate uninstrumented run for FPS.

## Guardrails

- Do not change resolution, draw distance, frame pacing, or graphics options and call it a renderer fix.
- Do not remove the barrier without the ordered-job replacement.
- Do not bump `g_pool_gen` or `g_tgen[]` synchronously before the job. That can make an in-flight batch cache a stale resolution under the new generation.
- Do not merge draws or reorder passes to win a benchmark.
- Do not change OpenGL behavior. Keep Vulkan-only paths behind `g_rb == &rb_vk`.
- Do not raise descriptor-cache or memory limits without evidence from logs.
- Do not claim GPU saturation from "wait for the GPU" without GPU timestamps.
- Do not use F12 capture windows as performance samples.
- Do not benchmark a stale or failed build.
- Do not modify generated files unless necessary.

## Phase 1 checklist

- [ ] `tex_finalize`: clear the guest handle and label synchronously.
- [ ] `tex_finalize`: post a job that removes the range, sets `dead`, sets `dead_frame`, and calls `defer_free`.
- [ ] `tpool_register`: copy the view and host pointers synchronously.
- [ ] `tpool_register`: bump `g_pool_gen` and `g_tgen[]` inside the job, then write the entry under `g_pool_lock`.
- [ ] `spool_register`: same pattern with `SamplerParams`.
- [ ] Add `SSBU_VK_DEFER_MUT` with the old path as the off state.
- [ ] Keep `gl_post()` usage ordered and idempotent.
- [ ] Build.
- [ ] Capture uninstrumented Vulkan A/B (`1` vs `0`).
- [ ] Capture uninstrumented OpenGL before/after.
- [ ] Check the house texture-streaming case.
- [ ] Check island shadows/compute readbacks.
- [ ] Check feedback/copy cases.
- [ ] Run a 10+ minute session and watch memory.
- [ ] Record results in the template in the validation runbook.

## What success looks like

At minimum:

- `tex_finalize` and register barrier times fall to near zero.
- Busy-window frame time improves repeatably.
- `SSBU_VK_DEFER_MUT=0` still reproduces the old behavior.
- No new missing calls, device loss, crashes, stale textures, or OpenGL regressions.

Expected direction, before draw-path work: the busy window should move from about 62 ms toward the ~44 ms replay floor, roughly 16 → 22 fps. Do not promise 30+ fps until Phase 2 and GPU timing show the remaining limit.

## Where to record results

Add a short note beside the change, and use the results template in `docs/VULKAN_PERFORMANCE_VALIDATION.md`. Include:

- commit and executable;
- renderer, resolution, scale, vsync, docked state;
- save and route;
- frame window;
- frame time, replay, preparation, GPU wait, submissions, descriptors;
- barrier times;
- drawprof buckets when available;
- visual checks;
- what was not tested.
