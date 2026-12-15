# #35: mouse desynced with ingame cursor in mii facepaint editor

- **State:** closed
- **Author:** @Qwertypdeb
- **Created:** 2026-11-05 · **Last update:** 2026-11-05 · **Closed:** 2026-11-05
- **Labels:** none
- **URL:** https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/35
- **Comments:** 1

## Original report

mouse desynced with ingame cursor in mii facepaint editor. as a result, it’s harder to draw my miis. the desync is crazy. I can‘t even sync it with my mouse by moving it to the corner, because it heavily desyncs when I move it back out. (the cursor)

it seems like the sensitivity of the ingame cursor and the mouse cursor on windows isn’t synced. it moves at the same speed no matter how slow or how fast I move my mouse.

solution:
1: fix the sync so the mouse cursor ingame is assigned with the actual mouse
2: make it so we can move our cursor outside the window, like how we can in blender, so I can at least control my cursorthat way.

Here's a demonstration how I'd like the mouse to work: (in Eden, the mouse emulates the touch screen) https://cdn.discordapp.com/attachments/1567255998681317529/1567992493201428551/20261105-2000-35.4469845.mp4?ex=6aee324e&is=6aece0ce&hm=1a24d9c74652937f384e285fa4f7305692cb2155da383542cb0fa38149b3350b&

## Comments

### @josiahg2502-glitch — 2026-11-05

Fixed in 1.0.2, and thanks for the clear description. The pen was pushed along like a stick after the mouse's moves. When the
mouse moved faster than that push, the rest was dropped, so the pen stayed off by that much until you left the screen. Your idea
1 is what it does now: the pen is exactly where the mouse is, at any zoom and frame rate. In a test, strokes at up to 20 pixels a
frame came out as straight, unbroken lines right under the mouse.

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/35#issuecomment-6669354626>

---
*Captured 2026-12-15 from https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/35 (GitHub API). Bodies and comments verbatim; images/links point at their original GitHub/Discord URLs.*
