#pragma once
// Shared state of the pause test (README.md): what the mover did, counted across frames.
#include <cstdint>

namespace P64::User::PauseTest
{
  inline uint32_t updates = 0;    // the mover's update() calls
  inline uint32_t fixedSteps = 0; // its fixedUpdate() calls
  inline uint32_t draws = 0;      // its draw() calls
  inline uint32_t pings = 0;      // its Ping input
  inline float barX = 0.0f;       // moved by update()
  inline uint32_t stepY = 0;      // moved by fixedUpdate()
  inline uint16_t moverId = 0;

  constexpr float BAR_SPEED = 60.0f; // pixels a second

  // the picture's black and white edge, which the blur test reads (full-size pixels)
  constexpr int EDGE_X = 160;
  constexpr int EDGE_TOP = 120;
  // the white box drawn in the 2D layer, over black: it must not be in the frozen frame's blur
  constexpr int BOX_X0 = 24, BOX_Y0 = 196, BOX_X1 = 72, BOX_Y1 = 228;
}
