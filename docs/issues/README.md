# Issues — TomodachiLife-recomp

Snapshot of the issue tracker at https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues, captured 2026-12-15 via the GitHub API.
One Markdown file per issue (report + comments, verbatim), named `<number>-<slug>.md`.

**14 open issues included — Windows on Intel/NVIDIA only.** Triaged 2026-12-15 at the maintainer's request: fixed/irrelevant reports were deleted (below, still in git history at `bb67dd7` and on the tracker as source of truth), and every non-Windows or non-Intel/NVIDIA report was moved verbatim to [IGNORE/](IGNORE/README.md). Only the issues below are actioned from this snapshot. (Earlier same-day removals stand: the 32 closed tracker issues, plus #44/#64 and #54/#62/#66/#67/#68/#69/#71/#76/#78 resolved in this tree — see git history.)
Relevance screening: every tracker issue is a report, question, or feature request about this project (the port, its installer/tooling, or running it on Windows/Linux/Steam Deck/Android).

**Deleted 2026-12-15 as fixed or irrelevant:**
- #42 "Can't input text on Steam Deck" — the on-screen keyboard bug was fixed in 1.0.3 and the reporter confirmed "the keyboard appeared" after reinstalling; the remaining symptom they mention is #50 (now in IGNORE/).
- #53 "weird ghost thing during sprinkler dream" — bare expired Discord video link, no description, platform, or specs; nothing actionable to keep.
- #74/#75 "RecompLauncher support" — implemented in this tree (`d1722bb`: `recomplauncher.json`, `--prepare` wrapping the installer, settings over `graphics.ini`).

**Excluded (2 PRs — not issues — and 1 non-issue):**
- PR #2 [closed]: Add lz4 to requirements — https://github.com/josiahg2502-glitch/TomodachiLife-recomp/pull/2
- PR #38 [closed]: F12 no longer freezes the game: a light flicker-sample draw log with a 20 s limit — https://github.com/josiahg2502-glitch/TomodachiLife-recomp/pull/38
- #20 "Thanks :)" — a thank-you note; the author states explicitly "this isn't a problem I'm having with the game". Not an issue; excluded per the relevance filter.

| # | Issue | State | Comments | Opened |
|---|---|---|---|---|
| 29 | [glowing mii faces seem to flash rapidly on the mii quirks screen (gifting)](029-glowing-mii-faces-seem-to-flash-rapidly-on-the-mii-quirks-sc.md) | open | 8 | 2026-11-04 |
| 34 | [Shadow flickering](034-shadow-flickering.md) | open | 11 | 2026-11-05 |
| 41 | [Graphical Issues on integrated graphics](041-graphical-issues-on-integrated-graphics.md) | open | 2 | 2026-11-06 |
| 43 | [issues with face paint menu](043-issues-with-face-paint-menu.md) | open | 3 | 2026-11-06 |
| 46 | [21:9 has a few issues](046-21-9-has-a-few-issues.md) | open | 1 | 2026-11-06 |
| 49 | [Game Crashes while loading into save](049-game-crashes-while-loading-into-save.md) | open | 0 | 2026-11-06 |
| 52 | [weird room shadow activity](052-weird-room-shadow-activity.md) | open | 0 | 2026-11-06 |
| 55 | [grid not rendered in island builder](055-grid-not-rendered-in-island-builder.md) | open | 0 | 2026-11-07 |
| 56 | [visual clunks](056-visual-clunks.md) | open | 0 | 2026-11-07 |
| 58 | [Crash after trying Mii gettin relationship or on some occasions](058-crash-after-trying-mii-gettin-relationship-or-on-some-occasi.md) | open | 0 | 2026-11-08 |
| 63 | [these lights are black at certain angles](063-these-lights-are-black-at-certain-angles.md) | open | 0 | 2026-11-10 |
| 65 | [Lifter: STXR emulation succeeds after an ABA change (no exclusive monitor), and STLR→LDAR is not store→load ordered](065-lifter-stxr-emulation-succeeds-after-an-aba-change-no-exclus.md) | open | 0 | 2026-11-12 |
| 73 | [cant see text on screen after launching game](073-cant-see-text-on-screen-after-launching-game.md) | open | 0 | 2026-11-27 |
| 77 | [Intel UHD 620 (Vulkan): missing letters, flat colors, blurry screen](077-intel-uhd-620-vulkan-missing-letters-flat-colors-blurry-scre.md) | open | 0 | 2026-11-30 |

---

Status notes for the kept issues (from the 2026-12-15 snapshot pass, still accurate):
#34/#29/#52: the same subresource bound as two colour targets (the test-build fix that "seemed fixed" on OpenGL but never landed here) is now deduplicated on both backends (`7ec5b11`) — GL attaches nothing at the repeat slot, Vulkan draws it into a matching-format discard attachment; the repeat is logged. Follow-ups: the Vulkan depth copy is now retaken per feedback draw, `OP_CLEARDS` invalidates it, the discard pool grows past 64 scratches, and on OpenGL the duplicate test runs before `rt_view` so a discarded compressed slot cannot flush an undrawn scratch (`13323b5`, `1b07cd3`). All three stay open until the reporters retest (the fire-pit shadow scene for #34).
#41 (Intel Iris Xe speckles): the Vulkan colour-target copy sampled while bound is retaken before every such draw (for any bound level the sampler reads, not just level 0), depth copies likewise, and every write path (clears, uploads, alias copies, compressed copy-back) invalidates the sampled copy (`15f5c45`, `13323b5`); stays open until the reporter retests.
#77 (Intel UHD 620): OpenGL now creates a versioned (4.6/4.5/4.3) compatibility context via `wglCreateContextAttribsARB` instead of a legacy context where Intel's ICD exposes almost no modern entry points — the "OpenGL does not start at all" half (`6b2e4b3`). On Vulkan, Intel decodes ASTC to RGBA8 instead of sampling it natively (feature flags pass there while blocks decode flat/wrong; `SSBU_VK_NO_ASTC=0` opts back in) (`13323b5`); the per-format property probe remains for other vendors. Stays open until the reporter retests both backends.
#55 (island-builder grid): Vulkan dropped NVN line-loop draws outright; they now draw as a strip plus a staged closing segment (`52569b2`). On OpenGL (the reporter's backend): line width is clamped to ≥ 1.0 like Vulkan, and the alpha discard is no longer emitted for shaders whose output map has no alpha channel — there `frag0.a` is a synthesised 0.0, so any alpha test discarded every fragment (`6b2e4b3`, `087999d`). #55 stays open for the reporter's retest / F12 grid on/off draw-log diff.
#49 ("crashes while loading into save") is traced from the attached log: Vulkan device-memory exhaustion on a 2 GB MX450 at the Press-A island load (`vkAllocateMemory … VK_ERROR_OUT_OF_DEVICE_MEMORY; 2026 MB allocated`), which exited with no fallback and no crash file. The allocator now frees unused blocks and retries, then falls back to another heap (host-visible preferred), exiting only when every type fails; and `renderer=auto` now also finds display-less NVIDIA adapters via DXGI (`bb4425d`). Workaround until then: `renderer=opengl`. Stays open until the reporter retests on the MX450.
#58 (gettin' relationship crash): the fault is a guest null write (+0x10) in lifted code, but the crash file and play log are from different runs (the file is appended across runs) and the lifted functions are unnamed without the reporter's `.dll.map` — no fix is claimed; crash headers now carry the process id so same-run pairs are verifiable (`bb4425d`).
#73/#77 (blank letters: a dialog font in #73, capitals/accents in Spanish on Intel Vulkan in #77) gained glyph-outline failure logging in nnfontll.c (`24be874`); both stay open until a reporter's log says whether the outlines or the texture upload are at fault.
#65 (SB litmus / lock-free corruption): the STLR→LDAR half was fixed in `2972edf`. The STXR ABA half is now addressed with striped version counters (`ba96af2`): every guest store bumps a per-stripe version before writing, LDXR/LDXP snapshot it (new `Ctx.ex_seq`, both lifters emit it), and STXR/STXP fail if the stripe moved even when the value round-tripped back — a false failure is legal on ARM, a false success was the bug. One process-wide table (exe-owned, handed to the game/NRO DLLs at bind); difftest ABA sequences pass as expect-divergence vs Unicorn. Module DLLs need a rebuild (`build.py nro`) to gain the check; a documented residual race (seq read vs CAS not atomic together) remains. Perf follow-up the same day: the locked bump on every guest store is now watcher-gated (a per-stripe reservation count; stores take a relaxed load and only pay the locked bump while a reservation is live; both lifters emit `ex_reserve`/`ex_clear`), which removes that tax from busy frames without changing the check's outcome — difftest 38,619/38,619 including the ABA expect-divergence sequences, and a long minimized Vulkan smoke runs clean with no `STXR failing` spam. Stays open pending reporter retest.
#43's load-time bug is fixed in 1.0.3 (reporter confirms load times are fine); the ~40 fps canvas cap on an RTX 2060 remains.

---
*Captured 2026-12-15 from https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues (GitHub API, state=all). Triaged the same day: #42/#53/#74/#75 deleted as fixed/irrelevant, #17/#45/#50/#51/#60/#61/#70 moved to IGNORE/ as not Windows Intel/NVIDIA.*
