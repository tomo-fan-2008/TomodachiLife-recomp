# Eglantine Rendering Architecture and Optimization Research

Research date: 2026-12-26

## Scope and method

This document studies the Eglantine emulator
(`https://github.com/Eglantine-Community/Eglantine`) to identify why its
Vulkan rendering path achieves better performance than this project's Vulkan
backend, and which mechanisms are realistically transferable to our static
recompilation architecture.

Pinned upstream revisions:

- Eglantine: commit `e86619f0df020ddaf33cc7ebf64498fe44177571`
  (2026-12-24; the `v1.1.0` release is commit `8497127e` in its history).
  Inspected from a read-only clone at
  `C:/Users/boyth/AppData/Local/Temp/opencode/Eglantine`.
- This project ("our implementation"): committed `HEAD` `fb07875`
  (`Vulkan: write-precise invalidation of the sampled-while-bound copies`).
  The working tree contains unrelated uncommitted edits and must not be used
  as the reference for our current Vulkan backend. Committed sources were
  inspected via `git show HEAD:runtime/...` (extracted read-only copies in
  `C:/Users/boyth/AppData/Local/Temp/opencode/tomo_head/`).

All file and line references below point to those pinned snapshots. The
companion documents are:

- [PERFORMANCE_COMPARISON.md](PERFORMANCE_COMPARISON.md): side-by-side
  comparison with our backend, transferability, expected benefits and risks.
- [IMPLEMENTATION_PLAN.md](IMPLEMENTATION_PLAN.md): prioritized roadmap and
  approval-gated implementation units.

This is research and documentation only. No renderer code was changed.

## 1. What Eglantine is, and which parts are relevant

Eglantine is a Nintendo Switch 2 emulator built on a yuzu/Eden-derived
`video_core` (C++ `vk::` wrappers, state tracker, Vulkan rasterizer, pipeline
cache, shader translation). It contains two distinct rendering paths, and
keeping them separate is essential when reasoning about transferability:

1. **NX2 guest-GPU path.** The emulated guest GPU is driven by the game's own
   commands; Eglantine splits work between GPU/presentation fronts, records
   command chunks, and uses guest-facing scheduling (`docs/nx2/`,
   `nvn_context.cpp`, `vk_scheduler.*`).
2. **NVN HLE renderer path.** Switch 1/Switch 2 NVN API calls are intercepted
   by an HLE layer that builds a compact command/op stream, then replays it
   through `Vulkan::Nvn::Context` / `DrawContext` (`nvn_draw.cpp`,
   `nvn_draw_descriptors.cpp`, `nvn_pipeline_cache.cpp`, `nvn_storage.cpp`,
   `nvn_upload.cpp`).

Our project is a **static recompilation** of a single game. Recompiled game
code calls the NVN API directly; our C front end records NVN work and replays
it on a dedicated render thread. We do not emulate a guest GPU command
processor or run guest GPU firmware. Therefore:

- Eglantine's **NVN HLE renderer and Vulkan core** are the relevant comparison.
- Eglantine's **NX2 GPU-thread split, macro/JIT guest GPU work and game-specific
  submit pacing** are mostly architectural context, not drop-in ideas. Only
  general scheduling policies and observation techniques transfer.

## 2. Eglantine architecture relevant to us

### 2.1 Control flow and context

- The NVN HLE layer records/forwards NVN operations into `Vulkan::Nvn::Context`.
  `Context::Impl` owns queues, command buffer acquisition, flights, timelines
  and submission (`src/video_core/renderer_vulkan/nvn/nvn_context.cpp`:
  `Enqueue` line 866, `ReplayMain` 881, `Dispatch` 956,
  `AcquireCommandBuffer` 1424).
- `DrawContext` (`nvn_draw.cpp` / `nvn_draw_descriptors.cpp`) owns the
  per-submission graphics state: pipeline resolution, draw planning,
  descriptor construction, barriers, pass state and draw recording. Key entry
  points include `BeginSubmission`/`EndSubmission`, `BeginPass` line 1083,
  `EndPass` 1406, `PrepareDraw` 2959, `Draw` 3557 and `DrawIndexed` 3598.
- `vk_scheduler.h/.cpp` and `nvn_submit_policy.h` implement chunked scheduled
  work, event/wait handling, deferred flushes and submission pacing. The
  policy header is deliberately small and pure:
  `SubmitAtEventWait` line 11, `ReadyBatchDue` 15, `BusySubmitDelayUs` 20,
  `CoalescedEarlySubmitDue` 27.

**Relevance:** our architecture also has a recording front end and a replay
thread with async submissions, so context/scheduler design and pass-state
boundaries are comparable. Our command recording is single-threaded C in
`draw_prepare`/`exec`/`replay`, whereas Eglantine's C++ `DrawContext` can batch
work and hand chunks to workers.

### 2.2 Pipeline and shader preparation

Eglantine has a layered, asynchronous pipeline/shader system:

- `nvn_pipeline_cache.cpp`: translation entry `Translate` (924), background
  queue `QueueAsync` / `RunAsyncGraphics` (1254–1405), lookup `GetGraphics`
  (1457), build `CompileGraphics` (1700), prediction/prefetch
  `PrefetchGraphics` (2118). Worker setup (around 579–613) runs up to four
  loader threads, up to four async compile workers, one prepare worker and
  optimization workers, scaled by hardware concurrency.
- `nvn_pipeline_state.cpp`: separates static and dynamic state for keys
  (`StripDynamicKeyState` 718, `MakeKeyState` 807, `BuildVertexInput` 842).
  Eglantine deliberately uses Vulkan dynamic state so many draws share fewer
  pipeline keys.
- `nvn_pipeline_gpl.cpp`: `VK_EXT_graphics_pipeline_library` support
  (`CreateShaderSetObjects` 110, `QueueOptimize` 148, `PrepareProgram` 368,
  `WarmShaderParts` 475) and link-time optimization of linked pipelines
  (`DeferOptimize` 318, `ObserveProgram`/`QueueProgramWarmup`/`WarmProgram`
  241–317).
- `nvn_pipeline_cache_disk.cpp`: disk pipeline/Vulkan-cache persistence and
  "saved recipes" (`PostBytes`, `ReadVkCacheBlob`, `WriteVkCache`,
  `QueueSavedRecipe`, `PreloadGraphics`, `BuildSavedGraphics`,
  `ObserveGraphics`, `BuildObserved`, `RunLoader`).
- Upstream history reviewed includes texture-table/redundant-replay work
  (`41a36074`), early submit pacing (`55e147ad`), sparse mip batching
  (`900e993f`), staged vertex validation (`79701bc5`), mirror writeback
  (`5ea75728`), fast-draw deltas (`62ea66b9`, `e26fc76c`), binding reuse
  (`2adbf73f`, `5865a58f`), view formats (`acab4ebc`), mesh indirect in pass
  (`ae997042`), serial span tracking (`a2983973`), page tracking (`1c192cd1`),
  DMA full-tile overwrite (`da51bbbf`), alias/empty-draw skips (`5edd0f30`),
  and the NX2 fast/delta port (`0f87260a`).

**Evidence from Eglantine's own performance notes**
(`docs/nx2/perf-optimization-plan.md` in the pinned clone; different scenes
and hardware, so numbers are directional only):

- Fast-link + dynamic state (GPL) is enabled by default; the OoT test scene
  reported ~1,004 warm pipelines with no runtime build over 2 ms
  (`perf-optimization-plan.md:42`).
- Link-time optimization of already-linked pipelines was measured to cost
  worker time with no GPU-time benefit and more holds, so it is off by default
  (`nvn_pipeline_gpl.cpp:696–707`; `perf-optimization-plan.md` measured
  results).
- Saved recipes and pipeline preloading reduce first-use stalls.
- Async compile workers/holds are measured explicitly rather than assumed
  free.

**Implication for Eglantine's speed:** Eglantine does not just compile shaders
faster; it keeps pipeline keys small, predicts/prepares the common ones ahead
of draws, persists them, and treats hold time as a first-class metric.

### 2.3 DrawPlan, validation and per-draw preparation

The NVN `DrawContext` consolidates per-draw work into a `DrawPlan`
(`nvn_draw_plan.h`; rebuilt in `PrepareDraw`):

- `ImageUse`, `RangeUse`, `ImageBinding`, `FeedbackCopy`, `UniformCopy`,
  retained storage and descriptor-set data.
- `nvn_barrier_track.h`: `BarrierTracker` with buffer-range conflict buckets,
  `BarrierMergeMask` (line 23) merging buffer/inline/adjacent barriers, and
  `PassReadTracker`.
- `nvn_draw.cpp` `PrepareDraw` (2959–3460): resolves pipeline; builds the
  plan; resolves descriptors; handles bindless state; caches per-stream vertex
  inputs (`resolve_input`); stages ranges/mirror data; prepares outside-pass
  feedback copies; handles inline clears; records barriers; writes dynamic
  state only when changed (3266–3378); writes vertex-input dynamic state only
  when dirty (3379–3386); then pushes descriptors and binds state.
- `nvn_draw_descriptors.cpp`: `BuildDescriptors` (926),
  `ResolveStorageBinding`/`MatchesTextures`, `PrepareOutsidePass` (2197),
  `RecordFeedbackCopies` (2054), `PruneFreshFeedback` (2140),
  `WritesOrderedPassReads` (2156), `FinishImages` (2515), `PushPlan` (2556),
  `AllocateSet` (2730), `BindDescriptors` (2763). `PrepareOutsidePass` and
  `FinishImages` decide which image transitions/feedback copies must happen
  before/after a pass.
- `nvn_pass_state.h`: `PassBoundState` skips redundant push constants,
  descriptors, template descriptors, bindless set, vertex streams and index
  buffer inside a pass. `ReplaceDynamicState` (line 22) elides writes only
  when a caller opts into exact comparison. `FeedbackSnapshot`,
  `FlipTargetList` and `ReplaceDynamicState` support pass-bound bookkeeping.

**Implication:** Eglantine's savings come from representing the draw as a
compact plan with explicit range/image dependencies and then binding only
what is still unbound in the current pass. That is a data-model advantage, not
just a collection of `memcmp` caches.

### 2.4 Descriptor management

Eglantine has three descriptor mechanisms working together:

1. **Descriptor-buffer ring** (`vk_descriptor_buffer.h/.cpp`,
   `VK_EXT_descriptor_buffer`): `DescriptorBufferRing` allocates host-visible
   coherent chunks (`vk_descriptor_buffer.cpp`: constructor 18, `EnsureAllocated`
   44, `TickFrame` 99, `Allocate` 113), with multiple frames in flight
   (`FRAMES_IN_FLIGHT = 8`, 2 MiB tiler frame chunks per the header) and
   aligned device addresses. Exhaustion forces scheduler completion rather
   than unbounded growth (`Allocate`, lines 22–33/99–146 in the source).
2. **Update templates and descriptor planning**
   (`nvn_descriptor_template.h`, `nvn_draw_descriptors.cpp`): descriptor
   template layouts pack binding infos into one contiguous scratch buffer;
   `PushPlan` builds one scratch payload, computes its byte size (~2651),
   then either uses `CommandStream::PushTemplate` (2654) or a cached set bind
   (2695), allocates/updates a set (2708/2714), and binds it (2726).
3. **Bindless-table emulation / bindless descriptors**
   (`nvn_bindless.cpp`: `BindlessReady` 155, `BindlessDetachEntry` 251,
   `BindlessSync` 296, `BindlessPrime` 678, `BindlessPrepare` 770,
   `BindlessBind` 808; `vk_bindless_table.cpp`: stand-in creation, sync and
   resolve) plus `CommandStream::QueueTemplate`/`PushTemplate`
   (`nvn_command_stream.h` lines 24–38) to batch descriptor pushes.
   `BindlessSync` caches texture/sampler pool snapshots by pointer, size and
   epoch, invalidating on `texture_epoch` / storage-change / sampler epochs.

**Implication:** Eglantine removes per-draw descriptor-set allocation and
CPU-side descriptor writes from the common path using descriptor buffers,
templates and bindless tables. It also validates snapshots with epochs instead
of replaying whole tables. This is a major architectural difference from our
per-draw push/update/bind path.

### 2.5 Vertex, geometry, upload and storage work

- `nvn_vertex_stage.h` / `nvn_vertex_stage_gpu.cpp`: `ScanPassVertexRanges`
  (line 139), `StagedVertexPages`, `CoalesceVertexStageSources`,
  `AppendVertexStageTasks`, and GPU vertex-to-index/vertex-stage copies
  (`VertexStageGpu::Copy` line 95). Vertex inputs can be validated once per
  pass and staged in pages instead of re-copied/resolved per draw.
- `nvn_upload.cpp`: parallel upload/decode (`RunParallel` line 159,
  `ForUploadSlices` 171, `FillStorageUpload` 405; `DecodePool` worker pool).
  `PlanStorageUpload` splits uploads and decodes across CPU workers.
- `nvn_storage.cpp`: pool-mirror and write tracking (`PollTick` 47,
  `TakePoolCpuWrites` 77, `ArmPoolMirrorPages` 177, `PoolWrittenSince` 243,
  `SettleLinearWriteback` 260, `DetectGuestChange` 303, `EnsureImage` 827,
  `NotifyCpuWriteNow` 1389, `HintColdUploadedGuestRanges` 1595) with page/sparse
  awareness, recycled images and eviction/trimming.
- GPU decoders/transcoders: `nvn_astc_gpu.cpp` (`AstcGpuDecoder`,
  `AstcBcTranscoder`, `PlanMips` 304, `PlanLayers` 357, `Record` 408),
  `nvn_bc_encode.cpp` (`BcGpuEncoder::Record` 412 and `RecordCopy` 63),
  `vk_rasterizer.cpp` (`TakeReusableDraw` 657, `ReportFastDraws` 779,
  draw replay `Draw` 1741).
- `vk_pipeline_cache.cpp`/`vk_rasterizer.cpp` include fast-draw/delta reuse
  and generated-index paths; Eglantine's perf log reports an independent
  verification of 430,189 fast/delta draws with zero pipeline/view/sampler
  mismatches (`perf-optimization-plan.md:369`).

**Evidence from Eglantine's notes (not directly comparable to our GPU/scenes):**

- Copy-heavy scene: 14.29 → 19.74 FPS (+38%) after reducing copy work
  (`perf-optimization-plan.md:64–78`).
- Alias-tick + empty-draw skips: 22.72 → 24.90 FPS (+8.8%) in Donkey Kong
  Bananza (`:366`).
- DMA full-tile overwrite: 27.89 → 43.51 FPS (`:385`).
- O(1) buffer-span finalization: 25.00 → 29.34 HLE presents/s and
  27.34 → 33.74 FPS (`:398`).
- Moving hot pages was a negative result (33.54 ms → 55.81 ms, removed;
  `:50`).
- Coalesced-register experiments were mixed (~48–49 FPS), and sampler-binding
  reuse, acquire checks and preflush marks were measured regressions
  (`:114–130`: 48.44 → 47.01, 49.87 → 47.41, 49.87 → 48.90).
- NX2 GPU-thread split improved Mario Kart World races ~29% (38.9 vs 30.2 FPS)
  in that architecture (`:144`), but this depends on Eglantine's emulated
  guest-GPU split and is not directly ours.

**Implication:** Eglantine treats textures/buffers as tracked storage with
GPU-side decode/staging and page-level write knowledge. Our backend already
has some equivalents (GPU ASTC/BC decode, upload workers, deferred mutation,
write-watch invalidation), so the remaining differences are mostly the
coherence model and range-level planning, not simply "use a GPU decoder".

### 2.6 Submission, barriers and synchronization

- `nvn_command_stream.cpp`: threaded template descriptor command recording
  with fallback to direct recording; `sink_gate.h`.
- `vk_scheduler.cpp`: indexed work chunks, event/wait integration, command
  recording and submission.
- `nvn_submit_policy.h`: decides early submission at event waits, ready-batch
  age, busy delays and coalesced early submission; the policy is kept separate
  from mechanism so it can be tuned/measured.
- `nvn_barrier_track.h`: range-based barrier creation/merging and pass-read
  tracking; `nvn_pass_state.h` tracks `FeedbackSnapshot`/target state.
- Eglantine's notes record both successful and failed scheduling/sync
  experiments; negative trials are retained as warnings, not silently deleted.

**Implication:** Eglantine's synchronization cost is reduced by planning
ranges and pass reads and by not over-submitting; however, its biggest
architectural wins (e.g. NX2 split, emulated GPU threads) are not applicable
to a static recomp. Our recent submission splitting already reduced
wait-for-GPU from ~12.6 ms toward 2.4–3.5 ms per frame, so barrier/scheduler
work has lower expected upside than draw-preparation CPU work.

## 3. What actually explains Eglantine being fast

Synthesizing the source and its own measurements, Eglantine's advantage is
not one trick. In descending order of importance for a comparable NVN workload:

1. **Persistent draw/state/range planning.** `DrawPlan`, range/image tracking,
   `PassBoundState` and fast/delta draw reuse mean per-draw work is mostly
   validation and emitting only changed commands. Our backend performs
   C-level per-draw resolution and descriptor/state preparation directly in
   `draw_prepare` and related helpers.
2. **Descriptor architecture.** Descriptor-buffer ring + update templates +
   bindless tables + epoch-validated snapshot sync eliminate most per-draw
   descriptor-set CPU work and driver calls. Our backend uses push descriptors
   for the common small set, universal-layout recycled sets for larger sets,
   and per-draw texture-set/list comparison; it still pays descriptor work on
   the CPU hot path.
3. **Pipeline preparation ahead of time.** Dynamic/static key separation,
   prediction/prefetch, GPL stage/pair libraries, disk cache/saved recipes and
   background workers keep runtime compiles and holds low. We already have
   workers, GPL default mode 2, warmup/prewarm and disk pipeline cache
   (`nvn_vk_m4.c`, `nvn_vk_prewarm.h`), so this is largely parity in concept;
   Eglantine's key stripping and prefetch policy may still be worth tuning.
4. **GPU-side/parallel texture and vertex work.** ASTC/BC GPU decode,
   transcoding, staged vertex pages, upload worker pools and pool-mirror write
   tracking remove CPU copies and avoid first-use hitches. We have some of
   these (GPU ASTC/BC decoder, store threads, write-watch/deferred mutation),
   but not Eglantine's page-level coherence/staging model.
5. **Scheduling and hold visibility.** Eglantine measures holds, GPU time,
   worker time and negative experiments, and its submit policy is isolated.
   Our recent logs similarly track holds, waits and per-bucket prep; this
   measurement culture is transferable and essential.

## 4. Optimization catalog

| Area | Eglantine mechanism / source | Upstream evidence (caveat: different scene/hardware) | Transferability to us |
|---|---|---|---|
| Submission policy | `nvn_submit_policy.h`; scheduler in `vk_scheduler.*`, `nvn_context.cpp` | Early pacing/batching commits `55e147ad`, `030ed34a`; mixed/negative trials documented | **Idea adaptable** as isolated policy flags; NX2 split not transferable |
| Pipeline key/state | Dynamic/static split `nvn_pipeline_state.cpp`; GPL `nvn_pipeline_gpl.cpp`; disk cache `nvn_pipeline_cache_disk.cpp` | GPL default; link-time opt off after no benefit (`:696–707`); ~1,004 warm pipelines in OoT test (`:42`) | **Mostly parity already**; inspect key/preload policy, avoid NX2-only assumptions |
| Descriptor templates/buffers | `vk_descriptor_buffer.*`, `nvn_descriptor_template.h`, `CommandStream::QueueTemplate`/`PushTemplate`, `PushPlan` | Descriptor-buffer architecture is core; no single isolated measured % in notes | **High-value architectural idea**; direct port requires C++/feature rework; safest first step is batching/reuse within existing Set 0/1 path |
| Bindless table | `nvn_bindless.cpp`, `vk_bindless_table.cpp` | Epoch/binding reuse; negative generic sampler-binding reuse measured (`:114–130`) | **Adaptable later**; needs bindless-capable device path and fallback; not first |
| Pass-bound state elision | `nvn_pass_state.h`, pass state checks in `PrepareDraw` | Eliminates redundant binds/push constants/dynamic state within pass | **Adaptable idea**; our earlier micro-caches were reverted (see comparison doc), so needs disciplined state-versioned design |
| Draw plan/range tracking | `nvn_draw_plan.h`, `nvn_barrier_track.h`, `nvn_draw_descriptors.cpp` | Foundation of many wins; fast/delta verified at 430,189 draws (`:369`); alias/empty skip +8.8% (`:366`) | **Architectural**; a lighter "prepared draw plan" for repeated signatures is feasible later, full system is substantial |
| Barrier merging | `BarrierMergeMask`, `BarrierTracker`, `PassReadTracker` | Range/barrier planning underpins pass work; exact isolated % not given | **Adaptable concept**, but our split submissions already cut waits; defer unless profiling shows build/sync cost |
| Parallel upload/decode | `nvn_upload.cpp` (`RunParallel`, `DecodePool`) | Load-time/hitch reductions; Eglantine perf notes mostly steady-frame metrics | **Direct/adaptable worker pool ideas**, but primarily load-hit stutter not steady 60 FPS |
| GPU decode/transcode | `nvn_astc_gpu.cpp`, `nvn_bc_encode.cpp` | Correctness and load hitch reductions; scaled-copy fix is correctness not perf (`:404`) | **Already present in our code in part** (`SSBU_VK_GPU_ASTC`, BC compute paths); inspect gaps rather than rewrite |
| Vertex staging/pages | `nvn_vertex_stage.*`, `nvn_vertex_stage_gpu.cpp` | Staged vertex validation commit `79701bc5`; shared with NX2 path | **Architectural/adaptable**; medium-high complexity; inspect after steady draw-prep buckets |
| Storage/mirror tracking | `nvn_storage.cpp` pool mirror, page writes, recycle/evict | Negative hot-pages trial (`:50`); writeback/DMA work; many mechanisms NX2/sparse-specific | **Ideas only unless mirror architecture matches**; don't replace our write-watch without evidence |
| Fast/delta draw reuse | `vk_rasterizer.cpp` reusable draws, `nvn_draw*` fast paths | Verified 430,189 draws; alias/empty skip +8.8% (`:366`, `:369`); NX2 port commit `0f87260a` | **High-risk idea-only** for us; needs semantic equivalence checks and validation |
| NX2 GPU thread split / macro JIT | `nvn_context.cpp` queue split, NX2 fast path | ~29% in MKW races (`:144`) | **Not applicable** to static recompilation |

## 5. Licensing, dependencies and portability

- Our repository is **GPL-3.0** (`LICENSE`). Eglantine is
  **GPL-3.0-or-later** (`LICENSE.txt`). The licenses are compatible for
  combining/adapting code if GPL obligations are met.
- Eglantine files carry **per-file SPDX headers**, not one uniform license.
  Examples inspected:
  - NVN perf/upload/storage files often carry
    `SPDX-License-Identifier: GPL-3.0-or-later AND MIT` with copyright
    `seedds (nxnative)` and/or `Vortex727 (FUKKO)`.
  - `nvn_bindless.cpp` is GPL-3.0-or-later-only © 2026 Vortex727;
    `vk_bindless_table.cpp` is GPL-3.0-or-later © Eglantine Emulator Project;
    `nvn_pass_state.h` / `nvn_submit_policy.h` are GPL-3.0-or-later © 2026
    Vortex727 (FUKKO); `nvn_draw_descriptors.cpp` is dual GPL/MIT.
- **Rule before any reuse:** inspect the exact file header at a pinned commit,
  retain copyright and SPDX notices, and document the origin commit/path in a
  comment and/or `NOTICE` if any code is ported. Do not assume the repository
  license overrides a file's explicit header. The MIT option on dual-licensed
  files does not remove the need to preserve notices.
- **Dependencies/infrastructure:** Eglantine's renderer is C++20-era yuzu/Eden
  infrastructure (`vk::` wrappers, `Common`, settings, shader translation,
  `VideoCore`). Our backend is C inside the static recompilation runtime. Direct
  copying of whole files is therefore usually impractical and would drag in
  unrelated infrastructure. Most ideas should be **independently
  reimplemented in our C/Vulkan layer**; small self-contained algorithms can
  be ported with proper attribution.
- **API/device assumptions:**
  - `VK_EXT_descriptor_buffer` is required by Eglantine's descriptor-buffer
    path; we would need runtime feature detection plus a fallback for devices
    without it (NVIDIA RTX 3070 supports modern Vulkan, but portability must
    be preserved).
  - GPL requires `VK_EXT_graphics_pipeline_library`; our backend already gates
    it per device (`runtime/nvn_vk_draw.c` around lines 76–92, `nvn_vk_m4.c`).
  - Extended dynamic state 3, vertex input dynamic state, push descriptors,
    compute shaders and timeline events are all device-gated in our code today;
    any Eglantine-derived optimization must respect the same gating.
  - Worker-thread counts and scheduler policies depend on hardware concurrency;
    Eglantine scales by core count and measures holds. Hard-coded assumptions
    from its NX2 path will not transfer.
- **Generated/nonportable parts:** Eglantine's NX2 macro/JIT and GPU-thread
  queues target an emulated Switch 2 guest environment. Do not port unless a
  distinct design maps to our static-recompiled execution model.

## 6. Research conclusions (input to the comparison and plan)

- Eglantine is faster primarily because it **does less CPU work per draw and
  prepares resources ahead of time**, not because Vulkan itself is faster:
  persistent draw/range/state plans, descriptor buffers/templates/bindless,
  dynamic-state pipeline keys/prefetch/disk cache, GPU-side texture/vertex
  work, and measured hold/worker scheduling.
- The highest-value transferable ideas for our backend are:
  1. descriptor submission/preparation batching and state elision grounded in
     a real per-pass state model;
  2. a lighter draw-preparation plan / validation reuse for repeated draws
     (instead of rebuilding all per-draw work from scratch);
  3. structured buffer/range and vertex preparation reductions (after fresh
     profiling identifies which of our buckets still dominate).
- These are **ideas and patterns**, not drop-in code. Direct sources are C++
  and tied to Eglantine/yuzu infrastructure; we should port small algorithms
  with attribution or reimplement concepts in our C backend. License
  compatibility exists (GPLv3), but per-file notices must be preserved.
- The Eglantine measurements listed above come from its own hardware, scenes
  (including NX2 titles) and different renderer architecture. They justify
  mechanisms and warn about dead ends; they do **not** predict our FPS gains.

See [PERFORMANCE_COMPARISON.md](PERFORMANCE_COMPARISON.md) for the concrete
side-by-side assessment against our committed backend and
[IMPLEMENTATION_PLAN.md](IMPLEMENTATION_PLAN.md) for the approval-gated
roadmap.
