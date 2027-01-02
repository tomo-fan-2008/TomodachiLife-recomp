
# Tomodachi Life: Living the Dream — native PC port

A static recompilation of *Tomodachi Life: Living the Dream* (Nintendo Switch, title `010051F0207B2000`) into a native
PC program. The game's own code is translated to C and compiled for your PC — no emulator runs underneath.

Also for **Linux and Steam Deck** ([docs/LINUX.md](docs/LINUX.md)) and **Android handhelds** ([docs/ANDROID.md](docs/ANDROID.md)).

[![Works with RecompLauncher](https://img.shields.io/badge/works%20with-RecompLauncher-2ea44f)](https://recomplauncher.com)

**Nothing from the game is in this repository or in the release downloads.** You build it on your own PC from your own
dump, with your own console keys. Not affiliated with or endorsed by Nintendo.

---

## Current status

The port boots, runs its intro, reaches the island, and runs gameplay. Performance is the main open work item,
especially on Vulkan in busy scenes, which are still **nowhere near 60 fps**. The newest captures (OpenGL
2026-12-14; Vulkan 2026-12-28, RTX 3070, 2560x1440 windowed, mailbox pacing) are summarized in
[docs/RENDERER_PERFORMANCE_LOG.md](docs/RENDERER_PERFORMANCE_LOG.md):

| Renderer | Menus (~10 draws/frame) | Busy island (~2,000-5,000 draws/frame) | Log |
|---|---|---|---|
| OpenGL | ~59 fps | 50.9-56.9 fps at 2,515-3,216 draws/frame (steady-state windows from frame 3000; worst 50.9 fps at 3,149 sampled draws/frame) | `build/logs/game_20261214_151442.log` |
| Vulkan | 60.0 fps | 26.5-60.0 fps at 2,445-4,723 draws/frame (steady-state windows from frame 3000+ in the 2026-12-28 recorded-route capture; 2560x1440 windowed, resolution scale 1.50, vsync=mailbox, latency=normal; recorded camera route replayed from a pristine save copy; worst 26.5 fps at 4,723 draws/frame; worst steady p99 320.1 ms, 1% lows 3.1-27.4 fps) | `build/logs/game_20261228_070720.log` |

- In the 2026-12-14 paired captures, at matched draw counts OpenGL delivered roughly **1.2x** Vulkan's
  busy-scene frame rate at ~2,600-2,800 draws/frame (54.4 fps OpenGL at 2,759 draws vs 44.2 fps Vulkan at
  2,696 draws—and 48.1 fps at 2,725 draws). The previous Vulkan capture (after the STXR watcher gate, the
  lock-free sync-object look-up, the set-1 key/bind cuts, the texture-invalidate gate, the
  Vulkan shader-parity / retire-gate fixes, the SSBO barrier fixes and the Vulkan sampler parity fix;
  borderless on a 3440x1440 ultrawide monitor, targets widened 1.344x to fit) averaged 37.1-59.1 fps
  across steady windows from frame 3000 at 936-5,163 draws/frame. At the busiest matched draw counts
  (~5,100 draws/frame) the averages improved to 45.9-46.0 fps (vs 32.3 fps at 5,226 draws in the previous
  capture), and per-draw preparation at >=3,000 draws is a median 2.00 us/draw (vs 2.35 previously);
  the routes are not frame-matched, so this is directional, not a precise per-commit attribution, and
  the sampler change itself is a correctness fix, not a performance change. Two steady windows still
  hitch badly (worst p99 74.28 ms, worst 1% low 13.5 fps), so busy Vulkan is still not a stable 30 fps
  at all times (see the performance log). The newest 2026-12-18 capture (standard 1280x720 windowed
  settings, vsync off, resolution scale 1.00, active camera panning) measured 26.1-29.4 fps across
  5,257-6,088 draws/frame, worst steady p99 57.91 ms and 1% lows 17.3-22.3 fps; its route and settings
  differ from earlier captures, so compare per-draw preparation rather than raw fps. A separate instrumented
  A/B with `TOMO_VK_INVAL_DEFER=1`
  cut frames over 34 ms from 72.7% to 3.7% and removed the invalidate-blocked hitch rows, but the
  default stays synchronous pending ordering evidence for guest direct reads and `snap_fill` copies
  (details in the log). The Vulkan gap is CPU
  draw-preparation cost per draw (about 4.0-5.1 us/draw instrumented depending on scene, ~13-15 ms/frame at 3,000 draws), not GPU
  throughput (GPU work is ~6-8 ms/frame busy; wait-for-GPU is now ~2.4-3.5 ms/frame after submission
  splitting, down from ~12.6 ms). OpenGL's equivalent submit cost is about 2-3 us/draw including in-submit waits (preparation alone
   ~1.8-2.2 us/draw instrumented).
- Phase 1 of the Vulkan fix (deferred texture/pool mutation, `SSBU_VK_DEFER_MUT=1`) removed about
  3.8 us/draw of barrier cost in a controlled A/B. Phase 2 cuts since then (live compute-buffer index,
  `bx_scan` TEX.B-skip, compute-buffer search cache, set-0 descriptor cache) and the 2026-12-14 overhaul
  (submission splitting at 250 draws, `SSBU_VK_SPLIT=0` rollback; merged `cb_assemble` scan and bounded
  kept-range search, −0.73 us/draw in a same-code A/B; sorted kept-buffer index; write-watch-validated
  `bx_scan` memo, `SSBU_VK_BXWW=0` rollback) brought instrumented preparation from ~6.5-7.0 to
  ~5.8 us/draw. The next batch (bounded `cb_assemble` collect over the live index and the frozen sorted
  kept window, −0.25 us/draw in a same-code A/B, `SSBU_VK_CBASMBOUND=0` rollback; a bloom prefilter for
  the bindless scan, `bl_scan` ~0.35 to ~0.11 us/draw in its A/B scene, `SSBU_VK_BLBLOOM=0` rollback;
  per-pass pipeline-target caching; repeat vertex-input and set-0 bind skips; versioned `c2` ring uploads;
  larger sampler-memo and CB-search caches) brought it to ~4.9 us/draw. Recycling the universal-layout
  descriptor sets after their slot's fence (set-0 allocate 0.15 vs 0.24-0.25 us/draw in a same-binary A/B,
  `SSBU_VK_SETRECYCLE=0` rollback) saves another ~0.1 us/draw. A stamp-validated cross-batch sampler
  memo (`SSBU_VK_RESMEMO_XB=0` rollback) converts 0.36 generation-killed misses/draw: textures -13%
  and total preparation -4% per draw in a same-run alternating-window A/B. A version-validated
  negative cache for kept-buffer fallthroughs in `buf_ref` (`SSBU_VK_CBNEG=0` rollback) removes
  3.79 redundant kept walks/draw: buffers -23% and total preparation -25% per draw in a same-run
  alternating-window A/B (including knock-ons from fewer landings). The kept-fallthrough cache also
  caches the ring offset it reached when `R.gen` and `R.ring_wraps` are unchanged
  (`SSBU_VK_CBNEGRING=0` rollback; default on), so repeat fallthroughs skip `ring_put`'s
  hash/probe/revalidation entirely. A further ring-offset slot cache (`SSBU_VK_RINGOFF=0` rollback; default on)
remembers which `R.acache` slot held each range's ring offset and returns it directly on repeat `ring_put`
calls within a generation, skipping the probe loop. A last-N repeat of consecutive `ring_put`
lookups (`SSBU_VK_RPLAST=0` rollback; default on) skips the hash+probe for the ~8 of 10
range lookups/draw that repeat the same few ranges; each answer is validated against the acache
slot (addr/size/off with matching gen and wrap count) like the arlast fast path. In instrumented runs the cached offsets hit ~2.5-3.7 times/draw
  and lowered `buf_ref` preparation, but those runs were not frame-matched (route divergence and
  DRAWPROF overhead), so treat the per-draw delta as directional only (details in the log). Opt-in
  `SSBU_VK_RINGOFF=check` / `SSBU_VK_CBNEGRING=check` verifiers recompute the bypassed result and found
  no divergence across 11.7M / 6.6M hits in a diagnostic run; the defaults remain unchanged. GPU
  decoding of ASTC blocks on GPUs without ASTC textures (`SSBU_VK_GPU_ASTC=0` rollback) removes the
  scene-load first-use hitch: the profile that found it measured 1.13-1.97 s of ASTC source reads in
  single 300-frame load intervals and a 248 ms single-frame at-use upload, while the GPU path's check
  run (`SSBU_VK_ACD_CHECK=1`) compared 3,000 decoded levels against the software decoder with 0
  differing texels and reduced those intervals' ASTC reads to tens of ms. Bounded write-watch
  validation (`SSBU_VK_WWLE=0` rollback) and a push-constants
  repeat skip (`SSBU_VK_PUSHSKIP=0` rollback) followed on 2026-12-15: the stamp questions the sampler memo
  and the stream ring ask ~2-3 times a draw now stop at the first page past the remembered stamp (with
  identical trust marking), and an unchanged push on the same layout in the same command buffer is not
  re-sent; in same-run alternating-window A/Bs the cross-batch validation cost fell 0.15 to 0.11 us/draw and
  the push-constants segment halved (0.04 to 0.02 us/draw), with total preparation within noise — small,
  targeted cuts, not a headline change. Building the set-0 cache key and write list from the just-built
  buffer list instead of rescanning the stages' bitfields twice (`SSBU_VK_BSET0FAST=0` rollback) saved a
  further 0.10 us/draw of descriptor preparation in a same-run A/B later that day. Caching the vertex-input
  descriptions keyed on their exact inputs, and skipping a repeat description send when only the vertex
  buffers changed (`SSBU_VK_VIDCACHE`/`SSBU_VK_VIDSPLIT=0` rollbacks), trimmed a further ~0.04 us/draw in
  same-run A/Bs. Rejecting bindless-scan words outside the table's exact tex/sampler id bounds before the
  bloom filter (`SSBU_VK_BLID=0` rollback) cut that scan a further 10-18% per word in same-run A/Bs
  (~0.02-0.04 us/draw). Steady-state instrumented preparation remains ~4.0 us/draw in the CBNEG A/B's
  on-windows. Busy-scene Vulkan remains well below OpenGL and far from 60 fps
  at 3,000+ draws/frame. Remaining targets (`ring_put` streaming, texture resolves, descriptor sets,
  and push descriptors, which need the universal descriptor layout split) are tracked in the plan
  and log above. The OpenGL submit path got the same treatment on 2026-12-14 (cross-batch
  texture-handle memo, `TOMO_HMEMO=2` rollback; change-only texture-table uploads, `TOMO_TEXDIRTY=0`;
  stamp-validated arena front-cache, `TOMO_AFRONT=2`): in a same-binary A/B, vertex-buffer
  preparation fell 9-19% per draw with no whole-frame change, because busy OpenGL frames are
  SyncWait-bound rather than preparation-bound (details in the log).
- Vulkan 3D slice attachments now use the guest layer (`target_view` in `runtime/nvn_vk_draw.c`): `eview_of`
  forces `lay0=0` for 3D textures (that is the sampled view), so every 3D render-target slice aliased slice 0.
  The wishing-fountain wishes-menu backdrop flickered to a blue mask for exactly that reason: its 240x135
  thumbnail chain builds an 8x8x8 colour-grade LUT by binding the same 3D texture eight times in one MRT pass
  (slices 0-7; the shader never touches `gl_Layer`), so slices 1-7 were left unwritten and the LUT apply read
  black past slice 0. Slices now attach at the raw guest `lay0`, clamped to the bound mip, as OpenGL's
  `layered_rt` already did. 2D-array targets bound over several layers still get layered attachments;
  `SSBU_VK_LAYERED=0` disables those (3D slices are unaffected).
- Full per-window tables for both renderers, caveats, and how to reproduce a run:
  [docs/RENDERER_PERFORMANCE_LOG.md](docs/RENDERER_PERFORMANCE_LOG.md),
  [docs/VULKAN_PERFORMANCE_PLAN.md](docs/VULKAN_PERFORMANCE_PLAN.md),
  [docs/VULKAN_PERFORMANCE_VALIDATION.md](docs/VULKAN_PERFORMANCE_VALIDATION.md).

**Still open:** Vulkan performance on large/busy islands (CPU draw preparation), three-frame flicker on some
GPUs, and the face-paint upscaler (see [Known issues](#known-issues)).

---

## Tested hardware and software

The numbers above and in the handoff document were measured on this machine:

| Component | Spec |
|---|---|
| CPU | Intel Core i9-9900KF, 16 logical processors |
| GPU | NVIDIA GeForce RTX 3070, 8 GB |
| Graphics driver | NVIDIA 610.88 (Vulkan 1.4.341, OpenGL 4.6.0) |
| RAM | 20 GB DDR4 (20,395 MB reported) |
| Storage | Samsung 980 NVMe |
| OS | Windows 10 Home 64-bit, build 19045 |
| Display | 144 Hz |
| Game | *Tomodachi Life* 1.0.4 (`main` text `0x256d250`) |
| Capture settings | 1280x720 windowed, vsync off (the port's own 60 Hz clock), docked, resolution scale 1.00 |

Testing was done on NVIDIA hardware with both the OpenGL and Vulkan back ends. AMD, Intel, and real Steam Deck / Android
handheld hardware are not available to the maintainers; those paths are implemented and partially emulated but less
tested (see [docs/LINUX.md](docs/LINUX.md) and [docs/ANDROID.md](docs/ANDROID.md)).

---

## What you need

- Windows 10 or 11, 64-bit; about 15 GB free; 8 GB of RAM or more (16 GB recommended).
- Windows' page file left on (automatic is best), with room to grow on its drive: the game asks Windows for about 13 GB
  though it uses far less. Without that room it can crash with error `0x00000004`.
- A GPU with Vulkan 1.3 or OpenGL 4.5. The game picks by itself: OpenGL on NVIDIA cards, Vulkan on AMD and Intel
  (PC Settings, **Renderer**, changes it).
- Your game files, dumped from your own Switch:
  - **the base game** (`.nsp`, `.nsz` or `.xci`; title id `010051F0207B2000`), and optionally
  - **the 1.0.4 update** (`.nsp` or `.nsz`; `010051F0207B2800`, version `v262144`). Without it you get 1.0.0.
    The update on its own is not enough — it only holds the files that changed — so the base game is always
    required, with or without the update (issues #76, #78).
- Your console's **`prod.keys`** (dumped with Lockpick_RCM). The installer finds it in `%USERPROFILE%\.switch` or in an
  emulator's key folder; key values are never copied or shown.

Both 1.0.0 and 1.0.4 run. Other updates are not supported.

---

## Install (Windows)

1. Download **`Tomodachi-Life-PC-Setup.exe`** from the [newest release](https://github.com/tomo-fan-2008/TomodachiLife-recomp/releases)
   and run it. Windows may say it protected your PC (the setup is not signed): click **More info**, then **Run anyway**.
2. Choose where it goes (`C:\Games\TomodachiLife` by default; about 15 GB). The launcher opens.
3. It finds your game files and keys by itself (Downloads, Desktop, Documents and emulator folders). Choose anything it
   missed, then press **INSTALL**. A dump you already made (a folder with `exefs\` and `romfs\` inside) works too:
   **OR A DUMP FOLDER**; no keys are needed then.
4. Wait. The first install takes about 40 minutes on a recent PC (an hour or more on older ones): it translates the
   game's code and compiles it (about 25 minutes), then prepares every shader for your graphics card (about 13 minutes).
   You can stop it and continue later: finished steps are not repeated.
5. Press **PLAY**. Next time, start it with the **Tomodachi Life** shortcut on your desktop.

In the folder: **`Tomodachi Life.exe`** starts the game straight away; **`Tomodachi Life Launcher.exe`** opens the
launcher (play, settings, save data, install).

The same files as a zip: **`Tomodachi-Life-PC.zip`** (unpack it into a folder of its own and run
`Tomodachi Life Launcher.exe`). A zip named `tomodachi-runtime-...` is not the game: it is a part the installer downloads
by itself.

With [RecompLauncher](https://recomplauncher.com): give it `Tomodachi-Life-PC.zip` and pick your game copy, the optional
1.0.4 update and (for `.nsp`/`.xci`/`.nsz`/`.nca` copies) your `prod.keys` — or a dump folder, which needs no keys. It
builds the game on your PC exactly as the installer above does (about 40 minutes; finished steps are not repeated), and
plays it with `Tomodachi Life.exe` afterwards.

The installer downloads only what it needs, each file checked against a fixed SHA-256: Python 3.13, LLVM/clang 9, the
prebuilt runtime of this release (our own code only), libopus and FFmpeg.

The shaders are ready when the installer finishes, so the game starts in seconds. After a graphics driver update, or
when you change the widescreen or resolution-scale setting, the game prepares them once more at its start: the loading
screen then shows "preparing shaders (once)" with a count, the time spent and the time left. The first time you reach a
new place or event it can still stutter for a moment while its pictures are prepared; they are kept, so it is smooth
from then on.

---

## Other platforms

- **Linux / Steam Deck:** `scripts/linux/install.sh <your dump folder>`, then `./play.sh`. See [docs/LINUX.md](docs/LINUX.md).
- **Android handhelds:** build the APK on a PC from a finished Windows build. See [docs/ANDROID.md](docs/ANDROID.md).

---

## The launcher

- **PLAY** starts the game.
- **GAME** shows the game version (1.0.0 or 1.0.4) and lets you choose another game folder.
- **SETTINGS**: window or full screen, resolution (540p to 4K and above), widescreen (*Off*, 16:9 by default; *Fit the
  screen* for ultrawide monitors — 21:9, 32:9 and wider; in a window the picture also follows the window freely when
  it is stretched), frame rate (60 fps by default), vsync, volume, language, and Local Play
  online (saved in `build\config\graphics.ini`).
- **SAVE DATA**: back up and restore your save, or import a save dumped from your Switch.
- **CONTROLS**: the controller it sees and the keyboard keys (`build\config\controllers.ini`).

**In the game**, **PC Settings** opens with **F1**, the controller's **HOME** / Guide button, or by holding **-** and **+**
together for a second (Steam Deck): screen, window size, resolution, widescreen, frame rate, vsync, renderer, volume,
language, and Quit to desktop, on a page in the game's own style and with its own fonts. Also there:

- **Save now** saves at once and the game goes on. (The game's own Save, in the X menu, takes you back to the title.)
- **Fast-forward:** hold **Tab**, or both stick buttons of a controller; the speed (2x, 3x, 4x) is on that page.
- **Faster menus and loading** (off by default): loading screens and menus run at twice the speed.

Your save lives in `build\userdata` (or the install location you chose). **Playing 1.0.4 upgrades a 1.0.0 save; 1.0.0
cannot read it afterwards.** Back it up first (SAVE DATA) if you may go back.

---

## Controls

The game is played as on a docked Switch.

| Switch | Controller | Keyboard |
|---|---|---|
| A (confirm) | A; PlayStation: cross (the game then shows the PlayStation symbols) | Enter or Space |
| B (back) | B; PlayStation: circle | Esc, Backspace or B |
| X (menu) / Y (residents) | X / Y; PlayStation: square / triangle | X or M / Y or R |
| L / R, ZL / ZR | shoulders, triggers | Q / E, Z / C |
| + / - | Start / Back | = / - (or the number pad's + / -) |
| Left stick (the hand) | left stick | W A S D or the arrow keys |
| Right stick (camera) | right stick | J / I / L / K |
| D-pad | D-pad | number pad 4 / 8 / 6 / 2 |

**Xbox (and PlayStation, Switch Pro, GameCube) controllers work as they are** (issue #71): just plug the pad in.
By default (`layout = auto` in `build\config\controllers.ini`) buttons act by their printed letters — an Xbox pad's
bottom **A** is the confirm button and its right **B** is back, wherever they sit — while the game's prompts go on
naming them by their Nintendo letters, so read the letter, not the position. If you would rather have Nintendo
positions decide (the right-hand face button is A, as on a Switch pad), set `layout = positional` in
`controllers.ini` (`[general]`, or a `[type xbox]` section for Xbox pads only); with the older XInput backend
(`SSBU_PAD_BACKEND=xinput`) the equivalent is the environment variable `SSBU_PAD_LAYOUT=label` for letters, unset
for positions. Running the exe with `--pad-test` lists the controllers SDL sees.

Keys move the hand like a stick: a tap nudges it (half speed for the first 0.3 s, for small targets), a held key crosses
the screen, and diagonals are no faster than straight moves.

**Mouse** (off by default; PC Settings, **Mouse controls**): the hand follows the mouse. Left click = A, right click = B.
On the island, drag with the left button to move around, click a place to bring it to the middle, click the hand or that
name to go in, hold the button on a Mii to grab them, turn the view with the middle button, and zoom with the wheel. In
menus and dialogs, pointing at a button selects it and a click presses it; the wheel moves the selection. Anywhere, a
click on a button prompt shown on screen ("+ Buy", "L More info", the island's menu and residents icons, the B back
arrow) presses that button. On the Palette House canvas the pen is where the mouse is and draws while the left button is
held. On the on-screen keyboard, pointing selects a key, a left click types it and a right click deletes.

Keys and buttons can be changed in the game: PC Settings, **Controls** (pick the controller with left / right, choose a
button, press the new one; it holds for every controller of that kind), or in `build\config\controllers.ini`, where a
button can have up to three keys (`A = ENTER, SPACE`).

---

## Mods

Put each mod in its own folder in `build\mods` (made at the first start). Mods made for emulators or a modded Switch
(LayeredFS) work as they are: the game uses the first `romfs` folder inside each mod, for example
`build\mods\MyMod\romfs\...` or `build\mods\MyMod\atmosphere\contents\010051F0207B2000\romfs\...`. When two mods change the
same file, the one whose folder name comes first wins. To turn a mod off, move its folder out.

`exefs` code patches cannot work here (the game's code is translated ahead of time), but a mod can bring a plugin that
replaces any of the game's functions: see [docs/MODDING.md](docs/MODDING.md).

---

## Local Play (Mii exchange)

The game shares Miis through Local Play. Here Local Play runs over the network: in the launcher's SETTINGS, **LOCAL PLAY
ONLINE** = *Same network* for PCs at home, or *Host* / *Join* over the internet. It is off by default.

---

## Known issues

- **Vulkan performance on busy islands.** Busy-scene captures run roughly 19-38 fps depending on scene and
  capture day (per-window tables in the performance log); the worst busy window seen is 18.9 fps at
  4,376 draws/frame with draw preparation at 23.6 ms/frame (`build/logs/game_20261214_003115.log`). OpenGL
  does the same scenes at 39-58 fps.
  The full breakdown is in [docs/RENDERER_PERFORMANCE_LOG.md](docs/RENDERER_PERFORMANCE_LOG.md) (earlier
  analysis: [docs/RENDERER_PERFORMANCE_HANDOFF.md](docs/RENDERER_PERFORMANCE_HANDOFF.md)). Vulkan in busy
  scenes is the port's biggest open performance problem; OpenGL is currently the faster renderer on
  the test machine.
- **Flicker on Vulkan: three causes fixed (2027-01-02).** Draws could read overwritten stream-ring data; replaced textures
  were dropped while still drawn (objects black for a frame); and consecutive passes into one target were not synchronised
  (soft contact shadows beside buildings coming and going). Tested on one RTX 3070; details in the performance log.
- **Three-frame flicker.** On some PCs the soft shadows under Miis and glowing things flicker in a three-frame cycle
  (issues #29, #34). It does not reproduce on the test machine. An F12 sample from a PC where it happens would help most.
- **Face paint upscaler.** The game's upscaler compute programs are skipped on purpose; paints save and show correctly
  without it, and on a console they may look slightly smoother.
- **Face paints made before 1.0.2** did not save their canvas: the face looks right, but the editor opens with an empty
  or older canvas. Paints made from 1.0.2 on save it.
- **Very large islands (30+ residents)** run slowly on some PCs (issues #7, #18).
- **Local Play over the internet** worked on a simulated link but not yet between two real home routers; some routers
  need UPnP on.
- **Android** has only been tested in the emulator on a PC; a real handheld run is still wanted.
- **Not tested:** real AMD / Intel / Steam Deck hardware, and arm64 Android devices.
- **Antivirus false positives (issues #31, #40, #72).** The setup, the launcher and the game executable are not code-signed
  (there is no signing certificate), so Windows Defender and other antivirus programs sometimes flag them by heuristic, and
  may quarantine the game file (about 250 MB) after an install. The source is public in this repository and the release
  carries the same files unpacked (`Tomodachi-Life-PC.zip`). If yours is flagged: download only from the
  [releases page](https://github.com/tomo-fan-2008/TomodachiLife-recomp/releases) of this repository, and check the file
  you got against the SHA-256 written there (`Get-FileHash <file>` in PowerShell). If Defender quarantined a file from a
  finished install, restore it from **Windows Security > Protection history** (or allow an exclusion for the install
  folder), then re-run the installer: it notices the missing file and makes it again. Reporting the false positive to
  Microsoft from that same screen clears the identical file for other players too.

### Reporting a problem

The logs are in `build\logs` (**MORE > OPEN LOGS FOLDER** in the launcher), including `play_*.log` for each session. If
the launcher says **the game closed with an error**, the line under it says why. `0x00000004` is a crash: send that
session's log and `tomodachi_play_crash.txt` from the same folder. `0x00000001`: it could not start, or something ended
it from outside.

**Flicker:** press **F12** while it happens. The game saves the next 8 pictures in `build\work\flicker` and describes the
frames after them in the session log (the game pauses for that, 20 seconds at most); send both.

---

## Building by hand

`python scripts/setup.py --dump <folder with exefs\ and romfs\>` builds everything from a dump folder, with LLVM/clang 9
and either the prebuilt runtime (`--runtime <zip>`) or the MSVC Build Tools. `python scripts/setup.py --help` lists the
steps and options. `tools/extract/dump_folder.py <base> [<update>] <folder>` makes that folder from your packages.

The build steps are `deps`, `stage`, `convert`, `tables`, `lift`, `sdk`, `compile`, `link`, and `prepare`; they are
resumable (`--status`, `--redo <step>`, `--from <step>`). Logs go to `build\logs` (`build-linux\logs` on Linux).

- `scripts/dev_build.sh [dll]` stages and rebuilds without running.
- `scripts/ps_run.ps1` runs the game from PowerShell and keeps the real exit code. Use it instead of a plain
  `timeout` wrapper: a driver reset otherwise shows as exit 127 and a truncated log.
- `compile_game.bat` is a convenience wrapper for local Windows builds; edit the package paths at the top for your own
  dump. It calls `scripts/install.py` with `--no-gui --no-shortcuts`.

How the port works and what was done is in [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md).

### Validation and diagnostics

There is no automated gameplay test suite; validation is by the build steps, the differential lifter test, and session
logs.

- `tools/lifter/difftest.py` compares translated instructions against Unicorn. The last full run was 38,598 tests, all
  identical, including every newly translated SIMD form.
- `python recomp.py cover` reports the translator coverage of `main`. Every real instruction is translated; the remaining
  words are padding and trap words.
- `scripts/setup.py --status` shows which build steps are done.
- Session logs record frame times, draws, uploads, descriptor-set use, shader preparation, and the renderer in use.
- Useful switches: `TOMO_SAMPLE=1` (function sampler), `TOMO_GPUTIME=<ms>` (GPU timing), `SSBU_SEQ="..."` (scripted
  input), `TOMO_EVLOG=1` (event waits), `TOMO_TASKLOG=1` (scene tasks), `SSBU_VK_GPUTIME=1`, `SSBU_VK_DRAWPROF=1`,
  `SSBU_GLDEBUG=1`, `SSBU_PEEK=<addr>` (crash report), and `SSBU_HITCH=300` (slow-frame attribution).
- The `Profile OpenGL.bat` and `Profile Vulkan.bat` launchers set the useful diagnostic environment variables. Append
  `profile` or `flash` to opt into the heavier profiling or the white-flash detector.

When comparing performance, use the same executable, working directory (`build/work`), scene, resolution, and
shader-cache state. The renderer handoff explains why many numbers are scene-specific.

---

## Repository layout

| Path | What it is |
|---|---|
| `runtime/` | Host runtime: NVN → Vulkan/OpenGL translation, SDL window/input, nn::* services, audio, save data, mods |
| `launcher/` | The Windows launcher and Mii import |
| `scripts/` | Build, install, extract, release, Linux and Android tooling |
| `tools/` | Lifter, ELF/NRO tools, debug scripts, extractors |
| `docs/` | Development log, renderer handoff, Linux, Android, and modding guides |
| `fighter_sdk/` | Small SDK shim used by the host |
| `third_party/` | Vendored third-party headers |
| `build/` | Generated build, logs, cache, saves (ignored by git) |

---

## Credits and licence

Built on the runtime and tools of [ssbu-recomp](https://github.com/Denkishi/ssbu-recomp). GPL-3.0 (see `LICENSE`).

Third-party code: SDL 3 (zlib), Dear ImGui (MIT), stb (MIT / public domain), libopus (BSD), FFmpeg (LGPL, downloaded by
the installer), and the open-source fonts in `runtime/fonts_open` (see the README there). The launcher's Mii import
(`launcher/mii_ltd.h`) is a port of the `.ltd` import of [ShareMii](https://github.com/Star-F0rce/ShareMii) by Star-F0rce
(GPL-3.0).

*Tomodachi Life* is a trademark of Nintendo. This project contains no Nintendo code or assets.
