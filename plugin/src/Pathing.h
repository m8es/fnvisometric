#pragma once
// Click-to-move pathfinding on the game's own navmesh. Reads the navmesh of
// the player's cell (vertices, triangles, neighbour links), runs A* over the
// triangles and string-pulls the corridor (funnel algorithm) into waypoints.
// Cross-mesh edges (other meshes in the cell, neighbouring exterior cells) are
// followed through the game's own NavMesh::GetMatchingEdge, loading meshes on demand.

#include <vector>

namespace fnviso::pathing
{
    struct Point { float x, y, z; };

    // Waypoints from the player's position to goal (goal included, start not).
    // False if either end is off the navmesh or no route exists.
    bool FindPath(const float goal[3], std::vector<Point>& out);
}
