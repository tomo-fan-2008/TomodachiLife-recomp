# Renderer performance handoff

Last reviewed: 2026-11-29 · Repository: [tomo-fan-2008/TomodachiLife-recomp](https://github.com/tomo-fan-2008/TomodachiLife-recomp)

This document records the renderer status, evidence from the local logs, prior fixes, and a practical order of work for the next agent. Treat the performance numbers as scene-specific observations, not as a controlled benchmark.

> **Current work:** the actionable plan is in [`VULKAN_PERFORMANCE_PLAN.md`](VULKAN_PERFORMANCE_PLAN.md). Use [`VULKAN_PERFORMANCE_VALIDATION.md`](VULKAN_PERFORMANCE_VALIDATION.md) for measurement and [`AGENT_HANDOFF.md`](AGENT_HANDOFF.md) for a quick start. This document remains the historical evidence summary; its source snapshot predates the current tree.

## Current status

- **Vulkan:** The user reports the zoomed-out building-selection bug is fixed. Island performance remains poor, commonly around 16–20 FPS in the busiest logged gameplay, and the user still sees frequent flickering.
- **OpenGL:** The user considers it mostly acceptable when held near 30 FPS, though it rarely runs much above 30 in normal play. Keep OpenGL working and avoid changes that only help Vulkan through shared code unless their effect on OpenGL is understood.
- **Priority:** Find and remove measured CPU/GPU frame-time costs, then diagnose flicker from frame sequences. Higher GPU-utilization readings are not a goal by themselves.
- **Hardware reported by the user:** Intel Core i9-9900KF, RTX 3070 8 GB, 20 GB DDR4, Samsung 980 NVMe, Windows 10 Home. The latest log reports an RTX 3070, NVIDIA driver 610.88, 16 logical processors, and a 144 Hz display.

## Recent source and executable state

The source tree was otherwise clean when reviewed. `HEAD` was `de1da0e` (`further vulkan fixes`, 2026-11-29 02:56:31 +0100), following `941264c` (`1st attempt at improving vulkan compat`). The current Vulkan source includes a descriptor cache scoped to each of the eight command-buffer slots, with cache reset after that slot's fence is waited and its descriptor pools are reset. Image-view IDs are included in cache identity to avoid stale hits if Vulkan recycles a view handle.

The latest Vulkan run log, `build/logs/play_20261129_030328.log`, says the executable was linked at 01:59:30 UTC (02:59:30 local time), a few minutes after the `de1da0e` commit. It is therefore likely to include that change, but the log does not record a Git hash. Its measured island performance is still poor and descriptor-set counts remain high. This is evidence that the cache change alone did not solve the problem; it does not isolate how much time the cache change saved because there is no controlled before/after run with the same route and scene.

A small OpenGL CPU optimization was added after the measurements above: `cbp_maybe` now rejects draw-buffer ranges outside the current batch's conservative span of GPU-held buffers before probing the page hash. This should skip hash work for clearly unrelated ranges. It preserves the existing overlap check and has not been built or measured.

The OpenGL log `build/logs/play_20261129_030444.log` uses the same executable stamp, but at the time reviewed it ended during startup and contained no completed frame-time summary. Do not use it as a quantitative OpenGL baseline.

## Log evidence

The newest complete Vulkan capture used `always_vulkan`, windowed 1280x720, vsync off, GPU auto, docked mode, and resolution scale 1.0. Loading/menu intervals are cheap; the busy gameplay interval is not:

| Capture / interval | Frame result | Vulkan work reported per frame |
|---|---:|---|
| `play_20261129_030328.log`, frames 300–600 (menu/loading) | 60 FPS, 10 draws | 1.84 ms batch replay; 0.15 ms draw preparation; 0.01 ms GPU wait; 18 descriptor sets allocated, 2 reused |
| Same log, frames 900–1200 (scene becoming busy) | 34.3 FPS, 941 draws | 13.16 ms batch replay; 5.59 ms draw preparation; 2.33 ms GPU wait; 1,083 sets allocated, 790 reused |
| Same log, frames 1200–1500 (300 frames with fighters) | 16.1 FPS, 4,238 draws | 44.24 ms batch replay; 28.40 ms draw preparation; 9.03 ms GPU wait; 4,936 sets allocated, 3,524 reused; 20.5 dispatches; 4.5 submissions |
| `play_20261129_024215.log`, frames 2700–3000 (busy gameplay) | 17.4 FPS, 3,505 draws | 38.95 ms batch replay; 26.59 ms draw preparation; 6.63 ms GPU wait; 4,135 sets allocated, 2,902 reused; 5.5 submissions |

For frames 1200–1500 in the newest capture, the general frame log reports 61.98 ms average, 55.56 ms median, and 149.49 ms p99. All 506 recorded battle frames exceeded 33.4 ms between presents; battle median was 54.62 ms and p99 was 143.07 ms. The later capture is a different run/scene interval from the older 2700–3000 window, so compare them as corroborating scale, not as an A/B result.

### What the timings do and do not show

- Draw preparation is the largest explicitly measured component in the island window: 28.40 ms/frame. The draw count rises from 10 on the menu to more than 4,200 in busy gameplay.
- The reported GPU wait also rises to 9.03 ms/frame. **GPU timestamps were not enabled** (`SSBU_VK_GPUTIME` was unset), so the log does not provide actual GPU execution time. Do not conclude that the GPU is either idle or saturated from utilization graphs or wait time alone.
- `nvn_vk_timeline` reports that the last submission completed on the GPU queue 44.23 ms after batch replay began in the busy interval. This is a queue timeline, not a direct GPU-duration measurement.
- In that interval, shader/pipeline waits were not reported as the steady-state limiter: the per-window line reports zero pipeline holds and no pipelines made ahead. Across the full run, worker compilation and pipeline cache work occurred, but only 24 battle frames drew a pipeline for the first time. Keep cold-start shader stutter separate from the repeatable island slowdown.
- The descriptor cache change is present in source, but the newest run still reports 4,936 descriptor sets allocated and 3,524 reused per busy frame. Determine which sets miss and why before extending the cache, raising limits, or changing descriptor lifetime again.
- The same run reports 12,446 texture creations/reads at use during fighter frames, taking 2,855 ms in total. That is roughly 5.6 ms per fighter frame averaged over the recorded battle interval. Inspect on-demand texture creation, upload/read paths, and synchronization; do not assume all of this cost lies inside `draw_prepare`.
- Resource counts deserve a separate stability review. The older 3,000-frame capture reached 3,724 MB of Vulkan device memory, 10,267 views, 5,112,758 cumulative descriptor-set allocations, and 4,742 MB of cumulative uploads. The counts are cumulative where stated; they do not alone prove a leak. A preparation-completion snapshot in the newer run recorded 11,206 MB private process memory and 4,820 MB working set, so watch total system memory on the user's 20 GB machine.
- The `feedback passes` total in the log is cumulative and should not be read as per-frame copies. Check the counter's definition in source before using it as a frame-cost estimate.

The older Vulkan capture's CPU profile for frames 2700–3000 reports 158.2 CPU ms/frame summed across threads: `render(host)` used 35.7 ms, while three `AppJobThreadPool` workers used 26.4–30.6 ms each. This supports a substantial host-side workload, but it is a summed multi-thread profile, not a single-thread frame-time measurement. That interval also contains F12 screenshot/draw-log sampling, which can pause the game and perturb timing.

### OpenGL evidence

Historical OpenGL run `build/logs/play_20261129_020152.log` used 1280x720, vsync off, GPU auto. It shows scene-dependent results: frames 900–1200 averaged 31.4 FPS (30.00 ms median), frames 1200–1500 averaged 33.4 FPS (29.06 ms median), and frames 2100–2400 averaged 22.7 FPS (43.55 ms median). Other intervals in that and adjacent captures hover near 30 FPS. This aligns with the user's current report but is not a controlled 30-FPS-cap comparison.

The latest OpenGL startup log reports that `../cache/shaders/pairs.txt` was absent and that no earlier stage translations were known. Earlier in the conversation the user also reported longer shader preparation and worse performance when launching through a batch file. Future comparisons should verify executable identity, current working directory (`build/work`), shader-cache state, and whether the measured run is cold or warm before attributing a difference to the launcher.

## Flicker status and available evidence

The user reports frequent visible flicker. The logs do not yet isolate its cause. The Vulkan white-flash detector announced that it was active, but the captured log has no completed detector summary or reported `WHITE FLASH` event. The detector downsamples the presented image to 16x9 and is designed for short, near-white whole-screen flashes. No report from it does **not** rule out a local/object flicker, missing texture, stale buffer, partial clear, or color/lighting jump.

F12 frame samples from `play_20261129_024215.log` were saved under `build/work/flicker` (for example frames 1690–1697 and 2918–2925). F12 saves eight presented frames and then logs draw details for the next two frames; the log explicitly warns that the game pauses for a few seconds. Use these frames to locate which pixels/objects flicker, but exclude capture windows from performance comparisons. Relevant code is in `runtime/display.c`, `runtime/nvn_vk_draw.c` and `runtime/nvn_gl.c`.

The OpenGL path also contains an opt-in localized flicker recorder (`TOMO_FLICKER_LOG=1`) in `runtime/nvn_gl.c`. It detects isolated one-frame changes on a 48x27 sample and can save neighboring frames. Check whether it is active for the selected backend and whether the issue is Vulkan-only before relying on it. The Vulkan `SSBU_VK_FLASHLOG` detector and the OpenGL recorder measure different things.

## Recommended work, in order

1. **Establish a trustworthy baseline from the current executable.** Record its binary stamp and source commit. Capture loading, a repeatable island route, and a repeatable gameplay interval for both renderers with the same resolution, camera zoom, shader-cache state, and input route. Keep the F12 capture and detailed profilers out of the throughput run. Separate 30-FPS-capped user experience from uncapped frame-time measurements.
2. **Measure Vulkan GPU and host time together.** `Profile Vulkan.bat profile` now opts into `SSBU_VK_GPUTIME=1`, `SSBU_VK_PASSTIME=1`, and `SSBU_VK_DRAWPROF=1`. These flags add timing instrumentation; `SSBU_VK_PASSTIME=1` requires GPU timing and drawprof reports preparation by stages every 20,000 draws. Keep a separate uninstrumented run for frame-time comparisons.
3. **Use the draw-profiler breakdown to pick the next Vulkan change.** Its buckets are stages, textures, buffers, pass/pipeline, vertex input, descriptors, and push constants. Start with the largest bucket, then inspect the corresponding source path in `runtime/nvn_vk_draw.c`. The existing counters show aggregate draw preparation but cannot tell whether texture resolution, buffer-ring lookup/copy, vertex-input preparation, or descriptor updates dominate.
4. **Explain descriptor churn after the slot-cache change.** Count allocations and cache hits by descriptor-set kind, command-buffer slot, and layout. Check the cache's 3,000-set and 32,768-entry per-slot limits, set-layout changes, texture/view identity churn, and pool rollover. Preserve fence-aligned lifetime rules and the unique view identity check. Do not increase cache memory without evidence that capacity is the reason for misses.
5. **Investigate on-demand texture work and GPU waits.** Trace the 2,855 ms of texture creation/read-at-use time in fighter frames. Attribute upload, view creation, layout transitions, barriers, and any readback waits separately. Determine whether work can safely happen before the draw or be reused; preserve feedback correctness and image lifetime semantics.
6. **Reduce CPU draw cost without unsafe draw merging.** The island produces thousands of draws. Look for redundant state translation and per-draw work, and confirm whether identical adjacent state is already suppressed. Preserve order, blending, guest-visible feedback, and render-target transitions; broad batching can change visual results.
7. **Diagnose flicker as a rendering-correctness issue.** Compare the eight F12 frames around a reported artifact, identify the affected object/region and whether it is black, stale, white, or a color change, then correlate it with the draw/pass log. Use `SSBU_VK_FLASHLOG=2` only when broad near-white jumps matter; it is not a general flicker detector. Verify any fix in both Vulkan and OpenGL where shared code is involved.
8. **Keep OpenGL as a protected baseline.** Profile its draw preparation and streaming/upload path separately in `runtime/nvn_gl.c`. Several prior commits already target OpenGL and its flicker/buffer paths; read their comments and history before repeating or undoing work. Retain the user's stable 30-FPS experience while measuring whether uncapped scenes can improve.
9. **Check long-session resource behavior.** Track live images/views, descriptor-pool use, device memory and private/working-set memory over the same route. Distinguish cumulative uploads and object creation counters from live allocations. Avoid trading several gigabytes of extra memory for small frame-time gains.

## Profiling and change cautions

- `SSBU_VK_GPUTIME=1` enables GPU command-buffer timestamps when the device reports timestamp support. Without it the GPU-time summary is zeros. `SSBU_VK_PASSTIME=1` adds per-pass GPU timestamps.
- `SSBU_VK_DRAWPROF=1` is the Vulkan draw-preparation breakdown. It adds timing instrumentation; do not use that run as the final FPS result.
- `Profile Vulkan.bat` sets `SSBU_GLSTATS=1`, selects Vulkan, disables the flash detector for its normal launch, and launches from `build/work`. Use `Profile Vulkan.bat profile` for Vulkan timing diagnostics or `Profile Vulkan.bat flash` to enable the white-flash detector.
- The Vulkan flash detector reads back a 16x9 image (576 bytes) eight presents later. The launch script now disables it by default because it adds work every frame; enable it only when checking near-white flashes. It is not a general flicker detector.
- F12 frame capture pauses the game for several seconds and logs upcoming draws. Do not benchmark those intervals.
- The prior user instruction for the previous code task explicitly prohibited builds, test builds, tests, and benchmarking. No such work was done for that task. Follow the instructions on the next task before running any validation.
- Do not change resolution, draw distance, frame pacing, or graphics options and present that as a renderer fix. Optimize measured work while preserving image quality and game behavior.

## Useful files and captures

- Vulkan backend and draw path: `runtime/nvn_vk_draw.c`
- Vulkan white-flash detector: `runtime/nvn_vk_flash.c`
- OpenGL renderer, profiling, and flicker recorder: `runtime/nvn_gl.c`
- Shared display pacing and F12 trigger: `runtime/display.c`
- Vulkan launch/profile helper: `Profile Vulkan.bat`
- Latest Vulkan run: `build/logs/play_20261129_030328.log`
- Latest OpenGL startup-only run: `build/logs/play_20261129_030444.log`
- Earlier Vulkan run with longer history and F12 captures: `build/logs/play_20261129_024215.log`
- Historical OpenGL timing run: `build/logs/play_20261129_020152.log`
- F12 frames from the 02:42 Vulkan run: `build/work/flicker/`
