# #8: Audio Issues

- **State:** closed
- **Author:** @nitram779
- **Created:** 2026-10-29 · **Last update:** 2026-11-07 · **Closed:** 2026-11-07
- **Labels:** none
- **URL:** https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/8
- **Comments:** 6

## Original report

The lamp switching can be heard throughout the entire island, and buildings music is also dosen't work correctly.

https://github.com/user-attachments/assets/e0f54b12-3c23-4af1-9b8b-736ebab5ef4d

## Comments

### @josiahg2502-glitch — 2026-10-30

Thanks for the video! I found and fixed two things in the audio emulation that affect how distant and indoor sounds are processed (per-voice filters, and the game's own effect busses were being skipped). They'll be in the next build.

To check the rest I need a bit more detail, since I can't reproduce the exact moment here:
1. **Lamp switching:** what time of day does it happen (when the street lamps turn on in the evening, or the lightbulb icons over houses), and how far zoomed out is the camera?
2. **Building music:** which building, and what's wrong: playing when you're far away, missing, too loud, or restarting?

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/8#issuecomment-6511711371>

### @nitram779 — 2026-10-30

> Thanks for the video! I found and fixed two things in the audio emulation that affect how distant and indoor sounds are processed (per-voice filters, and the game's own effect busses were being skipped). They'll be in the next build.
> 
> To check the rest I need a bit more detail, since I can't reproduce the exact moment here:
> 
>     1. **Lamp switching:** what time of day does it happen (when the street lamps turn on in the evening, or the lightbulb icons over houses), and how far zoomed out is the camera?
> 
>     2. **Building music:** which building, and what's wrong: playing when you're far away, missing, too loud, or restarting?

* Lamp switching: Mii sometimes can interact rapidly with street lamps (even when sunny), and that can be heard even far away.
* Building music (Clothes Shop, Ferris Wheel, etc): The fade-in/fade-out effect doesn't work, and the music seems louder than it should be.

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/8#issuecomment-6520223391>

### @josiahg2502-glitch — 2026-11-02

1.0.0 has the per-voice filters and the game's effect busses mentioned before, and mixes every sample format. The far lamp sounds and the building music's fade are not fixed yet; thanks for the details, they are on the list.

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/8#issuecomment-6566767591>

### @josiahg2502-glitch — 2026-11-05

1.0.1 adds the game's master limiter, which was missing (many sounds at once went out unlimited, louder than on the Switch), and smooth volume changes. I also measured every sound while moving the camera across an island: the shop music and shop sounds do fade with the distance, as the game's data says (full within 2-4.5 units of the camera's target, gone at 10). I could not reproduce the lamp sound carrying across the island. If you still hear it in 1.0.1, could you say how far zoomed out the camera was, and whether a Mii was at the lamp?

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/8#issuecomment-6651289642>

### @josiahg2502-glitch — 2026-11-05

I believe this is the same bug as #30, now fixed in 1.0.2. Sounds the game had set to zero because they were far away were
played at full volume. For example the Market's night music played at full volume while the game had it at zero. Just above
zero it played at its real, quiet level, which is why the fade seemed not to work. Lamps go through the same path, but I did
not catch a Mii at a lamp in a test run, so please tell me if you still hear them from far away in 1.0.2, and how the
building music sounds now.

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/8#issuecomment-6669351261>

### @nitram779 — 2026-11-07

Streetlamps seems to be fixed.

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/8#issuecomment-6710808041>

---
*Captured 2026-12-15 from https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/8 (GitHub API). Bodies and comments verbatim; images/links point at their original GitHub/Discord URLs.*
