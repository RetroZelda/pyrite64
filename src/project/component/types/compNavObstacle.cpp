/**
* @copyright 2026 - Full-Frontal fork
* @license MIT
*/
// Fork: navigation meshes. The editor's "Nav Obstacle" component (TABLE[29]): a box (in its object's frame) whose
// polygons agents do not walk while the object is enabled, a cut into a baked mesh at runtime (a closed gate, a push
// block, a crate). Its object's own collision is not baked into the mesh: the obstacle stands in for it, and the way
// opens again when the object is disabled or moves on. The runtime is P64::Comp::NavObstacle.
#include "../components.h"
#include "../../../context.h"
#include "../../../editor/imgui/helper.h"
#include "../../../utils/json.h"
#include "../../../utils/jsonBuilder.h"
#include "../../../utils/binaryFile.h"
#include "../../../utils/meshGen.h"
#include "../../../editor/pages/parts/viewport3D.h"
#include "../../../renderer/scene.h"

namespace Project::Component::NavObstacle
{
  namespace
  {
    struct Data
    {
      PROP_VEC3(navObstacleHalfExtend);
      PROP_VEC3(navObstacleOffset);
    };

    Data& getData(Entry &entry) { return *static_cast<Data*>(entry.data.get()); }
  }

  std::shared_ptr<void> init(Object &)
  {
    auto data = std::make_shared<Data>();
    data->navObstacleHalfExtend.value = {5.0f, 5.0f, 5.0f};
    data->navObstacleOffset.value = {0.0f, 5.0f, 0.0f};
    return data;
  }

  nlohmann::json serialize(const Entry &entry)
  {
    const Data &data = *static_cast<const Data*>(entry.data.get());
    return Utils::JSON::Builder{}.set(data.navObstacleHalfExtend).set(data.navObstacleOffset).doc;
  }

  std::shared_ptr<void> deserialize(nlohmann::json &doc)
  {
    auto data = std::make_shared<Data>();
    data->navObstacleHalfExtend.value = {5.0f, 5.0f, 5.0f};
    data->navObstacleOffset.value = {0.0f, 5.0f, 0.0f};
    if(!doc.is_object()) return data;
    Utils::JSON::readProp(doc, data->navObstacleHalfExtend, glm::vec3{5.0f, 5.0f, 5.0f});
    Utils::JSON::readProp(doc, data->navObstacleOffset, glm::vec3{0.0f, 5.0f, 0.0f});
    return data;
  }

  Settings getSettings(Object &obj, Entry &entry)
  {
    Data &d = getData(entry);
    return {d.navObstacleHalfExtend.resolve(obj.propOverrides), d.navObstacleOffset.resolve(obj.propOverrides)};
  }

  void build(Object &obj, Entry &entry, Build::SceneCtx &ctx)
  {
    const Settings s = getSettings(obj, entry);
    ctx.fileObj.write(s.halfExtend);
    ctx.fileObj.write(s.offset);
  }

  void draw(Object &obj, Entry &entry)
  {
    Data &data = getData(entry);
    if(!ImTable::start("Comp", &obj)) return;
    ImTable::add("Name", entry.name);
    ImTable::addObjProp("Half Size", data.navObstacleHalfExtend);
    ImGui::SetItemTooltip("Half the box's size along the object's axes (times its scale)");
    ImTable::addObjProp("Offset", data.navObstacleOffset);
    ImGui::SetItemTooltip("The box's center from the object's origin (times its scale)");
    ImTable::end();
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled("While the object is enabled, agents do not walk the mesh under this box. Its object's collision is left out of the Nav Mesh bake.");
    ImGui::PopTextWrapPos();
  }

  void draw3D(Object &obj, Entry &entry, Editor::Viewport3D &vp, SDL_GPUCommandBuffer*, SDL_GPURenderPass*)
  {
    Data &data = getData(entry);
    const auto t = obj.getDisplayTrans();
    const glm::vec3 half = data.navObstacleHalfExtend.resolve(obj.propOverrides) * t.scale;
    const glm::vec3 center = t.pos + t.rot * (data.navObstacleOffset.resolve(obj.propOverrides) * t.scale);
    Utils::Mesh::addLineBox(*vp.getLines(), center, half, {1.0f, 0.3f, 0.3f, 1.0f}, t.rot, 0.3f);
  }
}
