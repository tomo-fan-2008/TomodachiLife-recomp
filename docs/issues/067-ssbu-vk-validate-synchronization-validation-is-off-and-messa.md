# #67: SSBU_VK_VALIDATE: synchronization validation is off and messages are capped at 200, hiding most hazards

- **State:** open
- **Author:** @Heitorlopes-dev
- **Created:** 2026-11-12 · **Last update:** 2026-11-12 · **Closed:** -
- **Labels:** none
- **URL:** https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/67
- **Comments:** 0

## Original report

**Where:** `runtime/nvn_vk.c` (validation setup and `vk_debug_cb`), version 1.0.3, Vulkan SDK layer 1.4.363.

- `SSBU_VK_VALIDATE=1` enables `VK_LAYER_KHRONOS_validation` but not synchronization validation, so the most useful class of messages for this back end (SYNC-HAZARD-*) only appears if the user configures the layer separately.
- `vk_debug_cb` prints only the first 200 messages, and the layer's default duplicate limit hides repeats; an earlier run showed only 3 of each hazard.
- With sync validation on (`VK_LAYER_SETTINGS_PATH` with `khronos_validation.validate_sync = true`, `duplicate_message_limit` raised, and the 200 cap removed in a test build) and `SSBU_VK_SPLIT=0`, a 600-frame run on the island reports about 214,000 hazards (134,393 WRITE_AFTER_READ, 79,209 READ_AFTER_WRITE, 488 WRITE_AFTER_WRITE); the Mii room about 194,000; the face editor about 490,000. Almost all are between render passes in `exec` (a pass samples what the previous pass stored, or draws into what the previous pass sampled, with no barrier); smaller groups are mip-chain blits in `blit_tex` and clear-then-upload of new images. A separate issue will follow with a tested fix; a first look points at `vt_layout` returning without a barrier when the layout does not change.
- Suggestion: enable sync validation from the program when `SSBU_VK_VALIDATE=2` (VkLayerSettingsCreateInfoEXT), and print a per-message-id count table at exit instead of a hard cap.

---
*Captured 2026-12-15 from https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/67 (GitHub API). Bodies and comments verbatim; images/links point at their original GitHub/Discord URLs.*
