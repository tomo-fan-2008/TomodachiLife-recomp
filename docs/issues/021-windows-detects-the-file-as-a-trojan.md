# #21: Windows detects the file as a Trojan

- **State:** closed
- **Author:** @TheCatin
- **Created:** 2026-11-02 · **Last update:** 2026-11-05 · **Closed:** 2026-11-05
- **Labels:** none
- **URL:** https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/21
- **Comments:** 1

## Original report

I know this issue was previously marked as resolved, but it's not as of the 1.0.0 version.  

On release 1.0.0, Windows defender closes the TomodachiLauncher program after finding a trojan in it, and instantly blocks Tomodachi-Life-PC.zip when it is being downloaded. 

<img width="476" height="398" alt="Image" src="https://github.com/user-attachments/assets/f741f001-ee71-4e0d-8721-fbdecefdf7d5" />

## Comments

### @josiahg2502-glitch — 2026-11-05

Fixed in 1.0.1. The launcher used a hidden PowerShell with its execution policy bypassed to set up the installer's Python, and the install cleared Windows' "downloaded from the internet" mark from its files. Neither did harm, but together they look like malware to antivirus programs. Both are gone: the launcher downloads Python itself (the same files from python.org, each checked against its SHA-256) and nothing clears the mark. The setup is still not signed, so Windows may show its usual "protected your PC" notice once: More info, Run anyway.

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/21#issuecomment-6651286361>

---
*Captured 2026-12-15 from https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/21 (GitHub API). Bodies and comments verbatim; images/links point at their original GitHub/Discord URLs.*
