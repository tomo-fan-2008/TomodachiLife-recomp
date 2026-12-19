# Renderer performance log — OpenGL vs Vulkan

Last updated: 2026-12-18
Sources: `build/logs/game_20261213_234225.log` (OpenGL), `build/logs/game_20261208_162025.log` and
`build/logs/game_20261214_000543.log` / `game_20261214_000819.log` (Vulkan); newest clean Vulkan capture `build/logs/game_20261218_210647.log` (entry (14)); ring-offset capture `build/logs/game_20261218_222722.log` (entry (15))
Code: commit `4384710`-era tree plus `SSBU_VK_RINGOFF` work in `runtime/nvn_vk_draw.c` for entry (15)

This is the current, dated snapshot behind the summary in the top-level `README.md`. For the full diagnosis and
work plan see [VULKAN_PERFORMANCE_PLAN.md](VULKAN_PERFORMANCE_PLAN.md); for how to reproduce a run see
[VULKAN_PERFORMANCE_VALIDATION.md](VULKAN_PERFORMANCE_VALIDATION.md).

## TL;DR

- **Menus / light scenes (10 draws/frame): both renderers run at ~60 fps.** Renderer choice makes no difference here.
- **Busy island (~2,000–4,200 draws/frame): OpenGL holds ~51–57 fps; Vulkan 35.9–48.1 fps depending on
  draw count.** At matched ~2,600–2,800 draws/frame the gap is roughly **1.2×** (newest captures
  `game_20261214_151442.log` OpenGL, `game_20261214_175409.log` Vulkan); at ~4,150 draws Vulkan is
  ~36–38 fps. Busy OpenGL frames are mostly SyncWait on the game's own work; busy Vulkan frames are CPU
  draw preparation.
- **Vulkan is CPU-bound in draw preparation, not GPU-bound.** In the busy Vulkan windows, draw preparation is
  24–30 ms of a 35–40 ms batch replay, while the GPU itself needs only a few milliseconds. The GPU wait counted
  in the log is mostly the CPU waiting on its own submitted work, not a saturated GPU.
- **The scene-load hitch was first-use ASTC software decode, not shader compilation.** On this GPU (no ASTC
  texture support) ASTC levels were decoded on the render thread at their first draw; GPU ASTC decode
  (`SSBU_VK_GPU_ASTC=0` rollback) moves that to a compute dispatch. See the 2026-12-14 GPU ASTC section below.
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
| 2026-12-14 14:46 | `game_20261214_144602.log` | OpenGL | `TOMO_PF_DETAIL=1 TOMO_PREPPROF=1 SSBU_GLSTATS=1`, 150 s | Diagnostic profile behind the OpenGL submit-path cuts below. Instrumented ≠ shipping |
| 2026-12-14 14:59 / 15:02 | `game_20261214_145937.log` / `game_20261214_150243.log` | OpenGL | same flags; OFF run adds `TOMO_HMEMO=2 TOMO_AFRONT=2 TOMO_TEXDIRTY=0` | Same-binary A/B for the handle memo, texture-table dirty skip and arena front-cache |
| 2026-12-14 15:14 | `game_20261214_151442.log` | OpenGL | clean 150 s, no profiling flags | Newest OpenGL headline capture. Draws/frame sampled from frame lines (no GLSTATS) |
| 2026-12-14 15:46 | `game_20261214_154610.log` | Vulkan | `SSBU_VK_DRAWPROF=1 SSBU_VK_TEXDIAG=1`, 150 s | Diagnostic profile that sized the sampler-miss cost (pre-XB binary; TEXDIAG tracked no textures — its 64-entry table filled at boot). Instrumented ≠ shipping |
| 2026-12-14 15:55 / 15:58 | `game_20261214_155542.log` / `game_20261214_155850.log` | Vulkan | `SSBU_VK_DRAWPROF=1`; OFF adds `SSBU_VK_RESMEMO_XB=0` | First XB A/B (separate runs; scenes diverged, superseded by the alternating run below). Both exit 0 |
| 2026-12-14 16:03 | `game_20261214_160300.log` | Vulkan | `SSBU_VK_DRAWPROF=1 SSBU_VK_RESMEMO_XB=2`, 150 s | Alternating-window A/B for the cross-batch sampler memo (on in even 300-frame windows, off in odd) |
| 2026-12-14 16:05 | `game_20261214_160551.log` | Vulkan | clean 150 s (`SSBU_RENDERER=vk` only) | Vulkan headline capture (cross-batch memo on) |
| 2026-12-14 17:06 | `game_20261214_170659.log` | Vulkan | `SSBU_VK_DRAWPROF=1`, 150 s | Pre-CBNEG profile that sized the kept-path fallthrough cost. Instrumented ≠ shipping |
| 2026-12-14 17:13 | `game_20261214_171338.log` | Vulkan | `SSBU_VK_DRAWPROF=1 SSBU_VK_CBNEG=2`, 150 s | Alternating-window A/B for the kept-fallthrough negative cache (on in even 300-frame windows, off in odd) |
| 2026-12-14 17:17 | `game_20261214_171748.log` | Vulkan | clean 150 s (`SSBU_RENDERER=vk` only) | Vulkan headline capture (kept-neg cache on) |
| 2026-12-14 17:39 | `game_20261214_173947.log` | Vulkan | `SSBU_VK_DRAWPROF=1 SSBU_VK_TEXDIAG=1 SSBU_VK_HOLDLOG=1`, 150 s | Software-ASTC baseline profile for the scene-load hitch (per-format TEXDIAG). Instrumented ≠ shipping |
| 2026-12-14 17:47 | `game_20261214_174724.log` | Vulkan | `SSBU_VK_TEXDIAG=1 SSBU_VK_HOLDLOG=1 SSBU_VK_ACD_CHECK=1`, 150 s | GPU ASTC correctness check: 3,000 levels compared, 0 texels differ |
| 2026-12-14 17:50 | `game_20261214_175039.log` | Vulkan | `SSBU_VK_DRAWPROF=1 SSBU_VK_TEXDIAG=1 SSBU_VK_HOLDLOG=1`, 150 s | GPU ASTC profile (load-window TEXDIAG/upl comparison) |
| 2026-12-14 17:54 | `game_20261214_175409.log` | Vulkan | clean 150 s (`SSBU_RENDERER=vk` only) | Newest Vulkan headline capture (GPU ASTC on) |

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

## 2026-12-14 — "Vulkan dropped to ~5 fps": diagnosis, window-FPS fix, set-0 cache

### What actually happened to the Dec-14 runs

Three separate artifacts, none of them a renderer regression in the shipped code:

1. **A background `git pack-objects` (GitHub Desktop auto-gc/repack) ate ~5 cores from 00:18:40**
   for ~18 minutes — exactly the window of both slow user runs and one controlled profile.
   Every timed bucket was uniformly ~3× slower (15 µs/draw vs ~5), including trivial ones,
   and the hitch lines themselves reported "system CPU 99% busy". It has finished; the machine
   is clean now. **Check for stray background CPU before trusting any timed run.**
2. **`Run Tomo.bat` switched diagnostics ON.** `SSBU_VK_IMGLOG`, `SSBU_GLSTATS` and
   `TOMO_PREPPROF` were presence-based toggles (`getenv(...) != NULL`), so the bat's `=0`
   settings enabled them: 14,241 `imglog:` lines in `last_run.log` plus per-draw prep
   profiling. Fixed in code (atoi-based, `=0` is off) and in the bat (the three are now
   unset, plus `SSBU_VK_NODRAW`).
3. **Both user logs quit during the island load** (frames ~600–1,400, inside the
   300 ms–3.2 s hitch storm), so their "5 fps" is a load-window average, not steady state.

### Window FPS now shows what the player sees

The title bar printed whole-second bucket counts: at low fps the bucket stretches past a
second (reading too high), and during a hitch nothing updated it until the next frame
arrived, so a stale number stayed up. `display.c` now keeps a ring of present timestamps;
the title (and the F2 stats overlay in `menu.cpp`) show **presented frames in the trailing
second**, repainted 4×/s by a small thread so the number falls during hitches instead of
freezing. No pacing behaviour changed — only the display.

### Renderer changes this round

- **Set-0 descriptor cache** (`runtime/nvn_vk_draw.c`, `SSBU_VK_BSET0=0` rollback): mirrors
  set 1's per-slot `g_tset` cache for buffer sets. Same layout + same buffer writes in the
  same command buffer reuses the set (bind only) instead of allocate + build + driver update.
  Full write-list compare; a cached set is never re-updated. Measured (DRAWPROF, same code,
  cache on vs `SSBU_VK_BSET0=0`): set-0 alloc+build+send **0.60 → 0.51 µs/draw**, i.e. ~35%
  of draws hit. `game_20261214_004205.log` (on) vs `game_20261214_004450.log` (off).
- **Compute-buffer search cache** (`SSBU_VK_LIVEIDX=0` also disables it): `cb_inside` /
  `cb_overlap` answers cached per live-set generation. Entries walked per draw fell from
  ~149 to ~50 in the comparable windows. (`game_20261214_003654.log` vs Dec-13 baselines.)
- **No memset of ~194 descriptor writes per draw** — each used entry is fully initialised.
- Presence-toggle fixes above (`SSBU_VK_IMGLOG`, `SSBU_GLSTATS`, `TOMO_PREPPROF` honour `=0`).

### Validation (150 s, pristine save, `SSBU_RENDERER=vk`, machine idle)

- Clean exits (code 0) on every run; **zero** `imglog:` lines with the fixed toggles.
- Uninstrumented matched windows (new config vs `DEFER_MUT=0/LIVEIDX=0/BXSKIP=0` control,
  `game_20261214_003115.log` vs `game_20261214_003356.log`): within noise where the scenes
  still matched (frames 900–1500: ~5.0 µs/draw prep both sides); beyond that the attract-mode
  scenes diverge between runs, so those windows are not comparable — per-draw prep and the
  DRAWPROF buckets are the usable signal.
- DRAWPROF totals on current code: ~5.0–5.2 µs/draw steady (vs ~6.7–7.0 µs/draw in the
  Dec-13 pre-optimization instrumented baseline; the instrumented total still overstates
  the uninstrumented ~5 µs/draw). Largest remaining buckets: buffers (`ring_put` look-ups
  ~0.4 + copies ~0.4 µs/draw, 8.7 ranges/draw), descriptors ~0.9, textures ~0.8, pass ~0.5.
- Note: the `inside:` sub-bucket line suffers nested-timer attribution (e.g. it credits
  `bx_scan` ~1.5 µs while bx_scan ran 0.0 stages/draw). Trust the part totals
  (`us per draw: stages/textures/buffers/...`), not the sub-split.

### Still open

- Steady Vulkan is ~25–40 fps on the busy island vs OpenGL's 53–58 at the same draw counts;
  the gap is CPU-in-preparation (~5 vs ~1.5–2.2 µs/draw). Next targets by bucket: `ring_put`
  (fewer ranges per draw, or cheaper keep-validation — the write-watch logic itself is
  correctness-sensitive, do not shortcut it), set-1 make cost, texture resolves.
  Push descriptors remain blocked on splitting the universal layout (see plan doc).
- A 60 fps cap means "tenfold" from a 5 fps load-window reading was never available;
  steady-state gains must come from per-draw CPU cuts like the above.

## 2026-12-14 overhaul (submission splitting, cb_assemble, bx_scan memo)

Baseline profile (`game_20261214_005723.log`): Vulkan busy frames are CPU-bound in draw
preparation (~5 us/draw x ~4,000 draws); GPU work itself is only ~6-8 ms/frame. The old
"wait for GPU" was pipeline starvation behind prep.

- **Submission splitting, default 250** (`VK_SPLIT_DEFAULT`, `SSBU_VK_SPLIT=0` rollback;
  `game_20261214_014039.log`): wait-for-GPU 12.59 ms -> 3.45 ms/frame busy (2.4-2.8 ms in
  later runs). Splits in `pass_begin` at pass boundaries only.
- **`cb_assemble` merged scan kept** (`SSBU_VK_CBASM2`, `=0` rollback; same-code A/B
  `game_20261214_111247.log` ON vs `game_20261214_111523.log` OFF): assemble 1.00 -> 0.39
  us/draw, buffers bucket 3.25 -> 2.52 us/draw (−0.73 combined with the bounded
  kept-range search, `SSBU_VK_CBKEPTRANGE`). On the island assemble never succeeds
  (ok = 0.00/draw); the merged scan skips the wasted ring copy when no overlap is found.
- **Sorted kept-buffer index kept** (`SSBU_VK_CBKEPTIDX`): kept-scan iterations
  317/draw -> ~0, pre-ring −0.46 us/draw (A/B `game_20261214_020604.log` vs `..._020840.log`).
- **Ringq snap+keep cache reverted**: validation cost ≈ half a query, miss path dominates.
  Kept from that batch: fused `ww_chunk_mark_trusted` in `nvn_gl.c` (behavior-identical).
- **`bx_scan` write-watch memo kept** (`SSBU_VK_BXWW`, `=0` rollback to gen-only):
  `bx_scan` costs ~50-300 us/call at 0.002-0.014 calls/draw (~0.4-0.5 us/draw); the old
  memo keyed on `R.gen` missed 100% of calls (ranges matched, gen never did).
  Validation now also requires the ranges' write-watch stamps unchanged
  (`nvn_front_range_keep`), no bindless-table insert since the scan
  (`nvn_front_bl_ins_seq`, bumped in `bl_note`), and no eviction rebuild
  (`nvn_front_bl_evict_gen`). Stamps/sequence are captured before the scan.
  Measured (profiled runs `game_20261214_120806.log` ON vs `..._121042.log` OFF — scenes
  diverge between runs, so compare hit rates, not raw totals): ~10-30% of calls hit
  (`wwhit` 0.0003/draw vs 0.0029 calls/draw in the ON run); the rest mostly fail on
  inserts — ~13-400 new bindless pairs are registered between repeats of the same
  stage+ranges (a bloom-filter-of-scanned-words variant was tried and dropped: ~20%
  hits for ~6 us of validation per call plus bloom-build cost on every miss, not
  clearly better). `bl_scan` itself (linear dedupe + `bl_find` probe per word,
  ~5,000-14,000 words/call) remains the cost on misses. Net effect ~0.05-0.15 us/draw.
- Texture resolves: `vt_get` on the miss path is mostly real texture
  creation/re-upload work, not the write-watch walk (`SSBU_TEXPROF`: ww-walk
  ~0.03 us/draw, syscall path ~20 calls/block; `game_20261214_112534.log`).
- Current part medians (instrumented, `game_20261214_120806.log`): stages 0.07,
  textures 1.51, buffers 2.42, pass+pipe 0.59, vertex input 0.23, descriptors 0.83,
  push 0.03, all 5.81 us/draw (down from ~6.5-7.0 at overhaul start).
  Descriptors are mostly driver alloc/update/bind on set-cache misses and look
  near-irreducible without the blocked push-descriptor rework.

### Newest uninstrumented capture (2026-12-14)

`game_20261214_121352.log`: clean 150 s run, pristine save, exit 0, machine idle
verified (no stray git maintenance — GitHub Desktop's auto-fetch repack ate all
cores earlier the same day and contaminated one run, `game_20261214_114056.log`,
discarded). Default config (split 250, bxww on), no DRAWPROF.

Steady-state busy-island windows (start frame >= 2000, >= 2,000 draws/frame;
load-hitch windows excluded): **35.6-48.1 fps at 2,347-3,809 draws/frame**
(8 windows, median 44.6 fps @ 2,486 draws; worst 35.6 fps @ 3,790 draws,
frames 5100-5400; near 3,000 draws: 42.1 fps). The load window
(frames 900-1800, up to 5,544 draws/frame at 18.9-31.3 fps, shader/texture
compilation) is excluded as before. At the island's busiest steady draw counts
(~3,800) Vulkan is at ~36-39 fps vs OpenGL's ~53-58 at similar counts — still
far from 60 fps at 3,000+ draws/frame (needs prep ≲2-3 us/draw; currently ~5.8).

### 2026-12-14 CPU batch: bounded cb_assemble, bindless bloom, bind skips

Same-binary A/B pair (profiled, pristine saves, idle machine):
`game_20261214_125749.log` (all on) vs `game_20261214_130050.log`
(`SSBU_VK_CBASMBOUND=0 SSBU_VK_BLBLOOM=0`). Scenes still diverge between runs, so
the segment counters below are the evidence, not the raw fps or part totals.

- Bounded `cb_assemble` collect (`SSBU_VK_CBASMBOUND=0` rollback): the first scan
  walks the live index (state 1) and the frozen sorted kept window (binary search +
  reach prefix) instead of every slot, gated on no pending buffers and on the
  kept index still being the frozen one (`g_cb_epoch` unchanged since the freeze).
  A frozen slot that `cb_new` reuses at a new address is unindexed there
  (`cb_kept_unindex`), so the sorted order its searches rely on always holds; this
  also removes the same stale-order hazard for the older `cb_kept_range` /
  kept-lookup walks. An earlier whole-batch poison flag was measured engaging on
  only 0.07 of 3.7 calls/draw (the first dispatch of nearly every batch reuses a
  frozen slot) and was replaced by the unindexing. Loop1 (the collect):
  **0.35 -> 0.10 us/draw (90 -> 28 ns/call)**, buffers part median 2.30 -> 2.07.
  Avg live entries at bounded calls: 2.1.
- Bloom prefilter for `nvn_front_bl_scan` (`SSBU_VK_BLBLOOM=0` rollback): a 4M-bit
  bloom filter of the bindless table (bits set under the exclusive lock in
  `bl_note`, rebuilt in `bl_evict`) rejects ~99.8% of scanned words before the
  `bl_find` probe; membership stays exact. `bl_scan`: **0.35 -> 0.11 us/draw** in
  the A/B scenes (~14 -> ~3 ns/word; scenes differ in calls/draw, 0.0025 vs 0.0043).
- Per-pass pipeline-target cache: `pass_begin` computes the `PKey` target formats
  once (from the same target refs it just `vt_get`s); `pkey_targets` serves the
  pass from the cache. Invalidated by `pass_end` and by target rebinding (which
  ends the pass first).
- Repeat-bind skips (under `SSBU_VK_FASTDRAW`): identical vertex-input
  descriptions/buffers and an unchanged set-0 set in the same command buffer and
  recording epoch are not sent again. Invalidated by pass end, command-buffer
  changes, push-descriptor draws, and the internal draws (stencil clear, menu).
- Versioned `c2` uploads: `R.c2[s]` writers (SETUNIFORM texture sizes, `bx_scan`
  candidates) bump a per-stage version only on a real change, so `c2_ring` need
  not memcmp 1408 bytes at every draw (mismatch still falls back to the memcmp).
- Sampler memo 4,096 -> 16,384 and CB search caches 256 -> 1,024 entries
  (direct-mapped, fully revalidated entries; fewer collisions only).
- Current part medians (instrumented, `game_20261214_125749.log`): stages 0.07,
  textures 1.10, buffers 2.07, pass+pipe 0.49, vertex input 0.19, descriptors 0.70,
  push 0.03, all 4.85 us/draw (down from 5.81 in `game_20261214_120806.log`).
  Textures still spike on real `vt_get` creation on resolve misses (segment:
  vt_get 0.46-0.90 us/draw); set 0 is allocated/updated per draw (push descriptors
  remain blocked by the 66-binding universal layout); ring_put remains ~0.65
  us/draw of probe+copy+timers.

### Newest uninstrumented capture (2026-12-14, CPU batch)

`game_20261214_130455.log`: clean 150 s run, pristine save, exit 0, machine idle
verified, no DRAWPROF.

Steady-state busy-island windows (start frame >= 2000, >= 2,000 draws/frame):
**34.5-51.1 fps at 2,128-3,562 draws/frame** (10 windows, median 41.6 fps @ 2,746
draws; worst 34.5 fps @ 3,562 draws; near 3,000 draws: 38.5-42.2 fps). The ranges
overlap the previous capture (35.6-48.1 fps) - run-to-run scene variance is larger
than this batch's ~0.5 us/draw of segment-validated savings at these draw counts,
so the A/B segments above are the evidence for the batch, not the fps ranges.
Busy-scene Vulkan is still not at 60 fps: at ~3,000 draws/frame, preparation alone
is ~15 ms of the 16.7 ms frame budget. Remaining targets are the structural ones
above (set-0 allocation/push descriptors, texture-resolve creation cost, ring_put).

### 2026-12-14 universal descriptor-set recycling

Same-binary A/B pair (profiled, pristine saves, idle machine):
`game_20261214_141026.log` (recycling on) vs `game_20261214_141308.log`
(`SSBU_VK_SETRECYCLE=0`). The scenes still diverge, so the segment counter is
the evidence, not the raw part totals.

- Universal-layout descriptor sets are kept in per-slot, per-layout bins. At
  `cmd_begin`, after that slot's fence has been waited, the bin's head is reset;
  `set_alloc()` hands out those sets again instead of allocating a new set from
  a freshly reset descriptor pool. No set can be rewritten while a submitted
  command buffer using it is still pending.
- Exact, small descriptor pools were rejected by the NVIDIA driver with
  `VK_ERROR_OUT_OF_POOL_MEMORY` (even 1 set with the exact 66 storage
  descriptors), so the pools keep the previously proven generous sizes. After
  warm-up there are no per-draw `vkAllocateDescriptorSets` calls: 0.5-1.1
  recycled sets/draw in the profiled runs, 57-59 allocations/frame instead of
  800-1,600 in the clean run.
- Set-0 allocate sub-segment: **0.15 us/draw on** vs **0.24-0.25 us/draw off**
  (about −0.1 us/draw). Part medians are scene-confounded (all 5.22 on vs
  5.23 off), so no whole-frame gain is claimed from the fps captures.
- Rollback: `SSBU_VK_SETRECYCLE=0` restores per-frame allocation and pool
  resets.

### Newest uninstrumented capture (2026-12-14, descriptor recycling)

`game_20261214_141621.log`: clean 150 s run, pristine save, exit 0, machine idle
verified, no DRAWPROF.

Steady-state busy-island windows (start frame >= 2000, >= 2,000 draws/frame):
**36.2-39.8 fps at 2,252-2,752 draws/frame** (3 windows, median 39.8 fps @
2,385 draws; near 3,000 draws: one window at 39.8 fps). The scene is lighter
than the previous capture, so these ranges are not directly comparable; the
same-binary set-0 allocate counter above is the evidence for this batch.
Busy-scene Vulkan is still not at 60 fps: preparation remains ~5.0-5.2
us/draw instrumented at these draw counts.

## 2026-12-14 — OpenGL submit-path cuts (handle memo, texture table, arena front-cache)

Diagnosis (`game_20261214_144602.log`, profiled): at ~5,000 draws/frame the render thread spends
~11 ms/frame in `draw_prepare` (ssbo+constant-buffer binds ~4.3 ms, vertex buffers ~3.3 ms), yet the
frame is ~31 ms because the guest's SyncWait spin (`wait-other` ~14 ms) and the host's adaptive
interval-2 pacing dominate — busy OpenGL is wait-bound, not prep-bound. The cuts below attack the
prep segments that repeat identical work across batches; they are worth ~0.5–1 ms/frame at 5,000
draws and do not change the wait-bound whole-frame result. All are in `runtime/nvn_gl.c`, default on,
each with a same-binary rollback:

- **Cross-batch texture-handle memo** (`TOMO_HMEMO`: 1 default, 2 = batch-only as before, 0 = off):
  `resolve_handle_memo` keeps its answer across batches (16384 slots). A hit still marks the texture
  bound this frame (`last_bind`) and syncs it on its first bind of a batch (`checked != g_serial`);
  a texture whose GL object is gone misses and resolves again, as do dummy-handle entries.
- **Texture-table upload only on change** (`TOMO_TEXDIRTY=0` = old always-dirty): `OP_TEXTURES` sets
  `tex_dirty[stage]` only when a resolved handle or the stored dims actually differ.
- **Stamp-validated arena front-cache** (`TOMO_AFRONT`: 1 default, 2 = arena-generation equality as
  before, 0 = off; table 1024 → 8192): within a batch an entry holds while none of our writes
  (the emu ring behind `ww_note`) touched the range; across batches it holds while the range was
  kept-trusted at the fill and its pages' newest write stamp has not passed the fill's.
- **Dirty-range scan in the GL bind flush** (rolled into the `bind-flush` PP8 sub-scope used to
  measure it, ~0.05 µs/draw): `gs_bind_dirty` scans only the span marked dirty during the batch.

Same-binary A/B (profiled, matched ~5,200-draw windows; OFF = all three rollbacks above):

- `prep` 2.17 vs 2.29 µs/draw at 900..1200 (−5%); flat at 1200..1500 (2.18 vs 2.16, scene-confounded).
- `vertex-buffers` segment down in every matched window: 0.73 vs 0.86 µs/draw (−15%) at 900..1200,
  0.66 vs 0.72 (−9%) at 1200..1500; −19% over all busy windows aggregated. `arena` bucket −5…−14%.
- `handle` and `ssbo+cbuf` are a wash at matched windows (cross-batch hits mostly replace work the
  batch-local memo already skipped; the ssbo ranges themselves change per draw more often).
- Whole-frame fps is unchanged within noise (busy windows are SyncWait/interval-bound either way).
  0 GL errors, 0 rejected programs, 0 skipped draws in both runs; texture upload counts unchanged.

### Newest uninstrumented capture (2026-12-14, OpenGL cuts in)

`game_20261214_151442.log`: clean 150 s run (only `SSBU_RENDERER=gl`), pristine save, exit 0, no
profiling flags, resolution scale 1.00. Draws/frame from the sparse frame lines (single-frame
samples, no GLSTATS in a clean run).

Steady-state busy-island windows (start frame >= 3000, sampled >= 2,000 draws/frame):
**50.9–56.9 fps at 2,515–3,216 draws/frame** (worst 50.9 fps at 3,149 sampled draws/frame,
frame 4200..4500). Busy OpenGL is still not a flat 60: frames alternate the game's minimum
interval 1 and ≈2 under the host's `frame_rate = auto` fallback, and SyncWait spins while the GPU
finishes the previous interval-2 frame. Menus/boot (~4 draws/frame) run at ≈59 fps in this capture.

## 2026-12-14 — Vulkan cross-batch sampler memo (SSBU_VK_RESMEMO_XB)

Diagnosis (`game_20261214_154610.log`, profiled): 7.2 samplers/draw, 6.8 served by the batch memo —
but `R.gen` bumps at every guest write, so 0.34–0.39 misses/draw remained and each cost ~1.8 µs
(`vt_get`'s first `tex_changed` look dominating). `resolve_sampler`'s memo now also hits across
generations when the entry was stamp-kept at the fill and still validates: same pool Tex/View/
sampler params, same `VTex` (layout transitioned back to the stored sampled one if it moved, as the
miss path does), not a pass target/alias/dirty/decoding, and the texture pages' newest write stamp
has not passed the fill's — the `bx_scan` `SSBU_VK_BXWW` rule for one texture. A fill whose stamp
probe was not trusted yet stores the global stamp counter, which any later-stamped write also
passes. `SSBU_VK_RESMEMO_XB=0` restores generation-only hits; `=2` is the alternating A/B below.
A hit refreshes `gen`, so repeats in the batch take the generation fast path.

Alternating-window A/B (`game_20261214_160300.log`, XB on in even 300-frame windows, off in odd;
145 on-blocks vs 144 off-blocks at frames >= 2000; buffers and descriptors identical between
parities, 2.16 and 0.66 µs/draw, as controls):

- Cross-batch hits **0.36/draw** (cost 0.17 µs/draw); misses fall **0.50 → 0.10/draw**.
- `textures` segment **1.145 → 1.000 µs/draw (−13%)**; total preparation **5.115 → 4.910 µs/draw (−4%)**.
- `vt_get` within misses 0.18 → 0.09 µs/draw. The earlier separate-run A/B (`...155542` / `...155850`)
  was scene-confounded (median 2,900 vs 4,000 draws/frame) and is not used for the verdict.

### Newest uninstrumented capture (2026-12-14, cross-batch memo in)

`game_20261214_160551.log`: clean 150 s run (only `SSBU_RENDERER=vk`), pristine save, exit 0, no
profiling flags, resolution scale 1.00, idle CPU ~7–12% before the run. Steady-state busy windows
(start frame >= 2000, >= 2,000 draws/frame): **30.5–51.5 fps at 2,096–5,164 draws/frame** —
51.5 @ 2,096; 46.6 @ 2,813; 40.1 @ 2,531; 37.9 @ 5,012; 36.4 @ 5,164; worst 30.5 @ 4,038
(draws/frame from the pacelog windows). Menus run at 59.6–60.0 fps. Against the previous capture
(`...141621`, 36.2–39.8 @ 2,252–2,752) the matched ~2,500–2,800-draw windows improve to
40.1–46.6 fps, consistent with the ~4% preparation cut; this capture also reaches heavier
4,000–5,200-draw scenes the old one did not.

## 2026-12-14 — Vulkan kept-fallthrough negative cache (SSBU_VK_CBNEG)

Diagnosis (`game_20261214_170659.log`, profiled, pre-CBNEG binary): buffers was the largest remaining
segment (2.15 µs/draw). Inside it, `buf_ref`'s pre-ring work cost 0.69 µs/draw over 8.53 calls/draw,
and the kept-buffer path alone was called 3.64 times/draw — every call ending in `cb_assemble`
finding nothing to assemble — redoing three walks per repeat (containing search, assemble collect,
`cb_kept_range`), while ring ranges repeat in-batch (7.8 of 9.7 found). `buf_ref_inner` now caches
that fallthrough outcome in an 8192-entry direct-mapped table keyed by `(addr, size, align,
g_cb_epoch, g_cb_landver, g_cb_batch)`: a hit goes straight to `ring_put` (which revalidates the
copy itself). Kept-state transitions bump the versions (`g_cb_landver` at every kept landing/drop,
`g_cb_epoch` at `cb_land`/batch start), fallthroughs that synced live buffers are not stored, and
the live-buffer checks above still run every call, so a dispatch over the range is never hidden.
`SSBU_VK_CBNEG=0` restores the walks; `=2` is the alternating A/B below.

Alternating-window A/B (`game_20261214_171338.log`, on in even 300-frame windows, off in odd;
207 on-blocks vs 174 off-blocks at frames >= 2000; samplers/draw, memo misses, ring ranges,
descriptors and vertex input identical between parities as controls):

- Negative-cache hits **3.79/draw**; `cb_assemble` calls **3.95 → 0.23/draw**; the kept segments
  (kept-lookup + assemble + kept_range) fall **0.36 → 0.03 µs/draw**; pre-ring **0.73 → 0.30 µs/draw**.
- `buffers` segment **2.09 → 1.60 µs/draw (−23%)**; total preparation **5.355 → 4.020 µs/draw (−25%)**,
  including knock-ons in the on windows (fewer landings → fewer `R.gen` bumps: ring bytes copied
  2,875 → 2,341/draw, `textures` 1.21 → 1.08 µs/draw). No errors, no CB-keep anomalies vs the
  pre-cache profile (`...170659`).

### Newest uninstrumented capture (2026-12-14, kept-neg cache in)

`game_20261214_171748.log`: clean 150 s run (only `SSBU_RENDERER=vk`), pristine save, exit 0, no
profiling flags, resolution scale 1.00, idle CPU ~7–11% before the run. Steady-state busy windows
(start frame >= 2000, >= 2,000 draws/frame): **32.5–44.4 fps at 2,040–4,172 draws/frame** —
44.4 @ 2,593; 41.6 @ 2,967; 40.8 @ 2,040; 39.6 @ 2,198; worst 32.5 @ 4,172 (draws/frame from the
pacelog windows). Menus run at 59.8 fps. The clean windows overlap the previous capture
(`...160551`: 46.6 @ 2,813, 30.5 @ 4,038) because the island route is not frame-identical between
runs; the verdict for this change is the same-run A/B above, not the cross-run fps comparison.

## 2026-12-14 — Vulkan GPU ASTC decode (SSBU_VK_GPU_ASTC); scene-load hitch

The rewritten `SSBU_VK_TEXDIAG` (per-format aggregates; the old per-texture table capped at 64 entries and
filled at boot) sized the scene-load hitch in the software-ASTC baseline profile (`game_20261214_173947.log`).
Pipeline holds stayed at 0 and the pipelines/shader-module buckets at 0.00 ms, so this was not shader
compilation on the render thread. It was first-use texture reads: ASTC formats (0x79–0x94, decode 1 on this
GPU because it exposes no ASTC textures) cost **1,131 ms of reads / 809 ms late** in frames 900–1200 and
**1,971 ms / 2,025 ms** in frames 1200–1500 (BC reads in the same intervals: 36 ms and 86 ms). Over the
600–2400 load stretch the at-use upload lines (`nvn_vk_upl`) totalled **4,344 ms**, with 111 frames over
10 ms, 54 over 20 ms, and frame 983 alone at **378 textures / 248.3 ms**. Image makes were comparatively
small (tens of ms per interval).

ASTC formats now take decode class 3 when the GPU has no ASTC textures and `SSBU_VK_GPU_ASTC` is on
(default; `=0` restores the software decoder): `vt_put` copies the ASTC blocks into the stream ring as
before, `acd_add` queues level parts (splitting levels that exceed the 16 MB texel buffer by block rows),
and one `astc_decode_vk.comp` dispatch per flush writes RGBA8 texels that are copied into the image levels.
The queue is flushed at the end of each texture's read in `vt_get2`, as the BC GPU-decode queue is, so the
texels are in place before the sampling draw. 3D ASTC textures keep the software decoder (the shader is 2D).
The shader is the Vulkan port of the OpenGL path's `astc_decode.comp` (bindings 0/1/2, level count as a push
constant), generated by `scripts/gl_shaders.sh` into `runtime/astc_decode_vk_spv.h`.

Validation (`game_20261214_174724.log`, `SSBU_VK_ACD_CHECK=1`): the first **3,000 queued level parts were
compared against `tex_decode_rgba8` — 0 texels differ.** In the GPU-ASTC profile (`game_20261214_175039.log`)
the same ASTC reads fall to **47.0 ms** (frames 900–1200) and **19.6 ms** (1200–1500), and the 600–2400
at-use upload total falls to **225 ms** (2 frames over 10 ms, 1 over 20 ms). The island route is not
frame-aligned between these runs (the GPU-ASTC profile reaches heavy draws roughly 600 frames earlier), so
frame-window FPS is not the verdict; the verdict is the per-format read/late times for the ASTC textures
actually read and the disappearance of the multi-tens-of-ms at-use ASTC frames. Ordinary first-use streaming
can still spike when a scene first touches ~100 MB of textures (the profile's frame 2941: 87 textures,
101.9 MB, 99.1 ms at their use) — that is deswizzle/copy work, not ASTC decode. Steady-state DRAWPROF medians
at frame >= 3000 do not regress (instrumented `all` 3.85 µs/draw in `...175039` vs 4.60 in `...173947`;
routes differ, so this is a no-regression check, not a precise A/B).

### Newest uninstrumented capture (2026-12-14, GPU ASTC in)

`game_20261214_175409.log`: clean 150 s run (only `SSBU_RENDERER=vk`), pristine save, exit 0, no profiling
flags, resolution scale 1.00, idle CPU ~6–12% before the run. Steady-state busy windows (start frame >= 2000,
>= 2,000 draws/frame): **35.9–48.1 fps at 2,696–4,185 draws/frame** — 48.1 @ 2,725; 45.5 @ 2,962; 44.2 @
2,696; 37.6 @ 4,151; worst 35.9 @ 4,185 (draws/frame from the pacelog windows). Menus run at 59.4 fps. Exit
totals: 25,494 textures made ahead (1,594 MB, 1,548 ms, at most 18.0 ms after one present); 118,507 made or
read at their use totalling 2,441 ms; **149,509 ASTC level parts decoded on the GPU in 18,084 dispatches.**
Against the CBNEG capture the matched windows are in the same range or better (~2,700 draws: 44.2–48.1 fps
vs 44.4 @ 2,593; ~4,150 draws: 35.9–37.6 vs 32.5 @ 4,172), but the routes differ, so this is recorded as the
newest headline/no steady-state regression, not a precise fps claim for the change.

## 2026-12-15 — bounded write-watch validation (`SSBU_VK_WWLE`) and push-constants repeat skip (`SSBU_VK_PUSHSKIP`)

Two small preparation cuts, each with an `=0` rollback (exact pre-change behaviour) and an `=2`
same-run alternating-window mode.

- **Bounded stamp validation.** `ring_put`'s kept reuse, the sampler cross-batch memo (XB) hit and the
  `bx_scan` memo asked `nvn_front_range_keep` — the range's newest write stamp — ~2-3 times a draw just to
  compare it against a stamp taken earlier. `nvn_front_range_kept_le` (`runtime/nvn_gl.c`) asks the bounded
  question instead: trusted (identical `ww_chunk_mark_trusted` marking) and newest <= the remembered stamp?
  It skips chunks whose newest stamp fits and stops at the first page past the limit. Because stamps only
  grow, `newest <= stamp` is equality against a `range_keep` result, so every call site keeps its exact
  hit/miss decision. The write-watch region scan also gained a containment-checked last-region hint
  (`ww_region_of`), shared with OpenGL's stamp questions.
- **Push-constants repeat skip.** When the same 16 bytes were already pushed on the same pipeline layout
  into the same command buffer (same `g_cmd_epoch`), the draw does not re-send them. Push state is per
  layout and survives binds and passes; the epoch guards command-buffer reuse, like the existing set-0
  and vertex-input bind skips.

Evidence (`SSBU_VK_DRAWPROF=1`, steady-state blocks from frame 2000, medians over alternating 300-frame
windows; controls — ring ranges/draw, stages, buffers — flat in both runs):

- `game_20261215_072933.log` (WWLE toggling only, push-skip always on; 292 on / 309 off blocks):
  cross-batch validation cost 0.11 vs 0.15 µs/draw, sampler memo hits 0.29 vs 0.33 µs/draw, textures
  0.86 vs 0.90 µs/draw; total preparation 3.91 vs 3.97 µs/draw (median; means within noise).
- `game_20261215_072058.log` (both toggling): push-constants segment 0.02 vs 0.04 µs/draw.
- Pictures: a 150 s `SSBU_VK_BDLOG=1` Vulkan run with both on (`game_20261215_072514.log`) dumped healthy
  full-colour captures (0.00% pure-blue pixels); a 70 s OpenGL smoke (`game_20261215_073320.log`, exercises
  the shared region hint) exited cleanly at normal frame rates. No missing-feature or device errors in
  either.

Honest scope: these are targeted segment cuts (~0.06 µs/draw combined), not a headline change — the
headline busy-island range in the README table is unchanged.

## 2026-12-15 (2) — set-0 cache/write list built from `bufs[]` (`SSBU_VK_BSET0FAST`)

The set-0 (buffers) descriptor path rescanned both stages' `cbufs`/`ssbos` bitfields twice per draw —
once to build the cache key/list, once to build the write list on a miss — although the buffers segment
had just built `bufs[]` in exactly that order. The buffers loop now records each entry's binding in a
parallel `bufs_bind[]`, and both the cache build and the write list iterate `bufs[]` directly
(identical lists, identical binds/updates; `SSBU_VK_BSET0FAST=0` rollback, `=2` in-run A/B).
`SSBU_VK_BSET0` also gained the `=2` alternating mode, which measured the cache itself in the same
session: descriptors 0.81 vs 1.11 µs/draw medians on vs off (`game_20261215_092757.log`; that run's
non-descriptor segments drifted with the scene, so only the descriptor segments are cited).

Evidence (`game_20261215_093211.log`, `SSBU_VK_BSET0FAST=2`, 160 on / 173 off steady-state blocks):
set-0 allocate+probe 0.12 vs 0.20 µs/draw, set-0 build 0.02 vs 0.06, send unchanged 0.29 vs 0.28
(the control: same binds), descriptors total 0.77 vs 0.87 µs/draw; buffers/textures/pass+pipeline
medians and ring counters flat. A `SSBU_VK_BDLOG=1` run with it on (`game_20261215_093524.log`)
dumped healthy full-colour captures (0.00% pure-blue), exit 0. Vulkan-only change; OpenGL untouched.

Noted and rejected the same day: staging the TEX.B bloom filter's three hash tests
(`SSBU_VK_BLBLOOM2`) measured identically (0.15 vs 0.15 µs/draw, `game_20261215_092202.log`) — the
compiler had already deferred the hash computations past the first test. Reverted.

## 2026-12-15 (3) — vertex-input description cache and descriptions-only repeat skip (`SSBU_VK_VIDCACHE`, `SSBU_VK_VIDSPLIT`)

Draw segment 4 rebuilt the vertex-input binding/attribute descriptions every draw (16 format lookups and
memsets), and its repeat-bind skip required the vertex *buffers and offsets* to be identical too — which the
stream ring almost never gives — so `vkCmdSetVertexInputEXT` was re-sent on nearly every layout repeat.
Both halves now skip on exact repeats, with the same guards the old skip used (same command buffer and
recording epoch, no `vi_dirty` disturbance; the only other `vkCmdSetVertexInputEXT` caller, the fullscreen
helper, clears that validity):

- `SSBU_VK_VIDCACHE` (default on, `=0` rollback, `=2` in-run A/B): the last built `bd`/`ad` arrays are cached
  with every input they depend on — `vattr`, the supplied-stream mask, a stride/divisor snapshot, `ints`/`sints`
  — and the stream-to-binding map. A draw with identical inputs reuses the descriptions and only regathers
  `vb`/`vo` from its own ring offsets; any mismatch rebuilds. (The unsupplied-attribute branch is taken
  unconditionally — `vs->dep >> i & 1 || 1` — so the stage is not an input.)
- `SSBU_VK_VIDSPLIT` (default on, `=0` rollback, `=2` in-run A/B): descriptions repeating alone now skip
  `vkCmdSetVertexInputEXT`; the buffers are still bound. The no-`VK_EXT_vertex_input_dynamic_state` path is
  unchanged (it sends no descriptions).

Evidence: `SSBU_VK_VIDCACHE=2` (`game_20261215_094517.log`, 153 on / 163 off steady-state blocks): vertex
input 0.22 vs 0.24 µs/draw medians, paired adjacent-window median −0.02. `SSBU_VK_VIDSPLIT=2` with the
description cache on in both arms (`game_20261215_095005.log`): 0.20 vs 0.22 medians, paired median −0.02
(mean −0.004) — the driver call itself is cheap, so the combined saving is ~0.04 µs/draw of the segment and
total preparation stays within noise. A `SSBU_VK_BDLOG=1` run with both on (`game_20261215_095327.log`)
dumped healthy full-colour captures (0.00% pure-blue), exit 0, no missing-feature lines; an OpenGL smoke
run was clean (the change is in the Vulkan draw file only).

Also tested and rejected the same day: a 4-entry MRU front-cache for `ring_put`'s hash probe
(`SSBU_VK_RINGMRU`), validated exactly like the existing `arlast` fast path. It engaged (0.88 hits/draw vs
0.00 off) but the paired adjacent-window delta on `ring_put` whole was +0.035 µs/draw median against a
+0.088 µs/draw spurious delta in a control run where the ring was not toggled at all
(`game_20261215_094010.log`) — probe savings at or below scene-drift noise. Reverted.

## 2026-12-15 (4) — pass-begin attribution: mostly the driver, no safe cut found

`pass begin` read 0.35–0.45 µs/draw in earlier profiles, so `pass_begin` gained `DRAWPROF` sub-timers
(only run on draws that actually begin a pass; a local clock, so the per-draw segment is undisturbed and
the cost with `SSBU_VK_DRAWPROF` off is a few branches per pass). One run
(`game_20261215_102737.log`, 461 steady-state blocks) attributes it:

- passes begun: ~0.10–0.14 per draw (≈300–420 passes/frame at ~3,000 draws — the game switches targets
  that often; pass boundaries may not be changed), ~2.3 µs per pass on the draw-measured segment;
- of the sub-segments (which also count the two non-draw `pass_begin` callers, so they sum above the
  draw-only segment): the begin-rendering block 0.13–0.15 µs/draw, the pre-loop (`target_layers_of_pure`
  plus the first `cmd_begin`) 0.07, `vt_get` per target 0.06, layout+view 0.05, alias/rt notes 0.02,
  the flash-detector/log checks 0.01.

The begin block is `vkCmdBeginRendering` itself — its host tail (`pkey_targets_of`) is trivial — so the
largest slice is driver work inherent to the pass count. The host slices around it are each ≤0.07 µs/draw,
and the pre-loop's `eview_of` runs sit next to the layered-pass logic behind the blue-mask fix; shaving
them was judged not worth the correctness risk for at most ~0.03 µs/draw. No code change beyond the
timers; the segment is left as measured, for whenever pass-count economics change.

## 2026-12-15 (5) — stream-ring attribution: copies are data, the rest was profiler overhead

`ring_put` whole read 0.70–0.89 µs/draw and was the obvious next target after the MRU front-cache was
rejected (above). The same run's counters (`game_20261215_102737.log`, late blocks): 9.8–10.0 ranges/draw,
8.6–8.8 found in the batch cache, 0.8 kept across batches, ~0.4 actually copied, 2.6 KB/draw copied;
look-ups 0.15 µs/draw, copies 0.12–0.22. Two facts deflate the headline: `ring_put` takes 2–4 `tk()` calls
per invocation (9.8/draw × ~3 × 11.6 ns ≈ 0.3 µs/draw of pure profiler overhead, visible as the gap
between the whole counter and look-ups+copies), and the copies that remain are real bytes — ~6.6 KB each
at memcpy speeds. The probe hit is already one 48-byte entry at probe 0 for most ranges, which is why
the MRU front-cache measured nothing: there is no cheaper exact lookup to front it with. `buf_ref`'s
pre-ring remainder (0.29 measured vs ~0.09 attributed) is the same `tk()` effect across its sub-timers;
the path itself already has the bounds gate, the kept index binary search and the negative cache.
Verdict: the buffers segment is at diminishing returns for exact-repeat tricks; what remains is data
copying and one cache line per range, both inherent. No code change.

## 2026-12-15 (6) — bindless-scan id-bounds prefilter (`SSBU_VK_BLID`); blocked bloom tried and dropped

`bx_scan`'s `bl_scan` segment read 0.15 µs/draw (median) at only ~0.006 calls/draw — each call scans
thousands of constant-buffer words against the bindless bloom filter (three random accesses into 512 KB
per word). A handle is `tex id | sampler id << 20`, so `nvn_front_bl_scan` now maintains the table's exact
max tex/sampler id (updated at the only two table writers, `bl_note`'s insert and `bl_evict`'s compaction,
read under the shared lock with the table it scans) and rejects out-of-bounds words with two compares
before the bloom test. Bounds on the island: tex ≤ 33023, sampler ≤ ~545; ~30% of scanned words are
rejected. Membership stays exact — in-bounds words still go through the bloom and `bl_find`.

Same-run A/B (`SSBU_VK_BLID=2`, per-word cost from the segment total over words scanned):
`game_20261215_112107.log` 3.49 → 3.13 ns/word (−10%, block medians 4.53 → 4.18);
`game_20261215_113047.log` 5.48 → 4.49 ns/word (−18%). Absolute per-word cost drifted ~50% between the two
runs (words/call ~18k vs ~8–14k — different scene mix), which is why the within-run ratio is the evidence:
a ~0.02–0.04 µs/draw segment win. A blocked-bloom variant (all three probes in one 64-byte block, one
cache line per word) was tried the same day; its expected effect was smaller than that cross-run drift, so
it was inconclusive and reverted — the bloom layout is unchanged. Validation: BDLOG run
`game_20261215_113436.log` fresh `bd_3574.bmp`/`in5390_0.bmp` mean (182.4, 158.2, 90.5), 0.00% pure-blue;
GL smoke `game_20261215_113901.log` exit 0, no GL errors.

## 2026-12-15 (7) — README playtest re-measure (Vulkan): whole-frame fps lower than Dec 14, cause is scene/machine variance, not the Dec 15 cuts

Per `PLAYTEST.md`, two uninstrumented Vulkan runs on pristine save copies (240 s each, exit 0, no builds
running; desktop background load ~18–24% total CPU sampled between runs), steady-state windows from frame
3000 (load hitch excluded). These replace the README Vulkan row (the OpenGL row is unchanged — not
re-measured, and the Dec 15 cuts are Vulkan-only):

`game_20261215_114845.log` (7644 frames presented): 3000..3300 33.6 fps @2654 draws, 3300..3600 35.9
@1924, 3600..3900 37.8 @2124, 3900..4200 30.9 @4284, 4200..4500 30.7 @4465, 4500..4800 30.9 @4106,
4800..5100 34.4 @2600, 5100..5400 35.4 @1618, 5400..5700 29.2 @1895, 5700..6000 33.9 @2373, 6000..6300
35.4 @2719, 6300..6600 31.3 @3644, 6600..6900 33.0 @3176, 6900..7200 38.3 @2824, 7200..7500 36.2 @2748.
Range 29.2–38.3 fps at 1,618–4,465 draws/frame.

`game_20261215_115516.log` (7647 frames): 3000..3300 36.9 @3563, 3300..3600 35.6 @3507, 3600..3900 36.4
@2331, 3900..4200 36.7 @1689, 4200..4500 29.4 @3240, 4500..4800 28.7 @3888, 4800..5100 34.2 @2445,
5100..5400 31.3 @2803, 5400..5700 34.7 @2756, 5700..6000 36.0 @2737, 6000..6300 43.9 @1000, 6300..6600
43.5 @680, 6600..6900 43.1 @671, 6900..7200 28.7 @4113, 7200..7500 29.1 @4090. Busy (≥1,600 draws)
28.7–36.9 fps; the 671–1,000-draw windows reach 43.1–43.9.

Both runs are slower whole-frame than the Dec 14 capture at matched draw counts (44.2 fps @2,696,
48.1 @2,725, 35.9–37.6 @~4,150 in `game_20261214_175409.log`; today 33.6–38.3 @~2,650–2,825, ~29–31
@~3,900–4,465). To check for a regression from the Dec 15 cuts, a third run with all of them off
(`SSBU_VK_WWLE=0 SSBU_VK_PUSHSKIP=0 SSBU_VK_BSET0FAST=0 SSBU_VK_VIDCACHE=0 SSBU_VK_VIDSPLIT=0
SSBU_VK_BLID=0`, `game_20261215_120012.log`, 8307 frames) gave the same whole-frame picture (32.8 fps
@2,607 draws; busy windows 27.0–39.1). Uninstrumented draw preparation at ~2,700 draws: 3.02–3.24
µs/draw with the cuts on (8.27–9.08 ms/frame) vs 3.40 µs/draw all-off (8.87 ms) — the cuts still help the
segment they target; the whole-frame difference vs Dec 14 sits in the non-replay part of the frame
(frame time 28–34 ms vs replay+wait+present ~17–20 ms) and in scene mix (26–28 dispatches/frame today
vs 21–23 in the Dec 14 capture at similar draws). One earlier attempt this day (`game_20261215_112557.log`,
instrumented) never left the menus and was not quoted, per the playtest rule.

## 2026-12-15 (8) — STXR watcher gate + lock-free sync-object look-up default + Vulkan set-1 key/bind cuts: instrumented validation smoke (not README-quotable)

Validation run for the #65 perf follow-up and the two Dec 15 draw-prep cuts:
`build/work/run_watchgate_vk.log`, minimized Vulkan, `SSBU_VK_DRAWPROF=1`,
`SSBU_VK_GPUTIME=1`, `SSBU_HITCH=20`, 300 guest-second limit. It presented 1,580
frames and shut down clean (0 Vulkan call failures) with no `HOST EXCEPTION`,
`guest_trap`, or `STXR failing` lines. First present at 21.63 s; first battle
frame 237. Per `PLAYTEST.md` this does **not** update the README: it is
instrumented (DRAWPROF adds ~1.7-2.0 us/draw, see Caveats) and it is an auto
battle, not a pristine busy-island steady-state window from frame 3000.

DRAWPROF medians over windows at frame >= 300 (228 windows): all 4.03 us/draw
(range 3.36-6.65), buffers 1.77, textures 0.75, descriptors 0.56,
pass+pipeline 0.51. The earlier same-style profile (`run_vkprof.log`, frame
>= 300, 32 windows, before these cuts) read all 5.49 med (4.71-7.12), buffers
2.68, textures 0.87, descriptors 0.93, pass+pipeline 0.63. Treat this as an
instrumented before/after signal only — window counts and scene drift differ —
and confirm with an uninstrumented matched island run before quoting fps.

## 2026-12-15 (9) — HEAD uninstrumented capture after the watcher gate: averages above 30 everywhere, spikes remain

Clean 240 s Vulkan run at HEAD (`7ae1d44`): `game_20261215_175146.log`, pristine save copy,
`SSBU_RENDERER=vk` only (no DRAWPROF), exit 0, 9,666 frames presented, 0 Vulkan call failures, machine idle.
Steady-state windows from frame 3000 (22 windows): **37.6-48.6 fps at 1,050-4,208 draws/frame** — worst
37.6 fps @ 3,714 draws (frames 7200-7500), 38.1 @ 3,818, 38.6-40.5 @ ~4,200, 42-48 @ ~1,800-3,600. Every
busy window now averages above 30 fps, a clear step up from the pre-gate captures in entry (7)
(28.7-38.3 fps). Batch replay is 10.5-14.9 ms/frame with draw preparation 4.9-8.1 ms (1.7-4.7 us/draw,
scene dependent) and wait-for-GPU 1.3-2.9 ms.

Honest caveat: the 1% lows are still 11.4-37.6 fps and p99 reaches 87 ms (window 6600-6900, max 161 ms),
so this is **not** yet a stable 30 fps at all times. The every-300-frames report block in the present job
costs 6-10 ms on that one frame (front-end frame end ~2.3-3.5 ms + reports/look-ahead ~3-6.5 ms), and the
look-ahead scan read 5,096 ms in all over the run (~0.5 ms/frame) while sending only 129 draws ahead with
0 holds — both are candidates for the next cut, but neither explains the 50-160 ms outlier frames; a
`TOMO_BATCHLOG=1` + `SSBU_HITCH` diagnostic run is the next step before coding.

## 2026-12-15 (10) — invalidate gate + live ultrawide fit: steady windows 43.9-50.9 fps, one hitchy window remains

Clean 240 s Vulkan run, visible window: `game_20261215_204913.log`, pristine save copy, `SSBU_RENDERER=vk`
(no DRAWPROF), exit 0, 10,270 frames presented, 0 Vulkan call failures, machine idle. Since entry (9) the
texture-invalidate gate landed (synchronous `gl_run` only on GPU-written overlap or an exact compute-buffer
overlap; the unconditional invalidate had cost up to 166 ms stalls in the diagnostic capture), and this run
also carries live ultrawide fit: borderless on the 3440x1440 monitor with `widescreen = auto`, the
screen-sized targets are widened 1.344x (2.389:1) to fill the monitor.

Steady-state windows from frame 3000 (24 windows): **43.9-50.9 fps at 738-3,974 draws/frame**. The busiest
windows average 45.7 fps @ 3,974 draws (frames 7200-7500), 46.5 @ 3,968, 47.9 @ 3,013 and 47.3 @ 3,012;
every steady window averages above 30 fps, up from entry (9)'s 37.6-48.6. Batch replay is 8.9-13.3 ms/frame
with draw preparation 4.0-7.2 ms and wait-for-GPU 0.8-3.3 ms.

Honest caveat: window 6900-7200 still hitches badly (p99 97.06 ms, max 158.79 ms, 1% low 10.3 fps, though
its average is 43.9 fps); outside it the steady windows' p99 is mostly 24-37 ms with 1% lows of 26-42 fps.
So this is **not** yet a stable 30 fps at all times — the remaining hitch class needs a fresh stack capture
before further cuts. Live window stretching itself was validated separately the same day (scripted
grow/shrink/regrow sequences on both back ends: the picture refits undistorted at each settled size, targets
are remade only after the drag ends, with the previous picture carried into the remade targets).

## 2026-12-16 (11) — Vulkan shader parity + retire gate: steady windows 50.3–60.0 fps, worst p99 35.11 ms

Clean 240 s Vulkan run, visible window: `game_20261216_002907.log`, pristine save copy, `SSBU_RENDERER=vk`
(no DRAWPROF), exit 0, 11,995 frames presented, 0 Vulkan call failures, 0 host exceptions, machine idle.
Since entry (10): invariant+precise `gl_Position` and zero-initialised `gl_ClipDistance` are now the
Vulkan defaults (`MX_VK_VERSION` 14; `SSBU_VK_INVARIANT=0` / `SSBU_VK_CLIP=0` restore the old text), and
`nvnBufferFinalize` retire is gated on a compute-buffer overlap like the invalidate gate
(`TOMO_VK_RETIRE_GATE=0` restores always-run). The `TOMO_VK_INVAL_DEFER=1` invalidate-defer toggle and the
`TOMO_SYNCLOG` long-fence-wait log are present but were **not** used in this run (default synchronous
invalidate retained). Borderless on the 3440x1440 monitor with `widescreen = auto`, targets widened
1.344x (2.389:1) to fill the monitor, same as entry (10).

Steady-state windows from frame 3000 (29 windows): **50.3–60.0 fps at 753–4,620 draws/frame**. The busiest
windows average 53.4 fps @ 4,619 draws (frames 5700–6000), 54.4 @ 4,620, and 52.0 @ 4,075; the worst steady
average is 50.3 fps @ 3,658 draws (frames 4200–4500). Every steady window clears 30 fps on average by a
wide margin, up from entry (10)'s 43.9–50.9 fps. Batch replay is 8.66–12.57 ms/frame with draw
preparation 3.95–7.11 ms and wait-for-GPU 0.62–3.13 ms.

Tail improvement is the headline: the worst steady window's p99 is **35.11 ms** with a **28.5 fps 1% low**
(frames 6600–6900), and every other steady window's 1% low is ≥29.3 fps — against entry (10)'s worst
window at p99 97.06 ms / 1% low 10.3 fps. So this is materially closer to a stable 30 fps, but the worst
1% low still dips just below 30, so it is not yet a guaranteed stable 30 at all times. Honest caveats:
the island route diverged from entry (10) (this run reaches 4,620 draws/frame vs 3,974 previously), so
the ranges are not a frame-matched A/B; that the busiest windows here are nonetheless faster than entry
(10)'s busiest is the encouraging signal, not a precise per-commit attribution. Two single-frame spikes
remain visible in the maxima (121.26 ms in frames 6300–6600, 136.99 ms in frames 9900–10200) without
moving those windows' p99/1% lows much. The `TOMO_VK_INVAL_DEFER=1` A/B and a fresh `SSBU_HITCH` capture
on this build are the next steps before claiming the remaining tail's cause.

## 2026-12-16 (12) — SSBO barrier fixes: busier route reached (5,226 draws), ranges not comparable to (11)

Clean 240 s Vulkan run, visible window: `game_20261216_011248.log`, pristine save copy, `SSBU_RENDERER=vk`
(no DRAWPROF), exit 0, 10,743 frames presented, 0 Vulkan call failures, 0 host exceptions. Since entry
(11): the post-dispatch barrier covers `UNIFORM_READ`/`INDIRECT_COMMAND_READ` like OpenGL's, and
graphics-stage SSBO writes (671 fragment variants in the prepared cache; program #9303 slot 0, 23,232
bytes, confirmed firing in this run's log) bind kept compute buffers so their writes land in guest memory
instead of a discarded ring copy (`SSBU_VK_FSW=0` rollback). Borderless 3440x1440, targets widened
1.344x, same as (10)/(11).

Steady-state windows from frame 3000 (25 windows): **30.9–59.3 fps at 780–5,226 draws/frame**. Windows
before frame 9000 average 43.4–59.3 fps; frames 9000–10500 reach a busier segment (3,252–5,226
draws/frame) averaging 30.9–39.2 fps. Batch replay is 9.21–21.73 ms/frame with draw preparation
4.15–13.77 ms and wait-for-GPU 0.64–2.3 ms. Worst steady p99 is 57.52 ms (frames 9300–9600, 1% low
17.4 fps); a 314.31 ms single-frame maximum appears in frames 8700–9000 without moving that window's
p99 (53.72 ms) beyond the same class.

Honest caveats, stronger than usual: the route diverged further than in (11) — this run's busiest
segment (5,226 draws/frame) is heavier than anything in (11) (max 4,620), and at matched draw counts
the fps differ (35.6 fps @ 4,554 draws here vs 53.4 @ 4,619 in (11)), so scene composition, not draw
count, drives the difference. Per-draw preparation in the busiest windows is unchanged (~2.5 µs/draw
here vs ~2.53 µs/draw in (11)'s window 3000), and no `cb_sync` stall signature appears, so there is no
evidence the SSBO fixes cost performance; equally, two non-matched routes cannot prove they are free.
The (11) numbers (50.3–60.0 fps, worst p99 35.11 ms) remain the better segment's record; this entry's
heavier segment is why the README headline now quotes the wider, worse range. A matched-route A/B
(`SSBU_VK_FSW=0`) is the only clean way to price the SSBO change, and route divergence makes even that
approximate — per-draw preparation is the usable metric.

Remaining queued work: the `TOMO_VK_INVAL_DEFER=1` visible A/B (audit verdict: host-mediated reads are
FIFO-safe after a posted invalidate; lifted guest direct reads and guest-thread `snap_fill` copies are
the residual race, so the default stays synchronous pending island+menus+Edit Mii ordering evidence);
and audit candidate #3 for shadow-edge flicker — VK maps sampler wrap 0 to clamp-to-edge and has no
shadow-compare forcing where GL returns a defined depth/border (`nvn_vk_draw.c:1730-1732,1757` vs
`nvn_gl.c:1915,1955-1957`), so outside-frustum shadow taps may read edge depth in Vulkan.

## 2026-12-16 (13) — Vulkan sampler parity: averages up at the busiest draws, two hitchy windows remain; invalidate-defer A/B verdict

Clean 240 s Vulkan run, visible window: `game_20261216_013503.log`, pristine save copy, `SSBU_RENDERER=vk`
(no DRAWPROF), exit 0, 9,921 frames presented, 0 Vulkan call failures, 0 host exceptions. Since entry (12):
Vulkan sampler parity (`3af40b7`) — NVN wrap 0 now maps to `CLAMP_TO_BORDER` (was `CLAMP_TO_EDGE`; GL index 0
is `GL_CLAMP`, a border mode, and index 4 `GL_MIRROR_CLAMP_TO_BORDER_EXT` has no Vulkan equivalent so it keeps
`MIRROR_CLAMP_TO_EDGE`), and `resolve_sampler` strips compare mode for colour/compressed textures as GL's
`handle_make` does (depth kinds 1/3 keep the game's compare mode). This is a correctness fix for out-of-frustum
shadow taps reading edge depth in Vulkan where OpenGL reads the sampler border colour; it is not expected to
change fps. Visual verdict (user, after this run): the vertex explosions / shadow-edge flicker were
**reduced, not stopped** — the sampler fix helped, so the remaining candidates (push-constant collision,
scissor rounding, depth-range clamp) stay queued. Borderless
3440x1440, targets widened 1.344x, same as (10)-(12).

Steady-state windows from frame 3000 (22 windows): **37.1–59.1 fps at 936–5,163 draws/frame**. Busiest windows:
45.9 fps @ 5,163 draws (frames 4200–4500, p99 29.40 ms, 1% low 34.0), 46.0 @ 5,117 (p99 31.32 ms, 1% low 31.9),
41.9 @ 4,922 and 43.0 @ 4,918; worst averages 37.1 @ 4,975 (frames 4800–5100) and 37.3 @ 4,785. Batch replay
8.52–17.10 ms/frame with draw preparation 3.81–10.35 ms and wait-for-GPU 0.61–2.43 ms. Per-draw preparation at
>=3,000 draws: median **2.00 µs/draw** (range 1.67–2.16), vs 2.35 in entry (12) and 1.99 in the defer A/B below.

Tail is worse than entry (12) in two windows despite the better averages: worst steady p99 **74.28 ms** (frames
8700–9000, 42.4 fps @ 4,216 draws, 1% low 13.5 fps) and 71.98 ms (frames 4500–4800, 38.9 fps @ 5,021 draws,
1% low 13.9 fps); 1% lows across steady windows span 13.5–42.5 fps. Against entry (12)'s worst p99 57.52 ms /
1% low 17.4 fps and entry (11)'s 35.11 ms / 28.5 fps, the tail has not improved — so stable 30 fps at all times
is still unproven. The worst single steady frame is 259.12 ms (frames 6000–6300, whose p99 is 36.37 ms).
Caveats, as before: the route is not frame-matched to (12)/(11); the busiest segment is similar (5,163 vs 5,226
draws/frame max) and at matched ~5,100 draws the averages are better (45.9–46.0 vs 32.3 fps), but scene
composition differs and the sampler fix should not move fps, so treat the average improvement as directional,
not attribution. Per-draw preparation is the usable metric, and it is unchanged-to-slightly-better.

### Invalidate-defer A/B verdict (`TOMO_VK_INVAL_DEFER=1`, instrumented — default stays synchronous)

Separate visible 200 s run `game_20261216_012004.log` (`SSBU_HITCH=34 TOMO_VK_INVAL_DEFER=1 TOMO_SYNCLOG=1`,
9,257 frames presented, exit 0, 0 Vulkan call failures, 0 exceptions), compared with the older synchronous
capture `game_20261215_231308.log` (different build/route, so the hitch-table disappearance and the primary
causes are the signal, not a frame-matched fps delta):

- Frames over 34 ms: **3,974 of 5,468 (72.7%, 154,575 ms)** synchronous → **338 of 9,253 (3.7%, 15,052 ms)**
  deferred. Invalidate rows vanish from the top-60 table entirely (synchronous:
  `nvnMemoryPoolInvalidateMappedRange` blocked-meanwhile summed 67,932 ms over 3 pools / 6,140 appearances —
  secondary "meanwhile" buckets double-count dt and are never additive with primary; they are cited here only
  for their disappearance).
- Primary causes collapse accordingly: main `WaitLightEvent` (blocked) 125,650 ms (top in 3,938 frames) →
  6,020 ms (top in 147) plus 1,659 ms plain wait; `render: submitted commands` 3,585 ms and `SyncWait job`
  1,371 ms become the next primaries. `nvnQueueSubmitCommands` blocked-meanwhile falls 24,580 ms / 3,250
  appearances → 2,319 ms / 260.
- Steady windows in the defer run: 47.6–60.0 fps at 634–6,382 draws/frame, worst steady p99 39.02 ms, worst
  1% low 25.6 fps, batch replay 8.57–17.83 ms, preparation 3.48–10.85 ms, wait-for-GPU 0.64–2.79 ms,
  per-draw preparation median 1.99 µs/draw at >=3,000 draws. Synclog sampled only 80 fence waits: 40 window
  waits (all >5 ms, 25 >10 ms, max 18.72 ms) and non-window max 6.66 ms; `vk_sync_wait` still logs 26 waits
  over 20 ms (max 114.49 ms, frames 3978/5781 clusters) — the remaining tail is real work, not invalidate.
- **Verdict: the A/B is clean and large, but the default stays synchronous** (`TOMO_VK_INVAL_DEFER` default 0).
  The audit found host-mediated reads FIFO-safe after a posted invalidate, but lifted guest direct reads and
  guest-thread `snap_fill` copies at submit remain a race; one clean island A/B is not enough. Flip only after
  island + menus + Edit Mii ordering evidence, plus a pending-check at `snap_fill`/`queue_submit` as the
  minimum guard. Until then this is the largest known reserve win in the Vulkan path, measured but not shipped.

### Update — `snap_fill` pending-check implemented (default still synchronous)

The minimum guard is in (`runtime/nvn_gl.c`): deferred invalidates are sequenced under a lock across the
`gl_post` (sequence order = queue order, exact done watermark), `snap_begin` captures the watermark, and
`snap_range` waits for a posted-but-not-run invalidate only when it overlaps the range being copied and was
posted before the batch — those jobs stand ahead of the batch's submit job, so the wait cannot deadlock
against the render thread's snap-ready wait. Validation: off-screen smoke (`game_20261216_015001.log`,
defer on, frame 4200 at 58–59 fps, 0 exceptions) and a visible instrumented island run
(`game_20261216_015203.log`, `TOMO_VK_INVAL_DEFER=1 SSBU_HITCH=34 TOMO_SYNCLOG=1`, exit 0, 10,151 frames,
0 failures): frames over 34 ms **269 of 10,145 (2.7%, 12,404 ms)**, invalidate hitch rows absent, steady
windows 46.8–60.0 fps at 1,841–5,743 draws (busiest 52.3 fps @ 5,743 draws, p99 23.98 ms, 1% low 41.7),
per-draw preparation median 2.13 µs/draw at >=3,000 draws; one tail window remains (p99 63.54 ms, 1% low
15.7 fps @ frames 8400–8700). The guard **never waited** in either run — snap ranges (uniform/vertex buffers)
rarely overlap the texture/compute ranges invalidates cover — so its cost is currently ~zero and the race it
closes is rare in practice. The default still stays synchronous: lifted guest direct reads (outside any host
copy) remain unguarded, and menus/Edit Mii ordering evidence is still missing. Reviewer/user visual check of
the defer-on run: outstanding.

## 2026-12-18 (14) — kept-fallthrough ring-offset cache (`SSBU_VK_CBNEGRING`, default on); busy-island capture

Clean 240 s Vulkan run, standard capture settings: `game_20261218_210647.log`, visible 1280x720 windowed,
vsync off, resolution scale 1.00, docked, RTX 3070, pristine save copy, `SSBU_RENDERER=vk` only (no
DRAWPROF), foreground window held and right-stick camera keys (`L`/`J`) pressed every 2.9 s after frame
entry to keep the camera panning over an actively busy island scene. Exit 0 after 243 s, **6,876 frames
presented**, **5,807 battle frames**, **0 Vulkan call failures**, 0 validation messages, 0 calls of
unimplemented operations, clean Vulkan shutdown, no host exceptions; machine idle (no stray game/build
processes; ~5-6% background CPU load before launch).

Menus / light scenes: frames 300..600 59.8 fps at 10 draws/frame; frames 600..900 60.0 fps at 10 draws/frame.
The run entered busy island gameplay at frame ~900 and stayed there through exit (battle frames 5,807 of
6,876).

### Steady-state windows from frame 3000 (12 windows)

| Frames | FPS | Draws/frame | Median frame ms | p99 ms | 1% low fps |
|---|---|---|---|---|---|
| 3000..3300 | 26.5 | 6,088 | 36.75 | 57.83 | 17.3 |
| 3300..3600 | 26.6 | 5,991 | 36.96 | 51.72 | 19.3 |
| 3600..3900 | 26.1 | 5,932 | 36.91 | 57.91 | 17.3 |
| 3900..4200 | 27.3 | 5,823 | 35.60 | 50.23 | 19.9 |
| 4200..4500 | 27.5 | 5,709 | 35.69 | 50.54 | 19.8 |
| 4500..4800 | 26.8 | 5,717 | 37.04 | 50.89 | 19.7 |
| 4800..5100 | 27.6 | 5,545 | 35.82 | 51.27 | 19.5 |
| 5100..5400 | 28.3 | 5,478 | 35.23 | 48.80 | 20.5 |
| 5400..5700 | 28.7 | 5,331 | 33.94 | 52.32 | 19.1 |
| 5700..6000 | 29.2 | 5,257 | 34.08 | 47.58 | 21.0 |
| 6000..6300 | 29.4 | 5,399 | 33.69 | 44.88 | 22.3 |
| 6300..6600 | 28.7 | 5,375 | 34.57 | 47.90 | 20.9 |

- Range across steady busy windows: **26.1–29.4 fps at 5,257–6,088 draws/frame**. Worst average 26.1 fps
  at 5,932 draws/frame (frames 3600..3900, p99 57.91 ms, 1% low 17.3 fps); worst steady p99 **57.91 ms**;
  1% lows 17.3–22.3 fps.
- Capture context: this run used the standard 1280x720 windowed settings (matching the README hardware
  table) and an actively panned island view; the previous 2026-12-16 capture `game_20261216_013503.log`
  used borderless 3440x1440 with the picture fitted live (targets widened 1.344x) and a different route.
  Draw counts, settings and route are not frame-matched (this run stayed at 5,257–6,088 draws/frame, above
  the earlier capture's 936–5,163), so the raw fps difference is **not** a clean renderer regression or
  improvement attribution. Busy Vulkan on this route/settings remains ~26–29 fps and far from 60 fps.
- Caveat: the log has no usable steady 6600..6900 window (only 276 frames remained at exit).

### Implementation: `SSBU_VK_CBNEGRING` (default on, `=0` rollback, `=2` in-run A/B)

Extends the existing kept-fallthrough negative cache (`CbNeg`) in `runtime/nvn_vk_draw.c` to remember the
stream-ring offset (`roff`) each cached fallthrough was given. The existing cache key (`addr`, `size`,
`align`, `g_cb_epoch`, `g_cb_landver`, `g_cb_batch`) is still fully revalidated on every hit; the cached
offset additionally requires the same `R.gen` and `R.ring_wraps`. `ring_put` changes `R.gen` and bumps
`R.ring_wraps` on a wrap (waiting for the GPU first), so a stale offset can never be reused across a ring
mutation. When `R.gen`/`R.ring_wraps` have moved, the entry takes the normal `ring_put` path and is
refreshed with the new offset afterward. `SSBU_VK_CBNEGRING=0` restores the previous path; `=2` disables
it in odd 300-frame windows for in-run A/B. All changes are Vulkan-only inside the existing `rb_vk` path.

Instrumented directional evidence (DRAWPROF adds ~1.7–2.0 us/draw, and routes differed between runs — so
only per-draw preparation is comparable, not frame-matched fps):

| Run | Env | Frames | Battle fps | All prep (med us/draw) | `buf_ref` whole (med us/draw) | Ring-offset cache hits/draw |
|---|---|---|---:|---:|---:|---:|
| `game_20261218_203424.log` | `DRAWPROF=1 CBNEGRING=0` | 7,178 | 36.0 | 4.055 | 1.560 | 0.00 |
| `game_20261218_203826.log` | `DRAWPROF=1 CBNEGRING=1` | 7,710 | 38.6 | 3.790 | 1.250 | 3.65 |
| `game_20261218_210321.log` | `DRAWPROF=1 CBNEGRING=2` alternating | 1,500 sampled | — | on 4.27 / off 4.43 | on 1.80 / off 1.96 | on 2.53 / off 0.00 |

The refreshed `CBNEGRING=1` run and the `CBNEGRING=0` control both exited 0 with 0 Vulkan failures; the
alternating run also exited 0. The `CBNEGRING=1` vs `=0` scene composition differed (draws/frame and
range counts differ), and the alternating run's route drifted over its 1,500 sampled frames, so the
per-draw reduction (~5–7% total, ~8–20% `buf_ref`) is directional evidence that repeat fallthroughs now
skip `ring_put` work, not a precise fps claim. The final uninstrumented capture above is the README source.

## 2026-12-18 (15) — ring-offset fast lookup (`SSBU_VK_RINGOFF`, default on); busy-island capture

Clean 240 s Vulkan run, standard capture settings: `game_20261218_222722.log`, visible 1280x720 windowed,
vsync off, resolution scale 1.00, docked, RTX 3070, pristine save copy, `SSBU_RENDERER=vk` only (no
DRAWPROF), foreground window held and right-stick camera keys (`L`/`J`) pressed every 2.9 s after frame
entry to keep the camera panning over an actively busy island scene. Exit 0 after 268 s, **10,695 frames
presented**, **9,539 battle frames**, **0 Vulkan call failures**, 0 validation messages, 0 calls of
unimplemented operations, clean Vulkan shutdown, no host exceptions; machine idle (no stray game/build
processes; ~5-6% background CPU load before launch).

Menus / light scenes: frames 300..600 59.8 fps at 10 draws/frame; frames 600..900 60.0 fps at 10 draws/frame.
The run entered busy island gameplay at frame ~900 and stayed there through exit (battle frames 9,539 of
10,695).

### Steady-state windows from frame 3000 (2 windows)

| Frames | FPS | Draws/frame | Median frame ms | p99 ms | 1% low fps |
|---|---|---|---|---|---|
| 3000..3300 | 42.1 | 4,242 | 23.75 | 33.34 | 30.0 |
| 3300..3600 | 41.2 | 4,126 | 23.90 | 36.66 | 27.3 |

- Range across steady busy windows: **41.2–42.1 fps at 4,126–4,242 draws/frame**. Worst average 41.2 fps
  at 4,126 draws/frame (frames 3300..3600, p99 36.66 ms, 1% low 27.3 fps); worst steady p99 **36.66 ms**;
  1% lows 27.3–30.0 fps.
- Capture context: this run used the standard 1280x720 windowed settings (matching the README hardware
  table) and an actively panned island view; the previous 2026-12-18 CBNEGRING capture `game_20261218_210647.log`
  used the same settings but a different panning route and stayed at 5,257–6,088 draws/frame. Draw counts,
  settings and route are not frame-matched, so the raw fps difference is **not** a clean renderer regression
  or improvement attribution. Busy Vulkan on this route/settings is ~41–42 fps.
- Caveat: the log has no additional steady windows beyond 3600..3900 (which dropped to 1,919 draws/frame
  and 49.5 fps due to panning into a lighter area).

### Implementation: `SSBU_VK_RINGOFF` (default on, `=0` rollback, `=2` in-run A/B)

Adds a slot cache `g_rslot[8192]` mapping the ring-put hash to the `R.acache` slot that last held the range
for the current `R.gen` and `R.ring_wraps`. When `ring_put` is called for a range that has a cached slot
with matching `gen`/`wraps`, the probe loop is skipped and the cached `off` is returned immediately. The
cache is populated on every successful `ring_put` (including the fast path, the kept-neg path, and the
full copy path). `SSBU_VK_RINGOFF=0` restores the previous path (full probe loop); `=2` disables it in odd
300-frame windows for in-run A/B. All changes are Vulkan-only inside the existing `rb_vk` path.

Instrumented directional evidence (`SSBU_VK_DRAWPROF=1` adds ~1.7–2.0 µs/draw; two separate runs with
different scenes — so only per-draw preparation is comparable, not frame-matched fps):

| Run | Env | Frames | Battle fps | All prep (med us/draw) | `ring_put` whole (med us/draw) |
|---|---|---|---:|---:|---:|
| `game_20261218_221557.log` | `DRAWPROF=1 RINGOFF=0` | 583 sampled | — | 3.60 | 0.79 |
| `game_20261218_222007.log` | `DRAWPROF=1 RINGOFF=1` | 504 sampled | — | 3.84 | 0.75 |

The `RINGOFF=0` control and the `RINGOFF=1` run both exited 0 with 0 Vulkan failures. The scene composition
differed (draws/frame 4,242 vs 4,126 and range counts differ), so the `ring_put` reduction (~5%) is
directional evidence that cached slots skip probe iterations, not a precise fps claim. The final
uninstrumented capture above is the README source.

## 2026-12-19 (16) — opt-in `=check` verifiers for the cached ring offsets

`SSBU_VK_RINGOFF=3` and `SSBU_VK_CBNEGRING=3` (both also accept `=check`) were added to
`runtime/nvn_vk_draw.c` after the mkw-recomp comparison. Defaults are unchanged (`1`); the check modes
keep the fast paths and recompute what they bypass:

- RINGOFF re-probes `R.acache` from `ring_hash()` for every direct `g_rslot` hit and fails through
  `vkd_fail` if the slot/range/generation/offset disagree.
- CBNEGRING verifies that the cached offset lies in the live ring and that its bytes equal the submission
  snapshot (or guest memory when no snapshot exists) that `ring_put` would copy. It checks bytes instead
  of acache membership because an acache entry can be evicted while its ring bytes remain valid until the
  wrap.

Diagnostic run `build/logs/game_20261219_190826.log`: 150 s requested, Vulkan, pristine save copy, no
DRAWPROF, both check modes `=3`. Exit 0 after 153 s, **1,853 frames presented**, **735 battle frames**,
**0 Vulkan call failures**, 0 validation messages, 0 unimplemented calls, clean Vulkan shutdown. The log
reports **11,683,719 ring-offset hits re-probed** and **6,640,618 cached-offset hits byte-verified**, with
no divergence. The check's per-hit probe and memcmp are intentionally expensive (6.3 fps in this
diagnostic run), so these numbers are **not** an fps measurement or a regression; they validate that the
shipped fast paths return the expected data. A 30 s alias smoke with `=check` spelled out
(`build/logs/game_20261219_191636.log`) also exited 0: 666,176 ring-offset hits re-probed, 161,390
cached-offset hits byte-verified, no divergence, clean shutdown. The uninstrumented playtest for this
code change is recorded in entry (17) below.

## 2026-12-19 (17) — clean uninstrumented busy-island playtest of the `=check` build

`build/logs/game_20261219_191817.log`: 240 s requested, Vulkan, pristine save copy
(`tomo_clean_idle_userdata`), 1280x720 windowed, vsync off, docked, resolution scale 1.00, RTX 3070.
No DRAWPROF and no check flags (`SSBU_RENDERER=vk` only, defaults unchanged). The container cache was
already prepared for this GPU/driver before the first frame. No stray game/build/python processes were
running before launch. `SSBU_SCRIPT` held alternating `J`/`L` camera keys every 1.5 s from t=20 s to the
end (160 steps) while the busy island ran; `picklog` recorded Miis gathering throughout.

Exit 0 after 243 s, **10,871 frames presented**, **10,003 battle frames**, **0 Vulkan call failures**,
0 validation messages, 0 calls of unimplemented operations, clean Vulkan shutdown (11 s for the pipeline
cache write). `nvn_vk_gpu_fight`: 46.7 fps over the battle, median time between presents 20.26 ms, p99
42.89 ms, 429 frames over 33.4 ms. No `nvn_vk_check:` line, confirming both verifiers were off.

The scripted camera made draw counts swing more than in the earlier fixed-route capture. The table below
uses every 300-frame window from frame 3000 with >=2,400 draws/frame and no frame over 60 ms; it is the
source of the README Vulkan row. Lighter windows (601-1,969 draws) and the stutter windows at frames
5100 (195 ms), 7800 (224 ms), and 10500 (310 ms) are excluded.

| Frames | FPS | Draws/frame | Median ms | p99 ms | Max ms | 1% low fps |
|---:|---:|---:|---:|---:|---:|---:|
| 5400..5700 | 47.2 | 2,945 | 20.62 | 37.36 | 40.15 | 26.8 |
| 5700..6000 | 51.9 | 2,634 | 19.43 | 28.47 | 39.28 | 35.1 |
| 6900..7200 | 50.7 | 2,634 | 19.63 | 29.26 | 42.53 | 34.2 |
| 7200..7500 | 48.2 | 4,287 | 21.05 | 26.95 | 34.64 | 37.1 |
| 7500..7800 | 48.5 | 4,288 | 20.85 | 33.72 | 44.92 | 29.7 |
| 8100..8400 | 45.9 | 2,418 | 20.93 | 35.15 | 50.44 | 28.4 |
| 8400..8700 | 45.2 | 2,407 | 22.22 | 32.68 | 42.98 | 30.6 |
| 8700..9000 | 43.0 | 2,467 | 23.65 | 30.22 | 53.23 | 33.1 |
| 9000..9300 | 45.5 | 2,513 | 22.09 | 28.92 | 33.62 | 34.6 |
| 9300..9600 | 42.2 | 2,543 | 22.84 | 47.59 | 54.23 | 21.0 |

This is a stability/throughput capture of the shipped defaults after adding opt-in diagnostics, not an
A/B against the `=check` modes: defaults do not take the verifier path. The route is not frame-matched
with the 2026-12-18 or the earlier 2026-12-19 captures, so the different fps range reflects scene mix
and stutter filtering, not a regression claim. No default-on behavior changed in this unit.

## 2026-12-19 (18) — last-N repeat cache for consecutive `ring_put` lookups (`SSBU_VK_RPLAST`)

Implementation: in `runtime/nvn_vk_draw.c`, `ring_put` keeps the last 8 `(addr,size)->off` answers
(`g_rp_last_*`). A consecutive repeat lookup of a remembered range is accepted only when the recorded
acache slot still holds the same addr/size/off with the current `R.gen` and `R.ring_wraps`
(validation mirrors the `R.arlast` fast path; offsets cannot survive a ring wrap or a slot rewrite).
New answers are recorded on every `ring_put` exit (probe hit, kept fallthrough, full copy). The flag
`SSBU_VK_RPLAST` (default on, `=0` rollback) gates the lookup and the recording; no other behavior
changed. Vulkan-only, inside the existing `rb_vk` path.

Validation: build (staged + host link) ok; check-mode run
(`SSBU_VK_RINGOFF=check SSBU_VK_CBNEGRING=check`, 70 s) reported
`2143974 ring-offset hits re-probed, 1280644 cached-offset hits byte-verified, no divergence`
(`build/logs/game_20261219_234950.log`); rollback smoke (`SSBU_VK_RPLAST=0`, 60 s) exited 0 with
2352 frames presented, 0 Vulkan call failures, clean shutdown
(`build/logs/game_20261220_052053.log`). A clean uninstrumented busy-island playtest could not be
completed in this environment: the rebuild invalidated the prepared shader cache for
`tomodachi_play.exe`, the scene stayed in loading/menu (no Miis, no battle frames) through the
260 s window, so per PLAYTEST.md no fps numbers were taken and the README row stays from entry (17).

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
