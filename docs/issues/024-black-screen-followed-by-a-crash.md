# #24: Black screen followed by a crash

- **State:** closed
- **Author:** @RicardoNogueiraReis
- **Created:** 2026-11-03 · **Last update:** 2026-11-05 · **Closed:** 2026-11-05
- **Labels:** none
- **URL:** https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/24
- **Comments:** 1

## Original report

**This is my first issue on Github, let me know if I missed anything.**

This is how it looks when I open the game after compiling it (via the releases file, not building from source)

<img width="700" alt="Image" src="https://github.com/user-attachments/assets/030bc811-fd4f-4c8f-998c-c6f88093d47f" />

I can hear the music while the window is open, and the sound once I press start the B button (or X on my Dualshock 4)

If the window stays open for a few seconds, it boots me to the launcher menu with the error I can't fully read:

<img width="700" alt="Image" src="https://github.com/user-attachments/assets/79d8860b-434c-40a4-8d1b-a575acb353e8" />

Originally I thought it was because of the shaders (they were compiled after running the installer), I cleared the shader cache and the same happens.

The issue doesn't generate logs, but I do have the logs from the installer, I'm not sure if you need them:

[installer_window.log](https://github.com/user-attachments/files/34315840/installer_window.log)
[prepare_shaders.log](https://github.com/user-attachments/files/34315835/prepare_shaders.log)
[prepare.log](https://github.com/user-attachments/files/34315836/prepare.log)
[compile.log](https://github.com/user-attachments/files/34315841/compile.log)
[link.log](https://github.com/user-attachments/files/34315832/link.log)
[sdk.log](https://github.com/user-attachments/files/34315838/sdk.log)
[lift.log](https://github.com/user-attachments/files/34315834/lift.log)
[convert_sdk.log](https://github.com/user-attachments/files/34315833/convert_sdk.log)
[tables.log](https://github.com/user-attachments/files/34315837/tables.log)
[convert_main.log](https://github.com/user-attachments/files/34315839/convert_main.log)

## Comments

### @josiahg2502-glitch — 2026-11-05

1.0.1 runs on Vulkan on AMD and Intel cards: AMD's OpenGL driver is what crashed or crawled. The game picks by itself (PC Settings, Renderer). I have no AMD card here, so it was tested on an NVIDIA card with AMD's missing features simulated: please tell me how it runs for you, with `build\work\play_*.log` if something goes wrong. Your first start after the update prepares the shaders for Vulkan once. If it still happens, please reopen this issue.

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/24#issuecomment-6651287368>

---
*Captured 2026-12-15 from https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/24 (GitHub API). Bodies and comments verbatim; images/links point at their original GitHub/Discord URLs.*
