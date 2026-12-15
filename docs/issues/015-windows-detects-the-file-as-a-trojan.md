# #15: Windows detects the file as a Trojan

- **State:** closed
- **Author:** @MrPotato1337
- **Created:** 2026-10-30 · **Last update:** 2026-10-31 · **Closed:** 2026-10-31
- **Labels:** none
- **URL:** https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/15
- **Comments:** 1

## Original report

So the following gets detected when trying to download the file: Trojan:Script/Wacatac.H!ml

Detection details
Release: v0.1.1-beta
Repository: https://github.com/josiahg2502-glitch/TomodachiLife-recomp
Antivirus: Microsoft Defender Antivirus
Detection name: Trojan:Script/Wacatac.H!ml
Severity: Severe
Remediation status: Failed / Remediation incomplete
Date detected: October 31, 2026
Affected file: Tomodachi-Life-PC.zip
Flagged component: scripts/bootstrap.ps1

While reviewing the publicly available installer source code, I noticed some operations that could potentially trigger heuristic antivirus detections:

- PowerShell execution-policy bypass.
- Hidden PowerShell process execution.
- Recursive removal of Mark-of-the-Web restrictions.
- Downloading and extracting external dependencies.

<img width="493" height="451" alt="Image" src="https://github.com/user-attachments/assets/67aa9acf-044a-4cb4-9339-923e427db141" />

## Comments

### @MrPotato1337 — 2026-10-31

Fixed.

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/15#issuecomment-6549642610>

---
*Captured 2026-12-15 from https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/15 (GitHub API). Bodies and comments verbatim; images/links point at their original GitHub/Discord URLs.*
