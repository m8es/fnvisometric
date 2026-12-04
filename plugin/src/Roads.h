#pragma once
// The Mojave's road network (Data\config\FNVIsometric\roads_*.tsv, traced from the Pip-Boy
// world map; from Jeremy's Immersive Travel) and a route planner over it.
#include <vector>

namespace fnviso::roads
{
    struct Point { float x, y, cum; };   // cum = running distance along the route

    // Start -> nearest road -> along the roads -> destination. Falls back to a straight line
    // when the road data is missing or the roads are hopeless for this trip (over 4x the
    // straight distance). Returns the route length.
    float Plan(float sx, float sy, float dx, float dy, std::vector<Point>& out);
    bool Loaded();
}
