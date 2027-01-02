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
| Busy island at ~33 fps | Replay, GPU and the next frame's work ran one after the other; driver calls on the replay thread | ~44.5 fps at ~5,000 draws/frame |

Soak on the current code: 9 minutes, 22,268 frames, clean exit, 0 Vulkan call failures.

## Open

1. **60 fps in busy scenes is not reached.** 44.5 fps on average at ~5,000 draws/frame, 48 at ~4,750. Two things now take ~17-19 ms
   side by side: the replay (3.7 us a draw, one thread) and the game's own work for the next frame. Both would have to fall below
   ~13 ms.
2. **One lost device**, in a version of early landing that was never committed. Not seen since (over 60 runs and two soaks); the
   likely cause was removed, not proven.
3. **Three-frame shadow cycle** (issues #29, #34): never reproduced here. The shadow fit the game read could be of this frame or an
   older one depending on timing; it is always the same age now. Worth a retry by the reporters.
4. **Not tested:** AMD, Intel, Linux, Android, and the Khronos validation layer (not installed here). The font
   fix covers the current game update only; version 1.0.0 has the same code at addresses not looked up yet.

## Tried without a gain (not kept)

- Keeping command list look-ups across frames: 4.91 against 4.89 us a draw.
- Splitting inside long passes, also with 32 command buffers in flight: 24.5 against 23.7 ms a frame.
- Raising the render thread's priority: 42.6 against 42.2 fps.
- Other block sizes for the write-watch scan (3.2 ms, ~900 MB walked): no difference. Releasing its answers in pieces: none either.
- The look-ahead on a thread of its own, and a batch that starts before the submission copies are done: 24.7 against 24.4 ms.
- A physical core each for the render and driver threads: 24.3 against 24.4 ms.

## Next candidates

- Replaying a batch on several threads, each with its own command buffer. The one change that could halve the replay; large, because
  the lists share their state.
- The lifted game code: compiled by a newer compiler (now clang 9, `-O2`). Not measured.
