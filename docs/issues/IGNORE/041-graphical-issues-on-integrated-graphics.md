# #41: Graphical Issues on integrated graphics

- **State:** open
- **Author:** @KirbyFighter
- **Created:** 2026-11-06 · **Last update:** 2026-11-07 · **Closed:** -
- **Labels:** none
- **URL:** https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/41
- **Comments:** 2

## Original report

<img width="1919" height="1079" alt="Image" src="https://github.com/user-attachments/assets/30d69177-b2ad-4a86-a74e-ea9a2a82dbbd" />

### **Specs**
Core i7-1225U
16GB Ram
1TB SSD (Where Game is installed)
Intel Iris Xe Graphics Driver Version 32.0.101.7092 with 8GB shared GPU memory

## Comments

### @josiahg2502-glitch — 2026-11-06

Thanks for the picture and the specs. The speckles follow the hair because those draws read the picture they are drawing into, and what that
returns is up to the driver. 1.0.3 gives them a copy to read on Intel graphics. I don't have an Intel GPU here, so I could only test that the
new path draws correctly on another card. Could you tell me if the speckles are gone?

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/41#issuecomment-6684422934>

### @KirbyFighter — 2026-11-07

The speckles are still around even on version 1.0.3

<img width="4032" height="2268" alt="Image" src="https://github.com/user-attachments/assets/c14f426a-32d1-494d-bc1f-1ca17d1bed90" />

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/41#issuecomment-6702722400>

---
*Captured 2026-12-15 from https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/41 (GitHub API). Bodies and comments verbatim; images/links point at their original GitHub/Discord URLs.*
