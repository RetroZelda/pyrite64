# Nav Link

A place where an agent leaves the {doc}`Nav Mesh <navMesh>` and arrives somewhere walking does not reach: up a wall,
down a drop, across a gap, through a door. The Nav Mesh above it bakes it into the mesh; a path search takes it when
the agent may (the game decides who may take which kind).

The link starts at the mesh nearest its object. It ends at its object's first child, or, for a climb with **End** set
to **Auto**, at the top of the wall the object faces (its +Z arrow), found on the collision geometry when the mesh bakes.
The viewport draws it as an arc from start to end with an arrowhead (two for a link both ways).

## Options

| Option | Description |
|--------|-------------|
| **Kind** | **Climb**, **Jump Down**, **Jump Across**, **Door** or **Custom 1** to **4**. The engine gives the kinds no meaning: the game's filters decide who takes which. |
| **End** | **Child**: the first child's position. **Auto**: the top of the wall the object faces (climbs). The probe rises up the face until nothing is in front of it, then drops behind the lip onto walkable ground. |
| **Both Ways** | Usable from the end back to the start too. A climb is up only. |
| **Starts Open** | Usable when the level loads. |
| **Users** | Bits the game gives its agents; a request needs one in common. 255 = everyone. |
| **Cost** | Multiplies the link's length in a search: higher makes agents prefer to walk round. |
| **Max Height** | End = Auto: the highest wall top searched. |

## Pins

| Input | Effect |
|-------|--------|
| **Open** | Agents may take the link. |
| **Close** | Agents may not (a door shut). |
| **Toggle** | The other of the two. |

Disabling the object closes its links too; enabling it again sets them as its last state.

## Notes

- A link whose end finds no walkable ground (or whose two ends are on one polygon) is left out, with a warning in the
  build log and in the Nav Mesh's inspector.
- The component finds its baked links at runtime by its position, so it should not move.
