# #23: AMD crash issue

- **State:** closed
- **Author:** @ricedough
- **Created:** 2026-11-03 · **Last update:** 2026-11-05 · **Closed:** 2026-11-05
- **Labels:** none
- **URL:** https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/23
- **Comments:** 1

## Original report

unsure exactly what the crash was, what i do know is it happens right when i open the game. here are my logs for it. 

[play_20261103_012408.log](https://github.com/user-attachments/files/34309754/play_20261103_012408.log)

[compile.log](https://github.com/user-attachments/files/34309795/compile.log)
[convert_main.log](https://github.com/user-attachments/files/34309799/convert_main.log)
[convert_sdk.log](https://github.com/user-attachments/files/34309793/convert_sdk.log)
[launcher_install.log](https://github.com/user-attachments/files/34309794/launcher_install.log)
[lift.log](https://github.com/user-attachments/files/34309792/lift.log)
[link.log](https://github.com/user-attachments/files/34309797/link.log)
[prepare.log](https://github.com/user-attachments/files/34309791/prepare.log)
[prepare_shaders.log](https://github.com/user-attachments/files/34309798/prepare_shaders.log)
[sdk.log](https://github.com/user-attachments/files/34309796/sdk.log)
[tables.log](https://github.com/user-attachments/files/34309800/tables.log)

## Comments

### @josiahg2502-glitch — 2026-11-05

1.0.1 runs on Vulkan on AMD and Intel cards: AMD's OpenGL driver is what crashed or crawled. The game picks by itself (PC Settings, Renderer). I have no AMD card here, so it was tested on an NVIDIA card with AMD's missing features simulated: please tell me how it runs for you, with `build\work\play_*.log` if something goes wrong. Your first start after the update prepares the shaders for Vulkan once. If it still happens, please reopen this issue.

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/23#issuecomment-6651287940>

---
*Captured 2026-12-15 from https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/23 (GitHub API). Bodies and comments verbatim; images/links point at their original GitHub/Discord URLs.*
