# Recast (recastnavigation)

The `Recast` library of [recastnavigation](https://github.com/recastnavigation/recastnavigation), tag `v1.6.0`
(commit 6dc1667), unmodified. Only `Recast/` is vendored: the editor bakes navigation meshes with it at build
time (`src/build/nav/navBake.cpp`). Detour, DetourCrowd, DetourTileCache, DebugUtils and RecastDemo are not
included; the N64 runtime reads its own format (`n64/engine/include/nav/navFormat.h`).

License: zlib, see `License.txt`.
