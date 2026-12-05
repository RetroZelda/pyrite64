/**
* @copyright 2026 - Full-Frontal fork
* @license MIT
*/
// Fork: navigation meshes (docs/docs/manual/editor/components/navMesh.md). The Nav Mesh, Nav Link and Nav Obstacle
// components. The Nav Mesh loads the asset the build baked and registers it while enabled; the Nav Link opens and
// closes the links baked from it; the Nav Obstacle blocks the polygons under its box while enabled.
#pragma once
#include "events/types.h"
#include "scene/object.h"
#include "nav/navMesh.h"

namespace P64::Comp
{
  struct NavMesh
  {
    static constexpr uint32_t ID = 27; // fork component: reserved id block 24+

    Nav::Mesh mesh{};
    void* scratch{nullptr};
    fm_vec3_t bakedOwnerPos{};  // where the build wrote the object: its movement since is the mesh's offset
    fm_vec3_t lastPos{};
    uint16_t assetIdx{0xFFFF};
    bool valid{false};
    bool registered{false};

    static uint32_t getAllocSize([[maybe_unused]] uint16_t* initData) { return sizeof(NavMesh); }
    static void initDelete(Object& obj, NavMesh* data, uint16_t* initData);
    static void onEnable(Object& obj, NavMesh* data);
    static void onDisable(Object& obj, NavMesh* data);
    static void update(Object& obj, NavMesh* data, float deltaTime);
  };

  struct NavLink
  {
    static constexpr uint32_t ID = 28;

    uint8_t kind{0};
    uint8_t userMask{0xFF};
    bool open{true};
    bool enabled{false};

    static uint32_t getAllocSize([[maybe_unused]] uint16_t* initData) { return sizeof(NavLink); }
    static void initDelete(Object& obj, NavLink* data, uint16_t* initData);
    static void onEnable(Object& obj, NavLink* data);
    static void onDisable(Object& obj, NavLink* data);
    // pins Open, Close, Toggle (events/pins.h NAV_LINK_IN)
    static void onInput(Object& obj, NavLink* data, uint8_t pin, const Events::Event& ev);
  };

  struct NavObstacle
  {
    static constexpr uint32_t ID = 29;

    fm_vec3_t halfExtend{};
    fm_vec3_t offset{};
    fm_vec3_t lastPos{};
    fm_quat_t lastRot{};
    fm_vec3_t lastScale{};
    bool active{false};

    static uint32_t getAllocSize([[maybe_unused]] uint16_t* initData) { return sizeof(NavObstacle); }
    static void initDelete(Object& obj, NavObstacle* data, uint16_t* initData);
    static void onEnable(Object& obj, NavObstacle* data);
    static void onDisable(Object& obj, NavObstacle* data);
    static void update(Object& obj, NavObstacle* data, float deltaTime);
    // the box in the world, axis-aligned around the object's (rotated, scaled) box
    static void worldBounds(const Object& obj, const NavObstacle* data, fm_vec3_t &bmin, fm_vec3_t &bmax);
  };
}
