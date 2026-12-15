# #44: Can't Install?

- **State:** open
- **Author:** @InsideCat02
- **Created:** 2026-11-06 · **Last update:** 2026-11-08 · **Closed:** -
- **Labels:** none
- **URL:** https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/44
- **Comments:** 2

## Original report

I had 1.0.0 working after the first hotfix or two, but after 1.0.1 dropped and now 1.0.2, I got lost on how to upgrade my files since they seemed to have a complete change at some point, and to keep parity, I just decided to wipe everything and start again with my preferred directory, but now I just can't seem to do anything with this.

(And to be clear, I'm on Windows 11 Home 25H2, so I have no idea what the log is talking about if that's relevant at all.)
[launcher_install.log](https://github.com/user-attachments/files/34464229/launcher_install.log)

## Comments

### @josiahg2502-glitch — 2026-11-06

Thanks for the log. Your Windows is fine, and that message was wrong. Windows' tar.exe unpacks the installer's Python, and in the folder you
chose it could not set the files' dates. It unpacked every file but still reported a failure, and the launcher gave up and blamed the Windows
version. In 1.0.3 it no longer sets those dates. Please run the new `Tomodachi-Life-PC-Setup.exe`, choose the same folder, and press INSTALL.
If it still stops, please send the new log. It would also help to know what kind of drive that folder is on, for example an external drive
(NTFS or exFAT), a network drive or a cloud folder. I couldn't reproduce this here, so that may explain why your folder refuses dates.

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/44#issuecomment-6684424983>

### @InsideCat02 — 2026-11-08

Sorry for the delayed response, but currently installing it just fine now, thank you!

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/44#issuecomment-6715281920>

---
*Captured 2026-12-15 from https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/44 (GitHub API). Bodies and comments verbatim; images/links point at their original GitHub/Discord URLs.*
