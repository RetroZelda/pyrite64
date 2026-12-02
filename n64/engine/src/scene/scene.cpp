/**
* @copyright 2025 - Max Bebök
* @license MIT
*/
#include "scene/scene.h"

#include <libdragon.h>
#include <rspq_profile.h>
#include <t3d/t3d.h>

#include "scene/scene.h"

#include <malloc.h>
#include <cstring>

#include "scene/globalState.h"
#include "collision/meshCollider.h"
#include "renderer/renderScale.h"
#include "vi/swapChain.h"
#include "lib/memory.h"
#include "lib/logger.h"
#include "lib/matrixManager.h"
#include "assets/assetManager.h"
#include "audio/audioManager.h"
#include "../audio/audioManagerPrivate.h"
#include "renderer/particles/emitterManager.h"
#include "../debug/overlay.h"
#include "debug/debugMenu.h"

#include "renderer/pipeline.h"
#include "renderer/pipelineHDRBloom.h"
#include "renderer/pipelineBigTex.h"

#include "debug/debugDraw.h"
#include "renderer/drawLayer.h"
#include "scene/componentTable.h"
#include "scene/components/surface.h"
#include "script/globalScript.h"
#include "events/bus.h"
#include "scene/object.h"

#include "scene/components/code.h"
#include "lib/animController.h"
#include "debug/perfLog.h"

namespace
{
  uint16_t nextId = 0xFF;
  constexpr uint32_t MAX_PHYSICS_STEPS = 5;
  constexpr float SEC_TO_USEC = 1000000.0f;

  void dispatchObjectEnabledEvent(P64::Object &obj, bool enabled)
  {
    auto compRefs = obj.getCompRefs();
    for (uint32_t i=0; i<obj.compCount; ++i) {
      const auto &compDef = P64::COMP_TABLE[compRefs[i].type];
      
      char* dataPtr = (char*)&obj + compRefs[i].offset;
      if(enabled && compDef.onEnable) compDef.onEnable(obj, dataPtr);
      else if(!enabled && compDef.onDisable) compDef.onDisable(obj, dataPtr);
    }
  }

  P64::Object* collisionEventSelfObject(const P64::Coll::CollEvent &event)
  {
    if(event.selfCollider) return event.selfCollider->ownerObject();
    if(event.selfMeshCollider) return event.selfMeshCollider->ownerObject();
    return nullptr;
  }

  void dispatchObjectCollisionEvent(P64::Object &obj, const P64::Coll::CollEvent &event)
  {
    auto compRefs = obj.getCompRefs();
    for(uint32_t i = 0; i < obj.compCount; ++i)
    {
      const auto &compDef = P64::COMP_TABLE[compRefs[i].type];
      if(!compDef.onColl) continue;

      char *dataPtr = (char *)&obj + compRefs[i].offset;
      compDef.onColl(obj, dataPtr, event);
    }
  }
}

P64::Scene::Scene(uint16_t sceneId, Scene** ref)
  : id{sceneId}
{
  if(ref)*ref = this;
  Debug::init();
  Debug::Overlay::init();
  Events::Internal::addDebugMenu(); // Fork: event bus, the overlay's Events page
  AnimController::init();

  loadSceneConfig();
  P64::AudioManager::init(conf.audioFreq);
  P64::EmitterManager::init();

  DrawLayer::init(conf.layerSetup);

  switch(conf.pipeline)
  {
    case SceneConf::Pipeline::DEFAULT    : renderPipeline = new RenderPipelineDefault(*this);  break;
    case SceneConf::Pipeline::HDR_BLOOM  : renderPipeline = new RenderPipelineHDRBloom(*this); break;
    case SceneConf::Pipeline::BIG_TEX_256: renderPipeline = new RenderPipelineBigTex(*this);   break;
    default: assertf(false, "Unknown render pipeline %d", (int)conf.pipeline);
  }

  state.screenSize[0] = conf.screenWidth;
  state.screenSize[1] = conf.screenHeight;

  renderPipeline->init();

  switch(conf.filter)
  {
    case FILTERS_DISABLED: default:
      vi_set_dedither(false);
      vi_set_aa_mode(VI_AA_MODE_NONE);
    break;
    case FILTERS_RESAMPLE:
      vi_set_dedither(false);
      vi_set_aa_mode(VI_AA_MODE_RESAMPLE);
    break;
    case FILTERS_DEDITHER:
      vi_set_dedither(true);
      vi_set_aa_mode(VI_AA_MODE_NONE);
    break;
    case FILTERS_RESAMPLE_ANTIALIAS:
      vi_set_dedither(false);
      vi_set_aa_mode(VI_AA_MODE_RESAMPLE_FETCH_ALWAYS);
    break;
    case FILTERS_RESAMPLE_ANTIALIAS_DEDITHER:
      vi_set_dedither(true);
      vi_set_aa_mode(VI_AA_MODE_RESAMPLE_FETCH_ALWAYS);
    break;
  }

  VI::SwapChain::setFrameSkip(conf.frameSkip);
  VI::SwapChain::start();

  Renderer::setRenderScale(conf.renderScale > 0.0f ? conf.renderScale : 100.0f);

  auto *collisionScene = Coll::collisionSceneGetInstance();
  collisionScene->reset();
  collisionScene->configureSimulation(
    conf.physicsTickRate > 0 ? (1.0f / static_cast<float>(conf.physicsTickRate)) : Coll::DEFAULT_FIXED_DT,
    conf.gravity,
    conf.velocitySolverIterations,
    conf.positionSolverIterations
  );
  loadScene();

  Log::info("Scene %d Loaded", getId());
}

P64::Scene::~Scene()
{
  rspq_wait();

  for(auto obj : objects) {
    obj->~Object();
    free(obj);
  }

  AudioManager::stopAll();
  EmitterManager::destroyAll(); // free emitter blocks/buffers before the textures they reference
  MatrixManager::reset();
  AssetManager::freeAll();
  Debug::destroy();
  AnimController::destroy();

  delete renderPipeline;
}

void P64::Scene::update(float deltaTime)
{
  using namespace Debug;
  PerfLog::frameBoundary(*this);
  if(PerfLog::frozen()) {
    // pixel check: the same scene state is drawn again, nothing moves in between
    VI::SwapChain::nextFrame();
    return;
  }
  accumulator_ticks += TICKS_FROM_US((uint32_t)(deltaTime * 1000000.0f));
  
  joypad_poll();

  // reset metrics
  ticksActorUpdate = 0;
  ticksDraw = 0;
  ticksGlobalDraw = 0;
  AudioManager::ticksUpdate = 0;

  { PerfLog::Scope ps{PerfLog::U_AUDIO}; AudioManager::update(); }

  lighting.reset();

  camMain = cameras.empty() ? nullptr : cameras[0];
  //debugf("cam %p: %d | %f\n", camMain, cameras.size(), (double)camMain->pos.z);

  { PerfLog::Scope ps{PerfLog::U_READY};
  runPendingComponentReady();
  Events::Internal::onFrameReady(); // Fork: event graph, prefab::Spawned after the instances' onReady
  }

  ticksGlobalUpdate = get_user_ticks();
  { PerfLog::Scope ps{PerfLog::U_GLOBAL}; GlobalScript::callHooks(GlobalScript::HookType::SCENE_UPDATE); }
  { PerfLog::Scope ps{PerfLog::U_EMIT};
  AnimController::update(deltaTime);
  EmitterManager::update(deltaTime);
  }
  ticksGlobalUpdate = get_user_ticks() - ticksGlobalUpdate;

  uint64_t perfT = get_ticks();
  for(auto data : objectsToAdd) {
    auto *objPtr = (uint8_t*)data.prefabData;
    for(uint16_t i = 0; i < data.count; ++i) {
      loadObject(objPtr, [&, i](Object &obj)
      {
        uint16_t storedParent = obj.group; // parent's index within the prefab
        obj.id = data.objectId + i;
        if(i == 0) {
          // The root is placed directly at the spawn transform, parented if requested.
          // Fork: event graph, a spawned root is always a prefab instance root
          obj.flags = ObjectFlags::ACTIVE | (obj.flags & ObjectFlags::HAS_CHILDREN) | ObjectFlags::PREFAB_ROOT;
          obj.group = data.parentId;
          obj.pos = data.pos;
          obj.scale = data.scale * obj.scale; // the prefab's own root scale (e.g. its model size)
          obj.rot = data.rot;

          if(data.parentId) {
            if(auto* parent = getObjectById(data.parentId)) {
              parent->setFlag(ObjectFlags::HAS_CHILDREN, true);
              needsObjStateUpdate = true;
            } else {
              obj.group = 0;
            }
          }
        } else {
          // Children keep their authored flags, so disabled children stay disabled after a spawn.
          // A state pass then derives the parent-dependent bits for them.
          if((obj.flags & ObjectFlags::ACTIVE) != ObjectFlags::ACTIVE) {
            needsObjStateUpdate = true;
          }
          // Children are baked relative to the root, so compose the spawn transform onto them.
          obj.group = data.objectId + storedParent;
          obj.pos = data.pos + data.rot * (data.scale * obj.pos);
          obj.rot = data.rot * obj.rot;
          obj.scale = data.scale * obj.scale;
        }
      }, true);
    }
  }

  runPendingComponentInit();
  objectsToAdd.clear();
  PerfLog::add(PerfLog::U_SPAWN, get_ticks() - perfT);

  // transition active/inactive state of objects
  //auto t = get_ticks();
  perfT = get_ticks();
  if(needsObjStateUpdate)
  {
    for(const auto obj : objects) {
      updateChildObjectStates(nullptr, *obj);
    }
    needsObjStateUpdate = false;
  }
  PerfLog::add(PerfLog::U_STATE, get_ticks() - perfT);
  //t = get_ticks() - t;
  //debugf("State Change Time: %llu us\n", TICKS_TO_US(t));

  { PerfLog::Scope ps{PerfLog::U_EVENTS};
  runPendingEvents();
  Events::Internal::drain(Events::Internal::DrainPoint::FrameStart); // Fork: event bus, drain 1
  }

  // ======== Run the Physics and fixed Update Callbacks in a fixed Deltatime Loop ======== //
  uint16_t physicsTickRate = conf.physicsTickRate > 0 ? conf.physicsTickRate : 50;
  float fixedDeltaTime = 1.0f / static_cast<float>(physicsTickRate);
  uint32_t fixedDeltaTimeTicks = TICKS_FROM_US((uint32_t)(fixedDeltaTime * SEC_TO_USEC));
  // Safety Clamp
  if (accumulator_ticks > fixedDeltaTimeTicks * MAX_PHYSICS_STEPS)
  {
    accumulator_ticks = fixedDeltaTimeTicks * MAX_PHYSICS_STEPS;
  }
  // Fork: the CPU overlay's component and script update rows include their fixedUpdate time (the physics-step
  // work of scripts, e.g. AI floor probes and steering, was invisible before); cleared here, before the steps
  ticksComponents.clear();
  ticksScripts.clear();
  while (accumulator_ticks >= fixedDeltaTimeTicks)
  {
    PerfLog::count(PerfLog::N_FIXED_STEPS);
    perfT = get_ticks();
    for(auto obj : objects)
    {
      if(!obj->isEnabled()) continue;

      auto compRefs = obj->getCompRefs();
      for(uint32_t i = 0; i < obj->compCount; ++i) {
        const auto &compDef = COMP_TABLE[compRefs[i].type];
        if(!compDef.fixedUpdate) continue;

        char* dataPtr = (char*)obj + compRefs[i].offset;
        if(!PerfLog::compTimers) { compDef.fixedUpdate(*obj, dataPtr, fixedDeltaTime); continue; }
        const uint64_t fixedStart = get_ticks();
        compDef.fixedUpdate(*obj, dataPtr, fixedDeltaTime);
        const uint64_t fixedTicks = get_ticks() - fixedStart;
        ticksComponents[compRefs[i].type].update += fixedTicks;
        if(compRefs[i].type == 0) {
          auto* codeData = reinterpret_cast<P64::Comp::Code*>(dataPtr);
          ticksScripts[codeData->index].update += fixedTicks;
        }
      }
    }

    PerfLog::add(PerfLog::U_FIXED, get_ticks() - perfT);
    { PerfLog::Scope ps{PerfLog::U_COLL}; Coll::collisionSceneGetInstance()->step(); }
    PerfLog::collisionStep(*this);
    accumulator_ticks -= fixedDeltaTimeTicks;
  }
  { PerfLog::Scope ps{PerfLog::U_EVENTS};
  Events::Internal::drain(Events::Internal::DrainPoint::AfterPhysics); // Fork: event bus, drain 2
  }

  // Extrapolate rigid body transforms for visual smoothness
  if(conf.interpolatePhysicsTransforms){
    PerfLog::Scope ps{PerfLog::U_INTERP};
    float remainderSec = static_cast<float>(accumulator_ticks) / static_cast<float>(TICKS_FROM_US(SEC_TO_USEC));
    applyRigidBodyRenderInterpolation(remainderSec);
  }

  uint64_t componentTicksStart, componentTicksEnd;
  ticksActorUpdate = get_ticks();
  uint32_t perfEnabled = 0;
  for(auto obj : objects)
  {
    if(!obj->isEnabled() || obj->isPendingRemove()) continue;
    ++perfEnabled;

    auto compRefs = obj->getCompRefs();

    for (uint32_t i=0; i<obj->compCount; ++i) {
      const auto &compDef = COMP_TABLE[compRefs[i].type];
      if(!compDef.update) continue;

      char* dataPtr = (char*)obj + compRefs[i].offset;

      if(!PerfLog::compTimers) { compDef.update(*obj, dataPtr, deltaTime); continue; }
      componentTicksStart = get_ticks();
      compDef.update(*obj, dataPtr, deltaTime);
      componentTicksEnd = get_ticks();

      ComponentTicks& componentTickCounter = ticksComponents[compRefs[i].type];
      componentTickCounter.update += (componentTicksEnd - componentTicksStart);
      componentTickCounter.count += 1;

      // hackily handle scripts
      if(compRefs[i].type == 0)
      {
        P64::Comp::Code* codeData = reinterpret_cast<P64::Comp::Code*>(dataPtr);
        ComponentTicks& scriptTickCounter = ticksScripts[codeData->index];
        scriptTickCounter.update += (componentTicksEnd - componentTicksStart);
        scriptTickCounter.count += 1;
      }
    }
  }

  PerfLog::add(PerfLog::U_OBJ, get_ticks() - ticksActorUpdate);
  PerfLog::count(PerfLog::N_ENABLED, perfEnabled);
  { PerfLog::Scope ps{PerfLog::U_CAM};
  for(auto &cam : cameras) {
    cam->update(deltaTime);
  }
  }

  ticksActorUpdate = get_ticks() - ticksActorUpdate;
  { PerfLog::Scope ps{PerfLog::U_EVENTS};
  Events::Internal::drain(Events::Internal::DrainPoint::AfterUpdate); // Fork: event bus, drain 3
  }

  perfT = get_ticks();
  for(auto &obj : pendingObjDelete)
  {
    if(obj->id < idLookup.size()) {
      idLookup[obj->id] = nullptr;
    } else {
      idTable.erase(obj->id, obj); // Fork: see getObjectById()
    }
    std::erase_if(savedTransforms_, [&](const SavedTransform &st) { return st.body->ownerObject() == obj; });
    std::erase(objects, obj);
    obj->~Object();

    memObjects -= malloc_usable_size(obj);
    free(obj);
  }
  pendingObjDelete.clear();
  PerfLog::add(PerfLog::U_DELETE, get_ticks() - perfT);

  { PerfLog::Scope ps{PerfLog::U_AUDIO}; AudioManager::update(); }
  VI::SwapChain::nextFrame();
}

void P64::Scene::draw([[maybe_unused]] float deltaTime)
{
  using namespace Debug;
  ticksDraw = get_ticks();
  uint64_t perfT = ticksDraw;

  GlobalScript::callHooks(GlobalScript::HookType::SCENE_PRE_DRAW);
  renderPipeline->beginFrame();

  // 3D Pass, for every active camera
  uint64_t componentTicksStart, componentTicksEnd;
  for(auto &cam : cameras)
  {
    // cameras targeting a surface render into it instead of the framebuffer,
    // with no target set (or its owner deleted) the camera renders nothing
    if(!cam->attach())continue;
    camMain = cam;

    rdpq_mode_push(); // drawing the layers changes modes, keep each camera's pass self-contained
    DrawLayer::draw(0); // layers drawn for the previous camera may have changed the layer 0 state
    lighting.apply();
    t3d_matrix_push_pos(1);
    renderPipeline->beginCamera(*cam);

    GlobalScript::callHooks(GlobalScript::HookType::SCENE_PRE_DRAW_3D);
    PerfLog::add(PerfLog::D_PRE, get_ticks() - perfT);
    perfT = get_ticks();

    //debugf("Drawing objects:\n");
    for(auto obj : objects)
    {
      //debugf(" - %d\n", obj->id);
      if(!obj->isEnabled())continue;
      if(!(obj->visMask & cam->visMask))continue;
      auto compRefs = obj->getCompRefs();
      bool perfDrew = false;

      for (uint32_t i=0; i<obj->compCount; ++i)
      {
        if(obj->flags & (ObjectFlags::IS_CULLED | ObjectFlags::HIDDEN)) {
          PerfLog::count((obj->flags & ObjectFlags::HIDDEN) ? PerfLog::N_HIDDEN : PerfLog::N_CULLED);
          break;
        }
        const auto &compDef = COMP_TABLE[compRefs[i].type];
        // perf experiment: leave out every draw of the component types in the mask
        if((PerfLog::skipDrawMask >> compRefs[i].type) & 1) continue;
        if(compDef.draw)
        {
          char* dataPtr = (char*)obj + compRefs[i].offset;
          if(PerfLog::active) { PerfLog::drawCalls[compRefs[i].type & 31] += 1; perfDrew = true; }

          if(!PerfLog::compTimers) { compDef.draw(*obj, dataPtr, deltaTime); continue; }
          componentTicksStart = get_ticks();
          compDef.draw(*obj, dataPtr, deltaTime);
          componentTicksEnd = get_ticks();
          ComponentTicks& componentTickCounter = ticksComponents[compRefs[i].type];
          componentTickCounter.draw += (componentTicksEnd - componentTicksStart);


            // hackily handle scripts
            if(compRefs[i].type == 0)
            {
                P64::Comp::Code* codeData = reinterpret_cast<P64::Comp::Code*>(dataPtr);
                ComponentTicks& scriptTickCounter = ticksScripts[codeData->index];
                scriptTickCounter.draw += (componentTicksEnd - componentTicksStart);
                scriptTickCounter.count += 1;
            }
        }
      }

      // culling resets directly after a draw, otherwise objects can get stuck culled.
      // this is also needed to handle multiple cameras correctly.
      obj->setFlag(ObjectFlags::IS_CULLED, false);
      if(perfDrew) PerfLog::count(PerfLog::N_DRAW_OBJS);
    }
    PerfLog::add(PerfLog::D_OBJ, get_ticks() - perfT);

    auto t = get_user_ticks();
    { PerfLog::Scope ps{PerfLog::D_POST3D};
    GlobalScript::callHooks(GlobalScript::HookType::SCENE_POST_DRAW_3D);
    }
    ticksGlobalDraw += get_user_ticks() - t;

    t3d_matrix_pop(1);
    { PerfLog::Scope ps{PerfLog::D_LAYERS};
    renderPipeline->endCamera(*cam);
    }
    if(cam->onDrawEnd) {
      t = get_user_ticks();
      cam->onDrawEnd(*cam);
      ticksGlobalDraw += get_user_ticks() - t;
    }
    rdpq_mode_pop();

    cam->detach();
    perfT = get_ticks();
  }

  auto t = get_user_ticks();
  { PerfLog::Scope ps{PerfLog::D_2D};
  DrawLayer::use2D();
    if(!PerfLog::skip2D) GlobalScript::callHooks(GlobalScript::HookType::SCENE_DRAW_2D);
  DrawLayer::useDefault();
  }
  ticksGlobalDraw += get_user_ticks() - t;

  { PerfLog::Scope ps{PerfLog::D_END};
  renderPipeline->endFrame();

  restoreInterpolatedTransforms();
  }

  ticksDraw = get_ticks() - ticksDraw;

  // perf/n1-eval: the RSP profiler is read per measurement window by Debug::PerfLog
}

void P64::Scene::runPendingEvents()
{
  // events, switch now to prevent infinite loops for objects that push events in response to events
  auto &evQueue = eventQueue[eventQueueIdx];
  eventQueueIdx = (eventQueueIdx + 1) % 2;
  for(const auto &entry : evQueue.events)
  {
    auto obj = getObjectById(entry.targetId);
    if(obj)
    {
      auto compRefs = obj->getCompRefs();
      for (uint32_t i=0; i<obj->compCount; ++i) {
        const auto &compDef = COMP_TABLE[compRefs[i].type];
        if(compDef.onEvent)
        {
          char* dataPtr = (char*)obj + compRefs[i].offset;
          compDef.onEvent(*obj, dataPtr, entry.event);
        }
      }
    }
  }
  evQueue.clear();
}

void P64::Scene::applyRigidBodyRenderInterpolation(float dt)
{
  auto &rigidBodies = Coll::collisionSceneGetInstance()->getRigidBodies();
  restoreInterpolatedTransforms();

  for(auto *body : rigidBodies) {
    if(!body || body->isSleeping() || body->isKinematic()) continue;

    Object *obj = body->ownerObject();
    if(!obj) continue;

    // A transform that doesn't match the last physics writeback holds a manual change that physics hasn't adopted yet
    if(obj->pos != body->syncedOwnerPos() ||
       obj->rot != body->syncedOwnerRot()) continue;

    // Extrapolate forward by the remaining time
    const fm_vec3_t &vel = body->linearVelocity();
    obj->pos = obj->pos + vel * dt;

    const fm_vec3_t &angVel = body->angularVelocity();
    if(!Coll::vec3IsZero(angVel)) {
      obj->rot = Coll::quatApplyAngularVelocity(obj->rot, angVel, dt);
    }

    savedTransforms_.push_back({body, obj->pos, obj->rot});
  }
}

void P64::Scene::restoreInterpolatedTransforms()
{
  for(auto &saved : savedTransforms_) {
    Object *obj = saved.body->ownerObject();
    const fm_vec3_t &basePos = saved.body->syncedOwnerPos();
    const fm_quat_t &baseRot = saved.body->syncedOwnerRot();

    // If a script/update changed the transform after extrapolation, re-base its change onto the real physics transform 
    //so the extrapolation offset doesn't leak into it
    if(obj->pos == saved.shownPos) {
      obj->pos = basePos;
    } else {
      obj->pos = basePos + (obj->pos - saved.shownPos);
    }
    if(obj->rot == saved.shownRot) {
      obj->rot = baseRot;
    } else {
      obj->rot = (obj->rot * Coll::quatConjugate(saved.shownRot)) * baseRot;
      fm_quat_norm(&obj->rot, &obj->rot);
    }
  }
  savedTransforms_.clear();
}

void P64::Scene::onObjectCollision(const Coll::CollEvent &event)
{
  auto *selfObject = collisionEventSelfObject(event);
  auto *otherObject = event.otherObject;
  if(!selfObject || !otherObject) return;
  if(!selfObject->isEnabled() || !otherObject->isEnabled()) return;

  dispatchObjectCollisionEvent(*selfObject, event);
}

bool P64::Scene::objectHasCollisionHandler(const Object &obj)
{
  auto compRefs = obj.getCompRefs();
  for(uint32_t i = 0; i < obj.compCount; ++i)
  {
    if(COMP_TABLE[compRefs[i].type].onColl) return true;
  }
  return false;
}

uint16_t P64::Scene::addObject(
  uint32_t prefabIdx,
  const fm_vec3_t &pos,
  const fm_vec3_t &scale,
  const fm_quat_t &rot,
  uint16_t parentId
) {
  auto *prefabData = (uint8_t*)AssetManager::getByIndex(prefabIdx);

  // The prefab file is prefixed with its object count (root + all nested objects). Reserve a
  // contiguous block of ids for them so children can reference their parent by id at spawn.
  uint32_t count = *(uint32_t*)prefabData;
  uint16_t rootId = nextId + 1;
  nextId += count;

  objectsToAdd.push_back({
    .prefabData = prefabData + sizeof(uint32_t),
    .pos = pos,
    .scale = scale,
    .rot = rot,
    .objectId = rootId,
    .count = (uint16_t)count,
    .parentId = parentId,
  });
  return rootId;
}

void P64::Scene::removeObject(Object &obj)
{
  pendingObjDelete.push_back(&obj);
}

bool P64::Scene::isObjectPending(uint16_t objId) const
{
  for(const auto &add : objectsToAdd) {
    if(objId >= add.objectId && objId < add.objectId + add.count) return true;
  }
  return false;
}

P64::Object* P64::Scene::getObjectById(uint16_t objId) const
{
  // the first IDs get a direct lookup, under the assumption most
  // scenes keep object count in a reasonable amount
  if(objId < idLookup.size()) {
    return idLookup[objId];
  }

  // Fork: every other id is in a hash table. This was a scan of all objects, one cache miss each:
  // 60 us for the last of 237 objects against 0.2 us for an id in the table above
  // (n64/tests/perf_events). Every object of a spawned prefab has such an id.
  return idTable.find(objId);
}

void P64::Scene::updateChildObjectStates(const Object* parent, Object& obj)
{
  if(!parent && obj.group) {
    parent = getObjectById(obj.group);
  }

  const auto wasEnabledBefore = obj.isEnabled();
  const auto wasVisibleBefore = obj.isVisible();

  obj.setFlag(ObjectFlags::PARENTS_ACTIVE, parent ? parent->isEnabled() : true);
  obj.setFlag(ObjectFlags::PARENTS_HIDDEN, parent ? !parent->isVisible() : false);
  obj.performStateChange();

  const bool enabledChanged = wasEnabledBefore != obj.isEnabled();
  const bool visibleChanged = wasVisibleBefore != obj.isVisible();

  if(!enabledChanged && !visibleChanged) {
    return;
  }

  auto compRefs = obj.getCompRefs();
  for (uint32_t i=0; i< obj.compCount; ++i) {
    const auto &compDef = P64::COMP_TABLE[compRefs[i].type];
    char* dataPtr = (char*)&obj + compRefs[i].offset;

    if(obj.isEnabled() && compDef.onEnable) compDef.onEnable(obj, dataPtr);
    else if(!obj.isEnabled() && compDef.onDisable) compDef.onDisable(obj, dataPtr);
  }

  if (enabledChanged) {
    sendEventInternal(obj.id, 0, obj.isEnabled() ? EVENT_TYPE_ENABLE : EVENT_TYPE_DISABLE, 0);
    Events::Internal::onObjectStateChanged(obj); // Fork: event graph, prefab::Enabled / Disabled
  }

  iterObjectChildren(obj.id, [&](Object* child) {
    updateChildObjectStates(&obj, *child);
  });
}

P64::Lighting & P64::Scene::startLightingOverride(bool copyExisting)
{
  lightingTemp = copyExisting ? lighting : Lighting{};
  return lightingTemp;
}

void P64::Scene::endLightingOverride()
{
  lighting.apply();
}
