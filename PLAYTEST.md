# Playtest rule — update the README after every run

**After every playtest run, update the performance numbers in `README.md`
("Current status" section) from that run's log, before doing anything else.**

## What to record — island only

- **Busy-island gameplay performance only.** Never menus, title screen, or
  intro numbers. Menu fps is always ~60 (a handful of draws) and says
  nothing about renderer performance.
- Use **steady-state island windows only**: exclude the scene-load hitch
  window (roughly the first ~2,000 frames after entering the island) and
  any loading/stutter frames. If a run only reached menus, or quit during
  loading, **do not change the README numbers** — there is nothing valid
  to record.
- Quote numbers the way the existing table does: fps **range** across busy
  windows plus the draw-count range (draws/frame), the renderer, the
  hardware/settings context (already in the README "Tested hardware"
  section — don't duplicate it), and the source log filename in
  `build/logs/`.
- Update only the row for the renderer actually measured. Never estimate
  the other renderer's numbers from a single-renderer run.
- Append the detailed per-window numbers and caveats to
  `docs/RENDERER_PERFORMANCE_LOG.md`; the README gets the summary only.

## Validating a run before quoting it

A run's numbers may only go into the README if:

- it ran from a pristine save copy with identical setup,
- it exited cleanly (exit code 0),
- the machine was idle during the run (no builds, no background CPU load —
  check for stray processes first; a uniformly slow run usually means
  something else was eating CPU),
- fps/draw counts come from matched steady-state windows, never from the
  load window or a single best frame.

If a run fails these checks, fix the cause and re-run; do not quote it.

## Honesty rules

- No cherry-picking: report the range seen across busy windows, including
  bad ones that are part of normal gameplay.
- No extrapolating (e.g. "would be 60 fps at fewer draws") — state what
  was measured, at what draw count.
- If performance got worse, the README says so. Numbers are updated to
  match reality, not to look better.
