# #65: Lifter: STXR emulation succeeds after an ABA change (no exclusive monitor), and STLR→LDAR is not store→load ordered

- **State:** open
- **Author:** @Heitorlopes-dev
- **Created:** 2026-11-12 · **Last update:** 2026-11-12 · **Closed:** -
- **Labels:** none
- **URL:** https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/65
- **Comments:** 0

## Original report

**Where:** `runtime/runtime.h` (`DEF_STX`, `DEF_MEM_AR`), `tools/lifter/recomp.py`. Version 1.0.3, x86-64 Windows, clang 9.

**Not seen as a game bug yet.** These are differences from ARMv8 semantics proven with synthetic tests written in the lifted style with the repo's own helpers. Whether Tomodachi Life depends on them is not established.

**1. ABA: STXR succeeds where an ARM monitor must fail**
`stxN` stores with `__sync_bool_compare_and_swap(addr, c->ex_val, v)`: it only checks that the value is the one LDXR read. On ARM any store by another observer to the monitored address between LDXR and STXR clears the monitor and STXR fails.
- Deterministic test: thread A `LDXR` reads 5; thread B stores 6, then 5; A's `STXR` returns 0 (success). ARM requires 1.
- Treiber stack (pop: `LDAXR head; ldr next; STXR`; push: `LDXR/STXR`), 8 nodes: correct with 2 threads, list corrupted (length 1 of 8) with 4 threads, at -O1 and -O2. Real exclusives are immune to this ABA.
- Counter / lock-bit uses are not affected (verified: spinlock and atomic increment exact with 2-8 threads, 24M ops).
- Counts in the 1.0.0 lift (grep of generated C): 6,913 `stx32`, 926 `stx64`, 23 `stx8`, 12 `stx16`, 6 `stxp64`.
- Possible mitigation: a per-address version/sequence word or a striped lock in the monitor (costly); or first scanning the game for LL/SC loops that pop from lock-free lists.

**2. STLR then LDAR is not ordered store→load**
`wrl` is a release store and `rda` an acquire load: on x86 both are plain moves. ARMv8 LDAR/STLR are RCsc: an STLR followed by an LDAR in program order may not be reordered, which is what C++ `seq_cst` atomics compile to on AArch64.
- Store-buffer litmus (`stlr x; ldar y` || `stlr y; ldar x`), 3,000,000 iterations: 4,472 outcomes (0,0), forbidden on ARM. With `DMB ISH` in between: 0 (correct).
- 258 STLR sites in the 1.0.0 lift (wrl8 55, wrl16 1, wrl32 136, wrl64 66).
- Possible fix: make `wrl` a `__ATOMIC_SEQ_CST` store (xchg on x86), cost only at those 258 sites.

Test source available on request (stress.c, about 300 lines, uses runtime.h only).

---
*Captured 2026-12-15 from https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/65 (GitHub API). Bodies and comments verbatim; images/links point at their original GitHub/Discord URLs.*
