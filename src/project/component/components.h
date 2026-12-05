/**
* @copyright 2025 - Max Bebök
* @license MIT
*/
#pragma once
#include "../events/eventBindings.h"
#include <array>
#include <memory>
#include <SDL3/SDL_gpu.h>

#include "json.hpp"
#include "IconsMaterialDesignIcons.h"
#include "../../build/sceneContext.h"
#include "../../utils/aabb.h"
#include "../../utils/prop.h"
#include "glm/vec3.hpp"
#include "glm/gtc/quaternion.hpp"

namespace Editor
{
  class Viewport3D;
}

struct SDL_GPUCommandBuffer;
struct SDL_GPUGraphicsPipeline;
struct SDL_GPURenderPass;

namespace Project { class Object; class Scene; class Project; struct SceneConf; struct LayerConf; }
namespace Renderer { struct UniformN64Material; }

namespace Project::Component
{
  struct Entry
  {
    int id{};
    uint64_t uuid{};
    std::string name{};
    Property<bool> enabled{"enabled", true};
    std::shared_ptr<void> data{};
    Events::Bindings events{}; // Fork: event graph, the component's pin bindings
  };

  // Everything transform evaluation is allowed to depend on. Filled once per frame by
  // the viewport, so previews follow the camera you are actually looking through.
  struct EvalCtx
  {
    glm::vec3 camPos{};
    glm::quat camRot{glm::vec3(0.0f)};
    glm::vec3 camViewDir{0,0,-1};
    float deltaTime{0};
    Scene *scene{nullptr};
  };

  typedef void(*FuncCompDraw)(Object&, Entry &entry);
  typedef void(*FuncCompDraw3D)(Object&, Entry &entry, Editor::Viewport3D &vp, SDL_GPUCommandBuffer* cmdBuff, SDL_GPURenderPass* pass);
  typedef void(*FuncCompCopyPass)(Object&, Entry &entry, Editor::Viewport3D &vp, SDL_GPUCommandBuffer* cmdBuff, SDL_GPUCopyPass* pass);
  typedef std::shared_ptr<void>(*FuncCompInit)(Object&);
  typedef nlohmann::json(*FuncCompSerial)(const Entry &entry);
  typedef std::shared_ptr<void>(*FuncCompDeserial)(nlohmann::json &doc);
  typedef void(*FuncCompBuild)(Object&, Entry &entry, Build::SceneCtx &ctx);
  typedef Utils::AABB(*FuncCompGetAABB)(Object&, Entry &entry);
  // Adjusts obj.display for this frame. Runs before any drawing, never touches the
  // authored transform. See Object::display.
  typedef void(*FuncCompEvalTransform)(Object&, Entry &entry, const EvalCtx &evalCtx);
  // UUID of the 3D model asset a component references, 0 if it references none
  typedef uint64_t(*FuncCompGetModelUUID)(const Entry &entry);

  struct CompInfo
  {
    int id{};
    int prio{};
    const char* icon{};
    const char* name{};
    const char* docSlug{}; // docs page path relative to PYRITE_DOCS_URL
    FuncCompInit funcInit{};
    FuncCompDraw funcUpdate{};
    FuncCompDraw funcDraw{};
    FuncCompDraw3D funcDraw3D{};
    FuncCompDraw3D funcDrawPost3D{};
    FuncCompCopyPass funcDrawCopyPass{};
    FuncCompSerial funcSerialize{};
    FuncCompDeserial funcDeserialize{};
    FuncCompBuild funcBuild{};
    FuncCompGetAABB funcGetAABB{};
    FuncCompEvalTransform funcEvalTransform{};
    FuncCompGetModelUUID funcGetModelUUID{};
    bool reserved{false}; // placeholder for an unused id: never listed, added, drawn or built
  };

  #define MAKE_COMP(name) \
    namespace name \
    { \
      std::shared_ptr<void> init(Object& obj); \
      void update(Object& obj, Entry &entry); \
      void draw(Object& obj, Entry &entry); \
      void draw3D(Object&, Entry &entry, Editor::Viewport3D &vp, SDL_GPUCommandBuffer* cmdBuff, SDL_GPURenderPass* pass); \
      void drawCopyPass(Object&, Entry &entry, Editor::Viewport3D &vp, SDL_GPUCommandBuffer* cmdBuff, SDL_GPUCopyPass* pass); \
      nlohmann::json serialize(const Entry &entry); \
      std::shared_ptr<void> deserialize(nlohmann::json &doc); \
      void build(Object&, Entry &entry, Build::SceneCtx &ctx); \
      Utils::AABB getAABB(Object &obj, Entry &entry); \
      void evalTransform(Object &obj, Entry &entry, const EvalCtx &evalCtx); \
      uint64_t getModelUUID(const Entry &entry); \
    }

  MAKE_COMP(Code)
  namespace Code {
    uint64_t getScriptUUID(const Entry &entry); // Fork: event graph
    /** Fork: conditions. An argument as the component stores it (no instance overrides); empty if unset. */
    std::string getStoredArg(const Entry &entry, const std::string &field);
    /**
     * Fork: conditions. The same while the object is being built (inside Build::writeObject): the
     * overrides of the prefab instances around it apply. Empty if unset.
     */
    std::string getBuildArg(Object &obj, Entry &entry, const std::string &field);
  }
  MAKE_COMP(Model)
  MAKE_COMP(Light)
  MAKE_COMP(Camera)
  MAKE_COMP(CollMesh)
  MAKE_COMP(CollBody)
  MAKE_COMP(RigidBody)
  MAKE_COMP(Audio2D)
  MAKE_COMP(Constraint)
  MAKE_COMP(Culling)
  MAKE_COMP(NodeGraph)
  MAKE_COMP(AnimModel)
  MAKE_COMP(CharBody)
  MAKE_COMP(Particle)
  MAKE_COMP(Spline)
  MAKE_COMP(Surface)
  MAKE_COMP(NavMesh)     // Fork: navigation meshes
  MAKE_COMP(NavLink)
  MAKE_COMP(NavObstacle)

  namespace Particle { constexpr int ID = 24; } // == TABLE index == P64::Comp::Particle::ID
  namespace NavMesh { constexpr int ID = 27; }     // == P64::Comp::NavMesh::ID
  namespace NavLink { constexpr int ID = 28; }     // == P64::Comp::NavLink::ID
  namespace NavObstacle { constexpr int ID = 29; } // == P64::Comp::NavObstacle::ID

  // Fork: navigation meshes. What a Nav Mesh bakes of the components below it (call with the component's props in
  // scope, as Build::writeObject has them while it builds the component).
  namespace CollMesh
  {
    struct NavSource
    {
      std::string gltfPath{};
      std::vector<std::string> meshNames{}; // empty: every mesh of the file
      uint32_t maskWrite{0};
      bool valid{false};
    };
    NavSource getNavSource(Project &project, Object &obj, Entry &entry);
  }
  namespace CollBody
  {
    struct NavShape
    {
      int32_t type{0};           // the editor's list: 0 Box, 1 Sphere, 2 Cylinder, 3 Capsule, 4 Cone, 5 Pyramid
      glm::vec3 halfExtend{0.0f};
      glm::vec3 offset{0.0f};
      bool isTrigger{false};
      uint32_t maskWrite{0};
    };
    NavShape getNavShape(Object &obj, Entry &entry);
  }
  namespace NavLink
  {
    struct Settings
    {
      int32_t kind{0};           // P64::Nav::LinkKind
      bool endAuto{false};       // End: Child (false) or Auto (the top of the wall it faces, climbs only)
      bool bothWays{false};
      bool startsOpen{true};
      uint32_t userMask{0xFF};
      float cost{1.0f};
      float maxHeight{120.0f};
    };
    Settings getSettings(Object &obj, Entry &entry);
  }
  namespace NavObstacle
  {
    struct Settings
    {
      glm::vec3 halfExtend{5.0f};
      glm::vec3 offset{0.0f};
    };
    Settings getSettings(Object &obj, Entry &entry);
  }

  /**
   * Model matrix mapping a model's quantized vertex units to world meters.
   * @param vertexScale meters per vertex unit of the model, see Assets::Model3D
   */
  glm::mat4 makeModelMatrix(Object &obj, float vertexScale);

  /**
   * Sets fog (color + range of the layer)
   */
  /**
   * Draws a combo to pick a layer, edits a layer reference (see 'Project::Layer').
   */
  bool layerCombo(uint32_t &ref, const std::vector<LayerConf> &layers);

  /**
   * Warns during a scene build if the layer reference doesn't match any 3D layer of the scene.
   */
  void checkLayerRef(Build::SceneCtx &ctx, const Object &obj, uint32_t ref);

  void applyLayerFog(Renderer::UniformN64Material &mat, const SceneConf &conf, int layerIdx, Object &obj, bool enabled);

  namespace Camera
  {
    // Resolved view parameters of a camera component, used by the editor viewport to mirror it.
    struct View {
      int resX{320}; int resY{240}; float aspect{4.0f/3.0f}; float fov{65.0f};
      bool isOrtho{false}; float orthoSize{300.0f};
      glm::vec3 worldOffset{0.0f};
    };
    View getView(Object &obj, Entry &entry);
  }

  namespace Code
  {
    /**
     * Assigns a Script to a Code component.
     * @param entry Code component entry to assign the Script to.
     * @param scriptUUID UUID of the Script.
     * @param openScriptComboBox true to auto-open the combo box.
     */
    void setScript(Entry &entry, uint64_t scriptUUID, bool openScriptComboBox);
  }

  namespace Model
  {
    /**
     * Assigns a 3D model asset to a static Model component.
     * @param entry Static Model component entry to update.
     * @param modelUUID UUID of the 3D model asset.
     */
    void setModel(Entry &entry, uint64_t modelUUID);
  }

  namespace AnimModel
  {
    /**
     * Assigns a 3D model asset to an animated Model component.
     * @param entry Animated Model component entry to update.
     * @param modelUUID UUID of the 3D model asset.
     */
    void setModel(Entry &entry, uint64_t modelUUID);
  }

  constexpr std::array TABLE{
    CompInfo{
      .id = 0,
      .icon = ICON_MDI_SCRIPT " ",
      .name = "Code",
      .docSlug = "/manual/editor/components/code",
      .funcInit = Code::init,
      .funcDraw = Code::draw,
      .funcDrawPost3D = Code::draw3D, // Fork: interactions, P64_EDITOR_ARROW
      .funcSerialize = Code::serialize,
      .funcDeserialize = Code::deserialize,
      .funcBuild = Code::build,
      .funcGetAABB = nullptr
    },
    CompInfo{
      .id = 1,
      .icon = ICON_MDI_CUBE_OUTLINE " ",
      .name = "Model (Static)",
      .docSlug = "/manual/editor/components/model",
      .funcInit = Model::init,
      .funcDraw = Model::draw,
      .funcDraw3D = Model::draw3D,
      .funcSerialize = Model::serialize,
      .funcDeserialize = Model::deserialize,
      .funcBuild = Model::build,
      .funcGetAABB = Model::getAABB,
      .funcGetModelUUID = Model::getModelUUID
    },
    CompInfo{
      .id = 2,
      .icon = ICON_MDI_LIGHTBULB_ON_OUTLINE " ",
      .name = "Light",
      .docSlug = "/manual/editor/components/light",
      .funcInit = Light::init,
      .funcUpdate = Light::update,
      .funcDraw = Light::draw,
      .funcDraw3D = Light::draw3D,
      .funcSerialize = Light::serialize,
      .funcDeserialize = Light::deserialize,
      .funcBuild = Light::build,
      .funcGetAABB = nullptr
    },
    CompInfo{
      .id = 3,
      .icon = ICON_MDI_VIDEO_VINTAGE " ",
      .name = "Camera",
      .docSlug = "/manual/editor/components/camera",
      .funcInit = Camera::init,
      .funcUpdate = Camera::update,
      .funcDraw = Camera::draw,
      .funcDraw3D = Camera::draw3D,
      .funcSerialize = Camera::serialize,
      .funcDeserialize = Camera::deserialize,
      .funcBuild = Camera::build,
      .funcGetAABB = nullptr
    },
    CompInfo{
      .id = 4,
      .icon = ICON_MDI_LANDSLIDE_OUTLINE " ",
      .name = "Collision-Mesh",
      .docSlug = "/manual/editor/components/collMesh",
      .funcInit = CollMesh::init,
      .funcDraw = CollMesh::draw,
      .funcDrawPost3D = CollMesh::draw3D,
      .funcSerialize = CollMesh::serialize,
      .funcDeserialize = CollMesh::deserialize,
      .funcBuild = CollMesh::build,
      .funcGetAABB = CollMesh::getAABB,
      .funcGetModelUUID = CollMesh::getModelUUID
    },
    CompInfo{
      .id = 5,
      .icon = ICON_MDI_CYLINDER " ",
      .name = "Collider",
      .docSlug = "/manual/editor/components/collBody",
      .funcInit = CollBody::init,
      .funcDraw = CollBody::draw,
      .funcDrawPost3D = CollBody::draw3D,
      .funcSerialize = CollBody::serialize,
      .funcDeserialize = CollBody::deserialize,
      .funcBuild = CollBody::build,
      .funcGetAABB = nullptr
    },
    CompInfo{
      .id = 6,
      .icon = ICON_MDI_MUSIC " ",
      .name = "Audio (2D)",
      .docSlug = "/manual/editor/components/audio2d",
      .funcInit = Audio2D::init,
      .funcDraw = Audio2D::draw,
      .funcDrawPost3D = Audio2D::draw3D,
      .funcSerialize = Audio2D::serialize,
      .funcDeserialize = Audio2D::deserialize,
      .funcBuild = Audio2D::build,
      .funcGetAABB = nullptr
    },
    CompInfo{
      .id = 7,
      .prio = -2, // constraint must come before culling and any drawing
      .icon = ICON_MDI_LINK " ",
      .name = "Constraint",
      .docSlug = "/manual/editor/components/constraint",
      .funcInit = Constraint::init,
      .funcDraw = Constraint::draw,
      .funcDrawPost3D = Constraint::draw3D,
      .funcSerialize = Constraint::serialize,
      .funcDeserialize = Constraint::deserialize,
      .funcBuild = Constraint::build,
      .funcGetAABB = nullptr,
      .funcEvalTransform = Constraint::evalTransform
    },
    CompInfo{
      .id = 8,
      .prio = -1, // culling must come before any models
      .icon = ICON_MDI_EYE_OFF_OUTLINE " ",
      .name = "Culling",
      .docSlug = "/manual/editor/components/culling",
      .funcInit = Culling::init,
      .funcDraw = Culling::draw,
      .funcDrawPost3D = Culling::draw3D,
      .funcSerialize = Culling::serialize,
      .funcDeserialize = Culling::deserialize,
      .funcBuild = Culling::build,
      .funcGetAABB = nullptr
    },
    CompInfo{
      .id = 9,
      .icon = ICON_MDI_GRAPH_OUTLINE " ",
      .name = "Node Graph",
      .docSlug = "/manual/editor/components/nodeGraph",
      .funcInit = NodeGraph::init,
      .funcDraw = NodeGraph::draw,
      .funcDraw3D = NodeGraph::draw3D,
      .funcSerialize = NodeGraph::serialize,
      .funcDeserialize = NodeGraph::deserialize,
      .funcBuild = NodeGraph::build,
      .funcGetAABB = nullptr
    },
    CompInfo{
      .id = 10,
      .icon = ICON_MDI_HUMAN " ",
      .name = "Model (Animated)",
      .docSlug = "/manual/editor/components/animModel",
      .funcInit = AnimModel::init,
      .funcDraw = AnimModel::draw,
      .funcDraw3D = AnimModel::draw3D,
      .funcDrawCopyPass = AnimModel::drawCopyPass,
      .funcSerialize = AnimModel::serialize,
      .funcDeserialize = AnimModel::deserialize,
      .funcBuild = AnimModel::build,
      .funcGetAABB = AnimModel::getAABB,
      .funcGetModelUUID = AnimModel::getModelUUID
    },
    CompInfo{
      .id = 11,
      .icon = ICON_MDI_CYLINDER " ",
      .name = "Rigid-Body",
      .docSlug = "/manual/editor/components/rigidBody",
      .funcInit = RigidBody::init,
      .funcDraw = RigidBody::draw,
      .funcDrawPost3D = RigidBody::draw3D,
      .funcSerialize = RigidBody::serialize,
      .funcDeserialize = RigidBody::deserialize,
      .funcBuild = RigidBody::build,
      .funcGetAABB = nullptr
    },
    CompInfo{
      .id = 12,
      .icon = ICON_MDI_RUN " ",
      .name = "Character-Body",
      .docSlug = "/manual/editor/components/charBody",
      .funcInit = CharBody::init,
      .funcDraw = CharBody::draw,
      .funcDrawPost3D = CharBody::draw3D,
      .funcSerialize = CharBody::serialize,
      .funcDeserialize = CharBody::deserialize,
      .funcBuild = CharBody::build,
      .funcGetAABB = nullptr
    },
    CompInfo{
      .id = 13,
      .prio = -1, // surfaces must exist before scripts/components that may fetch them in init
      .icon = ICON_MDI_TEXTURE " ",
      .name = "Surface",
      .docSlug = "/manual/editor/components/surface",
      .funcInit = Surface::init,
      .funcDraw = Surface::draw,
      .funcSerialize = Surface::serialize,
      .funcDeserialize = Surface::deserialize,
      .funcBuild = Surface::build,
      .funcGetAABB = nullptr
    },
    // ids 14..23 are left free for upstream's next components (ids are stored in scene data)
    CompInfo{ .id = 14, .icon = "", .name = "(reserved)", .reserved = true },
    CompInfo{ .id = 15, .icon = "", .name = "(reserved)", .reserved = true },
    CompInfo{ .id = 16, .icon = "", .name = "(reserved)", .reserved = true },
    CompInfo{ .id = 17, .icon = "", .name = "(reserved)", .reserved = true },
    CompInfo{ .id = 18, .icon = "", .name = "(reserved)", .reserved = true },
    CompInfo{ .id = 19, .icon = "", .name = "(reserved)", .reserved = true },
    CompInfo{ .id = 20, .icon = "", .name = "(reserved)", .reserved = true },
    CompInfo{ .id = 21, .icon = "", .name = "(reserved)", .reserved = true },
    CompInfo{ .id = 22, .icon = "", .name = "(reserved)", .reserved = true },
    CompInfo{ .id = 23, .icon = "", .name = "(reserved)", .reserved = true },
    // fork components: reserved id block 24+
    CompInfo{
      .id = 24,
      .icon = ICON_MDI_CREATION " ",
      .name = "Particle Emitter",
      .docSlug = "/manual/editor/components/particle",
      .funcInit = Particle::init,
      .funcDraw = Particle::draw,
      .funcDraw3D = Particle::draw3D,
      .funcDrawCopyPass = Particle::drawCopyPass,
      .funcSerialize = Particle::serialize,
      .funcDeserialize = Particle::deserialize,
      .funcBuild = Particle::build,
      .funcGetAABB = nullptr
    },
    CompInfo{
      .id = 25,
      .icon = ICON_MDI_VECTOR_CURVE " ",
      .name = "Spline",
      .docSlug = "/manual/editor/components/spline",
      .funcInit = Spline::init,
      .funcDraw = Spline::draw,
      .funcDrawPost3D = Spline::draw3D, // post: keeps the default (pickable) object icon
      .funcSerialize = Spline::serialize,
      .funcDeserialize = Spline::deserialize,
      .funcBuild = Spline::build,
      .funcGetAABB = Spline::getAABB
    },
    // 26: Event Links, added by the build to objects with event bindings, never placed by hand
    CompInfo{ .id = 26, .icon = "", .name = "(reserved)", .reserved = true },
    // Fork: navigation meshes
    CompInfo{
      .id = 27,
      .icon = ICON_MDI_MAP_MARKER_PATH " ",
      .name = "Nav Mesh",
      .docSlug = "/manual/editor/components/navMesh",
      .funcInit = NavMesh::init,
      .funcDraw = NavMesh::draw,
      .funcDrawPost3D = NavMesh::draw3D,
      .funcSerialize = NavMesh::serialize,
      .funcDeserialize = NavMesh::deserialize,
      .funcBuild = NavMesh::build,
      .funcGetAABB = nullptr
    },
    CompInfo{
      .id = 28,
      .icon = ICON_MDI_ARROW_TOP_RIGHT_BOLD_OUTLINE " ",
      .name = "Nav Link",
      .docSlug = "/manual/editor/components/navLink",
      .funcInit = NavLink::init,
      .funcDraw = NavLink::draw,
      .funcDrawPost3D = NavLink::draw3D,
      .funcSerialize = NavLink::serialize,
      .funcDeserialize = NavLink::deserialize,
      .funcBuild = NavLink::build,
      .funcGetAABB = nullptr
    },
    CompInfo{
      .id = 29,
      .icon = ICON_MDI_CANCEL " ",
      .name = "Nav Obstacle",
      .docSlug = "/manual/editor/components/navObstacle",
      .funcInit = NavObstacle::init,
      .funcDraw = NavObstacle::draw,
      .funcDrawPost3D = NavObstacle::draw3D,
      .funcSerialize = NavObstacle::serialize,
      .funcDeserialize = NavObstacle::deserialize,
      .funcBuild = NavObstacle::build,
      .funcGetAABB = nullptr
    },
  };

  // TABLE is indexed by Entry::id everywhere (and ids are saved in scenes / match the engine)
  static_assert([]{ for(size_t i = 0; i < TABLE.size(); ++i) if(TABLE[i].id != (int)i) return false; return true; }(), "Component TABLE must be ordered by id");
  static_assert(TABLE[Particle::ID].funcInit == &Particle::init, "Particle::ID must match its TABLE entry");
  static_assert(TABLE[NavMesh::ID].funcInit == &NavMesh::init && TABLE[NavLink::ID].funcInit == &NavLink::init &&
                TABLE[NavObstacle::ID].funcInit == &NavObstacle::init, "the Nav ids must match their TABLE entries");

  // Whether `id` names a real component: in range and not a reserved placeholder.
  constexpr bool isUsableId(int id) {
    return id >= 0 && id < (int)TABLE.size() && !TABLE[id].reserved;
  }

  /**
   * Id a stored component is loaded as. The fork's own components moved to the reserved
   * block (24+) when upstream took id 13 for Surface, so data saved before that still
   * carries 13 (Particle Emitter) or 14 (Spline). Those are recognized by their data.
   */
  int remapLegacyId(int id, const nlohmann::json &data);

  extern std::array<CompInfo, TABLE.size()> TABLE_SORTED_BY_NAME;

  void init();
}
