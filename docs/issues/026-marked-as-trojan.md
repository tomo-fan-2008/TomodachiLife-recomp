# #26: Marked as trojan?

- **State:** closed
- **Author:** @Bouchini
- **Created:** 2026-11-03 · **Last update:** 2026-11-05 · **Closed:** 2026-11-05
- **Labels:** none
- **URL:** https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/26
- **Comments:** 1

## Original report

Hi, I just made an account so I can mark this as an issue.

I downloaded this, 1.0.0 of the zip version, and my problem is that bitdefender marked it as a trojan, I put it on virus total and they all marked the same file, the launcher file, Gen:Variant.Lazy please fix this.

## Comments

### @josiahg2502-glitch — 2026-11-05

Fixed in 1.0.1. The launcher used a hidden PowerShell with its execution policy bypassed to set up the installer's Python, and the install cleared Windows' "downloaded from the internet" mark from its files. Neither did harm, but together they look like malware to antivirus programs. Both are gone: the launcher downloads Python itself (the same files from python.org, each checked against its SHA-256) and nothing clears the mark. The setup is still not signed, so Windows may show its usual "protected your PC" notice once: More info, Run anyway.

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/26#issuecomment-6651285835>

---
*Captured 2026-12-15 from https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/26 (GitHub API). Bodies and comments verbatim; images/links point at their original GitHub/Discord URLs.*
