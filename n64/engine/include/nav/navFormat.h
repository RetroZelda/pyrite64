/**
* @copyright 2026 - Full-Frontal fork
* @license MIT
*/
// Fork: navigation meshes (docs/docs/manual/editor/components/navMesh.md). The layout of a baked navigation mesh
// asset. The editor writes it at build time (src/build/nav/navBake.cpp), big-endian like every asset; the engine
// borrows it in place (nav/navCore.h). Plain C++ without libdragon types, so the host tests use it as well.
//
// A mesh is convex polygons of up to six vertices, each with the polygon across every edge, plus links: one-way
// connections from a point on one polygon to a point on another that walking does not make (a climb, a drop, a
// jump, a door). A coarse grid over the mesh lists the polygons in each cell for point queries.
#pragma once
#include <cstdint>

namespace P64::Nav
{
  constexpr uint32_t MAGIC = 0x4E415631; // "NAV1"
  constexpr uint16_t FORMAT_VERSION = 1;
  constexpr uint32_t MAX_POLY_VERTS = 6;
  constexpr uint16_t NULL_IDX = 0xFFFF;

  // What a link is. The engine gives the kinds no meaning: the game decides who may take which.
  enum class LinkKind : uint8_t
  {
    Climb = 0, JumpDown = 1, JumpAcross = 2, Door = 3,
    Custom1 = 4, Custom2 = 5, Custom3 = 6, Custom4 = 7,
  };
  constexpr uint32_t LINK_KIND_COUNT = 8;

  namespace LinkFlag
  {
    constexpr uint8_t STARTS_OPEN = 1 << 0; // open when the mesh loads (a Nav Link's "Starts Open")
    constexpr uint8_t AUTO        = 1 << 1; // made by the baker (a drop off a ledge): no component behind it
    constexpr uint8_t REVERSE     = 1 << 2; // the way back of a link that goes both ways
  }

  // Everything is in the build's world frame (the frame the objects of the scene or prefab were written in).
  // At runtime the owner object's movement since the build is added as an offset (NavMesh component).
  struct Header
  {
    uint32_t magic;
    uint16_t version;
    uint16_t flags;
    float origin[3];        // position of vertex (0,0,0): the bake's minimum corner
    float cellSize;         // the x and z size of one vertex step
    float cellHeight;       // the y size of one vertex step
    float agentRadius;      // the body the mesh was baked for: walls are this far from the edges
    float agentHeight;
    float agentClimb;
    float boundsMax[3];     // the bake's maximum corner
    float gridCellSize;     // side of a grid cell (x and z)
    uint16_t vertCount;
    uint16_t polyCount;
    uint16_t linkCount;
    uint16_t gridW;         // grid cells along x
    uint16_t gridH;         // grid cells along z
    uint16_t gridRefCount;
    uint32_t offVerts;      // uint16 x, y, z per vertex: world = origin + (x * cellSize, y * cellHeight, z * cellSize)
    uint32_t offPolys;      // Poly per polygon
    uint32_t offLinkFirst;  // uint16 per polygon, plus one: polygon p's links are links[linkFirst[p]] to links[linkFirst[p + 1] - 1]
    uint32_t offLinks;      // Link per link, sorted by start polygon
    uint32_t offGridStart;  // uint16 per grid cell, plus one: cell c lists gridRefs[gridStart[c]] to gridRefs[gridStart[c + 1] - 1]
    uint32_t offGridRefs;   // uint16 polygon index per entry
    uint32_t reserved;
  };
  static_assert(sizeof(Header) == 96);

  struct Poly
  {
    uint16_t verts[MAX_POLY_VERTS]; // NULL_IDX past vertCount
    uint16_t neis[MAX_POLY_VERTS];  // the polygon across edge i (verts[i] to verts[i + 1]), NULL_IDX: no polygon (a wall or a ledge)
    uint16_t flags;
    uint8_t area;
    uint8_t vertCount;
  };
  static_assert(sizeof(Poly) == 28);

  struct Link
  {
    float start[3];    // where it leaves startPoly
    float end[3];      // where it arrives on endPoly
    float source[3];   // the Nav Link object's position, which the component finds it by (the start for baker links)
    float cost;        // multiplier on the link's length in a search
    uint16_t startPoly;
    uint16_t endPoly;
    uint8_t kind;      // LinkKind
    uint8_t flags;     // LinkFlag
    uint8_t userMask;  // who may take it: a request needs a common bit (game-defined), 0xFF: everyone
    uint8_t reserved;
  };
  static_assert(sizeof(Link) == 48);

  constexpr uint32_t align4(uint32_t v) { return (v + 3u) & ~3u; }
}
