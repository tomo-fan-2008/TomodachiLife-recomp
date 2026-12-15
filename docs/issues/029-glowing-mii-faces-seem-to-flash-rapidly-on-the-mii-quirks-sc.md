# #29: glowing mii faces seem to flash rapidly on the mii quirks screen (gifting)

- **State:** open
- **Author:** @Qwertypdeb
- **Created:** 2026-11-04 · **Last update:** 2026-11-10 · **Closed:** -
- **Labels:** none
- **URL:** https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/29
- **Comments:** 8

## Original report

https://github.com/user-attachments/assets/8bd6d253-9a35-4e8f-bfb3-9565961633de

## Comments

### @Qwertypdeb — 2026-11-04

it also seems to not move with the mii
(video is too big, I'll put a link to it on discord: https://cdn.discordapp.com/attachments/1567255998681317528/1567653046417100820/20261104-2131-34.2722778.mp4?ex=6aecf62b&is=6aeba4ab&hm=c8c62eb239fbff403e71e0589bd29aefc13dba8e5dc70be77a23bb3333710109&)

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/29#issuecomment-6642675541>

### @Qwertypdeb — 2026-11-04

update: it also seems like the particles for gifting objects to miis also flash rapidly

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/29#issuecomment-6642703924>

### @Qwertypdeb — 2026-11-04

also happens on the news

https://github.com/user-attachments/assets/145ea5b4-042d-4390-8893-bb4e536546e2

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/29#issuecomment-6643865066>

### @Qwertypdeb — 2026-11-04

it seems to linger as well

<img width="1920" height="1080" alt="Image" src="https://github.com/user-attachments/assets/7461cf27-14ff-448d-952d-36496589b127" />

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/29#issuecomment-6645340015>

### @nitram779 — 2026-11-05

The same thing happens with streetlamps too

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/29#issuecomment-6655304982>

### @josiahg2502-glitch — 2026-11-05

Thanks for the videos, they show it clearly: the glow goes off in one of every three frames. Another player sees the same thing on
street lamps (see #34), so it is not only the paint. I could not reproduce it here on an RTX 3060 with 1.0.1, using a face with
Illuminate paint on the quirks screen. OpenGL was clean, and Vulkan lost the glow for a single frame twice in about 2,200 frames,
which is far from what your video shows. You were on 1.0.0, so could you check a few things?

1. Does it still happen in 1.0.2?
2. Which graphics card do you have?
3. Does switching the renderer change it (F1, then Renderer; it applies at the next start)?
4. If it does, press **F12** once while it is flashing, on the OpenGL renderer and on 1.0.2 (on older versions it freezes the game for minutes, #37), then please zip
   `build\work\flicker` with `play_*.log` of that session (in `build\logs`).

If you are willing to share your save, that would help too, since the paint on that Mii may matter.

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/29#issuecomment-6669357954>

### @josiahg2502-glitch — 2026-11-06

1.0.3 fixes one way a PC's timing could wipe a render target while the game was still drawing into it, in how the game's lazy clears were handled.
That may be what you see, but I can't confirm it, because the flicker has never shown up on my PC. Does it still happen in 1.0.3? If it does,
F12 while it happens saves what I need, and F12 now works on both renderers.

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/29#issuecomment-6684423848>

### @Qwertypdeb — 2026-11-10

> Thanks for the videos, they show it clearly: the glow goes off in one of every three frames. Another player sees the same thing on street lamps (see [#34](https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/34)), so it is not only the paint. I could not reproduce it here on an RTX 3060 with 1.0.1, using a face with Illuminate paint on the quirks screen. OpenGL was clean, and Vulkan lost the glow for a single frame twice in about 2,200 frames, which is far from what your video shows. You were on 1.0.0, so could you check a few things?
> 
>     1. Does it still happen in 1.0.2?
> 
>     2. Which graphics card do you have?
> 
>     3. Does switching the renderer change it (F1, then Renderer; it applies at the next start)?
> 
>     4. If it does, press **F12** once while it is flashing, on the OpenGL renderer and on 1.0.2 (on older versions it freezes the game for minutes, [F12 (flicker sample) freezes the game: its draw log takes 8-20 minutes #37](https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/37)), then please zip
>        `build\work\flicker` with `play_*.log` of that session (in `build\logs`).
> 
> 
> If you are willing to share your save, that would help too, since the paint on that Mii may matter.

I still experience it on the current version. But if it's relevant, my dump uses version 1.0.0. (for clarity, I use recomp version 1.0.3 and my rom is 1.0.0)

and yeah, I'll send you my save. Check discord dms.

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/29#issuecomment-6767683623>

---
*Captured 2026-12-15 from https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/29 (GitHub API). Bodies and comments verbatim; images/links point at their original GitHub/Discord URLs.*
