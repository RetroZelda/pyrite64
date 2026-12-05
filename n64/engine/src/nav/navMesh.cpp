/**
* @copyright 2026 - Full-Frontal fork
* @license MIT
*/
// Fork: navigation meshes, see nav/navMesh.h.
#include "nav/navMesh.h"
#include "debug/debugDraw.h"

#include <cmath>

namespace P64::Nav
{
  namespace
  {
    Mesh* s_first = nullptr;
    uint32_t s_count = 0;
    uint32_t s_epoch = 1;

    constexpr uint32_t MAX_LINK_OWNERS = 64;
    struct LinkOwner
    {
      fm_vec3_t pos;
      uint16_t id;
      uint8_t kind;
      uint8_t open;
    };
    LinkOwner s_owners[MAX_LINK_OWNERS];
    uint32_t s_ownerCount = 0;

    constexpr uint32_t MAX_OBSTACLES = 32;
    struct Obstacle
    {
      fm_vec3_t bmin;
      fm_vec3_t bmax;
      uint16_t id;
    };
    Obstacle s_obstacles[MAX_OBSTACLES];
    uint32_t s_obstacleCount = 0;

    // a baked link and its Nav Link object agree on the source within this (seen from above), and this up or down
    constexpr float SOURCE_MATCH = 1.0f;
    constexpr float SOURCE_MATCH_Y = 2.0f;

    bool matches(const Mesh &mesh, uint16_t link, const LinkOwner &owner)
    {
      const Link &l = mesh.state.view.links[link];
      if((l.flags & LinkFlag::AUTO) || l.kind != owner.kind) return false;
      const Vec3 src = linkSource(mesh.state, link);
      const float dx = src.x - owner.pos.x, dy = src.y - owner.pos.y, dz = src.z - owner.pos.z;
      return dx * dx + dz * dz <= SOURCE_MATCH * SOURCE_MATCH && fabsf(dy) <= SOURCE_MATCH_Y;
    }

    void bind(Mesh &mesh, const LinkOwner &owner)
    {
      for(uint16_t l = 0; l < mesh.state.linkCount(); ++l) {
        if(!matches(mesh, l, owner)) continue;
        mesh.state.linkOwner[l] = owner.id;
        mesh.state.linkOpen[l] = owner.open;
      }
    }

    LinkOwner* findOwner(uint16_t id)
    {
      for(uint32_t i = 0; i < s_ownerCount; ++i) {
        if(s_owners[i].id == id) return &s_owners[i];
      }
      return nullptr;
    }

    Obstacle* findObstacle(uint16_t id)
    {
      for(uint32_t i = 0; i < s_obstacleCount; ++i) {
        if(s_obstacles[i].id == id) return &s_obstacles[i];
      }
      return nullptr;
    }

    void applyToAll(const Obstacle &o, int delta)
    {
      for(Mesh* m = s_first; m; m = m->next) applyObstacle(m->state, toNav(o.bmin), toNav(o.bmax), delta);
    }

    color_t linkColor(uint8_t kind, bool open)
    {
      if(!open) return {0x70, 0x70, 0x78, 0xFF};
      if(kind == (uint8_t)LinkKind::Climb) return {0x39, 0xD5, 0xFF, 0xFF};
      if(kind == (uint8_t)LinkKind::JumpDown) return {0xFF, 0x8A, 0x3D, 0xFF};
      return {0xFF, 0x5C, 0xF0, 0xFF};
    }
  }

  // ── the registry ───────────────────────────────────────────────────────────────────────────────

  bool isRegistered(const Mesh* mesh)
  {
    for(Mesh* m = s_first; m; m = m->next) {
      if(m == mesh) return true;
    }
    return false;
  }

  void registerMesh(Mesh* mesh)
  {
    if(!mesh || !mesh->state.view.hdr || isRegistered(mesh)) return;
    mesh->next = s_first;
    s_first = mesh;
    ++s_count;
    ++s_epoch;
    for(uint32_t i = 0; i < s_ownerCount; ++i) bind(*mesh, s_owners[i]);
    for(uint32_t i = 0; i < s_obstacleCount; ++i) {
      applyObstacle(mesh->state, toNav(s_obstacles[i].bmin), toNav(s_obstacles[i].bmax), +1);
    }
  }

  void unregisterMesh(Mesh* mesh)
  {
    Mesh** link = &s_first;
    while(*link) {
      if(*link == mesh) {
        *link = mesh->next;
        mesh->next = nullptr;
        --s_count;
        ++s_epoch;
        return;
      }
      link = &(*link)->next;
    }
  }

  Mesh* firstMesh() { return s_first; }
  uint32_t meshCount() { return s_count; }
  uint32_t epoch() { return s_epoch; }

  bool locate(const fm_vec3_t &pos, const fm_vec3_t &extents, Location &out, const Location* hint)
  {
    if(hint && hint->mesh && hint->poly != NULL_IDX && isRegistered(hint->mesh)) {
      Vec3 on{};
      if(pointOnPoly(hint->mesh->state, hint->poly, toNav(pos), extents.y, on)) {
        out.mesh = hint->mesh;
        out.poly = hint->poly;
        out.point = toFm(on);
        out.inside = true;
        return true;
      }
    }
    out = Location{};
    float best = 3.0e38f;
    for(Mesh* m = s_first; m; m = m->next) {
      NearestResult nr{};
      if(!findNearestPoly(m->state, toNav(pos), toNav(extents), nr)) continue;
      if(nr.distSq >= best) continue;
      best = nr.distSq;
      out.mesh = m;
      out.poly = nr.poly;
      out.point = toFm(nr.point);
      out.inside = nr.inside;
    }
    return out.mesh != nullptr;
  }

  // ── links ──────────────────────────────────────────────────────────────────────────────────────

  void linkOwnerEnable(uint16_t ownerId, const fm_vec3_t &pos, uint8_t kind, bool open)
  {
    LinkOwner* owner = findOwner(ownerId);
    if(!owner) {
      if(s_ownerCount >= MAX_LINK_OWNERS) {
        debugf("[Nav] more than %u Nav Links: %u is left out\n", (unsigned)MAX_LINK_OWNERS, (unsigned)ownerId);
        return;
      }
      owner = &s_owners[s_ownerCount++];
    }
    owner->id = ownerId;
    owner->pos = pos;
    owner->kind = kind;
    owner->open = open ? 1 : 0;
    for(Mesh* m = s_first; m; m = m->next) bind(*m, *owner);
  }

  void linkOwnerDisable(uint16_t ownerId)
  {
    for(Mesh* m = s_first; m; m = m->next) {
      for(uint16_t l = 0; l < m->state.linkCount(); ++l) {
        if(m->state.linkOwner[l] != ownerId) continue;
        m->state.linkOwner[l] = 0;
        m->state.linkOpen[l] = 0;
      }
    }
    for(uint32_t i = 0; i < s_ownerCount; ++i) {
      if(s_owners[i].id != ownerId) continue;
      s_owners[i] = s_owners[--s_ownerCount];
      return;
    }
  }

  void setLinkOpen(uint16_t ownerId, bool open)
  {
    if(LinkOwner* owner = findOwner(ownerId)) owner->open = open ? 1 : 0;
    for(Mesh* m = s_first; m; m = m->next) {
      for(uint16_t l = 0; l < m->state.linkCount(); ++l) {
        if(m->state.linkOwner[l] == ownerId) m->state.linkOpen[l] = open ? 1 : 0;
      }
    }
  }

  bool isLinkOpen(uint16_t ownerId)
  {
    const LinkOwner* owner = findOwner(ownerId);
    return owner && owner->open;
  }

  uint16_t linkOwner(const Mesh &mesh, uint16_t link)
  {
    return link < mesh.state.linkCount() ? mesh.state.linkOwner[link] : 0;
  }

  // ── obstacles ──────────────────────────────────────────────────────────────────────────────────

  void obstacleAdd(uint16_t id, const fm_vec3_t &bmin, const fm_vec3_t &bmax)
  {
    if(findObstacle(id)) {
      obstacleMove(id, bmin, bmax);
      return;
    }
    if(s_obstacleCount >= MAX_OBSTACLES) {
      debugf("[Nav] more than %u Nav Obstacles: %u is left out\n", (unsigned)MAX_OBSTACLES, (unsigned)id);
      return;
    }
    Obstacle &o = s_obstacles[s_obstacleCount++];
    o.id = id;
    o.bmin = bmin;
    o.bmax = bmax;
    applyToAll(o, +1);
  }

  void obstacleMove(uint16_t id, const fm_vec3_t &bmin, const fm_vec3_t &bmax)
  {
    Obstacle* o = findObstacle(id);
    if(!o) {
      obstacleAdd(id, bmin, bmax);
      return;
    }
    applyToAll(*o, -1);
    o->bmin = bmin;
    o->bmax = bmax;
    applyToAll(*o, +1);
  }

  void obstacleRemove(uint16_t id)
  {
    for(uint32_t i = 0; i < s_obstacleCount; ++i) {
      if(s_obstacles[i].id != id) continue;
      applyToAll(s_obstacles[i], -1);
      s_obstacles[i] = s_obstacles[--s_obstacleCount];
      return;
    }
  }

  uint32_t obstacleCount() { return s_obstacleCount; }

  // ── debug drawing ──────────────────────────────────────────────────────────────────────────────

  uint32_t debugDraw(const fm_vec3_t &center, float radius, uint32_t flags, uint32_t maxLines)
  {
    constexpr color_t WALL{0xFF, 0xD7, 0x5A, 0xFF};
    constexpr color_t INNER{0x5A, 0x6C, 0xC8, 0xFF};
    constexpr color_t BLOCKED{0xFF, 0x40, 0x40, 0xFF};
    const fm_vec3_t lift{{0.0f, 0.3f, 0.0f}};
    const float r2 = radius * radius;
    uint32_t lines = 0;

    for(Mesh* m = s_first; m && lines < maxLines; m = m->next) {
      MeshState &s = m->state;
      if(flags & (DrawFlag::EDGES | DrawFlag::BLOCKED)) {
        for(uint16_t p = 0; p < s.polyCount() && lines < maxLines; ++p) {
          const Vec3 c = polyCenter(s, p);
          const float dx = c.x - center.x, dz = c.z - center.z;
          if(dx * dx + dz * dz > r2) continue;
          const bool blocked = (flags & DrawFlag::BLOCKED) && s.blocked && s.blocked[p] > 0;
          if(!blocked && !(flags & DrawFlag::EDGES)) continue;
          const Poly &poly = s.view.polys[p];
          for(uint32_t i = 0; i < poly.vertCount && lines < maxLines; ++i) {
            const uint16_t nb = poly.neis[i];
            const bool wall = nb == NULL_IDX;
            if(!wall && !blocked && nb < p) continue; // a shared edge is drawn by its higher polygon
            const fm_vec3_t a = toFm(vertexPos(s, poly.verts[i])) + lift;
            const fm_vec3_t b = toFm(vertexPos(s, poly.verts[(i + 1) % poly.vertCount])) + lift;
            Debug::drawLine(a, b, blocked ? BLOCKED : (wall ? WALL : INNER));
            ++lines;
          }
        }
      }
      if(flags & DrawFlag::LINKS) {
        for(uint16_t l = 0; l < s.linkCount() && lines + 2 <= maxLines; ++l) {
          const fm_vec3_t a = toFm(linkStart(s, l)) + lift;
          const fm_vec3_t b = toFm(linkEnd(s, l)) + lift;
          const float dx = a.x - center.x, dz = a.z - center.z;
          if(dx * dx + dz * dz > r2) continue;
          const float len = fm_vec3_distance(&a, &b);
          const fm_vec3_t mid = (a + b) * 0.5f + fm_vec3_t{{0.0f, len * 0.25f + 2.0f, 0.0f}};
          const color_t col = linkColor(s.view.links[l].kind, s.linkOpen[l] != 0);
          Debug::drawLine(a, mid, col);
          Debug::drawLine(mid, b, col);
          lines += 2;
        }
      }
    }
    return lines;
  }
}
