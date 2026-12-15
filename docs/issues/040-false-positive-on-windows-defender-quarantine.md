# #40: False Positive On Windows Defender - Quarantine

- **State:** open
- **Author:** @Qwertypdeb
- **Created:** 2026-11-06 · **Last update:** 2026-11-09 · **Closed:** -
- **Labels:** none
- **URL:** https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/40
- **Comments:** 2

## Original report

<img width="1205" height="930" alt="Image" src="https://github.com/user-attachments/assets/eeae2204-1b5f-43c9-86ae-859b04f67449" />

## Comments

### @josiahg2502-glitch — 2026-11-06

Thanks. These are false alarms, but I can't promise they stop yet: the files aren't signed, and Defender judges new unsigned programs by what they
look like. Three things change in 1.0.3. The setup no longer carries old PowerShell scripts, one of which Defender named earlier. The launcher now
carries version information. And the install no longer writes an icon into the programs, which had made each player's copy a file nobody else
had. Every PC now gets the same files, so a false-positive report to Microsoft can clear them for everyone. Please tell me if 1.0.3 is flagged too.

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/40#issuecomment-6684423218>

### @Fr0stban3 — 2026-11-09

> Thanks. These are false alarms, but I can't promise they stop yet: the files aren't signed, and Defender judges new unsigned programs by what they look like. Three things change in 1.0.3. The setup no longer carries old PowerShell scripts, one of which Defender named earlier. The launcher now carries version information. And the install no longer writes an icon into the programs, which had made each player's copy a file nobody else had. Every PC now gets the same files, so a false-positive report to Microsoft can clear them for everyone. Please tell me if 1.0.3 is flagged too.

it stills flags

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/40#issuecomment-6732692219>

---
*Captured 2026-12-15 from https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/40 (GitHub API). Bodies and comments verbatim; images/links point at their original GitHub/Discord URLs.*
