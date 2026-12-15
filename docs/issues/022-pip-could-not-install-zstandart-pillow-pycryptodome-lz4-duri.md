# #22: pip could not install zstandart pillow pycryptodome lz4 during install

- **State:** closed
- **Author:** @Getze56901
- **Created:** 2026-11-03 · **Last update:** 2026-11-05 · **Closed:** 2026-11-05
- **Labels:** none
- **URL:** https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/22
- **Comments:** 3

## Original report

<img width="1919" height="1079" alt="Image" src="https://github.com/user-attachments/assets/76d1efe5-37d8-4dae-ac97-5d8b2fdf5142" />
I have this issue during installation, is related with python and here's my log

[launcher_install.log](https://github.com/user-attachments/files/34302320/launcher_install.log)

## Comments

### @endolase — 2026-11-03

have the same thing

<img width="1342" height="779" alt="Image" src="https://github.com/user-attachments/assets/b55b3114-332b-433d-8eb1-5966ccbf4e7e" />

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/22#issuecomment-6618093852>

### @Qwertypdeb — 2026-11-04

as a workaround, you can use the installer bat file

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/22#issuecomment-6643855292>

### @josiahg2502-glitch — 2026-11-05

Fixed in 1.0.1: the installer no longer uses pip. The launcher downloads the four packages itself (the same files from PyPI, each checked against its SHA-256) through Windows, and sets up the Python in the install folder again when it is damaged. Run the new setup over your folder.

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/22#issuecomment-6651286856>

---
*Captured 2026-12-15 from https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/22 (GitHub API). Bodies and comments verbatim; images/links point at their original GitHub/Discord URLs.*
