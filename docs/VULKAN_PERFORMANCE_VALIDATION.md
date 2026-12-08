# Vulkan performance validation runbook

Status: procedure for the work in `docs/VULKAN_PERFORMANCE_PLAN.md`  
Last updated: 2026-12-08

There is no automated gameplay performance or visual regression suite in this repository. Validate renderer changes with a build, a repeatable save/route, logs, and frame captures.

## 1. Record what you tested

Before the first run:

```powershell
git rev-parse --short HEAD
git status --short
Get-Item build\work\tomodachi_play.exe | Select-Object FullName,Length,LastWriteTime
```

Put the commit, executable timestamp/size, renderer, resolution, vsync state, docked state, resolution scale, save, and route in the report.

The current tree is newer than the 2026-11-29 captures in `build/logs`. Always re-capture a baseline from the executable you are about to change.

## 2. Build

Use the repository's normal build flow. On this machine the host build needs the Visual Studio developer environment for the Windows SDK headers (`stdio.h` and friends). `build.py host` alone fails without `INCLUDE`/`LIB`.

The verified recipe after editing `runtime/*.c` is:

```powershell
# 1. Stage the runtime sources into build/work (only what changed is copied)
.\deps\python\python.exe .\scripts\stage.py

# 2. Build the host exe inside a VS developer prompt, with the dependency paths set
cmd /c "call \"E:\Visual Studio\IDE\Common7\Tools\VsDevCmd.bat\" -arch=amd64 -host_arch=amd64 && cd /d <repo>\build\work && set RECOMP_CLANG=<repo>\deps\llvm\bin\clang.exe && set SDL3_ROOT=<repo>\deps\SDL3 && set VULKAN_HEADERS=<repo>\deps\Vulkan-Headers && set IMGUI_ROOT=<repo>\deps\imgui && set FFMPEG_ROOT=<repo>\deps\ffmpeg && <repo>\deps\python\python.exe build.py host"
```

`build\work\build.py host` recompiles only the staged translation units and relinks `tomodachi_native.exe`. A successful run ends with `linked ...tomodachi_native.exe: 3.2 MB in ...`.

Do not run `scripts/dev_build.sh` unmodified unless `SSBU_DEPS` is set to `<repo>/deps`; it defaults to `../ssbu-recomp/deps`, which does not exist here.

`scripts/run.py --direct` copies `tomodachi_native.exe` to `tomodachi_play.exe` before launching, so the launcher-prepared shader cache for `tomodachi_play.exe` is still used.

Do not benchmark a build that failed or a stale `tomodachi_play.exe`. The launcher and `Profile *.bat` scripts run `build/work/tomodachi_play.exe`, so make sure the build actually replaced it.

### 2.1 Headless test runs

`scripts/run.py --direct --seconds N` passes N to the game, which stops itself cleanly and writes a normal log. This is the reproducible way to run without the launcher:

```powershell
.\deps\python\python.exe .\scripts\run.py --direct --seconds 260 --env SSBU_RENDERER=vk --env SSBU_VK_DEFER_MUT=1
.\deps\python\python.exe .\scripts\run.py --direct --seconds 260 --env SSBU_RENDERER=vk --env SSBU_VK_DEFER_MUT=0
```

The game reaches the island without input; the opening cinematic takes about 70 s, so allow at least 240 s for a window that contains gameplay. Every session also writes `build/logs/play_<stamp>.rec`, a pad recording that `SSBU_PLAY=<file>` replays for a repeatable route (anchor-relative, so it tolerates different loading times).

A renderer change should be built and checked once before any performance comparison. If the build fails, stop and fix that first.

## 3. Fix the test scene

Use the same save and the same input route for every run:

- Same island save.
- Same camera position and zoom.
- Same time of day and weather if they affect the scene.
- Same docked state.
- Same resolution: 1280x720 windowed for comparability with the existing captures.
- Same resolution scale: 1.00.
- Vsync off.
- Same renderer selection.

If a busy island save is available, use it. Otherwise define a route and record it:

1. Load the save.
2. Walk to a fixed busy area.
3. Trigger a fixed number of in-game actions.
4. Stay in the same area for the measurement window.
5. Write down the route and the approximate frame numbers.

The existing captures used a 70-Mii island and a battle/fighter scene. Use that if available.

## 4. Run the uninstrumented baseline

These runs are for frame time and visual comparison. Do not use profiler runs for the final FPS number.

### Vulkan

```powershell
.\Profile Vulkan.bat
```

### OpenGL

```powershell
.\Profile OpenGL.bat
```

Keep the session log. The scripts run from `build/work` and write under `build/logs`.

When the run ends, copy the log somewhere stable and note:

- first menu/loading interval;
- the interval where the scene becomes busy;
- the busiest 300-frame interval;
- any F12 or manual capture frames (exclude them from performance).

## 5. Run the Vulkan diagnostic capture

```powershell
.\Profile Vulkan.bat profile
```

That enables:

- `SSBU_VK_GPUTIME=1`
- `SSBU_VK_PASSTIME=1`
- `SSBU_VK_DRAWPROF=1`

`SSBU_VK_DRAWPROF=1` prints every 20,000 prepared draws, so a busy Vulkan scene reaches it quickly. If a route is too short, add a temporary lower print interval behind an environment variable rather than changing the default.

Keep this run separate from the uninstrumented baseline. The instrumentation adds overhead.

## 6. Extract the numbers

From the session log, collect these lines.

Before comparing two runs, check that their windows contain the same scene. `nvn_vk: frames A..B: ... draws per frame` must match within a few percent. The same frame range in two runs can hold different island events; a window with 4,800 draws is not comparable to one with 3,800 draws.

### Frame time

```text
nvn_perf: frames A..B frame time ms: avg ... median ... p99 ... max ... | fps ...
```

Record average, median, p99, max, and FPS for the busy window.

### Vulkan replay and preparation

```text
nvn_vk_perf: frames A..B ms/frame: batch replay ... (of it: dispatch ..., draw preparation ..., pipelines ..., shader modules ...), wait for the GPU ..., copy-back ..., present ... | per frame: ... dispatches, ... descriptor sets allocated, ... reused, ... submissions
```

Record:

- batch replay;
- draw preparation;
- dispatches;
- descriptor sets allocated and reused;
- submissions;
- wait for the GPU;
- present.

### Barrier cost by caller

```text
nvn_perf: barriers by caller: tpool_register ... tex_finalize ... spool_register ... feedback barriers ...
```

The Phase 1 target is that `tex_finalize`, `tpool_register`, and `spool_register` disappear or become negligible in the busy window.

### Draw preparation breakdown

```text
nvn_vk_drawprof: us per draw over N draws: stages ..., textures ..., buffers ..., pass+pipeline ..., vertex input ..., descriptors ..., push constants ...; all ...
nvn_vk_drawprof:   stream ring per draw: ... ranges (... found in this batch's cache, ... fast repeats, ... kept from an earlier batch), ... bytes copied; look-ups ... us, copies ... us (with any ring-wrap wait)
```

Record the per-draw microseconds for each bucket and the stream-ring line.

### Texture work at use

```text
nvn_vk_tex: textures made ahead of their first use: ...; made or read at their use: ... times, ... ms (of them in fight frames: ..., ... ms)
```

Record total and fighter-frame counts/time.

### Descriptor cache

```text
nvn_vk: texture descriptor sets: ... reused after a full comparison of their lists, ... hash hits with a different list ...
```

Record reused, collisions, and any per-frame allocated/reused counts from `nvn_vk_perf`.

### Timeline and pipeline state

```text
nvn_vk_timeline: frames ...
nvn_vk_first: ...
```

Record last-submission completion, fence waits, first-draw pipeline creation, and whether any steady-state pipeline holds were reported.

### Errors and missing features

Search the log for:

```text
nvn_vk_missing
device lost
VK_ERROR
validation
WHITE FLASH
crash
```

Any new occurrence is a regression until explained.

## 7. A/B matrix

Run at least:

| Run | Renderer | Flags | Purpose |
|---|---|---|---|
| V1 | Vulkan | none | Current uninstrumented baseline |
| V2 | Vulkan | `SSBU_VK_DRAWPROF=1` (plus GPU/pass timing) | Draw-preparation breakdown |
| V3 | Vulkan | `SSBU_VK_DEFER_MUT=1` | New deferred-mutation path |
| V4 | Vulkan | `SSBU_VK_DEFER_MUT=0` | Old barrier path, control |
| O1 | OpenGL | none | Protected baseline |
| O2 | OpenGL | `TOMO_PREPPROF=1` if needed | Draw-preparation comparison |

`Profile Vulkan.bat profile` covers V2. For V3/V4, set the flag before launching:

```powershell
$env:SSBU_RENDERER = "vk"
$env:SSBU_VK_DEFER_MUT = "1"   # or "0"
.\Profile Vulkan.bat
```

Do not compare a profiler run's FPS with an uninstrumented run's FPS.

Run each configuration at least twice. The island is dynamic; a single run is not enough to call a difference real.

### Restore an identical save for every A/B run

The game auto-saves on exit, so a run changes the state the next run loads. A raw "run 1 vs run 2" comparison is not valid: in one measured pair the first run drew 8.1 M draws and the second 11.6 M because the island state had advanced.

Snapshot the save folder once, then give each run its own pristine copy:

```powershell
$root = "$env:TEMP\opencode"
Remove-Item -Recurse -Force "$root\ud_old","$root\ud_new" -ErrorAction SilentlyContinue
Copy-Item -Recurse build\userdata "$root\ud_old"
Copy-Item -Recurse build\userdata "$root\ud_new"

.\deps\python\python.exe .\scripts\run.py --direct --seconds 300 --userdata "$root\ud_old" --env SSBU_RENDERER=vk --env SSBU_VK_DEFER_MUT=0
.\deps\python\python.exe .\scripts\run.py --direct --seconds 300 --userdata "$root\ud_new" --env SSBU_RENDERER=vk --env SSBU_VK_DEFER_MUT=1
```

Run the old configuration first so the second run's warmer file cache works against the change, not for it. Do not run anything else on the machine during a timed run.

## 8. Correctness and regression checks

Performance is not the only acceptance criterion. For every change:

### General

- The game reaches the same menu and loads the same save.
- No new `nvn_vk_missing` calls.
- No device loss or validation error.
- Clean exit and shutdown.
- No new crash log in `build/logs`.

### Texture streaming and the house

This is the case that motivated the deferred-free logic in commit `ea4d03e`.

- Walk to a house whose walls, deck, and door use streamed textures.
- Open and close the house.
- Watch for black, dark-red, white, or stale textures.
- Repeat during or immediately after texture streaming.

The old OpenGL bug produced flashing black/dark-red walls, deck, and door. The Vulkan change must not reintroduce it.

### Render targets made every frame

The game creates many render targets and texture views per frame over reused memory. Check:

- the island renders normally;
- no missing or stale target;
- no flicker on model shadows, water, or UI;
- no image-pool exhaustion or long-session degradation.

### Compute and readbacks

Check the island's shadows and any compute-written buffers:

- shadows stay stable across frames;
- no one-frame jumps;
- no stale readback data;
- no readback landing after the game reused the memory.

### Feedback and copies

Check any pass that samples a bound render target:

- portraits/face paint;
- mirrors or feedback effects;
- colour/depth copies;
- UI composition.

### Visual comparison

Use the same save, camera, and frame numbers:

- F12 captures for Vulkan if needed, but exclude capture windows from performance numbers;
- in-game screenshots or the existing screenshot mechanism if available;
- compare the same scene at the same point in the route.

F12 pauses the game for several seconds and logs upcoming draws. Do not use F12 intervals as performance samples.

### Long session

Run at least 10 minutes on Vulkan:

- watch frame time over time;
- watch live images/views, descriptor pools, device memory, private bytes, and working set;
- verify the deferred dead list does not grow without bound;
- verify textures are still eventually released.

## 9. Results template

Copy this into the change description or a new log note:

```text
Commit:
Executable:
Renderer:
Resolution / scale / vsync / docked:
Save / route:
Window (frames):

Frame time:        avg ___ ms, median ___ ms, p99 ___ ms, ___ fps
Batch replay:      ___ ms
Draw preparation:  ___ ms
GPU wait:          ___ ms
Submissions:       ___ / frame
Dispatches:        ___ / frame
Descriptor sets:   ___ allocated, ___ reused / frame

Barriers:          tex_finalize ___ ms, tpool_register ___ ms, spool_register ___ ms
Drawprof:          stages ___ us, textures ___ us, buffers ___ us,
                   pass+pipeline ___ us, vertex input ___ us,
                   descriptors ___ us, push constants ___ us

Texture at use:    ___ times, ___ ms (fight: ___ times, ___ ms)
Descriptor cache:  ___ reused, ___ hash collisions

Visual checks:     house ___ , shadows ___ , feedback ___ , UI ___
Errors:            ___
```

## 10. Acceptance criteria

### Phase 1 — deferred Vulkan mutations

- Build succeeds.
- `tex_finalize` and register barrier times are effectively gone in the busy window.
- Frame time improves repeatably in the same window.
- `SSBU_VK_DEFER_MUT=0` still shows the old barrier behavior.
- No visual regression in the house/texture-streaming case.
- No new crashes, device loss, missing calls, or stale textures.
- OpenGL baseline is unchanged.
- Long-session memory is stable.

### Phase 2 — draw preparation

- The chosen bucket is the largest measured bucket before the change.
- Per-draw preparation time falls in that bucket.
- Frame time improves, or the change is justified as necessary preparation for a later win.
- Draw count, pass count, and visual output are unchanged apart from the intended performance effect.
- No unsafe draw merging, reordering, or changed blend/feedback behavior.

### Overall

- Do not report success from a single metric.
- Report the renderer, scene, frame window, and flags.
- State explicitly what was not tested.
- Keep OpenGL as the protected baseline.
