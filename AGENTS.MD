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