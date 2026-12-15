# #66: os_threads.c: timeout conversion can overflow, and a timed wait can last longer than asked

- **State:** open
- **Author:** @Heitorlopes-dev
- **Created:** 2026-11-12 · **Last update:** 2026-11-12 · **Closed:** -
- **Labels:** none
- **URL:** https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/66
- **Comments:** 0

## Original report

**Where:** `runtime/os_threads.c`, version 1.0.3. Found by reading the code; no game symptom seen and not run in a test, so please treat these as review notes.

1. `ns_to_ms` (`static DWORD ns_to_ms(int64_t ns) { return ns <= 0 ? 0 : (DWORD)((ns + 999999) / 1000000); }`) truncates to 32 bits: a timeout of about 4.29e15 ns becomes exactly `INFINITE` (0xFFFFFFFF), 4,294,967,296,000,000 ns becomes 0 (immediate timeout), and `ns + 999999` overflows near `INT64_MAX`. Suggest clamping to `0xFFFFFFFE` (and treating `INT64_MAX` as infinite explicitly if that is what callers mean).
2. Timed waits restart the full timeout after each wakeup that does not satisfy the condition (the event wait helper and the message-queue put/get/peek loops): with competing waiters on an auto-clear event, a timed wait can last a multiple of the requested time. Suggest computing a deadline once and waiting for the remaining time.
3. `os_sdk_cv_wait` treats a negative `ns` as `INFINITE`. That is right for the untimed wrapper (`scv_wait` passes -1), but `scv_timedwait` passes the game's TimeSpan through, so a negative (already expired) timeout would wait forever instead of returning timeout. Question: is a negative TimeSpan meant to be infinite here?
4. Minor: `os_sdk_mutex_*` use a CRITICAL_SECTION, which is recursive; a non-recursive nn::os mutex locked twice on the console would deadlock. Probably harmless, mentioned for completeness.

---
*Captured 2026-12-15 from https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/66 (GitHub API). Bodies and comments verbatim; images/links point at their original GitHub/Discord URLs.*
