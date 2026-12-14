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

## Testing
- Build the project after making changes.
- Run relevant tests where available.
- Investigate build failures rather than ignoring them.
- Report any untested changes.

## Playtests
- After every playtest run, update the README performance numbers per `PLAYTEST.md` (busy-island gameplay only, never menus).

## Commits
- Commit your changes when a unit of work is complete, built, and validated. Write a clear message describing what changed and why.
- Commit under the configured `TomoFan` GitHub identity (already set in git config, local and global). Do not change the git identity, and do not use `--global` config changes.
- Pass `--no-verify` to `git commit`.
- Stage only the files you changed for this unit of work. Do not include unrelated working-tree changes, and never commit build outputs or run logs under `build/`.