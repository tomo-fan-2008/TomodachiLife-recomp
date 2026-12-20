# #2: Steam Deck - Vulkan texture flickering and launch issues

- **State:** open
- **Status:** Backlog
- **Author:** @Dener-def
- **Created:** 2026-12-19 · **Last update:** 2026-12-19 · **Closed:** -
- **Labels:** URGENT
- **URL:** https://github.com/tomo-fan-2008/TomodachiLife-recomp/issues/2
- **Comments:** 0

## Investigation & Status (URGENT - Issue #2)

- **Issue Summary:** Steam Deck (SteamOS) report with three distinct problems:
  1. Launch dependency failure: `./play.sh` fails with `libavformat.so.63: cannot open shared object file: No such file or directory` (worked around via a Distrobox container).
  2. Vulkan descriptor-pool crash: `vkAllocateDescriptorSets failed: VkResult -1000069000 (VK_ERROR_OUT_OF_POOL_MEMORY)`; reporter locally fixed it in `runtime/nvn_vk_draw.c` by updating the pool index before retrying after creating a new pool.
  3. Intermittent island texture disappearance/flicker on Vulkan after the crash workaround; an experimental `SSBU_VK_MOVED=1` texture-reuse path did not fix it (`SSBU_VK_MOVED=0` used for the final capture).
- **Diagnostic attachments:** `last_run-failed.log`, `TomodachiLife-flicker-report-2026-12-19.zip` (frames `f1200.bmp`–`f1207.bmp`, runtime logs, boot trace, input recording, local Vulkan source changes), plus a Google Drive mirror. Captured with `SSBU_VK_DRAWPROF=1`, `SSBU_VK_GPUTIME=1`, `TOMO_FLICKER_SAMPLE_AT=1200`.
- **Relevant code locations:** `runtime/nvn_vk_draw.c` (descriptor pool creation/allocation retry paths: `ub_set_alloc`/`ub_pool_make` around line 2675 and `set_alloc` around line 2710), `runtime/nvn_vk.c`, Vulkan texture reuse / `SSBU_VK_MOVED` path, and the Linux launch script/dependency bundle (`play.sh`).
- **Current investigation status:** Newly cloned from the fork tracker on 2026-12-19; attachments not yet analyzed. Current tree already contains pool-growth and `VK_ERROR_OUT_OF_POOL_MEMORY` retry handling in `runtime/nvn_vk_draw.c`; needs verification against the reporter's crash path and diagnostic logs.
- **Remaining work:** Download and inspect the attached diagnostics; reproduce/confirm the descriptor-pool crash on RADV; trace the texture disappearance/flicker using the captured frames and draw logs; investigate the missing `libavformat.so.63` runtime dependency on SteamOS.

## Original report

Hi! I'm testing your TomodachiLife-recomp fork on a Steam Deck .

I initially couldn't launch the game directly from SteamOS. Running `./play.sh` resulted in this error:

`libavformat.so.63: cannot open shared object file: No such file or directory`

I managed to launch the game through an existing Distrobox container, where the required dependencies were available.

I also encountered a Vulkan crash:
`vkAllocateDescriptorSets failed: VkResult -1000069000 (VK_ERROR_OUT_OF_POOL_MEMORY)`

I made a local change in `runtime/nvn_vk_draw.c`: after creating a new descriptor pool, I updated the pool index before retrying the allocation. After rebuilding the runtime, the game successfully launched and loaded my existing island save.

However, textures on the island still intermittently disappear and flicker. Otherwise, the game runs and island interactions work.

I also tested an experimental texture-reuse mechanism (`SSBU_VK_MOVED=1`), but it did not fix the flickering. For the final diagnostic capture, I disabled this experiment using `SSBU_VK_MOVED=0` to collect data without that modification.

The diagnostic capture was made using:

- `SSBU_VK_DRAWPROF=1`
- `SSBU_VK_GPUTIME=1`
- `TOMO_FLICKER_SAMPLE_AT=1200`

I have attached a ZIP containing the diagnostic frames (`f1200.bmp` through `f1207.bmp`), runtime logs, boot trace, input recording, and my local Vulkan source changes.

Could you take a look at the attached diagnostic data? I'd appreciate any suggestions on the texture flickering issue and the initial launch dependency problem.

Thanks for your work on this project!

[last_run-failed.log](https://github.com/user-attachments/files/36597367/last_run-failed.log)
[TomodachiLife-flicker-report-2026-12-19.zip](https://github.com/user-attachments/files/36597366/TomodachiLife-flicker-report-2026-12-19.zip)
https://drive.google.com/file/d/1djVtRxZ4KcWSJndYLLAHZp9vJJs4a3u4/view?usp=sharing

---
*Captured 2026-12-19 from https://github.com/tomo-fan-2008/TomodachiLife-recomp/issues/2 (GitHub API). Body verbatim; links point at their original GitHub/Google Drive URLs. Local triage label: URGENT.*
