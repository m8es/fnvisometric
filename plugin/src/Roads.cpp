#include "Roads.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>

#include "common/IDebugLog.h"

namespace fnviso::roads
{
    namespace
    {
        // Columns, as Immersive Travel's RoutePlan reads them:
        //   nodes:  x  y  adjStart  adjCount
        //   adj:    node  edge  cost
        //   edges:  ptStart  ptCount  nodeA  nodeB  length
        //   points: x  y  cumAlongEdge  edge
        struct Node { float x, y; int adjStart, adjCount; };
        struct Adj { int node, edge; float cost; };
        struct Edge { int ptStart, ptCount, a, b; float len; };
        struct Pt { float x, y, cum; int edge; };

        std::vector<Node> g_nodes;
        std::vector<Adj> g_adj;
        std::vector<Edge> g_edges;
        std::vector<Pt> g_pts;
        bool g_tried = false, g_ok = false;

        bool ReadRows(const char* name, int cols, std::vector<std::vector<double>>& rows)
        {
            char path[260];
            std::snprintf(path, sizeof(path), "Data\\config\\FNVIsometric\\%s", name);
            FILE* f = std::fopen(path, "r");
            if (!f)
            {
                _MESSAGE("Roads: missing %s", path);
                return false;
            }
            char line[256];
            while (std::fgets(line, sizeof(line), f))
            {
                std::vector<double> row;
                char* p = line;
                for (int c = 0; c < cols; ++c)
                {
                    char* end = nullptr;
                    const double v = std::strtod(p, &end);
                    if (end == p)
                        break;
                    row.push_back(v);
                    p = end;
                }
                if (static_cast<int>(row.size()) == cols)
                    rows.push_back(row);
            }
            std::fclose(f);
            return !rows.empty();
        }

        bool Load()
        {
            if (g_tried)
                return g_ok;
            g_tried = true;
            std::vector<std::vector<double>> n, a, e, p;
            if (!ReadRows("roads_nodes.tsv", 4, n) || !ReadRows("roads_adj.tsv", 3, a) ||
                !ReadRows("roads_edges.tsv", 5, e) || !ReadRows("roads_points.tsv", 4, p))
                return false;
            for (auto& r : n) g_nodes.push_back({ float(r[0]), float(r[1]), int(r[2]), int(r[3]) });
            for (auto& r : a) g_adj.push_back({ int(r[0]), int(r[1]), float(r[2]) });
            for (auto& r : e) g_edges.push_back({ int(r[0]), int(r[1]), int(r[2]), int(r[3]), float(r[4]) });
            for (auto& r : p) g_pts.push_back({ float(r[0]), float(r[1]), float(r[2]), int(r[3]) });
            // Sanity: every index in range.
            const int nn = int(g_nodes.size()), na = int(g_adj.size()), ne = int(g_edges.size()), np = int(g_pts.size());
            for (const Node& x : g_nodes)
                if (x.adjStart < 0 || x.adjStart + x.adjCount > na) return false;
            for (const Adj& x : g_adj)
                if (x.node < 0 || x.node >= nn || x.edge < 0 || x.edge >= ne) return false;
            for (const Edge& x : g_edges)
                if (x.ptStart < 0 || x.ptStart + x.ptCount > np || x.ptCount < 1 || x.a < 0 || x.a >= nn || x.b < 0 || x.b >= nn) return false;
            for (const Pt& x : g_pts)
                if (x.edge < 0 || x.edge >= ne) return false;
            g_ok = true;
            _MESSAGE("Roads: %d junctions, %d road stretches, %d points", nn, ne, np);
            return true;
        }

        void Add(std::vector<Point>& out, float x, float y)
        {
            float cum = 0.0f;
            if (!out.empty())
            {
                const float dx = x - out.back().x, dy = y - out.back().y;
                const float l = std::sqrt(dx * dx + dy * dy);
                if (l < 1.0f)
                    return;
                cum = out.back().cum + l;
            }
            out.push_back({ x, y, cum });
        }
        void Walk(std::vector<Point>& out, int from, int to)
        {
            for (int i = from;; i += (to >= from ? 1 : -1))
            {
                Add(out, g_pts[i].x, g_pts[i].y);
                if (i == to)
                    break;
            }
        }
        int Nearest(float x, float y, float& dist)
        {
            int best = 0;
            float bestD = (std::numeric_limits<float>::max)();
            for (int i = 0; i < int(g_pts.size()); ++i)
            {
                const float dx = g_pts[i].x - x, dy = g_pts[i].y - y, d = dx * dx + dy * dy;
                if (d < bestD)
                {
                    bestD = d;
                    best = i;
                }
            }
            dist = std::sqrt(bestD);
            return best;
        }
    }

    bool Loaded() { return Load(); }

    float Plan(float sx, float sy, float dx, float dy, std::vector<Point>& out)
    {
        out.clear();
        Add(out, sx, sy);
        const float direct = std::sqrt((dx - sx) * (dx - sx) + (dy - sy) * (dy - sy));
        if (!Load())
        {
            Add(out, dx, dy);
            return out.back().cum;
        }
        float destOff, startOff;
        const int destPt = Nearest(dx, dy, destOff), startPt = Nearest(sx, sy, startOff);

        // Dijkstra from the destination's road stretch (a few hundred junctions: a scan is fine).
        const int nn = int(g_nodes.size());
        const float inf = (std::numeric_limits<float>::max)();
        std::vector<float> dist(nn, inf);
        std::vector<int> prev(nn, -1), prevEdge(nn, -1);
        std::vector<char> done(nn, 0);
        const Edge& de = g_edges[g_pts[destPt].edge];
        const float destCum = g_pts[destPt].cum;
        dist[de.a] = (std::min)(dist[de.a], destCum);
        dist[de.b] = (std::min)(dist[de.b], de.len - destCum);
        for (;;)
        {
            int cur = -1;
            for (int i = 0; i < nn; ++i)
                if (!done[i] && dist[i] < inf && (cur < 0 || dist[i] < dist[cur]))
                    cur = i;
            if (cur < 0)
                break;
            done[cur] = 1;
            const Node& n = g_nodes[cur];
            for (int k = n.adjStart; k < n.adjStart + n.adjCount; ++k)
            {
                const Adj& a = g_adj[k];
                const float d = dist[cur] + a.cost;
                if (d < dist[a.node])
                {
                    dist[a.node] = d;
                    prev[a.node] = cur;
                    prevEdge[a.node] = a.edge;
                }
            }
        }

        // Best way onto the network from the start's road stretch.
        const int startEdge = g_pts[startPt].edge, destEdge = g_pts[destPt].edge;
        const Edge& se = g_edges[startEdge];
        const float startCum = g_pts[startPt].cum;
        float cost = dist[se.a] < inf ? dist[se.a] + startCum : inf;
        int way = 1;
        if (dist[se.b] < inf && dist[se.b] + se.len - startCum < cost)
        {
            cost = dist[se.b] + se.len - startCum;
            way = 2;
        }
        if (startEdge == destEdge && std::fabs(startCum - destCum) <= cost)
        {
            cost = std::fabs(startCum - destCum);
            way = 3;
        }
        cost += 1.5f * (startOff + destOff);
        if (cost >= inf * 0.5f || cost > 4.0f * direct)
        {
            Add(out, dx, dy);
            _MESSAGE("Roads: cross-country, %.0f units", out.back().cum);
            return out.back().cum;
        }

        if (way == 3)
            Walk(out, startPt, destPt);
        else
        {
            int node;
            if (way == 1)
            {
                Walk(out, startPt, se.ptStart);
                node = se.a;
            }
            else
            {
                Walk(out, startPt, se.ptStart + se.ptCount - 1);
                node = se.b;
            }
            for (int guard = 0; prev[node] >= 0 && guard < nn; ++guard)
            {
                const Edge& e = g_edges[prevEdge[node]];
                const int first = e.ptStart, last = e.ptStart + e.ptCount - 1;
                if (e.a == node)
                    Walk(out, first, last);
                else
                    Walk(out, last, first);
                node = prev[node];
            }
            Walk(out, node == de.a ? de.ptStart : de.ptStart + de.ptCount - 1, destPt);
        }
        Add(out, dx, dy);
        _MESSAGE("Roads: route %.0f units over %d points (straight line %.0f)", out.back().cum,
                 int(out.size()), direct);
        return out.back().cum;
    }
}
