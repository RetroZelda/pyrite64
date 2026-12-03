#include "script/globalScript.h"
#include "script/userScript.h"
#include "scene/sceneManager.h"
#include "scene/scene.h"
#include "renderer/pipeline.h"
#include "debug/debugDraw.h"
#include "events/bus.h"
#include "audio/audioManager.h"
#include "p64/assetTable.h"
#include "./pauseTest.h"

#include <cmath>

// The pause test (README.md): Scene::setPaused and the default pipeline's frozen frame, run frame by frame
// in the update hook, which keeps running while paused. Prints "[pause test] N name: OK|FAIL", the RDP's
// busy time of the frames around the freeze, then "[pause test] DONE: x of y passed"; after that, scene 1
// again by hand: Start pauses and resumes, with the fade.
namespace P64::GlobalScript::CB456037EF9B8A53
{
  using namespace P64::User::PauseTest;

  enum Test : uint8_t {
    T_FROZEN, T_EVENTS, T_STILL, T_BLUR, T_NO_HUD, T_AUDIO, T_LIGHTS, T_RESUME, T_DRAWS_AGAIN, T_SCENE_CHANGE, T_COUNT
  };
  constexpr const char* NAMES[T_COUNT] = {
    "Frozen: the frame is held, no camera draws",
    "Paused: events are delivered",
    "Paused: no update, step, draw or move",
    "Frozen: the copy is blurred, not moved",
    "Frozen: the 2D layer is not in the copy",
    "Paused: audio plays on",
    "Paused: the lights stay",
    "Resumed: no catch-up steps, no jump",
    "Resumed: the scene draws again",
    "Frozen through a scene change",
  };
  int8_t results[T_COUNT]{-1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
  bool done = false;
  bool byHand = false;

  uint32_t frame = 0; // frames of this scene
  struct Snapshot { uint32_t updates, fixedSteps, draws; float barX; } atPause{}, atResume{};
  uint32_t pingsBefore = 0;

  // a sound of one second, started just before the pause: it ends while paused if audio plays on
  Audio::Handle tone{};
  uint64_t toneStart = 0;
  bool tonePlayingAtPause = false;

  // the scene's two Light objects, counted when drawing: their update adds them each frame
  uint32_t lightsBefore = 0;

  // the RDP's busy time of each pass (DP_BUSY, 62.5 MHz), waited out at the start of each frame
  constexpr uint32_t RDP_FIRST = 50, RDP_LAST = 110;
  uint32_t rdpUs[RDP_LAST - RDP_FIRST + 1]{};
  uint32_t lastBusy = 0;
  struct { uint32_t normal, capture, fade, blurred, back; } rdp{};

  // by hand
  float fade = 0.0f;
  int8_t fadeDir = 0;

  RenderPipelineDefault* pipe() { return SceneManager::getCurrent().getRenderPipeline<RenderPipelineDefault>(); }
  Scene& scene() { return SceneManager::getCurrent(); }
  Snapshot snap() { return {updates, fixedSteps, draws, barX}; }

  void result(Test t, bool ok)
  {
    results[t] = ok ? 1 : 0;
    debugf("[pause test] %d %s: %s\n", (int)t + 1, NAMES[t], ok ? "OK" : "FAIL");
  }

  bool expect(bool cond, const char* what)
  {
    if(!cond)debugf("[pause test]   %s\n", what);
    return cond;
  }

  // green of an RGBA16 pixel of the blurred copy, 0 to 31
  int greenAt(const surface_t &s, int x, int y)
  {
    auto px = ((const uint16_t*)s.buffer)[y * (s.stride / 2) + x];
    return (px >> 6) & 0x1F;
  }

  void checkBlur()
  {
    auto *p = pipe();
    const surface_t *s = p ? p->getFrozenBlurSurface() : nullptr;
    if(!s) { result(T_BLUR, false); result(T_NO_HUD, false); return; }

    // half size: the edge at x 80, from row 60 down
    const int y = 90, edge = EDGE_X / 2;
    debugf("[pause test]   row %d:", y);
    for(int x = edge - 8; x < edge + 8; ++x)debugf(" %d", greenAt(*s, x, y));
    debugf("\n");

    bool ok = true;
    ok &= expect(greenAt(*s, edge - 12, y) <= 1, "black stays black away from the edge");
    ok &= expect(greenAt(*s, edge + 12, y) >= 30, "white stays white away from the edge");
    int between = 0, crossing = -1;
    for(int x = edge - 12; x < edge + 12; ++x) {
      int g = greenAt(*s, x, y);
      if(g > 1 && g < 30)++between;
      if(crossing < 0 && g >= 16)crossing = x;
    }
    ok &= expect(between >= 3, "the edge is spread over 3 pixels or more");
    ok &= expect(between <= 12, "the edge is spread over 12 pixels at most");
    ok &= expect(crossing >= edge - 2 && crossing <= edge + 1, "the edge stays where it was (half grey at x 78 to 81)");
    debugf("[pause test]   %d pixels between, half grey from x %d\n", between, crossing);
    result(T_BLUR, ok);

    // the white box of the 2D layer sat on black
    int boxX = (BOX_X0 + BOX_X1) / 4, boxY = (BOX_Y0 + BOX_Y1) / 4;
    result(T_NO_HUD, expect(greenAt(*s, boxX, boxY) <= 1, "black where the 2D box was drawn"));
  }

  void measureRdp()
  {
    if(done || scene().getId() != 1 || frame < RDP_FIRST - 1 || frame > RDP_LAST)return;
    rspq_wait(); // every pass handed over so far is done: the counter's step is the pass before this frame
    uint32_t busy = *(volatile uint32_t*)0xA4100014 & 0xFFFFFF; // DP_BUSY
    if(frame >= RDP_FIRST)rdpUs[frame - RDP_FIRST] = ((busy - lastBusy) & 0xFFFFFF) * 1000 / 62500;
    lastBusy = busy;

    if(frame != RDP_LAST)return;
    auto avg = [](uint32_t a, uint32_t b) {
      uint32_t sum = 0;
      for(uint32_t f = a; f <= b; ++f)sum += rdpUs[f - RDP_FIRST];
      return sum / (b - a + 1);
    };
    // frame f measures the pass of frame f-1: 60 paused and froze, so 61 has the capture
    rdp.normal = avg(52, 59);
    rdp.capture = rdpUs[61 - RDP_FIRST];
    rdp.fade = avg(63, 68);
    rdp.blurred = avg(75, 89);
    rdp.back = avg(103, 110);
    debugf("[pause test] RDP busy (us):");
    for(uint32_t f = RDP_FIRST; f <= RDP_LAST; ++f)debugf(" %lu", rdpUs[f - RDP_FIRST]);
    debugf("\n[pause test] RDP busy (us): normal %lu, capture %lu, cross-fade %lu, blurred %lu, resumed %lu\n",
      rdp.normal, rdp.capture, rdp.fade, rdp.blurred, rdp.back);
  }

  void runTests()
  {
    auto *p = pipe();
    if(scene().getId() == 2) {
      if(frame == 5) {
        bool ok = expect(!scene().isPaused(), "the new scene is not paused");
        ok &= expect(p && !p->isFrozen() && p->drawsScene(), "the new scene draws");
        result(T_SCENE_CHANGE, ok);
        uint32_t passed = 0;
        for(auto r : results)passed += r == 1;
        debugf("[pause test] DONE: %lu of %d passed\n", passed, (int)T_COUNT);
        done = true;
        byHand = true;
        SceneManager::load(1);
      }
      return;
    }

    switch(frame)
    {
      case 52:
        tone = AudioManager::play2D("tone.wav64"_asset);
        toneStart = get_ticks();
        break;
      case 60:
        tonePlayingAtPause = !tone.isDone();
        atPause = snap();
        scene().setPaused(true);
        p->freezeFrame();
        p->setFrozenBlur(0.0f, 1.0f);
        break;
      case 63: {
        bool ok = expect(p->isFrozen() && !p->drawsScene(), "frozen, no camera drawn");
        ok &= expect(p->getFrozenBlurSurface() != nullptr, "a blurred copy");
        ok &= expect(draws == atPause.draws + 1, "the mover drew once more, in the frame that was kept");
        result(T_FROZEN, ok);
      } break;
      case 65:
        pingsBefore = pings;
        Events::send(moverId, "Ping"_pin, 1);
        break;
      case 67:
        result(T_EVENTS, expect(pings == pingsBefore + 1, "the Ping input arrived"));
        break;
      case 70:
        checkBlur();
        break;
      case 90: {
        bool ok = expect(updates == atPause.updates, "no update");
        ok &= expect(fixedSteps == atPause.fixedSteps, "no fixed step");
        ok &= expect(barX == atPause.barX, "nothing moved");
        ok &= expect(draws == atPause.draws + 1, "no draw");
        result(T_STILL, ok);
      } break;
      case 100: {
        // the scene runs at 30 frames a second at most (frame limit 1): 48 frames since the sound began
        float secs = (float)TICKS_TO_US(get_ticks() - toneStart) / 1e6f;
        bool ok = expect(tonePlayingAtPause, "the sound was playing when the scene paused");
        ok &= expect(secs > 1.2f, "the pause outlasted the sound");
        ok &= expect(tone.isDone(), "the 1 s sound ended while paused");
        result(T_AUDIO, ok);

        atResume = snap();
        p->releaseFrame();
        scene().setPaused(false);
      } break;
      case 101: {
        uint32_t steps = fixedSteps - atResume.fixedSteps;
        debugf("[pause test]   %lu fixed steps in the frame that resumed\n", steps);
        bool ok = expect(steps <= 2, "at most 2 fixed steps in the frame that resumed (5 if the clock ran on)");
        ok &= expect(updates == atResume.updates + 1, "one update");
        ok &= expect(fabsf(barX - atResume.barX) < BAR_SPEED * 0.1f, "the bar moved by one frame's worth");
        result(T_RESUME, ok);
      } break;
      case 105:
        result(T_DRAWS_AGAIN, expect(p->drawsScene() && !p->isFrozen() && draws >= atResume.draws + 4, "four draws since"));
        break;
      case 120:
        scene().setPaused(true);
        p->freezeFrame();
        p->setFrozenBlur(1.0f, 0.6f);
        break;
      case 125:
        SceneManager::load(2); // with the frame held
        break;
    }

    // the fade in, over 8 frames
    if(frame > 60 && frame <= 68) {
      float a = (float)(frame - 60) / 8.0f;
      p->setFrozenBlur(a, 1.0f - 0.4f * a);
    }
  }

  void runByHand()
  {
    auto *p = pipe();
    if(!p)return;
    auto press = joypad_get_buttons_pressed(JOYPAD_PORT_1);
    if(press.start) {
      if(!scene().isPaused()) {
        scene().setPaused(true);
        p->freezeFrame();
        fadeDir = 1;
      } else {
        fadeDir = -1;
      }
    }
    // A, while paused: the cross-fade in quarters, to look at (0, 0.25 ... 1)
    if(press.a && scene().isPaused() && fadeDir == 0) {
      fade = (float)(((int)(fade * 4.0f + 0.5f) + 1) % 5) / 4.0f;
      p->setFrozenBlur(fade, 1.0f - 0.4f * fade);
    }
    if(fadeDir != 0) {
      fade = fminf(fmaxf(fade + fadeDir / 8.0f, 0.0f), 1.0f);
      p->setFrozenBlur(fade, 1.0f - 0.4f * fade);
      if(fadeDir < 0 && fade <= 0.0f) {
        p->releaseFrame();
        scene().setPaused(false);
      }
      if(fade <= 0.0f || fade >= 1.0f)fadeDir = 0;
    }
  }

  void onScenePreLoad()
  {
    frame = 0;
    fade = 0.0f;
    fadeDir = 0;
  }

  void onSceneUpdate()
  {
    ++frame;
    measureRdp();
    if(byHand)runByHand();
    else if(!done)runTests();
  }

  void onSceneDraw2D()
  {
    if(!done && scene().getId() == 1) {
      if(frame == 59)lightsBefore = scene().getLighting().getLightCount();
      if(frame == 90) {
        uint32_t now = scene().getLighting().getLightCount();
        debugf("[pause test]   lights: %lu before the pause, %lu while paused\n", lightsBefore, now);
        result(T_LIGHTS, expect(lightsBefore == 2 && now == 2, "both lights while paused"));
      }
    }

    // a stand-in HUD: a white box over the black half, which no frozen frame may keep
    rdpq_set_mode_fill({0xFF, 0xFF, 0xFF, 0xFF});
    rdpq_fill_rectangle(BOX_X0, BOX_Y0, BOX_X1, BOX_Y1);

    Debug::printStart();
    int16_t y = 70;
    if(!done) {
      Debug::printf(16, y, "Pause test, frame %lu", frame);
      return;
    }
    uint32_t passed = 0;
    for(auto r : results)passed += r == 1;
    Debug::printf(16, y, "%lu of %d passed. Start: pause. A: blur %d%%", passed, (int)T_COUNT, (int)(fade * 100.0f)); y += 10;
    for(int t = 0; t < T_COUNT; ++t, y += 9) {
      Debug::printf(16, y, "%s %s", results[t] == 1 ? "OK  " : "FAIL", NAMES[t]);
    }
    Debug::printf(16, y + 4, "RDP us: run %lu, capture %lu", rdp.normal, rdp.capture); y += 13;
    Debug::printf(16, y + 4, "fade %lu, blurred %lu, back %lu", rdp.fade, rdp.blurred, rdp.back);
  }
}
