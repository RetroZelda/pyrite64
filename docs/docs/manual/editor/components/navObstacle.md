# Nav Obstacle

A box agents do not walk through while its object is enabled: a cut into a baked {doc}`Nav Mesh <navMesh>` at runtime,
for things that open, close or move (a gate, a door, a push block, a crate at rest).

Its object's own collision is not baked into the mesh: the obstacle stands in for it, and the way opens again when the
object is disabled or moves away. The polygons under the box are blocked (the polygon itself is tested against the
box, not only its bounds); the mesh itself is not re-cut, so a polygon partly under the box is blocked whole.

## Options

| Option | Description |
|--------|-------------|
| **Half Size** | Half the box's size along the object's axes (times its scale). |
| **Offset** | The box's center from the object's origin (times its scale). |

The viewport draws the box in red.

## Runtime

- Enabled, it blocks; disabled, it frees what it blocked. Moving, turning or scaling it blocks again where it is.
- Obstacles overlapping one another count up: a polygon is free once every obstacle over it is gone.
- A search never enters a blocked polygon and a straight walk stops at one.
