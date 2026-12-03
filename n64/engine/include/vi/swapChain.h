/**
* @copyright 2025 - Max Bebök
* @license MIT
*/
#pragma once
#include <libdragon.h>
#include <functional>

namespace P64::VI::SwapChain
{
  using RenderPassCB = void(*)(uint32_t fbIndex);
  using RenderPassDrawTask = std::function<void(surface_t* fb, uint32_t fbIndex, RenderPassCB done)>;

  void init();

  void setVBlank(bool enabled);
  float getDeltaTime();
  float getFPS();

  void nextFrame();
  void drain();
  void setFrameSkip(uint32_t skip);

  void setDrawPass(RenderPassDrawTask task);
  void start();

  surface_t *getFrameBuffer(uint32_t idx);
  void setFrameBuffers(surface_t buffers[3]);

  /**
   * Fork: keeps a framebuffer out of the rotation. Called while its pass is being recorded (from the draw
   * task, before the pass is handed to the RDP): once drawn it is not shown, and no pass draws into it,
   * until releaseFrame(). The other two buffers carry on. One at a time.
   * The default pipeline's frozen frame uses it (RenderPipelineDefault::freezeFrame).
   */
  void holdFrame(uint32_t fbIndex);
  /** Fork: gives the held framebuffer back to the rotation (waits for its pass if the RDP is still on it). */
  void releaseFrame();
}