# #37: F12 (flicker sample) freezes the game: its draw log takes 8-20 minutes

- **State:** closed
- **Author:** @PedroLSCabral
- **Created:** 2026-11-05 · **Last update:** 2026-11-05 · **Closed:** 2026-11-05
- **Labels:** none
- **URL:** https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/37
- **Comments:** 0

## Original report

## What happens

Pressing **F12** (the flicker sample from the README) freezes the game: the picture stops and the game no longer reacts. It is not a deadlock, but it never comes back in any reasonable time. In both sessions where I pressed it I ended up closing the window, and the log ends with `window closed but the game did not end within 4 s: ended now`.

Version: v1.0.1 (commit `8a093f1`), OpenGL renderer, Windows 11.

## What the session logs show

The 8 pictures are saved fine (`flicker/f*.bmp`). The time goes into the draw log of the two frames after them:

| Session | Draws in the log when I closed it | Time after F12 | Per draw |
|---|---|---|---|
| frame 89 662 (long session) | 410 (`frame 89670`) | ~80 s | ~195 ms |
| frame 1 443 | 1 736 (`frame 1451`) | ~128 s | ~74 ms |

The island runs at ~3 300 draws a frame (`nvn_gl: frames 900..1200: 58.5 fps, 3267 draws ...`), so the two frames are ~6 600 draws. At that rate the sample would take **8 to 20 minutes** and ~160 MB of log (~25 KB a draw). Neither sample got past its first frame. The README says the game "pauses a few seconds".

## Why it is so slow

The draw log F12 forces (`g_dl_force` → `drawlog_now()`) is the full debug log (`SSBU_DRAWLOG`), which for **every draw**:

- waits for the GPU several times: the samples-passed query (`drawlog_begin` / `drawlog_end`, `glGetQueryObjectuiv`) and ~3 textures a draw with the centre texel read through `glGetTextureSubImage` twice, plus handle and view queries;
- walks every texture record (`g_all_tex`, never unlinked) for overlaps, for each large sampled texture, and `g_tex_ranges` for textures never drawn into;
- scans the whole first vertex buffer for its bounding box;
- prints the same dummy texture (id `0x102`, 4x4) up to ~25 times a stage;
- writes ~25 KB through `stdout`, which is unbuffered (`boot.c`: `setvbuf(stdout, NULL, _IONBF, 0)`), so every small `printf(" %g")` is its own write to the log file.

The hitch watchdog only samples state (no thread is suspended), and the log keeps growing until the window is closed, so this is slowness, not a lock.

## Suggested fix

A PR follows: a light draw log for F12 (the draws' state without read-backs, queries or walks of every texture), stdout buffered while it runs, and a 20 s time limit so the game always comes back. The full log stays available with an environment variable.

---
*Captured 2026-12-15 from https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/37 (GitHub API). Bodies and comments verbatim; images/links point at their original GitHub/Discord URLs.*
