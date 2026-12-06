/**
* @copyright 2026 - Full-Frontal fork
* @license MIT
*/
// Fork: navigation meshes, see nav/navCore.h. The search, the funnel and the segment test follow Detour's
// (recastnavigation, zlib licence) dtNavMeshQuery::findPath, findStraightPath and dtIntersectSegmentPoly2D, over
// this engine's own mesh format: Recast's polygon winding and edge numbering are kept, so its conventions hold.
#include "../../include/nav/navCore.h"

#include <cmath>
#include <cstring>

namespace P64::Nav
{
  namespace
  {
    constexpr float INF = 3.0e38f;

    inline Vec3 sub(const Vec3 &a, const Vec3 &b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
    inline Vec3 lerp(const Vec3 &a, const Vec3 &b, float t) { return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t}; }
    inline float distSq(const Vec3 &a, const Vec3 &b) { const Vec3 d = sub(a, b); return d.x * d.x + d.y * d.y + d.z * d.z; }
    inline float dist(const Vec3 &a, const Vec3 &b) { return sqrtf(distSq(a, b)); }
    inline float distSq2D(const Vec3 &a, const Vec3 &b) { const float dx = a.x - b.x, dz = a.z - b.z; return dx * dx + dz * dz; }

    // Detour's dtTriArea2D: twice the signed area of the triangle seen from above
    inline float triArea2D(const Vec3 &a, const Vec3 &b, const Vec3 &c)
    {
      const float abx = b.x - a.x, abz = b.z - a.z;
      const float acx = c.x - a.x, acz = c.z - a.z;
      return acx * abz - abx * acz;
    }

    inline bool vequal(const Vec3 &a, const Vec3 &b)
    {
      constexpr float THR = (1.0f / 16384.0f) * (1.0f / 16384.0f);
      return distSq(a, b) < THR;
    }

    // squared distance from pt to the segment pq seen from above; t: where along pq
    float distPtSegSqr2D(const Vec3 &pt, const Vec3 &p, const Vec3 &q, float &t)
    {
      const float pqx = q.x - p.x, pqz = q.z - p.z;
      float dx = pt.x - p.x, dz = pt.z - p.z;
      const float d = pqx * pqx + pqz * pqz;
      t = pqx * dx + pqz * dz;
      if(d > 0.0f) t /= d;
      if(t < 0.0f) t = 0.0f;
      else if(t > 1.0f) t = 1.0f;
      dx = p.x + t * pqx - pt.x;
      dz = p.z + t * pqz - pt.z;
      return dx * dx + dz * dz;
    }

    // the polygon's vertices in world space; returns the count
    uint32_t polyVerts(const MeshState &mesh, uint16_t poly, Vec3* out)
    {
      const Poly &p = mesh.view.polys[poly];
      const uint32_t n = p.vertCount <= MAX_POLY_VERTS ? p.vertCount : MAX_POLY_VERTS;
      for(uint32_t i = 0; i < n; ++i) out[i] = vertexPos(mesh, p.verts[i]);
      return n;
    }

    // crossing-number test seen from above
    bool pointInPoly2D(const Vec3 &pt, const Vec3* v, uint32_t n)
    {
      bool c = false;
      for(uint32_t i = 0, j = n - 1; i < n; j = i++) {
        const Vec3 &vi = v[i], &vj = v[j];
        if(((vi.z > pt.z) != (vj.z > pt.z)) &&
           (pt.x < (vj.x - vi.x) * (pt.z - vi.z) / (vj.z - vi.z) + vi.x)) c = !c;
      }
      return c;
    }

    // Does the convex polygon v[n] overlap the rectangle [x0, x1] x [z0, z1], seen from above? The separating axes
    // left after the bounds test: the polygon's edge normals.
    bool polyOverlapsRect2D(const Vec3* v, uint32_t n, float x0, float z0, float x1, float z1)
    {
      for(uint32_t i = 0, j = n - 1; i < n; j = i++) {
        const float nx = v[j].z - v[i].z, nz = v[i].x - v[j].x;
        float pmin = INF, pmax = -INF;
        for(uint32_t k = 0; k < n; ++k) {
          const float d = v[k].x * nx + v[k].z * nz;
          pmin = d < pmin ? d : pmin;
          pmax = d > pmax ? d : pmax;
        }
        const float c0 = x0 * nx + z0 * nz, c1 = x1 * nx + z0 * nz, c2 = x0 * nx + z1 * nz, c3 = x1 * nx + z1 * nz;
        const float rmin = fminf(fminf(c0, c1), fminf(c2, c3)), rmax = fmaxf(fmaxf(c0, c1), fmaxf(c2, c3));
        if(rmax < pmin || rmin > pmax) return false;
      }
      return true;
    }

    // height of the triangle (a, b, c) at p seen from above; false: p is outside it
    bool triHeight(const Vec3 &p, const Vec3 &a, const Vec3 &b, const Vec3 &c, float &h)
    {
      constexpr float EPS = 1.0e-4f;
      const float v0x = c.x - a.x, v0y = c.y - a.y, v0z = c.z - a.z;
      const float v1x = b.x - a.x, v1y = b.y - a.y, v1z = b.z - a.z;
      const float v2x = p.x - a.x, v2z = p.z - a.z;
      const float denom = v0x * v1z - v0z * v1x;
      if(fabsf(denom) < EPS) return false;
      const float u = (v1z * v2x - v1x * v2z) / denom;
      const float v = (v0x * v2z - v0z * v2x) / denom;
      if(u >= -EPS && v >= -EPS && (u + v) <= 1.0f + EPS) {
        h = a.y + v0y * u + v1y * v;
        return true;
      }
      return false;
    }

    // Detour's dtIntersectSegmentPoly2D: where the segment p0 -> p1 enters (tmin, across edge segMin) and leaves
    // (tmax, across edge segMax) the convex polygon. An edge index j is the edge verts[j] -> verts[j + 1].
    bool intersectSegmentPoly2D(const Vec3 &p0, const Vec3 &p1, const Vec3* verts, uint32_t nverts,
                                float &tmin, float &tmax, int &segMin, int &segMax)
    {
      constexpr float EPS = 0.000001f;
      tmin = 0.0f;
      tmax = 1.0f;
      segMin = -1;
      segMax = -1;
      const float dirX = p1.x - p0.x, dirZ = p1.z - p0.z;
      for(uint32_t i = 0, j = nverts - 1; i < nverts; j = i++) {
        const float edgeX = verts[i].x - verts[j].x, edgeZ = verts[i].z - verts[j].z;
        const float diffX = p0.x - verts[j].x, diffZ = p0.z - verts[j].z;
        const float n = edgeZ * diffX - edgeX * diffZ;  // dtVperp2D(edge, diff)
        const float d = dirZ * edgeX - dirX * edgeZ;    // dtVperp2D(dir, edge)
        if(fabsf(d) < EPS) {
          if(n < 0.0f) return false; // parallel and outside
          continue;
        }
        const float t = n / d;
        if(d < 0.0f) {
          if(t > tmin) {
            tmin = t;
            segMin = (int)j;
            if(tmin > tmax) return false;
          }
        } else {
          if(t < tmax) {
            tmax = t;
            segMax = (int)j;
            if(tmax < tmin) return false;
          }
        }
      }
      return true;
    }

    // ── search state (one search at a time) ──────────────────────────────────────────────────────

    constexpr uint8_t NODE_OPEN = 1 << 0;
    constexpr uint8_t NODE_CLOSED = 1 << 1;

    struct Node
    {
      Vec3 pos;          // where the path enters the polygon (an edge midpoint, a link end, the start)
      float cost;        // from the start
      float total;       // the heap key: cost + heuristic for A*
      uint16_t poly;
      uint16_t parent;   // node index, NULL_IDX for the start
      uint16_t link;     // the link that led here, NULL_IDX: an edge
      uint16_t heapIdx;
      uint8_t flags;
      uint8_t pad[3];
    };

    Node s_nodes[P64_NAV_MAX_NODES];
    uint16_t s_heap[P64_NAV_MAX_NODES];
    uint16_t s_heapSize = 0;

    void heapUp(uint16_t i)
    {
      const uint16_t node = s_heap[i];
      while(i > 0) {
        const uint16_t parent = (uint16_t)((i - 1) / 2);
        if(s_nodes[s_heap[parent]].total <= s_nodes[node].total) break;
        s_heap[i] = s_heap[parent];
        s_nodes[s_heap[i]].heapIdx = i;
        i = parent;
      }
      s_heap[i] = node;
      s_nodes[node].heapIdx = i;
    }

    void heapDown(uint16_t i)
    {
      const uint16_t node = s_heap[i];
      for(;;) {
        uint16_t child = (uint16_t)(i * 2 + 1);
        if(child >= s_heapSize) break;
        if(child + 1 < s_heapSize && s_nodes[s_heap[child + 1]].total < s_nodes[s_heap[child]].total) ++child;
        if(s_nodes[node].total <= s_nodes[s_heap[child]].total) break;
        s_heap[i] = s_heap[child];
        s_nodes[s_heap[i]].heapIdx = i;
        i = child;
      }
      s_heap[i] = node;
      s_nodes[node].heapIdx = i;
    }

    void heapPush(uint16_t node)
    {
      s_heap[s_heapSize] = node;
      s_nodes[node].heapIdx = s_heapSize;
      ++s_heapSize;
      heapUp((uint16_t)(s_heapSize - 1));
    }

    uint16_t heapPop()
    {
      const uint16_t top = s_heap[0];
      --s_heapSize;
      if(s_heapSize > 0) {
        s_heap[0] = s_heap[s_heapSize];
        s_nodes[s_heap[0]].heapIdx = 0;
        heapDown(0);
      }
      return top;
    }

    // the portal between consecutive polygons a -> b: the shared edge, left and right as Detour has them
    bool portalPoints(const MeshState &mesh, uint16_t a, uint16_t b, Vec3 &left, Vec3 &right)
    {
      const Poly &p = mesh.view.polys[a];
      for(uint32_t j = 0; j < p.vertCount; ++j) {
        if(p.neis[j] != b) continue;
        left = vertexPos(mesh, p.verts[j]);
        right = vertexPos(mesh, p.verts[j + 1 < p.vertCount ? j + 1 : 0]);
        return true;
      }
      return false;
    }
  }

  // ── loading ────────────────────────────────────────────────────────────────────────────────────

  bool parse(const void* data, uint32_t size, MeshView &out)
  {
    out = {};
    if(!data || size < sizeof(Header)) return false;
    const auto* base = static_cast<const uint8_t*>(data);
    const auto* hdr = reinterpret_cast<const Header*>(base);
    if(hdr->magic != MAGIC || hdr->version != FORMAT_VERSION) return false;

    auto fits = [size](uint32_t off, uint32_t bytes, uint32_t alignment) {
      return (off % alignment) == 0 && off <= size && bytes <= size - off;
    };
    const uint32_t cells = (uint32_t)hdr->gridW * hdr->gridH;
    if(!fits(hdr->offVerts, hdr->vertCount * 6u, 2)) return false;
    if(!fits(hdr->offPolys, hdr->polyCount * (uint32_t)sizeof(Poly), 4)) return false;
    if(!fits(hdr->offLinkFirst, (hdr->polyCount + 1u) * 2u, 2)) return false;
    if(!fits(hdr->offLinks, hdr->linkCount * (uint32_t)sizeof(Link), 4)) return false;
    if(!fits(hdr->offGridStart, (cells + 1u) * 2u, 2)) return false;
    if(!fits(hdr->offGridRefs, hdr->gridRefCount * 2u, 2)) return false;
    if(!(hdr->cellSize > 0.0f) || !(hdr->cellHeight > 0.0f) || !(hdr->gridCellSize > 0.0f)) return false;

    MeshView v{};
    v.hdr = hdr;
    v.verts = reinterpret_cast<const uint16_t*>(base + hdr->offVerts);
    v.polys = reinterpret_cast<const Poly*>(base + hdr->offPolys);
    v.linkFirst = reinterpret_cast<const uint16_t*>(base + hdr->offLinkFirst);
    v.links = reinterpret_cast<const Link*>(base + hdr->offLinks);
    v.gridStart = reinterpret_cast<const uint16_t*>(base + hdr->offGridStart);
    v.gridRefs = reinterpret_cast<const uint16_t*>(base + hdr->offGridRefs);

    // every index in range: a bad asset fails here, never in a query
    for(uint32_t p = 0; p < hdr->polyCount; ++p) {
      const Poly &poly = v.polys[p];
      if(poly.vertCount < 3 || poly.vertCount > MAX_POLY_VERTS) return false;
      for(uint32_t i = 0; i < poly.vertCount; ++i) {
        if(poly.verts[i] >= hdr->vertCount) return false;
        if(poly.neis[i] != NULL_IDX && poly.neis[i] >= hdr->polyCount) return false;
      }
      if(v.linkFirst[p] > v.linkFirst[p + 1]) return false;
    }
    if(v.linkFirst[0] != 0 || v.linkFirst[hdr->polyCount] != hdr->linkCount) return false;
    for(uint32_t l = 0; l < hdr->linkCount; ++l) {
      if(v.links[l].startPoly >= hdr->polyCount || v.links[l].endPoly >= hdr->polyCount) return false;
      if(v.links[l].kind >= LINK_KIND_COUNT) return false;
    }
    if(v.gridStart[0] != 0 || v.gridStart[cells] != hdr->gridRefCount) return false;
    for(uint32_t c = 0; c < cells; ++c) {
      if(v.gridStart[c] > v.gridStart[c + 1]) return false;
    }
    for(uint32_t r = 0; r < hdr->gridRefCount; ++r) {
      if(v.gridRefs[r] >= hdr->polyCount) return false;
    }

    out = v;
    return true;
  }

  uint32_t MeshState::scratchBytes(const MeshView &view)
  {
    if(!view.hdr) return 0;
    const uint32_t verts = view.hdr->vertCount, polys = view.hdr->polyCount, links = view.hdr->linkCount;
    return verts * (uint32_t)sizeof(Vec3) + polys * 6u * 4u + links * 2u + polys * 2u * 3u + polys + links;
  }

  void MeshState::init(const MeshView &v, void* scratch)
  {
    view = v;
    offset = {0, 0, 0};
    stampValue = 0;
    searchStampValue = 0;
    const Header &h = *v.hdr;
    const uint32_t vertCount = h.vertCount, polys = h.polyCount, links = h.linkCount;
    auto* mem = static_cast<uint8_t*>(scratch);
    memset(mem, 0, scratchBytes(v));
    // the 4-byte arrays first, then the 2-byte, then the bytes
    verts = reinterpret_cast<Vec3*>(mem);
    mem += vertCount * sizeof(Vec3);
    polyBox = reinterpret_cast<float*>(mem);
    mem += polys * 6u * 4u;
    for(uint32_t i = 0; i < vertCount; ++i) {
      const uint16_t* q = v.verts + i * 3u;
      verts[i] = {h.origin[0] + (float)q[0] * h.cellSize, h.origin[1] + (float)q[1] * h.cellHeight,
                  h.origin[2] + (float)q[2] * h.cellSize};
    }
    for(uint32_t p = 0; p < polys; ++p) {
      const Poly &poly = v.polys[p];
      float* b = polyBox + p * 6u;
      const uint32_t n = poly.vertCount <= MAX_POLY_VERTS ? poly.vertCount : MAX_POLY_VERTS;
      if(n == 0) continue;
      const Vec3 &f = verts[poly.verts[0]];
      b[0] = b[3] = f.x;
      b[1] = b[4] = f.y;
      b[2] = b[5] = f.z;
      for(uint32_t i = 1; i < n; ++i) {
        const Vec3 &c = verts[poly.verts[i]];
        b[0] = fminf(b[0], c.x); b[3] = fmaxf(b[3], c.x);
        b[1] = fminf(b[1], c.y); b[4] = fmaxf(b[4], c.y);
        b[2] = fminf(b[2], c.z); b[5] = fmaxf(b[5], c.z);
      }
    }
    linkOwner = reinterpret_cast<uint16_t*>(mem);
    mem += links * 2u;
    stamp = reinterpret_cast<uint16_t*>(mem);
    mem += polys * 2u;
    searchStamp = reinterpret_cast<uint16_t*>(mem);
    mem += polys * 2u;
    nodeOf = reinterpret_cast<uint16_t*>(mem);
    mem += polys * 2u;
    blocked = mem;
    mem += polys;
    linkOpen = mem;
    for(uint32_t l = 0; l < links; ++l) {
      linkOpen[l] = (v.links[l].flags & LinkFlag::STARTS_OPEN) ? 1 : 0;
    }
  }

  uint16_t MeshState::nextStamp()
  {
    if(++stampValue == 0) {
      memset(stamp, 0, polyCount() * 2u);
      stampValue = 1;
    }
    return stampValue;
  }

  uint16_t MeshState::nextSearchStamp()
  {
    if(++searchStampValue == 0) {
      memset(searchStamp, 0, polyCount() * 2u);
      searchStampValue = 1;
    }
    return searchStampValue;
  }

  // ── geometry ───────────────────────────────────────────────────────────────────────────────────

  Vec3 linkStart(const MeshState &mesh, uint16_t link)
  {
    const Link &l = mesh.view.links[link];
    return {l.start[0] + mesh.offset.x, l.start[1] + mesh.offset.y, l.start[2] + mesh.offset.z};
  }

  Vec3 linkEnd(const MeshState &mesh, uint16_t link)
  {
    const Link &l = mesh.view.links[link];
    return {l.end[0] + mesh.offset.x, l.end[1] + mesh.offset.y, l.end[2] + mesh.offset.z};
  }

  Vec3 linkSource(const MeshState &mesh, uint16_t link)
  {
    const Link &l = mesh.view.links[link];
    return {l.source[0] + mesh.offset.x, l.source[1] + mesh.offset.y, l.source[2] + mesh.offset.z};
  }

  Vec3 polyCenter(const MeshState &mesh, uint16_t poly)
  {
    Vec3 v[MAX_POLY_VERTS]{};
    const uint32_t n = polyVerts(mesh, poly, v);
    Vec3 c{0, 0, 0};
    for(uint32_t i = 0; i < n; ++i) {
      c.x += v[i].x;
      c.y += v[i].y;
      c.z += v[i].z;
    }
    const float inv = 1.0f / (float)n;
    return {c.x * inv, c.y * inv, c.z * inv};
  }

  void polyBounds(const MeshState &mesh, uint16_t poly, Vec3 &bmin, Vec3 &bmax)
  {
    const float* b = mesh.polyBox + poly * 6u;
    bmin = {b[0] + mesh.offset.x, b[1] + mesh.offset.y, b[2] + mesh.offset.z};
    bmax = {b[3] + mesh.offset.x, b[4] + mesh.offset.y, b[5] + mesh.offset.z};
  }

  void meshBounds(const MeshState &mesh, Vec3 &bmin, Vec3 &bmax)
  {
    const Header &h = *mesh.view.hdr;
    bmin = {h.origin[0] + mesh.offset.x, h.origin[1] + mesh.offset.y, h.origin[2] + mesh.offset.z};
    bmax = {h.boundsMax[0] + mesh.offset.x, h.boundsMax[1] + mesh.offset.y, h.boundsMax[2] + mesh.offset.z};
  }

  namespace
  {
    // the height of the polygon with these vertices at (x, z), by its fan of triangles; false: outside them all
    bool fanHeight(const Vec3* v, uint32_t n, float x, float z, float &outY)
    {
      const Vec3 p{x, 0.0f, z};
      for(uint32_t i = 1; i + 1 < n; ++i) {
        if(triHeight(p, v[0], v[i], v[i + 1], outY)) return true;
      }
      return false;
    }
  }

  bool polyHeight(const MeshState &mesh, uint16_t poly, float x, float z, float &outY)
  {
    Vec3 v[MAX_POLY_VERTS]{};
    const uint32_t n = polyVerts(mesh, poly, v);
    return fanHeight(v, n, x, z, outY);
  }

  Vec3 closestPointOnPoly(const MeshState &mesh, uint16_t poly, const Vec3 &pos, bool* inside)
  {
    Vec3 v[MAX_POLY_VERTS]{};
    const uint32_t n = polyVerts(mesh, poly, v);
    if(pointInPoly2D(pos, v, n)) {
      float y = pos.y;
      if(!fanHeight(v, n, pos.x, pos.z, y)) {
        // on a fan diagonal's rounding: the average height
        y = 0.0f;
        for(uint32_t i = 0; i < n; ++i) y += v[i].y;
        y /= (float)n;
      }
      if(inside) *inside = true;
      return {pos.x, y, pos.z};
    }
    if(inside) *inside = false;
    float best = INF;
    Vec3 out = v[0];
    for(uint32_t i = 0, j = n - 1; i < n; j = i++) {
      float t;
      const float d = distPtSegSqr2D(pos, v[j], v[i], t);
      if(d < best) {
        best = d;
        out = lerp(v[j], v[i], t);
      }
    }
    return out;
  }

  bool findNearestPoly(MeshState &mesh, const Vec3 &pos, const Vec3 &extents, NearestResult &out)
  {
    out = NearestResult{};
    if(!mesh.view.hdr || mesh.polyCount() == 0) return false;
    const Header &h = *mesh.view.hdr;
    const float inv = 1.0f / h.gridCellSize;
    const float lx = pos.x - mesh.offset.x - h.origin[0];
    const float lz = pos.z - mesh.offset.z - h.origin[2];
    int x0 = (int)floorf((lx - extents.x) * inv), x1 = (int)floorf((lx + extents.x) * inv);
    int z0 = (int)floorf((lz - extents.z) * inv), z1 = (int)floorf((lz + extents.z) * inv);
    if(x1 < 0 || z1 < 0 || x0 >= (int)h.gridW || z0 >= (int)h.gridH) return false;
    if(x0 < 0) x0 = 0;
    if(z0 < 0) z0 = 0;
    if(x1 >= (int)h.gridW) x1 = h.gridW - 1;
    if(z1 >= (int)h.gridH) z1 = h.gridH - 1;

    const uint16_t s = mesh.nextStamp();
    const Vec3 local{pos.x - mesh.offset.x, pos.y - mesh.offset.y, pos.z - mesh.offset.z};
    float best = INF;
    for(int cz = z0; cz <= z1; ++cz) {
      for(int cx = x0; cx <= x1; ++cx) {
        const uint32_t cell = (uint32_t)cz * h.gridW + (uint32_t)cx;
        for(uint32_t r = mesh.view.gridStart[cell]; r < mesh.view.gridStart[cell + 1]; ++r) {
          const uint16_t p = mesh.view.gridRefs[r];
          if(mesh.stamp[p] == s) continue;
          mesh.stamp[p] = s;

          // its bounds against the query box, in the bake's space (no vertex touched for a polygon it misses)
          const float* b = mesh.polyBox + p * 6u;
          if(b[0] > local.x + extents.x || b[3] < local.x - extents.x) continue;
          if(b[2] > local.z + extents.z || b[5] < local.z - extents.z) continue;
          if(b[1] > local.y + extents.y || b[4] < local.y - extents.y) continue;

          bool inside = false;
          const Vec3 c = closestPointOnPoly(mesh, p, pos, &inside);
          if(fabsf(c.y - pos.y) > extents.y) continue;
          if(fabsf(c.x - pos.x) > extents.x || fabsf(c.z - pos.z) > extents.z) continue;
          const float d = distSq(pos, c);
          if(d < best) {
            best = d;
            out.poly = p;
            out.point = c;
            out.inside = inside;
          }
        }
      }
    }
    out.distSq = best;
    return out.poly != NULL_IDX;
  }

  bool pointOnPoly(const MeshState &mesh, uint16_t poly, const Vec3 &pos, float maxDy, Vec3 &out)
  {
    if(!mesh.view.hdr || poly >= mesh.polyCount()) return false;
    const float* b = mesh.polyBox + poly * 6u;
    const float lx = pos.x - mesh.offset.x, lz = pos.z - mesh.offset.z;
    if(lx < b[0] || lx > b[3] || lz < b[2] || lz > b[5]) return false;
    Vec3 v[MAX_POLY_VERTS]{};
    const uint32_t n = polyVerts(mesh, poly, v);
    if(!pointInPoly2D(pos, v, n)) return false;
    float y = pos.y;
    if(!fanHeight(v, n, pos.x, pos.z, y)) return false;
    if(fabsf(y - pos.y) > maxDy) return false;
    out = {pos.x, y, pos.z};
    return true;
  }

  // ── filters ────────────────────────────────────────────────────────────────────────────────────

  bool polyPassable(const MeshState &mesh, uint16_t poly, const Filter &filter)
  {
    return filter.ignoreObstacles || !mesh.blocked || mesh.blocked[poly] == 0;
  }

  bool linkPassable(const MeshState &mesh, uint16_t link, const Filter &filter)
  {
    const Link &l = mesh.view.links[link];
    if(mesh.linkOpen && !mesh.linkOpen[link]) return false;
    if((l.userMask & filter.userMask) == 0) return false;
    if((filter.linkKinds & (1u << l.kind)) == 0) return false;
    if(l.kind == (uint8_t)LinkKind::JumpDown && (l.start[1] - l.end[1]) > filter.maxDrop) return false;
    // (no limit is 1e30: squared it would overflow, and the N64 traps a float overflow)
    if(l.kind == (uint8_t)LinkKind::JumpAcross && filter.maxJump < 1.0e15f) {
      const float dx = l.end[0] - l.start[0], dz = l.end[2] - l.start[2];
      if(dx * dx + dz * dz > filter.maxJump * filter.maxJump) return false;
    }
    return true;
  }

  // ── the straight walk ──────────────────────────────────────────────────────────────────────────

  bool raycast(MeshState &mesh, uint16_t startPoly, const Vec3 &start, const Vec3 &end, const Filter &filter,
               RaycastResult &out)
  {
    out = RaycastResult{};
    if(!mesh.view.hdr || startPoly >= mesh.polyCount()) return false;
    out.t = 0.0f;
    uint16_t cur = startPoly;
    for(uint32_t iter = 0; iter <= mesh.polyCount(); ++iter) {
      ++out.visited;
      Vec3 v[MAX_POLY_VERTS]{};
      const uint32_t n = polyVerts(mesh, cur, v);
      float tmin, tmax;
      int segMin, segMax;
      if(!intersectSegmentPoly2D(start, end, v, n, tmin, tmax, segMin, segMax)) {
        // the segment misses the polygon (the start lies just outside it): stop where we are
        out.hit = true;
        out.endPoly = cur;
        return true;
      }
      if(tmax > out.t) out.t = tmax;
      if(segMax == -1) {
        out.t = 1.0f;
        out.endPoly = cur;
        out.hit = false;
        return true;
      }
      const uint16_t next = mesh.view.polys[cur].neis[segMax];
      if(next == NULL_IDX || !polyPassable(mesh, next, filter)) {
        out.hit = true;
        out.endPoly = cur;
        const Vec3 &a = v[segMax], &b = v[(segMax + 1) % (int)n];
        const float dx = b.x - a.x, dz = b.z - a.z;
        const float len = sqrtf(dx * dx + dz * dz);
        out.hitNormal = len > 0.0f ? Vec3{dz / len, 0.0f, -dx / len} : Vec3{0, 0, 0};
        return true;
      }
      cur = next;
    }
    out.hit = true;
    out.endPoly = cur;
    return true;
  }

  // ── the search ─────────────────────────────────────────────────────────────────────────────────

  namespace
  {
    // the one search in progress (the nodes and the heap above are its)
    struct Search
    {
      MeshState* mesh{nullptr};
      Filter filter{};
      SearchParams params{};
      Vec3 endPos{0, 0, 0};
      uint16_t startPoly{NULL_IDX};
      uint16_t endPoly{NULL_IDX};
      uint16_t stamp{0};
      uint16_t used{0};
      uint16_t bestNode{0};      // the node nearest the goal, for a partial path
      uint16_t found{NULL_IDX};
      uint16_t expanded{0};
      uint32_t maxNodes{0};
      uint32_t iterationsLeft{0};
      float bestH{0.0f};
      float hScale{1.0f};
      bool refused{false};       // a polygon was left unopened for the node budget
      bool done{false};
      bool active{false};
    };
    Search s_search{};

    float keyOf(float cost, float h)
    {
      switch(s_search.params.planner) {
        case Planner::Dijkstra: return cost;
        case Planner::Greedy:   return h;
        default:                return cost + h * s_search.hScale;
      }
    }

    // Opens (or improves) the node of polygon 'poly', entered at 'pos' from node 'from' by 'link' at 'cost'.
    void relax(uint16_t from, uint16_t poly, const Vec3 &pos, uint16_t link, float cost)
    {
      Search &q = s_search;
      MeshState &mesh = *q.mesh;
      if(poly == q.endPoly) cost += dist(pos, q.endPos);
      Node* node;
      uint16_t idx;
      if(mesh.searchStamp[poly] != q.stamp) {
        if(q.used >= q.maxNodes) { q.refused = true; return; }
        idx = q.used++;
        node = &s_nodes[idx];
        node->flags = 0;
        mesh.searchStamp[poly] = q.stamp;
        mesh.nodeOf[poly] = idx;
      } else {
        idx = mesh.nodeOf[poly];
        node = &s_nodes[idx];
        if(cost >= node->cost) return;
      }
      const float h = poly == q.endPoly ? 0.0f : dist(pos, q.endPos);
      node->pos = pos;
      node->cost = cost;
      node->total = keyOf(cost, h);
      node->poly = poly;
      node->parent = from;
      node->link = link;
      if(node->flags & NODE_OPEN) {
        heapUp(node->heapIdx);
      } else {
        node->flags = NODE_OPEN;
        heapPush(idx);
      }
      if(h < q.bestH) {
        q.bestH = h;
        q.bestNode = idx;
      }
    }
  }

  bool beginSearch(MeshState &mesh, uint16_t startPoly, const Vec3 &startPos, uint16_t endPoly, const Vec3 &endPos,
                   const Filter &filter, const SearchParams &params)
  {
    s_search = Search{};
    const uint16_t polyCount = mesh.polyCount();
    if(!mesh.view.hdr || startPoly >= polyCount || endPoly >= polyCount) return false;

    Search &q = s_search;
    q.mesh = &mesh;
    q.filter = filter;
    q.params = params;
    q.endPos = endPos;
    q.startPoly = startPoly;
    q.endPoly = endPoly;
    q.maxNodes = params.maxNodes;
    if(q.maxNodes > P64_NAV_MAX_NODES) q.maxNodes = P64_NAV_MAX_NODES;
    if(q.maxNodes < 2) q.maxNodes = 2;
    q.iterationsLeft = q.maxNodes * 4u; // a node reopened over and over cannot hold the search
    q.hScale = params.planner == Planner::AStar ? params.heuristicScale : 1.0f;
    q.stamp = mesh.nextSearchStamp();
    q.active = true;
    s_heapSize = 0;

    Node &start = s_nodes[0];
    start.pos = startPos;
    start.cost = 0.0f;
    q.bestH = dist(startPos, endPos);
    start.total = keyOf(0.0f, q.bestH);
    start.poly = startPoly;
    start.parent = NULL_IDX;
    start.link = NULL_IDX;
    start.flags = NODE_OPEN;
    mesh.searchStamp[startPoly] = q.stamp;
    mesh.nodeOf[startPoly] = 0;
    heapPush(0);
    q.used = 1;
    q.bestNode = 0;
    if(startPoly == endPoly) {
      q.found = 0;
      q.done = true;
    }
    return true;
  }

  uint32_t continueSearch(uint32_t maxPolys)
  {
    Search &q = s_search;
    if(!q.active || q.done) return 0;
    MeshState &mesh = *q.mesh;
    uint32_t count = 0;
    while(count < maxPolys) {
      if(s_heapSize == 0 || q.iterationsLeft == 0) {
        q.done = true;
        break;
      }
      --q.iterationsLeft;
      ++count;
      const uint16_t ci = heapPop();
      Node &cur = s_nodes[ci];
      cur.flags = NODE_CLOSED;
      if(cur.poly == q.endPoly) {
        q.found = ci;
        q.done = true;
        break;
      }

      const Poly &p = mesh.view.polys[cur.poly];
      const uint16_t parentPoly = cur.parent != NULL_IDX ? s_nodes[cur.parent].poly : NULL_IDX;
      for(uint32_t j = 0; j < p.vertCount; ++j) {
        const uint16_t nb = p.neis[j];
        if(nb == NULL_IDX || nb == parentPoly) continue;
        if(!polyPassable(mesh, nb, q.filter)) continue;
        const Vec3 a = vertexPos(mesh, p.verts[j]);
        const Vec3 b = vertexPos(mesh, p.verts[j + 1 < p.vertCount ? j + 1 : 0]);
        const Vec3 mid = lerp(a, b, 0.5f);
        relax(ci, nb, mid, NULL_IDX, cur.cost + dist(cur.pos, mid));
      }
      for(uint32_t l = mesh.view.linkFirst[cur.poly]; l < mesh.view.linkFirst[cur.poly + 1]; ++l) {
        if(!linkPassable(mesh, (uint16_t)l, q.filter)) continue;
        const uint16_t nb = mesh.view.links[l].endPoly;
        if(!polyPassable(mesh, nb, q.filter)) continue;
        const Vec3 ls = linkStart(mesh, (uint16_t)l);
        const Vec3 le = linkEnd(mesh, (uint16_t)l);
        const float linkCost = dist(ls, le) * mesh.view.links[l].cost * q.filter.linkCostScale;
        relax(ci, nb, le, (uint16_t)l, cur.cost + dist(cur.pos, ls) + linkCost);
      }
    }
    q.expanded = (uint16_t)(q.expanded + count > 0xFFFF ? 0xFFFF : q.expanded + count);
    return count;
  }

  bool searchActive() { return s_search.active; }
  bool searchDone() { return s_search.active && s_search.done; }
  const MeshState* searchMesh() { return s_search.active ? s_search.mesh : nullptr; }
  void cancelSearch() { s_search = Search{}; s_heapSize = 0; }

  SearchResult finishSearch(PathStep* steps, uint16_t maxSteps)
  {
    Search &q = s_search;
    SearchResult res{};
    res.endPos = q.endPos;
    if(!q.active || !steps || maxSteps == 0) {
      cancelSearch();
      return res;
    }
    MeshState &mesh = *q.mesh;
    res.nodesUsed = q.used;
    res.expanded = q.expanded;

    const uint16_t last = q.found != NULL_IDX ? q.found : q.bestNode;
    uint32_t length = 0;
    for(uint16_t n = last; n != NULL_IDX; n = s_nodes[n].parent) ++length;

    // keep the steps from the start: a path longer than the buffer is walked as far as it goes
    const uint32_t keep = length <= maxSteps ? length : maxSteps;
    uint16_t n = last;
    for(uint32_t skip = length; skip > keep; --skip) n = s_nodes[n].parent;
    for(uint32_t i = keep; i > 0; --i) {
      steps[i - 1] = {s_nodes[n].poly, s_nodes[n].link};
      n = s_nodes[n].parent;
    }
    res.stepCount = (uint16_t)keep;

    const bool complete = q.found != NULL_IDX && keep == length;
    res.status = complete ? PATH_COMPLETE : PATH_PARTIAL;
    // ran out of polygons with none refused for the budget: nothing else reaches the goal
    res.unreachable = q.found == NULL_IDX && s_heapSize == 0 && !q.refused;
    res.endPos = complete ? q.endPos : closestPointOnPoly(mesh, steps[keep - 1].poly, q.endPos);
    cancelSearch();
    return res;
  }

  SearchResult findPath(MeshState &mesh, uint16_t startPoly, const Vec3 &startPos, uint16_t endPoly, const Vec3 &endPos,
                        const Filter &filter, const SearchParams &params, PathStep* steps, uint16_t maxSteps)
  {
    if(!steps || maxSteps == 0 || !beginSearch(mesh, startPoly, startPos, endPoly, endPos, filter, params)) {
      cancelSearch();
      SearchResult res{};
      res.endPos = endPos;
      return res;
    }
    while(!s_search.done) continueSearch(0xFFFFFFFFu);
    return finishSearch(steps, maxSteps);
  }

  // ── the funnel ─────────────────────────────────────────────────────────────────────────────────

  uint16_t straightPath(const MeshState &mesh, const Vec3 &start, const Vec3 &end, const PathStep* steps,
                        uint16_t stepCount, bool partial, Corner* out, uint16_t maxOut)
  {
    if(!mesh.view.hdr || !steps || stepCount == 0 || !out || maxOut == 0) return 0;
    uint16_t count = 0;
    bool full = false;

    // appends a corner; a plain corner on top of the last one only adds its flags
    auto append = [&](const Vec3 &pos, uint8_t flags, uint16_t link, uint8_t kind) {
      if(full) return;
      if(count > 0 && !(flags & (CornerFlag::LINK | CornerFlag::LINK_END)) &&
         !(out[count - 1].flags & CornerFlag::LINK) && vequal(out[count - 1].pos, pos)) {
        out[count - 1].flags |= flags;
        return;
      }
      if(count >= maxOut) { full = true; return; }
      out[count++] = {pos, link, flags, kind};
    };

    // the funnel over one run of polygons joined by edges, from segStart to segEnd (segEnd is not appended)
    auto funnel = [&](const Vec3 &segStart, const Vec3 &segEnd, const PathStep* run, uint32_t runCount) {
      Vec3 apex = segStart, portalLeft = segStart, portalRight = segStart;
      uint32_t apexIndex = 0, leftIndex = 0, rightIndex = 0;
      for(uint32_t i = 0; i < runCount && !full; ++i) {
        Vec3 left, right;
        if(i + 1 < runCount) {
          if(!portalPoints(mesh, run[i].poly, run[i + 1].poly, left, right)) {
            // not neighbours (cannot happen for a path the search made): go straight to the next polygon
            left = right = closestPointOnPoly(mesh, run[i + 1].poly, apex);
          }
          if(i == 0) {
            float t;
            if(distPtSegSqr2D(apex, left, right, t) < 0.001f * 0.001f) continue;
          }
        } else {
          left = right = segEnd;
        }

        // the right side
        if(triArea2D(apex, portalRight, right) <= 0.0f) {
          if(vequal(apex, portalRight) || triArea2D(apex, portalLeft, right) > 0.0f) {
            portalRight = right;
            rightIndex = i;
          } else {
            apex = portalLeft;
            apexIndex = leftIndex;
            append(apex, 0, NULL_IDX, 0);
            portalLeft = portalRight = apex;
            leftIndex = rightIndex = apexIndex;
            i = apexIndex;
            continue;
          }
        }

        // the left side
        if(triArea2D(apex, portalLeft, left) >= 0.0f) {
          if(vequal(apex, portalLeft) || triArea2D(apex, portalRight, left) < 0.0f) {
            portalLeft = left;
            leftIndex = i;
          } else {
            apex = portalRight;
            apexIndex = rightIndex;
            append(apex, 0, NULL_IDX, 0);
            portalLeft = portalRight = apex;
            leftIndex = rightIndex = apexIndex;
            i = apexIndex;
            continue;
          }
        }
      }
    };

    Vec3 segStart = start;
    uint32_t a = 0;
    while(a < stepCount && !full) {
      uint32_t b = a;
      while(b + 1 < stepCount && steps[b + 1].link == NULL_IDX) ++b;
      const bool lastRun = (b + 1 >= stepCount);
      const uint16_t link = lastRun ? NULL_IDX : steps[b + 1].link;
      const Vec3 segEnd = lastRun ? end : linkStart(mesh, link);
      funnel(segStart, segEnd, steps + a, b - a + 1);
      if(lastRun) {
        append(end, (uint8_t)(CornerFlag::END | (partial ? CornerFlag::PARTIAL : 0)), NULL_IDX, 0);
        break;
      }
      const uint8_t kind = mesh.view.links[link].kind;
      append(segEnd, CornerFlag::LINK, link, kind);
      segStart = linkEnd(mesh, link);
      append(segStart, CornerFlag::LINK_END, link, kind);
      a = b + 1;
    }
    return count;
  }

  // ── obstacles ──────────────────────────────────────────────────────────────────────────────────

  uint16_t applyObstacle(MeshState &mesh, const Vec3 &bmin, const Vec3 &bmax, int delta)
  {
    if(!mesh.view.hdr || !mesh.blocked || mesh.polyCount() == 0) return 0;
    const Header &h = *mesh.view.hdr;
    const float inv = 1.0f / h.gridCellSize;
    int x0 = (int)floorf((bmin.x - mesh.offset.x - h.origin[0]) * inv);
    int x1 = (int)floorf((bmax.x - mesh.offset.x - h.origin[0]) * inv);
    int z0 = (int)floorf((bmin.z - mesh.offset.z - h.origin[2]) * inv);
    int z1 = (int)floorf((bmax.z - mesh.offset.z - h.origin[2]) * inv);
    if(x1 < 0 || z1 < 0 || x0 >= (int)h.gridW || z0 >= (int)h.gridH) return 0;
    if(x0 < 0) x0 = 0;
    if(z0 < 0) z0 = 0;
    if(x1 >= (int)h.gridW) x1 = h.gridW - 1;
    if(z1 >= (int)h.gridH) z1 = h.gridH - 1;

    const uint16_t s = mesh.nextStamp();
    uint16_t changed = 0;
    for(int cz = z0; cz <= z1; ++cz) {
      for(int cx = x0; cx <= x1; ++cx) {
        const uint32_t cell = (uint32_t)cz * h.gridW + (uint32_t)cx;
        for(uint32_t r = mesh.view.gridStart[cell]; r < mesh.view.gridStart[cell + 1]; ++r) {
          const uint16_t p = mesh.view.gridRefs[r];
          if(mesh.stamp[p] == s) continue;
          mesh.stamp[p] = s;
          Vec3 pmin, pmax;
          polyBounds(mesh, p, pmin, pmax);
          if(pmin.x > bmax.x || pmax.x < bmin.x || pmin.z > bmax.z || pmax.z < bmin.z) continue;
          // the obstacle stands on the polygon or within an agent's height above it
          if(bmin.y > pmax.y + h.agentHeight || bmax.y < pmin.y - h.agentClimb) continue;
          // the polygon itself, not only its bounds, under the box (a long slanted polygon's bounds reach far past it)
          Vec3 v[MAX_POLY_VERTS]{};
          const uint32_t n = polyVerts(mesh, p, v);
          if(!polyOverlapsRect2D(v, n, bmin.x, bmin.z, bmax.x, bmax.z)) continue;
          int count = (int)mesh.blocked[p] + delta;
          if(count < 0) count = 0;
          else if(count > 255) count = 255;
          mesh.blocked[p] = (uint8_t)count;
          ++changed;
        }
      }
    }
    return changed;
  }
}
