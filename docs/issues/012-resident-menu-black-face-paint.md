# #12: Resident Menu Black Face Paint

- **State:** closed
- **Author:** @Scaw14001
- **Created:** 2026-10-30 · **Last update:** 2026-11-02 · **Closed:** 2026-11-02
- **Labels:** none
- **URL:** https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/12
- **Comments:** 1

## Original report

When you go into the resident menu, and click on anyone with face paint - even without editing anything. When you go back to the world, their face will be covered in a black box of face paint, only showing features that fall above the face paint. This black box appears in the face paint menu, and therefore any face-paint underneath the character is gone so you have to back up your face paint, and reapply any time you want to edit anything about a character including things like pronunciation (which is how I first discovered it).

There is only 2 characters on my island without face paint who seem unaffected, so i'm assuming its writing to the UGC file and making everything black, because even on reload they are still broken. 

<img width="1018" height="851" alt="Image" src="https://github.com/user-attachments/assets/4c2d99fe-afca-474d-b8f0-8e6a7fecbb38" />

## Comments

### @josiahg2502-glitch — 2026-11-02

Fixed in 1.0.0. Opening a Mii in Residents makes the game re-save its face paint from GPU memory, which never reached the save here, so it was saved black. A face paint that already turned black has to be drawn again, or restored from a backup made before it happened (launcher > SAVE DATA).

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/12#issuecomment-6566762878>

---
*Captured 2026-12-15 from https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/12 (GitHub API). Bodies and comments verbatim; images/links point at their original GitHub/Discord URLs.*
