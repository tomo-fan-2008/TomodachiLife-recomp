# AI Development Guidelines

## Project goals
- Improve game stability and reliability.
- Fix bugs without introducing regressions.
- Improve code readability and maintainability.
- Preserve existing game functionality.

## Development rules
- Inspect existing code before making changes.
- Avoid unnecessary rewrites.
- Follow existing coding conventions.
- Don't remove functionality just to simplify implementation.
- Don't modify generated files unless necessary.
- Explain significant architectural changes.
- Keep user-facing documentation concise; avoid enumerating every function name.
- Do not overshare internal details or sensitive information in logs, commits, or documentation.

## Testing
- Build the project after making changes.
- Run relevant tests where available.
- Investigate build failures rather than ignoring them.
- Report any untested changes.

## Playtests
- After every major change (code, not a docs-only change), playtest before calling the unit done: build, launch into a busy island scene, and move/pan the camera around so the view is actively busy (never menus, the title screen, loading areas, or an idle camera). Let shader preparation finish first.
- Report the fps from that run to the README per `PLAYTEST.md` (steady busy-island windows at frame >= 3000, pristine save, clean exit, idle machine), updating only the measured renderer's row; append the detailed per-window numbers and caveats to `docs/RENDERER_PERFORMANCE_LOG.md`.
- Minimized/off-screen smoke runs are for crash/stability and hitch validation only; they never count as the fps playtest above.

## Commits
- Commit your changes when a unit of work is complete, built, and validated. Write a clear message describing what changed and why.
- Commit under the configured `TomoFan` GitHub identity (already set in git config, local and global). Do not change the git identity, and do not use `--global` config changes.
- Pass `--no-verify` to `git commit`.
- Stage only the files you changed for this unit of work. Do not include unrelated working-tree changes, and never commit build outputs or run logs under `build/`.