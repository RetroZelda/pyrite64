/**
* @copyright 2026 - Full-Frontal fork
* @license MIT
*/
// Fork: navigation meshes, see navBake.h. Recast (vendored/recastnavigation) turns the triangles into convex
// polygons: rasterize, keep what an agent stands on and fits under, shrink it by the agent's radius, cut it into
// regions, trace and simplify their outlines, and fill those with polygons of up to six vertices.
#include "navBake.h"
#include "engine/include/nav/navCore.h"

#include "Recast.h"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstring>
#include <memory>

#include "glm/geometric.hpp"

namespace Build::Nav
{
  namespace
  {
    namespace PN = P64::Nav;

    constexpr glm::vec3 UP{0.0f, 1.0f, 0.0f};
    constexpr float DROP_SAMPLE_SPACING = 20.0f;   // one drop probe per this much ledge
    constexpr uint32_t MAX_AUTO_LINKS = 1024;
    constexpr uint32_t MAX_GRID_CELLS = 4096;
    constexpr uint64_t MAX_BAKE_CELLS = 12'000'000; // voxel columns, under Recast's 24-bit span index with room for floors above

    class LogCtx : public rcContext
    {
      public:
        std::vector<std::string> messages{};
        LogCtx() : rcContext(true) {}
      protected:
        void doLog(const rcLogCategory category, const char* msg, const int len) override {
          if(category == RC_LOG_ERROR || category == RC_LOG_WARNING) messages.emplace_back(msg, (size_t)len);
        }
    };

    template<typename T, void(*FREE)(T*)>
    struct RcPtr
    {
      T* ptr{nullptr};
      ~RcPtr() { if(ptr) FREE(ptr); }
      T* operator->() const { return ptr; }
      T& operator*() const { return *ptr; }
    };

    // ── the triangle soup, with a grid for the short probe rays the links need ────────────────────

    class Soup
    {
      public:
        Soup(const std::vector<float> &verts, const std::vector<int> &tris) : v{verts}, t{tris}
        {
          const size_t triCount = t.size() / 3;
          if(triCount == 0) return;
          float maxX = -1e30f, maxZ = -1e30f;
          minX = 1e30f; minZ = 1e30f;
          for(size_t i = 0; i + 2 < v.size(); i += 3) {
            minX = std::min(minX, v[i]); maxX = std::max(maxX, v[i]);
            minZ = std::min(minZ, v[i + 2]); maxZ = std::max(maxZ, v[i + 2]);
          }
          cell = std::max(16.0f, std::sqrt((maxX - minX) * (maxZ - minZ) / (float)std::max<size_t>(triCount, 1)) * 2.0f);
          w = std::max(1, (int)std::ceil((maxX - minX) / cell) + 1);
          h = std::max(1, (int)std::ceil((maxZ - minZ) / cell) + 1);
          std::vector<std::vector<uint32_t>> cells((size_t)w * h);
          for(size_t tri = 0; tri < triCount; ++tri) {
            float tminX = 1e30f, tmaxX = -1e30f, tminZ = 1e30f, tmaxZ = -1e30f;
            for(int k = 0; k < 3; ++k) {
              const float* p = &v[(size_t)t[tri * 3 + k] * 3];
              tminX = std::min(tminX, p[0]); tmaxX = std::max(tmaxX, p[0]);
              tminZ = std::min(tminZ, p[2]); tmaxZ = std::max(tmaxZ, p[2]);
            }
            const int x0 = cellX(tminX), x1 = cellX(tmaxX), z0 = cellZ(tminZ), z1 = cellZ(tmaxZ);
            for(int cz = z0; cz <= z1; ++cz) for(int cx = x0; cx <= x1; ++cx) cells[(size_t)cz * w + cx].push_back((uint32_t)tri);
          }
          start.assign(cells.size() + 1, 0);
          for(size_t c = 0; c < cells.size(); ++c) start[c + 1] = start[c] + (uint32_t)cells[c].size();
          refs.reserve(start.back());
          for(auto &c : cells) refs.insert(refs.end(), c.begin(), c.end());
          stamp.assign(triCount, 0);
        }

        // the nearest hit of the segment o + d * [0, maxT] (d a unit vector), both faces count
        bool ray(const glm::vec3 &o, const glm::vec3 &d, float maxT, float &outT) const
        {
          if(refs.empty()) return false;
          const glm::vec3 e = o + d * maxT;
          const int x0 = cellX(std::min(o.x, e.x)), x1 = cellX(std::max(o.x, e.x));
          const int z0 = cellZ(std::min(o.z, e.z)), z1 = cellZ(std::max(o.z, e.z));
          if(++stampValue == 0) { std::fill(stamp.begin(), stamp.end(), 0); stampValue = 1; }
          bool hit = false;
          outT = maxT;
          for(int cz = z0; cz <= z1; ++cz) {
            for(int cx = x0; cx <= x1; ++cx) {
              const size_t c = (size_t)cz * w + cx;
              for(uint32_t r = start[c]; r < start[c + 1]; ++r) {
                const uint32_t tri = refs[r];
                if(stamp[tri] == stampValue) continue;
                stamp[tri] = stampValue;
                float tt;
                if(rayTri(o, d, tri, tt) && tt <= outT) { outT = tt; hit = true; }
              }
            }
          }
          return hit;
        }

      private:
        const std::vector<float> &v;
        const std::vector<int> &t;
        float minX{0}, minZ{0}, cell{16};
        int w{0}, h{0};
        std::vector<uint32_t> start{}, refs{};
        mutable std::vector<uint32_t> stamp{};
        mutable uint32_t stampValue{0};

        int cellX(float x) const { return std::clamp((int)std::floor((x - minX) / cell), 0, w - 1); }
        int cellZ(float z) const { return std::clamp((int)std::floor((z - minZ) / cell), 0, h - 1); }

        // Moller-Trumbore
        bool rayTri(const glm::vec3 &o, const glm::vec3 &d, uint32_t tri, float &tt) const
        {
          auto vert = [&](int k) { const float* p = &v[(size_t)t[tri * 3 + k] * 3]; return glm::vec3{p[0], p[1], p[2]}; };
          const glm::vec3 a = vert(0), b = vert(1), c = vert(2);
          const glm::vec3 e1 = b - a, e2 = c - a;
          const glm::vec3 pv = glm::cross(d, e2);
          const float det = glm::dot(e1, pv);
          if(std::fabs(det) < 1e-8f) return false;
          const float inv = 1.0f / det;
          const glm::vec3 tv = o - a;
          const float u = glm::dot(tv, pv) * inv;
          if(u < 0.0f || u > 1.0f) return false;
          const glm::vec3 qv = glm::cross(tv, e1);
          const float vv = glm::dot(d, qv) * inv;
          if(vv < 0.0f || u + vv > 1.0f) return false;
          tt = glm::dot(e2, qv) * inv;
          return tt >= 0.0f;
        }
    };

    // ── layout ─────────────────────────────────────────────────────────────────────────────────

    void finalizeLayout(Result &r)
    {
      PN::Header &h = r.header;
      h.magic = PN::MAGIC;
      h.version = PN::FORMAT_VERSION;
      h.vertCount = (uint16_t)(r.verts.size() / 3);
      h.polyCount = (uint16_t)r.polys.size();
      h.linkCount = (uint16_t)r.links.size();
      h.gridRefCount = (uint16_t)r.gridRefs.size();
      const uint32_t cells = (uint32_t)h.gridW * h.gridH;
      h.offVerts = (uint32_t)sizeof(PN::Header);
      h.offPolys = PN::align4(h.offVerts + h.vertCount * 6u);
      h.offLinkFirst = h.offPolys + h.polyCount * (uint32_t)sizeof(PN::Poly);
      h.offLinks = PN::align4(h.offLinkFirst + (h.polyCount + 1u) * 2u);
      h.offGridStart = h.offLinks + h.linkCount * (uint32_t)sizeof(PN::Link);
      h.offGridRefs = PN::align4(h.offGridStart + (cells + 1u) * 2u);
      h.reserved = 0;
      r.stats.bytes = PN::align4(h.offGridRefs + h.gridRefCount * 2u);
    }

    template<bool BIG>
    struct Writer
    {
      std::vector<uint8_t> d{};
      template<typename T> void put(T value)
      {
        uint8_t b[sizeof(T)];
        if constexpr (std::is_same_v<T, float>) {
          uint32_t u;
          std::memcpy(&u, &value, 4);
          std::memcpy(b, &u, 4);
        } else {
          std::memcpy(b, &value, sizeof(T));
        }
        if constexpr (BIG) {
          if constexpr (std::endian::native == std::endian::little) std::reverse(b, b + sizeof(T));
        }
        d.insert(d.end(), b, b + sizeof(T));
      }
      void padTo(uint32_t pos) { while(d.size() < pos) d.push_back(0); }
    };

    template<bool BIG>
    std::vector<uint8_t> serialize(const Result &r)
    {
      Writer<BIG> w{};
      const PN::Header &h = r.header;
      w.put(h.magic); w.put(h.version); w.put(h.flags);
      for(float f : h.origin) w.put(f);
      w.put(h.cellSize); w.put(h.cellHeight);
      w.put(h.agentRadius); w.put(h.agentHeight); w.put(h.agentClimb);
      for(float f : h.boundsMax) w.put(f);
      w.put(h.gridCellSize);
      w.put(h.vertCount); w.put(h.polyCount); w.put(h.linkCount);
      w.put(h.gridW); w.put(h.gridH); w.put(h.gridRefCount);
      w.put(h.offVerts); w.put(h.offPolys); w.put(h.offLinkFirst); w.put(h.offLinks);
      w.put(h.offGridStart); w.put(h.offGridRefs); w.put(h.reserved);

      w.padTo(h.offVerts);
      for(uint16_t v : r.verts) w.put(v);
      w.padTo(h.offPolys);
      for(const auto &p : r.polys) {
        for(uint16_t v : p.verts) w.put(v);
        for(uint16_t n : p.neis) w.put(n);
        w.put(p.flags); w.put(p.area); w.put(p.vertCount);
      }
      w.padTo(h.offLinkFirst);
      for(uint16_t v : r.linkFirst) w.put(v);
      w.padTo(h.offLinks);
      for(const auto &l : r.links) {
        for(float f : l.start) w.put(f);
        for(float f : l.end) w.put(f);
        for(float f : l.source) w.put(f);
        w.put(l.cost);
        w.put(l.startPoly); w.put(l.endPoly);
        w.put(l.kind); w.put(l.flags); w.put(l.userMask); w.put(l.reserved);
      }
      w.padTo(h.offGridStart);
      for(uint16_t v : r.gridStart) w.put(v);
      w.padTo(h.offGridRefs);
      for(uint16_t v : r.gridRefs) w.put(v);
      w.padTo(r.stats.bytes);
      return std::move(w.d);
    }

    // ── the grid ───────────────────────────────────────────────────────────────────────────────

    glm::vec3 vertWorld(const Result &r, uint16_t v)
    {
      const PN::Header &h = r.header;
      return {
        h.origin[0] + (float)r.verts[v * 3u] * h.cellSize,
        h.origin[1] + (float)r.verts[v * 3u + 1] * h.cellHeight,
        h.origin[2] + (float)r.verts[v * 3u + 2] * h.cellSize,
      };
    }

    bool buildGrid(Result &r)
    {
      PN::Header &h = r.header;
      const float sizeX = std::max(h.boundsMax[0] - h.origin[0], 1.0f);
      const float sizeZ = std::max(h.boundsMax[2] - h.origin[2], 1.0f);
      float cell = std::max(8.0f, std::sqrt(sizeX * sizeZ / (float)std::max<size_t>(r.polys.size(), 1)) * 1.5f);
      for(int attempt = 0; attempt < 16; ++attempt, cell *= 1.5f) {
        const uint32_t gw = std::max(1u, (uint32_t)std::ceil(sizeX / cell));
        const uint32_t gh = std::max(1u, (uint32_t)std::ceil(sizeZ / cell));
        if(gw * gh > MAX_GRID_CELLS || gw > 0xFFFF || gh > 0xFFFF) continue;
        std::vector<std::vector<uint16_t>> cells((size_t)gw * gh);
        size_t refCount = 0;
        for(size_t p = 0; p < r.polys.size(); ++p) {
          const auto &poly = r.polys[p];
          float minX = 1e30f, maxX = -1e30f, minZ = 1e30f, maxZ = -1e30f;
          for(uint32_t i = 0; i < poly.vertCount; ++i) {
            const glm::vec3 v = vertWorld(r, poly.verts[i]);
            minX = std::min(minX, v.x); maxX = std::max(maxX, v.x);
            minZ = std::min(minZ, v.z); maxZ = std::max(maxZ, v.z);
          }
          const int x0 = std::clamp((int)std::floor((minX - h.origin[0]) / cell), 0, (int)gw - 1);
          const int x1 = std::clamp((int)std::floor((maxX - h.origin[0]) / cell), 0, (int)gw - 1);
          const int z0 = std::clamp((int)std::floor((minZ - h.origin[2]) / cell), 0, (int)gh - 1);
          const int z1 = std::clamp((int)std::floor((maxZ - h.origin[2]) / cell), 0, (int)gh - 1);
          for(int cz = z0; cz <= z1; ++cz) {
            for(int cx = x0; cx <= x1; ++cx) {
              cells[(size_t)cz * gw + cx].push_back((uint16_t)p);
              ++refCount;
            }
          }
        }
        if(refCount > 0xFFFF) continue;
        h.gridW = (uint16_t)gw;
        h.gridH = (uint16_t)gh;
        h.gridCellSize = cell;
        r.gridStart.assign(cells.size() + 1, 0);
        r.gridRefs.clear();
        for(size_t c = 0; c < cells.size(); ++c) {
          r.gridStart[c + 1] = (uint16_t)(r.gridStart[c] + cells[c].size());
          r.gridRefs.insert(r.gridRefs.end(), cells[c].begin(), cells[c].end());
        }
        return true;
      }
      return false;
    }

    uint64_t fnv(uint64_t h, const void* data, size_t len)
    {
      const auto* p = static_cast<const uint8_t*>(data);
      for(size_t i = 0; i < len; ++i) {
        h ^= p[i];
        h *= 0x100000001B3ull;
      }
      return h;
    }

    template<typename T> uint64_t fnvVal(uint64_t h, const T &v) { return fnv(h, &v, sizeof(T)); }

    glm::vec3 flat(const glm::vec3 &v) { return {v.x, 0.0f, v.z}; }
  }

  uint64_t inputHash(const Input &in)
  {
    uint64_t h = 0xCBF29CE484222325ull;
    h = fnvVal(h, (uint32_t)PN::FORMAT_VERSION);
    h = fnv(h, in.verts.data(), in.verts.size() * sizeof(float));
    h = fnv(h, in.tris.data(), in.tris.size() * sizeof(int));
    const Settings &s = in.settings;
    h = fnvVal(h, s.agentRadius); h = fnvVal(h, s.agentHeight); h = fnvVal(h, s.agentClimb);
    h = fnvVal(h, s.maxSlope); h = fnvVal(h, s.cellSize); h = fnvVal(h, s.cellHeight);
    h = fnvVal(h, s.minRegion); h = fnvVal(h, s.mergeRegion); h = fnvVal(h, s.maxEdgeLen);
    h = fnvVal(h, s.maxEdgeError); h = fnvVal(h, s.dropLinkHeight); h = fnvVal(h, (uint8_t)s.autoDropLinks);
    h = fnvVal(h, s.boundsCenter); h = fnvVal(h, s.boundsHalf);
    for(const auto &l : in.links) {
      h = fnvVal(h, l.source); h = fnvVal(h, l.forward); h = fnvVal(h, l.end);
      h = fnvVal(h, (uint8_t)l.hasEnd); h = fnvVal(h, (uint8_t)l.endAuto); h = fnvVal(h, l.kind);
      h = fnvVal(h, (uint8_t)l.bothWays); h = fnvVal(h, (uint8_t)l.startsOpen); h = fnvVal(h, l.userMask);
      h = fnvVal(h, l.cost); h = fnvVal(h, l.maxHeight);
    }
    return h;
  }

  std::vector<uint8_t> toBigEndian(const Result &r) { return serialize<true>(r); }
  std::vector<uint8_t> toNative(const Result &r) { return serialize<false>(r); }

  bool bake(const Input &in, Result &out)
  {
    out = Result{};
    const auto timeStart = std::chrono::steady_clock::now();
    const Settings &s = in.settings;
    const int vertCount = (int)(in.verts.size() / 3);
    const int triCount = (int)(in.tris.size() / 3);
    out.stats.triCount = (uint32_t)triCount;

    if(triCount == 0) { out.error = "no collision geometry under the Nav Mesh"; return false; }
    for(int idx : in.tris) {
      if(idx < 0 || idx >= vertCount) { out.error = "a triangle points at a vertex that does not exist"; return false; }
    }
    if(!(s.cellSize > 0.0f) || !(s.cellHeight > 0.0f) || !(s.agentRadius >= 0.0f) || !(s.agentHeight > 0.0f)) {
      out.error = "the cell size, cell height and agent height must be above 0";
      return false;
    }

    // ── Recast ─────────────────────────────────────────────────────────────────────────────────
    LogCtx ctx{};
    rcConfig cfg{};
    cfg.cs = s.cellSize;
    cfg.ch = s.cellHeight;
    cfg.walkableSlopeAngle = s.maxSlope;
    cfg.walkableHeight = std::max(3, (int)std::ceil(s.agentHeight / cfg.ch));
    cfg.walkableClimb = std::max(0, (int)std::floor(s.agentClimb / cfg.ch));
    cfg.walkableRadius = std::max(0, (int)std::ceil(s.agentRadius / cfg.cs));
    cfg.maxEdgeLen = std::max(0, (int)(s.maxEdgeLen / cfg.cs));
    cfg.maxSimplificationError = s.maxEdgeError;
    cfg.minRegionArea = s.minRegion * s.minRegion;
    cfg.mergeRegionArea = s.mergeRegion * s.mergeRegion;
    cfg.maxVertsPerPoly = (int)PN::MAX_POLY_VERTS;
    cfg.borderSize = 0;
    rcCalcBounds(in.verts.data(), vertCount, cfg.bmin, cfg.bmax);
    // a little room around the geometry, so its outer edges are never cut by the grid
    for(int a = 0; a < 3; a += 2) { cfg.bmin[a] -= cfg.cs * 2.0f; cfg.bmax[a] += cfg.cs * 2.0f; }
    cfg.bmax[1] += s.agentHeight;
    // Bake Bounds: Recast clips the triangles to the box
    for(int a = 0; a < 3; ++a) {
      if(!(s.boundsHalf[a] > 0.0f)) continue;
      cfg.bmin[a] = std::max(cfg.bmin[a], s.boundsCenter[a] - s.boundsHalf[a]);
      cfg.bmax[a] = std::min(cfg.bmax[a], s.boundsCenter[a] + s.boundsHalf[a] + (a == 1 ? s.agentHeight : 0.0f));
      if(cfg.bmax[a] <= cfg.bmin[a]) {
        out.error = "the Bake Bounds hold no collision geometry";
        return false;
      }
    }
    if((cfg.bmax[1] - cfg.bmin[1]) / cfg.ch > 8000.0f) {
      // span heights are 13 bits: a level this tall needs coarser height cells
      const float ch = (cfg.bmax[1] - cfg.bmin[1]) / 8000.0f;
      out.warnings.push_back("the level is " + std::to_string((int)(cfg.bmax[1] - cfg.bmin[1])) +
        " high: Cell Height raised to " + std::to_string(ch));
      cfg.ch = ch;
      cfg.walkableHeight = std::max(3, (int)std::ceil(s.agentHeight / cfg.ch));
      cfg.walkableClimb = std::max(0, (int)std::floor(s.agentClimb / cfg.ch));
    }
    rcCalcGridSize(cfg.bmin, cfg.bmax, cfg.cs, &cfg.width, &cfg.height);
    // Recast indexes the spans of a mesh with 24 bits: a level this wide needs coarser cells
    const uint64_t cells = (uint64_t)cfg.width * (uint64_t)cfg.height;
    if(cells > MAX_BAKE_CELLS) {
      cfg.cs *= std::sqrt((float)cells / (float)MAX_BAKE_CELLS) * 1.02f;
      cfg.walkableRadius = std::max(0, (int)std::ceil(s.agentRadius / cfg.cs));
      cfg.maxEdgeLen = std::max(0, (int)(s.maxEdgeLen / cfg.cs));
      rcCalcGridSize(cfg.bmin, cfg.bmax, cfg.cs, &cfg.width, &cfg.height);
      out.warnings.push_back("the level is " + std::to_string((int)(cfg.bmax[0] - cfg.bmin[0])) + " x " +
        std::to_string((int)(cfg.bmax[2] - cfg.bmin[2])) + " across: Cell Size raised to " + std::to_string(cfg.cs));
    }

    auto fail = [&](const char* step) {
      out.error = std::string("Recast failed: ") + step;
      for(auto &m : ctx.messages) out.error += "; " + m;
      return false;
    };

    RcPtr<rcHeightfield, rcFreeHeightField> hf{rcAllocHeightfield()};
    if(!hf.ptr || !rcCreateHeightfield(&ctx, *hf, cfg.width, cfg.height, cfg.bmin, cfg.bmax, cfg.cs, cfg.ch))
      return fail("the heightfield");
    std::vector<unsigned char> areas((size_t)triCount, 0);
    rcMarkWalkableTriangles(&ctx, cfg.walkableSlopeAngle, in.verts.data(), vertCount, in.tris.data(), triCount, areas.data());
    if(!rcRasterizeTriangles(&ctx, in.verts.data(), vertCount, in.tris.data(), areas.data(), triCount, *hf, cfg.walkableClimb))
      return fail("rasterizing");
    rcFilterLowHangingWalkableObstacles(&ctx, cfg.walkableClimb, *hf);
    rcFilterLedgeSpans(&ctx, cfg.walkableHeight, cfg.walkableClimb, *hf);
    rcFilterWalkableLowHeightSpans(&ctx, cfg.walkableHeight, *hf);

    if((uint64_t)rcGetHeightFieldSpanCount(&ctx, *hf) >= (1ull << 24)) {
      out.error = "the level has more than 16 million walkable cells: raise the Cell Size";
      return false;
    }
    RcPtr<rcCompactHeightfield, rcFreeCompactHeightfield> chf{rcAllocCompactHeightfield()};
    if(!chf.ptr || !rcBuildCompactHeightfield(&ctx, cfg.walkableHeight, cfg.walkableClimb, *hf, *chf))
      return fail("the compact heightfield");
    if(!rcErodeWalkableArea(&ctx, cfg.walkableRadius, *chf)) return fail("eroding by the agent radius");
    if(!rcBuildDistanceField(&ctx, *chf)) return fail("the distance field");
    if(!rcBuildRegions(&ctx, *chf, 0, cfg.minRegionArea, cfg.mergeRegionArea)) return fail("the regions");

    RcPtr<rcContourSet, rcFreeContourSet> cset{rcAllocContourSet()};
    if(!cset.ptr || !rcBuildContours(&ctx, *chf, cfg.maxSimplificationError, cfg.maxEdgeLen, *cset))
      return fail("the contours");
    RcPtr<rcPolyMesh, rcFreePolyMesh> pmesh{rcAllocPolyMesh()};
    if(!pmesh.ptr || !rcBuildPolyMesh(&ctx, *cset, cfg.maxVertsPerPoly, *pmesh)) return fail("the polygons");

    if(pmesh->npolys == 0) {
      out.error = "no walkable ground: check the agent size, the slope and the Layers (" +
        std::to_string(cfg.width) + " x " + std::to_string(cfg.height) + " cells, " + std::to_string(chf->spanCount) +
        " walkable spans, " + std::to_string(cset->nconts) + " outlines)";
      for(auto &m : ctx.messages) out.error += "; " + m;
      return false;
    }
    if(pmesh->nverts >= 0xFFFF || pmesh->npolys >= 0xFFFF) {
      out.error = "too many polygons (" + std::to_string(pmesh->npolys) + "): raise the Cell Size or the Max Edge Length";
      return false;
    }

    // ── into this engine's format ──────────────────────────────────────────────────────────────
    PN::Header &h = out.header;
    for(int a = 0; a < 3; ++a) {
      h.origin[a] = pmesh->bmin[a];
      h.boundsMax[a] = pmesh->bmax[a];
    }
    h.cellSize = pmesh->cs;
    h.cellHeight = pmesh->ch;
    h.agentRadius = s.agentRadius;
    h.agentHeight = s.agentHeight;
    h.agentClimb = s.agentClimb;
    out.verts.assign(pmesh->verts, pmesh->verts + pmesh->nverts * 3);

    const int nvp = pmesh->nvp;
    out.polys.resize((size_t)pmesh->npolys);
    for(int p = 0; p < pmesh->npolys; ++p) {
      const unsigned short* src = &pmesh->polys[(size_t)p * nvp * 2];
      PN::Poly poly{};
      std::fill(std::begin(poly.verts), std::end(poly.verts), PN::NULL_IDX);
      std::fill(std::begin(poly.neis), std::end(poly.neis), PN::NULL_IDX);
      int n = 0;
      for(int j = 0; j < nvp && j < (int)PN::MAX_POLY_VERTS; ++j) {
        if(src[j] == RC_MESH_NULL_IDX) break;
        poly.verts[j] = src[j];
        ++n;
      }
      for(int j = 0; j < n; ++j) {
        const unsigned short nb = src[nvp + j];
        poly.neis[j] = (nb == RC_MESH_NULL_IDX || (nb & 0x8000)) ? PN::NULL_IDX : nb;
      }
      poly.vertCount = (uint8_t)n;
      poly.area = pmesh->areas[p];
      poly.flags = 0;
      out.polys[(size_t)p] = poly;
    }
    if(!buildGrid(out)) {
      out.error = "the point grid does not fit: raise the Cell Size";
      return false;
    }

    // a mesh without links, to find the polygons under the links' ends with the engine's own query
    out.linkFirst.assign(out.polys.size() + 1, 0);
    finalizeLayout(out);
    std::vector<uint8_t> blob = toNative(out);
    PN::MeshView view{};
    if(!PN::parse(blob.data(), (uint32_t)blob.size(), view)) {
      out.error = "the baked mesh does not read back (internal error)";
      return false;
    }
    std::vector<uint8_t> scratch(PN::MeshState::scratchBytes(view) + 2);
    PN::MeshState mesh{};
    mesh.init(view, scratch.data());

    auto snap = [&](const glm::vec3 &p, float across, float up, uint16_t &poly, glm::vec3 &onMesh) {
      PN::NearestResult nr{};
      if(!PN::findNearestPoly(mesh, {p.x, p.y, p.z}, {across, up, across}, nr)) return false;
      poly = nr.poly;
      onMesh = {nr.point.x, nr.point.y, nr.point.z};
      return true;
    };

    Soup soup{in.verts, in.tris};
    std::vector<PN::Link> links{};

    auto makeLink = [](const glm::vec3 &a, const glm::vec3 &b, const glm::vec3 &src, uint16_t pa, uint16_t pb,
                       uint8_t kind, uint8_t flags, uint8_t mask, float cost) {
      PN::Link l{};
      l.start[0] = a.x; l.start[1] = a.y; l.start[2] = a.z;
      l.end[0] = b.x; l.end[1] = b.y; l.end[2] = b.z;
      l.source[0] = src.x; l.source[1] = src.y; l.source[2] = src.z;
      l.cost = cost;
      l.startPoly = pa;
      l.endPoly = pb;
      l.kind = kind;
      l.flags = flags;
      l.userMask = mask;
      return l;
    };

    // ── authored links ─────────────────────────────────────────────────────────────────────────
    for(const auto &src : in.links) {
      const std::string who = "Nav Link '" + src.name + "'";
      const float across = s.agentRadius * 2.0f + s.cellSize * 2.0f;
      uint16_t startPoly = PN::NULL_IDX, endPoly = PN::NULL_IDX;
      glm::vec3 startPos{}, endPos{};

      if(src.endAuto) {
        // a climb: its foot is in front of the wall, its top is found by rays into the wall at rising heights
        glm::vec3 fwd = flat(src.forward);
        if(glm::length(fwd) < 1e-4f) {
          out.warnings.push_back(who + ": its arrow points straight up or down, so it has no wall to climb");
          ++out.stats.droppedLinks;
          continue;
        }
        fwd = glm::normalize(fwd);
        const glm::vec3 foot = src.source - fwd * (s.agentRadius + 1.0f);
        // a wall's object may stand a little below or above the ground in front of it
        if(!snap(foot, across, s.agentHeight * 2.0f, startPoly, startPos)) {
          std::string where = " at (" + std::to_string((int)foot.x) + ", " + std::to_string((int)foot.y) + ", " +
            std::to_string((int)foot.z) + ")";
          uint16_t nearPoly;
          glm::vec3 nearPos;
          if(snap(foot, 60.0f, 60.0f, nearPoly, nearPos)) {
            where += "; the nearest walkable ground is " + std::to_string((int)glm::length(nearPos - foot)) +
              " away, at (" + std::to_string((int)nearPos.x) + ", " + std::to_string((int)nearPos.y) + ", " +
              std::to_string((int)nearPos.z) + ")";
          }
          out.warnings.push_back(who + ": no walkable ground in front of its wall" + where);
          ++out.stats.droppedLinks;
          continue;
        }
        // the rays start at the foot's height (on the ground in front), at the wall's face
        const glm::vec3 base{src.source.x, std::max(src.source.y, startPos.y), src.source.z};
        const float back = 1.0f;
        const float rayLen = s.agentRadius * 2.0f + back + 2.0f;
        float top = -1.0f;
        for(float hh = s.agentClimb + 1.0f; hh <= src.maxHeight; hh += 1.0f) {
          float t;
          if(!soup.ray(base - fwd * back + UP * hh, fwd, rayLen, t)) { top = hh; break; }
        }
        if(top < 0.0f) {
          out.warnings.push_back(who + ": no top within Max Height (" + std::to_string((int)src.maxHeight) + ")");
          ++out.stats.droppedLinks;
          continue;
        }
        bool landed = false;
        for(float depth : {s.agentRadius + 2.0f, s.agentRadius * 2.0f + 2.0f, s.agentRadius * 3.0f + 2.0f}) {
          const glm::vec3 o = base + fwd * depth + UP * (top + s.agentHeight);
          float t;
          if(!soup.ray(o, -UP, top + s.agentHeight + 4.0f, t)) continue;
          if(snap(o - UP * t, s.agentRadius * 2.0f, 4.0f, endPoly, endPos)) { landed = true; break; }
        }
        if(!landed) {
          out.warnings.push_back(who + ": its wall's top (" + std::to_string((int)top) + " up) has no walkable ground");
          ++out.stats.droppedLinks;
          continue;
        }
      } else {
        if(!src.hasEnd) {
          out.warnings.push_back(who + ": End is Child, but it has no child to mark its end");
          ++out.stats.droppedLinks;
          continue;
        }
        if(!snap(src.source, across, s.agentHeight, startPoly, startPos)) {
          out.warnings.push_back(who + ": no walkable ground at its start");
          ++out.stats.droppedLinks;
          continue;
        }
        if(!snap(src.end, across, s.agentHeight, endPoly, endPos)) {
          out.warnings.push_back(who + ": no walkable ground at its end (its child)");
          ++out.stats.droppedLinks;
          continue;
        }
      }
      if(startPoly == endPoly) {
        out.warnings.push_back(who + ": both ends are on the same polygon, so walking does it already");
        ++out.stats.droppedLinks;
        continue;
      }
      const uint8_t open = src.startsOpen ? PN::LinkFlag::STARTS_OPEN : 0;
      links.push_back(makeLink(startPos, endPos, src.source, startPoly, endPoly, src.kind, open, src.userMask, src.cost));
      ++out.stats.authoredLinks;
      if(src.bothWays) {
        links.push_back(makeLink(endPos, startPos, src.source, endPoly, startPoly, src.kind,
          (uint8_t)(open | PN::LinkFlag::REVERSE), src.userMask, src.cost));
      }
    }

    // ── drops off ledges ───────────────────────────────────────────────────────────────────────
    if(s.autoDropLinks && s.dropLinkHeight > s.agentClimb) {
      bool capped = false;
      for(size_t p = 0; p < out.polys.size() && !capped; ++p) {
        const auto &poly = out.polys[p];
        const PN::Vec3 c = PN::polyCenter(mesh, (uint16_t)p);
        const glm::vec3 center{c.x, c.y, c.z};
        for(uint32_t j = 0; j < poly.vertCount && !capped; ++j) {
          if(poly.neis[j] != PN::NULL_IDX) continue;
          const glm::vec3 a = vertWorld(out, poly.verts[j]);
          const glm::vec3 b = vertWorld(out, poly.verts[(j + 1) % poly.vertCount]);
          const glm::vec3 e = flat(b - a);
          const float len = glm::length(e);
          if(len < 1.0f) continue;
          glm::vec3 n = glm::normalize(glm::vec3{e.z, 0.0f, -e.x});
          if(glm::dot(n, flat(center - a)) > 0.0f) n = -n; // outward
          const int samples = std::max(1, (int)(len / DROP_SAMPLE_SPACING));
          for(int k = 0; k < samples; ++k) {
            const glm::vec3 sp = a + (b - a) * (((float)k + 0.5f) / (float)samples);
            float t;
            // a wall right behind the edge is no ledge
            if(soup.ray(sp + UP * (s.agentClimb + 1.0f), n, s.agentRadius * 2.0f + 2.0f, t)) continue;
            const glm::vec3 probe = sp + n * (s.agentRadius * 2.0f + 2.0f) + UP * s.agentClimb;
            if(!soup.ray(probe, -UP, s.dropLinkHeight + s.agentClimb + 2.0f, t)) continue;
            const glm::vec3 land = probe - UP * t;
            const float drop = sp.y - land.y;
            if(drop <= s.agentClimb + 0.5f || drop > s.dropLinkHeight) continue;
            uint16_t endPoly;
            glm::vec3 endPos;
            if(!snap(land, s.agentRadius * 1.5f + s.cellSize, 3.0f, endPoly, endPos)) continue;
            if(endPoly == p) continue;
            bool near = false;
            for(const auto &l : links) {
              if(!(l.flags & PN::LinkFlag::AUTO) || l.startPoly != p || l.endPoly != endPoly) continue;
              const float dx = l.start[0] - sp.x, dz = l.start[2] - sp.z;
              if(dx * dx + dz * dz < DROP_SAMPLE_SPACING * DROP_SAMPLE_SPACING * 0.5625f) { near = true; break; }
            }
            if(near) continue;
            if(out.stats.autoLinks >= MAX_AUTO_LINKS) {
              out.warnings.push_back("more than " + std::to_string(MAX_AUTO_LINKS) + " drops found: the rest are left out");
              capped = true;
              break;
            }
            links.push_back(makeLink(sp, endPos, sp, (uint16_t)p, endPoly, (uint8_t)PN::LinkKind::JumpDown,
              PN::LinkFlag::AUTO | PN::LinkFlag::STARTS_OPEN, 0xFF, 1.0f));
            ++out.stats.autoLinks;
          }
        }
      }
    }

    if(links.size() >= 0xFFFF) {
      out.error = "too many links";
      return false;
    }
    std::stable_sort(links.begin(), links.end(), [](const PN::Link &a, const PN::Link &b) { return a.startPoly < b.startPoly; });
    out.links = std::move(links);
    out.linkFirst.assign(out.polys.size() + 1, 0);
    for(const auto &l : out.links) ++out.linkFirst[l.startPoly + 1u];
    for(size_t p = 0; p < out.polys.size(); ++p) out.linkFirst[p + 1] = (uint16_t)(out.linkFirst[p + 1] + out.linkFirst[p]);

    finalizeLayout(out);
    out.stats.vertCount = h.vertCount;
    out.stats.polyCount = h.polyCount;
    out.stats.linkCount = h.linkCount;
    out.stats.gridW = h.gridW;
    out.stats.gridH = h.gridH;
    out.stats.boundsMin = {h.origin[0], h.origin[1], h.origin[2]};
    out.stats.boundsMax = {h.boundsMax[0], h.boundsMax[1], h.boundsMax[2]};
    {
      PN::MeshView finalView{};
      std::vector<uint8_t> finalBlob = toNative(out);
      if(!PN::parse(finalBlob.data(), (uint32_t)finalBlob.size(), finalView)) {
        out.error = "the baked mesh does not read back (internal error)";
        return false;
      }
      out.stats.runtimeBytes = PN::MeshState::scratchBytes(finalView);
    }
    for(auto &m : ctx.messages) out.warnings.push_back("Recast: " + m);
    out.stats.bakeMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - timeStart).count();
    out.ok = true;
    return true;
  }
}
