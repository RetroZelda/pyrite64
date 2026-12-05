# Nav Mesh

Bakes the walkable ground under its object into a navigation mesh when the project builds, for AI to find its way:\
convex polygons with their neighbours, and links where walking does not reach (climbs, drops, jumps, doors).\
The game asks the engine for paths over it (see {ref}`Runtime <navmesh-runtime>` below).

Put it on the root of a level prefab (or of a scene's static geometry). It bakes its object and everything below it:

- every **Collision-Mesh** whose **Is Affecting** mask has one of the **Layers**, placed exactly as the build places it;
- every solid **Collider** (not a trigger) with one of the **Layers**, as a box, sphere, cylinder, capsule, cone or pyramid;
- every {doc}`Nav Link <navLink>` below it.

Objects with a **Rigid-Body**, a **Character-Body** or a {doc}`Nav Obstacle <navObstacle>` are left out: they move or
open, so the mesh does not wall them in. A Nav Obstacle blocks the ground under it at runtime instead.

## Options

| Option | Description |
|--------|-------------|
| **Agent Radius** | Walls stay this far from the mesh's edges. Use the radius of the largest body that walks it. |
| **Agent Height** | Less room than this under a ceiling is not walkable. |
| **Agent Climb** | A step up or down this high is walked; a higher one is a ledge (and may get a drop link). |
| **Max Slope** | The steepest walkable ground, in degrees. |
| **Cell Size**, **Cell Height** | The voxel size across and up. Smaller follows walls closer but makes more polygons and bakes slower. A level too wide for the cell size gets a larger one, with a warning. |
| **Min Region** | Islands smaller than this many cells across are dropped (the tops of small props). |
| **Merge Region** | Regions smaller than this many cells across merge into a neighbour. |
| **Max Edge Length** | Longer mesh edges are split (world units, 0 = never). |
| **Max Edge Error** | How far a simplified edge may stray from the walls, in cells. |
| **Layers** | The collision layers baked. Agents usually stand on the World layer. |
| **Drop Links** | Adds a one-way **Jump Down** link wherever a ledge drops onto walkable ground. |
| **Drop Link Height** | The highest drop a link is made for. |
| **Bake Bounds** | Half the size of a box around this object, per axis, that is baked (0 = no limit). Keeps a huge ground plane from making a huge mesh. |

Below the options, **Bake** bakes the mesh now and **Show** draws it in every viewport: walls and ledges yellow, inner
edges blue, and the links as arcs (climbs cyan, drops orange, the rest magenta). The info line gives the polygons,
vertices, links, the asset's size and what the N64 allocates for it besides, and the bake time; warnings (a link whose
end found no ground) are listed under it. The build bakes again, so the preview never has to be up to date.

## Building

- The bake runs when the build writes the Nav Mesh's object, with Recast (vendored). Its result is an asset named by a
  hash of everything it read, so an unchanged level is not baked again.
- The build log has a line per Nav Mesh: polygons, links, bytes, bake time, and what it gathered.
- `pyrite64 --cli --cmd navmesh project.p64proj [--prefab <name>] [--dir <folder>]` bakes every prefab's Nav Mesh (or one
  prefab's) without building, prints the same, and with `--dir` writes a top view of each as SVG.

(navmesh-runtime)=
## Runtime

- The component loads the asset and registers the mesh while its object is enabled (`nav/navMesh.h`: `P64::Nav::locate`
  finds the mesh and polygon under a point).
- The queries are in `nav/navCore.h`: the nearest polygon, a straight walk over the mesh (`raycast`), the path search
  (`findPath`: A*, Dijkstra or greedy best-first, with a node budget and partial results), the corners of a path
  (`straightPath`, the funnel), and the obstacles.
- The mesh moves with its object (a level spawned elsewhere) but never turns or scales with it.
- `P64::Nav::debugDraw` queues debug lines for the polygons and links near a point (drawn while the debug overlay is open).
- A mesh is about 28 bytes a polygon plus its vertices, links and a grid; the N64 allocates about 5 bytes a polygon more.
