/**
* @copyright 2025 - Max Bebök
* @license MIT
*/
#include "scene/object.h"
#include "scene/components/camera.h"

#include "scene/scene.h"

void P64::Comp::Camera::initDelete(Object &obj, Camera* data, InitData* initData)
{
  if (initData == nullptr) {
    if(data->isVirtual())return; // Fork: only a lens, nothing to free
    SceneManager::getCurrent().removeCamera(&data->camera);
    data->~Camera();
    return;
  }

  // Fork: a virtual camera is only its lens: no engine camera, not one of the scene's cameras
  const Lens given{
    .mode = initData->mode,
    .projection = initData->projection,
    .visMask = initData->visMask,
    .fov = initData->fov,
    .near = initData->near,
    .far = initData->far,
    .aspectRatio = initData->aspectRatio,
    .orthoSize = initData->orthoSize,
    .worldOffset = initData->worldOffset,
  };
  if(initData->mode == Mode::VIRTUAL) {
    new(&data->lens) Lens(given);
    return;
  }

  new(data) Camera();
  data->lens = given;

  auto &cam = data->camera;
  cam.setScreenArea(initData->vpOffset[0], initData->vpOffset[1], initData->vpSize[0], initData->vpSize[1]);
  cam.fov  = initData->fov;
  cam.near = initData->near;
  cam.far  = initData->far;
  cam.orthoSize = initData->orthoSize;
  cam.projection = initData->projection;
  cam.visMask = initData->visMask;
  cam.targetType = (P64::Camera::TargetType)initData->targetType;
  cam.targetObjId = initData->targetObjId;

  cam.aspectRatio = initData->aspectRatio;
  if(cam.aspectRatio <= 0) {
    cam.aspectRatio = (float)initData->vpSize[0] / (float)initData->vpSize[1];
  }

  data->camera.setPosRot(obj.pos + data->lens.worldOffset, obj.rot);

  if(obj.isEnabled()) {
    SceneManager::getCurrent().addCamera(&cam);
  }
}

void P64::Comp::Camera::onEvent(Object &obj, Camera* data, const ObjectEvent &event)
{
  if(data->isVirtual())return; // Fork: never one of the scene's cameras
  if(event.type == EVENT_TYPE_DISABLE) {
    return SceneManager::getCurrent().removeCamera(&data->camera);
  }
  if(event.type == EVENT_TYPE_ENABLE) {
    return SceneManager::getCurrent().addCamera(&data->camera);
  }
}

void P64::Comp::Camera::update(Object &obj, Camera* data, float deltaTime)
{
  if(data->lens.mode == Mode::OBJECT) {
    data->camera.setPosRot(obj.pos + data->lens.worldOffset, obj.rot);
  }
}

// Fork: event graph pins, see events/pins.h
void P64::Comp::Camera::onInput([[maybe_unused]] Object &obj, Camera* data, uint8_t pin, [[maybe_unused]] const Events::Event& ev)
{
  if(data->isVirtual())return; // Fork: a virtual camera is shown by game code, never made the main camera
  if(pin == 0) { // Activate
    SceneManager::getCurrent().setMainCamera(&data->camera);
  }
}
