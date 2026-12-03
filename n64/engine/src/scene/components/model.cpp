/**
* @copyright 2025 - Max Bebök
* @license MIT
*/
#include "assets/assetManager.h"
#include "scene/object.h"
#include "scene/components/model.h"
#include "assets/assetManager.h"
#include <t3d/t3dmodel.h>

#include "../../renderer/bigtex/bigtex.h"
#include "lib/logger.h"
#include "renderer/material.h"
#include "renderer/renderScale.h"
#include "renderer/culling.h"
#include "scene/scene.h"
#include "scene/sceneManager.h"
#include <vector>

// View culling of static models (renderer/culling.h). A static model used to be one recorded block: all of it went to
// the RSP every frame, which transformed and lit every vertex before it found out a triangle was off screen. Now a
// model outside the view is not drawn at all, and a model of several parts gets a block per part with a box per part
// (from its vertices) and a block per material, so the parts outside the view are left out and a material none of whose
// parts is in view is not set up. The importer cuts a mesh into parts of up to 70 vertices; it orders a static mesh's
// triangles by position first, so a part's box is compact.
namespace
{
  struct Part { int16_t min[3]; int16_t max[3]; rspq_block_t* block; };
  struct PartObject { rspq_block_t* matBegin; rspq_block_t* matEnd; uint16_t first; uint16_t count; };
  struct ModelParts
  {
    T3DModel* model{};
    uint32_t refs{};
    std::vector<PartObject> objects{};
    std::vector<Part> parts{};
  };
  std::vector<ModelParts*> partModels{};

  uint8_t* align8(void* ptr) { return (uint8_t*)(((uintptr_t)ptr + 7) & ~(uintptr_t)7); }

  // one part, as t3d_model_draw_object() draws it (static meshes: no bone matrix)
  void drawPart(const T3DObjectPart* part)
  {
    t3d_vert_load(part->vert, part->vertDestOffset, part->vertLoadCount);
    bool didSync = false;
    for(int i = 0; i < part->numIndices; i += 3) {
      t3d_tri_draw(part->indices[i], part->indices[i+1], part->indices[i+2]);
    }
    if(part->idxSeqCount != 0) {
      t3d_tri_draw_unindexed(part->idxSeqBase, part->idxSeqCount);
      didSync = true;
    }
    uint8_t* idxPtrBase = align8(part->indices + part->numIndices);
    if(part->numStripIndices[0] != 0) {
      didSync = false;
      for(int st = 0; st < 4; ++st) {
        const bool isLastStrip = st == 3 || part->numStripIndices[st+1] == 0;
        if(isLastStrip) {
          t3d_tri_draw_strip_and_sync((int16_t*)idxPtrBase, part->numStripIndices[st]);
          didSync = true;
          break;
        }
        t3d_tri_draw_strip((int16_t*)idxPtrBase, part->numStripIndices[st]);
        idxPtrBase = align8(idxPtrBase + part->numStripIndices[st] * 2);
      }
    }
    if(!didSync) t3d_tri_sync();
  }

  // a model is drawn part by part when it has enough parts, each a vertex load of its own that draws its own triangles
  bool canSplit(T3DModel* model)
  {
    uint32_t partCount = 0;
    auto it = t3d_model_iter_create(model, T3D_CHUNK_TYPE_OBJECT);
    while(t3d_model_iter_next(&it)) {
      for(uint32_t p = 0; p < it.object->numParts; ++p) {
        const auto &part = it.object->parts[p];
        const bool draws = part.numIndices != 0 || part.numStripIndices[0] != 0 || part.idxSeqCount != 0;
        if(part.vertDestOffset != 0 || !draws || part.vertLoadCount == 0) return false;
        ++partCount;
      }
    }
    return partCount >= P64::Renderer::Culling::MIN_PARTS;
  }

  ModelParts* acquireParts(T3DModel* model)
  {
    for(auto* m : partModels) {
      if(m->model == model) { ++m->refs; return m; }
    }
    if(!canSplit(model)) return nullptr;

    auto* m = new ModelParts();
    m->model = model;
    m->refs = 1;
    auto it = t3d_model_iter_create(model, T3D_CHUNK_TYPE_OBJECT);
    while(t3d_model_iter_next(&it)) {
      PartObject o{};
      o.first = (uint16_t)m->parts.size();
      o.count = it.object->numParts;
      auto* mat = (P64::Renderer::Material*)it.object->material;
      // a fresh state per object: with parts left out, a block cannot rely on what the one before it set
      P64::Renderer::MaterialState state{};
      rspq_block_begin();
        mat->begin(state);
      o.matBegin = rspq_block_end();
      if(mat->sets(P64::Renderer::Material::FLAG_T3D_VERT_FX | P64::Renderer::Material::FLAG_T3D_ZOFFSET
                 | P64::Renderer::Material::FLAG_OVERRIDE)) {
        rspq_block_begin();
          mat->end(state);
        o.matEnd = rspq_block_end();
      }
      for(uint32_t p = 0; p < it.object->numParts; ++p) {
        const T3DObjectPart* part = &it.object->parts[p];
        Part cp{};
        cp.min[0] = cp.min[1] = cp.min[2] = 32767;
        cp.max[0] = cp.max[1] = cp.max[2] = -32768;
        for(uint32_t v = 0; v < part->vertLoadCount; ++v) {
          const int16_t* pos = t3d_vertbuffer_get_pos(part->vert, (int)v);
          for(int a = 0; a < 3; ++a) {
            if(pos[a] < cp.min[a]) cp.min[a] = pos[a];
            if(pos[a] > cp.max[a]) cp.max[a] = pos[a];
          }
        }
        rspq_block_begin();
          drawPart(part);
        cp.block = rspq_block_end();
        m->parts.push_back(cp);
      }
      m->objects.push_back(o);
    }
    partModels.push_back(m);
    return m;
  }

  void releaseParts(ModelParts* m)
  {
    if(!m || --m->refs > 0) return;
    for(auto &o : m->objects) {
      rspq_block_free(o.matBegin);
      if(o.matEnd) rspq_block_free(o.matEnd);
    }
    for(auto &part : m->parts) rspq_block_free(part.block);
    std::erase(partModels, m);
    delete m;
  }

  // the parts in view, each object's material set up before its first part that is drawn
  void drawParts(const P64::Object &obj, float vertexScale, const ModelParts &m)
  {
    const T3DFrustum frustum = P64::Renderer::Culling::frustumInModelSpace(obj, vertexScale);
    for(const auto &o : m.objects) {
      bool matSet = false;
      for(uint32_t p = o.first; p < (uint32_t)o.first + o.count; ++p) {
        const auto &part = m.parts[p];
        if(!t3d_frustum_vs_aabb_s16(&frustum, part.min, part.max)) continue;
        if(!matSet) { rspq_block_run(o.matBegin); matSet = true; }
        rspq_block_run(part.block);
      }
      if(matSet && o.matEnd) rspq_block_run(o.matEnd);
    }
  }
}

namespace
{
  struct InitData
  {
    uint16_t assetIdx;
    uint8_t flags;
    uint8_t meshIdxCount;
    uint32_t layerRef;
    uint8_t meshIndices[];

    // Followed by: (after 4byte align)
    P64::Renderer::MaterialInstance* getMatInstance()
    {
      auto matInst = (uint32_t)meshIndices + meshIdxCount;
      matInst = (matInst + 3) & ~0b11;
      return (P64::Renderer::MaterialInstance*)matInst;
    }
  };

  void recordWholeModel(T3DModel *model)
  {
    rspq_block_begin();
    P64::Renderer::MaterialState state{};

    T3DModelIter it = t3d_model_iter_create(model, T3D_CHUNK_TYPE_OBJECT);
    while(t3d_model_iter_next(&it))
    {
      //P64::Log::info("Object: %s", it.object->name);
      auto *mat = (P64::Renderer::Material*)it.object->material;
      assert(mat);
      mat->begin(state);
      t3d_model_draw_object(it.object, nullptr);
      mat->end(state);
    }

    model->userBlock = rspq_block_end();
  }

  void drawNoCullFilter(P64::Comp::Model* data)
  {
    for(uint8_t i = 0; i < data->meshIdxCount; ++i) {
      auto mesh = t3d_model_get_object_by_index(data->model, data->meshIndices[i]);
      rspq_block_run(mesh->userBlock);
    }
  }

  void drawCullFilter(P64::Comp::Model* data)
  {
    for(uint8_t i = 0; i < data->meshIdxCount; ++i) {
      auto mesh = t3d_model_get_object_by_index(data->model, data->meshIndices[i]);
      if(mesh->isVisible) {
        rspq_block_run(mesh->userBlock);
        mesh->isVisible = false;
      }
    }
  }

  void drawCullNoFilter(P64::Comp::Model* data)
  {
    auto it = t3d_model_iter_create(data->model, T3D_CHUNK_TYPE_OBJECT);
    while(t3d_model_iter_next(&it)) {
      if(it.object->isVisible) {
        rspq_block_run(it.object->userBlock);
        it.object->isVisible = false;
      }
    }
  }
}

namespace P64::Comp
{
  uint32_t Model::getAllocSize(uint16_t* initData)
  {
    auto mat = ((InitData*)initData)->getMatInstance();
    uint32_t size = sizeof(Model) + (sizeof(uint8_t) * ((InitData*)initData)->meshIdxCount);
    size = (size + 3) & ~0b11; // round up to 4 byte align for the material instance
    size += mat->dataSize;
    return size;
  }

  void Model::initDelete([[maybe_unused]] Object& obj, Model* data, void* initData_)
  {
    auto *initData = (InitData*)initData_;
    if (initData == nullptr) {
      data->getMatInstance().~MaterialInstance();
      releaseParts((ModelParts*)data->cullParts);
      AssetManager::release(data->assetIdx);
      data->~Model();
      return;
    }

    new(data) Model();

    data->assetIdx = initData->assetIdx;
    data->model = (T3DModel*)AssetManager::acquire(initData->assetIdx);
    assert(data->model != nullptr);
    data->vertexScale = AssetManager::getVertexScale(initData->assetIdx);
    data->layerRef = initData->layerRef;
    data->flags = initData->flags;

    data->meshIdxCount = initData->meshIdxCount;
    for(uint8_t i = 0; i < initData->meshIdxCount; ++i) {
      data->meshIndices[i] = initData->meshIndices[i];
    }

    auto matInstanceInit = initData->getMatInstance();
    auto &matInstance = data->getMatInstance();

    // struct has move/copy removed for safety and to avoid accidental copies.
    // but we still need to memcpy here, the warning is wrong anyways as it's still a trivial type
    #pragma GCC diagnostic push
    #pragma GCC diagnostic ignored "-Wclass-memaccess"
      memcpy(&matInstance, matInstanceInit, matInstanceInit->dataSize);
    #pragma GCC diagnostic pop

    matInstance.init();

    bool isBigTex = SceneManager::getCurrent().getConf().pipeline == SceneConf::Pipeline::BIG_TEX_256;
    bool separate = (data->flags & FLAG_CULLING) || (data->meshIdxCount != 0);

    if(isBigTex && DrawLayer::resolve3D(data->layerRef) == 0) {
      Renderer::BigTex::patchT3DM(*data->model);
      return;
    }

    if(separate)
    {
      auto it = t3d_model_iter_create(data->model, T3D_CHUNK_TYPE_OBJECT);
      while(t3d_model_iter_next(&it)) {
        if(it.object->userBlock)return; // already recorded the model
        rspq_block_begin();
          Renderer::MaterialState state{};
          auto *mat = (Renderer::Material*)it.object->material;
          mat->begin(state);
          t3d_model_draw_object(it.object, nullptr);
          mat->end(state);

        it.object->userBlock = rspq_block_end();
      }
      //t3d_state_set_vertex_fx(T3D_VERTEX_FX_NONE, 0,0);
    } else {
#if P64_CULL_STATIC
      // drawn part by part when it has enough parts (then the whole-model block is not needed)
      data->cullParts = acquireParts(data->model);
      if(data->cullParts) return;
#endif
      if(data->model->userBlock)return; // already recorded the model
      recordWholeModel(data->model);
    }
  }

  void Model::draw(Object &obj, Model* data, float deltaTime)
  {
#if P64_CULL_STATIC
    // outside the view (near to far plane): nothing of it is sent to the RSP, not even its matrix
    if(!Renderer::Culling::sphereVisible(obj, data->model, data->vertexScale)) return;
#endif
    auto mat = data->matFP.getNext();
    Renderer::fillModelMatrixFP(mat, obj.scale, obj.rot, obj.pos, data->vertexScale);

    if(data->layerRef)data->layerRef = DrawLayer::use3D(data->layerRef);
    auto &material = data->getMatInstance();

    material.begin(obj);

    t3d_matrix_set(mat, true);

    //debugf("[%d] data->meshIdxCount: %u separate: %d\n", obj.id, data->meshIdxCount, separate);

    if (data->flags & FLAG_CULLING) {
      auto frustum = t3d_viewport_get()->viewFrustum;
      // map the world-space frustum into the model's vertex space // @TODO: handle non-uniform scale
      t3d_frustum_scale(&frustum, obj.scale.x * (data->vertexScale * Renderer::getRenderScale()));

      const T3DBvh *bvh = t3d_model_bvh_get(data->model); assert(bvh);
      t3d_model_bvh_query_frustum(bvh, &frustum);

      if(data->meshIdxCount > 0) {
        drawCullFilter(data);
      } else {
        drawCullNoFilter(data);
      }
    } else {
      if(data->meshIdxCount == 0) {
        if(data->cullParts) drawParts(obj, data->vertexScale, *(ModelParts*)data->cullParts);
        else rspq_block_run(data->model->userBlock);
      } else{
        drawNoCullFilter(data);
      }
    }

    material.end();
    if(data->layerRef)DrawLayer::useDefault();
  }
}
