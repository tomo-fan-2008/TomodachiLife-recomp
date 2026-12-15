# #45: Steam Deck: Vulkan crashes with descriptor pool fatal error, OpenGL flickers

- **State:** open
- **Author:** @Dener-def
- **Created:** 2026-11-06 · **Last update:** 2026-11-08 · **Closed:** -
- **Labels:** none
- **URL:** https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/45
- **Comments:** 7

## Original report

Hello! I'm testing Tomodachi Life Recompiled on a Steam Deck and experiencing serious graphics issues.

**Hardware and environment**
- Device: Steam Deck (AMD Custom GPU 0405, RADV VANGOGH)
- OS: SteamOS
- GPU driver: Mesa RADV
- Build: Native Linux build
- Game base version: 1.0.0
- Installation: Distrobox/Podman container, running from microSD card
- Game is added to Steam as a non-Steam game and launched through Game Mode.

**Vulkan**
The game launches and renders initially, but crashes shortly after starting gameplay. The log ends with:

`nvn_vk: FATAL: more than 16 descriptor pools in one command buffer`

The log also reports:
`nvn_vk: first battle frame is frame 284, 10.5 s after the first present`

**OpenGL**
Changing `renderer = always_vulkan` to `renderer = opengl` in `graphics.ini` allows the game to run, but the image flickers constantly and performance is poor, making it difficult to play.

**Additional information**
- The game successfully imports and loads my save from Ryujinx.
- The issue does not appear to be related to the save file.
- Vulkan is significantly preferable performance-wise, but currently crashes.
- OpenGL starts successfully, but has severe flickering.

Is this a known issue with the NVN-to-Vulkan renderer on AMD Van Gogh / Steam Deck? Are there any recommended graphics settings or workarounds?


Thank you for your work on this project!Hello! I'm testing Tomodachi Life Recompiled on a Steam Deck and experiencing serious graphics issues.

**Hardware and environment**
- Device: Steam Deck (AMD Custom GPU 0405, RADV VANGOGH)
- OS: SteamOS
- GPU driver: Mesa RADV
- Build: Native Linux build
- Game base version: 1.0.0
- Installation: Distrobox/Podman container, running from microSD card
- Game is added to Steam as a non-Steam game and launched through Game Mode.

**Vulkan**
The game launches and renders initially, but crashes shortly after starting gameplay. The log ends with:

`nvn_vk: FATAL: more than 16 descriptor pools in one command buffer`

The log also reports:
`nvn_vk: first battle frame is frame 284, 10.5 s after the first present`

**OpenGL**
Changing `renderer = always_vulkan` to `renderer = opengl` in `graphics.ini` allows the game to run, but the image flickers constantly and performance is poor, making it difficult to play.

**Additional information**
- The game successfully imports and loads my save from Ryujinx.
- The issue does not appear to be related to the save file.
- Vulkan is significantly preferable performance-wise, but currently crashes.
- OpenGL starts successfully, but has severe flickering.

Is this a known issue with the NVN-to-Vulkan renderer on AMD Van Gogh / Steam Deck? Are there any recommended graphics settings or workarounds?

[tomodachi-vulkan-crash.log](https://github.com/user-attachments/files/34468007/tomodachi-vulkan-crash.log)

Thank you for your work on this project!

## Comments

### @Dener-def — 2026-11-06

I would like to provide some additional information about the issue.

After updating to v1.0.3, the game launches more reliably and I have not experienced crashes so far. However, the performance is still very poor, and graphical issues remain.

**Additional observations:**
- The game runs at approximately 11-14 FPS in the tested gameplay.
- The 1% low FPS drops to around 2.9 FPS.
- Texture flickering and graphical artifacts are still present.
- The issue persists on Steam Deck using Vulkan.

**System and graphics information:**
- Device: Steam Deck
- GPU: AMD Custom GPU 0405 (RADV VANGOGH)
- Graphics API: Vulkan
- Driver: RADV
- Game version: v1.0.0
- Resolution: 1280×720
- Internal resolution scale: 0.667

**Additional gameplay issue:**
I was also unable to click on buildings in the game. Clicking on buildings did not seem to register, preventing me from interacting with them as intended. This issue persisted alongside the low FPS and texture flickering.

I am not sure whether this is related to the performance or graphics issues, but I wanted to mention it as well.
I have attached a gameplay video showing the graphical issues and the log from the same session.

The update appears to have improved stability, but performance and graphical rendering still need further investigation.

Thank you for your work on the project!

[TomodachiLife-v1.0.3-last_run.log](https://github.com/user-attachments/files/34477268/TomodachiLife-v1.0.3-last_run.log)

https://drive.google.com/file/d/1lOoqOX9P-sVn_8oVR__v5wz1G3fztxW2/view?usp=sharing

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/45#issuecomment-6683880717>

### @josiahg2502-glitch — 2026-11-06

Thanks, this is the first test of that fix on a real Deck, and it's good to hear the crashes have stopped. That crash was a port bug: on Mesa's drivers
each set of textures takes about 61 KB of a descriptor pool, and a busy frame filled the 16 pools the port allowed. NVIDIA's driver doesn't enforce those
sizes, so it never showed on my PC.

Your new log helps with the rest:

- **Frame rate:** the limit is the CPU, not the GPU. The render thread takes about 60-70 ms a frame, and 41-46 ms of that goes on preparing draws, while
  60 fps leaves 16 ms for everything. That's the port's own code, so it's what I'll look at, but I don't have a Deck here and can't promise a number yet.
- **OpenGL:** `renderer = opengl` has no effect on Linux. The port always uses Vulkan there, and your log shows Vulkan running with that setting, so both
  of your tests were on Vulkan.

Two things would help:

1. **Buildings:** how do you click them: the stick and A, the touchscreen, or the trackpad as a mouse? And does holding the press a little longer make it register?
2. **Flickering textures:** press F12 while it happens and attach the `build-linux/work/flicker` folder with that session's `last_run.log`. The game pauses for
   up to 20 seconds while it saves them. It records every draw, which tells me more than a video can.

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/45#issuecomment-6684486344>

### @Dener-def — 2026-11-06

<p style="margin: 0.0px 0.0px 16.1px 0.0px; font: 24.0px Times; -webkit-text-stroke: #000000"><span style="font-kerning: none"><b>Steam Deck / Linux issue report</b></span></p>
<p style="margin: 0.0px 0.0px 14.9px 0.0px; font: 18.0px Times; -webkit-text-stroke: #000000"><span style="font-kerning: none"><b>Environment and versions</b></span></p>
<ul style="list-style-type: disc">
<li style="margin: 0.0px 0.0px 12.0px 0.0px; font: 12.0px Times; -webkit-text-stroke: #000000"><span style="font-kerning: none">Device: Steam Deck running SteamOS.</span></li>
<li style="margin: 0.0px 0.0px 12.0px 0.0px; font: 12.0px Times; -webkit-text-stroke: #000000"><span style="font-kerning: none">Application: <b>Tomodachi Life Recompiled, native Linux build, v1.0.3</b>.</span></li>
<li style="margin: 0.0px 0.0px 12.0px 0.0px; font: 12.0px Times; -webkit-text-stroke: #000000"><span style="font-kerning: none">Game: <b>Tomodachi Life: Living the Dream, game update v1.0.4</b> (update NSP v262144).</span></li>
<li style="margin: 0.0px 0.0px 12.0px 0.0px; font: 12.0px Times; -webkit-text-stroke: #000000"><span style="font-kerning: none">I updated the Recompiled application to v1.0.3 and the game to update v1.0.4 before testing.<span class="Apple-converted-space">&nbsp;</span></span></li>
<li style="margin: 0.0px 0.0px 12.0px 0.0px; font: 12.0px Times; -webkit-text-stroke: #000000"><span style="font-kerning: none">Launch method: Steam, through Distrobox/Podman.</span></li>
<li style="margin: 0.0px 0.0px 12.0px 0.0px; font: 12.0px Times; -webkit-text-stroke: #000000"><span style="font-kerning: none">Renderer in the diagnostic run: Vulkan.</span></li>
</ul>
<p style="margin: 0.0px 0.0px 14.9px 0.0px; font: 18.0px Times; -webkit-text-stroke: #000000"><span style="font-kerning: none"><b>1. Buildings and Mii characters cannot be selected</b></span></p>
<p style="margin: 0.0px 0.0px 12.0px 0.0px; font: 12.0px Times; -webkit-text-stroke: #000000"><span style="font-kerning: none">I cannot interact with buildings or Mii characters on the island.</span></p>
<p style="margin: 0.0px 0.0px 12.0px 0.0px; font: 12.0px Times; -webkit-text-stroke: #000000"><span style="font-kerning: none">I tested all of the following:</span></p>
<ul style="list-style-type: disc">
<li style="margin: 0.0px 0.0px 12.0px 0.0px; font: 12.0px Times; -webkit-text-stroke: #000000"><span style="font-kerning: none">Pressing <b>A</b> on the gamepad.</span></li>
<li style="margin: 0.0px 0.0px 12.0px 0.0px; font: 12.0px Times; -webkit-text-stroke: #000000"><span style="font-kerning: none">Clicking with the mouse.</span></li>
<li style="margin: 0.0px 0.0px 12.0px 0.0px; font: 12.0px Times; -webkit-text-stroke: #000000"><span style="font-kerning: none">Holding the mouse and A button down.</span></li>
</ul>
<p style="margin: 0.0px 0.0px 12.0px 0.0px; font: 12.0px Times; -webkit-text-stroke: #000000"><span style="font-kerning: none">None of these methods works. Buildings do not open or become selected, and Mii characters on the island do not respond to clicks or a held mouse button.</span></p>
<p style="margin: 0.0px 0.0px 12.0px 0.0px; font: 12.0px Times; -webkit-text-stroke: #000000"><span style="font-kerning: none">The interaction problem affects both buildings and Mii characters.</span></p>
<p style="margin: 0.0px 0.0px 12.0px 0.0px; font: 12.0px Times; -webkit-text-stroke: #000000"><span style="font-kerning: none">Configuration note: the inspected </span><span style="font: 13.0px Courier; font-kerning: none">graphics.ini</span><span style="font-kerning: none"> contains </span><span style="font: 13.0px Courier; font-kerning: none">mouse=off</span><span style="font-kerning: none">. The source comments indicate that </span><span style="font: 13.0px Courier; font-kerning: none">mouse=on</span><span style="font-kerning: none">enables the mouse to move the in-game hand (left click = A, right click = B). This may explain the mouse-specific part of the issue, but it does not explain why pressing A on the gamepad also fails to select buildings or Miis.</span></p>
<p style="margin: 0.0px 0.0px 14.9px 0.0px; font: 18.0px Times; -webkit-text-stroke: #000000"><span style="font-kerning: none"><b>2. F12 flicker-capture shortcut does not work</b></span></p>
<p style="margin: 0.0px 0.0px 12.0px 0.0px; font: 12.0px Times; -webkit-text-stroke: #000000"><span style="font-kerning: none">F12 does not trigger a capture, either through the assigned/bound control or when pressed on a physical keyboard.</span></p>
<p style="margin: 0.0px 0.0px 12.0px 0.0px; font: 12.0px Times; -webkit-text-stroke: #000000"><span style="font-kerning: none"><b>F1 does work</b> on the physical keyboard and opens the menu, so keyboard input is not entirely unavailable.</span></p>
<p style="margin: 0.0px 0.0px 12.0px 0.0px; font: 12.0px Times; -webkit-text-stroke: #000000"><span style="font-kerning: none">The capture can be triggered using the environment variable:</span></p>
<p style="margin: 0.0px 0.0px 12.0px 0.0px; font: 13.0px Courier; -webkit-text-stroke: #000000"><span style="font-kerning: none">TOMO_FLICKER_SAMPLE_AT=900</span></p>
<p style="margin: 0.0px 0.0px 12.0px 0.0px; font: 12.0px Times; -webkit-text-stroke: #000000"><span style="font-kerning: none">This successfully saved </span><span style="font: 13.0px Courier; font-kerning: none">f900.bmp</span><span style="font-kerning: none"> through </span><span style="font: 13.0px Courier; font-kerning: none">f907.bmp</span><span style="font-kerning: none">, followed by draw logs for frames 908 and 909.</span></p>
<p style="margin: 0.0px 0.0px 12.0px 0.0px; font: 12.0px Times; -webkit-text-stroke: #000000"><span style="font-kerning: none">This indicates that the capture routine can run when triggered programmatically, while the F12 shortcut/input path may not be reaching it.</span></p>
<p style="margin: 0.0px 0.0px 12.0px 0.0px; font: 12.0px Times; -webkit-text-stroke: #000000"><span style="font-kerning: none">Possible source-code lead, not a confirmed cause:</span></p>
<ul style="list-style-type: disc">
<li style="margin: 0.0px 0.0px 12.0px 0.0px; font: 12.0px Times; -webkit-text-stroke: #000000"><span style="font: 13.0px Courier; font-kerning: none">runtime/display.c</span><span style="font-kerning: none"> contains a handler checking </span><span style="font: 13.0px Courier; font-kerning: none">WM_KEYDOWN</span><span style="font-kerning: none"> / </span><span style="font: 13.0px Courier; font-kerning: none">VK_F12</span><span style="font-kerning: none">, which is a Windows-style message path.</span></li>
<li style="margin: 0.0px 0.0px 12.0px 0.0px; font: 12.0px Times; -webkit-text-stroke: #000000"><span style="font: 13.0px Courier; font-kerning: none">runtime/menu.cpp</span><span style="font-kerning: none"> maps SDL F1-F12 scancodes to virtual-key values for the menu input path.</span></li>
<li style="margin: 0.0px 0.0px 12.0px 0.0px; font: 12.0px Times; -webkit-text-stroke: #000000"><span style="font-kerning: none">The Vulkan-side capture implementation is in </span><span style="font: 13.0px Courier; font-kerning: none">runtime/nvn_vk_draw.c</span><span style="font-kerning: none">.</span></li>
</ul>
<p style="margin: 0.0px 0.0px 12.0px 0.0px; font: 12.0px Times; -webkit-text-stroke: #000000"><span style="font-kerning: none">Could you check whether the Linux/SDL event path actually invokes the same flicker-sample function when F12 is pressed?</span></p>
<p style="margin: 0.0px 0.0px 14.9px 0.0px; font: 18.0px Times; -webkit-text-stroke: #000000"><span style="font-kerning: none"><b>3. Intermittent texture flickering</b></span></p>
<p style="margin: 0.0px 0.0px 12.0px 0.0px; font: 12.0px Times; -webkit-text-stroke: #000000"><span style="font-kerning: none">Texture flickering occurs intermittently and is most noticeable during startup and while the island is loading.</span></p>
<p style="margin: 0.0px 0.0px 12.0px 0.0px; font: 12.0px Times; -webkit-text-stroke: #000000"><span style="font-kerning: none">I made two captures:</span></p>
<ul style="list-style-type: disc">
<li style="margin: 0.0px 0.0px 12.0px 0.0px; font: 12.0px Times; -webkit-text-stroke: #000000"><span style="font-kerning: none">Startup capture: frames 100-107.</span></li>
<li style="margin: 0.0px 0.0px 12.0px 0.0px; font: 12.0px Times; -webkit-text-stroke: #000000"><span style="font-kerning: none">Island-loading capture: frames 900-907, with draw logs for frames 908 and 909.</span></li>
</ul>
<p style="margin: 0.0px 0.0px 12.0px 0.0px; font: 12.0px Times; -webkit-text-stroke: #000000"><span style="font-kerning: none">The flickering was not visibly reproduced in either set of eight captured frames. The issue is intermittent, so these captures may show stable moments rather than the fault itself.</span></p>
<p style="margin: 0.0px 0.0px 14.9px 0.0px; font: 18.0px Times; -webkit-text-stroke: #000000"><span style="font-kerning: none"><b>4. Performance observations from the frame-900 diagnostic run</b></span></p>

Frame range | Average frame time | Average FPS | Vulkan batch replay | Draw preparation | GPU wait
-- | -- | -- | -- | -- | --
600-900 | 66.43 ms | 15.1 | 46.23 ms/frame | 27.31 ms/frame | 1.98 ms/frame
900-1200 | 83.90 ms | 11.9 | 66.00 ms/frame | 44.62 ms/frame | 3.34 ms/frame


<p style="margin: 0.0px 0.0px 12.0px 0.0px; font: 12.0px Times; -webkit-text-stroke: #000000"><span style="font-kerning: none">Additional readings from the log:</span></p>
<ul style="list-style-type: disc">
<li style="margin: 0.0px 0.0px 12.0px 0.0px; font: 12.0px Times; -webkit-text-stroke: #000000"><span style="font-kerning: none">Frames 900-1200: approximately 4,625 draws per frame.</span></li>
<li style="margin: 0.0px 0.0px 12.0px 0.0px; font: 12.0px Times; -webkit-text-stroke: #000000"><span style="font-kerning: none">At frame 1200: 4,659 draws; 8,602 texture uploads in total; approximately 2,432 MB of device memory reported.</span></li>
<li style="margin: 0.0px 0.0px 12.0px 0.0px; font: 12.0px Times; -webkit-text-stroke: #000000"><span style="font-kerning: none">CPU time at frame 1200: render thread 63.9 ms/frame; worker threads were substantially lower.</span></li>
</ul>
<p style="margin: 0.0px 0.0px 12.0px 0.0px; font: 12.0px Times; -webkit-text-stroke: #000000"><span style="font-kerning: none">These counters suggest that CPU/render-thread draw preparation is a significant bottleneck. This is an interpretation of the recorded timings, not a confirmed root cause.</span></p>
<p style="margin: 0.0px 0.0px 14.9px 0.0px; font: 18.0px Times; -webkit-text-stroke: #000000"><span style="font-kerning: none"><b>Attachments</b></span></p>
<p style="margin: 0.0px 0.0px 12.0px 0.0px; font: 12.0px Times; -webkit-text-stroke: #000000"><span style="font-kerning: none">The diagnostic archive contains:</span></p>
<ul style="list-style-type: disc">
<li style="margin: 0.0px 0.0px 12.0px 0.0px; font: 12.0px Times; -webkit-text-stroke: #000000"><span style="font: 13.0px Courier; font-kerning: none">frame900-performance-excerpt.log</span><span style="font-kerning: none">: selected lines from the frame-900 run, including timing data, Vulkan performance counters, draw records for frames 908 and 909, and frame-1200 counters. This is an excerpt, not the complete </span><span style="font: 13.0px Courier; font-kerning: none">last_run.log</span><span style="font-kerning: none">.</span></li>
<li style="margin: 0.0px 0.0px 12.0px 0.0px; font: 12.0px Times; -webkit-text-stroke: #000000"><span style="font: 13.0px Courier; font-kerning: none">f12-source-code-clues.txt</span><span style="font-kerning: none">: source-search excerpts relevant to the F12 shortcut.</span></li>
<li style="margin: 0.0px 0.0px 12.0px 0.0px; font: 12.0px Times; -webkit-text-stroke: #000000"><span style="font: 13.0px Courier; font-kerning: none">tomodachi-flicker-island.tar.gz</span><span style="font-kerning: none">: eight BMP captures from frames 900-907.</span></li>
<li style="margin: 0.0px 0.0px 12.0px 0.0px; font: 12.0px Times; -webkit-text-stroke: #000000"><span style="font: 13.0px Courier; font-kerning: none">tomodachi-flicker-startup.tar.gz</span><span style="font-kerning: none">: eight BMP captures from frames 100-107.</span></li>
</ul>
<p style="margin: 0.0px 0.0px 12.0px 0.0px; font: 12.0px Times; -webkit-text-stroke: #000000"><span style="font-kerning: none">Thank you for looking into these issues!</span></p>
<br class="Apple-interchange-newline">

[f12-source-code-clues.txt](https://github.com/user-attachments/files/34497277/f12-source-code-clues.txt)
[frame900-performance-excerpt.log](https://github.com/user-attachments/files/34497278/frame900-performance-excerpt.log)
[tomodachi-flicker-startup.tar.gz](https://github.com/user-attachments/files/34497280/tomodachi-flicker-startup.tar.gz)
[TomodachiLife-Linux-issue-report.md](https://github.com/user-attachments/files/34497279/TomodachiLife-Linux-issue-report.md)
or https://drive.google.com/drive/folders/1shdxr6m5CqlPVi2GKU1DZnA_NDLVB0aR?usp=sharing

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/45#issuecomment-6694020495>

### @josiahg2502-glitch — 2026-11-07

Thanks, this is a very useful report, and your F12 lead was right. F12, F11 and Tab only existed in the Windows code, so on Linux those keys did nothing. `TOMO_FLICKER_SAMPLE_AT` was a good way round it.

There is now a test you can try. It has all the work since 1.0.3:

- **Frame rate:** your numbers match what I've been working on. Most of the render thread's time went on work it repeated for every draw, and the test removes a lot of that. On my PC, held to four slow cores to imitate the Deck's CPU, the same scene went from 22 fps to 46 fps. I have no Deck or AMD GPU here, so yours will be the first real result.
- **Texture flicker:** Vulkan drew textures the game had just released as blank for a frame. It makes whole objects go dark for one frame in another player's samples on Windows. Your flicker while loading could be the same thing, but I can't say yet.
- **F12:** works from the keyboard on Linux now, and so do F11 (fullscreen) and Tab (fast-forward).

It doesn't fix **selecting buildings and Miis**, because I don't know the cause yet. You're right about the mouse: it's off by default, and F1, then PC Settings, **Mouse controls** turns it on. A on the controller should work, so three answers would help:

1. Does the hand move with the left stick?
2. When the hand is over a building or a Mii, does a name or a prompt appear?
3. Does A work elsewhere, for example in the X menu or in dialogs?

**How to try it.** It's a source patch for v1.0.3, because on a Deck the game is built in your own container, and a file built on my PC wouldn't match its libraries. In Konsole, in Desktop Mode, with the real path of your dump in the last line:

```bash
cd ~/TomodachiLife-recomp
curl -LO https://github.com/josiahg2502-glitch/TomodachiLife-recomp-files/releases/download/deck-test-1/tomodachi-deck-test-1.patch
git apply --whitespace=nowarn tomodachi-deck-test-1.patch
distrobox enter tomodachi -- deps/venv/bin/python scripts/setup.py --target linux --only link --dump "/home/deck/path/to/your/dump"
```

This uses the folder and container names from the install guide. It rebuilds only the game's runtime, not the game's code or its shaders. That took about a minute and a half on my PC, so expect a few minutes on the Deck. If it stops with an error, please paste the end of `build-linux/logs/link.log`: your container's compiler is newer than the one I can test with.

Then start the game with the timing report on:

```bash
distrobox enter tomodachi -- env SSBU_VK_DRAWPROF=1 SSBU_VK_GPUTIME=1 ./play.sh
```

Play for a few minutes on the island, close the game, and attach `~/.local/share/tomodachi-recomp/last_run.log`, zipped. The whole log helps more than an excerpt this time. If textures flicker, press F12 once while it's happening and add the pictures from the `flicker` folder.

To undo it, run this. Please do that before the next update, because the updater stops while the folder has changes of its own:

```bash
cd ~/TomodachiLife-recomp
git apply -R --whitespace=nowarn tomodachi-deck-test-1.patch
distrobox enter tomodachi -- deps/venv/bin/python scripts/setup.py --target linux --only link --dump "/home/deck/path/to/your/dump"
```

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/45#issuecomment-6699741645>

### @Dener-def — 2026-11-07

# Steam Deck test: developer patch deck-test-1

## Environment
- Device: Steam Deck / SteamOS
- Application: Tomodachi Life Recompiled, native Linux build v1.0.3
- Game update: v1.0.4
- Renderer: Vulkan, AMD RADV VANGOGH
- Test: developer patch `deck-test-1`, rebuilt runtime from the existing v1.0.3 checkout and v1.0.4 dump.

## User observations
- Island performance felt more stable after applying the patch.
- At the usual camera zoom, when the in-game pointer is visible, inputs used to select buildings and Mii characters do not register. Zooming in until the pointer changes to a circle on the ground makes interactions register.
- With in-game Mouse controls enabled, mouse clicks still do not activate buildings or Miis. The in-game pointer snaps to the clicked location, but it does not track the desktop cursor.
- F12 was pressed during the session. The runtime log records four completed flicker-sample captures; the user was unsure whether the visible flicker was present at the exact capture moments. Captured frames are included below.

## Performance data from the session log
- Overall battle average: 20.2 FPS across 4,956 frames.
- 4,500–4,800: 18.6 FPS, 1% low 8.2 FPS; draw preparation 21.18 ms/frame.
- 4,800–5,100: 20.6 FPS, 1% low 15.6 FPS; draw preparation 18.64 ms/frame.
- 5,100–5,400: 21.3 FPS, 1% low 15.7 FPS; draw preparation 17.57 ms/frame.
- 5,400–5,700: 23.4 FPS, 1% low 17.1 FPS; draw preparation 16.41 ms/frame.

## Capture files
Four eight-frame samples from this test session: frames 900–907, 1277–1284, 2754–2761, and 4547–4554.

## Profiling note
The session was launched with `SSBU_VK_DRAWPROF=1` and `SSBU_VK_GPUTIME=1`, but the Linux `scripts/run.py` launcher filters inherited `SSBU_*` variables. The full log therefore reports that GPU timestamps were not enabled. To pass those flags through on a repeat run, use `./play.sh --env SSBU_VK_DRAWPROF=1 --env SSBU_VK_GPUTIME=1`.

files: https://drive.google.com/drive/folders/1J1FBwhecgRhRYCa6qC397DpgXoq7rdLE?usp=sharing 
also i added screen recording because it's hard to spot flickers on screen shots

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/45#issuecomment-6705937141>

### @Dener-def — 2026-11-07

Additional report about the crash I experienced while watching interaction of Mii's it was like a mini cutscene. 

And answer your previous questions: 
Does the hand move with the left stick?
yes the camera moves like it intended to. 

When the hand is over a building or a Mii, does a name or a prompt appear?
No, but when I click on A button or click with mouse -  in game pointer shows that it clicks but input does not register. 

Does A work elsewhere, for example in the X menu or in dialogs?
Yes, A button and X button work elsewhere in the menu or dialogs, but not in the main island with a in game pointer on the screen. 

Also, I noticed that flickers mostly disappeared, but a problem with constantly appearing in disappearing buildings and objects still remains you can see it on video attached previously in GDrive. 

[TomodachiLife-last-crash-freeze-report-2026-11-07.txt](https://github.com/user-attachments/files/34519571/TomodachiLife-last-crash-freeze-report-2026-11-07.txt)

[TomodachiLife-last-crash-2026-11-07.log](https://github.com/user-attachments/files/34519572/TomodachiLife-last-crash-2026-11-07.log)

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/45#issuecomment-6707535303>

### @Dener-def — 2026-11-07

One interesting thing i noticed is that clicks with A button work in a island builder menu what you can see in a clip. Also throughout the gameplay vram usage increases from 3.2 GB on start to 5.3 GB after 10m of gameplay and ram usage is 10.6 GB what maxes out Steam Decks 16 GB of shared memory. And a building that have outer custom exterior disappeared (attached photos). 
additionally attaching log after crush while interacting with Mii. 

[TomodachiLife-last-crash-2026-11-08.log](https://github.com/user-attachments/files/34547055/TomodachiLife-last-crash-2026-11-08.log)


<img width="1600" height="900" alt="Image" src="https://github.com/user-attachments/assets/9bc7a8b1-5da9-4a3e-8070-ce8f5bb47613" />

<img width="1280" height="720" alt="Image" src="https://github.com/user-attachments/assets/4e1c3f03-20c0-41af-a9fe-e6bfeb5555c4" />

https://github.com/user-attachments/assets/b13bd17f-183d-41c4-818f-91b1761104cf

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/45#issuecomment-6710825810>

---
*Captured 2026-12-15 from https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/45 (GitHub API). Bodies and comments verbatim; images/links point at their original GitHub/Discord URLs.*
