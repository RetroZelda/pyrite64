/**
* @copyright 2026 - Full-Frontal fork
* @license MIT
*/
// Fork: navigation meshes (docs/docs/manual/editor/components/navMesh.md). The loaded meshes (one per enabled Nav
// Mesh component), the Nav Link components that open and close their links, the Nav Obstacle components that block
// polygons, and the debug drawing. The queries themselves are in nav/navCore.h; game code finds the mesh under a
// point with locate() and then calls them on that mesh's state.
#pragma once
#include <libdragon.h>
#include "nav/navCore.h"

namespace P64::Nav
{
  // A loaded mesh, owned by its Nav Mesh component.
  struct Mesh
  {
    MeshState state{};
    uint16_t ownerId{0};    // the Nav Mesh component's object
    Mesh* next{nullptr};
  };

  inline Vec3 toNav(const fm_vec3_t &v) { return {v.x, v.y, v.z}; }
  inline fm_vec3_t toFm(const Vec3 &v) { return fm_vec3_t{{v.x, v.y, v.z}}; }

  // ── the registry (the Nav Mesh component calls these) ─────────────────────────────────────────────────────────
  void registerMesh(Mesh* mesh);
  void unregisterMesh(Mesh* mesh);
  Mesh* firstMesh();
  uint32_t meshCount();
  // bumped whenever a mesh comes or goes: a cached Mesh* is valid while the epoch is the one it was found in
  uint32_t epoch();
  // true while 'mesh' is registered (for a pointer kept across frames)
  bool isRegistered(const Mesh* mesh);

  // The mesh and polygon nearest 'pos' within 'extents' (half sizes), over every loaded mesh. false: none near.
  struct Location
  {
    Mesh* mesh{nullptr};
    uint16_t poly{NULL_IDX};
    fm_vec3_t point{};       // on the polygon
    bool inside{false};      // pos is over it (seen from above)
  };
  // 'hint': where the same agent stood last time; when pos is still over that polygon the answer is that, without a
  // search of the grid (stale hints, of a mesh that went away, are ignored).
  bool locate(const fm_vec3_t &pos, const fm_vec3_t &extents, Location &out, const Location* hint = nullptr);

  // ── Nav Links (the Nav Link component calls these) ────────────────────────────────────────────────────────────
  // A Nav Link object owns the baked links whose source is its position (and of its kind): enabling it takes them
  // and sets them open or closed, disabling it closes them.
  void linkOwnerEnable(uint16_t ownerId, const fm_vec3_t &pos, uint8_t kind, bool open);
  void linkOwnerDisable(uint16_t ownerId);
  void setLinkOpen(uint16_t ownerId, bool open);
  bool isLinkOpen(uint16_t ownerId);
  // the Nav Link object that owns a link of a mesh (0: none, a baked drop)
  uint16_t linkOwner(const Mesh &mesh, uint16_t link);

  // ── Nav Obstacles (the Nav Obstacle component calls these) ────────────────────────────────────────────────────
  // A box (world, axis-aligned) whose polygons are blocked while it is in: id is the obstacle's object.
  void obstacleAdd(uint16_t id, const fm_vec3_t &bmin, const fm_vec3_t &bmax);
  void obstacleMove(uint16_t id, const fm_vec3_t &bmin, const fm_vec3_t &bmax);
  void obstacleRemove(uint16_t id);
  uint32_t obstacleCount();

  // ── debug drawing ─────────────────────────────────────────────────────────────────────────────────────────────
  namespace DrawFlag
  {
    constexpr uint32_t EDGES   = 1 << 0; // walls and ledges yellow, inner edges blue
    constexpr uint32_t LINKS   = 1 << 1; // an arc per link: climbs cyan, drops orange, the rest magenta; closed ones grey
    constexpr uint32_t BLOCKED = 1 << 2; // polygons under an obstacle, red
  }
  // Queues Debug::drawLine lines for the polygons within 'radius' of 'center' (seen from above), at most maxLines.
  // Returns the lines queued. The engine draws queued lines while the debug overlay is open.
  uint32_t debugDraw(const fm_vec3_t &center, float radius, uint32_t flags, uint32_t maxLines);
}
