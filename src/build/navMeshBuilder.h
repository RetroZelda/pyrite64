/**
* @copyright 2026 - Full-Frontal fork
* @license MIT
*/
// Fork: navigation meshes. A Nav Mesh component bakes the collision under its object: every Collision-Mesh and
// solid Collider of the object and its subtree whose write mask meets the component's Layers, placed exactly as
// Build::writeObject writes those objects, plus the subtree's Nav Links. Objects with a Nav Obstacle or a
// Rigid-Body are left out (they move or open). The result is an asset (filesystem/<hash>), built once per content.
#pragma once
#include <string>
#include <vector>
#include "projectBuilder.h"
#include "nav/navBake.h"

namespace Project { class Project; class Object; }
namespace Project::Component { struct Entry; }

namespace Build::NavMeshBuild
{
  struct Gathered
  {
    Nav::Input input{};
    uint32_t collMeshes{0};      // Collision-Mesh components baked
    uint32_t colliders{0};       // Collider components baked
    uint32_t skippedMoving{0};   // left out: a Rigid-Body or a Nav Obstacle on their object
    std::vector<std::string> warnings{};
  };

  // The bake settings of a Nav Mesh component (its props resolved for obj, as the build does).
  Nav::Settings getSettings(Project::Object &obj, Project::Component::Entry &comp);
  uint32_t getLayers(Project::Object &obj, Project::Component::Entry &comp);

  // Gathers what a Nav Mesh on 'obj' bakes. The arguments are writeObject's for the owner: its source node, whether
  // it is a prefab instance, whether the walk expands prefabs, its world transform and the transform written for it,
  // and its enabled components. Positions come out in the frame the objects are written in.
  void gather(Project::Project &project, Project::Object &obj, Project::Object &srcObj, bool isInstance, bool expanding,
              const WorldTransform &world, const WorldTransform &written,
              const std::vector<Project::Component::Entry*> &compList, uint32_t layers, Gathered &out);

  // Called by writeObject before it writes the components of an object with a Nav Mesh: bakes (or finds the asset
  // already built for the same content) and leaves the asset index for the component's build() to write.
  void prepare(SceneCtx &ctx, Project::Object &obj, Project::Object &srcObj, Project::Component::Entry &comp,
               bool isInstance, bool expanding, const WorldTransform &world, const WorldTransform &written,
               const std::vector<Project::Component::Entry*> &compList);

  // The editor's preview: bakes the Nav Mesh of an object the way the build would. inScene: obj is an object of the
  // loaded scene; otherwise a node of a prefab being edited (its root bakes as a prefab build does). 'offset' moves
  // the result to where the editor draws the object.
  bool bakeForPreview(Project::Project &project, Project::Object &obj, Project::Component::Entry &comp, bool inScene,
                      Nav::Result &out, Gathered &gathered, glm::vec3 &offset);

  // --cmd navmesh: bakes the Nav Mesh of every prefab and scene object that has one (or of the prefab named), prints
  // what it made and writes a top view of each to outDir (SVG) when given.
  bool runCommand(const std::string &projectPath, const std::string &prefabName, const std::string &outDir);

  // A top view of a baked mesh as SVG: polygons, walls, links. For the CLI and the docs.
  std::string toSvg(const Nav::Result &r, const std::string &title);
}
