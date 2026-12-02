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
#include "scene/scene.h"
#include "scene/sceneManager.h"
#include "debug/perfLog.h"
#include <vector>

// ---- culling prototype (perf/n1-eval) -----------------------------------------------------------------------
// A static model is one rspq block today: everything in it goes to the RSP every frame, on screen or not.
// Here a model with several parts also gets one block per part and a bounding box per part (from its vertices),
// plus one block per material, so the parts outside the view can be left out. tiny3d's importer makes a part
// from up to 70 vertices of neighbouring triangles, so a part is a small patch of the level.
namespace P64::Renderer::CullProto
{
  struct Part { int16_t min[3]; int16_t max[3]; rspq_block_t* block; };
  struct Obj { rspq_block_t* matBegin; rspq_block_t* matEnd; uint16_t first; uint16_t count; };
  struct ModelData
  {
    T3DModel* model{};
    uint32_t refs{};
    std::vector<Obj> objects{};
    std::vector<Part> parts{};
  };
  std::vector<ModelData*> models{};

  constexpr uint32_t MIN_PARTS = 4; // smaller models are culled whole (bounding sphere)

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

  // every part must be a vertex load of its own that draws its own triangles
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
    return partCount >= MIN_PARTS;
  }

  ModelData* acquire(T3DModel* model)
  {
    for(auto* m : models) {
      if(m->model == model) { ++m->refs; return m; }
    }
    if(!canSplit(model)) return nullptr;

    auto* m = new ModelData();
    m->model = model;
    m->refs = 1;
    auto it = t3d_model_iter_create(model, T3D_CHUNK_TYPE_OBJECT);
    while(t3d_model_iter_next(&it)) {
      Obj o{};
      o.first = (uint16_t)m->parts.size();
      o.count = it.object->numParts;
      auto* mat = (P64::Renderer::Material*)it.object->material;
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
    models.push_back(m);
    return m;
  }

  void release(ModelData* m)
  {
    if(!m || --m->refs > 0) return;
    for(auto &o : m->objects) {
      rspq_block_free(o.matBegin);
      if(o.matEnd) rspq_block_free(o.matEnd);
    }
    for(auto &part : m->parts) rspq_block_free(part.block);
    std::erase(models, m);
    delete m;
  }

  // the view frustum (render units, world space) in the model's vertex space, for an object with a uniform scale
  T3DFrustum frustumInModelSpace(const P64::Object &obj, float vertexScale)
  {
    const float renderScale = P64::Renderer::getRenderScale();
    const float s = obj.scale.x * (vertexScale * renderScale);
    const fm_vec3_t t = obj.pos * renderScale;
    fm_quat_t invRot;
    fm_quat_inverse(&invRot, &obj.rot);
    const bool hasRot = fabsf(obj.rot.w) < 0.99999f;

    T3DFrustum fr = t3d_viewport_get()->viewFrustum;
    for(auto &pl : fr.planes) {
      fm_vec3_t n{{pl.v[0], pl.v[1], pl.v[2]}};
      pl.v[3] += fm_vec3_dot(&n, &t);
      if(hasRot) n = invRot * n;
      pl.v[0] = n.x * s; pl.v[1] = n.y * s; pl.v[2] = n.z * s;
    }
    return fr;
  }

  // false: the whole model is outside the view (bounding sphere of its box, grown by 'grow' for animated models)
  bool sphereVisible(const P64::Object &obj, const T3DModel* model, float vertexScale, float grow)
  {
    const float renderScale = P64::Renderer::getRenderScale();
    const float s = obj.scale.x * (vertexScale * renderScale);
    fm_vec3_t c{{
      (float)(model->aabbMin[0] + model->aabbMax[0]) * 0.5f,
      (float)(model->aabbMin[1] + model->aabbMax[1]) * 0.5f,
      (float)(model->aabbMin[2] + model->aabbMax[2]) * 0.5f,
    }};
    const fm_vec3_t h{{
      (float)(model->aabbMax[0] - model->aabbMin[0]) * 0.5f,
      (float)(model->aabbMax[1] - model->aabbMin[1]) * 0.5f,
      (float)(model->aabbMax[2] - model->aabbMin[2]) * 0.5f,
    }};
    const float maxScale = fmaxf(fmaxf(fabsf(obj.scale.x), fabsf(obj.scale.y)), fabsf(obj.scale.z)) * (vertexScale * renderScale);
    const float radius = sqrtf(fm_vec3_dot(&h, &h)) * maxScale * grow;
    c = obj.rot * (c * s) + obj.pos * renderScale;
    return t3d_frustum_vs_sphere(&t3d_viewport_get()->viewFrustum, &c, radius);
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
      Renderer::CullProto::release((Renderer::CullProto::ModelData*)data->cullData);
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

    // culling prototype: whole static models only (no per-mesh filter, no BVH culling of their own)
    if(!separate) data->cullData = Renderer::CullProto::acquire(data->model);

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
      if(data->model->userBlock)return; // already recorded the model
      recordWholeModel(data->model);
    }
  }

  void Model::draw(Object &obj, Model* data, float deltaTime)
  {
    using namespace Debug;
    if((PerfLog::cullMode & PerfLog::CULL_OBJECTS) && !data->cullData
      && !Renderer::CullProto::sphereVisible(obj, data->model, data->vertexScale, 1.0f)) {
      PerfLog::culledModels += 1;
      return;
    }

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
        auto *cull = (Renderer::CullProto::ModelData*)data->cullData;
        if(cull && (PerfLog::cullMode & PerfLog::CULL_PARTS)) {
          const T3DFrustum frustum = Renderer::CullProto::frustumInModelSpace(obj, data->vertexScale);
          const bool testView = !(PerfLog::cullMode & PerfLog::SPLIT_ALL);
          bool anyMat = false;
          for(const auto &co : cull->objects) {
            bool matSet = (PerfLog::cullMode & PerfLog::MAT_ONCE) && anyMat;
            for(uint32_t p = co.first; p < (uint32_t)co.first + co.count; ++p) {
              const auto &part = cull->parts[p];
              if(testView && !t3d_frustum_vs_aabb_s16(&frustum, part.min, part.max)) { PerfLog::culledParts += 1; continue; }
              if(!matSet) { rspq_block_run(co.matBegin); matSet = true; anyMat = true; }
              rspq_block_run(part.block);
              PerfLog::drawnParts += 1;
            }
            if(matSet && co.matEnd) rspq_block_run(co.matEnd);
          }
        } else {
          rspq_block_run(data->model->userBlock);
        }
      } else{
        drawNoCullFilter(data);
      }
    }

    material.end();
    if(data->layerRef)DrawLayer::useDefault();
  }
}
