# Pause test

Checks `Scene::setPaused()` and the default pipeline's frozen frame (docs: Scripting, Pausing and the
Frozen Frame), frame by frame, from the update hook, which keeps running while paused.

Scene 1 draws a moving picture in its camera's pass: colour bars, a hard black and white edge, a white bar
that `update()` moves and a yellow square that `fixedUpdate()` moves. Its 2D layer draws a white box on the
black half, which stands in for a HUD. Two Light objects and a one-second sound complete it. Frame 60 pauses
and freezes, the blur fades in over 8 frames, frame 100 resumes, frame 120 freezes again and frame 125
changes to scene 2 with the frame still held.

| | Test | Checked |
| --- | --- | --- |
| 1 | Frozen: the frame is held, no camera draws | the pipeline is frozen, the mover drew once more (the kept frame) |
| 2 | Paused: events are delivered | a Ping sent to the mover while paused arrives |
| 3 | Paused: no update, step, draw or move | the mover's counts and position after 30 paused frames |
| 4 | Frozen: the copy is blurred, not moved | the black and white edge in the blurred copy spreads over 3 to 12 pixels and stays at x 80 |
| 5 | Frozen: the 2D layer is not in the copy | black under the white box |
| 6 | Paused: audio plays on | the sound, started before the pause, ends during it |
| 7 | Paused: the lights stay | both lights are there when the paused frame is drawn |
| 8 | Resumed: no catch-up steps, no jump | at most 2 fixed steps in the frame that resumed (5 when the physics clock ran on), the bar moved by one frame |
| 9 | Resumed: the scene draws again | four draws since |
| 10 | Frozen through a scene change | scene 2 runs, not paused, not frozen |

Tests 6, 7 and 8 were seen to fail with the engine's handling of audio, lights and the physics clock while
paused undone.

## Running it

```sh
N64_INST=~/.local/n64 n64/tests/test_pause/run.sh   # builds with the editor's CLI, runs ares, prints the results
```

It prints `[pause test] N name: OK` or `FAIL`, then `[pause test] DONE: x of 10 passed`, and exits 1 when a
test failed.

## On the console

The emulator does not time the RDP, so the RDP lines read 0 there. On a console, the screen shows them once
the tests are done (the log has them too): the RDP's busy time, in microseconds, of a frame while running,
the frame that is kept (with the blurred copy), a frame of the cross-fade, a fully blurred frame and a frame
after resuming. The test waits for the RDP at the start of each of those frames, so the frame rate dips while
it measures.

After the tests the scene runs again by hand: Start pauses and resumes with the fade, and A steps the blur in
quarters while paused.
