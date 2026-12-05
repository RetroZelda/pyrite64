/**
* @copyright 2026 - Full-Frontal fork
* @license MIT
*/
// Fork: navigation meshes, see navMeshBuilder.h.
#include "navMeshBuilder.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <map>
#include <unordered_set>

#include "../context.h"
#include "../project/project.h"
#include "../project/scene/object.h"
#include "../project/scene/prefab.h"
#include "../project/component/components.h"
#include "../utils/logger.h"
#include "../utils/string.h"
#include "../utils/fs.h"
#include "engine/include/nav/navCore.h"

namespace fs = std::filesystem;

namespace Build::NavMeshBuild
{
  namespace
  {
    using Entry = Project::Component::Entry;
    namespace C = Project::Component;
    namespace PN = P64::Nav;

    // bump whenever the bake changes what it makes from the same input: earlier builds' assets are made again
    constexpr uint64_t BAKE_VERSION = 1;
    constexpr uint64_t ASSET_TAG = 0x4E41564D45534800ull; // "NAVMESH"

    using VisitFn = std::function<void(Project::Object &obj, Project::Object &srcObj, bool isInstance, bool expanding,
                                       const WorldTransform &world, const WorldTransform &written,
                                       const std::vector<Entry*> &compList)>;

    // writeObject's component list: the prefab source's components, then the instance's own; enabled ones only
    void compListOf(Project::Object &obj, Project::Object &srcObj, std::vector<Entry*> &out)
    {
      for(auto &comp : srcObj.components) {
        PropScope::Path compPath(comp.uuid);
        if(!comp.enabled.resolve(obj)) continue;
        out.push_back(&comp);
      }
      if(&srcObj != &obj) {
        for(auto &comp : obj.components) {
          PropScope::Path compPath(comp.uuid);
          if(!comp.enabled.resolve(obj)) continue;
          out.push_back(&comp);
        }
      }
    }

    // obj's transforms as writeObject computes them; call with obj's override layer pushed
    void transformsOf(Project::Object &obj, Project::Object &srcObj, bool expanding, const WorldTransform &parent,
                      bool isPrefabRoot, WorldTransform &world, WorldTransform &written)
    {
      glm::vec3 lpos = srcObj.pos.resolve(obj.propOverrides);
      glm::vec3 lscale = srcObj.scale.resolve(obj.propOverrides);
      glm::quat lrot = srcObj.rot.resolve(obj.propOverrides);
      if(isPrefabRoot) {
        lpos = {0, 0, 0};
        lrot = glm::quat(glm::vec3(0.0f));
      }
      world = WorldTransform{
        .pos = parent.pos + parent.rot * (parent.scale * lpos),
        .rot = parent.rot * lrot,
        .scale = parent.scale * lscale
      };
      written = expanding ? world : WorldTransform{.pos = lpos, .rot = lrot, .scale = lscale};
    }

    Project::Object* sourceOf(Project::Project &project, Project::Object &obj)
    {
      if(!obj.isPrefabInstance()) return &obj;
      auto prefab = project.getAssets().getPrefabByUUID(obj.uuidPrefab.value);
      return prefab ? &prefab->obj : &obj;
    }

    // writeObject's walk without the writing: obj and everything below it, with the transforms writeObject writes
    void walk(Project::Project &project, Project::Object &obj, bool expanding, const WorldTransform &parent,
              bool isPrefabRoot, const VisitFn &visit)
    {
      if(PropScope::stack.size() > PropScope::MAX_DEPTH) return;
      Project::Object &srcObj = *sourceOf(project, obj);
      const bool isInstance = obj.isPrefabInstance();
      PropScope::PrefabLayer objLayer{obj.propOverrides};
      WorldTransform world{}, written{};
      transformsOf(obj, srcObj, expanding, parent, isPrefabRoot, world, written);
      std::vector<Entry*> comps{};
      compListOf(obj, srcObj, comps);
      visit(obj, srcObj, isInstance, expanding, world, written, comps);

      const bool childExpanding = expanding || isInstance;
      for(const auto &child : srcObj.children) {
        PropScope::Path childPath(child->uuid);
        walk(project, *child, childExpanding, world, false, visit);
      }
      if(isInstance && !obj.children.empty()) {
        PropScope::ResetScope freshScope;
        for(const auto &child : obj.children) {
          walk(project, *child, expanding, expanding ? world : WorldTransform{}, false, visit);
        }
      }
    }

    // the children of an owner, as writeObject walks them after the owner's own components
    void walkChildren(Project::Project &project, Project::Object &obj, Project::Object &srcObj, bool isInstance,
                      bool expanding, const WorldTransform &world, const VisitFn &visit)
    {
      const bool childExpanding = expanding || isInstance;
      for(const auto &child : srcObj.children) {
        PropScope::Path childPath(child->uuid);
        walk(project, *child, childExpanding, world, false, visit);
      }
      if(isInstance && !obj.children.empty()) {
        PropScope::ResetScope freshScope;
        for(const auto &child : obj.children) {
          walk(project, *child, expanding, expanding ? world : WorldTransform{}, false, visit);
        }
      }
    }

    glm::vec3 apply(const WorldTransform &t, const glm::vec3 &v) { return t.pos + t.rot * (t.scale * v); }

    struct Soup
    {
      Nav::Input &in;
      void tri(const glm::vec3 &a, const glm::vec3 &b, const glm::vec3 &c)
      {
        const int base = (int)(in.verts.size() / 3);
        for(const auto &p : {a, b, c}) { in.verts.push_back(p.x); in.verts.push_back(p.y); in.verts.push_back(p.z); }
        in.tris.push_back(base); in.tris.push_back(base + 1); in.tris.push_back(base + 2);
      }
      void quad(const glm::vec3 &a, const glm::vec3 &b, const glm::vec3 &c, const glm::vec3 &d) { tri(a, b, c); tri(a, c, d); }
    };

    // a closed prism around the y axis (n sides) from y0 to y1, radii r0 (bottom) and r1 (top), outward-facing
    void prism(Soup &soup, const WorldTransform &t, const glm::vec3 &center, float r0, float r1, float y0, float y1, int n)
    {
      std::vector<glm::vec3> bottom, top;
      for(int i = 0; i < n; ++i) {
        const float a = (float)i / (float)n * 6.28318530718f;
        const float cs = std::cos(a), sn = std::sin(a);
        bottom.push_back(t.pos + t.rot * (center + glm::vec3{cs * r0, y0, sn * r0}));
        top.push_back(t.pos + t.rot * (center + glm::vec3{cs * r1, y1, sn * r1}));
      }
      const glm::vec3 cb = t.pos + t.rot * (center + glm::vec3{0, y0, 0});
      const glm::vec3 ct = t.pos + t.rot * (center + glm::vec3{0, y1, 0});
      for(int i = 0; i < n; ++i) {
        const int j = (i + 1) % n;
        soup.quad(bottom[i], top[i], top[j], bottom[j]);
        soup.tri(cb, bottom[i], bottom[j]);
        soup.tri(ct, top[j], top[i]);
      }
    }

    // a Collider's shape, as the runtime sizes it (Collider::refreshWorldShape) and places it (worldCenter)
    void tessellate(Soup &soup, const C::CollBody::NavShape &shape, const WorldTransform &t)
    {
      const float x = std::fabs(shape.halfExtend.x * t.scale.x);
      const float y = std::fabs(shape.halfExtend.y * t.scale.y);
      const float z = std::fabs(shape.halfExtend.z * t.scale.z);
      const glm::vec3 center = shape.offset * t.scale; // in the object's rotated frame
      const WorldTransform rotOnly{.pos = t.pos, .rot = t.rot, .scale = {1, 1, 1}};
      switch(shape.type) {
        case 1: { // sphere: four bands
          const float r = std::max(x, std::max(y, z));
          prism(soup, rotOnly, center, r * 0.7f, r, -r, -r * 0.3f, 8);
          prism(soup, rotOnly, center, r, r, -r * 0.3f, r * 0.3f, 8);
          prism(soup, rotOnly, center, r, r * 0.7f, r * 0.3f, r, 8);
        } break;
        case 2: prism(soup, rotOnly, center, std::max(x, z), std::max(x, z), -y, y, 8); break;                     // cylinder
        case 3: prism(soup, rotOnly, center, std::max(x, z), std::max(x, z), -y - std::max(x, z), y + std::max(x, z), 8); break; // capsule
        case 4: prism(soup, rotOnly, center, std::max(x, z), 0.01f, -y, y, 8); break;                             // cone
        case 5: prism(soup, rotOnly, center, std::max(x, z) * 1.4142f, 0.01f, -y, y, 4); break;                    // pyramid
        default: { // box
          glm::vec3 c[8];
          for(int i = 0; i < 8; ++i) {
            const glm::vec3 corner{(i & 1) ? x : -x, (i & 2) ? y : -y, (i & 4) ? z : -z};
            c[i] = t.pos + t.rot * (center + corner);
          }
          soup.quad(c[0], c[2], c[3], c[1]); // -z
          soup.quad(c[4], c[5], c[7], c[6]); // +z
          soup.quad(c[0], c[4], c[6], c[2]); // -x
          soup.quad(c[1], c[3], c[7], c[5]); // +x
          soup.quad(c[0], c[1], c[5], c[4]); // -y
          soup.quad(c[2], c[6], c[7], c[3]); // +y
        } break;
      }
    }

    // gathers the geometry and links of one object (the visitor of the walk)
    struct GeometryVisitor
    {
      Project::Project &project;
      uint32_t layers;
      Gathered &out;
      std::map<std::string, std::pair<std::vector<glm::vec3>, std::vector<uint32_t>>> &glbCache;

      void operator()(Project::Object &obj, Project::Object &srcObj, bool isInstance, bool expanding,
                      const WorldTransform &world, const WorldTransform &written, const std::vector<Entry*> &compList) const
      {
        if(!obj.enabled) return;
        bool moving = false;
        for(auto *comp : compList) {
          if(comp->id == C::NavObstacle::ID || comp->id == 11 /* Rigid-Body */ || comp->id == 12 /* Character-Body */) moving = true;
        }
        Soup soup{out.input};
        for(auto *comp : compList)
        {
          if(comp->id == 4) { // Collision-Mesh
            C::CollMesh::NavSource src{};
            {
              PropScope::Path compPath(comp->uuid);
              src = C::CollMesh::getNavSource(project, obj, *comp);
            }
            if(!src.valid || (src.maskWrite & layers) == 0) continue;
            if(moving) { ++out.skippedMoving; continue; }
            std::string key = src.gltfPath;
            auto names = src.meshNames;
            std::sort(names.begin(), names.end());
            for(auto &n : names) key += "|" + n;
            auto it = glbCache.find(key);
            if(it == glbCache.end()) {
              std::vector<glm::vec3> verts;
              std::vector<uint32_t> idx;
              std::string err;
              const std::unordered_set<std::string> nameSet(src.meshNames.begin(), src.meshNames.end());
              if(!Build::loadCollisionTriangles(src.gltfPath, nameSet, verts, idx, err)) {
                out.warnings.push_back("'" + obj.name + "': " + err);
                continue;
              }
              it = glbCache.emplace(key, std::make_pair(std::move(verts), std::move(idx))).first;
            }
            const auto &[verts, idx] = it->second;
            const bool mirrored = written.scale.x * written.scale.y * written.scale.z < 0.0f;
            const int base = (int)(out.input.verts.size() / 3);
            for(const auto &v : verts) {
              const glm::vec3 p = apply(written, v);
              out.input.verts.push_back(p.x);
              out.input.verts.push_back(p.y);
              out.input.verts.push_back(p.z);
            }
            for(size_t i = 0; i + 2 < idx.size(); i += 3) {
              out.input.tris.push_back(base + (int)idx[i]);
              out.input.tris.push_back(base + (int)idx[mirrored ? i + 2 : i + 1]);
              out.input.tris.push_back(base + (int)idx[mirrored ? i + 1 : i + 2]);
            }
            ++out.collMeshes;
          }
          else if(comp->id == 5) { // Collider
            C::CollBody::NavShape shape{};
            {
              PropScope::Path compPath(comp->uuid);
              shape = C::CollBody::getNavShape(obj, *comp);
            }
            if(shape.isTrigger || (shape.maskWrite & layers) == 0) continue;
            if(moving) { ++out.skippedMoving; continue; }
            tessellate(soup, shape, written);
            ++out.colliders;
          }
          else if(comp->id == C::NavLink::ID) {
            C::NavLink::Settings st{};
            {
              PropScope::Path compPath(comp->uuid);
              st = C::NavLink::getSettings(obj, *comp);
            }
            Nav::LinkSource link{};
            link.source = written.pos;
            link.forward = written.rot * glm::vec3{0, 0, 1};
            link.kind = (uint8_t)std::clamp(st.kind, 0, (int32_t)PN::LINK_KIND_COUNT - 1);
            link.endAuto = st.endAuto;
            link.bothWays = st.bothWays;
            link.startsOpen = st.startsOpen;
            link.userMask = (uint8_t)st.userMask;
            link.cost = st.cost;
            link.maxHeight = st.maxHeight;
            link.name = obj.name;
            // End = Child: the first child's position, as writeObject writes it
            const bool childExpanding = expanding || isInstance;
            if(!srcObj.children.empty()) {
              auto &child = *srcObj.children.front();
              PropScope::Path childPath(child.uuid);
              PropScope::PrefabLayer childLayer{child.propOverrides};
              WorldTransform cw{}, cwritten{};
              transformsOf(child, *sourceOf(project, child), childExpanding, world, false, cw, cwritten);
              link.end = cwritten.pos;
              link.hasEnd = true;
            } else if(isInstance && !obj.children.empty()) {
              PropScope::ResetScope freshScope;
              auto &child = *obj.children.front();
              PropScope::PrefabLayer childLayer{child.propOverrides};
              WorldTransform cw{}, cwritten{};
              transformsOf(child, *sourceOf(project, child), expanding, expanding ? world : WorldTransform{}, false, cw, cwritten);
              link.end = cwritten.pos;
              link.hasEnd = true;
            }
            out.input.links.push_back(link);
          }
        }
      }
    };

    void logWarnings(const std::string &who, const std::vector<std::string> &warnings)
    {
      for(auto &w : warnings) Utils::Logger::log(who + ": " + w, Utils::Logger::LEVEL_WARN);
    }

    std::string statsLine(const Nav::Result &r)
    {
      char buf[256];
      snprintf(buf, sizeof(buf), "%u polygons, %u vertices, %u links (%u drops), %u + %u bytes, %.1f ms",
        r.stats.polyCount, r.stats.vertCount, r.stats.linkCount, r.stats.autoLinks, r.stats.bytes, r.stats.runtimeBytes,
        r.stats.bakeMs);
      return buf;
    }
  }

  void gather(Project::Project &project, Project::Object &obj, Project::Object &srcObj, bool isInstance, bool expanding,
              const WorldTransform &world, const WorldTransform &written,
              const std::vector<Project::Component::Entry*> &compList, uint32_t layers, Gathered &out)
  {
    std::map<std::string, std::pair<std::vector<glm::vec3>, std::vector<uint32_t>>> glbCache{};
    GeometryVisitor visitor{project, layers, out, glbCache};
    visitor(obj, srcObj, isInstance, expanding, world, written, compList);
    walkChildren(project, obj, srcObj, isInstance, expanding, world, VisitFn{visitor});
  }

  void prepare(SceneCtx &ctx, Project::Object &obj, Project::Object &srcObj, Project::Component::Entry &comp,
               bool isInstance, bool expanding, const WorldTransform &world, const WorldTransform &written,
               const std::vector<Project::Component::Entry*> &compList)
  {
    ctx.navMeshPending = {};
    ctx.navMeshPending.entry = &comp;
    ctx.navMeshPending.ownerPos[0] = written.pos.x;
    ctx.navMeshPending.ownerPos[1] = written.pos.y;
    ctx.navMeshPending.ownerPos[2] = written.pos.z;

    const std::string who = "Nav Mesh on '" + obj.name + "' (" + ctx.eventWhere + ")";
    Nav::Settings settings{};
    uint32_t layers = 1;
    {
      PropScope::Path compPath(comp.uuid);
      settings = getSettings(obj, comp);
      layers = getLayers(obj, comp);
    }
    Gathered g{};
    gather(*ctx.project, obj, srcObj, isInstance, expanding, world, written, compList, layers, g);
    g.input.settings = settings;
    g.input.settings.boundsCenter = written.pos;
    logWarnings(who, g.warnings);

    const uint64_t uuid = (Nav::inputHash(g.input) * 31u + BAKE_VERSION) ^ ASSET_TAG;
    if(auto it = ctx.assetUUIDToIdx.find(uuid); it != ctx.assetUUIDToIdx.end()) {
      ctx.navMeshPending.assetIdx = it->second;
      return;
    }

    const auto fileName = Utils::toHex64(uuid);
    const auto outPath = fs::path{ctx.project->getPath()} / "filesystem" / fileName;
    if(fs::exists(outPath)) {
      Utils::Logger::log(who + ": unchanged since the last build (" + fileName + ")");
    } else {
      Nav::Result r{};
      if(!Nav::bake(g.input, r)) {
        Utils::Logger::log(who + ": " + r.error + " (" + std::to_string(g.collMeshes) + " collision meshes, " +
          std::to_string(g.colliders) + " colliders gathered); the level has no navigation mesh", Utils::Logger::LEVEL_ERROR);
        return;
      }
      logWarnings(who, r.warnings);
      Utils::Logger::log(who + ": " + statsLine(r) + " from " + std::to_string(r.stats.triCount) + " triangles (" +
        std::to_string(g.collMeshes) + " collision meshes, " + std::to_string(g.colliders) + " colliders" +
        (g.skippedMoving ? ", " + std::to_string(g.skippedMoving) + " moving left out" : std::string{}) + ")");

      const auto bytes = Nav::toBigEndian(r);
      fs::create_directories(outPath.parent_path());
      if(FILE* f = fopen(outPath.string().c_str(), "wb")) {
        fwrite(bytes.data(), 1, bytes.size(), f);
        fclose(f);
      } else {
        Utils::Logger::log(who + ": cannot write " + outPath.string(), Utils::Logger::LEVEL_ERROR);
        return;
      }
      fs::path mkAsset = fs::path{ctx.project->conf.pathN64Inst} / "bin" / "mkasset";
      std::string cmd = mkAsset.string() + " -c 1 -o \"" + outPath.parent_path().string() + "\" \"" + outPath.string() + "\"";
      if(!ctx.toolchain.runCmdSyncLogged(cmd)) {
        fs::remove(outPath);
        Utils::Logger::log(who + ": mkasset failed", Utils::Logger::LEVEL_ERROR);
        return;
      }
    }

    Project::AssetManagerEntry entry{
      .name = "Nav Mesh " + obj.name,
      .path = outPath.string(),
      .outPath = "filesystem/" + fileName,
      .romPath = "rom:/" + fileName,
      .type = Project::FileType::UNKNOWN,
    };
    entry.conf.uuid = uuid;
    ctx.addAsset(entry);
    ctx.navMeshPending.assetIdx = ctx.assetUUIDToIdx[uuid];
  }

  bool bakeForPreview(Project::Project &project, Project::Object &obj, Project::Component::Entry &comp, bool inScene,
                      Nav::Result &out, Gathered &gathered, glm::vec3 &offset)
  {
    gathered = Gathered{};
    PropScope::ResetScope freshScope;
    Project::Object &srcObj = *sourceOf(project, obj);
    const bool isInstance = obj.isPrefabInstance();
    // a scene object is written where it stands; a prefab's root is written at the origin, its children around it
    const bool prefabRoot = !inScene && obj.parent == nullptr;
    const bool expanding = !inScene;
    PropScope::PrefabLayer objLayer{obj.propOverrides};
    WorldTransform world{}, written{};
    transformsOf(obj, srcObj, expanding, WorldTransform{}, prefabRoot, world, written);
    std::vector<Entry*> comps{};
    compListOf(obj, srcObj, comps);
    Nav::Settings settings{};
    uint32_t layers = 1;
    {
      PropScope::Path compPath(comp.uuid);
      settings = getSettings(obj, comp);
      layers = getLayers(obj, comp);
    }
    gather(project, obj, srcObj, isInstance, expanding, world, written, comps, layers, gathered);
    gathered.input.settings = settings;
    gathered.input.settings.boundsCenter = written.pos;
    offset = obj.pos.resolve(obj.propOverrides) - written.pos;
    return Nav::bake(gathered.input, out);
  }

  std::string toSvg(const Nav::Result &r, const std::string &title)
  {
    const auto &h = r.header;
    const float minX = h.origin[0], minZ = h.origin[2];
    const float sizeX = std::max(h.boundsMax[0] - minX, 1.0f), sizeZ = std::max(h.boundsMax[2] - minZ, 1.0f);
    const float scale = 1000.0f / std::max(sizeX, sizeZ);
    const float w = sizeX * scale + 20.0f, hgt = sizeZ * scale + 60.0f;
    auto px = [&](float x) { return 10.0f + (x - minX) * scale; };
    auto pz = [&](float z) { return 50.0f + (z - minZ) * scale; };
    auto vert = [&](uint16_t v) {
      return glm::vec3{h.origin[0] + r.verts[v * 3u] * h.cellSize, h.origin[1] + r.verts[v * 3u + 1] * h.cellHeight,
                       h.origin[2] + r.verts[v * 3u + 2] * h.cellSize};
    };
    float minY = 1e30f, maxY = -1e30f;
    for(size_t v = 0; v < r.verts.size() / 3; ++v) { minY = std::min(minY, vert((uint16_t)v).y); maxY = std::max(maxY, vert((uint16_t)v).y); }
    const float rangeY = std::max(maxY - minY, 1.0f);

    std::string svg;
    char buf[512];
    snprintf(buf, sizeof(buf), "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"%.0f\" height=\"%.0f\" viewBox=\"0 0 %.0f %.0f\">\n"
      "<rect width=\"100%%\" height=\"100%%\" fill=\"#10162e\"/>\n", w, hgt, w, hgt);
    svg += buf;
    snprintf(buf, sizeof(buf), "<text x=\"10\" y=\"22\" fill=\"#eef0fb\" font-family=\"monospace\" font-size=\"16\">%s</text>\n"
      "<text x=\"10\" y=\"40\" fill=\"#a4acd2\" font-family=\"monospace\" font-size=\"12\">%s</text>\n",
      title.c_str(), statsLine(r).c_str());
    svg += buf;
    // polygons, shaded by height (low: blue, high: green)
    for(const auto &p : r.polys) {
      std::string pts;
      float y = 0.0f;
      for(uint32_t i = 0; i < p.vertCount; ++i) {
        const auto v = vert(p.verts[i]);
        y += v.y;
        snprintf(buf, sizeof(buf), "%.1f,%.1f ", px(v.x), pz(v.z));
        pts += buf;
      }
      const float t = (y / (float)p.vertCount - minY) / rangeY;
      const int g = 90 + (int)(t * 120.0f), b = 170 - (int)(t * 90.0f);
      snprintf(buf, sizeof(buf), "<polygon points=\"%s\" fill=\"rgb(40,%d,%d)\" fill-opacity=\"0.85\" stroke=\"#6c7bd0\" stroke-width=\"0.5\"/>\n",
        pts.c_str(), g, b);
      svg += buf;
    }
    // walls and ledges (edges with no polygon behind them)
    for(const auto &p : r.polys) {
      for(uint32_t i = 0; i < p.vertCount; ++i) {
        if(p.neis[i] != PN::NULL_IDX) continue;
        const auto a = vert(p.verts[i]), b = vert(p.verts[(i + 1) % p.vertCount]);
        snprintf(buf, sizeof(buf), "<line x1=\"%.1f\" y1=\"%.1f\" x2=\"%.1f\" y2=\"%.1f\" stroke=\"#ffd75a\" stroke-width=\"1.5\"/>\n",
          px(a.x), pz(a.z), px(b.x), pz(b.z));
        svg += buf;
      }
    }
    // links: drops orange, climbs cyan, the rest magenta
    for(const auto &l : r.links) {
      const char* col = l.kind == (uint8_t)PN::LinkKind::JumpDown ? "#ff8a3d" : l.kind == (uint8_t)PN::LinkKind::Climb ? "#39d5ff" : "#ff5cf0";
      snprintf(buf, sizeof(buf), "<line x1=\"%.1f\" y1=\"%.1f\" x2=\"%.1f\" y2=\"%.1f\" stroke=\"%s\" stroke-width=\"2\"/>"
        "<circle cx=\"%.1f\" cy=\"%.1f\" r=\"2.5\" fill=\"%s\"/>\n",
        px(l.start[0]), pz(l.start[2]), px(l.end[0]), pz(l.end[2]), col, px(l.end[0]), pz(l.end[2]), col);
      svg += buf;
    }
    svg += "</svg>\n";
    return svg;
  }

  bool runCommand(const std::string &projectPath, const std::string &prefabName, const std::string &outDir)
  {
    Project::Project project{projectPath};
    Project::Project* prevProject = ctx.project;
    ctx.project = &project;
    struct Restore { Project::Project* prev; ~Restore() { ctx.project = prev; } } restore{prevProject};

    bool any = false, ok = true;
    for(auto &asset : project.getAssets().getTypeEntries(Project::FileType::PREFAB)) {
      if(!asset.prefab) continue;
      if(!prefabName.empty() && asset.name != prefabName && asset.name != prefabName + ".prefab") continue;
      // every Nav Mesh in the prefab, with the frame a prefab build writes (the root at the origin)
      walk(project, asset.prefab->obj, true, WorldTransform{}, true,
        [&](Project::Object &obj, Project::Object &srcObj, bool isInstance, bool expanding, const WorldTransform &world,
            const WorldTransform &written, const std::vector<Entry*> &compList) {
          for(auto* comp : compList) {
            if(comp->id != C::NavMesh::ID) continue;
            any = true;
            Nav::Settings settings{};
            uint32_t layers = 1;
            {
              PropScope::Path compPath(comp->uuid);
              settings = getSettings(obj, *comp);
              layers = getLayers(obj, *comp);
            }
            Gathered g{};
            gather(project, obj, srcObj, isInstance, expanding, world, written, compList, layers, g);
            g.input.settings = settings;
            g.input.settings.boundsCenter = written.pos;
            const std::string who = asset.name + " / " + obj.name;
            logWarnings(who, g.warnings);
            Nav::Result r{};
            if(!Nav::bake(g.input, r)) {
              printf("%s: FAILED: %s\n", who.c_str(), r.error.c_str());
              ok = false;
              return;
            }
            logWarnings(who, r.warnings);
            printf("%s: %s from %u triangles (%u collision meshes, %u colliders, %u moving left out), "
                   "bounds %.0f x %.0f x %.0f, grid %u x %u\n",
              who.c_str(), statsLine(r).c_str(), r.stats.triCount, g.collMeshes, g.colliders, g.skippedMoving,
              (double)(r.stats.boundsMax.x - r.stats.boundsMin.x), (double)(r.stats.boundsMax.y - r.stats.boundsMin.y),
              (double)(r.stats.boundsMax.z - r.stats.boundsMin.z), r.stats.gridW, r.stats.gridH);
            if(!outDir.empty()) {
              fs::create_directories(outDir);
              std::string base = asset.name;
              if(base.ends_with(".prefab")) base.resize(base.size() - 7);
              const auto path = fs::path{outDir} / (base + ".navmesh.svg");
              Utils::FS::saveTextFile(path.string(), toSvg(r, who));
            }
            break;
          }
        });
    }
    if(!any) printf("no Nav Mesh found%s\n", prefabName.empty() ? "" : (" in " + prefabName).c_str());
    return ok && any;
  }
}
