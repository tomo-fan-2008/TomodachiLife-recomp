# Weakpoints — what holds the port back from running better than Switch 1

Last updated: 2026-12-15
Audience: anyone asking "why doesn't this run at a locked high frame rate on a fast PC?"

Related documents:

- [RENDERER_PERFORMANCE_LOG.md](RENDERER_PERFORMANCE_LOG.md) — dated captures, A/B results, caveats.
- [VULKAN_PERFORMANCE_PLAN.md](VULKAN_PERFORMANCE_PLAN.md) — phased diagnosis and work plan.
- [VULKAN_PERFORMANCE_VALIDATION.md](VULKAN_PERFORMANCE_VALIDATION.md) — how to reproduce a run.
- [DEVELOPMENT.md](DEVELOPMENT.md) — the "State at 1.0.3" notes behind several entries below.

Every number below is taken from those logs/docs. Nothing here is extrapolated beyond what was
measured (see [PLAYTEST.md](../PLAYTEST.md) for the quoting rules); where a cost has already been
fixed, it is listed in the appendix as *do not re-chase*, not as a current weakpoint.

## TL;DR — ranked

| # | Weakpoint | Renderer(s) | Measured cost | Status |
|---|---|---|---|---|
| 1 | Vulkan CPU draw preparation per draw | Vulkan | ~4.0–5.8 µs/draw instrumented (≈13–15 ms at 3,000 draws); needs ≲2–3 µs/draw for 60 fps there | Open, largest bucket |
| 2 | Universal descriptor layout blocks push descriptors | Vulkan (also Mesa pools) | Set 0 allocated ~every draw, pushed ~never; 61 KB/set on RADV, ~14 pools at 70 residents | Open, structural |
| 3 | Serial replay: guest cannot run ahead of the render thread | Both (worst on Vulkan) | Replay length *is* frame time; historical queue drains cost 28.31 ms/frame in the worst window | Partly fixed (Phase 1); Phase 1b open |
| 4 | Framebuffer/target churn in the busiest views (issue #7) | Both, measured on GL | 7,300 draws/frame: ~15 ms replay + ~15 ms driver thread; 0.4–0.75 s freezes, 20–58k page faults | Open |
| 5 | Buffer streaming (`ring_put`, kept ranges) and the write watch | Vulkan mainly | Buffers still the largest prep bucket (~1.6 µs/draw after the negative cache); thousands of bytes copied per draw | Open, shrinking |
| 6 | Texture creation/upload at first use; scene-load hitches | Both (Vulkan profiled) | Load window 18.9–31.3 fps (excluded from steady-state numbers); one frame uploaded 378 textures / 248.3 ms | ASTC decode fixed; ordinary streaming spikes open |
| 7 | OpenGL frames are wait-bound, not prep-bound | OpenGL | SyncWait spin ~14 ms at ~5,000 draws; prep cuts of 9–19%/draw changed whole-frame fps by ~0 | Open, different shape than Vulkan |
| 8 | Driver-thread costs and platform spread | Both | Driver calls ~40% of a core in the busiest GL view; AMD GL unusable (crash/1 fps); Android gfxstream 3–10 fps | Open / platform-dependent |
| 9 | No Switch 1 baseline in the logs, and no measurements above the capture settings | — | All headline numbers are one PC (RTX 3070) at 1280×720, resolution scale 1.00 | Measurement gap |

## 0. What "better than Switch 1" means in these logs — and what it does not prove yet

- The game's own frame loop caps at **30 fps** (`DEVELOPMENT.md`, "State at 1.0.3"). There is
  **no Switch hardware capture in `build/logs/`**, so there is no per-scene Switch frame-time
  baseline to compare against — docked vs handheld, and any dynamic resolution the console
  applies, are simply not measured here.
- On the test PC (i9-9900KF, RTX 3070, 1280×720 windowed, vsync off, resolution scale 1.00),
  steady-state busy-island windows already exceed that 30 fps cap: Vulkan **35.9–48.1 fps at
  2,696–4,185 draws/frame** (`game_20261214_175409.log`) and OpenGL **50.9–56.9 fps at
  2,515–3,216 draws/frame** (`game_20261214_151442.log`).
- That is *not* the same as "better than the original hardware" everywhere:
  - the **scene-load window** ran 18.9–31.3 fps (frames 900–1800, up to 5,544 draws/frame);
  - the **busiest views** (issue #7, up to ~7,300 draws/frame) freeze for 0.4–0.75 s;
  - heavier steady windows have dipped to ~30.5 fps at 4,038 draws (`game_20261214_160551.log`)
    and 32.5 fps at 4,172 draws (`game_20261214_171748.log`);
  - weaker targets (Steam Deck, integrated GPUs, Android) are not proven at these numbers —
    see weakpoint 8.
- Menus (~10 draws/frame) run at ~59–60 fps on both renderers and say nothing: the port paces
  to a 60 Hz clock, so nothing in these logs demonstrates >60 fps anywhere. "Better" in this
  document therefore means **holding frame rate in the worst scenes**, not beating a cap.

## 1. Vulkan CPU draw preparation — the main limiter

Vulkan busy frames are CPU-bound in preparation, not GPU-bound: draw preparation was
24–30 ms of a 35–40 ms batch replay while GPU work itself needs only ~5–9 ms/frame
(`RENDERER_PERFORMANCE_LOG.md`, TL;DR and Dec-14 profiles). In per-draw terms:

- Dec-13 baseline: **~6.4–7.0 µs/draw**, ≈70% of replay (`game_20261208_162025.log`).
- After the Dec-14 overhaul and CPU batches: part medians ~4.85 µs/draw
  (`game_20261214_125749.log`: buffers 2.07, textures 1.10, descriptors 0.70,
  pass+pipeline 0.49, vertex input 0.19, stages 0.07, push 0.03), down to ~4.0 µs/draw in the
  CBNEG A/B on-windows (`game_20261214_171338.log`). Instrumented numbers carry ~1.7–2.0 µs/draw
  of profiler overhead, so segment A/Bs — not raw totals — are the evidence. The vertex-input
  segment (~0.2 µs/draw) got two exact-repeat cuts on 2026-12-15 — a description cache keyed on
  its raw inputs (`SSBU_VK_VIDCACHE`) and a descriptions-only repeat skip (`SSBU_VK_VIDSPLIT`) —
  worth ~0.04 µs/draw combined in same-run A/Bs; the segment is mostly the buffer bind itself.
  Pass-begin (~0.25–0.45 µs/draw) was attributed the same day: at ~0.1–0.14 passes/draw its largest
  slice is `vkCmdBeginRendering` driver work inherent to the game's target-switch rate, with the
  remaining host slices ≤0.07 µs/draw each — no safe cut found (performance log, 2026-12-15 (4)).
- Why it is still not enough: at 3,000 draws/frame, 60 fps allows 16.7 ms total;
  preparation alone is ~15 ms. The log's own arithmetic: 60 fps at 3,000+ draws needs
  prep ≲2–3 µs/draw, currently ~4–5.
- OpenGL's equivalent is ~1.8–2.2 µs/draw of preparation (~2–3 µs/draw including in-submit
  waits), which is why at matched ~2,600–2,800 draws OpenGL runs ~54 fps where Vulkan runs
  ~44–48 fps. The gap is per-draw CPU work on the Vulkan replay path, not GPU throughput,
  resolution, or any graphics setting.
- Draws cannot simply be merged or reordered to fix this: the plan forbids changing pass
  boundaries, draw order, blending, feedback, or image layouts, so every remaining saving
  has to come from doing the same preparation cheaper.

## 2. The universal descriptor layout blocks push descriptors (and inflates pools)

- All stage libraries share one universal layout (66 bindings declared, 640 samplers).
  Counters: set 0 is **allocated for 1.0 of draws, pushed for 0.0** — buffer bindings exceed
  32 on ~99.7% of draws, so push descriptors almost never engage
  (`game_20261214_000543.log` / `..._000819.log` profiles). Each draw therefore pays
  allocate/build/update/bind on set-cache misses (~0.7–0.9 µs/draw descriptors bucket);
  set recycling (`SSBU_VK_SETRECYCLE`) already removed most *allocations*
  (800–1,600/frame → 57–59/frame) but not the update/bind work.
- The structural fix — splitting the set/layout by stage so push descriptors can engage —
  changes every shader's bindings and has not been done. Until then this per-draw cost is
  near-irreducible (log's wording: "mostly driver alloc/update/bind on set-cache misses").
  The host-side bookkeeping around it got cheaper on 2026-12-15: the set-0 cache build and
  write list are now taken from the just-built `bufs[]` instead of rescanning both stages'
  bitfields twice (`SSBU_VK_BSET0FAST`), −0.10 µs/draw in a same-run A/B — the driver
  update/bind work itself is untouched.
- Pool cost on other drivers: Mesa charges every descriptor a layout declares, so one set
  costs ~61 KB on RADV whatever the draw uses; a busy 70-resident frame fills ~14 pools,
  and a real Steam Deck ran out of the 16 once allowed (issue #45,
  `DEVELOPMENT.md`). NVIDIA's driver does not stop at pool sizes, and exact-size pools were
  rejected there with `VK_ERROR_OUT_OF_POOL_MEMORY`, so pools stay generous.

## 3. Serial replay — the guest cannot run ahead

- The game remakes ~22 render targets every frame (a frame graph: new texture objects over
  the same memory), submits one big command list, and presents. The guest cannot start the
  next frame before the replay of the current one finishes, so **the replay's length is the
  frame time** (`DEVELOPMENT.md`, "The frame"; `vpool_*` in `nvn_vk_draw.c` reuses the
  images). Any stall on the render thread is therefore directly visible as frame time;
  there is no idle GPU-side queue to absorb it.
- The worst form of this was the synchronous queue drain: `tex_finalize()` alone accounted
  for **28.31 ms/frame** of guest-thread wait in the busiest captured window (frame time
  61.98 ms, replay 44.24 ms, `play_20261129_030328.log`). Phase 1 replaced the drains with
  ordered deferred jobs and removed ~3.8 µs/draw in a controlled A/B
  (`SSBU_VK_DEFER_MUT`, barrier cost 15.03 ms → 0 in the heavy window).
- Still open (Phase 1b in `VULKAN_PERFORMANCE_PLAN.md`): `tpool_finalize()` and
  `spool_finalize()` in `runtime/nvn_gl.c` still call `gl_barrier()` unconditionally, as do
  queue/window finalize. They are rare compared with per-draw finalize, but each one drains
  everything queued so far.

## 4. Framebuffer and render-target churn — the busiest views (issue #7)

- At ~7,300 draws/frame the replay and the driver's own thread take ~15 ms each, and
  changing the view makes hundreds of new framebuffers. Freezes of 0.4–0.75 s came with
  20–58 thousand page faults while the render thread waited in the driver
  (`DEVELOPMENT.md`, "Open: the busiest views").
- Reproduced on the test machine (`build/saves/full70`, noon, after `Q`: 5,000–5,600
  draws/frame, 20–22 ms/frame, GPU at 40%, half resolution no faster). Render-thread split
  that day: driver calls ~40%, `arena_put` 14%, write-watch wait 7–9% of one core.
  Barriers were measured and exonerated there (330 → 112 per frame saved 0.7 ms).
- This is the worst-case scene class for "better than Switch 1": steady-state numbers
  exclude it, and it is exactly where a console's fixed-function pipeline does not pay
  per-framebuffer creation, image-view, and page-fault costs the way a PC driver does.

## 5. Buffer streaming and the write watch

- Vulkan preparation's largest remaining bucket is buffers: stream-ring lookups/copies plus
  kept-range validation. History in the log: buffers 2.15 µs/draw pre-CBNEG, of which the
  kept-buffer fallthrough alone redid three walks on 3.64 calls/draw; the negative cache
  (`SSBU_VK_CBNEG`) cut buffers to 1.60 µs/draw (−23%) and total prep by ~25% in the
  alternating-window A/B. `ring_put` itself remains ~0.65 µs/draw of probe+copy even after
  the bounded-collect and versioned-upload cuts, copying on the order of 2.3–2.9 KB/draw. Attributed
  on 2026-12-15 (performance log (5)): ~0.4 copies/draw of real data plus one probe cache line per
  range is most of what is left — the rest of the measured figure is profiler `tk()` overhead, and
  both front-cache ideas for the probe (per-range cache, MRU) measured at or below drift noise.
- The kept/trusted decision depends on the **write watch**: one scan per batch over guest
  pages; a range is trusted only when the last scan that applied asked for its chunks
  (`DEVELOPMENT.md`, "Write watch"). That scan is correctness-sensitive — shortcutting it
  was explicitly ruled out in the log — and it is 7–9% of a core in the busiest view. The
  *validation* side got cheaper on 2026-12-15 without touching the scan: the sampler memo,
  `ring_put` reuse and the `bx_scan` memo now ask the bounded question (`SSBU_VK_WWLE`) —
  trusted and newest stamp still <= the remembered one — stopping at the first page past
  the limit with identical decisions, and the region scan gained a containment-checked
  last-region hint. In same-run A/Bs the cross-batch validation segment fell 0.15 → 0.11
  µs/draw (details in the performance log); the scan itself remains the cost.
- Without a write watch (Android, Linux before 6.7; `SSBU_NO_WRITEWATCH=1` simulates it),
  change detection falls back to hashing: textures are polled less and less often
  (`cold_n`) and large linear textures are compared in stripes
  (`tex_stripes_changed`; the font's 16 MB glyph atlas was nearly all of the hashing).
  That trades CPU for stale-texture risk on exactly the platforms with the least CPU to spare.

## 6. Texture creation at use and scene-load hitches

- `vt_get` on a resolve miss is mostly *real work* — texture creation, upload, view
  creation, layout transition — not lookup overhead (`SSBU_TEXPROF` in
  `game_20261214_112534.log`); texture resolves remain ~1.0–1.5 µs/draw with spikes on
  genuine creation. Exit totals from the newest clean capture show the churn scale:
  118,507 textures made or read at their use (2,441 ms) in one 150 s run
  (`game_20261214_175409.log`).
- The load window is excluded from steady-state numbers for a reason: frames 900–1800 ran
  18.9–31.3 fps at up to 5,544 draws/frame. The sized cause there was first-use ASTC reads
  on this GPU (no ASTC texture support): 1,131 ms of reads in frames 900–1200 and 1,971 ms
  in 1200–1500, 4,344 ms of at-use uploads over frames 600–2400, one frame at
  378 textures / 248.3 ms. GPU ASTC decode (`SSBU_VK_GPU_ASTC`) cut those reads to
  47.0 ms / 19.6 ms and was verified texel-exact on 3,000 level parts
  (`game_20261214_174724.log`) — but ordinary first-use streaming can still spike when a
  scene first touches ~100 MB of textures (87 textures / 99.1 ms at frame 2941 in the same
  profile), and 3D ASTC textures keep the software decoder.
- Note what it was *not*: pipeline holds stayed at 0 and shader-module buckets at 0.00 ms
  in that profile, so shader compilation on the render thread was not the load hitch on
  this machine. Cold pipeline-cache cost (first run with an empty `build/cache/vk`) is not
  separately measured in these logs.

## 7. OpenGL is wait-bound — a different ceiling

- Busy OpenGL frames spend their time waiting, not preparing: guest SyncWait spin
  (`wait-other` ~14 ms/frame at ~5,000 draws) plus the host's adaptive interval-1/2 pacing
  dominate a ~31 ms frame whose actual prep is ~11 ms (`game_20261214_144602.log`).
  The Dec-14 OpenGL submit cuts (cross-batch handle memo, change-only texture tables,
  stamp-validated arena front-cache) reduced vertex-buffer preparation 9–19% in the
  same-binary A/B (`game_20261214_145937.log` vs `game_20261214_150243.log`) with
  **no whole-frame change**, because the wait structure, not prep, sets the frame time.
- Steady-state consequence: busy OpenGL alternates the game's minimum interval 1 and ≈2,
  so it sits at ~51–57 fps rather than a flat 60 (`game_20261214_151442.log`). Fixing
  Vulkan-style prep cost does nothing for this; it needs pacing/wait restructuring, which
  risks changing game timing behaviour.
- OpenGL frame cost memory of the baseline capture: `submit` ≈5.8–9.0 ms (≈1.5–2.2 µs/draw),
  `present` ≈1.9–2.1 ms, `wait-other` ≈2.9–5.2 ms, `arena` ≈0.6 ms, `texupload` ≈0.4–0.8 ms
  (`game_20261213_234225.log`).

## 8. Driver-thread costs and platform spread

- In the busiest GL view the driver thread itself is a co-limiter (~40% of one core in
  driver calls, ~15 ms/frame alongside replay — weakpoint 4). Framebuffer completeness
  checks (`glCheckFramebufferStatus`) wait on the driver's thread in busy views and are
  throttled for exactly that reason; FBO eviction under target churn adds more.
- Renderer availability is platform-shaped, which caps "better than hardware" claims to
  specific machines:
  - **AMD OpenGL** crashes or runs at ~1 fps on this game — AMD must use Vulkan, where the
    feedback-copy paths (colour copy on Intel, depth copy on AMD for sampled-while-bound
    targets, issue #41) apply. Forcing those copies on an RTX 3060 measured no frame-time
    change, so their cost on the affected vendors is unmeasured, not proven free.
  - **Steam Deck / Mesa**: the 640-sampler universal layout and pool charging of weakpoint 2;
    a Deck ran out of descriptor pools once.
  - **Android**: every Vulkan call goes through gfxstream; the game runs at 3–10 fps
    however fast the host is, plus the no-write-watch fallback of weakpoint 5.
  - **Linux without a GPU** (WSL + lavapipe): LLVM spends an hour on single shaders;
    `SSBU_VK_NODRAW=1` runs at speed but says nothing about pictures.
- Single-GPU caveat overall: every headline number in the logs is one RTX 3070 +
  NVIDIA 610.88. AMD/Intel/Linux/Deck numbers will differ (log caveats), and none of them
  are in these captures.

## 9. Measurement gaps that limit any "better than Switch 1" claim

- **No console baseline** (weakpoint 0): no Switch frame times, no docked/handheld split,
  no console dynamic-resolution behaviour in the logs.
- **One capture configuration**: 1280×720 windowed, resolution scale 1.00, vsync off,
  docked. GPU work is only ~5–9 ms/frame there, so nothing in the logs measures whether
  the GPU becomes the limiter at higher resolutions — the CPU weakpoints would be exposed
  first, then this unknown.
- **Scene divergence**: the island route is not frame-identical between runs; cross-run
  fps comparisons at different draw counts are invalid, and instrumented runs add
  1.7–2.0 µs/draw. Only same-run alternating windows (`=2` switches) support clean claims.
- **Machine noise**: other programs on the same PC swing numbers ~30%; one Dec-14 run was
  uniformly ~3× slower (15 µs/draw) because a background `git pack-objects` ate ~5 cores
  ("system CPU 99% busy") — discarded, but a reminder that single runs prove little.
  `PLAYTEST.md` encodes the hygiene rules (pristine save, clean exit, idle machine,
  steady-state island windows only, menus never quoted).

## Appendix — already fixed; do not re-chase these

| Fix | Measured effect | Rollback |
|---|---|---|
| Phase 1 deferred texture/pool mutation | Barrier cost 15.03 ms → 0 in the heavy window; ~3.8 µs/draw | `SSBU_VK_DEFER_MUT=0` |
| Submission splitting (historical 250-draw threshold, at pass boundaries) | On the 2026-12-14 720p profile, wait-for-GPU 12.59 → ~2.4–3.5 ms/frame busy; on the 2026-12-28 RTX 3070 1440p replay, split 0 used about half as many submissions and had lower prep time, with non-matched scenes | NVIDIA defaults to no draw-count splits; `SSBU_VK_SPLIT=250` restores the historical threshold |
| Live compute-buffer index + search cache | ~80–155 entries walked/draw instead of ~350–380; ~0.1–0.2 µs/draw | `SSBU_VK_LIVEIDX=0` |
| `bx_scan` TEX.B-skip + write-watch memo | ~1.1 µs/draw at stake; memo hits ~10–30% of calls (~0.05–0.15 µs/draw net) | `SSBU_VK_BXSKIP=0`, `SSBU_VK_BXWW=0` |
| Merged/bounded `cb_assemble`, sorted kept index | Assemble 1.00 → 0.39 µs/draw; kept-scan iterations ~317/draw → ~0 | `SSBU_VK_CBASM2=0`, `SSBU_VK_CBKEPTRANGE=0`, `SSBU_VK_CBKEPTIDX=0`, `SSBU_VK_CBASMBOUND=0` |
| Bindless-scan bloom prefilter | `bl_scan` 0.35 → 0.11 µs/draw in its A/B | `SSBU_VK_BLBLOOM=0` |
| Bindless-scan id-bounds prefilter | `bl_scan` −10–18% per word in `=2` A/Bs (~0.02–0.04 µs/draw); ~30% of words rejected by the exact tex ≤33023 / sampler ≤~545 table bounds | `SSBU_VK_BLID=0` |
| Per-pass pipeline-target cache; repeat bind skips; versioned `c2` uploads | Small segment wins, validated in the Dec-14 CPU batch | see log |
| Universal-layout set recycling | 800–1,600 allocations/frame → 57–59; set-0 allocate 0.15 vs 0.24–0.25 µs/draw | `SSBU_VK_SETRECYCLE=0` |
| Cross-batch sampler memo | Misses 0.50 → 0.10/draw; textures −13%, total prep −4% | `SSBU_VK_RESMEMO_XB=0` |
| Kept-fallthrough negative cache | `cb_assemble` calls 3.95 → 0.23/draw; buffers −23%, total prep −25% | `SSBU_VK_CBNEG=0` |
| GPU ASTC decode (no-ASTC GPUs) | Load-window ASTC reads 1,971 ms → 19.6 ms (frames 1200–1500); texel-exact check | `SSBU_VK_GPU_ASTC=0` |
| OpenGL handle memo / texture-table dirty skip / arena front-cache | Vertex-buffer prep −9…−19% (whole-frame unchanged: wait-bound, weakpoint 7) | `TOMO_HMEMO=2`, `TOMO_TEXDIRTY=0`, `TOMO_AFRONT=2` |

## How a future fix proves itself

1. Same pristine-save route, both renderers, machine verified idle; quote steady-state
   busy-island windows with draws/frame, never menus (`PLAYTEST.md`).
2. For per-draw claims, a same-run alternating-window A/B (`=2` switch) or matched
   `DRAWPROF` segments — cross-run fps at different draw counts is not evidence.
3. Update `README.md`'s table row for the measured renderer only, and append the
   per-window detail to `RENDERER_PERFORMANCE_LOG.md`.
4. To claim "better than Switch 1", first capture the baseline the logs currently lack:
   the same scenes on hardware, docked and handheld, at the console's own resolutions.
