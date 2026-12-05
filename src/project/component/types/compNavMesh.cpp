/**
* @copyright 2026 - Full-Frontal fork
* @license MIT
*/
// Fork: navigation meshes. The editor's "Nav Mesh" component (TABLE[27]): bake settings, a Bake button, and the baked
// mesh drawn in the viewports (walls and ledges, the polygons' inner edges, links). The build bakes it again
// (src/build/navMeshBuilder.cpp) and writes the asset index; the runtime is P64::Comp::NavMesh.
#include "../components.h"
#include "../../../context.h"
#include "../../../editor/imgui/helper.h"
#include "../../../utils/json.h"
#include "../../../utils/jsonBuilder.h"
#include "../../../utils/binaryFile.h"
#include "../../../utils/logger.h"
#include "../../../utils/meshGen.h"
#include "../../../editor/pages/parts/viewport3D.h"
#include "../../../editor/undoRedo.h"
#include "../../../renderer/scene.h"
#include "../../assetManager.h"
#include "../../project.h"
#include "../../scene/scene.h"
#include "../../../build/navMeshBuilder.h"

#include <algorithm>
#include <chrono>

namespace Project::Component::NavMesh
{
  namespace
  {
    namespace PN = P64::Nav;

    constexpr size_t LINE_VERT_BUDGET = 60000; // the viewport's shared line mesh has u16 indices, a line is 8 verts

    struct Edge { glm::vec3 a, b; };
    struct LinkLine { glm::vec3 a, b; uint8_t kind; };

    struct Data
    {
      PROP_FLOAT(navAgentRadius);
      PROP_FLOAT(navAgentHeight);
      PROP_FLOAT(navAgentClimb);
      PROP_FLOAT(navMaxSlope);
      PROP_FLOAT(navCellSize);
      PROP_FLOAT(navCellHeight);
      PROP_S32(navMinRegion);
      PROP_S32(navMergeRegion);
      PROP_FLOAT(navMaxEdgeLen);
      PROP_FLOAT(navMaxEdgeError);
      PROP_U32(navLayers);
      PROP_FLOAT(navDropLinkHeight);
      PROP_BOOL(navAutoDropLinks);
      PROP_VEC3(navBoundsHalf);

      // editor only: the last preview bake (never saved)
      bool show{false};
      bool baked{false};
      bool bakeTried{false};
      std::string error{};
      std::vector<std::string> warnings{};
      Build::Nav::Stats stats{};
      uint32_t collMeshes{0}, colliders{0}, skippedMoving{0};
      std::vector<Edge> walls{};
      std::vector<Edge> inner{};
      std::vector<LinkLine> links{};
      glm::vec3 offset{0.0f};
    };

    Data& getData(Entry &entry) { return *static_cast<Data*>(entry.data.get()); }

    void setDefaults(Data &d)
    {
      const Build::Nav::Settings s{};
      d.navAgentRadius.value = s.agentRadius;
      d.navAgentHeight.value = s.agentHeight;
      d.navAgentClimb.value = s.agentClimb;
      d.navMaxSlope.value = s.maxSlope;
      d.navCellSize.value = s.cellSize;
      d.navCellHeight.value = s.cellHeight;
      d.navMinRegion.value = s.minRegion;
      d.navMergeRegion.value = s.mergeRegion;
      d.navMaxEdgeLen.value = s.maxEdgeLen;
      d.navMaxEdgeError.value = s.maxEdgeError;
      d.navLayers.value = 1; // WorldCollision
      d.navDropLinkHeight.value = s.dropLinkHeight;
      d.navAutoDropLinks.value = s.autoDropLinks;
      d.navBoundsHalf.value = {0.0f, 0.0f, 0.0f};
    }

    void bake(Object &obj, Entry &entry, bool inScene)
    {
      Data &data = getData(entry);
      data.bakeTried = true;
      data.baked = false;
      data.error.clear();
      data.warnings.clear();
      data.walls.clear();
      data.inner.clear();
      data.links.clear();
      if(!ctx.project) return;

      Build::Nav::Result r{};
      Build::NavMeshBuild::Gathered g{};
      glm::vec3 offset{0.0f};
      const bool ok = Build::NavMeshBuild::bakeForPreview(*ctx.project, obj, entry, inScene, r, g, offset);
      data.collMeshes = g.collMeshes;
      data.colliders = g.colliders;
      data.skippedMoving = g.skippedMoving;
      data.warnings = g.warnings;
      data.warnings.insert(data.warnings.end(), r.warnings.begin(), r.warnings.end());
      if(!ok) {
        data.error = r.error;
        return;
      }
      data.stats = r.stats;
      data.offset = offset;
      const auto &h = r.header;
      auto vert = [&](uint16_t v) {
        return glm::vec3{h.origin[0] + r.verts[v * 3u] * h.cellSize, h.origin[1] + r.verts[v * 3u + 1] * h.cellHeight,
                         h.origin[2] + r.verts[v * 3u + 2] * h.cellSize};
      };
      for(size_t p = 0; p < r.polys.size(); ++p) {
        const auto &poly = r.polys[p];
        for(uint32_t i = 0; i < poly.vertCount; ++i) {
          const Edge e{vert(poly.verts[i]), vert(poly.verts[(i + 1) % poly.vertCount])};
          if(poly.neis[i] == PN::NULL_IDX) data.walls.push_back(e);
          else if(poly.neis[i] > p) data.inner.push_back(e); // shared edges once
        }
      }
      for(const auto &l : r.links) {
        data.links.push_back({{l.start[0], l.start[1], l.start[2]}, {l.end[0], l.end[1], l.end[2]}, l.kind});
      }
      data.baked = true;
    }

    // the selected object of the loaded scene when the inspector shows its template node
    Object& instanceOf(Object &obj, bool &inScene)
    {
      inScene = false;
      if(!ctx.project) return obj;
      auto scene = ctx.project->getScenes().getLoadedScene();
      if(!scene) return obj;
      if(auto sel = scene->getObjectByUUID(ctx.selObjectUUID)) {
        inScene = true;
        return *sel;
      }
      if(auto same = scene->getObjectByUUID(obj.uuid); same && same.get() == &obj) inScene = true;
      return obj;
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
      .set(data.navAgentRadius).set(data.navAgentHeight).set(data.navAgentClimb).set(data.navMaxSlope)
      .set(data.navCellSize).set(data.navCellHeight).set(data.navMinRegion).set(data.navMergeRegion)
      .set(data.navMaxEdgeLen).set(data.navMaxEdgeError).set(data.navLayers).set(data.navDropLinkHeight)
      .set(data.navAutoDropLinks).set(data.navBoundsHalf)
      .doc;
  }

  std::shared_ptr<void> deserialize(nlohmann::json &doc)
  {
    auto data = std::make_shared<Data>();
    setDefaults(*data);
    if(!doc.is_object()) return data;
    const Build::Nav::Settings s{};
    Utils::JSON::readProp(doc, data->navAgentRadius, s.agentRadius);
    Utils::JSON::readProp(doc, data->navAgentHeight, s.agentHeight);
    Utils::JSON::readProp(doc, data->navAgentClimb, s.agentClimb);
    Utils::JSON::readProp(doc, data->navMaxSlope, s.maxSlope);
    Utils::JSON::readProp(doc, data->navCellSize, s.cellSize);
    Utils::JSON::readProp(doc, data->navCellHeight, s.cellHeight);
    Utils::JSON::readProp(doc, data->navMinRegion, (int32_t)s.minRegion);
    Utils::JSON::readProp(doc, data->navMergeRegion, (int32_t)s.mergeRegion);
    Utils::JSON::readProp(doc, data->navMaxEdgeLen, s.maxEdgeLen);
    Utils::JSON::readProp(doc, data->navMaxEdgeError, s.maxEdgeError);
    Utils::JSON::readProp(doc, data->navLayers, 1u);
    Utils::JSON::readProp(doc, data->navDropLinkHeight, s.dropLinkHeight);
    Utils::JSON::readProp(doc, data->navAutoDropLinks, s.autoDropLinks);
    Utils::JSON::readProp(doc, data->navBoundsHalf, glm::vec3{0.0f});
    return data;
  }

  void build(Object &obj, Entry &entry, Build::SceneCtx &ctx)
  {
    // Build::NavMeshBuild::prepare() ran for this component a moment ago (writeObject calls it first)
    uint16_t assetIdx = 0xFFFF;
    float ownerPos[3]{0.0f, 0.0f, 0.0f};
    if(ctx.navMeshPending.entry == &entry) {
      assetIdx = ctx.navMeshPending.assetIdx > 0xFFFF ? 0xFFFF : (uint16_t)ctx.navMeshPending.assetIdx;
      for(int i = 0; i < 3; ++i) ownerPos[i] = ctx.navMeshPending.ownerPos[i];
    } else {
      Utils::Logger::log("Nav Mesh on '" + obj.name + "' was not baked (internal error)", Utils::Logger::LEVEL_ERROR);
    }
    ctx.navMeshPending = {};
    ctx.fileObj.write<uint16_t>(assetIdx); // 0xFFFF: no mesh (the bake failed)
    ctx.fileObj.write<uint8_t>(0);         // flags
    ctx.fileObj.write<uint8_t>(0);
    for(float f : ownerPos) ctx.fileObj.write<float>(f);
  }

  void draw(Object &obj, Entry &entry)
  {
    if(!ctx.project) return;
    Data &data = getData(entry);
    if(ImTable::start("Comp", &obj)) {
      ImTable::add("Name", entry.name);

      ImTable::addObjProp("Agent Radius", data.navAgentRadius);
      ImGui::SetItemTooltip("Walls stay this far from the mesh's edges: the radius of the largest body that uses it");
      ImTable::addObjProp("Agent Height", data.navAgentHeight);
      ImGui::SetItemTooltip("Less room than this under a ceiling is not walkable");
      ImTable::addObjProp("Agent Climb", data.navAgentClimb);
      ImGui::SetItemTooltip("A step up or down this high is walked; a higher one is a ledge");
      ImTable::addObjProp("Max Slope", data.navMaxSlope);
      ImGui::SetItemTooltip("Steepest walkable ground, in degrees");
      ImTable::addObjProp("Cell Size", data.navCellSize);
      ImGui::SetItemTooltip("Voxel size across: smaller follows walls closer, makes more polygons and bakes slower");
      ImTable::addObjProp("Cell Height", data.navCellHeight);
      ImGui::SetItemTooltip("Voxel size up");
      ImTable::addObjProp("Min Region", data.navMinRegion);
      ImGui::SetItemTooltip("Islands smaller than this many cells across are dropped (the tops of props)");
      ImTable::addObjProp("Merge Region", data.navMergeRegion);
      ImGui::SetItemTooltip("Regions smaller than this many cells across merge into a neighbour");
      ImTable::addObjProp("Max Edge Length", data.navMaxEdgeLen);
      ImGui::SetItemTooltip("Longer mesh edges are split (world units, 0 = never)");
      ImTable::addObjProp("Max Edge Error", data.navMaxEdgeError);
      ImGui::SetItemTooltip("How far a simplified edge may stray from the walls, in cells");

      const auto &layerNames = ctx.project->conf.collLayerNames;
      ImTable::addObjProp<uint32_t>("Layers", data.navLayers, [&layerNames](uint32_t *val) -> bool {
        std::string preview;
        for(int i = 0; i < 8; ++i) {
          if(!(*val & (1u << i))) continue;
          if(!preview.empty()) preview += "  |  ";
          preview += layerNames[i].empty() ? "??" : layerNames[i];
        }
        if(preview.empty()) preview = "<Nothing>";
        bool changed = false;
        if(ImGui::BeginCombo("##layers", preview.c_str())) {
          for(int i = 0; i < 8; ++i) {
            if(layerNames[i].empty()) continue;
            const bool selected = (*val & (1u << i)) != 0;
            auto label = std::string{selected ? ICON_MDI_CHECKBOX_MARKED " " : ICON_MDI_CHECKBOX_BLANK_OUTLINE " "}
                       + layerNames[i] + "##" + std::to_string(i);
            if(ImGui::Selectable(label.c_str(), selected, ImGuiSelectableFlags_NoAutoClosePopups)) {
              if(!selected) *val |= (1u << i); else *val &= ~(1u << i);
              changed = true;
            }
          }
          ImGui::EndCombo();
        }
        return changed;
      }, nullptr);
      ImGui::SetItemTooltip("Collision meshes and colliders that write any of these layers are baked (agents walk on WorldCollision)");

      ImTable::addObjProp("Drop Links", data.navAutoDropLinks);
      ImGui::SetItemTooltip("Add a Jump Down link where a ledge drops onto walkable ground");
      ImTable::addObjProp("Drop Link Height", data.navDropLinkHeight);
      ImGui::SetItemTooltip("The highest drop a Jump Down link is made for");
      ImTable::addObjProp("Bake Bounds", data.navBoundsHalf);
      ImGui::SetItemTooltip("Half size of the box baked around this object, per axis (0: no limit). Keeps a huge ground plane from making a huge mesh");
      ImTable::end();
    }

    bool inScene = false;
    Object &inst = instanceOf(obj, inScene);
    if(ImGui::Button(ICON_MDI_REFRESH " Bake")) bake(inst, entry, inScene);
    ImGui::SetItemTooltip("Bake the mesh now to look at it (the build bakes it again)");
    ImGui::SameLine();
    if(ImGui::Checkbox("Show", &data.show) && data.show && !data.bakeTried) bake(inst, entry, inScene);
    ImGui::SetItemTooltip("Draw the baked mesh in the viewports: walls and ledges yellow, inner edges blue, links by kind");

    ImGui::PushTextWrapPos(0.0f);
    if(!data.error.empty()) {
      ImGui::TextColored({1.0f, 0.35f, 0.3f, 1.0f}, "%s", data.error.c_str());
    } else if(data.baked) {
      ImGui::Text("%u polygons, %u vertices, %u links (%u drops)", data.stats.polyCount, data.stats.vertCount,
        data.stats.linkCount, data.stats.autoLinks);
      ImGui::TextDisabled("asset %u B + %u B at runtime, %.0f ms; from %u triangles: %u collision meshes, %u colliders%s",
        data.stats.bytes, data.stats.runtimeBytes, data.stats.bakeMs, data.stats.triCount, data.collMeshes, data.colliders,
        data.skippedMoving ? " (some moving ones left out)" : "");
    } else {
      ImGui::TextDisabled("Not baked yet: press Bake or Show.");
    }
    for(size_t i = 0; i < data.warnings.size() && i < 6; ++i) {
      ImGui::TextColored({1.0f, 0.8f, 0.25f, 1.0f}, "%s", data.warnings[i].c_str());
    }
    if(data.warnings.size() > 6) ImGui::TextDisabled("... %u more", (unsigned)(data.warnings.size() - 6));
    ImGui::PopTextWrapPos();
  }

  void draw3D(Object &obj, Entry &entry, Editor::Viewport3D &vp, SDL_GPUCommandBuffer*, SDL_GPURenderPass*)
  {
    Data &data = getData(entry);
    if(!data.show || !data.baked) return;
    auto &lines = *vp.getLines();
    const glm::vec3 lift{0.0f, 0.4f, 0.0f};
    const glm::vec3 off = data.offset + lift;
    const glm::vec4 wallColor{1.0f, 0.84f, 0.35f, 1.0f};
    const glm::vec4 innerColor{0.42f, 0.48f, 0.82f, 1.0f};
    auto room = [&](size_t count) { return lines.vertLines.size() + count * 8 <= LINE_VERT_BUDGET; };

    if(room(data.walls.size())) {
      for(const auto &e : data.walls) Utils::Mesh::addLine(lines, e.a + off, e.b + off, wallColor, 0.35f);
    }
    if(room(data.inner.size())) {
      for(const auto &e : data.inner) Utils::Mesh::addLine(lines, e.a + off, e.b + off, innerColor, 0.15f);
    }
    if(room(data.links.size() * 3)) {
      for(const auto &l : data.links) {
        const glm::vec4 col = l.kind == (uint8_t)PN::LinkKind::JumpDown ? glm::vec4{1.0f, 0.54f, 0.24f, 1.0f}
                            : l.kind == (uint8_t)PN::LinkKind::Climb ? glm::vec4{0.22f, 0.84f, 1.0f, 1.0f}
                            : glm::vec4{1.0f, 0.36f, 0.94f, 1.0f};
        const glm::vec3 a = l.a + off, b = l.b + off;
        const glm::vec3 mid = (a + b) * 0.5f + glm::vec3{0.0f, glm::length(b - a) * 0.25f + 2.0f, 0.0f};
        Utils::Mesh::addLine(lines, a, mid, col, 0.3f);
        Utils::Mesh::addLine(lines, mid, b, col, 0.3f);
        Utils::Mesh::addLine(lines, b, b + glm::vec3{0.0f, 3.0f, 0.0f}, col, 0.3f);
      }
    }
    (void)obj;
  }
}

namespace Build::NavMeshBuild
{
  Nav::Settings getSettings(Project::Object &obj, Project::Component::Entry &comp)
  {
    auto &d = *static_cast<Project::Component::NavMesh::Data*>(comp.data.get());
    Nav::Settings s{};
    s.agentRadius = d.navAgentRadius.resolve(obj.propOverrides);
    s.agentHeight = d.navAgentHeight.resolve(obj.propOverrides);
    s.agentClimb = d.navAgentClimb.resolve(obj.propOverrides);
    s.maxSlope = d.navMaxSlope.resolve(obj.propOverrides);
    s.cellSize = d.navCellSize.resolve(obj.propOverrides);
    s.cellHeight = d.navCellHeight.resolve(obj.propOverrides);
    s.minRegion = d.navMinRegion.resolve(obj.propOverrides);
    s.mergeRegion = d.navMergeRegion.resolve(obj.propOverrides);
    s.maxEdgeLen = d.navMaxEdgeLen.resolve(obj.propOverrides);
    s.maxEdgeError = d.navMaxEdgeError.resolve(obj.propOverrides);
    s.dropLinkHeight = d.navDropLinkHeight.resolve(obj.propOverrides);
    s.autoDropLinks = d.navAutoDropLinks.resolve(obj.propOverrides);
    s.boundsHalf = d.navBoundsHalf.resolve(obj.propOverrides);
    return s;
  }

  uint32_t getLayers(Project::Object &obj, Project::Component::Entry &comp)
  {
    auto &d = *static_cast<Project::Component::NavMesh::Data*>(comp.data.get());
    return d.navLayers.resolve(obj.propOverrides);
  }
}
