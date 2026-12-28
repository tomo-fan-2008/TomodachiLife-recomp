# Performance Comparison: Eglantine vs. Our Vulkan Backend

Research date: 2026-12-26

Pinned revisions: Eglantine `e86619f0df020ddaf33cc7ebf64498fe44177571`;
our committed backend `HEAD` `fb07875`. Our working tree has unrelated
uncommitted edits (including a replaced `runtime/nvn_vk_draw.c`); all
"our" line/function references below are from `git show HEAD:...`, not the
dirty working tree.

Companion documents:
[EGLANTINE_RESEARCH.md](EGLANTINE_RESEARCH.md) and
[IMPLEMENTATION_PLAN.md](IMPLEMENTATION_PLAN.md).

## 1. Measurement baseline and the actual bottleneck

Reference machine (from project docs): i9-9900KF, RTX 3070 8 GB, 20 GB DDR4,
Samsung 980 NVMe, Windows 10, NVIDIA 610.88 (Vulkan 1.4.341 / OpenGL 4.6.0),
1280x720 windowed, vsync off, resolution scale 1.00, recorded island route,
pristine save, machine idle. The static recompiled game submits NVN work to our
C front end; Vulkan and OpenGL share the same architecture boundary.

Current clean captures (from `README.md` and
[`docs/RENDERER_PERFORMANCE_LOG.md`](../RENDERER_PERFORMANCE_LOG.md)):

| Renderer | Capture | Busy-island result | Caveats |
|---|---|---|---|
| Vulkan | `game_20261225_021421.log` | **46.1–58.8 FPS at 1,944–3,668 draws/frame**; worst steady window 46.1 FPS at 3,427 draws/frame; 1% lows 14.8–45.3 FPS; worst steady p99 67.6 ms; four single-frame stutters up to 171 ms | Default settings as found (`latency = lowest`, stats overlay on); no profiling flags; route replayed from recorded hand-played tour |
| OpenGL | `game_20261214_151442.log` | **50.9–56.9 FPS at 2,515–3,216 draws/frame**; worst 50.9 FPS at 3,149 sampled draws/frame | Prior capture, not frame-matched; busy frames are SyncWait/interval-bound |
| Vulkan menus | same 2026-12-25 capture | 60.0 FPS at ~10 draws/frame | Menus are not the bottleneck |

Before comparing renderers, reproduce baselines: our newest Vulkan capture is
CPU-preparation-bound, while the OpenGL capture is wait/SyncWait-bound.
Matched-draw comparisons are directional; no current same-run Vulkan-vs-OpenGL
interleaved benchmark exists.

### 1.1 Why Vulkan is slower than OpenGL on this machine

Documented diagnosis (`README.md`; Dec-14 log):

- **Vulkan is CPU-bound in draw preparation**, not GPU-bound. Instrumented
  preparation is about **4.0–5.1 µs/draw** depending on scene (~12–15 ms/frame
  at 3,000 draws), while GPU work is only ~6–8 ms/frame. After submission
  splitting (`SSBU_VK_SPLIT`, default 250 draws at pass changes), wait-for-GPU
  is ~2.4–3.5 ms/frame, down from ~12.6 ms/frame.
- **OpenGL's submit path is much cheaper**: submit ~1.5–2.2 µs/draw, or
  ~2–3 µs/draw including in-submit waits, with preparation alone ~1.8–2.2
  µs/draw. Its busy-frame cost is dominated by guest SyncWait spinning and
  adaptive pacing, not draw preparation.
- Instrumented Vulkan draw-preparation buckets from the Dec-14 profiling run
  (before later cuts; useful for ranking, not exact today): descriptors
  ~0.9 µs/draw, textures ~0.8 µs/draw, buffers/`ring_put` ~0.4 + copies ~0.4
  µs/draw, pass ~0.5 µs/draw, stages/push constants small. The log also
  records ~4.85–5.2 µs/draw total instrumented with ~1.7–2.0 µs/draw
  profiler overhead; these are for locating cost, not headline FPS.

**Metric caveat to resolve in the next baseline:** one earlier summary line in
`README.md` reports "per-draw preparation at >=3,000 draws is a median
2.00 µs/draw (vs 2.35 previously)" for an older capture, while the current
diagnosis paragraph and Dec-14 log report 4.0–5.1 µs/draw instrumented. The
difference likely reflects route/metric/instrumentation differences and the
later submission-splitting and cache changes. Do not mix the two definitions.
The implementation plan starts with a fresh, consistent measurement so every
optimization is judged against one baseline.

The cost is therefore not Vulkan API overhead in general: our Vulkan backend
performs explicit per-draw pipeline/stage resolution, buffer/ring resolution,
texture/staging validation, descriptor preparation, state checks, pass setup
and command recording in C on the render thread. OpenGL's driver hides part of
that work behind a mature state/command path and our GL path is bound by a
different synchronisation pattern. Eglantine's NVN Vulkan path reduces CPU
per-draw work through persistent planning and descriptor/pipeline architecture;
that is the gap our comparison focuses on.

## 2. Side-by-side optimization comparison

Our committed backend references (all `runtime/nvn_vk_draw.c` at `HEAD` unless
noted):

- Device/features/extensions: lines 40–172; descriptor pools/ring/state:
  ~283–331; `slot_wait` 416; `cmd_begin` 449; `cmd_submit` 491;
  `cmd_wait_all` 510; stream ring `ring_raw` 515 and `ring_put` 653–727;
  pipeline libraries `VK_GPL_DEFAULT 2` ~76–92.
- Pipeline/stage creation: `stage_texb`/`bx_scan`/`vstage_get` 2110,
  `module_from_glsl` 2069, `pipe_get` 2209, `pipe_make` 2294, `pkey_targets`
  /`pkey_targets_of` 5291–5312.
- Draw path: `draw_prepare` 4733–5228 (stage variants, sampler resolve,
  `pass_begin` 2519, pipeline lookup/bind, dynamic state, vertex-input cache,
  push-constant skip, descriptor set 0 bindless/universal path, texture set 1
  list compare, `vkUpdateDescriptorSets`/`vkCmdBindDescriptorSets`), `set_alloc`
  2726, `exec` 5731, `replay` 6059, `fsw_flush` SSBO writer barrier, pass
  splitting at 250 draws.
- Async support: `nvn_vk_m4.c` (worker queues, stage/pipeline translation,
  GPL stage libraries, prediction/prefetch/prewarm, holds), `nvn_vk_prewarm.h`,
  `nvn_vk_store.c` (`SSBU_VK_STORE_THREADS`), `nvn_vk.c` dispatch/init.
- Front end/job model: `runtime/nvn_gl.c` (`gl_run`/`gl_post` job queue,
  replay), `runtime/nvn_front.h` backend ops. OpenGL uses the same front end
  with a separate simple path.
- Existing flags (non-exhaustive) show where work is already optimized/rolled
  back: `DEFER_MUT`, `SPLIT`, `RESMEMO`, `CBNEG`/`CBNEGRING`,
  `RINGOFF`/`RPLAST`/`RINGKEEP`, `PUSHSKIP`, `BSET0`/`BSET0FAST`,
  `VIDCACHE`/`VIDSPLIT`, `BLID`, `SETRECYCLE`, `LAYERED`, `GPU_ASTC`,
  `WWLE`, `TEXDIAG`, `FASTDRAW`, `ACD_CHECK`, `CBMERGE`, `FSW`, `GPL`, and
  OpenGL `TOMO_*`.

### 2.1 Comparison table

Columns: **Eglantine** = mechanism/source; **Our current handling** = at HEAD;
**Transfer verdict** = Direct / Adaptable / Idea-only / Not applicable;
**Expected impact** = engineering estimate unless marked measured, to be
validated by A/B; **Complexity/Risk**.

| Area | Eglantine mechanism (source) | Our current handling (HEAD) | Transfer verdict | Expected impact | Complexity / risk |
|---|---|---|---|---|---|
| Submission pacing | Isolated policy: `SubmitAtEventWait`, `ReadyBatchDue`, `BusySubmitDelayUs`, `CoalescedEarlySubmitDue` (`nvn_submit_policy.h`); chunked scheduler `vk_scheduler.*` | One command buffer per slot, 8 slots, slot fences; pass splitting at 250 draws (`SPLIT`, default); submissions at pass changes; `SSBU_VK_EVENT_SYNC` etc. | **Direct algorithm / adaptable policy** (license + small port) | Low–medium: fewer idle waits/better overlap; little effect on prep-bound steady cost; may reduce hitches | Low complexity; low–medium regression risk (sync ordering, latency). Isolate with flag |
| Multi-threaded command recording / NX2 GPU split | Chunk scheduler, parallel recording, GPU/presentation thread split in NX2 path | Single render thread records C command buffers; workers only translate/prepare pipelines/stages | **NX2 split not applicable**; scheduler chunking idea-only for now | N/A for thread split; potential hidden CPU headroom if prep parallelized, but per-draw C state is not trivially parallel | Very high architectural change; not justified before descriptor/state cuts |
| Pipeline key size / prefetch | Static/dynamic split (`nvn_pipeline_state.cpp`); prediction/prefetch (`nvn_pipeline_cache.cpp` 1408–1457, `PrefetchGraphics` 2118); disk cache/saved recipes (`nvn_pipeline_cache_disk.cpp`); GPL (`nvn_pipeline_gpl.cpp`) | Already: workers in `nvn_vk_m4.c`, GPL stage libraries default mode 2, `SSBU_VK_PREWARM`, `SSBU_VK_PREDICT`/`CSCAN`, pipeline disk cache `pipes.bin`, pass-target memo, dynamic state 3 where supported; fallback holds/wait on missing | **Concept parity / adaptable tuning** | Low–medium: fewer runtime holds/stage builds; current busy frames likely already warm; mainly first-use/fight hitches | Medium complexity; low risk if flag-gated; link-time optimization of linked pipelines is **not** promising (Eglantine measured no benefit, more holds) |
| Descriptor allocation/binding | Descriptor-buffer ring (`vk_descriptor_buffer.*`), update templates (`nvn_descriptor_template.h`), batched `CommandStream::QueueTemplate`/`PushTemplate`, cached set binds, `PushPlan` | Set 0: `VK_KHR_push_descriptor` when layout fits (`has_push`/`push0`), else universal-layout recycled sets after slot wait (`set_alloc` 2726, `BSET0`/`BSET0FAST`/`SETRECYCLE`). Texture set 1: cached 4096-slot set + list compare and per-draw `vkUpdateDescriptorSets`; bindless scan helpers exist (`bl_*`, `BLID`, bloom) | **Idea adaptable in pieces**; full descriptor-buffer/bindless needs C++/feature-gated rewrite | **Medium–high**: descriptors were ~0.9 µs/draw in older profile; batching/reducing updates and binds could remove roughly 0.2–0.4 µs/draw (estimate), ~0.6–1.2 ms/frame at 3,000 draws | Medium complexity for template/batching; **high** for descriptor-buffer/bindless architecture; medium–high risk (layout compatibility, lifetime/epoch invalidation, fallback devices). Highest-value medium-term target |
| Pass-bound state elision | `PassBoundState`: skip redundant descriptors, push constants, bindless set, vertex streams/index buffer within a pass; `ReplaceDynamicState` | Per-draw caches: `SSBU_VK_PUSHSKIP` (24-byte push constants), `VIDCACHE` vertex input, `BSET0`/`BSET0FAST`, texture set cache; many broader micro-caches recently reverted (`56ed1c8`, `73e9e88`, `e99e96a`, `fe451ef`, `bb9dcb8`, `624e597`, `33966e0`) | **Adaptable idea**, but must be a structured pass-scoped snapshot, not another ad hoc `memcmp` layer | **Medium**: dynamic-state/push/vertex/descriptor redundant-write removal; roughly 0.2–0.5 µs/draw plausible (estimate) | Medium complexity; **high correctness risk** as recent reverts show (stale cache across same-command-buffer/menu/pass boundaries). Needs strict invalidation/validation tests |
| Draw plan and validation reuse | `DrawPlan` (`nvn_draw_plan.h`) builds image/range/binding/copy plan; `PrepareDraw` validates and records; fast/delta draw paths (`vk_rasterizer.cpp` 657, 779) | `draw_prepare` resolves everything inline per draw; partial caches for shader variants/samplers/buffers/descriptors; no persistent per-draw plan or validated draw key | **Idea-only / independently implement**; full system too large initially | **High ceiling**: could cut repeated resolution work across thousands of similar draws, but only if repeated signatures dominate; Eglantine measured +8.8% alias/empty skips in one NX2 scene, not transferable as a % | High complexity and very high correctness risk (state equivalence, image/range tracking, barriers, output fidelity). Defer until baseline + small cuts show remaining cost |
| Buffer/range/barrier tracking | `BarrierTracker` range buckets + merge mask; `PassReadTracker`; range/plan-based staging (`nvn_vertex_stage.h` scan/coalesce) | `buf_ref` resolves ranges through stream ring with `CBNEG`/`CBNEGRING`/`RINGOFF`/`RPLAST`/`RINGKEEP` caches and `cb_assemble` scans; `fsw_flush` explicit SSBO barrier (`FSW`); pass splitting reduces wait-for-GPU. No general range conflict tracker or merge pass like Eglantine's | **Idea-only / adaptable later**; small related caches already exploited | Low–medium: our waits are already ~2.4–3.5 ms/frame; further barrier merge may help only if sync still stalls; buffer resolution remains a meaningful prep bucket (~0.4+0.4 µs/draw older profile) | Medium–high complexity and sync correctness risk; only after fresh profile shows remaining wait/build cost |
| Feedback/image copies | In-plan `FeedbackCopy`/`ImageUse`, `PruneFreshFeedback`, `FinishImages`; pass reads/writes ordering | Recent feedback copies: per-draw copies (`f4f8a77`), then write-precise invalidation and vendor gating (`fb07875`). Experiments showed enabling copies broadly dropped fps from ~50–58 to ~27 in a busy window because every retake ends the pass. Flicker issue still has open correctness work | **Idea-only, not near-term** | Negative unless integrated with pass planning; Eglantine's selective plan model is the reason its copies are cheap. Direct transfer risky | High complexity/correctness risk; our copy cost is structural (pass end + barriers), not solved by more caching. Do not repeat broad enablement |
| Vertex input/staging | `ScanPassVertexRanges`, `StagedVertexPages`, `CoalesceVertexStageSources`, GPU `VertexStageGpu::Copy` (`nvn_vertex_stage.*`) | Per-draw vertex-input cache (`VIDCACHE`/`VIDSPLIT`), vertex stage variant cache, stream ring copies with mirror range copy helpers; CPU resolves/stages per draw | **Idea-only / architectural** | Medium–high in draw-heavy titles if vertex staging dominates; our older profile did not rank vertex input as top bucket, so validate first | High complexity and correctness risk; GPU vertex path needs feature/format coverage and fallback |
| Texture decode/upload | Parallel upload/decode workers (`nvn_upload.cpp` 159–405), ASTC GPU decoder + ASTC→BC transcoder (`nvn_astc_gpu.cpp`), BC encoder (`nvn_bc_encode.cpp`) | Already: GPU ASTC decode (`SSBU_VK_GPU_ASTC=0` software rollback, `acd_flush`), BC decode compute, store threads (`SSBU_VK_STORE_THREADS`), per-draw texture resolve and upload paths with caches/verification (`TEXDIAG`, `ACD_CHECK`, `WWLE`) | **Mostly parity / adaptable** | Low for steady busy FPS (already GPU-decoded); medium for load/streaming hitches if CPU decode workers or staging remain | Low–medium complexity; low rendering risk; good for scene-load stutters but not the main 60 FPS gap |
| Storage/mirror/write tracking | Pool mirror pages, `TakePoolCpuWrites`, `ArmPoolMirrorPages`, `PoolWrittenSince`, `SettleLinearWriteback`, `DetectGuestChange`, sparse/hint/eviction (`nvn_storage.cpp`) | Write-watch/deferred mutation (`DEFER_MUT`, `WWLE`), sampled-while-bound invalidation (`fb07875`), ring/FBO/staging caches; snapshot/alias logic in `nvn_gl.c`/`nvn_front.h`; no matching pool-mirror architecture | **Idea-only**; copying architecture would replace our storage model | Unknown / high effort; Eglantine's own hot-pages trial was a regression; sparse/pool assumptions don't map 1:1 | Very high architectural risk; not for incremental work |
| Bindless table | `nvn_bindless.cpp` + `vk_bindless_table.cpp`, epoch snapshots (`BindlessSync` 296) | Bindless scan already exists (`bl_scan`, bloom prefilter, `BLID`), but not a full bindless descriptor table for all texture binds; many draws still populating set 1 and comparing lists | **Idea-only / architectural** (partial parity) | Medium–high if descriptor/state validation is dominant; uncertain without profile | High complexity; requires descriptor indexing/bindless support and fallback; not first |
| Whole-draw fast/delta reuse | `TakeReusableDraw`, fast/delta pipeline reuse, generated indices (`vk_rasterizer.cpp` 657–799, 1999/2099) | No equivalent validated whole-draw cache; `FASTDRAW` existing flag is diagnostic/limited (not a full semantic draw cache) | **Idea-only, high risk** | Potentially high in scenes with many identical draws, but depends on draw distribution; Eglantine verification (430,189 draws, zero mismatches) took a dedicated validation system | Very high complexity/risk; defer behind measurement of duplicate draw signatures |
| GPU thread split / NX2 scheduling | Emulated guest GPU thread queues, macro JIT, NX2 fast paths | Static recompilation has no guest GPU; direct calls + replay thread/job queue (`nvn_gl.c`) | **Not applicable** | N/A | N/A |
| Submission/chunk threads | `vk_scheduler.*`, `sink_gate.h`, multi-thread `CommandStream` | Single render-thread recording; worker threads for shader/pipeline translation and store; 8-slot command buffer ring | **Idea-only**; parallelizing C draw prep is not a drop-in | Potential CPU scalability later, but shared state/validation makes it hard | Very high complexity; not before single-thread prep cuts |

### 2.2 Why our earlier micro-optimizations were reverted

Recent history on our repo includes reverts of:

- repeated pushed-buffer descriptor skips and vertex-input compares (`56ed1c8`);
- whole dynamic-state and vertex-input state version caches (`e99e96a`);
- per-state-version vertex attribute scans (`fe451ef`);
- dynamic-state write skipping (`bb9dcb8`);
- fragment sampler q-flip and tightened state scans (`624e597`).

This is important evidence against copying Eglantine's pass-state elision
naively. Caching a command away is only safe when every piece of state that can
affect it is versioned/invalidated at the right scope (pass, command buffer,
slot reuse, menu/stats-overlay pass, bound target, buffer contents). Eglantine's
`PassBoundState` works because the NVN recorder and `DrawContext` maintain
explicit pass state and reset it at pass boundaries, not because `memcmp` on a
struct is automatically profitable. Our implementation should either build an
equally explicit invariant or leave state writes alone.

Eglantine's own negative trials reinforce this: sampler-binding reuse,
acquire checks, preflush marks, hot-pages movement and link-time optimization
were all measured and rejected when they did not pay off. The right standard
is same-run A/B evidence, not mechanism plausibility.

## 3. Reuse classification (Phase 3)

| Class | Candidate | Notes |
|---|---|---|
| **Directly reusable algorithm** (small, license-compatible, port requires notice) | Submit pacing predicates (`nvn_submit_policy.h`); barrier merge mask policy (`nvn_barrier_track.h`); parallel upload work-splitting pattern/`RunParallel` shape (`nvn_upload.cpp`) | These are small self-contained conditions/algorithms. They still need C rewrites and hookup to our scheduler/ring; preserve upstream SPDX/copyright and commit reference. No whole-file drop-in |
| **Adaptable pattern** | Update-template/descriptor-payload batching idea from `PushPlan`/`CommandStream::PushTemplate`; pass-scoped state snapshot (`PassBoundState`); decoder worker pool; stale-snapshot epoch validation (`BindlessSync`) | Requires adaptation to our C backend, existing Set 0/Set 1 paths and feature gates. Implement behind flags and verify on all supported devices. Eglantine is GPL-3.0-or-later (some files dual GPL/MIT); check each source file header |
| **Independently implemented concept** | Full descriptor-buffer ring (`VK_EXT_descriptor_buffer`), bindless table, `DrawPlan`/range/barrier tracker, fast/delta draw reuse, GPU vertex staging, storage mirror/page model | Architecture-level work; do not copy Eglantine infra. Reimplement subsets in C if profiling later justifies it. Not appropriate as a first step |
| **Not transferable / do not attempt** | NX2 guest-GPU thread split, macro/JIT fast path, sparse/guest pool assumptions tied to emulation, wholesale replace of our storage/sync architecture | Different execution model and high risk |

License reminder: Eglantine is GPL-3.0-or-later and our repo is GPL-3.0, so
code-level adaptation is license-compatible when notices are preserved. Files
are not uniform (some dual `GPL-3.0-or-later AND MIT`, some GPL-only); inspect
the exact file/commit before reuse. No Eglantine code has been copied in this
research phase.

## 4. Realistic achievable gains

These are planning estimates, not measured claims:

- **Budget reality:** at 3,000 draws/frame, 4.0–5.1 µs/draw preparation is
  ~12–15 ms CPU/frame before other frame work. A stable 60 FPS budget is 16.7
  ms total, with GPU work ~6–8 ms and residual waits ~2.4–3.5 ms. A single
  small optimization cannot close that gap. Reaching stable 60 FPS at
  3,000–3,500 draws requires either substantially cheaper per-draw preparation
  (approaching the OpenGL ~1.8–2.2 µs/draw range), better overlap/threading,
  or both.
- **Near-term low-risk cuts** (pass-scoped state elision done safely, descriptor
  batching/recycling improvements, sampler/buffer validation cuts): plausible
  **0.4–1.0 µs/draw** combined if the older bucket split still holds, i.e.
  **~8–25% less preparation** and roughly **1–3 ms/frame at 3,000 draws**.
  Whole-frame gain is smaller where GPU or SyncWait becomes dominant; expect
  improved low-end FPS/hitches first, not automatic 60 FPS.
- **Medium-term descriptor redesign** (update templates/batched writes, then
  optionally a descriptor-buffer/bindless path with fallback): highest likely
  ceiling on desktop NVIDIA, but carries real portability and correctness
  risk. Eglantine's own docs do not give a single transferable descriptor-only
  percentage; measure in our backend before committing to the full rewrite.
- **DrawPlan/fast-delta reuse:** highest potential in scenes with many repeated
  draws, but requires measuring duplicate draw signatures and building a
  semantic equivalence layer. Eglantine measured +8.8% from alias/empty skips
  in one NX2 scene and validates every fast draw; do not promise that here.
- **Upload/decode/staging work:** valuable for load hitches and scene
  streaming, but our steady busy frame is draw-preparation-bound, so it should
  not displace the first steady-FPS work.
- **Eglantine's published gains** (e.g. copy-heavy +38%, DMA full-tile
  27.89→43.51 FPS, thread split +29% in an NX2 race) are on different
  hardware/scenes and in several cases depend on mechanisms absent from our
  static-recomp architecture. They establish that the mechanisms matter, not
  the size of our gain.

**Bottom line:** Eglantine is faster because its renderer converts most
per-draw work into cached/validated plan data and uses a low-overhead
descriptor/pipeline architecture, while our Vulkan backend does explicit
per-draw C preparation on top of a push/update descriptor path. The
transferable near-term wins are descriptor batching/state elision and targeted
resolution caches; reaching 60 FPS at heavy draw counts will require sustained
incremental cuts and probably one architectural step (descriptor buffer or
plan/validation reuse), not a port of Eglantine's NX2 machinery.
