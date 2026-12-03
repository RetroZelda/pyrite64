/**
* @copyright 2025 - Max Bebök
* @license MIT
*/
#pragma once
#include <libdragon.h>
#include <vector>
#include <algorithm>
#include <functional>
#include <unordered_map>

#include "event.h"
#include "lighting.h"
#include "object.h"
#include "scene/idTable.h"
#include "collision/collisionScene.h"
#include "lib/types.h"
#include "renderer/drawLayer.h"
#include "renderer/pipeline.h"
#include "scene/camera.h"

namespace P64
{
  class Object;
  class RenderPipelineBigTex;
}

namespace P64
{
  class RenderPipelineHDRBloom;
}

namespace P64
{
  class RenderPipeline;

  struct SceneConf {

    enum class Pipeline : uint8_t
    {
      DEFAULT,
      HDR_BLOOM,
      BIG_TEX_256
    };

    // clears depth/color or not
    constexpr static uint32_t FLAG_CLR_DEPTH = 1 << 0;
    constexpr static uint32_t FLAG_CLR_COLOR = 1 << 1;
    // use RGBA32 over RGBA16 buffer for final output or not
    constexpr static uint32_t FLAG_SCR_32BIT = 1 << 2;

    uint16_t screenWidth{};
    uint16_t screenHeight{};
    uint32_t flags{};
    color_t clearColor{};
    uint32_t objectCount{};

    Pipeline pipeline{};
    uint8_t frameSkip{};
    uint8_t filter{};
    uint8_t padding[1]{};

    uint16_t audioFreq{};
    uint16_t physicsTickRate{};

    fm_vec3_t gravity{};
    float renderScale{}; // RSP fixed-point world units per meter, render-side precision only

    uint8_t velocitySolverIterations{};
    uint8_t positionSolverIterations{};
    bool interpolatePhysicsTransforms{};
    uint8_t padding2[1]{};

    DrawLayer::Setup layerSetup{};
  };

  struct PrefabParams
  {
    void* prefabData{nullptr};
    fm_vec3_t pos{0,0,0};
    fm_vec3_t scale{1,1,1};
    fm_quat_t rot{0,0,0,1};
    uint16_t objectId{0}; // id of the root, the expanded children follow it
    uint16_t count{0};    // total objects in the prefab (root + nested)
    uint16_t parentId{0}; // parent for the spawned root, 0 for none
  };

  class Scene
  {
    private:
      std::vector<Camera*> cameras{};
      Camera *camMain{nullptr};

      RenderPipeline *renderPipeline{nullptr};

      // @TODO: avoid vector + fragmented alloc
      std::vector<Object*> objects{};
      std::vector<PrefabParams> objectsToAdd{};

      struct PendingCompInit
      {
        Object* obj{};
        char* dataPtr{};
        uint8_t compId{};
        uint8_t* initData{};
      };
      std::vector<PendingCompInit> pendingCompInit{};
      
      struct PendingCompReady
      {
        Object* obj{};
        char* dataPtr{};
        uint8_t compId{};
      };
      std::vector<PendingCompReady> pendingCompReady{};


      // create a direct lookup table for the first few IDs
      // most scene probably don't exceed that much anyway
      std::array<Object*, 128> idLookup{};
      // Fork: every other id (all objects of spawned prefabs), found without scanning the objects
      IdTable<Object> idTable{};

      uint32_t accumulator_ticks{0};
      bool paused{false}; // Fork: setPaused()
      std::vector<Object*> pendingObjDelete{};

      uint32_t eventQueueIdx{0};
      ObjectEventQueue eventQueue[2]{};

      Lighting lighting{};
      Lighting lightingTemp{};

      SceneConf conf{};
      uint16_t id;

      /// Extrapolated transforms written to objects for rendering. Only the shown
      /// values are kept; restore re-bases against the body's synced snapshot
      struct SavedTransform {
        Coll::RigidBody *body;
        fm_vec3_t shownPos;
        fm_quat_t shownRot;
      };
      std::vector<SavedTransform> savedTransforms_{};

      void applyRigidBodyRenderInterpolation(float dt);
      void restoreInterpolatedTransforms();

      void loadSceneConfig();
      Object* loadObject(uint8_t* &objFile, std::function<void(Object&)> callback = {}, bool deferComponentInit = false);
      void runPendingComponentInit();
      void runPendingComponentReady();
      void runPendingEvents();
      void loadScene();

      void updateChildObjectStates(const Object* parent, Object& obj);

    public:
      uint64_t ticksActorUpdate{0};
      uint64_t ticksGlobalUpdate{0};
      uint64_t ticksGlobalDraw{0};
      uint64_t ticksDraw{0};
      uint32_t memObjects{0};
      bool needsObjStateUpdate{false};

      struct ComponentTicks
      {
        uint64_t update{0u};
        uint64_t draw{0u};
        uint64_t count{0u};
      };
      std::unordered_map<uint8_t, ComponentTicks> ticksComponents;
      std::unordered_map<uint8_t, ComponentTicks> ticksScripts;
      std::unordered_map<std::string, ComponentTicks> ticksUserGlobals; // filled out project-side for global scripts that may be running 

      explicit Scene(uint16_t sceneId, Scene** ref);
      ~Scene();

      CLASS_NO_COPY_MOVE(Scene);

      void update(float deltaTime);
      void draw(float deltaTime);

      /**
       * Fork: the pause switch. While paused the scene still polls the controllers, plays audio, calls the
       * global scripts' update hook, delivers events (and old addressed messages), enables, disables and
       * removes objects, and draws. It stops its physics clock (no time builds up: resuming does not catch
       * up), fixed updates and physics, every object's update, animation, particles and cameras. Spawns
       * wait in their queue until it resumes.
       * Each step of an update looks at the switch when it comes: a switch made in the update hook counts
       * for that frame already.
       * The scene is still drawn: a pipeline's frozen frame (RenderPipelineDefault::freezeFrame) stands in
       * for it, if the game wants one.
       */
      void setPaused(bool pause) { paused = pause; }
      [[nodiscard]] bool isPaused() const { return paused; }

      [[nodiscard]] SceneConf& getConf() { return conf; }
      [[nodiscard]] uint16_t getId() const { return id; }
      [[nodiscard]] Camera* getCamera(uint32_t index = 0) { return index < cameras.size() ? cameras[index] : nullptr; }
      [[nodiscard]] Camera& getActiveCamera() { return *camMain; }
      [[nodiscard]] Camera* getActiveCameraPtr() { return camMain; } // null-safe (may be nullptr)

      Coll::CollisionScene &getCollision() { return *Coll::collisionSceneGetInstance(); }

      void onObjectCollision(const Coll::CollEvent &event);

      /// @brief Returns true if any of the object's components has a collision callback.
      /// @param obj 
      /// @return 
      static bool objectHasCollisionHandler(const Object &obj);

      /**
       * Old addressed message: onEvent() of every component on the target gets it, the frame after.
       * Fork: deprecated by the event graph. Declare inputs with P64_EVENTS_IN, handle them in onInput()
       * and send with P64::Events::send(target, "Input"_pin, value, sender): only the scripts that
       * declare the input get it. Kept (not removed) for upstream code.
       */
      [[deprecated("old addressed message: declare an input (P64_EVENTS_IN, onInput) and use P64::Events::send(target, \"Input\"_pin, value, sender)")]]
      void sendEvent(uint16_t targetId, uint16_t senderId, uint16_t type, uint32_t value) {
        sendEventInternal(targetId, senderId, type, value);
      }

      /**
       * Fork: sendEvent() without the deprecation, for the engine's own notifications (ready, enable,
       * disable), the Message Bridge and the node-graph "Send Event" node. Same behaviour.
       */
      void sendEventInternal(uint16_t targetId, uint16_t senderId, uint16_t type, uint32_t value) {
        eventQueue[eventQueueIdx].add(targetId, senderId, type, value);
      }

      void addCamera(Camera *cam) {
        cameras.push_back(cam);
      }

      // Fork: event graph, Camera's Activate input: the camera becomes the first (main) one
      void setMainCamera(Camera *cam) {
        auto it = std::find(cameras.begin(), cameras.end(), cam);
        if(it == cameras.end())return;
        std::rotate(cameras.begin(), it, it + 1);
        camMain = cam;
      }

      void removeCamera(Camera *cam) {
        std::erase(cameras, cam);
      }

      /**
       * Returns current (typed) rendering pipeline.
       * If the expected type is not the correct one, returns nullptr.
       * This function can be used to safely access pipeline-specific features.
       *
       * @tparam T Type of the expected rendering pipeline
       * @return Pointer to the rendering pipeline of type T, or nullptr if the type does not match
       */
      template<typename T>
      T* getRenderPipeline() {
        if constexpr (std::is_same_v<T, RenderPipelineDefault>) {
          if(conf.pipeline != SceneConf::Pipeline::DEFAULT)return nullptr;
        }
        if constexpr (std::is_same_v<T, RenderPipelineHDRBloom>) {
          if(conf.pipeline != SceneConf::Pipeline::HDR_BLOOM)return nullptr;
        }
        if constexpr (std::is_same_v<T, RenderPipelineBigTex>) {
          if(conf.pipeline != SceneConf::Pipeline::BIG_TEX_256)return nullptr;
        }
        return static_cast<T*>(renderPipeline);
      }

      /**
       * Spawns an object from a prefab into the scene.
       * Note that this will not happen immediately, but at the start of the next frame.
       * The returned value is the ID of the new object, which becomes valid when it spawns.
       *
       * @param prefabIdx Index of the prefab asset, use _asset suffix
       * @param pos initial pos (default origin)
       * @param scale initial scale (default 1)
       * @param rot initial rotation (none)
       * @param parentId id of the parent object, 0 for none. 
       *                 If used, the new object becomes a child and its active/visible state considers the parent.
       *                 The parent's iterChildren() will also see it.
       * @return ID of the new object
       */
      uint16_t addObject(
        uint32_t prefabIdx,
        const fm_vec3_t &pos = {0,0,0},
        const fm_vec3_t &scale = {1,1,1},
        const fm_quat_t &rot = {0,0,0,1},
        uint16_t parentId = 0
      );

      void removeObject(Object &obj);

      Object* getObjectById(uint16_t objId) const;

      /**
       * Fork: event bus. True for the id of an object (root or child) of a prefab that addObject()
       * queued and whose spawn is not finished: usually it does not exist yet and will from the
       * start of the next frame. While the spawned objects run their init() they exist already and
       * this is still true, so check getObjectById() as well.
       */
      bool isObjectPending(uint16_t objId) const;

      uint32_t getObjectCount() const { return objects.size(); }

      /**
       * Iterates over all direct children of the given parent object ID.
       * If you need nested iteration, call this function recursively.
       *
       * Note: This function is intentionally a template with a callback.
       * Doing so generates the same ASM as a direct loops with an if+continue,
       * whereas iterators or std::view performs worse.
       *
       * @tparam F
       * @param parentId object id of the parent
       * @param f callback function, takes Object* as argument
       */
      template<typename F>
      void iterObjectChildren(uint16_t parentId, F&& f) const {
        for (auto o : objects) {
          if(o->group != parentId)continue;
          f(o);
        }
      }

      [[nodiscard]] Lighting& getLighting() { return lighting; }

      [[nodiscard]] Lighting& startLightingOverride(bool copyExisting = true);
      void endLightingOverride();

  };
}

#include "object.h"
