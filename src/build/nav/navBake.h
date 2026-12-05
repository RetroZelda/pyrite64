/**
* @copyright 2026 - Full-Frontal fork
* @license MIT
*/
// Fork: navigation meshes. Bakes a navigation mesh (n64/engine/include/nav/navFormat.h) from a triangle soup with
// Recast, adds the links (authored Nav Links, a climb's top found on the geometry, drops off ledges found along the
// mesh's edges) and the point grid, and writes the asset. Free of the editor's project classes: the build
// (navMeshBuilder.cpp) gathers the geometry, the host tests (tests/navMesh.cpp) feed it directly.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "glm/vec3.hpp"
#include "engine/include/nav/navFormat.h"

namespace Build::Nav
{
  struct Settings
  {
    float agentRadius{5.0f};      // walls stay this far from the mesh's edges
    float agentHeight{12.0f};     // less room than this under a ceiling is not walkable
    float agentClimb{3.0f};       // a step up or down this high is walked
    float maxSlope{35.0f};        // degrees
    float cellSize{5.0f / 3.0f};  // voxel size across
    float cellHeight{0.5f};       // voxel size up
    int minRegion{8};             // cells (side of a square): smaller islands are dropped
    int mergeRegion{20};          // cells: smaller regions merge into a neighbour
    float maxEdgeLen{60.0f};      // world units: longer mesh edges are split
    float maxEdgeError{1.3f};     // cells: how far a simplified edge may stray
    float dropLinkHeight{25.0f};  // a drop off a ledge up to this high gets a Jump Down link
    bool autoDropLinks{true};
    glm::vec3 boundsCenter{0.0f}; // Bake Bounds: only this box is baked (the Nav Mesh's object at its center)
    glm::vec3 boundsHalf{0.0f};   // half size per axis, 0: no limit on that axis
  };

  // A Nav Link component, in the build's world frame.
  struct LinkSource
  {
    glm::vec3 source{0.0f};       // the object's position: the link starts at the mesh nearest it
    glm::vec3 forward{0, 0, 1};   // the object's +Z: a climb faces into its wall
    glm::vec3 end{0.0f};          // End = Child: the first child's position
    bool hasEnd{false};
    bool endAuto{false};          // End = Auto (a climb): the top of the wall, found on the geometry
    uint8_t kind{0};              // P64::Nav::LinkKind
    bool bothWays{false};
    bool startsOpen{true};
    uint8_t userMask{0xFF};
    float cost{1.0f};
    float maxHeight{120.0f};       // End = Auto: the highest top searched
    std::string name{};           // the object's name, for messages
  };

  struct Input
  {
    std::vector<float> verts;     // x, y, z per vertex, the build's world frame
    std::vector<int> tris;        // three vertex indices per triangle
    std::vector<LinkSource> links;
    Settings settings{};
  };

  struct Stats
  {
    uint32_t triCount{0};
    uint32_t vertCount{0};
    uint32_t polyCount{0};
    uint32_t linkCount{0};        // directed links, both ways counted twice
    uint32_t authoredLinks{0};
    uint32_t autoLinks{0};
    uint32_t droppedLinks{0};     // authored links whose ends found no mesh
    uint32_t gridW{0}, gridH{0};
    uint32_t bytes{0};            // the asset
    uint32_t runtimeBytes{0};     // what the engine allocates for it besides the asset
    double bakeMs{0.0};
    glm::vec3 boundsMin{0.0f}, boundsMax{0.0f};
  };

  struct Result
  {
    bool ok{false};
    P64::Nav::Header header{};
    std::vector<uint16_t> verts;  // x, y, z per vertex
    std::vector<P64::Nav::Poly> polys;
    std::vector<uint16_t> linkFirst;
    std::vector<P64::Nav::Link> links;
    std::vector<uint16_t> gridStart;
    std::vector<uint16_t> gridRefs;
    Stats stats{};
    std::vector<std::string> warnings;
    std::string error;            // why ok is false
  };

  bool bake(const Input &in, Result &out);

  // A content hash of the input: the same geometry, links and settings give the same asset.
  uint64_t inputHash(const Input &in);

  // The asset's bytes in the N64's byte order (big-endian), as the build writes them.
  std::vector<uint8_t> toBigEndian(const Result &r);
  // The same in this machine's byte order, for the editor's preview queries and the host tests.
  std::vector<uint8_t> toNative(const Result &r);
}
