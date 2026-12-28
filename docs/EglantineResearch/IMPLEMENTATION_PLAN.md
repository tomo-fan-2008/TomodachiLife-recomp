# Implementation Plan: Eglantine-Informed Vulkan Optimizations

Status: **research proposal, awaiting approval**. No runtime code has been
changed. This plan deliberately starts with measurement and small isolated
changes; it does not propose rewriting the Vulkan backend around Eglantine's
C++ architecture.

Companion documents:
[EGLANTINE_RESEARCH.md](EGLANTINE_RESEARCH.md) and
[PERFORMANCE_COMPARISON.md](PERFORMANCE_COMPARISON.md).

## 0. Ground rules and starting state

- Authoritative "current" backend for implementation is committed `HEAD`
  `fb07875` (not the dirty working tree). The working tree currently has
  unrelated uncommitted modifications in `runtime/nvn_vk.c`,
  `nvn_vk_draw.c`, `nvn_vk_flash.c`, `nvn_vk_m4.c`, `nvn_vk_menu.c`,
  `nvn_vk_prewarm.h`, `nvn_vk_store.c` and `nvn_vk_wd.c`; implementation must
  start from a clean worktree/branch at the approved base and must not revert,
  overwrite or stage those user changes.
- Keep the OpenGL backend working. Every Vulkan optimization must be
  feature-gated where relevant, keep a working fallback, and preserve rendering
  correctness/parity.
- Do not add dependencies unless justified. Do not copy Eglantine code without
  checking the per-file SPDX header and preserving copyright/license notices
  and origin commit/path. Prefer independent C reimplementation of ideas.
- Keep changes small and flag-gated (`SSBU_VK_*` default off) until validated;
  only flip defaults after same-run A/B wins and correctness checks.
- Per `AGENTS.md`: after each non-docs code change, build, playtest on a busy
  island with active camera movement (not menus/title/loading/idle), let shader
  preparation finish, and report the clean measured FPS in `README.md` per
  `PLAYTEST.md` plus per-window details/caveats in
  `docs/RENDERER_PERFORMANCE_LOG.md`. Minimized/off-screen runs never count.
  Commit only changed files with `--no-verify` under the configured identity.
  Docs-only files do not require a playtest.

## 1. Priority overview

| Priority | Unit | Files (expected) | Reuse class / upstream reference | Expected benefit (estimate) | Complexity / risk | Rollback |
|---|---|---|---|---|---|---|
| P0 | Consistent baseline & measurement harness | Docs/logs only initially; no production change unless a diagnostic counter is needed | Our existing instrumentation; Eglantine's measurement discipline (`perf-optimization-plan.md`) | Enables attribution; resolves 2.00 vs 4–5.1 µs/draw metric mismatch | Low / none | N/A |
| P1.1 | Descriptor submission batching/reuse (first code unit) | `runtime/nvn_vk_draw.c` (descriptor/set-0/set-1 helpers, `draw_prepare`) | **Adaptable idea** from Eglantine `nvn_descriptor_template.h`, `nvn_draw_descriptors.cpp::PushPlan` (2556), `nvn_command_stream.h` `QueueTemplate`/`PushTemplate`; implement independently in C | **0.2–0.4 µs/draw** plausible (older descriptor bucket ~0.9 µs/draw); ~0.6–1.2 ms/frame at 3,000 draws | Medium / medium | Runtime flag `SSBU_VK_DSBATCH=0` (new) |
| P1.2 | Pass-scoped state snapshot & elision | `runtime/nvn_vk_draw.c` (pass begin/end, dynamic state, vertex input, push constants, descriptor binds); optional helper header only if needed | **Adaptable idea** from Eglantine `nvn_pass_state.h` (`PassBoundState`, `ReplaceDynamicState`) | **0.2–0.5 µs/draw** combined if every subset is safe; ~0.6–1.5 ms/frame at 3,000 draws | Medium / **high correctness risk** (recent reverts) | One flag per subset, default off |
| P1.3 | Submission cadence/policy experiment | `runtime/nvn_vk_draw.c` (`cmd_submit`/pass split); pure policy helper | **Direct algorithm** from `nvn_submit_policy.h` (small conditions, C port, attribution) | Low steady-state FPS gain; possible hitch/wait reduction | Low / medium sync risk | Runtime flag `SSBU_VK_SUBMIT_POLICY=0` |
| Checkpoint | Fresh profile after P1.1–P1.3 | Instrumented run, docs | — | Re-rank remaining buckets; stop if no meaningful cost remains | — | — |
| P2.1 | Descriptor-buffer / bindless feasibility prototype | `runtime/nvn_vk.c`, `runtime/nvn_vk_draw.c`, possibly new helper/source file if approved | **Independently implemented concept** from `vk_descriptor_buffer.*`, `nvn_bindless.cpp`, `vk_bindless_table.cpp` | Unknown; high ceiling if descriptors remain dominant; requires `VK_EXT_descriptor_buffer` + fallback | High / high | `SSBU_VK_DESC_BUF=0` + old path retained |
| P2.2 | Lightweight prepared-draw plan/reuse for repeated signatures | `runtime/nvn_vk_draw.c` (possibly new source file/build entry if justified) | **Independently implemented concept** from `nvn_draw_plan.h`, `nvn_draw.cpp`, fast/delta draw paths in `vk_rasterizer.cpp` | Potential high cut in repeated resolution work; depends on measured duplicate-rate | Very high / very high | Runtime flag; disable returns to per-draw path |
| P2.3 | Buffer/range and vertex staging cuts | `runtime/nvn_vk_draw.c`, possibly `runtime/nvn_vk_m4.c`/shader source | **Idea-only / architectural** from `nvn_barrier_track.h`, `nvn_vertex_stage.*`, `nvn_vertex_stage_gpu.cpp` | Medium if buffer/vertex buckets remain large; unknown until profile | High / high | Flag + fallback |
| P2.4 | Upload/decode worker pool / load-hitch work | `runtime/nvn_vk_draw.c` upload path, `runtime/nvn_vk_store.c` | **Adaptable idea** from `nvn_upload.cpp` (`RunParallel`, `DecodePool`, `ForUploadSlices`) | Mostly load/streaming stutter, limited steady FPS effect | Medium / low rendering risk | Flag |

### What is explicitly *not* planned

- No NX2 guest-GPU thread split/macro-JIT port (different execution model).
- No wholesale replacement of our storage, snapshot, or command-buffer
  architecture with Eglantine's.
- No broad enablement of feedback copies (our recent experiment dropped a busy
  window from ~50–58 to ~27 FPS and ended passes per retake).
- No link-time optimization of linked GPL pipelines: Eglantine measured no GPU
  benefit and more holds (`nvn_pipeline_gpl.cpp:696–707`); its own default is
  off.
- No revival of broad `memcmp`/state-version caches reverted in `56ed1c8`,
  `73e9e88`, `e99e96a`, `fe451ef`, `bb9dcb8`, `624e597`, `33966e0` unless
  reconstructed with explicit invalidation and tests.
- No barrier-merging rewrite unless fresh profiling shows remaining barrier
  build/sync cost; our split submissions already cut wait-for-GPU to
  ~2.4–3.5 ms/frame.

## 2. Phase 0: Baseline and measurement contract (do first)

**Goal:** one reproducible baseline and one definition of "preparation" so
results are not confounded by the 2.00 vs 4–5.1 µs/draw discrepancy.

1. Create a clean implementation worktree/branch from `fb07875` (or later
   approved base), leaving the current dirty working tree untouched.
2. Build and run existing relevant tests/checks documented by the project.
3. Capture a clean default Vulkan run and a clean OpenGL reference using the
   project's playtest procedure: pristine save, recorded island route or
   scripted active camera pan, 1280x720 windowed, vsync off, resolution scale
   1.00, idle machine, full run to frame >=3000 with busy fighter frames.
   Record:
   - fps avg/1% low/p99/max per 300-frame busy window; draws/frame;
     single-frame stutters;
   - clean-run GPU time/wait-for-GPU and hold/skip counts if already exposed;
   - a separate instrumented run (`SSBU_VK_DRAWPROF`, `SSBU_VK_GPUTIME`,
     `SSBU_VK_PASSTIME` as appropriate) with profiler overhead called out, used
     only for bucket attribution;
   - `SSBU_VK_VALIDATE=1` run and `=2` sync-validation run; flash detector
     result; clean exit; validation message counts.
4. Confirm the exact per-draw preparation metric and bucket totals on current
   code. If existing counters are insufficient to separate descriptor push vs
   universal-set updates vs texture-set updates vs binds, add counter-only,
   zero-behavior-change instrumentation as the first tiny commit (still
   flag/off by default, no render-path behavior change).
5. Save baseline numbers in the performance log for this unit of work. Only
   clean measured windows go in the README table; instrumented runs stay in
   the log with caveats.

**Exit criteria:** baseline repeatable within normal scene variation; agreed
metric definitions; a recorded route and command lines documented for later
A/B runs.

## 3. Phase 1: Low-risk, isolated draw-preparation cuts

### P1.1 Descriptor submission batching/reuse (recommended first code change)

Why first: descriptors were the largest single named preparation bucket in the
older profile (~0.9 µs/draw), and the change is localized to our existing
descriptor paths without touching render semantics or storage architecture.

**Design approach (validate before coding):**

- Break down the descriptor bucket in `draw_prepare` (4733–5228) and
  `set_alloc` (2726): push-descriptor calls (`has_push`/`push0`), universal
  layout set allocation/update/bind (`g_udl`/`BSET0`/`BSET0FAST`), texture set
  1 cache/update/bind (`g_tset`), and list-compare cost.
- Borrow the Eglantine *pattern*: pack all descriptor writes for a set into one
  contiguous scratch payload (`nvn_descriptor_template.h`,
  `nvn_draw_descriptors.cpp::PushPlan` 2556–2726) and use a descriptor update
  template where supported / beneficial for batched updates instead of
  per-binding calls. Implement in C with our existing device/extension gating.
  Do not import C++ wrappers or dependency infrastructure.
- Also evaluate narrower wins first if profiling shows they dominate:
  - one `vkUpdateDescriptorSets` call with a prepared write array (rather than
    repeated single-write calls);
  - descriptor update templates for the universal set path if available on our
    device and cleanly fallback-able;
  - reducing redundant binds via explicit pass/slot generation checks (only if
    state-snapshot invariants are in place; otherwise leave binds alone until
    P1.2).
- Keep the existing push-descriptor path and universal-set recycling as
  fallback. New flag `SSBU_VK_DSBATCH` default off; `=0` must reproduce old
  behavior exactly. Prototype only under the flag; measure before flipping.

**Files/functions:** `runtime/nvn_vk_draw.c` — descriptor layout/binding code
near `layout_bindings`/`set_alloc`/`ub_set_alloc`, `draw_prepare` descriptor
sections, device extension probing if update templates are added. No generated
files.

**Code reuse/licensing:** independent C implementation of the batching idea;
Eglantine's `nvn_descriptor_template.h` is GPL-3.0-or-later © 2026 Eglantine
Emulator Project, `nvn_draw_descriptors.cpp` dual GPL/MIT; if any non-trivial
code or constants are copied, preserve headers and add a comment citing the
upstream file and commit. Prefer conceptual reimplementation.

**Steps:**

1. Add/confirm counters for descriptor calls, writes, template use, binds and
   per-draw time under `SSBU_VK_DRAWPROF` (measurement-only).
2. Implement batched update path behind `SSBU_VK_DSBATCH` with feature fallback.
3. Unit/smoke-test descriptor creation on clean and dirty state transitions
   (menus ↔ island, stats overlay on, pass changes, slot reuse, descriptor pool
   recycle).
4. Run validation (`SSBU_VK_VALIDATE=1`, sync `=2`), flash/parity checks, and
   same-run alternating-window A/B against `SSBU_VK_DSBATCH=0` on the recorded
   route.
5. Clean uninstrumented playtest with the flag on; update README/log only if
   kept. If no repeatable win or any correctness issue, leave off or remove.

**Expected result:** plausible 0.2–0.4 µs/draw (roughly 0.6–1.2 ms/frame at
3,000 draws) if descriptor bucket is still ~0.9 µs/draw; smaller if earlier
caches already reduced it. Decision threshold: repeatable ≥0.15 µs/draw or
≥2% preparation reduction without low-end regression or validation/parity
failure.

### P1.2 Pass-scoped state snapshot and elision (only with explicit invariants)

Why: Eglantine's `PassBoundState` shows that pass-scoped command elision is
valuable, but our recent reverts prove ad hoc caches break. Do not copy the
mechanism without the invariant.

**Design approach:**

- Define a small, explicit pass-state object owned by our command recording
  context, reset on every relevant boundary: `pass_begin`/pass end, new command
  buffer/slot (`cmd_begin`), pipeline/layout/target change, descriptor
  generation change, menu/overlay pass changes, and when dynamic state is
  written outside the normal path.
- Version every field with explicit state data rather than relying only on
  struct `memcmp`: pipeline handle/layout, dynamic viewport/scissor/blend/
  depth/stencil/topology, vertex-input binding/cache key, push-constant words
  and mask, bound descriptor set handles and their set-payload generation.
- Implement one safe subset at a time behind an individual flag (e.g.
  `SSBU_VK_PASSSTATE_PUSH`, `..._VI`, `..._DESC`), verify each in isolation.
  Start with the smallest windows where our existing per-draw caches are
  already known correct (e.g. 24-byte push-constant skip) rather than broad
  dynamic state.
- Add an optional verifier/debug mode that recomputes whether a skipped command
  was actually redundant and reports mismatches, analogous to our
  `RINGOFF=check`/`CBNEGRING=check` verifiers.
- Test same-command-buffer stale-cache hazards explicitly: menu→island, island
  pass containing stats overlay, pass changes, descriptor pool recycle after
  slot fence, slot reuse across generations.

**Files/functions:** `runtime/nvn_vk_draw.c` — pass open/close (`pass_begin`),
`draw_prepare` (dynamic state/push/vertex input/descriptor bind sections),
`cmd_begin`/slot lifecycle, pipeline bind and cache lookup. A new small helper
header/source is acceptable only if it keeps the change cleaner and is built
cleanly.

**Code reuse/licensing:** idea from Eglantine `nvn_pass_state.h`
(GPL-3.0-or-later © 2026 Vortex727 (FUKKO)); independent C implementation,
attribution comment if closely adapted.

**Expected result:** 0.2–0.5 µs/draw combined in the optimistic case, but only
if each subset passes A/B and stress tests. Because correctness risk is high,
accept smaller gains only when rock solid; never trade flicker/stale bindings
for micro-gains.

### P1.3 Submission cadence experiment

Why: cheap to test, directly grounded in Eglantine's isolated policy, and may
improve hitches/overlap even though steady-state prep dominates.

- Extract the predicates from `nvn_submit_policy.h` (submit at event wait,
  ready-batch due, busy submit delay, coalesced early submit; GPL-3.0-or-later
  © 2026 Vortex727 (FUKKO)). Port as small C conditions or a local helper with
  attribution; do not add Eglantine scheduler/threading infrastructure.
- Compare current 250-draw pass splitting (`SSBU_VK_SPLIT`) against policy
  variants behind `SSBU_VK_SUBMIT_POLICY` in same-run alternating A/B. Measure
  wait-for-GPU, GPU idle/timeline time (if available), avg/p99/stutters and
  validation.
- Keep only if wait/hitch metrics improve without FPS regression; default
  unchanged pending evidence. Complexity low, rollback flag required.

### Checkpoint after Phase 1

Re-run the bucket profile on the winning configuration. Decide whether
remaining cost is still descriptors/state (consider P2.1/P2.2) or buffers/
textures/vertex (consider P2.3/P2.4). Do not start P2 by default.

## 4. Phase 2: Architectural options (only if Phase 1 plateaus)

### P2.1 Descriptor-buffer/bindless prototype (high effort, high ceiling)

- Trigger: after Phase 1, descriptor allocation/update/bind is still a top
  bucket and earlier cuts do not reach target.
- Scope: add runtime `VK_EXT_descriptor_buffer` detection in `runtime/nvn_vk.c`
  capability/extension probing; prototype a C descriptor-buffer ring and
  packed descriptor writes in `runtime/nvn_vk_draw.c` (or a new C source file if
  build integration is approved first), using epochs/generations to validate
  cached snapshots. Keep existing Set 0/Set 1 path as default and fallback;
  flag `SSBU_VK_DESC_BUF` default off.
- Do not port yuzu/Eden wrappers or `vk_bindless_table.cpp` wholesale. Study
  Eglantine for lifecycle/ring/pacing lessons (`vk_descriptor_buffer.cpp`,
  `nvn_command_stream.h`, `nvn_bindless.cpp`), then implement independently.
- Validate on our target NVIDIA driver and document device requirements. Test
  ring wrap, frame-in-flight lifetime, fallback without extension, validation
  and screenshot parity. Expected gain unknown; abandon if prototype does not
  show clear descriptor-bucket reduction.

### P2.2 Lightweight prepared-draw plan / repeated-signature reuse (very high risk)

- Trigger only after measuring duplicate draw signatures per frame and
  remaining per-draw resolution cost. If most draws differ in descriptors,
  vertex data, or push constants, this will not pay.
- First step is measurement-only: hash/record a diagnostic signature of
  pipeline, pass/targets, descriptor set versions, vertex streams/index, push
  constants and dynamic state; report repeat rate without changing behavior.
- Only if repeat rate is high, design a plan cache with strict generation
  validation and a re-validation path; do not start with barrier/image
  dependency reuse or whole-draw skipping. Eglantine's `DrawPlan`/fast-delta
  classes are references, not a template to transplant.
- Any optimization must verify output parity and invalidation on every state
  change; keep disabled by default with fallback.

### P2.3 Buffer/range and vertex staging

- Trigger: fresh profile shows buffer `buf_ref`/ring/copy or vertex input is a
  significant remaining bucket after Phase 1.
- Start with isolated prep reductions (e.g. generation-validated range lookup
  or reducing repeated copies), not a full range tracker/GPU vertex stage.
- Only if justified, adapt per-pass vertex range scanning/staging patterns from
  `nvn_vertex_stage.*` with strict format/feature fallback. High complexity;
  budget as a separate project.

### P2.4 Upload/decode parallelization and load hitches

- Trigger: scene-load/streaming hitches remain a priority after steady-state
  work.
- Compare our store-thread/decode/upload path to Eglantine `nvn_upload.cpp`
  `RunParallel`/`DecodePool`/`ForUploadSlices`; port only small worker-pool
  concepts if they target measured CPU decode/upload stalls. We already have
  GPU ASTC/BC decode and store threads; do not duplicate infrastructure
  blindly. Low rendering risk, separate from steady FPS target.

## 5. Validation and measurement protocol (every code unit)

1. **Build & static checks:** use the documented project build; run relevant
   existing tests where available. Build failure blocks commit.
2. **Correctness:**
   - Vulkan validation with `SSBU_VK_VALIDATE=1`; run sync validation with
     `SSBU_VK_VALIDATE=2` before enabling a default.
   - Flash detector clean; no skipped draws/shader issues introduced.
   - Screenshot/pixel comparison against prior backend/OpenGL on representative
     scenes and menu/stats-overlay transitions.
   - Stress pass changes, menu↔island transitions, slot reuse, descriptor pool
     recycle, shutdown.
3. **Performance:**
   - Prefer same-run alternating-window A/B (`flag=0`/`flag=1`) on the recorded
     route to cancel scene drift; do not compare differently matched routes or
     mix instrumented/uninstrumented numbers.
   - Report clean-run FPS windows from frame >=3000, draw counts, 1% low, p99,
     max/stutters; separately report instrumented prep µs/draw and buckets
     with profiler overhead noted.
   - Treat historical Eglantine percentages as context only.
4. **Playtest & docs:**
   - Per `AGENTS.md`/`PLAYTEST.md`: build, run busy island with active camera,
     let shader prep finish, clean exit, pristine save, idle machine. Update the
     measured renderer's README row and append per-window numbers/caveats to
     `docs/RENDERER_PERFORMANCE_LOG.md`.
   - If a flag loses or is correctness-unsafe, remove or keep default off and
     document the negative result in the performance log (as Eglantine does).
5. **Commit hygiene:** commit each completed unit under the configured
   `TomoFan` identity with `--no-verify`, staging only that unit's source and
   docs; never commit `build/` logs or touch unrelated working-tree changes.

## 6. Approval gate and recommended first step

No implementation starts until approved. Recommended approval scope:

1. **Phase 0 baseline/measurement contract** (no renderer behavior change), then
2. **P1.1 descriptor submission batching/reuse** behind a default-off
   `SSBU_VK_DSBATCH` flag as the first optimization candidate.

Hold P1.2 until P1.1 is measured and its state invariants are designed; hold
all Phase 2 architectural work until a fresh post-Phase-1 profile shows where
the remaining cost actually sits. This keeps risk low while directly attacking
the measured CPU draw-preparation bottleneck, and avoids repeating the reverted
micro-cache cycle or committing to a large rewrite without evidence.
