# Pausing and the Frozen Frame

Two engine pieces make a pause screen: a switch that stops the scene's time, and a frozen, blurred
picture of the scene to draw a menu over. Each works alone; a pause screen usually uses both.

## The Pause Switch

`Scene::setPaused(bool)` stops the scene's time, and `Scene::isPaused()` tells whether it is stopped.

| While paused | |
| --- | --- |
| Keeps running | Controller polling, audio, the global scripts' update hook, event delivery (and the old addressed messages), enabling, disabling and removing objects, drawing |
| Stops | The physics clock, fixed updates and physics, every object's update, animation, particles, cameras |
| Waits | Spawns: `addObject()` queues them as usual, and they arrive when the scene resumes |

- **No time builds up.** The physics clock does not run while paused, so resuming does not catch up on
  fixed steps (it ran on before, and resuming replayed up to five steps in one frame).
- **The lights stay.** Light components add their lights again in each update, which does not run while
  paused: the scene keeps the lights of the last frame that ran.
- **A switch counts from where it is made.** Each step of an update looks at the switch when it comes, so a
  pause made in the update hook already stops that frame's physics and object updates.
- **The game decides what else stops.** The update hook keeps running so the game can drive its menu. Game
  systems that tick from the hook check `isPaused()` and return early. A play-time clock that adds up the
  frame time stops the same way.
- **Music keeps playing.** The audio manager has no pause of its own: lower the volume with
  `AudioManager::setMasterVolume()` if the menu wants it quieter.

## The Frozen Frame

The default render pipeline can keep the last picture of the scene and draw it, sharp or blurred, in place
of the cameras. Get the pipeline with `scene.getRenderPipeline<RenderPipelineDefault>()`, which is
`nullptr` for the other pipelines.

| Call | What it does |
| --- | --- |
| `freezeFrame()` | The next frame draws the scene as usual and keeps what its cameras drew, without the 2D layers or the debug overlay. From the frame after, no camera is drawn, and each frame starts with the kept picture. |
| `setFrozenBlur(amount, dim)` | How the kept picture looks: `amount` 0 is the frame as it was, 1 only its blurred copy, in between a cross-fade; `dim` is the blurred copy's brightness (1 as it is, 0.6 a common pause). The engine draws what it is told: animate it from the game. |
| `releaseFrame()` | The scene is drawn again from the next frame. The blur goes back to 0 and the dim to 1. |
| `isFrozen()` | True from `freezeFrame()` until `releaseFrame()`. |
| `getFrozenBlurSurface()` | The blurred copy (RGBA16, half the screen's size) once the frame is frozen, else `nullptr`. |

The 2D layers and the debug overlay are drawn over the kept picture every frame, so a menu goes in a 2D
layer (or a UI canvas) as usual, and the HUD of the frame that was kept is never in it.

### How it works

1. **The frame that is kept** is drawn as usual. After its cameras, before any 2D, the pipeline makes the
   blurred copy and leaves the 2D out. That framebuffer is never shown: the screen keeps the frame before it
   for one more frame.
2. **It is held out of the swap chain** (`VI::SwapChain::holdFrame()`), which runs on the other two
   framebuffers until it is released. With two, a frame can wait for the screen a little longer.
3. **The blurred copy** is made on the RDP: the frame shrunk to half size and to a quarter, each pixel the
   average of the 2x2 under it (the RDP's median filter), blurred at a quarter size by two passes that each
   average a pixel with its neighbours on one side (together a centred `[1 2 1]` blur), and brought back up to
   half size. Each frozen frame stretches it over the screen with bilinear filtering and dithering.
4. **The copies live in the z-buffer,** which nothing 3D needs while the frame is frozen: no new memory. So
   nothing may write depth while frozen, and the first frame after `releaseFrame()` clears the z-buffer even
   in a scene that does not clear it.
5. **Each frozen frame** copies the kept frame while `amount` is below 1, and draws the blurred copy over it
   when `amount` is above 0.

A scene change while the frame is frozen gives the framebuffer back first.

**Limits:** the default pipeline only; a 16-bit framebuffer up to 1024 pixels wide or a 32-bit one up to 512.

## A Pause Screen

From a global script: Start pauses and freezes, the blur fades in over 8 frames, and Start again fades it
out and resumes.

```cpp
float fade = 0.0f;
int8_t fadeDir = 0;

void onSceneUpdate()
{
  auto &scene = SceneManager::getCurrent();
  auto *pipe = scene.getRenderPipeline<RenderPipelineDefault>();
  if(!pipe)return;

  if(joypad_get_buttons_pressed(JOYPAD_PORT_1).start) {
    if(!scene.isPaused()) {
      scene.setPaused(true);
      pipe->freezeFrame();
      fadeDir = 1;
    } else {
      fadeDir = -1;
    }
  }

  if(fadeDir != 0) {
    fade = fminf(fmaxf(fade + fadeDir / 8.0f, 0.0f), 1.0f);
    pipe->setFrozenBlur(fade, 1.0f - 0.4f * fade);
    if(fadeDir < 0 && fade <= 0.0f) {
      pipe->releaseFrame();
      scene.setPaused(false);
    }
    if(fade <= 0.0f || fade >= 1.0f)fadeDir = 0;
  }

  if(scene.isPaused())return; // the game's own systems wait too
  // ...
}
```

## Testing

`n64/tests/test_pause` checks both pieces in the emulator (`run.sh`) and, on a console, shows the RDP's time
for the frame that is kept and for a frozen frame.
