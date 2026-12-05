/**
* @copyright 2026 - Full-Frontal fork
* @license MIT
*/
// Fork: navigation meshes, see scene/components/navMesh.h.
#include "scene/components/navMesh.h"
#include "assets/assetManager.h"
#include "scene/object.h"

#include <cmath>
#include <cstdlib>
#include <new>

namespace
{
  // the records the editor writes (src/project/component/types/compNav*.cpp)
  struct NavMeshInit
  {
    uint16_t assetIdx;   // 0xFFFF: no mesh (the bake failed)
    uint8_t flags;
    uint8_t pad;
    float ownerPos[3];   // the position the build wrote for the object
  };

  struct NavLinkInit
  {
    uint8_t kind;
    uint8_t flags;       // 1: starts open, 2: both ways
    uint8_t userMask;
    uint8_t pad;
  };

  struct NavObstacleInit
  {
    fm_vec3_t halfExtend;
    fm_vec3_t offset;
  };

  constexpr uint32_t MAX_ASSET_BYTES = 4u << 20;

  bool sameQuat(const fm_quat_t &a, const fm_quat_t &b)
  {
    return a.x == b.x && a.y == b.y && a.z == b.z && a.w == b.w;
  }
}

namespace P64::Comp
{
  // ── Nav Mesh ───────────────────────────────────────────────────────────────────────────────────

  void NavMesh::initDelete(Object& obj, NavMesh* data, uint16_t* initData_)
  {
    if(!initData_) {
      if(data->registered) Nav::unregisterMesh(&data->mesh);
      if(data->scratch) free(data->scratch);
      if(data->assetIdx != 0xFFFF) AssetManager::release(data->assetIdx);
      data->~NavMesh();
      return;
    }

    new(data) NavMesh();
    const auto* init = reinterpret_cast<const NavMeshInit*>(initData_);
    data->bakedOwnerPos = fm_vec3_t{{init->ownerPos[0], init->ownerPos[1], init->ownerPos[2]}};
    data->mesh.ownerId = obj.id;
    if(init->assetIdx == 0xFFFF) {
      debugf("[Nav] Nav Mesh on object %u has no mesh: its bake failed (see the build log)\n", (unsigned)obj.id);
      return;
    }

    data->assetIdx = init->assetIdx;
    const void* raw = AssetManager::acquire(init->assetIdx);
    if(!raw) return;
    const auto* hdr = static_cast<const Nav::Header*>(raw);
    const uint32_t size = hdr->magic == Nav::MAGIC ? Nav::align4(hdr->offGridRefs + hdr->gridRefCount * 2u) : 0u;
    Nav::MeshView view{};
    if(size == 0 || size > MAX_ASSET_BYTES || !Nav::parse(raw, size, view)) {
      debugf("[Nav] Nav Mesh on object %u: its asset does not read, rebuild with the current editor\n", (unsigned)obj.id);
      return;
    }
    const uint32_t bytes = Nav::MeshState::scratchBytes(view);
    data->scratch = malloc(bytes > 4 ? bytes : 4);
    if(!data->scratch) return;
    data->mesh.state.init(view, data->scratch);
    data->lastPos = obj.pos;
    data->mesh.state.offset = Nav::toNav(obj.pos - data->bakedOwnerPos);
    data->valid = true;
    debugf("[Nav] mesh of object %u: %u polygons, %u links, %lu + %lu bytes\n", (unsigned)obj.id,
      (unsigned)view.hdr->polyCount, (unsigned)view.hdr->linkCount, (unsigned long)size, (unsigned long)bytes);
  }

  void NavMesh::onEnable([[maybe_unused]] Object& obj, NavMesh* data)
  {
    // also called when only the visibility of an enabled object changes: register once
    if(!data->valid || data->registered) return;
    Nav::registerMesh(&data->mesh);
    data->registered = true;
  }

  void NavMesh::onDisable([[maybe_unused]] Object& obj, NavMesh* data)
  {
    if(!data->registered) return;
    Nav::unregisterMesh(&data->mesh);
    data->registered = false;
  }

  void NavMesh::update(Object& obj, NavMesh* data, [[maybe_unused]] float deltaTime)
  {
    // the mesh moves with its object (it never turns or scales with it)
    if(!data->valid || obj.pos == data->lastPos) return;
    data->lastPos = obj.pos;
    data->mesh.state.offset = Nav::toNav(obj.pos - data->bakedOwnerPos);
  }

  // ── Nav Link ───────────────────────────────────────────────────────────────────────────────────

  void NavLink::initDelete(Object& obj, NavLink* data, uint16_t* initData_)
  {
    if(!initData_) {
      if(data->enabled) Nav::linkOwnerDisable(obj.id);
      data->~NavLink();
      return;
    }
    new(data) NavLink();
    const auto* init = reinterpret_cast<const NavLinkInit*>(initData_);
    data->kind = init->kind;
    data->userMask = init->userMask;
    data->open = (init->flags & 1) != 0;
  }

  void NavLink::onEnable(Object& obj, NavLink* data)
  {
    data->enabled = true;
    Nav::linkOwnerEnable(obj.id, obj.pos, data->kind, data->open);
  }

  void NavLink::onDisable(Object& obj, NavLink* data)
  {
    data->enabled = false;
    Nav::linkOwnerDisable(obj.id);
  }

  void NavLink::onInput(Object& obj, NavLink* data, uint8_t pin, [[maybe_unused]] const Events::Event& ev)
  {
    switch(pin) {
      case 0: data->open = true; break;         // Open
      case 1: data->open = false; break;        // Close
      default: data->open = !data->open; break; // Toggle
    }
    if(data->enabled) Nav::setLinkOpen(obj.id, data->open);
  }

  // ── Nav Obstacle ───────────────────────────────────────────────────────────────────────────────

  void NavObstacle::worldBounds(const Object& obj, const NavObstacle* data, fm_vec3_t &bmin, fm_vec3_t &bmax)
  {
    const fm_vec3_t center = obj.pos + obj.rot * (data->offset * obj.scale);
    const fm_vec3_t half{{fabsf(data->halfExtend.x * obj.scale.x), fabsf(data->halfExtend.y * obj.scale.y),
                          fabsf(data->halfExtend.z * obj.scale.z)}};
    bmin = fm_vec3_t{{3.0e38f, 3.0e38f, 3.0e38f}};
    bmax = fm_vec3_t{{-3.0e38f, -3.0e38f, -3.0e38f}};
    for(int i = 0; i < 8; ++i) {
      const fm_vec3_t corner{{(i & 1) ? half.x : -half.x, (i & 2) ? half.y : -half.y, (i & 4) ? half.z : -half.z}};
      const fm_vec3_t p = center + obj.rot * corner;
      bmin.x = fminf(bmin.x, p.x); bmin.y = fminf(bmin.y, p.y); bmin.z = fminf(bmin.z, p.z);
      bmax.x = fmaxf(bmax.x, p.x); bmax.y = fmaxf(bmax.y, p.y); bmax.z = fmaxf(bmax.z, p.z);
    }
  }

  void NavObstacle::initDelete(Object& obj, NavObstacle* data, uint16_t* initData_)
  {
    if(!initData_) {
      if(data->active) Nav::obstacleRemove(obj.id);
      data->~NavObstacle();
      return;
    }
    new(data) NavObstacle();
    const auto* init = reinterpret_cast<const NavObstacleInit*>(initData_);
    data->halfExtend = init->halfExtend;
    data->offset = init->offset;
  }

  void NavObstacle::onEnable(Object& obj, NavObstacle* data)
  {
    if(data->active) return;
    fm_vec3_t bmin, bmax;
    worldBounds(obj, data, bmin, bmax);
    Nav::obstacleAdd(obj.id, bmin, bmax);
    data->active = true;
    data->lastPos = obj.pos;
    data->lastRot = obj.rot;
    data->lastScale = obj.scale;
  }

  void NavObstacle::onDisable(Object& obj, NavObstacle* data)
  {
    if(!data->active) return;
    Nav::obstacleRemove(obj.id);
    data->active = false;
  }

  void NavObstacle::update(Object& obj, NavObstacle* data, [[maybe_unused]] float deltaTime)
  {
    if(!data->active) return;
    if(obj.pos == data->lastPos && obj.scale == data->lastScale && sameQuat(obj.rot, data->lastRot)) return;
    fm_vec3_t bmin, bmax;
    worldBounds(obj, data, bmin, bmax);
    Nav::obstacleMove(obj.id, bmin, bmax);
    data->lastPos = obj.pos;
    data->lastRot = obj.rot;
    data->lastScale = obj.scale;
  }
}
