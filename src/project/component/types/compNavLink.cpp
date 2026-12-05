/**
* @copyright 2026 - Full-Frontal fork
* @license MIT
*/
// Fork: navigation meshes. The editor's "Nav Link" component (TABLE[28]): a place where an agent leaves the mesh and
// arrives somewhere walking does not reach (a climb, a drop, a jump, a door). Its start is where its object stands;
// its end is its first child, or for a climb (End = Auto) the top of the wall the object faces, found at bake time.
// The Nav Mesh above it bakes it into the mesh; at runtime P64::Comp::NavLink opens and closes it (pins Open, Close,
// Toggle).
#include "../components.h"
#include "../../../context.h"
#include "../../../editor/imgui/helper.h"
#include "../../../utils/json.h"
#include "../../../utils/jsonBuilder.h"
#include "../../../utils/binaryFile.h"
#include "../../../utils/meshGen.h"
#include "../../../editor/pages/parts/viewport3D.h"
#include "../../../renderer/scene.h"
#include "engine/include/nav/navFormat.h"

#include <algorithm>

namespace Project::Component::NavLink
{
  namespace
  {
    struct Data
    {
      PROP_S32(navLinkKind);
      PROP_BOOL(navLinkEndAuto);
      PROP_BOOL(navLinkBothWays);
      PROP_BOOL(navLinkStartsOpen);
      PROP_U32(navLinkUserMask);
      PROP_FLOAT(navLinkCost);
      PROP_FLOAT(navLinkMaxHeight);
    };

    Data& getData(Entry &entry) { return *static_cast<Data*>(entry.data.get()); }

    void setDefaults(Data &d)
    {
      d.navLinkKind.value = 0;
      d.navLinkEndAuto.value = false;
      d.navLinkBothWays.value = false;
      d.navLinkStartsOpen.value = true;
      d.navLinkUserMask.value = 0xFF;
      d.navLinkCost.value = 1.0f;
      d.navLinkMaxHeight.value = 120.0f;
    }

    const char* KIND_NAMES[] = {"Climb", "Jump Down", "Jump Across", "Door", "Custom 1", "Custom 2", "Custom 3", "Custom 4"};
    static_assert(sizeof(KIND_NAMES) / sizeof(KIND_NAMES[0]) == P64::Nav::LINK_KIND_COUNT);

    glm::vec4 kindColor(int32_t kind)
    {
      switch(kind) {
        case 0: return {0.22f, 0.84f, 1.0f, 1.0f};
        case 1: return {1.0f, 0.54f, 0.24f, 1.0f};
        default: return {1.0f, 0.36f, 0.94f, 1.0f};
      }
    }
  }

  std::shared_ptr<void> init(Object &)
  {
    auto data = std::make_shared<Data>();
    setDefaults(*data);
    return data;
  }

  nlohmann::json serialize(const Entry &entry)
  {
    const Data &data = *static_cast<const Data*>(entry.data.get());
    return Utils::JSON::Builder{}
      .set(data.navLinkKind).set(data.navLinkEndAuto).set(data.navLinkBothWays).set(data.navLinkStartsOpen)
      .set(data.navLinkUserMask).set(data.navLinkCost).set(data.navLinkMaxHeight)
      .doc;
  }

  std::shared_ptr<void> deserialize(nlohmann::json &doc)
  {
    auto data = std::make_shared<Data>();
    setDefaults(*data);
    if(!doc.is_object()) return data;
    Utils::JSON::readProp(doc, data->navLinkKind, (int32_t)0);
    Utils::JSON::readProp(doc, data->navLinkEndAuto, false);
    Utils::JSON::readProp(doc, data->navLinkBothWays, false);
    Utils::JSON::readProp(doc, data->navLinkStartsOpen, true);
    Utils::JSON::readProp(doc, data->navLinkUserMask, 0xFFu);
    Utils::JSON::readProp(doc, data->navLinkCost, 1.0f);
    Utils::JSON::readProp(doc, data->navLinkMaxHeight, 120.0f);
    return data;
  }

  Settings getSettings(Object &obj, Entry &entry)
  {
    Data &d = getData(entry);
    Settings s{};
    s.kind = d.navLinkKind.resolve(obj.propOverrides);
    s.endAuto = d.navLinkEndAuto.resolve(obj.propOverrides);
    s.bothWays = d.navLinkBothWays.resolve(obj.propOverrides);
    s.startsOpen = d.navLinkStartsOpen.resolve(obj.propOverrides);
    s.userMask = d.navLinkUserMask.resolve(obj.propOverrides);
    s.cost = d.navLinkCost.resolve(obj.propOverrides);
    s.maxHeight = d.navLinkMaxHeight.resolve(obj.propOverrides);
    return s;
  }

  void build(Object &obj, Entry &entry, Build::SceneCtx &ctx)
  {
    const Settings s = getSettings(obj, entry);
    uint8_t flags = 0;
    if(s.startsOpen) flags |= 1;
    if(s.bothWays) flags |= 2;
    ctx.fileObj.write<uint8_t>((uint8_t)std::clamp(s.kind, 0, (int32_t)P64::Nav::LINK_KIND_COUNT - 1));
    ctx.fileObj.write<uint8_t>(flags);
    ctx.fileObj.write<uint8_t>((uint8_t)s.userMask);
    ctx.fileObj.write<uint8_t>(0);
  }

  void draw(Object &obj, Entry &entry)
  {
    Data &data = getData(entry);
    if(!ImTable::start("Comp", &obj)) return;
    ImTable::add("Name", entry.name);
    ImTable::addObjProp<int32_t>("Kind", data.navLinkKind, [](int32_t *val) -> bool {
      return ImGui::Combo("##kind", val, KIND_NAMES, (int)P64::Nav::LINK_KIND_COUNT);
    }, nullptr);
    ImGui::SetItemTooltip("What an agent does here. The game decides who may take which kind (companions climb and jump, guards use doors)");
    ImTable::addObjProp<bool>("End", data.navLinkEndAuto, [](bool *val) -> bool {
      int v = *val ? 1 : 0;
      const char* names[] = {"Child", "Auto (top of the wall)"};
      if(!ImGui::Combo("##end", &v, names, 2)) return false;
      *val = v == 1;
      return true;
    }, nullptr);
    ImGui::SetItemTooltip("Child: the link ends at this object's first child.\nAuto: for a climb, the top of the wall this object faces (its +Z), found when the mesh bakes");
    ImTable::addObjProp("Both Ways", data.navLinkBothWays);
    ImGui::SetItemTooltip("Usable from the end back to the start too (a jump across; a climb is up only)");
    ImTable::addObjProp("Starts Open", data.navLinkStartsOpen);
    ImGui::SetItemTooltip("Usable when the level loads; the Open, Close and Toggle inputs change it (a door)");
    ImTable::addObjProp<uint32_t>("Users", data.navLinkUserMask, [](uint32_t *val) -> bool {
      int v = (int)*val;
      if(!ImGui::InputInt("##users", &v)) return false;
      *val = (uint32_t)std::clamp(v, 0, 255);
      return true;
    }, nullptr);
    ImGui::SetItemTooltip("Bits the game gives its agents (Kentucky Castle: 1 companions, 2 guards); 255 = everyone");
    ImTable::addObjProp("Cost", data.navLinkCost);
    ImGui::SetItemTooltip("Multiplies the link's length in a path search: higher makes agents prefer to walk round");
    ImTable::addObjProp("Max Height", data.navLinkMaxHeight);
    ImGui::SetItemTooltip("End = Auto: the highest wall top searched");
    ImTable::end();
  }

  void draw3D(Object &obj, Entry &entry, Editor::Viewport3D &vp, SDL_GPUCommandBuffer*, SDL_GPURenderPass*)
  {
    Data &data = getData(entry);
    auto &lines = *vp.getLines();
    const auto t = obj.getDisplayTrans();
    const int32_t kind = data.navLinkKind.resolve(obj.propOverrides);
    const glm::vec4 col = kindColor(kind);
    const glm::vec3 start = t.pos;
    glm::vec3 end;
    if(data.navLinkEndAuto.resolve(obj.propOverrides)) {
      // a climb: up the wall it faces, then over
      const glm::vec3 fwd = t.rot * glm::vec3{0, 0, 1};
      const float h = std::min(data.navLinkMaxHeight.resolve(obj.propOverrides), 20.0f);
      const glm::vec3 top = start + glm::vec3{0, h, 0};
      Utils::Mesh::addLine(lines, start, top, col, 0.35f);
      end = top + fwd * 8.0f;
      Utils::Mesh::addLine(lines, top, end, col, 0.35f);
    } else if(!obj.children.empty()) {
      end = obj.children.front()->getDisplayTrans().pos;
      const glm::vec3 mid = (start + end) * 0.5f + glm::vec3{0, glm::length(end - start) * 0.25f + 2.0f, 0};
      Utils::Mesh::addLine(lines, start, mid, col, 0.35f);
      Utils::Mesh::addLine(lines, mid, end, col, 0.35f);
    } else {
      return; // no end yet
    }
    // the arrowhead, and a second one at the start for a link both ways
    auto head = [&](const glm::vec3 &from, const glm::vec3 &to) {
      glm::vec3 d = to - from;
      d.y = 0.0f;
      if(glm::length(d) < 0.01f) d = {0, 0, 1};
      d = glm::normalize(d);
      const glm::vec3 side{d.z, 0.0f, -d.x};
      Utils::Mesh::addLine(lines, to, to - d * 3.0f + side * 1.8f + glm::vec3{0, 1.5f, 0}, col, 0.35f);
      Utils::Mesh::addLine(lines, to, to - d * 3.0f - side * 1.8f + glm::vec3{0, 1.5f, 0}, col, 0.35f);
    };
    head(start, end);
    if(data.navLinkBothWays.resolve(obj.propOverrides)) head(end, start);
  }
}
