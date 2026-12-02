#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace P64::Coll {

  // Collision asset layout, shared with the editor. Offsets are relative to the header;
  // all fields and BVH nodes are written big-endian. After the header come triangle
  // indices (3 x uint16_t), normals (3 x float), vertices (3 x float), then BVH nodes.
  // Each array after the indices starts at a 4-byte boundary. Runtime colliders borrow
  // these immutable arrays directly from the loaded asset.
  struct RawCollisionHeader {
    uint32_t triCount;
    uint32_t vertCount;
    float collScale;
    uint32_t bvhOffset;
  };
  static_assert(sizeof(RawCollisionHeader) == 16);

  // Preorder binary tree with exact float bounds. Internal nodes store the number
  // of nodes in their subtree, so a miss skips it without a traversal stack.
  // Leaves store the original triangle index; geometry never needs reordering.
  struct MeshBvhNode {
    float min[3];
    float max[3];
    uint32_t escapeOrTriangle;

    static constexpr uint32_t LEAF = 0x80000000u;
    bool isLeaf() const { return (escapeOrTriangle & LEAF) != 0; }
    uint16_t triangleIndex() const { return static_cast<uint16_t>(escapeOrTriangle); }
  };
  static_assert(sizeof(MeshBvhNode) == 28);

  constexpr uint32_t meshBvhNodeCount(uint16_t triangleCount) {
    return triangleCount ? uint32_t(triangleCount) * 2 - 1 : 0;
  }

  template<typename Intersects>
  int queryMeshBvh(const MeshBvhNode *nodes, uint32_t nodeCount,
    uint16_t *results, int maxResults, Intersects intersects)
  {
    if(!nodes || !results || maxResults <= 0) return 0;
    int count = 0;
    for(uint32_t i = 0; i < nodeCount && count < maxResults;) {
      const auto &node = nodes[i];
      if(!intersects(node)) {
        i += node.isLeaf() ? 1 : node.escapeOrTriangle;
      } else {
        if(node.isLeaf()) results[count++] = node.triangleIndex();
        ++i;
      }
    }
    return count;
  }

  // a ray direction component this small counts as parallel to the axis (FM_EPSILON, where Raycast clamps its invDir)
  constexpr float MESH_BVH_RAY_PARALLEL = 1e-4f;

  /// Where a ray enters a node's box (slab test), false when it misses the box or enters it beyond maxT. A ray
  /// starting inside the box enters at a negative distance. On an axis the ray runs parallel to (a floor ray
  /// straight down has x and z of 0) it is inside the slab or never: its clamped inverse would otherwise make it
  /// drift and miss boxes whose side it runs close to.
  inline bool meshBvhRayEnter(const MeshBvhNode &node, const float origin[3], const float dir[3], const float invDir[3],
    float maxT, float &tEnter)
  {
    float tMin = -3.0e38f, tMax = 3.0e38f;
    for(int axis = 0; axis < 3; ++axis) {
      if(std::fabs(dir[axis]) <= MESH_BVH_RAY_PARALLEL) {
        if(origin[axis] < node.min[axis] || origin[axis] > node.max[axis]) return false;
        continue;
      }
      const float t1 = (node.min[axis] - origin[axis]) * invDir[axis];
      const float t2 = (node.max[axis] - origin[axis]) * invDir[axis];
      tMin = std::max(tMin, std::min(t1, t2));
      tMax = std::min(tMax, std::max(t1, t2));
    }
    if(tMax < 0.0f || tMin > tMax || tMin > maxT) return false;
    tEnter = tMin;
    return true;
  }

  // The editor's median splits keep a mesh BVH under 17 levels (65535 triangles); the walk below holds at most one
  // waiting sibling per level.
  constexpr int MESH_BVH_RAY_STACK = 40;

  /**
   * The closest hit of a ray in a mesh BVH: the nearer child first, and no box that starts beyond the best hit so
   * far. Unlike collecting candidates with queryMeshBvh, it stops soon after the first hit and never misses the
   * nearest triangle.
   * hitTriangle(triangleIndex, maxT) tests one triangle and returns its hit distance, or a negative value when it
   * misses or hits beyond maxT. Returns the triangle hit, or -1 for none; bestT is then its distance.
   */
  template<typename HitTriangle>
  int raycastMeshBvh(const MeshBvhNode *nodes, uint32_t nodeCount, const float origin[3], const float dir[3],
    const float invDir[3], float maxT, float &bestT, HitTriangle hitTriangle)
  {
    struct Pending { uint32_t node; float tEnter; };
    Pending stack[MESH_BVH_RAY_STACK];
    int depth = 0;
    int best = -1;
    bestT = maxT;

    float tEnter;
    if(!nodes || nodeCount == 0 || !meshBvhRayEnter(nodes[0], origin, dir, invDir, bestT, tEnter)) return -1;
    stack[depth++] = {0, tEnter};

    while(depth > 0) {
      const Pending next = stack[--depth];
      if(next.tEnter > bestT) continue;    // a nearer hit was found after it was pushed
      const MeshBvhNode &node = nodes[next.node];

      if(node.isLeaf()) {
        const float t = hitTriangle(node.triangleIndex(), bestT);
        if(t >= 0.0f && t <= bestT) {
          bestT = t;
          best = node.triangleIndex();
        }
        continue;
      }

      // children in preorder: the left one right after its parent, the right one after the left subtree
      const uint32_t left = next.node + 1;
      const uint32_t right = left + (nodes[left].isLeaf() ? 1u : nodes[left].escapeOrTriangle);
      float tLeft = 0.0f, tRight = 0.0f;
      const bool hitLeft = meshBvhRayEnter(nodes[left], origin, dir, invDir, bestT, tLeft);
      const bool hitRight = right < nodeCount && meshBvhRayEnter(nodes[right], origin, dir, invDir, bestT, tRight);
      if(depth + 2 > MESH_BVH_RAY_STACK) {
        // cannot happen with an editor-built tree; go on with the nearer child rather than write past the stack
        if(hitLeft && (!hitRight || tLeft <= tRight)) stack[depth++] = {left, tLeft};
        else if(hitRight) stack[depth++] = {right, tRight};
        continue;
      }
      // the farther one first, so the nearer one comes off the stack next
      if(hitLeft && hitRight) {
        if(tLeft <= tRight) { stack[depth++] = {right, tRight}; stack[depth++] = {left, tLeft}; }
        else                { stack[depth++] = {left, tLeft};   stack[depth++] = {right, tRight}; }
      } else if(hitLeft) {
        stack[depth++] = {left, tLeft};
      } else if(hitRight) {
        stack[depth++] = {right, tRight};
      }
    }
    return best;
  }

}
