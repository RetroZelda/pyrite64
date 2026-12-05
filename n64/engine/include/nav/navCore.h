/**
* @copyright 2026 - Full-Frontal fork
* @license MIT
*/
// Fork: navigation meshes. The queries on a baked mesh (nav/navFormat.h): the nearest polygon to a point, a
// walk along the mesh in a straight line, the path search (A*, Dijkstra or greedy best-first, with a node budget
// and partial results) and the corners of a path (the funnel). Engine code written to also compile on the host
// (tests/navMesh.cpp): no libdragon types, no allocation. The engine side (nav/navMesh.h) adds the registry of
// loaded meshes, the components and the debug drawing.
#pragma once
#include <cstdint>
#include "navFormat.h"

#ifndef P64_NAV_MAX_NODES
  #define P64_NAV_MAX_NODES 512 // search nodes: the most polygons and link ends one search may open
#endif

namespace P64::Nav
{
  struct Vec3 { float x, y, z; }; // the layout of libdragon's fm_vec3_t

  // Pointers into a loaded asset (borrowed, never copied).
  struct MeshView
  {
    const Header* hdr{};
    const uint16_t* verts{};
    const Poly* polys{};
    const uint16_t* linkFirst{};
    const Link* links{};
    const uint16_t* gridStart{};
    const uint16_t* gridRefs{};
  };

  // Checks the magic, the version and that every array lies inside the data. false: not a mesh this engine reads.
  bool parse(const void* data, uint32_t size, MeshView &out);

  // One loaded mesh with what changed since the bake: where it is now, the obstacles over it, the links opened or
  // closed, and the scratch of the searches and point queries.
  struct MeshState
  {
    MeshView view{};
    Vec3 offset{0, 0, 0};      // added to every baked position
    Vec3* verts{};             // per vertex: its baked position, decoded once at init (the format packs it in 16 bits)
    float* polyBox{};          // per polygon: its baked bounds, min x y z then max x y z
    uint8_t* blocked{};        // per polygon: how many obstacles cover it (0: free)
    uint8_t* linkOpen{};       // per link: 1 open, 0 closed
    uint16_t* linkOwner{};     // per link: the Nav Link object that opens and closes it (0: none)
    uint16_t* stamp{};         // per polygon: visit stamp of the current point query
    uint16_t* searchStamp{};   // per polygon: visit stamp of the search (its own, so a query between its calls is safe)
    uint16_t* nodeOf{};        // per polygon: its node in the search
    uint16_t stampValue{0};
    uint16_t searchStampValue{0};

    // Bytes of the per-polygon and per-link arrays above, for a mesh with this view.
    static uint32_t scratchBytes(const MeshView &view);
    // Points the arrays into 'scratch' (scratchBytes() bytes, 4-byte aligned), decodes the vertices and the polygon
    // bounds, and sets every link to its start state.
    void init(const MeshView &view, void* scratch);
    // A fresh stamp for a point query (clears the stamps when the counter wraps).
    uint16_t nextStamp();
    // A fresh stamp for a search.
    uint16_t nextSearchStamp();

    uint16_t polyCount() const { return view.hdr ? view.hdr->polyCount : 0; }
    uint16_t linkCount() const { return view.hdr ? view.hdr->linkCount : 0; }
  };

  inline Vec3 vertexPos(const MeshState &mesh, uint16_t vert)     // world, offset applied
  {
    const Vec3 &v = mesh.verts[vert];
    return {v.x + mesh.offset.x, v.y + mesh.offset.y, v.z + mesh.offset.z};
  }
  Vec3 linkStart(const MeshState &mesh, uint16_t link);
  Vec3 linkEnd(const MeshState &mesh, uint16_t link);
  Vec3 linkSource(const MeshState &mesh, uint16_t link);
  Vec3 polyCenter(const MeshState &mesh, uint16_t poly);
  void polyBounds(const MeshState &mesh, uint16_t poly, Vec3 &bmin, Vec3 &bmax);
  void meshBounds(const MeshState &mesh, Vec3 &bmin, Vec3 &bmax); // the bake's bounds, offset applied

  // The height of the polygon's surface at (x, z), interpolated over its vertices. false: (x, z) is outside it.
  bool polyHeight(const MeshState &mesh, uint16_t poly, float x, float z, float &outY);
  // The point of the polygon closest to 'pos': inside it (seen from above) at its surface height, else on its edge.
  Vec3 closestPointOnPoly(const MeshState &mesh, uint16_t poly, const Vec3 &pos, bool *inside = nullptr);

  struct NearestResult
  {
    uint16_t poly{NULL_IDX};
    Vec3 point{0, 0, 0};       // on the polygon
    float distSq{0};
    bool inside{false};        // pos is over the polygon (seen from above)
  };
  // The polygon closest to 'pos' within 'extents' (half sizes of a box around it). Floors at the height of 'pos'
  // win over others: the distance is three-dimensional. false: no polygon in the box.
  bool findNearestPoly(MeshState &mesh, const Vec3 &pos, const Vec3 &extents, NearestResult &out);
  // Is pos over polygon 'poly' (seen from above), with the polygon's height there within maxDy of pos.y? 'out' is
  // that point. The cheap test of a polygon an agent stood on last time, before a findNearestPoly.
  bool pointOnPoly(const MeshState &mesh, uint16_t poly, const Vec3 &pos, float maxDy, Vec3 &out);

  // Which links a search may take, and how blocked polygons count.
  struct Filter
  {
    uint8_t userMask{0xFF};    // a link needs a bit in common with its userMask
    uint8_t linkKinds{0xFF};   // a bit per LinkKind
    float maxDrop{1.0e30f};    // Jump Down links higher than this are not taken
    float maxJump{1.0e30f};    // Jump Across links longer than this (seen from above) are not taken
    float linkCostScale{1.0f}; // all link costs times this
    bool ignoreObstacles{false};
  };

  bool polyPassable(const MeshState &mesh, uint16_t poly, const Filter &filter);
  bool linkPassable(const MeshState &mesh, uint16_t link, const Filter &filter);

  struct RaycastResult
  {
    float t{1.0f};             // 0..1 along start -> end where it stopped (1: reached the end)
    Vec3 hitNormal{0, 0, 0};   // the edge it stopped at (planar, unit), when hit
    uint16_t endPoly{NULL_IDX};// the polygon it ended on
    uint16_t visited{0};       // polygons crossed
    bool hit{false};           // stopped at a wall, a ledge or a blocked polygon before the end
  };
  // Walks the mesh from 'start' (on startPoly) toward 'end' in a straight line, seen from above: across shared
  // edges, stopping at the first edge with no polygon behind it (or a blocked one). Links are never taken.
  // false: invalid start polygon.
  bool raycast(MeshState &mesh, uint16_t startPoly, const Vec3 &start, const Vec3 &end, const Filter &filter,
               RaycastResult &out);

  enum class Planner : uint8_t { AStar = 0, Dijkstra = 1, Greedy = 2 };

  // One step of a path: the polygon, and the link that led into it (NULL_IDX: from the previous polygon over an edge).
  struct PathStep
  {
    uint16_t poly;
    uint16_t link;
  };

  enum PathStatus : uint8_t
  {
    PATH_FAILED   = 0, // no path: invalid polygons, or the start is blocked in
    PATH_COMPLETE = 1, // reaches the goal polygon
    PATH_PARTIAL  = 2, // stops short: the node budget ran out, the goal is unreachable, or the steps did not fit
  };

  struct SearchParams
  {
    Planner planner{Planner::AStar};
    uint16_t maxNodes{150};       // nodes the search may open (at most P64_NAV_MAX_NODES)
    float heuristicScale{0.999f}; // A*: a hair under 1 keeps the heuristic admissible
  };

  struct SearchResult
  {
    uint8_t status{PATH_FAILED};
    bool unreachable{false};      // partial because the search ran out of polygons: no way reaches the goal (with
                                  // this filter, the links and obstacles as they were); the path is the way closest
    uint16_t stepCount{0};
    uint16_t nodesUsed{0};
    uint16_t expanded{0};         // polygons it expanded (the work it did)
    Vec3 endPos{0, 0, 0};         // the goal, or for a partial path the point of its last polygon closest to the goal
  };

  // Searches from startPos on startPoly to endPos on endPoly. Writes at most maxSteps steps, from the start; a path
  // longer than that is cut and reported partial (walk it, then ask again from its end). Ends a search in progress.
  SearchResult findPath(MeshState &mesh, uint16_t startPoly, const Vec3 &startPos, uint16_t endPoly, const Vec3 &endPos,
                        const Filter &filter, const SearchParams &params, PathStep* steps, uint16_t maxSteps);

  // ── a search over several calls (a budget of polygons per tick) ─────────────────────────────────
  // One search at a time: begin it, expand some polygons per call until it is done, then read its steps. Point queries
  // and straight walks may run between the calls (the search has its own stamps). A mesh that changes in between (an
  // obstacle, a link closed) is searched as it is at each call; one that goes away needs cancelSearch() first.
  bool beginSearch(MeshState &mesh, uint16_t startPoly, const Vec3 &startPos, uint16_t endPoly, const Vec3 &endPos,
                   const Filter &filter, const SearchParams &params); // false: invalid polygons (nothing begun)
  uint32_t continueSearch(uint32_t maxPolys);  // expands at most maxPolys polygons, returns how many it did
  bool searchActive();                          // begun, not finished or cancelled
  bool searchDone();                            // goal reached, budget spent or nothing left: finishSearch() answers
  const MeshState* searchMesh();                // the mesh of the active search
  SearchResult finishSearch(PathStep* steps, uint16_t maxSteps); // the answer; ends the search
  void cancelSearch();

  namespace CornerFlag
  {
    constexpr uint8_t END       = 1 << 0; // the last corner of the path (the goal, or the end of a partial path)
    constexpr uint8_t LINK      = 1 << 1; // a link starts here: 'link' says which, its end is the next corner
    constexpr uint8_t PARTIAL   = 1 << 2; // with END: the path stops short of its goal
    constexpr uint8_t LINK_END  = 1 << 3; // the end of the link of the corner before
  }

  struct Corner
  {
    Vec3 pos;
    uint16_t link;   // with LINK: the link to cross
    uint8_t flags;   // CornerFlag
    uint8_t kind;    // with LINK: its LinkKind
  };

  // The corners of a path from 'start' (the agent, on steps[0].poly) to 'end' (on the last step's polygon): the
  // points where it turns, pulled tight along the shared edges (the funnel), with each link's start and end. Writes
  // at most maxOut corners and returns how many. 'start' itself is not a corner.
  uint16_t straightPath(const MeshState &mesh, const Vec3 &start, const Vec3 &end, const PathStep* steps,
                        uint16_t stepCount, bool partial, Corner* out, uint16_t maxOut);

  // Marks the polygons whose bounds overlap a box (world, axis-aligned) as covered by one more obstacle (delta +1)
  // or one less (delta -1). Returns how many polygons it changed.
  uint16_t applyObstacle(MeshState &mesh, const Vec3 &bmin, const Vec3 &bmax, int delta);
}
