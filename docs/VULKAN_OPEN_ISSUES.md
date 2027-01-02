# Vulkan renderer: state and open issues

Last update: 2027-01-02. Measurements and methods: [RENDERER_PERFORMANCE_LOG.md](RENDERER_PERFORMANCE_LOG.md). Everything below was
tested on one PC only (RTX 3070, i9-9900KF, 2560x1440, resolution scale 1.50).

## Fixed on 2027-01-02, with the evidence

| Problem | Cause | Evidence |
|---|---|---|
| Objects or large areas dark for a frame, garbled geometry | The stream ring wrapped while a draw was being prepared | 20-28 corrupted draws a run to 0 |
| Walls, stairs, sea wall black for a frame | Replaced textures dropped while still drawn | 453 such draws a run to 0 |
| Contact shadows flickering beside buildings | No barrier between passes into the same target | 16 of 50 frames to 0 of 81, one run |
| Crash with `SSBU_VK_CHECKPOINTS=1` | Array overflow in the diagnostics | Found by a crash; the option runs clean since |
| Rare crash during start-up (04:35), in text layout | Two game threads shared a font engine; one changed the font while the other used it | Same crash, same place, forced twice by widening the gap; 0 overlaps in 3 runs with the lock |
| Busy island at ~33 fps | Replay and GPU ran one after the other | ~42 fps at 4,500+ draws/frame |

Soak: 9 minutes, 23,688 frames, clean exit, 0 Vulkan call failures, video memory steady at about 4.3 GB.

## Open

1. **60 fps in busy scenes is not reached.** 42.0 fps on average at 4,500+ draws/frame, 44.8 at 3,500-4,500. The replay thread is the
   limit: ~20 ms a frame, ~4.5 us a draw, with no single hot spot left. The GPU needs ~11 ms.
2. **One lost device**, in a version of early landing that was never committed. Not seen since (about 20 runs and the soak); the
   likely cause was removed, not proven.
3. **Three-frame shadow cycle** (issues #29, #34): never reproduced here. Worth a retry by the reporters with these fixes.
4. **Not tested:** AMD, Intel, Linux, Android, and the Khronos validation layer (not installed here). The font
   fix covers the current game update only; version 1.0.0 has the same code at addresses not looked up yet.

## Tried without a gain (not kept)

- Keeping command list look-ups across frames: 4.91 against 4.89 us a draw.
- Splitting inside long passes, also with 32 command buffers in flight: 24.5 against 23.7 ms a frame.
- Raising the render thread's priority: 42.6 against 42.2 fps.
- Other block sizes for the write-watch scan (3.2 ms, ~900 MB walked): no difference.

## Next candidates

- A second thread for the driver calls. They are about 15 % of a frame, so perhaps 2 ms; it touches every submission.
- Less memory in the write-watch scan; the replay waits about 2 ms a frame for it.
