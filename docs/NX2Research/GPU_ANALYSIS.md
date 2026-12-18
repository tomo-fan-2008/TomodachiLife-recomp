# GPU Analysis

## Overview

GPU characteristics of the target NX1 class hardware (Switch 1 / Maxwell-class, emulated through
the host Vulkan or OpenGL renderer) and why the current bottleneck is CPU draw preparation rather
than GPU execution.

## Target hardware characteristics (NX1 class)

- **GPU:** NVIDIA Maxwell (GM20B-class); host Vulkan 1.1 path on Maxwell supports compute
  shaders/image load-store.
- **Memory:** LPDDR4 shared CPU/GPU; lower bandwidth than Switch 2's LPDDR5.
- **Display:** up to 1280x720 handheld / 1920x1080 docked natively; PC port can render higher
  resolutions, at higher CPU/GPU cost.
- **Texture format support:** the target GPU class exposes no ASTC texture format, so ASTC levels
  must be decoded. The tree ships GPU compute decode (`astc_decode_vk.comp`, `SSBU_VK_GPU_ASTC`
  default on; `=0` uses the software decoder) with 3D ASTC textures kept on software decode.
- **Shader path:** Maxwell-era NVN shaders are translated to GLSL/SPIR-V for Vulkan or GLSL for
  OpenGL; shader variants are memoized on the CPU side.

## mkw-recomp comparison (NX2 / Switch 2)

- Ampere-class GPU, NVN2, LPDDR5, up to 4K; hardware ASTC decode available.
- Its optimizations focus on removing queue drains and cutting CPU draw preparation; GPU time was
  confirmed as headroom via timestamps.

## GPU time in Tomodachi Life

- Earlier captures put GPU execution in busy Vulkan scenes at roughly **5-9 ms/frame** while CPU
  draw preparation plus batch replay accounted for the busy frames (34-38 ms/frame in the newest
  standard-settings capture). The GPU is **not** the bottleneck.
- GPU timestamp instrumentation is available via `SSBU_VK_GPUTIME=1` and `SSBU_VK_PASSTIME=1`
  (off by default; the standard logs report 0.00 GPU time when not set).
- Wait-for-GPU after submission splitting is ~2.4-3.5 ms/frame, down from ~12.6 ms before
  splitting; the remaining tail is real work, not a saturated GPU.

## Newest measured busy-island state

- Clean 2026-12-18 capture (`game_20261218_210647.log`): 26.1-29.4 fps at 5,257-6,088
  draws/frame, standard 1280x720 windowed / vsync off / scale 1.00, active camera panning.
- Previous clean 2026-12-16 capture (`game_20261216_013503.log`): 37.1-59.1 fps at 936-5,163
  draws/frame under borderless 3440x1440 fitted live settings. Routes/settings differ; use
  per-draw preparation for comparisons.
- OpenGL remains faster on busy islands; the Vulkan gap is CPU-side preparation.

## Implications

1. **Do not optimize the GPU** for busy-scene fps; focus on CPU draw preparation.
2. **ASTC:** keep the GPU compute decode path default on; validate with `SSBU_VK_ACD_CHECK=1`
   when changing decode code.
3. **Shader/pipeline creation:** avoid runtime pipeline/shader compilation spikes; shader parity
   fixes and memoization are already in.
4. **Stream ring / descriptor costs:** CPU bookkeeping and copies dominate; new caches such as
   `SSBU_VK_CBNEGRING` target those paths.
5. **Memory bandwidth:** data copies are real work; look for eliminated redundant work rather than
   larger ring buffers alone.

## Cross-reference

- `docs/RENDERER_PERFORMANCE_LOG.md` - per-window GPU/CPU numbers and capture caveats.
- `docs/VULKAN_PERFORMANCE_PLAN.md` - historical plan and Phase 4 GPU-headroom notes.
