# Renderer performance log — OpenGL vs Vulkan

Last updated: 2026-12-18
Sources: `build/logs/game_20261213_234225.log` (OpenGL), `build/logs/game_20261208_162025.log` and
`build/logs/game_20261214_000543.log` / `game_20261214_000819.log` (Vulkan); newest clean Vulkan capture
`build/logs/game_20261218_210647.log` (entry (14)); ring-offset capture `build/logs/game_20261218_222722.log`
(entry (15))
Code: commit `4384710`-era tree plus `SSBU_VK_RINGOFF` work in `runtime/nvn_vk_draw.c` for entry (15)

> Note: Entries (14) and (15) (`game_20261218_210647.log`, `game_20261218_222722.log`, `SSBU_VK_RINGOFF`) are
> referenced in the header only; their tables and metrics were not present in the source text and still need to
> be pasted in.

This is the current, dated snapshot behind the summary in the top-level `README.md`. For the full diagnosis and
work plan see [VULKAN_PERFORMANCE_PLAN.md](VULKAN_PERFORMANCE_PLAN.md); for how to reproduce a run see
[VULKAN_PERFORMANCE_VALIDATION.md](VULKAN_PERFORMANCE_VALIDATION.md).

## TL;DR

- **Menus / light scenes (~4–10 draws/frame): both renderers run at ~59–60 fps.** Renderer choice makes no
  difference here.
- **Busy island (~2,000–5,164 draws/frame): OpenGL holds ~50.9–60.0 fps (with a 41.3 fps outlier); Vulkan spans
  ~30.5–51.5 fps depending on draw count and capture.** Earlier Dec-08 / Dec-14 baseline captures showed a ~3×
  gap at matched draw counts; later Dec-14 captures narrowed the gap, though heavy windows (~3,800–5,164 draws)
  still trail OpenGL.
- **Vulkan is CPU-bound in draw preparation, not GPU-bound.** In busy Vulkan windows, draw preparation is the
  main cost (~4.85–5.2 µs/draw instrumented in later Dec-14 runs, down from ~6.4–7.0 µs/draw), while GPU time
  itself is only a few milliseconds per frame.
- **The scene-load hitch was first-use ASTC software decode, not shader compilation.** On this GPU (no ASTC
  texture support), ASTC levels were decoded on the render thread at first draw; GPU ASTC decode
  (`SSBU_VK_GPU_ASTC=0` rollback) moves that to a compute dispatch (verified 0 differing texels across 3,000
  levels in `game_20261214_174724.log`).
- Both renderers complete full captures without Vulkan/OpenGL call failures. The earlier
  `game_20261214_000819.log` profiling run (`SSBU_VK_BXSKIP=1`) exited early (code 1 after ~89 s) and is
  treated as a partial profile only; later Dec-14 captures through `game_20261214_175409.log` supersede it as
  the latest recorded runs in this log.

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

- Menus: **59.8 fps at 10 draws/frame** (≈59 fps at ~4 draws/frame in `game_20261214_151442.log`).
- Busy island, sustained: **52.5–60.0 fps at roughly 2,000–4,500 draws/frame** (50.9–56.9 fps at
  2,515–3,216 draws/frame in the post-cut `game_20261214_151442.log` capture). Representative baseline windows:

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

### Clean baseline run — `game_20261208_162025.log` (`SSBU_VK_DEFER_MUT=1`)

- Menus: ~60 fps at ~10 draws/frame, ~1.5 ms batch replay.
- Busy island windows:

  | Frames | FPS | Draws/frame | Batch replay | Draw preparation | Wait for GPU |
  |---|---|---|---|---|---|
  | 6000–6300 | 19.1 | 3,817 | 34.97 ms | 24.31 ms | 7.14 ms |
  | 6300–6600 | 20.3 | 2,531 | 31.08 ms | 20.90 ms | 7.14 ms |
  | 6600–6900 | 18.3 | 3,820 | 37.14 ms | 26.80 ms | 7.44 ms |

  i.e. about **6.4–7.0 µs of draw preparation per draw**, with draw preparation ≈ 70% of batch replay.

### Early Dec-14 profiling runs (instrumented, `SSBU_VK_DRAWPROF=1`)

These carry ~1.7–2.0 µs/draw of profiler overhead, so they are for **locating** cost, not for headline FPS:

- `game_20261214_000543.log` (`BXSKIP=0`, old path): after warm-up, **23.8–30.1 fps at 1,356–2,673 draws/frame**,
  draw preparation 11.1–14.5 ms/frame, batch replay 17.0–20.9 ms/frame.
- `game_20261214_000819.log` (`BXSKIP=1`, skip on; partial run): **16.1 fps at 4,539 draws/frame**
  (batch replay 39.95 ms, draw preparation 30.30 ms, wait-for-GPU 16.58 ms) and 17.7 fps at 3,123 draws/frame
  (draw preparation 19.94 ms); 23–26 fps at 2,038–2,881 draws/frame.
- Per-draw counters in both early Dec-14 runs: `bx_scan` needed for **0.0 stages/draw, skippable for 2.0
  stages/draw** (~5.9–7.2 samplers/draw, only ~0.1–0.4 TEX.B candidates/draw), and set 0 is **allocated for 1.0
  of draws, pushed for 0.0** (buffer bindings > 32 for ~99.7% of draws, because GPL stage libraries use the
  universal 66-binding layout — push descriptors therefore almost never engage today).
- Instrumented per-draw bucket leaders (busy windows): buffers/stream-ring ≈ 2.0–2.6 µs (of it `ring_put`
  ≈ 1.0 µs copying ~3–7 KB/draw), textures/`resolve` ≈ 0.4 µs (plus the wasteful `bx_scan` ≈ 1.1 µs/draw on the
  old path), descriptors ≈ 1.0–1.3 µs (set-0 allocate/build/send ≈ 0.8 µs, set-1 ≈ 0.3 µs),
  pass+pipeline ≈ 0.5 µs. GPU time itself is only ~5–9 ms/frame in this scene.

## Side by side (snapshot comparison; later Dec-14 captures narrowed the Vulkan gap)

| Scene | OpenGL (baseline / post-cut) | Vulkan (Dec-08 baseline; see later Dec-14 sections for newer runs) |
|---|---|---|
| Menus, ~4–10 draws/frame | ~59–59.8 fps | ~59.6–60 fps |
| ~2,000–2,900 draws/frame | 50.9–60 fps (17–20 ms) | 20–30 fps (baseline); up to 36.2–51.5 fps in later Dec-14 captures |
| ~3,800–4,500 draws/frame | 53–58 fps (17–19 ms) | 16–20 fps (baseline); 30.5–39.8 fps across busy/heavy later Dec-14 windows |
| Busy-frame CPU hot spot | submit ≈ 1.5–2.2 µs/draw | draw preparation ≈ 4.85–5.2 µs/draw (down from ~6–7 µs/draw) |
| Bottleneck | Balanced / SyncWait-bound | CPU draw preparation (buffers, descriptors, texture resolve) |

**Bottom line:** Baseline captures showed OpenGL at roughly **3×** Vulkan's FPS on busy island windows.
Subsequent Dec-14 optimizations cut Vulkan preparation and narrowed the gap substantially (reaching up to
40–51.5 fps in lighter/mid busy windows and ~30.5–39.8 fps in heavier ones), though CPU draw preparation
remains the primary bottleneck.

## Historical delta vs. 2026-11-29 captures

The README previously quoted 2026-11-29 numbers (Vulkan 16.1 fps at 4,238 draws/frame; OpenGL mostly
30–52 fps). The Dec-08 and Dec-14 captures supersede them:

- **Phase 1 (`SSBU_VK_DEFER_MUT=1` default on):** texture/pool mutation jobs deferred to ordered `gl_post()`
  jobs instead of synchronous `gl_barrier()` per draw (~3.8 µs/draw saved in heavy windows; rollback
  `SSBU_VK_DEFER_MUT=0`).
- **Live compute-buffer index (`SSBU_VK_LIVEIDX=0` rollback):** `cb_inside`/`cb_overlap` walk only live
  entries (~0.1–0.2 µs/draw).
- **`bx_scan` TEX.B-skip (`SSBU_VK_BXSKIP=0` rollback):** implemented and later followed by `SSBU_VK_BXWW`
  write-watch memoization; see the Dec-14 sections below for full A/B details.
- **Later Dec-14 work:** covered in the chronological sections below (`cb_assemble` merged/bounded scans,
  bloom prefilter, descriptor-set recycling, cross-batch sampler memo, GPU ASTC decode, and `CBNEG`).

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
40.1–46.6 fps, consistent with the ~4% preparation cut. *(Trailing sentence in source capture was truncated.)*

## 2026-12-25 -- menu-pass set-1 bind cache invalidation (correctness) + uninstrumented capture

Change (commit `Update nvn_vk_menu.c`): `menu_vk_draw` ends by resetting the game's bound-state
caches (`R.pipe_bound`, dyn/vi/dyn3 dirty flags, `g_vi_valid`, `g_b0_valid`, `g_ib_valid`)
because the menu pass binds its own pipeline, layout, descriptor set 0, vertex/index buffers and push
constants over the same command buffer (the present's `cmd_begin` is a no-op while the game's command
buffer is still recording). The set-1 bind cache `g_b1_valid` was not cleared, although the file's own
model says a set-0 bind under another layout may disturb set 1 (`nvn_vk_draw.c` clears `g_fd_cmd`
for exactly that at a layout change, and `stencil_clear_masked` already clears `g_b1_valid`). It is
now cleared with the others. A stale-cache hit would have skipped `vkCmdBindDescriptorSets` for set 1
of the first game draw after a menu pass in the same command buffer. No behaviour change in the
measured route (the epoch guard already covers a new command buffer); this closes the same-buffer window
and makes the invalidation line complete. The menu path itself is exercised every frame of this capture
(`stats_overlay = on` draws the stats box through the same menu pass).

`game_20261225_021421.log`: clean run, exit 0 after 165 s (8,071 presented frames), pristine copy of
the 12-23 save (`build/ud_playtest_20261225`), recorded route `play_20261225_002306.rec` replayed
(`SSBU_PLAY`, anchor-relative), 1280x720 windowed, vsync off, resolution scale 1.00, machine idle
(3.8-5.4% CPU before the run), no profiling flags, 0 draws skipped, 0 shader skips, 0 white flashes
(the flash detector saw all 8,071 presented frames).

Steady-state busy-island windows (start frame >= 3000, all 300-frame windows with fighters; fps avg of
the window; draws/frame at the window's last frame line):

| window | fps avg | 1% low | p99 ms | max ms | draws/frame |
|---|---|---|---|---|---|
| 3000..3300 | 57.5 | 27.1 | 36.89 | 41.53 | 2,570 (f3600 mark) |
| 3300..3600 | 55.5 | 35.3 | 28.32 | 77.06 | 2,570 |
| 3600..3900 | 55.4 | 34.7 | 28.86 | 33.41 | 2,570 |
| 3900..4200 | 53.3 | 28.9 | 34.63 | 39.22 | 1,944 (f4200) |
| 4200..4500 | 56.8 | 29.2 | 34.19 | 35.58 | 1,944 |
| 4500..4800 | 57.9 | 41.5 | 24.10 | 27.26 | 3,123 (f4800) |
| 4800..5100 | 55.5 | 17.5 | 57.03 | 171.48 | 3,123 |
| 5100..5400 | 49.7 | 20.7 | 48.42 | 51.65 | 3,213 (f5400) |
| 5400..5700 | 49.1 | 28.6 | 35.01 | 44.43 | 3,213 |
| 5700..6000 | 46.1 | 18.1 | 55.33 | 95.13 | 3,427 (f6000) |
| 6000..6300 | 49.9 | 39.2 | 25.51 | 30.45 | 3,427 |
| 6300..6600 | 52.3 | 30.8 | 32.46 | 35.27 | 3,668 (f6600) |
| 6600..6900 | 54.0 | 45.3 | 22.08 | 31.40 | 3,668 |
| 6900..7200 | 58.3 | 37.7 | 26.50 | 33.61 | 3,309 (f7200) |
| 7200..7500 | 58.8 | 45.1 | 22.16 | 29.67 | 3,309 |
| 7500..7800 | 52.4 | 14.8 | 67.61 | 143.14 | 2,945 (f7800) |

Summary for the README row: **46.1-58.8 fps at 1,944-3,668 draws/frame**; worst window 46.1 fps at
3,427 draws/frame; four windows hold single stutters up to 171 ms (77 / 171 / 95 / 143 ms maxes, worst
steady p99 67.61 ms), 1% lows 14.8-45.3 fps. Menus: 60.0 fps at 10 draws/frame (frames 600..900).
Caveats: the four >60 ms single frames are one-frame hitches, not sustained; the route is a recorded
hand-played island tour (replayed), so the camera work differs from the 2026-12-19 scripted alternating
pan and the two captures are comparable per-draw, not per-window; `latency = lowest` and
`stats_overlay = on` were set as found on this machine. The previous 2026-12-19 row's numbers stand
in git history; this row replaces them per the playtest rule (update the measured renderer's row only).

### 2026-12-25 (session note): the sampled-while-bound copy hypothesis tested and rejected

Two experiments, both captured on the recorded island route (RTX 3070, 1280x720, scale 1.00):

1. `SSBU_VK_COLORCOPY`/`SSBU_VK_DEPTHCOPY` defaulted ON for every vendor (commit f4f8a77): the player's
   flicker PERSISTED (F12 capture at frame 2487, `game_20261225_035015.log`: burst f2487..f2494 with the
   same small-amplitude whole-area shifts as the pre-change capture f2810..f2817 of `game_20261225_021421.log`),
   and the busy-island windows fell from ~50-58 fps (pre-change, same route) to 27.3: every copy retake ends
   the pass (the target is attached), and the retakes were per feedback draw.
2. The retake rewritten to be write-precise (a draw that CAN write depth/stencil/colour stales the copy at
   the end of its own draw_prepare; read-only feedback runs share one copy per binding): flicker still
   present, fps still ~27 in the same window. The copy cost is structural (pass end + barriers per retake),
   not per-draw retake count.

Both defaults are back to their vendor gates (AMD depth, Intel colour; `=1` forces a copy). The
write-precise invalidation stays: it is strictly cheaper and more complete than the per-draw retake it
replaced and than the old colour-only `!g_cc_used` sweep (which missed a copy-using writer).

What the session did establish, with captures:

- The lazy conditional clears rotate their slots every 3rd frame exactly (TOMO_CONDLOG on Vulkan, 88 slots,
  `game_20261225_031251.log`): that mechanism is stream-faithful, not the flicker.
- No draw is ever skipped by the renderer on the island (draw-tagged frames 1803..1813: all ok=1; the only
  ok=0 draws in any capture were the shutdown's, frame 2007 of `game_20261225_033440.log`); statistics
  counters are never used for culling (only TIMESTAMP_TOP), and no texture resolves fall to dummy views.
  `shader_wait = hold` throughout.
- The glow/light chain (program family #5388: a 128x128 target drawn through 15 levels, each draw sampling
  the bound texture) is on screen when the player sees the flicker, but making its reads well-defined did not
  stop it - so the fault is not the feedback read itself.
- Three free-play F12 bursts (`game_20261225_032953.log`) caught whole-frame picture changes (90-99% of
  pixels, runs of up to 12 mutually-incoherent frames) - a different class from the small-amplitude shimmer:
  these look like the presented picture changing generation entirely (video/transition content or a
  render-target generation mix-up), and they are the strongest lead for the disappearing-objects reports.

The render-target generation bookkeeping (`alias`/`rt_tick`/`alias_pull`) remains one hypothesis for the
three-level shadow/glow cycle described in DEVELOPMENT.md and issues #29/#34. Its newest-picture selection
could produce a three-generation cycle if it chose the wrong render-target generation, but the available
captures do not establish that this is happening. The 2026-12-28 RTX 3070 capture below did not reproduce
the reported symptom, so this is not yet a basis for a source change.

## 2026-12-28 — RTX 3070 Vulkan flicker capture

`game_20261228_003119.log` is an unprofiled Vulkan run on the RTX 3070 with the recorded route
`play_20261225_002306.rec`, 1280x720 windowed, vsync off, and resolution scale 1.00. The F12-equivalent
capture was scheduled at frame 3600. It reached the Mii News scene and saved `f3600.bmp` through
`f3607.bmp` under `build/work/flicker/`, plus the following two frames' draw log in the session log.
The close Mii face and the rest of the scene remain consistent across the eight pictures; the observed
changes are normal character motion/expression. I did not see the one-in-three glow loss or whole-object
blink in this window. This does not verify the outdoor shadow-cycle report, and no Vulkan validation
layer was enabled. No source change follows from this capture.

`game_20261228_003614.log` is another capture on the same renderer and route at frame 8000. It shows a
wide nighttime island view; there is no obvious one-frame scene blink in the eight pictures. The game
clock was still at night, and the Miis were too small to assess their soft shadows, so this is not a
check of the reported daytime shadow cycle.

`game_20261228_004533.log` repeats the frame-8000 capture with `TOMO_CLOCK_SHIFT=43200` and a scripted
camera zoom/pan after the recorded route. The view is daytime and closer to the fountain. The scene is
consistent across the eight pictures, with no obvious whole-object blink, but the camera did not frame
a Mii's feet; the reported shadow cycle remains unverified. No source change follows from these
captures. They are not FPS playtests.

`game_20261228_005752.log` is a further frame-8000 capture at the same daytime clock. The right-stick
sequence holds a short horizontal pan and a 30-poll zoom after the replay; the captured island view
includes a walking Mii and the cast shadow beside its feet. Across `f8000.bmp` through `f8007.bmp`, the
shadow stays visually consistent while the Mii moves. The crop contact sheet
`build/work/flicker/f8000_left_mii_contact.png` enlarges that same region across all eight frames. This
did not reproduce the reported three-level shadow cycle. The session presented 8,598 frames, exited
cleanly, and reported zero Vulkan call failures; validation layers were off. No source change follows
from this capture.

`game_20261228_010235.log` repeats the same daytime close-up with `SSBU_VK_VALIDATE=2`. Its
`f8000_validation_mii_contact.png` crop also shows a stable cast shadow across frames 8000–8007. The
requested `VK_LAYER_KHRONOS_validation` was not installed, so the run fell back to no Vulkan layer;
this is not synchronization-validation evidence. It presented 8,148 frames and exited cleanly with
zero Vulkan call failures. The flicker remains unverified on this RTX 3070.

An initial capture attempt (`game_20261228_002740.log`) is excluded: it logged that the route file could
not be opened because `SSBU_PLAY` was relative to `build/work`. The successful runs used the correct
`../logs/` path.

## 2026-12-28 — fresh RTX 3070 draw-preparation profile and ring-cache lookup tests

Two instrumented runs used the recorded island route `play_20261225_002306.rec`, separate copies of
`build/ud_playtest_20261225`, the RTX 3070, 1280x720 windowed, vsync off, and resolution scale 1.00.
Both exited cleanly with no Vulkan call failures. GPU/pass timestamps and `SSBU_VK_DRAWPROF=1` were
enabled, so these runs locate cost and are not FPS playtests.

`game_20261227_235205.log` (current committed behavior) confirms that the busy render thread is still
preparation-bound: in frames 6000..7500, draw preparation is 15.8-17.3 ms/frame at 2,450-2,589 draws
per frame; wait-for-GPU is 0.85-2.43 ms/frame. The 20,000-draw profiler windows are noisy, but the
repeated steady ranges are about 5.5-6.3 us/draw total, with buffers 2.2-2.6 us/draw, textures
0.9-1.2, descriptors 1.0-1.2, and pass+pipeline 0.9-1.1. The stream-ring subprofile reports 7.4-7.5
ranges/draw, about 3.1 found in the batch cache, 3.1 fast repeats, 2.4 kept from an earlier batch,
roughly 3-4 KB copied, 0.52-0.60 us/draw in look-ups, 0.21-0.35 in copies, and 1.3-1.5 in `ring_put`
overall.

`game_20261228_000037.log` tests only the order used by the existing eight-entry `RPLAST` memo:
newest-first on even 300-frame windows and the original oldest-first on odd windows. This leaves the
memo entries, slot validation, and lifetime checks unchanged. At the similar 4,270-4,361 draw counts
in frames 7200..9300, the profiler's draw-preparation means were 6.15 us/draw in newest-first windows
and 5.91 us/draw in oldest-first windows (four and three windows respectively). Scene activity still
varies, but the experiment gives no evidence that reverse search helps; the original lookup order is
retained and the probe-only source change was reverted. The flash detector reported zero near-white
flashes, which does not test the reported three-frame shadow/glow shimmer. Neither run enabled Vulkan
validation layers.

`game_20261228_001155.log` tests a separate move-to-front memo against FIFO, with separate eight-entry
cache state for the two modes. In frames 7200..9900 at about 4,285 draws/window for move-to-front and
4,362 for FIFO, draw preparation averaged 5.267 us/draw for move-to-front and 5.219 for FIFO across
five and four windows respectively. This is within scene variation and does not justify keeping the
extra cache state or mutation work; that code was also reverted. This run exited cleanly with zero
Vulkan call failures and the near-white flash detector reported zero flashes. It was not run with the
validation layer, and it does not verify the three-frame shimmer.

No README FPS row is changed from these instrumented captures. The next performance unit should
measure buffer range-resolution and ring work at a finer granularity; neither lookup-order nor
move-to-front memo searches improved the measured result. An additional descriptor write batching
layer is not justified by this profile because descriptor writes are already grouped per draw and
buffers are the largest measured bucket.

`game_20261228_012039.log` is a fresh profile on the current Windows 10 / RTX 3070 setup at the
user's current 2560x1440, 1.5x scale, vsync-off configuration. It used the same recorded route and
the draw, GPU, and pass profilers, so it is not an FPS playtest. In the 7,200–7,800 busy-fight
windows, batch replay reached 29.91–35.02 ms/frame, with 21.15–25.08 ms/frame in draw preparation;
GPU wait was 0.89–0.98 ms/frame. The reported battle interval averaged 31.4 FPS, but this instrumented
fight run is not a README sample. A temporary 8-versus-16-entry recent-range memo comparison did not
show a stable lookup-hit or draw-preparation improvement; the experiment was reverted. The run
presented 8,294 frames and exited cleanly with zero Vulkan call failures. Its validation count was
zero because the layer was inactive. No renderer source change or README FPS update follows from it.

`game_20261228_013235.log` is a further 2560x1440, 1.5x scale Vulkan run with the same route and
`TOMO_FLICKER_SAMPLE_AT=8000`. The route reached only 6,864 presented frames in 198 seconds, so the
eight-frame sample did not fire. Vulkan reported zero call failures, zero swapchain recreations, and
zero events in its near-white flash detector. That detector reads the game's window texture before
the swapchain present, so this run does not rule out a presentation-only flicker and does not verify
the reported shadow cycle.

`game_20261228_013727.log` and `game_20261228_014203.log` test the supported
`SSBU_VK_BARRIER_ALL=2` diagnostic, which uses layout-specific barriers in even 300-frame windows
and broad `ALL_COMMANDS` barriers in odd windows. The frame-6000 sample is in an even window; the
frame-6300 sample is in an odd window. Both eight-picture sequences are visually consistent apart
from expected Mii mouth animation, and both runs exited with zero Vulkan call failures and no
near-white flashes. The route changed from one resident-reaction scene to another between the two
samples, so this is not a controlled same-scene comparison and does not verify the reported shadow
cycle. The captures are of the pre-present window texture; no barrier change is justified by this
evidence.

`game_20261228_014700.log` exercises the mailbox presentation mode and the renderer's 60 Hz clock
with `SSBU_VK_PRESENT=mailbox`, `SSBU_PACE=clock`, and `SSBU_PACE_HOLD=1`. It presented 8,697 frames
with zero failed presents, zero swapchain recreations, and a clean shutdown. The run is not an FPS
playtest and did not visually verify the shadow cycle. The machine was at 143.990 Hz, so the existing
`vsync=off` setting selected Vulkan immediate mode; the local graphics configuration is now set to
`vsync=mailbox` to avoid tearing while retaining the 60 Hz game clock.

`game_20261228_015310.log` then verified the local `vsync=mailbox` configuration without presentation
environment overrides. At 144.012 Hz, Vulkan selected mailbox and presented 8,007 frames with zero
failed presents, zero swapchain recreations, and a clean shutdown. `latency=lowest` was still active,
so `display.c` deliberately presented each finished frame as soon as ready instead of holding it for
the 60 Hz tick; mailbox avoids tearing, but this run does not establish even frame cadence. The
frame-8000..8007 BMPs show no obvious scene or shadow blink in their wide island view, but they are
saved before presentation and the Miis are small. A title-targeted Windows capture produced no
usable frames. The three-frame shadow shimmer and any presentation-only flicker remain unverified.

`game_20261228_050217.log` validates the new one-frame actual-swapchain capture path with
`SSBU_VK_SWAPSHOT=8000` and `SSBU_VK_SWAPSHOT_DIR=../work/swapshot_capture` on the same recorded
island route and a copied playtest save. The readback wrote
`build/work/swapshot_capture/swap_8000.bmp` at 2240x1260. The run presented 10,044 frames and exited
cleanly with zero Vulkan call failures; no validation layer was active. This confirms readback works
on the RTX 3070 surface and captures after the blit/overlay path. Flushing the readback added an
82 ms hitch to the following frame, so this diagnostic run is not performance evidence. A single
frame does not verify the reported three-frame shimmer. Repeating the hook at selected frame numbers
can include actual swapchain images without opening the settings menu.

## 2026-12-28 — RTX 3070 submission and pacing follow-up

The recorded island route was replayed at 2560x1440 with scale 1.50 on the RTX 3070. In the split-0
run (`game_20261228_051118.log`), fight windows 8400..9000 measured 22.02 and 21.90 ms/frame batch
replay, 13.60 and 13.63 ms/frame draw preparation, and 5.3 and 5.2 submissions/frame. The split-250
run (`game_20261228_050217.log`) measured 24.70 and 23.54 ms/frame batch replay and 15.71 and 14.68
ms/frame draw preparation over frames 8400..9000, with 11.7 and 11.3 submissions/frame. These are
different route timings and scene workloads (21 dispatches/frame in the split-250 windows versus
16.7 and 20 in split-0), so they are not a controlled speedup measurement. They do show that the
250-draw threshold adds many submits and more CPU preparation on this high-resolution target; the
NVIDIA default now disables draw-count splitting, while `SSBU_VK_SPLIT=250` remains available. The
2026-12-14 720p result where splitting helped remains historical evidence for that workload; non-NVIDIA behavior is unchanged.

`game_20261228_051941.log` verifies the new NVIDIA default without an `SSBU_VK_SPLIT` override and
with `latency=normal`, `vsync=mailbox`. It used the same route and a copied pristine playtest save,
presented 10,479 frames, and exited cleanly with zero Vulkan call failures; no validation layer was
active. The renderer logged 2,989 presents held for the 60 Hz tick and 2,051 late frames presented at
once, compared with zero held frames under the previous `latency=lowest` setting. This reduces
immediate mailbox replacement and tearing risk, but it does not verify or fix the reported three-frame
shadow cycle.

Steady busy-island windows from that run, at or above 2,000 draws/frame:

| Frames | FPS | Draws/frame | p99 frame time | 1% low | Max frame | Batch replay | Draw preparation | GPU wait |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| 3000..3300 | 25.6 | 4,327 | 67.00 ms | 14.9 fps | 83.42 ms | 23.72 ms | 14.93 ms | 1.14 ms |
| 3300..3600 | 33.0 | 2,790 | 46.65 ms | 21.4 fps | 59.99 ms | 16.51 ms | 9.19 ms | 1.08 ms |
| 8400..8700 | 20.7 | 4,358 | 82.45 ms | 12.1 fps | 103.99 ms | 31.04 ms | 19.44 ms | 1.14 ms |
| 8700..9000 | 26.9 | 4,390 | 60.36 ms | 16.6 fps | 89.61 ms | 22.65 ms | 14.04 ms | 1.13 ms |
| 9000..9300 | 26.5 | 4,354 | 64.95 ms | 15.4 fps | 72.91 ms | 22.83 ms | 14.23 ms | 1.12 ms |
| 9300..9600 | 30.0 | 4,328 | 48.96 ms | 20.4 fps | 55.00 ms | 21.22 ms | 12.90 ms | 0.98 ms |
| 9600..9900 | 30.7 | 4,323 | 49.94 ms | 20.0 fps | 55.41 ms | 20.57 ms | 12.58 ms | 0.94 ms |
| 9900..10200 | 30.5 | 4,334 | 42.65 ms | 23.4 fps | 44.22 ms | 21.05 ms | 12.86 ms | 1.02 ms |

This run updates the Vulkan README row. It does not update OpenGL numbers. The 250-vs-0 split A/B
comparison above remains directional because the replay scenes were not frame-matched.

## 2027-01-02 - Vulkan black flicker: two causes found and fixed (RTX 3070)

Method: temporary builds (not committed) recorded every presented frame at 320x180 and flagged solid areas that changed
for one frame only, beside counters in the draw path. Scene: the title screen's island view, hidden window, copied save.

1. **Stream ring wrap inside a draw.** A draw collects its ranges one by one, many as hits at old offsets. When a later
   range or upload wrapped the ring, the offsets already collected were overwritten before the GPU read them. Visible as
   large dark areas for one frame. The ranges are now collected again (draws and dispatches). `SSBU_VK_RINGREDO=0`: as before.
2. **Finalized textures still being drawn.** The game's streaming replaces a texture while draws still name the old one.
   Vulkan refused finalized textures at the handle look-up, and never set `last_bind`, so the retention rule of d5b8a62
   never held: a wall, stairs or sea wall went black for one frame. `SSBU_VK_DEADTEX=0`: as before.

| Check | Before | After |
|---|---:|---:|
| Draws submitted with overwritten ranges, 64 MB test ring (`SSBU_VK_RINGMB=64`) | 20-28 a run | 0 |
| Draws sampling the dummy for a finalized texture | 453 | 4 (33 with the 64 MB ring) |
| Solid one-frame changes, all fixes on | 2-6 a run | 0 in 848 island frames |

The draws left name a texture whose image was already gone; none was visible. Ruled out on the way: kept ring ranges
(`SSBU_VK_RINGKEEP=0`), submission timing (`SSBU_SYNC_SUBMIT=1`) and the bindless candidate list. Also fixed:
`SSBU_VK_RPLAST=0` switched that cache on and `=1` off. Not tested: the three-frame shadow cycle (issues #29, #34),
other GPUs, and the validation layer (not installed).

Playtest `game_20270102_051421.log`: route `play_20261225_002306.rec`, copied save, 2560x1440, scale 1.50, mailbox; 8,217
frames, clean exit, 0 Vulkan call failures, 236 ring wraps (223 draws collected again). **The README row is not updated:** the
machine was about 20% busy before the run, and the replay took another path than on 2026-12-28, so this shows no
speed-up or slow-down. Windows at or above 2,000 draws/frame:

| Frames | FPS | Draws/frame | p99 | 1% low |
|---|---:|---:|---:|---:|
| 3300..3600 | 38.7 | 2,033 | 86.23 ms | 11.6 |
| 3600..3900 | 36.8 | 3,591 | 44.58 ms | 22.4 |
| 3900..4200 | 34.7 | 3,541 | 50.42 ms | 19.8 |
| 4200..4500 | 36.8 | 3,524 | 45.83 ms | 21.8 |
| 4500..4800 | 40.8 | 3,489 | 32.75 ms | 30.5 |
| 4800..5100 | 41.5 | 3,461 | 32.16 ms | 31.1 |
| 5100..5400 | 40.9 | 3,453 | 32.57 ms | 30.7 |
| 5400..5700 | 37.4 | 3,446 | 44.90 ms | 22.3 |
| 5700..6000 | 37.2 | 3,445 | 48.77 ms | 20.5 |
| 6000..6300 | 36.9 | 3,446 | 49.70 ms | 20.1 |
| 6300..6600 | 38.6 | 3,445 | 40.61 ms | 24.6 |
| 6600..6900 | 41.6 | 3,444 | 31.80 ms | 31.4 |
| 6900..7200 | 40.8 | 3,451 | 33.44 ms | 29.9 |
| 7200..7500 | 37.1 | 3,502 | 42.83 ms | 23.3 |
| 7500..7800 | 38.4 | 3,514 | 41.61 ms | 24.0 |
| 7800..8100 | 41.4 | 3,511 | 31.65 ms | 31.6 |

### 2027-01-02 (later) - flickering contact shadows, and the last dropped textures

**Symptom.** Zoomed in beside a building, the soft contact shading on the ground and walls (ambient occlusion) got lighter for
single frames, each surface on its own. The sun's shadow edges did not move: not the shadow maps.

**Cause.** `vt_layout` records no barrier when an image already is in the wanted layout, so consecutive passes into one target
had no order between them: a pass could load, blend with or sample texels the one before was still writing.

**Fix.** `vt_layout_rw`: a barrier for targets (and copies inside one image) that stay in their layout, limited to target
writes, the shaders and copies. `SSBU_VK_TARGETSYNC=0`: as before, `=2`: in-run A/B.

Frames with a one-frame change of smooth areas (temporary build, every frame recorded at 320x180, recorded routes):

| Scene | Off | On |
|---|---:|---:|
| Beside a house, switched every 24 frames in one run | 16 of 50 | 0 of 81 |
| Wishing fountain, switched every 24 frames in one run (final barrier) | 39 of 231 | 0 of 352 (4 more were walking Miis) |
| Wishing fountain, on throughout (final barrier) | - | 0 of 601 |

Wider stages on the existing barriers alone did not help (4 of 43), nor did landing compute results at once (8 of 44).

**Dropped textures.** The draws still sampling the dummy named textures made and finalized within one frame: they had no image
yet. It is now made when the texture is finalized, if a pool entry names it. Such draws: 22 and 43 a run before, 0 in four runs.

**Cost.** `game_20270102_061200.log` (route `play_20261225_002306.rec`, copied save, 2560x1440, scale 1.50, mailbox,
`SSBU_VK_TARGETSYNC=2`; 7,684 frames, clean exit, 0 Vulkan call failures): windows from frame 3600 at about 4,000 draws/frame
averaged 32.9 fps on (7 windows, 31.0-34.8) and 33.9 off (6 windows, 31.6-36.0). **The README fps row is not updated:** this was an
A/B run and the machine was 5-14% busy before it.

Not tested: other GPUs, the validation layer (not installed), and the three-frame cycle of issues #29 and #34. Those reports
should be retried with this build.

### 2027-01-02 (later still) - replay and GPU side by side

**Finding.** A busy frame was the replay (~14 ms) and then the GPU (~12 ms), one after the other: nothing was submitted before
the replay ended, and the game waits for the last frame's fence before it submits the next. Its read-backs hid this: two small
results of the frame *before* (an 8 KB picking texture, a 5 KB compute result) queued behind the whole replay, 9-16 ms a frame.

**Changes.** Early landing (`SSBU_VK_EARLYLAND`): those results go to guest memory when the GPU has finished them.
`SSBU_VK_EARLYLAND=check`: 3,600 early results compared with the old path, 0 different (183 written again meanwhile, not
comparable). Submission every 150 draws on NVIDIA (`SSBU_VK_SPLIT`; it was off). Neither helps alone: early landing by itself
26.6 ms against 25.9 without (`game_20270102_064944.log`, in-run A/B).

Chunk size, rotated every 300 frames in one run at ~4,400 draws/frame: 150: 40.9 fps, 300: 39.8, 600: 35.3, 1000: 34.8.

Playtest `game_20270102_070737.log` (defaults, route `play_20261225_002306.rec`, copied save, 2560x1440, scale 1.50, mailbox,
machine 2-14% busy before; 8,803 frames, clean exit, 0 Vulkan call failures): 19 windows from frame 3000, 37.4-44.4 fps, average
41.5 at 4,279 draws/frame. The same route gave 31.0-36.0 fps at about 4,000 draws/frame earlier that day. Updates the README row.

Regression checks with these defaults: contact shading 0 flickering frames of 521, 0 draws on a dropped texture, 0 corrupted
draws with the 64 MB ring.

**Open.** One `VK_ERROR_DEVICE_LOST` ("write to an invalid address") in an earlier version of early landing, which also landed
buffers that draws still read. Not seen in 15 later runs; the cause is likely but not proven.

### 2027-01-02 (end of the day) - smaller gains, and a soak test

- Compute results read directly where the memory is cached (`SSBU_VK_CBASYNC=2`, in-run A/B):
  24.5 against 25.3 ms a frame, 4.62 against 4.80 us a draw.
- The renderer's two files compiled with `-O2`: 4.40 us a draw in the next run on the same route, against 4.62 (two runs).
- Soak `game_20270102_074822.log`: committed defaults, 543 s, 23,688 frames, clean exit, 0 Vulkan call failures, video memory steady at
  ~4.3 GB. From frame 3000: 13 windows at 3,500-4,500 draws/frame 40.4-47.3 fps (average 44.8, worst p99 39.9 ms), 55 windows above
  4,500 draws 37.0-46.4 fps (average 42.0, worst p99 45.6 ms). Updates the README row.
- Regression checks on this code: contact shading 0 real flickers in 1,130 frames (one flagged frame was camera movement), 0 draws on a
  dropped texture, 0 corrupted draws with the 64 MB ring, 2,200 early results all equal to the old path's.

Open issues and experiments without a gain: [VULKAN_OPEN_ISSUES.md](VULKAN_OPEN_ISSUES.md).

### 2027-01-02 (second session) - one frame in flight, and a driver thread

**How it was measured.** The display clock turns a frame into 16.7 or 33.3 ms, and the game's own controller picks 30 fps when its last
frame took over ~16 ms, so average fps hid most changes. Comparisons below: a held busy view, no pacing (`TOMO_INTERVAL=0`), each
option on and off in turns of 300 frames within one run. Runs differ by more than most of these effects.

| Change | Off | On | Kept |
|---|---:|---:|---|
| One frame in flight and the driver thread (21 windows, ~5,100 draws) | 28.3 ms, 4.59 us/draw | 25.5 ms, 3.73 us/draw | yes |
| Submission copies from a list's own table | 3.3 ms a batch | 1.55 ms | yes (two runs) |
| Look-ahead beside the replay, write scan in pieces, no wait for the submission copies, one cut in the first pass (together, 22 windows) | 24.4 ms | 24.7 ms | no |
| Write scan in pieces alone | 25.1 ms | 26.4 ms | no |
| Cutting passes every 200 draws | 24.7 ms | 26.4 ms | no |
| A physical core each for the render and driver threads (20 windows) | 24.4 ms | 24.3 ms | no |

**Why the first one.** The game's fence wait covered the whole GPU frame, and once a frame a game thread read the shadow fit of the
batch just submitted and stood behind the replay and the GPU, 7-20 ms, with the next frame's work behind it. The game checks a frame
number in that result and takes the older one if the newest is missing, so it never needed to wait.

**What a frame is now** (1,300 frames, ~4,750 draws): the game's next frame is ready after ~17-19 ms, the replay takes ~17-19 ms beside
it, the GPU 12-14 ms; then ~3 ms until the next replay starts. The game's time is spread over 2,600 of its functions.

**Playtest** `game_20270102_110955.log` (defaults, route `play_20261225_002306.rec`, copied save, 2560x1440, scale 1.50, mailbox; CPU
6-15% and GPU ~25% at idle clocks before, remote desktop and other programs open; 12,263 frames, clean exit, 0 Vulkan call failures):
30 windows from frame 3000, 39.4-48.5 fps, average 44.5 at 5,023 draws/frame, worst p99 41.3 ms. At like draw counts the soak of the
morning gave 43.5 fps at ~4,750 draws (now 48.1) and 38.9 at ~5,070 (now ~42.6 at 5,040-5,370). Updates the README row.

**Regression checks:** beside a house 0 of 5,448 still frames flicker; wishing fountain 0 flagged in three runs, one of them with the
64 MB ring; 2,200 early results equal to the old path's; the checkpoint diagnostics run; 0 Vulkan call failures throughout. A short
run each with the driver thread and early fence on and off starts and exits cleanly. Soak on this code (hidden window, 545 s on the same
route): 22,268 frames, clean exit, 0 Vulkan call failures, the compute buffer table never full. Every 600th frame of the hidden runs takes ~390 ms: the
statistics lines written through the test shell's redirected output (before these changes too); the longest present of the visible playtest
was 25 ms.
