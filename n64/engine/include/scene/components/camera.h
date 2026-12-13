/**
* @copyright 2025 - Max Bebök
* @license MIT
*/
#pragma once

#include "events/types.h"
#include "assets/assetManager.h"
#include "scene/object.h"
#include "scene/sceneManager.h"
#include "scene/camera.h"

namespace P64::Comp
{
  struct Camera
  {
    static constexpr uint32_t ID = 3;

    enum class Mode : uint8_t
    {
      MANUAL = 0,
      OBJECT = 1,
      // Fork: a camera that holds only its lens, for game code to read; it never renders by itself (see Lens)
      VIRTUAL = 2,
    };

    using Projection = P64::Camera::Projection;

    struct InitData
    {
      int vpOffset[2];
      int vpSize[2];
      fm_vec3_t worldOffset;
      float fov;
      float near;
      float far;
      float aspectRatio;
      float orthoSize;
      Mode mode;
      Projection projection;
      uint8_t visMask;
      uint8_t targetType;
      uint16_t targetObjId;
    };

    /**
     * Fork: the lens the component was given in the editor. Every Camera component starts with it.
     * A virtual camera (Mode::VIRTUAL) is only this: it is not one of the scene's cameras, draws nothing,
     * and takes no memory for an engine camera. Game code that drives a camera of its own reads it (and may
     * write it) every frame, so the editor can show the camera's frustum and look through it while the game
     * decides when it is the one shown.
     */
    struct Lens
    {
      Mode mode;
      Projection projection;
      uint8_t visMask;     // the layers it sees
      float fov;           // vertical, in radians
      float near;          // meters
      float far;           // meters
      float aspectRatio;   // 0: from the screen area it is shown in
      float orthoSize;     // meters
      fm_vec3_t worldOffset; // meters along world axes, independent of object rotation/scale
    };

    Lens lens{};          // Fork: first, see Lens
    P64::Camera camera{}; // the engine camera, not there for a virtual camera

    [[nodiscard]] bool isVirtual() const { return lens.mode == Mode::VIRTUAL; }

    /**
     * Switches the camera over to a perspective projection.
     * @param fov vertical fov in radians
     */
    void setPerspective(float fov) {
      if(isVirtual()) { lens.fov = fov; lens.projection = Projection::PERSPECTIVE; return; }
      camera.setPerspective(fov);
    }

    /**
     * Switches the camera over to an orthographic projection.
     * @param orthoSize vertical half-size of the view volume in world units
     */
    void setOrthographic(float orthoSize) {
      if(isVirtual()) { lens.orthoSize = orthoSize; lens.projection = Projection::ORTHOGRAPHIC; return; }
      camera.setOrthographic(orthoSize);
    }

    /**
     * Switches between perspective and orthographic projection,
     * keeping the settings (fov / ortho-size) of both.
     */
    void setProjection(Projection projection) {
      if(isVirtual()) { lens.projection = projection; return; }
      camera.setProjection(projection);
    }

    [[nodiscard]] Projection getProjection() const {
      return isVirtual() ? lens.projection : camera.getProjection();
    }

    // Fork: a virtual camera is only its lens (see Lens)
    static uint32_t getAllocSize(InitData* initData)
    {
      return (initData && initData->mode == Mode::VIRTUAL) ? sizeof(Lens) : sizeof(Camera);
    }

    static void initDelete([[maybe_unused]] Object& obj, Camera* data, InitData* initData);

    static void onEvent(Object& obj, Camera* data, const ObjectEvent& event);
    static void onInput(Object& obj, Camera* data, uint8_t pin, const Events::Event& ev); // Fork: event graph

    static void update([[maybe_unused]] Object& obj, [[maybe_unused]] Camera* data, [[maybe_unused]] float deltaTime);

    static void draw([[maybe_unused]] Object& obj, [[maybe_unused]] Camera* data, [[maybe_unused]] float deltaTime) {
    }
  };
}
