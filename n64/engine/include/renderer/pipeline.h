/**
* @copyright 2025 - Max Bebök
* @license MIT
*/
#pragma once
#include <libdragon.h>

namespace P64
{
  class Scene;
  class Camera;

  class RenderPipeline
  {
    protected:
      Scene &scene;

      void setupLayer();

      surface_t *surfColor{};
      surface_t *surfDepth{};

    public:
      explicit RenderPipeline(Scene &sc) : scene{sc} {}

      [[nodiscard]] surface_t* getCurrColorSurf() const { return surfColor; }
      [[nodiscard]] surface_t* getCurrDepthSurf() const { return surfDepth; }

      virtual ~RenderPipeline() = default;
      virtual void init() = 0;
      virtual void beginFrame() = 0;
      virtual void endFrame() = 0;

      // Frame phases, called by the scene in this order:
      //   beginFrame -> [beginCamera -> objects -> endCamera] per camera -> endFrame
      // The camera hooks run while the camera is attached. By default a camera's 3D and particle
      // layers are drawn in 'endCamera', pipelines that need them after their own passes
      // (BigTex) override both camera hooks and draw the layers in 'endFrame'.
      virtual void beginCamera(Camera&) {}
      virtual void endCamera(Camera&);

      /** Fork: false while something else stands in for the scene's 3D: no camera is drawn (freezeFrame) */
      [[nodiscard]] virtual bool drawsScene() const { return true; }
  };

  class RenderPipelineDefault final : public RenderPipeline
  {
    private:
      surface_t surfFbColor[3]{};

      // Fork: the frozen frame (freezeFrame)
      enum class Freeze : uint8_t { NONE, CAPTURE, HELD };
      Freeze freeze{Freeze::NONE};
      bool capturedThisPass{false};
      bool clearDepthOnce{false}; // after a frozen frame, whatever the scene's clear setting
      uint8_t heldFbIndex{0};
      float frozenBlur{0.0f};
      float frozenDim{1.0f};
      surface_t surfBlur{};       // the blurred copy, half size, in the z-buffer
      surface_t surfBlurStep[2]{}; // quarter size, in the z-buffer, for the passes in between

      void captureFrame();
      void drawFrozenFrame();

    public:
      using RenderPipeline::RenderPipeline;
      ~RenderPipelineDefault() override;

      void init() override;
      void beginFrame() override;
      void endFrame() override;

      /**
       * Fork: freezes the picture. The next frame draws the scene as usual and keeps what its cameras drew,
       * without its 2D layers or the debug overlay: that framebuffer is held out of the swap chain (the
       * other two carry on), and a blurred copy is made in the z-buffer, which nothing 3D needs any more.
       * From the frame after, no camera is drawn: each frame starts with the kept frame, cross-faded to the
       * blurred copy by setFrozenBlur(), and the 2D layers and the debug overlay are drawn over it as usual.
       * Nothing may write depth while frozen. Usually paired with Scene::setPaused(), but either works alone.
       * 16-bit framebuffers, as wide as 1024 pixels at most.
       */
      void freezeFrame();
      /**
       * Fork: how the frozen frame looks: 'amount' 0 is the kept frame as it was, 1 only the blurred copy, in
       * between a cross-fade; 'dim' is the blurred copy's brightness (1 as it is, 0.6 a common pause). The
       * game animates them, the engine only draws what it is told. Starts at 0 and 1.
       */
      void setFrozenBlur(float amount, float dim = 1.0f);
      /** Fork: draws the scene again from the next frame, and gives the framebuffer back to the swap chain. */
      void releaseFrame();
      /** Fork: true from freezeFrame() until releaseFrame() */
      [[nodiscard]] bool isFrozen() const { return freeze != Freeze::NONE; }
      [[nodiscard]] bool drawsScene() const override { return freeze != Freeze::HELD; }
      /** Fork: the blurred copy (RGBA16, half the screen's size) once the frame is frozen, else nullptr */
      [[nodiscard]] const surface_t* getFrozenBlurSurface() const {
        return freeze == Freeze::HELD ? &surfBlur : nullptr;
      }
  };
}
