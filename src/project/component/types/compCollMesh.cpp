/**
* @copyright 2025 - Max Bebök
* @license MIT
*/
#include "../components.h"
#include "../../../context.h"
#include "../../../editor/imgui/helper.h"
#include "../../../utils/json.h"
#include "../../../utils/jsonBuilder.h"
#include "../../../utils/binaryFile.h"
#include "../../../utils/logger.h"
#include "../../assetManager.h"
#include "../../../editor/pages/parts/viewport3D.h"
#include "../../../renderer/scene.h"
#include "../../../utils/meshGen.h"
#include "../../../shader/defines.h"

#define GLM_ENABLE_EXPERIMENTAL
#include "../../../build/projectBuilder.h"
#include "../shared/meshFilter.h"
#include "glm/gtx/matrix_decompose.hpp"

namespace Project::Component::CollMesh
{
  struct Data
  {
    PROP_U64(modelUUID);
    Shared::MeshFilter filter{};
    Renderer::Object obj3D{};
    Utils::AABB aabb{};
    PROP_U32(maskRead);
    PROP_U32(maskWrite);
  };

  std::shared_ptr<void> init(Object &obj) {
    auto data = std::make_shared<Data>();
    return data;
  }

  nlohmann::json serialize(const Entry &entry) {
    Data &data = *static_cast<Data*>(entry.data.get());
    return Utils::JSON::Builder{}
      .set(data.modelUUID)
      .set(data.filter.meshFilter)
      .set(data.maskRead)
      .set(data.maskWrite)
      .doc;
  }

  std::shared_ptr<void> deserialize(nlohmann::json &doc) {
    auto data = std::make_shared<Data>();
    Utils::JSON::readProp(doc, data->modelUUID);
    Utils::JSON::readProp(doc, data->filter.meshFilter);
    Utils::JSON::readProp(doc, data->maskRead, 0x00u);
    Utils::JSON::readProp(doc, data->maskWrite, 0x00u);
    return data;
  }

  void build(Object& obj, Entry &entry, Build::SceneCtx &ctx)
  {
    Data &data = *static_cast<Data*>(entry.data.get());

    auto modelUUID = data.modelUUID.resolve(obj.propOverrides);
    auto t3dm = ctx.project->getAssets().getEntryByUUID(modelUUID);
    if(!t3dm) {
      throw std::runtime_error("Component Model: Model UUID not found: " + std::to_string(entry.uuid));
    }

    uint16_t id = 0xDEAD;
    uint8_t flags = 0;

    // we need a part of a collision mesh, by default (and for perf. reasons)
    // the entire mesh is converted by default.
    // generate a unique file for that instance (and do so via a hash to allow sharing)
    auto meshes = data.filter.filterT3DM(t3dm->model.t3dm.modelsNoMat, obj, false);
    if(meshes.empty()) { // take all by default
      for(uint32_t i=0; i<t3dm->model.t3dm.modelsNoMat.size(); ++i) {
        meshes.push_back(i);
      }
    }

    if(meshes.empty())
    {
      throw std::runtime_error("Component Model: No meshes selected for collision!");
    }

    flags |= 1;
    modelUUID = t3dm->getId();
    char* meshIdxData = (char*)meshes.data();
    modelUUID ^= Utils::Hash::crc64(std::string_view{meshIdxData, meshes.size() * sizeof(uint32_t)});

    auto res = ctx.assetUUIDToIdx.find(modelUUID);
    if (res == ctx.assetUUIDToIdx.end())
    {
      std::unordered_set<std::string> meshNames{};
      for(auto meshIdx : meshes) {
        meshNames.insert(t3dm->model.t3dm.modelsNoMat[meshIdx].name);
      }

      Build::buildT3DCollision(*ctx.project, ctx, meshNames, t3dm->getId(), modelUUID);
    }

    res = ctx.assetUUIDToIdx.find(modelUUID);
    if (res == ctx.assetUUIDToIdx.end()) {
      Utils::Logger::log("Component Model: Model UUID not found: " + std::to_string(entry.uuid), Utils::Logger::LEVEL_ERROR);
    } else {
      id = res->second;
    }

    ctx.fileObj.write<uint16_t>(id);
    ctx.fileObj.write<uint8_t>(flags);
    ctx.fileObj.write<uint8_t>(data.maskRead.resolve(obj.propOverrides));
    ctx.fileObj.write<uint8_t>(data.maskWrite.resolve(obj.propOverrides));

  }

  void draw(Object &obj, Entry &entry)
  {
    Data &data = *static_cast<Data*>(entry.data.get());

    auto &assets = ctx.project->getAssets();
    auto &modelList = assets.getTypeEntries(FileType::MODEL_3D);

    if (ImTable::start("Comp", &obj)) {
      ImTable::add("Name", entry.name);

      const auto& layerNames = ctx.project->conf.collLayerNames;
      auto maskLambda = [&layerNames](const char* id) {
        return [&layerNames, id](uint32_t *val) -> bool {
          std::string preview;
          for (int i = 0; i < 8; ++i) {
            if (*val & (1u << i)) {
              if (!preview.empty()) preview += "  |  ";
              preview += layerNames[i].empty() ? "??" : layerNames[i];
            }
          }
          bool isEmpty = preview.empty();
          if (isEmpty) {
            preview = "<Nothing>";
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
          }
          bool changed = false;
          bool open = ImGui::BeginCombo(id, preview.c_str());
          if (isEmpty) ImGui::PopStyleColor();
          if (open) {
            for (int i = 0; i < 8; ++i) {
              if (layerNames[i].empty()) continue;
              bool selected = (*val & (1u << i)) != 0;
              auto label = std::string{selected ? ICON_MDI_CHECKBOX_MARKED " " : ICON_MDI_CHECKBOX_BLANK_OUTLINE " "}
                         + layerNames[i] + "##" + std::to_string(i);
              if (ImGui::Selectable(label.c_str(), selected, ImGuiSelectableFlags_NoAutoClosePopups)) {
                if (!selected) *val |= (1u << i); else *val &= ~(1u << i);
                changed = true;
              }
            }
            ImGui::EndCombo();
          }
          return changed;
        };
      };
      ImTable::addObjProp<uint32_t>("Reacts to",   data.maskRead,  maskLambda("##mr"), nullptr);
      ImTable::addObjProp<uint32_t>("Is Affecting", data.maskWrite, maskLambda("##mw"), nullptr);

      ImTable::addObjProp<uint64_t>("Model", data.modelUUID, [&](uint64_t *val) -> bool {
        int idx = (int)modelList.size();
        for (int i = 0; i < (int)modelList.size(); ++i) {
          if (modelList[i].getUUID() == *val) { idx = i; break; }
        }
        auto getter = [](void*, int i) -> const char* {
          auto &list = ctx.project->getAssets().getTypeEntries(FileType::MODEL_3D);
          if (i < 0 || i >= (int)list.size()) return "<Select Model>";
          return list[i].name.c_str();
        };
        bool changed = ImGui::Combo("##UUID", &idx, getter, nullptr, (int)modelList.size() + 1);
        if (changed) {
          data.obj3D.removeMesh();
          if (idx < (int)modelList.size())
            *val = modelList[idx].getUUID();
        }
        return changed;
      }, nullptr);

      uint64_t effectiveModelUUID = data.modelUUID.resolve(obj.propOverrides);
      const AssetManagerEntry* selModel = nullptr;
      for (int i = 0; i < (int)modelList.size(); ++i) {
        if (modelList[i].getUUID() == effectiveModelUUID) { selModel = &modelList[i]; break; }
      }

      ImTable::end();

      if(selModel && ImGui::CollapsingSubHeader("Mesh Filter", ImGuiTreeNodeFlags_DefaultOpen) && ImTable::start("Filter", &obj))
      {
        bool changed = ImTable::addObjProp("Filter", data.filter.meshFilter);

        if(changed || data.filter.cache.empty()) {
          data.filter.filterT3DM(selModel->model.t3dm.modelsNoMat, obj, false);
        }

        for(auto idx : data.filter.cache) {
          ImGui::Text("%s@%s",
            selModel->model.t3dm.modelsNoMat[idx].name.c_str(),
            selModel->model.t3dm.modelsNoMat[idx].materialName.c_str()
          );
        }

        ImTable::end();
      }
    }
  }

  void draw3D(Object& obj, Entry &entry, Editor::Viewport3D &vp, SDL_GPUCommandBuffer* cmdBuff, SDL_GPURenderPass* pass)
  {
    Data &data = *static_cast<Data*>(entry.data.get());
    if (!data.obj3D.isMeshLoaded()) {
      auto asset = ctx.project->getAssets().getEntryByUUID(data.modelUUID.resolve(obj.propOverrides));
      if (asset && asset->meshColl3D) {
        if (!asset->meshColl3D->isLoaded()) {
          asset->meshColl3D->recreate(*ctx.scene);
        }
        data.aabb = asset->meshColl3D->getAABB();
        data.obj3D.setMesh(asset->meshColl3D);
      }
    }

    data.obj3D.setObjectID(obj.uuid);
    //data.obj3D.setPos(obj.pos);

    auto asset = ctx.project->getAssets().getEntryByUUID(data.modelUUID.value);
    if (!asset || !asset->meshColl3D) {
      return;
    }

    data.obj3D.uniform.modelMat = makeModelMatrix(obj, 1.0f / asset->model.autoBaseScale);
    auto &meshes = data.filter.filterT3DM(asset->model.t3dm.modelsNoMat, obj, false);

    data.obj3D.draw(pass, cmdBuff, {
      .partsIndices = meshes,
      .model = &asset->model,
      .obj = obj,
      .isCollision = true
    });

    bool isSelected = ctx.isObjectSelected(obj.uuid);
    if (isSelected)
    {
      auto center = obj.pos.resolve(obj.propOverrides) + (data.aabb.getCenter() * obj.scale.resolve(obj.propOverrides));
      auto halfExt = data.aabb.getHalfExtend() * obj.scale.resolve(obj.propOverrides);

      glm::u8vec4 aabbCol = ctx.prefs.meshLineColor;
      if (isSelected) {
        aabbCol = ctx.prefs.meshLineColorSelected;
      }

      auto rot = obj.rot.resolve(obj.propOverrides);
      Utils::Mesh::addLineBox(*vp.getLines(), center, halfExt, aabbCol, rot, ctx.prefs.meshLineThickness);
      Utils::Mesh::addLineBox(*vp.getLines(), center, halfExt + 0.002f, aabbCol, rot, ctx.prefs.meshLineThickness);
    }
  }

  Utils::AABB getAABB(Object &obj, Entry &entry) {
    Data &data = *static_cast<Data*>(entry.data.get());
    return data.aabb;
  }
  uint64_t getModelUUID(const Entry &entry) {
    return static_cast<const Data*>(entry.data.get())->modelUUID.value;
  }

  // Fork: navigation meshes. The same model and meshes build() turns into the collision asset.
  NavSource getNavSource(Project &project, Object &obj, Entry &entry)
  {
    NavSource out{};
    Data &data = *static_cast<Data*>(entry.data.get());
    auto t3dm = project.getAssets().getEntryByUUID(data.modelUUID.resolve(obj.propOverrides));
    if(!t3dm) return out;
    auto meshes = data.filter.filterT3DM(t3dm->model.t3dm.modelsNoMat, obj, false);
    if(meshes.empty()) {
      for(uint32_t i = 0; i < t3dm->model.t3dm.modelsNoMat.size(); ++i) meshes.push_back(i);
    }
    for(auto idx : meshes) out.meshNames.push_back(t3dm->model.t3dm.modelsNoMat[idx].name);
    out.gltfPath = t3dm->path;
    out.maskWrite = data.maskWrite.resolve(obj.propOverrides);
    out.valid = !out.meshNames.empty();
    return out;
  }

}
