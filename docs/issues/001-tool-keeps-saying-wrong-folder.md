# #1: Tool keeps saying wrong folder.

- **State:** closed
- **Author:** @mikeydoom
- **Created:** 2026-10-29 · **Last update:** 2026-10-29 · **Closed:** 2026-10-29
- **Labels:** none
- **URL:** https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/1
- **Comments:** 1

## Original report

<img width="2692" height="1572" alt="Image" src="https://github.com/user-attachments/assets/c44c1f4c-4583-44a7-8f21-6b20341fd4aa" />

However this is my own dump of my game from my switch. And I have the exact folders and files it says it needs.

<img width="2718" height="1924" alt="Image" src="https://github.com/user-attachments/assets/22a4833c-0ed9-4c42-ae32-478f620528e9" />

<img width="1998" height="1924" alt="Image" src="https://github.com/user-attachments/assets/127fe118-c05d-44f8-a34e-44e029e43278" />

<img width="1998" height="1924" alt="Image" src="https://github.com/user-attachments/assets/0f4c881f-db6b-4eb2-adfd-f6e555ff5c30" />

## Comments

### @josiahg2502-glitch — 2026-10-29

Thanks for the report and the screenshots, your dump is fine. This was on our side, and it's fixed in **[v0.1.1-beta](https://github.com/josiahg2502-glitch/TomodachiLife-recomp/releases/tag/v0.1.1-beta)**:

- The release page offered `tomodachi-runtime-….zip`, which is only a part the installer downloads by itself. Its launcher, started on its own, said "Wrong folder" because the game hadn't been built from your dump yet. That file is no longer offered for download, and the launcher now says when the game isn't installed and points to the right download.
- The 0.1.0-beta installer also refused its own prebuilt runtime and asked for the Microsoft C++ Build Tools. Fixed.
- After installing from a dump folder, the launcher asked for the folder again. Fixed.

To install:
1. Download **Tomodachi-Life-PC.zip** from the [v0.1.1-beta release](https://github.com/josiahg2502-glitch/TomodachiLife-recomp/releases/tag/v0.1.1-beta) and unpack it into a new folder.
2. Double-click **Install Tomodachi Life.bat**.
3. In the base game row, press **Folder...** and choose your `Tomodachi` folder (the one with `exefs` and `romfs`). No keys are needed for a dump.

It builds the game from your dump (30-60 minutes the first time), then the Tomodachi Life shortcut starts it. I tested exactly this with a dump laid out like yours (`exefs` with `main`, `main.npdm`, `rtld`, `sdk`).

Closing this. If it still fails, reopen it and attach the newest log from `build\logs`.

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/1#issuecomment-6503366612>

---
*Captured 2026-12-15 from https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/1 (GitHub API). Bodies and comments verbatim; images/links point at their original GitHub/Discord URLs.*
