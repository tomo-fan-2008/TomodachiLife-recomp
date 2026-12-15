# #5: linux support?

- **State:** closed
- **Author:** @AshenSolYT
- **Created:** 2026-10-29 · **Last update:** 2026-11-05 · **Closed:** 2026-11-05
- **Labels:** none
- **URL:** https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/5
- **Comments:** 12

## Original report

can you add linux support for cachyos or any other distros

## Comments

### @josiahg2502-glitch — 2026-10-30

Not yet, sorry. The PC version draws with an OpenGL renderer that is currently written for Windows. A native Linux build (the runtime this port is built on already has one for Smash, tested on CachyOS) needs that renderer ported first, and I don't have a Linux PC to test on right now, so it won't be in the next build.

If you try the Windows build under Proton or Wine in the meantime, I'd love to hear how far it gets (the installer itself needs Windows' PowerShell, so it's likely the harder part).

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/5#issuecomment-6511932823>

### @AshenSolYT — 2026-10-30

> 1. Not yet, sorry. The PC version draws with an OpenGL renderer that is currently written for Windows. A native Linux build (the runtime this port is built on already has one for Smash, tested on CachyOS) needs that renderer ported first, and I don't have a Linux PC to test on right now, so it won't be in the next build.
>        If you try the Windows build under Proton or Wine in the meantime, I'd love to hear how far it gets (the installer itself needs Windows' PowerShell, so it's likely the harder part).

so i just need to compile the game in windows first right?

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/5#issuecomment-6518570110>

### @AshenSolYT — 2026-10-30

> 1. Not yet, sorry. The PC version draws with an OpenGL renderer that is currently written for Windows. A native Linux build (the runtime this port is built on already has one for Smash, tested on CachyOS) needs that renderer ported first, and I don't have a Linux PC to test on right now, so it won't be in the next build.
>        If you try the Windows build under Proton or Wine in the meantime, I'd love to hear how far it gets (the installer itself needs Windows' PowerShell, so it's likely the harder part).

sadly it gives this error
build: tomodachi_native.exe, started 2026-10-30 14:35:29, process 336
build: tomodachi_native.exe   linked 2026-10-29 16:36:16 UTC (stamp 6ae37600, im
age 93089792 bytes)
build: SDL3.dll               linked 2026-10-02 22:15:01 UTC (stamp 6ac02ce5, im
age 2879488 bytes)
build: tomodachi_game.dll     linked 2026-10-30 10:10:48 UTC (stamp 6ae46d28, im
age 256278528 bytes)

The RomFS folder ..\romfs was not found.

Set SSBU_ROMFS to the RomFS folder of your dump.

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/5#issuecomment-6520650685>

### @AshenSolYT — 2026-10-30

this was using proton im gonna try to use wine now

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/5#issuecomment-6520743306>

### @AshenSolYT — 2026-10-30

i can run the game on eden except it crashes too fast

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/5#issuecomment-6530607791>

### @josiahg2502-glitch — 2026-11-02

Not yet: the port's renderer is Windows-only for now. Proton/Wine is untested; reports welcome.

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/5#issuecomment-6566766654>

### @AshenSolYT — 2026-11-02

> 6\. Not yet: the port's renderer is Windows-only for now. Proton/Wine is untested; reports welcome.

yeah at the top i did report it except it gives that error
eta on the linux renderer?

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/5#issuecomment-6583073585>

### @AshenSolYT — 2026-11-03

<img width="982" height="578" alt="Image" src="https://github.com/user-attachments/assets/4f519e1d-50ef-41a3-9fbf-a8132205e44f" />

so using proton does this to the launcher and launching either tomodachilifeplay.exe or native.exe just gives this

<img width="354" height="136" alt="Image" src="https://github.com/user-attachments/assets/1bb2bffa-7d61-4990-bb0f-944a80856bd4" />

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/5#issuecomment-6611186306>

### @AshenSolYT — 2026-11-03

and using anything other than proton ge or proton cachyos the launcher will refuse to open

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/5#issuecomment-6611318894>

### @josiahg2502-glitch — 2026-11-05

1.0.1 has a native Linux and Steam Deck build: docs/LINUX.md. Tested under WSL2 without a real GPU so far: the install, the title, and with drawing switched off the real game up to the island and saving. Nothing has run on a real Linux GPU or a Deck yet, so reports from real machines are very welcome.

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/5#issuecomment-6651290558>

### @AshenSolYT — 2026-11-05

> 10\. 1.0.1 has a native Linux and Steam Deck build: docs/LINUX.md. Tested under WSL2 without a real GPU so far: the install, the title, and with drawing switched off the real game up to the island and saving. Nothing has run on a real Linux GPU or a Deck yet, so reports from real machines are very welcome.

oh nice i'll try it out when i got time

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/5#issuecomment-6663463960>

### @AshenSolYT — 2026-11-05

> 10\. 1.0.1 has a native Linux and Steam Deck build: docs/LINUX.md. Tested under WSL2 without a real GPU so far: the install, the title, and with drawing switched off the real game up to the island and saving. Nothing has run on a real Linux GPU or a Deck yet, so reports from real machines are very welcome.

damn dude i got below vulkan 1.3 will it have opengl?

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/5#issuecomment-6663482709>

---
*Captured 2026-12-15 from https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/5 (GitHub API). Bodies and comments verbatim; images/links point at their original GitHub/Discord URLs.*
