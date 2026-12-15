# #13: Installer fails at "Build tools" due to SSL Certificate Verification Error

- **State:** closed
- **Author:** @titonerdplay
- **Created:** 2026-10-30 · **Last update:** 2026-11-02 · **Closed:** 2026-11-02
- **Labels:** none
- **URL:** https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/13
- **Comments:** 1

## Original report

Hello! I'm trying to install the native PC port, but the installer consistently fails during the Build tools step with an SSL certificate error, preventing it from downloading the required runtime, ImGui, and LLVM dependencies.

Here is the error from the log:
[tools] FAILED: URLError: <urlopen error [SSL: CERTIFICATE_VERIFY_FAILED] certificate verify failed: unable to get local issuer certificate (_ssl.c:1032)>

System Info:

OS: Windows 11 64-bit

I am attaching the full installer_window.log file below for more details. Thank you for your work on this project!

[installer_window.log](https://github.com/user-attachments/files/34185540/installer_window.log)

<img width="1172" height="1012" alt="Image" src="https://github.com/user-attachments/assets/cc50ba6a-b267-45b3-8a94-16785fcf4013" />

## Comments

### @josiahg2502-glitch — 2026-11-02

Fixed in 1.0.0: when Python rejects a certificate (antivirus HTTPS scanning, company proxies), the installer downloads with Windows' own `curl.exe` instead. Every download is still checked against its fixed SHA-256.

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/13#issuecomment-6566763355>

---
*Captured 2026-12-15 from https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/13 (GitHub API). Bodies and comments verbatim; images/links point at their original GitHub/Discord URLs.*
