#include "script/userScript.h"
#include "./pauseTest.h"

// The moving picture behind the pause. It is drawn in the cameras' pass, so it is what a frozen frame keeps:
// colour bars along the top, a hard black and white edge below (the blur test reads it), a white bar that
// update() moves and a yellow square that fixedUpdate() moves.
namespace P64::Script::C90FF2F842AB7C27
{
  using namespace P64::User::PauseTest;

  P64_DATA(
    uint32_t pad;
  );

  P64_EVENTS_IN(Ping);

  void init(Object& obj, Data *data)
  {
    moverId = obj.id;
  }

  void update(Object& obj, Data *data, float deltaTime)
  {
    ++updates;
    barX += BAR_SPEED * deltaTime;
    if(barX > 312.0f)barX -= 312.0f;
  }

  void fixedUpdate(Object& obj, Data *data, float fixedDeltaTime)
  {
    ++fixedSteps;
    stepY = (stepY + 1) % 80;
  }

  void draw(Object& obj, Data *data, float deltaTime)
  {
    ++draws;

    constexpr color_t BARS[8] = {
      {0xE0, 0x30, 0x30, 0xFF}, {0xF0, 0x90, 0x20, 0xFF}, {0xF0, 0xE0, 0x30, 0xFF}, {0x40, 0xC0, 0x40, 0xFF},
      {0x30, 0xC0, 0xD0, 0xFF}, {0x30, 0x50, 0xE0, 0xFF}, {0xC0, 0x40, 0xC0, 0xFF}, {0x90, 0x90, 0x90, 0xFF},
    };

    rdpq_mode_push();
      for(int i = 0; i < 8; ++i) {
        rdpq_set_mode_fill(BARS[i]);
        rdpq_fill_rectangle(i * 40, 0, i * 40 + 40, EDGE_TOP);
      }
      rdpq_set_mode_fill({0, 0, 0, 0xFF});
      rdpq_fill_rectangle(0, EDGE_TOP, EDGE_X, 240);
      rdpq_set_mode_fill({0xFF, 0xFF, 0xFF, 0xFF});
      rdpq_fill_rectangle(EDGE_X, EDGE_TOP, 320, 240);

      // update(): a white bar across the colours
      rdpq_fill_rectangle((int)barX, 24, (int)barX + 8, 64);
      // fixedUpdate(): a yellow square going down the black half
      rdpq_set_mode_fill({0xFF, 0xE0, 0x00, 0xFF});
      rdpq_fill_rectangle(100, 130 + (int)stepY, 112, 142 + (int)stepY);
    rdpq_mode_pop();
  }

  void onInput(Object& obj, Data *data, In input, const Events::Event& ev)
  {
    if(input == In::Ping)++pings;
  }
}
