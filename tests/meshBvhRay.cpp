/**
* @copyright 2026 - Max Bebök
* @license MIT
*/
// The mesh BVH's closest-hit ray walk (n64/engine/include/collision/meshBvh.h) against a brute-force test of every
// triangle, on random triangle soups and on a level-like floor grid with rays straight down onto its edges.
// Brute force counts a triangle only where the ray enters its exact bounding box, as the walk does: the triangle
// test accepts a ray a hair outside the triangle (EPS in barycentric terms), the boxes do not.
#include "doctest/doctest.h"
#include <cmath>
#include <random>
#include <vector>

#include "collision/meshBvhBuilder.h"

namespace
{
  struct V3 { float x, y, z; };
  V3 sub(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
  V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
  float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

  struct Tri { V3 v[3]; };

  // the engine's ray_triangle_intersection, distances only (collision/raycast.cpp)
  float hitTri(const Tri &tri, V3 o, V3 d, float maxT)
  {
    constexpr float EPS = 1e-4f;
    const V3 e1 = sub(tri.v[1], tri.v[0]), e2 = sub(tri.v[2], tri.v[0]);
    const V3 n = cross(e1, e2);
    if(dot(n, n) < EPS * EPS) return -1.0f;
    const V3 h = cross(d, e2);
    const float a = dot(e1, h);
    if(std::fabs(a) < EPS) return -1.0f;
    const float f = 1.0f / a;
    const V3 s = sub(o, tri.v[0]);
    const float u = f * dot(s, h);
    if(u < -EPS || u > 1.0f + EPS) return -1.0f;
    const V3 q = cross(s, e1);
    const float v = f * dot(d, q);
    if(v < -EPS || u + v > 1.0f + EPS) return -1.0f;
    const float t = f * dot(e2, q);
    return (t > EPS && t <= maxT) ? t : -1.0f;
  }

  P64::Coll::MeshBvhNode bounds(const Tri &tri)
  {
    P64::Coll::MeshBvhNode node{};
    for(int a = 0; a < 3; ++a) {
      const float c0 = (&tri.v[0].x)[a], c1 = (&tri.v[1].x)[a], c2 = (&tri.v[2].x)[a];
      node.min[a] = std::min(c0, std::min(c1, c2));
      node.max[a] = std::max(c0, std::max(c1, c2));
    }
    return node;
  }

  std::unique_ptr<P64::Coll::MeshBvhNode[]> build(const std::vector<Tri> &tris)
  {
    return P64::Coll::buildMeshBvh(static_cast<uint16_t>(tris.size()), [&](uint16_t i) { return bounds(tris[i]); });
  }

  // one ray, both ways; returns false (with a message) when they disagree
  bool agree(const std::vector<Tri> &tris, const P64::Coll::MeshBvhNode *nodes, V3 o, V3 d, float maxT)
  {
    const float od[3] = {o.x, o.y, o.z}, dd[3] = {d.x, d.y, d.z};
    float inv[3];
    for(int a = 0; a < 3; ++a) inv[a] = std::fabs(dd[a]) > 1e-4f ? 1.0f / dd[a] : std::copysign(1.0f / 1e-4f, dd[a]);
    float brute = -1.0f;
    for(const auto &tri : tris) {
      float enter;
      if(!P64::Coll::meshBvhRayEnter(bounds(tri), od, dd, inv, maxT, enter)) continue;
      const float t = hitTri(tri, o, d, maxT);
      if(t >= 0.0f && (brute < 0.0f || t < brute)) brute = t;
    }
    float bestT = 0.0f;
    const int tri = P64::Coll::raycastMeshBvh(nodes, P64::Coll::meshBvhNodeCount(static_cast<uint16_t>(tris.size())),
      od, dd, inv, maxT, bestT, [&](uint16_t i, float m) { return hitTri(tris[i], o, d, m); });
    const float walk = tri < 0 ? -1.0f : bestT;
    if((brute < 0.0f) != (walk < 0.0f) || (brute >= 0.0f && std::fabs(brute - walk) > 1e-4f * std::max(1.0f, brute))) {
      MESSAGE("ray (" << o.x << ", " << o.y << ", " << o.z << ") dir (" << d.x << ", " << d.y << ", " << d.z
              << ") maxT " << maxT << ": brute " << brute << ", walk " << walk);
      return false;
    }
    return true;
  }

  V3 randDir(std::mt19937 &rng)
  {
    std::normal_distribution<float> g(0.0f, 1.0f);
    for(;;) {
      V3 d{g(rng), g(rng), g(rng)};
      const float l = std::sqrt(dot(d, d));
      if(l > 1e-3f) return {d.x / l, d.y / l, d.z / l};
    }
  }
}

TEST_CASE("mesh BVH ray walk finds the nearest triangle of a soup")
{
  std::mt19937 rng(1234);
  std::uniform_real_distribution<float> pos(-100.0f, 100.0f), size(0.5f, 20.0f), len(1.0f, 400.0f);
  for(int soup = 0; soup < 40; ++soup) {
    const int count = 1 + soup * 37;
    std::vector<Tri> tris(count);
    for(auto &tri : tris) {
      const V3 c{pos(rng), pos(rng), pos(rng)};
      for(auto &v : tri.v) { const V3 d = randDir(rng); const float s = size(rng); v = {c.x + d.x * s, c.y + d.y * s, c.z + d.z * s}; }
    }
    const auto nodes = build(tris);
    int bad = 0;
    for(int r = 0; r < 300; ++r) {
      if(!agree(tris, nodes.get(), {pos(rng), pos(rng), pos(rng)}, randDir(rng), len(rng))) ++bad;
    }
    CHECK(bad == 0);
  }
}

TEST_CASE("mesh BVH ray walk: rays straight down onto a floor grid, on and between its edges")
{
  // a 40 x 40 grid of 5 m quads (3200 triangles), with walls of boxes standing on it, like a level
  std::vector<Tri> tris;
  for(int z = 0; z < 40; ++z) {
    for(int x = 0; x < 40; ++x) {
      const float x0 = x * 5.0f, z0 = z * 5.0f, x1 = x0 + 5.0f, z1 = z0 + 5.0f;
      const float y = 0.05f * std::sin(x * 0.7f) * std::cos(z * 0.4f);   // a slight wave: no two quads level
      tris.push_back({{{x0, y, z0}, {x1, y, z0}, {x1, y, z1}}});
      tris.push_back({{{x0, y, z0}, {x1, y, z1}, {x0, y, z1}}});
    }
  }
  for(int b = 0; b < 30; ++b) {
    const float bx = 10.0f + (b % 6) * 30.0f, bz = 10.0f + (b / 6) * 35.0f, h = 8.0f + b % 5 * 4.0f;
    tris.push_back({{{bx, 0, bz}, {bx + 10, 0, bz}, {bx + 10, h, bz}}});
    tris.push_back({{{bx, 0, bz}, {bx + 10, h, bz}, {bx, h, bz}}});
    tris.push_back({{{bx, h, bz}, {bx + 10, h, bz}, {bx + 10, h, bz + 10}}});
    tris.push_back({{{bx, h, bz}, {bx + 10, h, bz + 10}, {bx, h, bz + 10}}});
  }
  const auto nodes = build(tris);
  std::mt19937 rng(99);
  std::uniform_real_distribution<float> u(0.0f, 200.0f), height(0.5f, 600.0f);
  int bad = 0;
  for(int r = 0; r < 6000; ++r) {
    float x = u(rng), z = u(rng);
    if(r % 3 == 0) x = std::round(x / 5.0f) * 5.0f;               // right on a grid line
    if(r % 5 == 0) z = std::round(z / 5.0f) * 5.0f;
    if(r % 7 == 0) { x = std::round(x / 5.0f) * 5.0f + 1e-5f; }   // a hair beside one
    const float y = height(rng);
    if(!agree(tris, nodes.get(), {x, y, z}, {0.0f, -1.0f, 0.0f}, y * 2.0f)) ++bad;
    if(!agree(tris, nodes.get(), {x, y, z}, randDir(rng), 1000.0f)) ++bad;
  }
  CHECK(bad == 0);
}
