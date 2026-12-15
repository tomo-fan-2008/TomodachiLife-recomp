# IGNORE — out of scope issues

Moved here 2026-12-15 at the maintainer's request: only Windows issues on
Intel/NVIDIA hardware are worked in `docs/issues/`; everything else lives
here (kept verbatim, still in git history and on the tracker, just not
actioned from this snapshot).

| # | Issue | Why ignored |
|---|---|---|
| 17 | [Raise Resident Cap Mod?](017-raise-resident-cap-mod.md) | Platform-agnostic feature request (cap is in game code/save layout), not a Windows Intel/NVIDIA bug |
| 45 | [Steam Deck: Vulkan crashes with descriptor pool fatal error, OpenGL flickers](045-steam-deck-vulkan-crashes-with-descriptor-pool-fatal-error-o.md) | Steam Deck / Linux, AMD RADV (Van Gogh) |
| 50 | [Bug: Unable to interact with buildings in the overworld](050-bug-unable-to-interact-with-buildings-in-the-overworld.md) | Linux (CachyOS), Vulkan — mouse-interaction fixes in tree are shared code, but the report itself is not Windows |
| 51 | [Tomodachi Life won't let me enter the island](051-tomodachi-life-won-t-let-me-enter-the-island.md) | Windows but AMD RX 580; freeze is inside `amdvlk64` |
| 60 | [Android version crashes on every device.](060-android-version-crashes-on-every-device.md) | Android |
| 61 | [Steam Deck: Texture/Shader Flickering + Unstable FPS](061-steam-deck-texture-shader-flickering-unstable-fps.md) | Steam Deck / Linux, AMD |
| 70 | [Big Islands (30+ ppl) imported from switch imported to Rog Xbox Ally does not run](070-big-islands-30-ppl-imported-from-switch-imported-to-rog-xbox.md) | ROG Xbox Ally (AMD APU); generic low-end/performance request, no Intel/NVIDIA Windows evidence |
