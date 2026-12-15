# #36: Mii face paints don’t update during mii creation

- **State:** closed
- **Author:** @Qwertypdeb
- **Created:** 2026-11-05 · **Last update:** 2026-11-05 · **Closed:** 2026-11-05
- **Labels:** none
- **URL:** https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/36
- **Comments:** 1

## Original report

they don’t seem to apply the update until I create the mii. which is weird.

I just tried to edit it or my mii, but now it reverted back to the original prior to the update. they seem to have trouble saving.

I used another mii as the template. (my mii is unfinished, to sorry it looks bad, lol. I intended to finish my mii later)

it doesn’t seem to save probably either. because it reverts, i can‘t save my progress and have to redo it it each timeZ it’s annoying.

<img width="1280" height="720" alt="Image" src="https://github.com/user-attachments/assets/6683b6b0-500d-4715-9017-a0c8100d0470" />

<img width="1280" height="720" alt="Image" src="https://github.com/user-attachments/assets/7a1bb313-6cc2-47fb-917f-b2d41fcff45f" />

<img width="1280" height="720" alt="Image" src="https://github.com/user-attachments/assets/a2c04df2-fb4b-417a-a185-40fd194717e5" />

## Comments

### @josiahg2502-glitch — 2026-11-05

Thank you, the pictures made this clear. I reproduced both problems, and both are port bugs, fixed in 1.0.2:

- **The face not updating:** when you press Done, the game writes the new paint into the face's texture from the CPU. If the Mii already had a paint, the
  renderer ignored that write until the Mii was loaded again.
- **The paint going back:** the game keeps two things, the finished face and the canvas you paint on. It saves the canvas from a texture's memory, and the port only
  sent your strokes to the graphics card, so what got saved was the old canvas, or an empty one. That is why your Mii looked right while the editor showed the older red paint.

In my tests strokes now stay after leaving the editor, reopening it, and restarting the game.

One limit: paints made before 1.0.2 never saved their canvas, so yours still opens with the old red one. The black paint stays on your Mii unless you press Done there (Quit
keeps it), and anything you paint from 1.0.2 on saves properly. I'm sorry, but to edit the black paint further you would have to paint it again: the save holds only the finished
face, not its canvas.

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/36#issuecomment-6669349898>

---
*Captured 2026-12-15 from https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/36 (GitHub API). Bodies and comments verbatim; images/links point at their original GitHub/Discord URLs.*
