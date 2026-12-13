# Renderer performance log — OpenGL vs Vulkan

Last updated: 2026-12-14  
Sources: `build/logs/game_20261213_234225.log` (OpenGL), `build/logs/game_20261208_162025.log` and
`build/logs/game_20261214_000543.log` / `build/logs/game_20261214_000819.log` (Vulkan)  
Code: commit `6c5b861` plus uncommitted `runtime/nvn_vk_draw.c` instrumentation / TEX.B-skip work in the tree at capture time

This is the current, dated snapshot behind the summary in the top-level `README.md`. For the full diagnosis and
work plan see [VULKAN_PERFORMANCE_PLAN.md](VULKAN_PERFORMANCE_PLAN.md); for how to reproduce a run see
[VULKAN_PERFORMANCE_VALIDATION.md](VULKAN_PERFORMANCE_VALIDATION.md).

## TL;DR

- **Menus / light scenes (10 draws/frame): both renderers run at ~60 fps.** Renderer choice makes no difference here.
- **Busy island (~3,000–4,500 draws/frame): OpenGL holds 53–58 fps; Vulkan drops to 16–18 fps.**
  That is roughly a **3× frame-time gap** (about 17–19 ms vs 56–62 ms per frame) at the same draw counts.
- **Vulkan is CPU-bound in draw preparation, not GPU-bound.** In the busy Vulkan windows, draw preparation is
  24–30 ms of a 35–40 ms batch replay, while the GPU itself needs only a few milliseconds. The GPU wait counted
  in the log is mostly the CPU waiting on its own submitted work, not a saturated GPU.
- Both renderers complete these sessions without a Vulkan/OpenGL call failure. The newest Vulkan profiling run
  (`game_20261214_000819.log`, with `SSBU_VK_BXSKIP` on) exited early (code 1 after ~89 s), so its numbers are
  treated as a partial profile, **not** as a clean A/B result.

## Test setup

Measured on the maintainer machine (same as the README hardware table):

| Component | Spec |
|---|---|
| CPU | Intel Core i9-9900KF, 16 logical processors |
| GPU | NVIDIA GeForce RTX 3070, 8 GB |
| Graphics driver | NVIDIA 610.88 (Vulkan 1.4.341, OpenGL 4.6.0) |
| RAM | 20 GB DDR4 |
| OS | Windows 10 Home 64-bit, build 19045 |
| Display | 144 Hz |
| Game | *Tomodachi Life* 1.0.4 |
| Capture | 1280×720 windowed, vsync off, docked, resolution scale 1.00 |

Runs start from identical pristine save copies, so scenes are comparable by **draws/frame window**, not by raw
wall-clock FPS across different routes (the island route diverges between runs — see Caveats).

## Source logs

| Date | Log | Renderer | Flags | Notes |
|---|---|---|---|---|
| 2026-12-13 23:42 | `game_20261213_234225.log` | OpenGL (`SSBU_RENDERER=gl`) | 300 s, pristine save | Baseline. ≥15,000 frames logged |
| 2026-12-08 16:20 | `game_20261208_162025.log` | Vulkan | `SSBU_VK_DEFER_MUT=1`, 300 s, pristine save | Phase 1 result (deferred texture/pool mutation). Clean run |
| 2026-12-14 00:05 | `game_20261214_000543.log` | Vulkan | `SSBU_VK_DRAWPROF=1`, `SSBU_VK_BXSKIP=0`, 150 s | Instrumented control (old `bx_scan` path). Runs slower than uninstrumented |
| 2026-12-14 00:08 | `game_20261214_000819.log` | Vulkan | `SSBU_VK_DRAWPROF=1`, `SSBU_VK_BXSKIP=1` (default) | Instrumented `bx_scan`-skip profile. **Exited early, code 1 after ~89 s — partial only** |

## OpenGL results (`game_20261213_234225.log`)

- Menus: **59.8 fps at 10 draws/frame**.
- Busy island, sustained: **52.5–60.0 fps at roughly 2,000–4,500 draws/frame**. Representative windows:

  | Frames | FPS | Draws/frame |
  |---|---|---|
  | 6000–6300 | 58.0 | 4,474 |
  | 6300–6600 | 58.0 | 4,492 |
  | 7800–8100 | 53.3 | 4,415 |
  | 14700–15000 | 54.4 | 4,142 |
  | 12300–12600 | 60.0 | 2,928 |

- Busy-window frame cost (`nvn_perf`): `submit` ≈ 5.8–9.0 ms/frame over 3 calls (≈1.5–2.2 µs/draw),
  `present` ≈ 1.9–2.1 ms, `wait-other` ≈ 2.9–5.2 ms, `arena` ≈ 0.6 ms, `texupload` ≈ 0.4–0.8 ms,
  `pace` ≈ 0 ms (not limiter-bound when busy).
- One soft outlier window (41.3 fps at 3,322 draws/frame, frames 10200–10500) amid otherwise steady 53–60 fps.

## Vulkan results

### Clean run — `game_20261208_162025.log` (`SSBU_VK_DEFER_MUT=1`)

- Menus: ~60 fps at ~10 draws/frame, ~1.5 ms batch replay.
- Busy island windows:

  | Frames | FPS | Draws/frame | Batch replay | Draw preparation | Wait for GPU |
  |---|---|---|---|---|---|
  | 6000–6300 | 19.1 | 3,817 | 34.97 ms | 24.31 ms | 7.14 ms |
  | 6300–6600 | 20.3 | 2,531 | 31.08 ms | 20.90 ms | 7.14 ms |
  | 6600–6900 | 18.3 | 3,820 | 37.14 ms | 26.80 ms | 7.44 ms |

  i.e. about **6.4–7.0 µs of draw preparation per draw**, with draw preparation ≈ 70% of batch replay.

### Latest profiling runs — 2026-12-14 (instrumented, `SSBU_VK_DRAWPROF=1`)

These carry ~1.7–2.0 µs/draw of profiler overhead, so they are for **locating** cost, not for headline FPS:

- `game_20261214_000543.log` (`BXSKIP=0`, old path): after warm-up, **23.8–30.1 fps at 1,356–2,673 draws/frame**,
  draw preparation 11.1–14.5 ms/frame, batch replay 17.0–20.9 ms/frame.
- `game_20261214_000819.log` (`BXSKIP=1`, skip on; partial run): **16.1 fps at 4,539 draws/frame**
  (batch replay 39.95 ms, draw preparation 30.30 ms, wait-for-GPU 16.58 ms) and 17.7 fps at 3,123 draws/frame
  (draw preparation 19.94 ms); 23–26 fps at 2,038–2,881 draws/frame.
- Per-draw counters in both Dec-14 runs: `bx_scan` needed for **0.0 stages/draw, skippable for 2.0 stages/draw**
  (~5.9–7.2 samplers/draw, only ~0.1–0.4 TEX.B candidates/draw), and set 0 is **allocated for 1.0 of draws,
  pushed for 0.0** (buffer bindings > 32 for ~99.7% of draws, because GPL stage libraries use the universal
  66-binding layout — push descriptors therefore almost never engage today).
- Instrumented per-draw bucket leaders (busy windows): buffers/stream-ring ≈ 2.0–2.6 µs (of it `ring_put`
  ≈ 1.0 µs copying ~3–7 KB/draw), textures/`resolve` ≈ 0.4 µs (plus the wasteful `bx_scan` ≈ 1.1 µs/draw on the
  old path), descriptors ≈ 1.0–1.3 µs (set-0 allocate/build/send ≈ 0.8 µs, set-1 ≈ 0.3 µs),
  pass+pipeline ≈ 0.5 µs. GPU time itself is only ~5–9 ms/frame in this scene.

## Side by side (busy island, matched by draws/frame)

| Scene | OpenGL | Vulkan |
|---|---|---|
| Menus, ~10 draws/frame | 59.8 fps | ~60 fps |
| ~2,000–2,900 draws/frame | 57–60 fps (17–18 ms) | 20–30 fps (33–50 ms) |
| ~3,800–4,500 draws/frame | 53–58 fps (17–19 ms) | 16–20 fps (50–62 ms) |
| Busy-frame CPU hot spot | submit ≈ 1.5–2.2 µs/draw | draw preparation ≈ 6–7 µs/draw |
| Bottleneck | Balanced; no single hotspot | CPU draw preparation (buffers, descriptors, texture resolve) |

**Bottom line:** at the same busy draw counts OpenGL delivers roughly **3× the frame rate** of Vulkan.
The gap is in per-draw CPU preparation cost on the Vulkan replay path, not in GPU throughput, resolution,
or any graphics setting.

## What has changed since the 2026-11-29 captures

The README previously quoted 2026-11-29 numbers (Vulkan 16.1 fps at 4,238 draws/frame; OpenGL mostly
30–52 fps). The new captures supersede them:

- **Phase 1 (done, `SSBU_VK_DEFER_MUT=1` default on):** texture/pool mutation jobs are deferred to ordered
  `gl_post()` jobs instead of a synchronous `gl_barrier()` per draw. Controlled A/B on identical pristine
  saves (`game_20261208_161517.log` vs `game_20261208_162025.log`): barrier cost 15.03 ms → 0 in the heavy
  window, ~3.8 µs/draw saved. Rollback switch: `SSBU_VK_DEFER_MUT=0`.
- **Live compute-buffer index (done, `SSBU_VK_LIVEIDX=0` restores the old walk):** `cb_inside`/`cb_overlap`
  walk only live entries — ~80–155 entries/draw instead of ~350–380 — for a measured ~0.1–0.2 µs/draw.
- **`bx_scan` TEX.B-skip (implemented, not yet cleanly A/B-verified):** scan a stage's constant buffers for
  TEX.B candidates only if the stage declares a TEX.B sampler. Counters show this is skippable for both
  stages on ~every island draw (~1.1 µs/draw at stake; rollback `SSBU_VK_BXSKIP=0`). The Dec-14 candidate
  run exited early, so the win still needs one clean matched-window confirmation.
- Next Phase 2 targets, by measured bucket: stream-ring copies (`ring_put`), set-0 descriptor
  allocate/build/send, and pass-begin. Push descriptors stay blocked until descriptor sets are split
  by stage (see the plan doc).

## Caveats

- **Read FPS together with draws/frame.** The island route is not frame-identical between runs; a raw FPS
  comparison across different draw counts (or different saves) is not a valid renderer comparison.
- **Instrumented ≠ shipping FPS.** `SSBU_VK_DRAWPROF=1` adds ~1.7–2.0 µs/draw. Use it to rank buckets,
  then confirm with an uninstrumented matched run.
- **`game_20261214_000819.log` is partial** (exit code 1 after ~89 s of the requested 150 s). It is cited
  only for its counters/buckets, not as a completed session.
- One machine, one GPU/driver (RTX 3070, NVIDIA 610.88). AMD/Intel/Linux/Deck numbers will differ.
- Keep the machine idle during timed runs; run the old configuration first so warm caches work against the change.

## Reproduce / related docs

- Build + headless run recipe and the pristine-save A/B runbook:
  [VULKAN_PERFORMANCE_VALIDATION.md](VULKAN_PERFORMANCE_VALIDATION.md)
- Diagnosis, phased plan, Phase 1/2 records:
  [VULKAN_PERFORMANCE_PLAN.md](VULKAN_PERFORMANCE_PLAN.md)
- Earlier renderer analysis (2026-11-29 captures):
  [RENDERER_PERFORMANCE_HANDOFF.md](RENDERER_PERFORMANCE_HANDOFF.md)
- Quick start / flags / checklist for the next agent:
  [AGENT_HANDOFF.md](AGENT_HANDOFF.md)
