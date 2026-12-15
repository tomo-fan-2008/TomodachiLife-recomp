# #34: Shadow flickering

- **State:** open
- **Author:** @nitram779
- **Created:** 2026-11-05 · **Last update:** 2026-11-07 · **Closed:** -
- **Labels:** none
- **URL:** https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/34
- **Comments:** 11

## Original report

I noticed some shadow flickering during daytime.

https://github.com/user-attachments/assets/0e18569f-dd79-4f7b-a760-29424f945eaf

## Comments

### @josiahg2502-glitch — 2026-11-05

Thanks, the video shows it well. Frame by frame, the soft shadow under each Mii's feet changes in a three-frame cycle, with exactly
three brightness levels. As one Mii's shadow gets darker, the other's gets lighter. Every third frame comes from a different set
of the game's render targets, so I think one of those sets is stale on your PC. It may be the same fault as #29, which you saw on
street lamps too.

I can't reproduce it here (RTX 3060, driver 621.01, OpenGL and Vulkan), even outdoors at midday with Miis close up, on islands of 8
and 70 residents. Your logs from #7 show OpenGL on driver 617.42, so a few things would help:

1. Does updating the graphics driver change it?
2. Does switching the renderer change it (F1, then Renderer; it applies at the next start)?
3. When it is happening, press **F12** once, on the OpenGL renderer. The next 8 frames go to `build\work\flicker`, and the next two frames' draw commands go
   to the session's log. On 1.0.1 that freezes the game for minutes (#37), so please use 1.0.2 for this. Please zip that folder with the `play_*.log` of the session (in `build\logs`).

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/34#issuecomment-6669357169>

### @nitram779 — 2026-11-06

@josiahg2502-glitch Logs with frames (GitHub won't let me upload a single archive, so I had to split it):

[flicker_part1.zip](https://github.com/user-attachments/files/34472934/flicker_part1.zip)
[flicker_part2.zip](https://github.com/user-attachments/files/34472937/flicker_part2.zip)
[flicker_part3.zip](https://github.com/user-attachments/files/34472947/flicker_part3.zip)
[flicker_part4.zip](https://github.com/user-attachments/files/34472951/flicker_part4.zip)
[flicker_part5.zip](https://github.com/user-attachments/files/34472952/flicker_part5.zip)
[flicker_part6.zip](https://github.com/user-attachments/files/34472957/flicker_part6.zip)
[logs.zip](https://github.com/user-attachments/files/34472966/logs.zip)

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/34#issuecomment-6681857863>

### @nitram779 — 2026-11-06

No differences in 1.0.4

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/34#issuecomment-6682220020>

### @josiahg2502-glitch — 2026-11-06

Thanks, those samples are what I asked for. 1.0.3 fixes one way a PC's timing could wipe a render target while the game was
still drawing into it, which may or may not be what you see. When you wrote "no differences in 1.0.4", did you mean the game's 1.0.4 update, or this
port's newest version? If you haven't tried the port's 1.0.3 yet, could you tell me whether it still flickers there?

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/34#issuecomment-6684424145>

### @nitram779 — 2026-11-06

@josiahg2502-glitch Oh sorry, I mean 1.0.3 (recomp). Latest port version still have this issue.

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/34#issuecomment-6684452845>

### @josiahg2502-glitch — 2026-11-06

Thanks for checking 1.0.3, and for the samples, they helped a lot. They show the soft shadows around objects cycling through exactly three brightness levels, locked to the frame count. That rules out several causes, but the final pictures can't show where it starts, and it doesn't happen on my PC (RTX 3060).

So I made a test build. It's 1.0.3 with one change: F12 also writes which of the game's internal render targets is cycling. It doesn't fix the flicker yet. Could you try it?

1. Close the game and the launcher.
2. Download [Tomodachi-Life-flicker-test-1.zip](https://github.com/josiahg2502-glitch/TomodachiLife-recomp-files/releases/download/flicker-test-1/Tomodachi-Life-flicker-test-1.zip) and unzip it. It holds one file, `tomodachi_native.exe`. It isn't signed, so Windows or an antivirus may warn about it.
3. In `C:\Games\TomodachiLife\build\work`, rename your `tomodachi_native.exe` to `tomodachi_native.exe.bak`, then put the test file there.
4. Start the game from the launcher as usual, with the renderer as it is now (OpenGL), and go where the flicker shows, close up if you can. Leave the controls alone, press **F12** once, and wait until the game moves normally again. That can take up to half a minute.
5. Close the game and attach that session's `play_*.log` from `build\logs`, zipped. The pictures aren't needed this time.

To go back, delete the test file and rename the `.bak` back. The next update replaces it as well.

One more question, separate from the test: does it flicker on Vulkan? You can switch with F1, then Renderer. It applies at the next start, and the first start can take a few minutes. Please switch back afterwards.

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/34#issuecomment-6688021949>

### @nitram779 — 2026-11-06

@josiahg2502-glitch OK, here's new logs from your test build.

OpenGL:
[opengl_flicker_part1.zip](https://github.com/user-attachments/files/34491121/opengl_flicker_part1.zip)
[opengl_flicker_part2.zip](https://github.com/user-attachments/files/34491216/opengl_flicker_part2.zip)
[opengl_flicker_part3.zip](https://github.com/user-attachments/files/34491224/opengl_flicker_part3.zip)
[opengl_flicker_part4.zip](https://github.com/user-attachments/files/34491234/opengl_flicker_part4.zip)
[opengl_logs.zip](https://github.com/user-attachments/files/34491252/opengl_logs.zip)

Vulkan: (Shadows dosen't seems to flicker, but instead flickers everything else. I picked the worst examples, but they may still be helpful.)
[vulkan_flicker_part1.zip](https://github.com/user-attachments/files/34491327/vulkan_flicker_part1.zip)
[vulkan_flicker_part2.zip](https://github.com/user-attachments/files/34491330/vulkan_flicker_part2.zip)
[vulkan_flicker_part3.zip](https://github.com/user-attachments/files/34491336/vulkan_flicker_part3.zip)
[vulkan_flicker_part4.zip](https://github.com/user-attachments/files/34491343/vulkan_flicker_part4.zip)
[vulkan_flicker_part5.zip](https://github.com/user-attachments/files/34491351/vulkan_flicker_part5.zip)
[vulkan_flicker_part6.zip](https://github.com/user-attachments/files/34491356/vulkan_flicker_part6.zip)
[vulkan_logs.zip](https://github.com/user-attachments/files/34491360/vulkan_logs.zip)

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/34#issuecomment-6690624054>

### @nitram779 — 2026-11-06

Also, I noticed that performance on Vulkan is way worse. (Probably NVIDIA only issue)

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/34#issuecomment-6690647122>

### @josiahg2502-glitch — 2026-11-06

Thanks, those logs were what I needed. The target report points to a likely cause.

**OpenGL:** the soft shadow comes from a small shadow map, and that map switches between two levels even though the image it is copied from stays steady. The game binds that map as two render targets, the same texture twice, and its copy only writes the first one. It looks like NVIDIA's OpenGL writes to the second one anyway, so the map ends up with one of two results. The new build stops that write. It never flickered on my RTX 3060, so I can't tell yet whether this cures it. Only your PC can.

**Vulkan:** your samples show whole objects going dark for a single frame, like the fence and benches in `f1891`. That fits another bug this build fixes: textures the game had just released were drawn blank. The build also cuts about half of the CPU work per frame on Vulkan in my tests, so it should run better there too. I measured that on my NVIDIA card and on slower CPU cores, not on your laptop.

Could you try it?

1. Close the game and the launcher.
2. Download [Tomodachi-Life-flicker-test-2.zip](https://github.com/josiahg2502-glitch/TomodachiLife-recomp-files/releases/download/flicker-test-2/Tomodachi-Life-flicker-test-2.zip) and unzip it. It holds one file, `tomodachi_native.exe`. It isn't signed, so Windows or an antivirus may warn about it.
3. In `C:\Games\TomodachiLife\build\work`, put the test file in place of `tomodachi_native.exe`. Keep your `.bak` from the first test build. If you already restored it, rename your `tomodachi_native.exe` to `tomodachi_native.exe.bak` first.
4. Start the game from the launcher with OpenGL and go back to the fire pit, or anywhere the shadows flickered.
5. Then switch to Vulkan (F1, then Renderer; it applies at the next start) and look around the same places.

Then just tell me what you see on each renderer:

- Does the shadow flicker still show on OpenGL?
- Do objects still blink on Vulkan, and does it run better than before?

If something still flickers, press **F12** once while it's happening, leave the controls alone until the game moves normally again, then close the game and attach that session's `play_*.log` from `build\logs`, zipped, and name the renderer. Add the pictures from the `flicker` folder only if it's on Vulkan.

To go back, delete the test file and rename the `.bak` back. The next update replaces it as well. Please switch the renderer back afterwards.

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/34#issuecomment-6698600341>

### @nitram779 — 2026-11-07

@josiahg2502-glitch Attempt number 3:

OpenGL (seems to be fixed):
[opengl_flicker_part1.zip](https://github.com/user-attachments/files/34517542/opengl_flicker_part1.zip)
[opengl_flicker_part2.zip](https://github.com/user-attachments/files/34517544/opengl_flicker_part2.zip)
[opengl_logs.zip](https://github.com/user-attachments/files/34517545/opengl_logs.zip)

Vulkan (still flickers):
[vulkan_flicker_part1.zip](https://github.com/user-attachments/files/34517547/vulkan_flicker_part1.zip)
[vulkan_flicker_part2.zip](https://github.com/user-attachments/files/34517549/vulkan_flicker_part2.zip)
[vulkan_flicker_part3.zip](https://github.com/user-attachments/files/34517550/vulkan_flicker_part3.zip)
[vulkan_flicker_part4.zip](https://github.com/user-attachments/files/34517552/vulkan_flicker_part4.zip)
[vulkan_flicker_part5.zip](https://github.com/user-attachments/files/34517553/vulkan_flicker_part5.zip)
[vulkan_flicker_part6.zip](https://github.com/user-attachments/files/34517555/vulkan_flicker_part6.zip)
[vulkan_logs.zip](https://github.com/user-attachments/files/34517558/vulkan_logs.zip)

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/34#issuecomment-6706513101>

### @nitram779 — 2026-11-07

I just found some flickering in the Mii News that hasn't been fixed. It only happens on OpenGL.

[miinews_opengl_flicker_part1.zip](https://github.com/user-attachments/files/34519809/miinews_opengl_flicker_part1.zip)
[miinews_opengl_flicker_part2.zip](https://github.com/user-attachments/files/34519818/miinews_opengl_flicker_part2.zip)
[miinews_opengl_flicker_part3.zip](https://github.com/user-attachments/files/34519825/miinews_opengl_flicker_part3.zip)
[miinews_opengl_flicker_part4.zip](https://github.com/user-attachments/files/34519827/miinews_opengl_flicker_part4.zip)
[miinews_opengl_logs.zip](https://github.com/user-attachments/files/34519828/miinews_opengl_logs.zip)

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/34#issuecomment-6707621743>

---
*Captured 2026-12-15 from https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/34 (GitHub API). Bodies and comments verbatim; images/links point at their original GitHub/Discord URLs.*
