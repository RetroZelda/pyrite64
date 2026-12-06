/**
* @copyright 2026 - Full-Frontal fork
* @license MIT
*/
// Fork: navigation meshes. The bake (src/build/nav/navBake.cpp, Recast) and the engine's queries on its result
// (n64/engine/src/nav/navCore.cpp) on small levels built here: a floor with a pillar, stacked floors, a raised
// platform with drops, two islands joined by an authored jump, a wall with a climb, and obstacles.
#include "doctest/doctest.h"

#include <cmath>
#include <vector>
#if defined(__GLIBC__)
  #include <fenv.h>
#endif

#include "build/nav/navBake.h"
#include "nav/navCore.h"

namespace
{
  namespace PN = P64::Nav;
  using Build::Nav::Input;
  using Build::Nav::Result;

  struct Level
  {
    Input in{};

    void tri(glm::vec3 a, glm::vec3 b, glm::vec3 c)
    {
      const int base = (int)(in.verts.size() / 3);
      for(auto &p : {a, b, c}) { in.verts.push_back(p.x); in.verts.push_back(p.y); in.verts.push_back(p.z); }
      in.tris.push_back(base); in.tris.push_back(base + 1); in.tris.push_back(base + 2);
    }
    void quad(glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 d) { tri(a, b, c); tri(a, c, d); }

    // a floor facing up from (x0, z0) to (x1, z1) at height y
    void floor(float x0, float z0, float x1, float z1, float y)
    {
      quad({x0, y, z0}, {x0, y, z1}, {x1, y, z1}, {x1, y, z0});
    }

    // a closed box, faces outward
    void box(glm::vec3 mn, glm::vec3 mx)
    {
      glm::vec3 c[8];
      for(int i = 0; i < 8; ++i) c[i] = {(i & 1) ? mx.x : mn.x, (i & 2) ? mx.y : mn.y, (i & 4) ? mx.z : mn.z};
      quad(c[0], c[2], c[3], c[1]); // -z
      quad(c[4], c[5], c[7], c[6]); // +z
      quad(c[0], c[4], c[6], c[2]); // -x
      quad(c[1], c[3], c[7], c[5]); // +x
      quad(c[0], c[1], c[5], c[4]); // -y
      quad(c[2], c[6], c[7], c[3]); // +y
    }

    Level()
    {
      in.settings.agentRadius = 2.0f;
      in.settings.agentHeight = 8.0f;
      in.settings.agentClimb = 1.5f;
      in.settings.cellSize = 0.5f;
      in.settings.cellHeight = 0.25f;
      in.settings.minRegion = 4;
      in.settings.mergeRegion = 10;
      in.settings.maxEdgeLen = 20.0f;
      in.settings.dropLinkHeight = 15.0f;
    }
  };

  // The N64 traps a float overflow, a division by zero and an invalid operation (libdragon's FPU setup). The queries
  // run under the same traps here, so such a slip crashes the test as it would crash the console; the bake does not
  // (Recast runs on the host only).
  void n64FloatTraps(bool on)
  {
#if defined(__GLIBC__)
    feclearexcept(FE_ALL_EXCEPT);
    if(on) feenableexcept(FE_OVERFLOW | FE_DIVBYZERO | FE_INVALID);
    else fedisableexcept(FE_OVERFLOW | FE_DIVBYZERO | FE_INVALID);
#else
    (void)on;
#endif
  }

  struct Baked
  {
    Result result{};
    std::vector<uint8_t> blob{};
    std::vector<uint8_t> scratch{};
    PN::MeshState mesh{};

    explicit Baked(const Input &in)
    {
      n64FloatTraps(false);
      REQUIRE(Build::Nav::bake(in, result));
      blob = Build::Nav::toNative(result);
      PN::MeshView view{};
      REQUIRE(PN::parse(blob.data(), (uint32_t)blob.size(), view));
      scratch.resize(PN::MeshState::scratchBytes(view) + 2);
      mesh.init(view, scratch.data());
      n64FloatTraps(true); // from here on the test queries the mesh
    }
    ~Baked() { n64FloatTraps(false); }

    uint16_t polyAt(float x, float y, float z)
    {
      PN::NearestResult nr{};
      if(!PN::findNearestPoly(mesh, {x, y, z}, {4.0f, 6.0f, 4.0f}, nr)) return PN::NULL_IDX;
      return nr.poly;
    }
  };

  PN::Vec3 v(float x, float y, float z) { return {x, y, z}; }

  struct PathOut
  {
    PN::SearchResult res{};
    PN::PathStep steps[64]{};
    PN::Corner corners[32]{};
    uint16_t cornerCount{0};
  };

  PathOut findPath(Baked &b, PN::Vec3 from, PN::Vec3 to, const PN::Filter &filter = {}, PN::SearchParams params = {})
  {
    PathOut out{};
    PN::NearestResult a{}, z{};
    REQUIRE(PN::findNearestPoly(b.mesh, from, {4, 6, 4}, a));
    REQUIRE(PN::findNearestPoly(b.mesh, to, {4, 6, 4}, z));
    if(params.maxNodes == 150) params.maxNodes = 512;
    out.res = PN::findPath(b.mesh, a.poly, a.point, z.poly, z.point, filter, params, out.steps, 64);
    if(out.res.status != PN::PATH_FAILED) {
      out.cornerCount = PN::straightPath(b.mesh, a.point, out.res.endPos, out.steps, out.res.stepCount,
        out.res.status == PN::PATH_PARTIAL, out.corners, 32);
    }
    return out;
  }

  bool usesLinkKind(const PathOut &p, PN::LinkKind kind)
  {
    for(uint16_t i = 0; i < p.cornerCount; ++i) {
      if((p.corners[i].flags & PN::CornerFlag::LINK) && p.corners[i].kind == (uint8_t)kind) return true;
    }
    return false;
  }
}

TEST_CASE("nav: a floor bakes, reads back and finds its polygons")
{
  Level lv;
  lv.floor(0, 0, 100, 100, 0);
  Baked b{lv.in};
  CHECK(b.result.stats.polyCount > 0);
  CHECK(b.result.header.magic == PN::MAGIC);

  PN::NearestResult nr{};
  REQUIRE(PN::findNearestPoly(b.mesh, v(50, 0.5f, 50), v(2, 2, 2), nr));
  CHECK(nr.inside);
  CHECK(std::fabs(nr.point.y) < 0.5f);
  // the walls are pulled in by the agent's radius: the corner of the floor is off the mesh
  CHECK_FALSE(PN::findNearestPoly(b.mesh, v(0.2f, 0.5f, 0.2f), v(0.5f, 2, 0.5f), nr));
  // out of the box entirely
  CHECK_FALSE(PN::findNearestPoly(b.mesh, v(500, 0, 500), v(2, 2, 2), nr));

  // the big-endian asset has the same size, and "NAV1" in its first bytes
  const auto be = Build::Nav::toBigEndian(b.result);
  CHECK(be.size() == b.blob.size());
  CHECK(be[0] == 'N');
  CHECK(be[1] == 'A');
  CHECK(be[2] == 'V');
  CHECK(be[3] == '1');
}

TEST_CASE("nav: a pillar blocks the straight walk and the path goes round it")
{
  Level lv;
  lv.floor(0, 0, 100, 100, 0);
  lv.box({40, 0, 40}, {60, 30, 60});
  Baked b{lv.in};

  const PN::Vec3 from = v(20, 0, 50), to = v(80, 0, 50);
  PN::NearestResult a{};
  REQUIRE(PN::findNearestPoly(b.mesh, from, v(2, 3, 2), a));
  PN::RaycastResult ray{};
  REQUIRE(PN::raycast(b.mesh, a.poly, a.point, to, {}, ray));
  CHECK(ray.hit);
  CHECK(ray.t < 1.0f);

  // a clear straight walk beside the pillar
  REQUIRE(PN::raycast(b.mesh, a.poly, a.point, v(20, 0, 90), {}, ray));
  CHECK_FALSE(ray.hit);

  const PathOut p = findPath(b, from, to);
  REQUIRE(p.res.status == PN::PATH_COMPLETE);
  REQUIRE(p.cornerCount >= 2);
  CHECK((p.corners[p.cornerCount - 1].flags & PN::CornerFlag::END) != 0);
  // every corner keeps clear of the pillar (the mesh's edges are the agent's radius away)
  for(uint16_t i = 0; i < p.cornerCount; ++i) {
    const auto &c = p.corners[i].pos;
    const bool inPillar = c.x > 40.5f && c.x < 59.5f && c.z > 40.5f && c.z < 59.5f;
    CHECK_FALSE(inPillar);
  }
}

TEST_CASE("nav: planners, budgets and partial paths")
{
  Level lv;
  lv.floor(0, 0, 200, 40, 0);
  // a row of pillars makes it a longer search
  for(int i = 0; i < 6; ++i) lv.box({25.0f + i * 25.0f, 0, (i % 2) ? 0.0f : 12.0f}, {32.0f + i * 25.0f, 20, (i % 2) ? 28.0f : 40.0f});
  Baked b{lv.in};
  const PN::Vec3 from = v(5, 0, 20), to = v(195, 0, 20);

  PN::SearchParams sp{};
  for(auto planner : {PN::Planner::AStar, PN::Planner::Dijkstra, PN::Planner::Greedy}) {
    sp.planner = planner;
    sp.maxNodes = 512;
    const PathOut p = findPath(b, from, to, {}, sp);
    CHECK(p.res.status == PN::PATH_COMPLETE);
    CHECK(p.cornerCount >= 2);
  }

  // too few nodes: a partial path that still gets closer
  sp.planner = PN::Planner::AStar;
  sp.maxNodes = 6;
  const PathOut part = findPath(b, from, to, {}, sp);
  REQUIRE(part.res.status == PN::PATH_PARTIAL);
  CHECK(part.res.nodesUsed <= 6);
  const float startDist = std::fabs(to.x - from.x);
  CHECK(std::fabs(to.x - part.res.endPos.x) < startDist);
  CHECK((part.corners[part.cornerCount - 1].flags & PN::CornerFlag::PARTIAL) != 0);

  // too few steps kept: partial as well, from the start
  PN::NearestResult a{}, z{};
  REQUIRE(PN::findNearestPoly(b.mesh, from, v(4, 6, 4), a));
  REQUIRE(PN::findNearestPoly(b.mesh, to, v(4, 6, 4), z));
  PN::PathStep two[2];
  const auto cut = PN::findPath(b.mesh, a.poly, a.point, z.poly, z.point, {}, {PN::Planner::AStar, 512, 0.999f}, two, 2);
  CHECK(cut.status == PN::PATH_PARTIAL);
  CHECK(cut.stepCount == 2);
  CHECK(two[0].poly == a.poly);
}

TEST_CASE("nav: a search over several calls answers as one call does, and says when no way reaches the goal")
{
  Level lv;
  lv.floor(0, 0, 200, 40, 0);
  for(int i = 0; i < 6; ++i) lv.box({25.0f + i * 25.0f, 0, (i % 2) ? 0.0f : 12.0f}, {32.0f + i * 25.0f, 20, (i % 2) ? 28.0f : 40.0f});
  lv.floor(260, 0, 300, 40, 0); // an island nothing joins
  Baked b{lv.in};
  const PN::Vec3 from = v(5, 0, 20), to = v(195, 0, 20);
  PN::SearchParams sp{};
  sp.maxNodes = 512;
  const PathOut whole = findPath(b, from, to, {}, sp);
  REQUIRE(whole.res.status == PN::PATH_COMPLETE);
  CHECK_FALSE(whole.res.unreachable);
  CHECK(whole.res.expanded > 0);

  // two polygons a call, with point queries in between (they have stamps of their own)
  PN::NearestResult a{}, z{}, other{};
  REQUIRE(PN::findNearestPoly(b.mesh, from, v(4, 6, 4), a));
  REQUIRE(PN::findNearestPoly(b.mesh, to, v(4, 6, 4), z));
  REQUIRE(PN::beginSearch(b.mesh, a.poly, a.point, z.poly, z.point, {}, sp));
  CHECK(PN::searchActive());
  CHECK(PN::searchMesh() == &b.mesh);
  uint32_t calls = 0, expanded = 0;
  while(!PN::searchDone() && calls < 1000) {
    expanded += PN::continueSearch(2);
    PN::findNearestPoly(b.mesh, v(100, 0, 20), v(30, 6, 30), other);
    ++calls;
  }
  CHECK(calls > 1);
  PN::PathStep steps[64];
  const PN::SearchResult sliced = PN::finishSearch(steps, 64);
  CHECK_FALSE(PN::searchActive());
  CHECK(sliced.status == PN::PATH_COMPLETE);
  CHECK(sliced.stepCount == whole.res.stepCount);
  CHECK(sliced.expanded == expanded);
  for(uint16_t i = 0; i < sliced.stepCount && i < 64; ++i) CHECK(steps[i].poly == whole.steps[i].poly);

  // the island: the search runs out of polygons, so no way reaches it
  const PathOut island = findPath(b, from, v(280, 0, 20), {}, sp);
  CHECK(island.res.status == PN::PATH_PARTIAL);
  CHECK(island.res.unreachable);
  // out of nodes is not out of polygons: partial, but maybe reachable
  sp.maxNodes = 6;
  const PathOut budget = findPath(b, from, to, {}, sp);
  CHECK(budget.res.status == PN::PATH_PARTIAL);
  CHECK_FALSE(budget.res.unreachable);

  // cancelled: nothing active, and a new search starts clean
  REQUIRE(PN::beginSearch(b.mesh, a.poly, a.point, z.poly, z.point, {}, sp));
  PN::cancelSearch();
  CHECK_FALSE(PN::searchActive());
  CHECK(PN::continueSearch(10) == 0);

  // the polygon an agent stood on last time: the cheap test
  PN::Vec3 on{};
  CHECK(PN::pointOnPoly(b.mesh, a.poly, a.point, 1.0f, on));
  CHECK(std::fabs(on.y - a.point.y) < 0.01f);
  CHECK_FALSE(PN::pointOnPoly(b.mesh, a.poly, v(a.point.x, a.point.y + 5.0f, a.point.z), 1.0f, on));
  CHECK_FALSE(PN::pointOnPoly(b.mesh, a.poly, to, 1.0f, on));
}

TEST_CASE("nav: stacked floors pick the polygon at the agent's height")
{
  Level lv;
  lv.floor(0, 0, 60, 60, 0);
  lv.box({0, 30, 0}, {60, 31, 60}); // a slab 30 above, its top walkable
  Baked b{lv.in};
  PN::NearestResult lower{}, upper{};
  REQUIRE(PN::findNearestPoly(b.mesh, v(30, 1, 30), v(3, 5, 3), lower));
  REQUIRE(PN::findNearestPoly(b.mesh, v(30, 32, 30), v(3, 5, 3), upper));
  CHECK(std::fabs(lower.point.y - 0.0f) < 1.0f);
  CHECK(std::fabs(upper.point.y - 31.0f) < 1.0f);
  CHECK(lower.poly != upper.poly);
}

TEST_CASE("nav: drops off a platform become Jump Down links, taken only when allowed")
{
  Level lv;
  lv.floor(0, 0, 100, 100, 0);
  lv.box({30, 0, 30}, {70, 8, 70}); // a platform 8 high, too high to step onto
  Baked b{lv.in};
  CHECK(b.result.stats.autoLinks > 0);

  const PN::Vec3 top = v(50, 8, 50), ground = v(10, 0, 10);
  const PathOut down = findPath(b, top, ground);
  CHECK(down.res.status == PN::PATH_COMPLETE);
  CHECK(usesLinkKind(down, PN::LinkKind::JumpDown));

  // no jumping allowed: no way off the platform
  PN::Filter noJump{};
  noJump.linkKinds = 0;
  const PathOut stuck = findPath(b, top, ground, noJump);
  CHECK(stuck.res.status == PN::PATH_PARTIAL);

  // a drop higher than allowed is not taken either
  PN::Filter shortDrop{};
  shortDrop.maxDrop = 4.0f;
  CHECK(findPath(b, top, ground, shortDrop).res.status == PN::PATH_PARTIAL);

  // and the way up is not a drop
  CHECK(findPath(b, ground, top).res.status == PN::PATH_PARTIAL);
}

TEST_CASE("nav: an authored jump joins two islands, and closing it cuts the way")
{
  Level lv;
  lv.floor(0, 0, 40, 40, 0);
  lv.floor(70, 0, 110, 40, 0);
  Build::Nav::LinkSource jump{};
  jump.source = {33, 0, 20};
  jump.end = {77, 0, 20};
  jump.hasEnd = true;
  jump.kind = (uint8_t)PN::LinkKind::JumpAcross;
  jump.bothWays = true;
  jump.name = "gap";
  lv.in.links.push_back(jump);
  Baked b{lv.in};
  CHECK(b.result.stats.authoredLinks == 1);
  CHECK(b.result.stats.linkCount == 2); // both ways

  const PathOut across = findPath(b, v(10, 0, 20), v(100, 0, 20));
  REQUIRE(across.res.status == PN::PATH_COMPLETE);
  CHECK(usesLinkKind(across, PN::LinkKind::JumpAcross));
  const PathOut back = findPath(b, v(100, 0, 20), v(10, 0, 20));
  CHECK(back.res.status == PN::PATH_COMPLETE);

  // a link's end corner follows its start corner
  bool sawEnd = false;
  for(uint16_t i = 0; i + 1 < across.cornerCount; ++i) {
    if(across.corners[i].flags & PN::CornerFlag::LINK) sawEnd = (across.corners[i + 1].flags & PN::CornerFlag::LINK_END) != 0;
  }
  CHECK(sawEnd);

  // too long a jump for this agent
  PN::Filter shortJump{};
  shortJump.maxJump = 20.0f;
  CHECK(findPath(b, v(10, 0, 20), v(100, 0, 20), shortJump).res.status == PN::PATH_PARTIAL);

  // closed (a door shut)
  for(uint16_t l = 0; l < b.mesh.linkCount(); ++l) b.mesh.linkOpen[l] = 0;
  CHECK(findPath(b, v(10, 0, 20), v(100, 0, 20)).res.status == PN::PATH_PARTIAL);
}

TEST_CASE("nav: a climb finds the top of its wall")
{
  Level lv;
  lv.floor(0, 0, 100, 100, 0);
  lv.box({20, 0, 50}, {80, 20, 90}); // a block 20 high; its front face is at z = 50
  Build::Nav::LinkSource climb{};
  climb.source = {50, 0, 50};
  climb.forward = {0, 0, 1};
  climb.endAuto = true;
  climb.kind = (uint8_t)PN::LinkKind::Climb;
  climb.userMask = 1;
  climb.name = "wall";
  lv.in.links.push_back(climb);
  Baked b{lv.in};
  REQUIRE(b.result.stats.authoredLinks == 1);
  const PN::Link *found = nullptr;
  for(const auto &l : b.result.links) if(l.kind == (uint8_t)PN::LinkKind::Climb) found = &l;
  REQUIRE(found != nullptr);
  CHECK(std::fabs(found->end[1] - 20.0f) < 1.0f); // on top
  CHECK(found->end[2] > 50.0f);                     // behind the face
  CHECK(found->start[2] < 50.0f);                   // in front of it

  // only users with its bit take it
  PN::Filter companion{};
  companion.userMask = 1;
  CHECK(usesLinkKind(findPath(b, v(50, 0, 30), v(50, 20, 70), companion), PN::LinkKind::Climb));
  PN::Filter guard{};
  guard.userMask = 2;
  CHECK(findPath(b, v(50, 0, 30), v(50, 20, 70), guard).res.status == PN::PATH_PARTIAL);
}

TEST_CASE("nav: an obstacle blocks a corridor until it is removed")
{
  Level lv;
  lv.floor(0, 0, 100, 20, 0); // a corridor 20 wide
  Baked b{lv.in};
  const PN::Vec3 from = v(10, 0, 10), to = v(90, 0, 10);
  CHECK(findPath(b, from, to).res.status == PN::PATH_COMPLETE);

  const uint16_t changed = PN::applyObstacle(b.mesh, v(45, 0, -5), v(55, 10, 25), +1);
  CHECK(changed > 0);
  CHECK(findPath(b, from, to).res.status == PN::PATH_PARTIAL);
  PN::NearestResult a{};
  REQUIRE(PN::findNearestPoly(b.mesh, from, v(2, 3, 2), a));
  PN::RaycastResult ray{};
  REQUIRE(PN::raycast(b.mesh, a.poly, a.point, to, {}, ray));
  CHECK(ray.hit);

  CHECK(PN::applyObstacle(b.mesh, v(45, 0, -5), v(55, 10, 25), -1) == changed);
  CHECK(findPath(b, from, to).res.status == PN::PATH_COMPLETE);
}

TEST_CASE("nav: an obstacle beside a slanted polygon leaves it open")
{
  // a corridor 20 wide running at 45 degrees: its polygons' bounds cover the ground beside it
  Level lv;
  lv.in.settings.maxEdgeLen = 0.0f; // no limit: the corridor is one or two long polygons
  lv.quad({7.07f, 0, -7.07f}, {-7.07f, 0, 7.07f}, {92.93f, 0, 107.07f}, {107.07f, 0, 92.93f});
  Baked b{lv.in};
  CHECK(b.result.stats.polyCount <= 4);
  const PN::Vec3 from = v(15, 0, 15), to = v(85, 0, 85);
  REQUIRE(findPath(b, from, to).res.status == PN::PATH_COMPLETE);
  // beside the corridor (17 from its middle line), inside its polygons' bounds: nothing blocked
  CHECK(PN::applyObstacle(b.mesh, v(60.5f, 0, 36.5f), v(63.5f, 10, 39.5f), +1) == 0);
  CHECK(findPath(b, from, to).res.status == PN::PATH_COMPLETE);
  // across it: its polygon is blocked (the corridor test checks what that does to a path)
  CHECK(PN::applyObstacle(b.mesh, v(45, 0, 45), v(55, 10, 55), +1) > 0);
}

TEST_CASE("nav: a moved mesh answers at its new place")
{
  Level lv;
  lv.floor(0, 0, 50, 50, 0);
  Baked b{lv.in};
  b.mesh.offset = {1000.0f, 5.0f, 0.0f};
  PN::NearestResult nr{};
  CHECK_FALSE(PN::findNearestPoly(b.mesh, v(25, 0, 25), v(2, 2, 2), nr));
  REQUIRE(PN::findNearestPoly(b.mesh, v(1025, 5, 25), v(2, 2, 2), nr));
  CHECK(std::fabs(nr.point.y - 5.0f) < 0.5f);
}

TEST_CASE("nav: the same input hashes the same, a change does not")
{
  Level a, b;
  a.floor(0, 0, 50, 50, 0);
  b.floor(0, 0, 50, 50, 0);
  CHECK(Build::Nav::inputHash(a.in) == Build::Nav::inputHash(b.in));
  b.in.settings.agentRadius = 3.0f;
  CHECK(Build::Nav::inputHash(a.in) != Build::Nav::inputHash(b.in));
}
