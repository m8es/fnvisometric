#include "Pathing.h"

#include <Windows.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <queue>
#include <vector>

#include "common/IDebugLog.h"
#include "nvse/GameObjects.h"
#include "nvse/GameForms.h"

namespace fnviso::pathing
{
    namespace
    {
        // Layouts (Steam 1.4.0.525, from the decomp's NavMesh / TESObjectCELL headers):
        //   TESObjectCELL+0x64  NavMeshCollection* (BSSimpleArray<NavMeshPtr>: vtbl, buffer, size, alloc)
        //   NavMesh+0x2C/+0x30  Vertices buffer/size  (NiPoint3, 12 bytes)
        //   NavMesh+0x3C/+0x40  Triangles buffer/size (NavMeshTriangle, 16 bytes:
        //                       u16 verts[3], u16 links[3], u32 flags; flag bit e set =
        //                       edge e links through extra info (another mesh) - skipped)
        constexpr std::size_t kCellNavMeshes = 0x64;   // dump: TESTexture vtbl at +0x58, so +0x64 (xNVSE says 0x60)
        constexpr std::size_t kVertBuf = 0x2C, kVertSize = 0x30, kTriBuf = 0x3C, kTriSize = 0x40;
        constexpr std::uint16_t kNoLink = 0xFFFF;
        constexpr unsigned kMaxTris = 60000;
        constexpr float kZTolerance = 160.0f;

        struct Tri { std::uint16_t v[3]; std::uint16_t link[3]; std::uint32_t flags; };
        struct V3 { float x, y, z; };

        struct Mesh
        {
            const V3* verts = nullptr;
            unsigned nVerts = 0;
            const Tri* tris = nullptr;
            unsigned nTris = 0;
        };

        template <class T> bool Read(const void* base, std::size_t off, T& out)
        {
            __try
            {
                out = *reinterpret_cast<const T*>(reinterpret_cast<const std::uint8_t*>(base) + off);
                return true;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                return false;
            }
        }

        TESObjectCELL* g_dumped = nullptr;
        void DumpCell(TESObjectCELL* cell)
        {
            if (g_dumped == cell || !cell)
                return;
            g_dumped = cell;
            UInt32 d[16] = {};
            for (int i = 0; i < 16; ++i)
                Read(cell, 0x50 + i * 4, d[i]);
            _MESSAGE("Path: cell %08X @%p +50: %08X %08X %08X %08X | %08X %08X %08X %08X | %08X %08X %08X %08X | %08X %08X %08X %08X",
                     cell->refID, static_cast<void*>(cell), d[0], d[1], d[2], d[3], d[4], d[5], d[6], d[7], d[8], d[9],
                     d[10], d[11], d[12], d[13], d[14], d[15]);
            void* coll = nullptr;
            if (Read(cell, kCellNavMeshes, coll) && coll)
            {
                UInt32 c[4] = {};
                for (int i = 0; i < 4; ++i)
                    Read(coll, i * 4, c[i]);
                _MESSAGE("Path:   +64 -> %p: %08X %08X %08X %08X", coll, c[0], c[1], c[2], c[3]);
                void* first = nullptr;
                if (c[1] && Read(reinterpret_cast<void*>(static_cast<std::uintptr_t>(c[1])), 0, first) && first)
                {
                    UInt32 n[20] = {};
                    for (int i = 0; i < 20; ++i)
                        Read(first, i * 4, n[i]);
                    _MESSAGE("Path:   mesh0 %p: +00 %08X %08X %08X %08X %08X %08X %08X %08X %08X %08X", first, n[0], n[1], n[2],
                             n[3], n[4], n[5], n[6], n[7], n[8], n[9]);
                    _MESSAGE("Path:   mesh0 +28 %08X %08X %08X %08X | +38 %08X %08X %08X %08X", n[10], n[11], n[12], n[13],
                             n[14], n[15], n[16], n[17]);
                }
            }
        }

        bool LoadMeshes(TESObjectCELL* cell, std::vector<Mesh>& out)
        {
            DumpCell(cell);
            void* coll = nullptr;
            if (!cell || !Read(cell, kCellNavMeshes, coll) || !coll)
                return false;
            void** buf = nullptr;
            unsigned n = 0;
            if (!Read(coll, 4, buf) || !Read(coll, 8, n) || !buf || n == 0 || n > 64)
            {
                _MESSAGE("Path: navmesh array rejected (buf %p, n %u)", static_cast<void*>(buf), n);
                return false;
            }
            for (unsigned i = 0; i < n; ++i)
            {
                void* nm = nullptr;
                if (!Read(buf, i * 4, nm) || !nm)
                    continue;
                Mesh m;
                if (!Read(nm, kVertBuf, m.verts) || !Read(nm, kVertSize, m.nVerts) || !Read(nm, kTriBuf, m.tris) ||
                    !Read(nm, kTriSize, m.nTris))
                    continue;
                _MESSAGE("Path: navmesh %u @%p: %u verts @%p, %u tris @%p", i, nm, m.nVerts,
                         static_cast<const void*>(m.verts), m.nTris, static_cast<const void*>(m.tris));
                if (!m.verts || !m.tris || m.nVerts == 0 || m.nTris == 0 || m.nTris > kMaxTris || m.nVerts > kMaxTris * 3)
                    continue;
                out.push_back(m);
            }
            return !out.empty();
        }

        float Cross2(float ax, float ay, float bx, float by) { return ax * by - ay * bx; }

        // Point-in-triangle in XY; returns the triangle's Z at that point.
        bool InTri(const Mesh& m, unsigned t, float x, float y, float& z)
        {
            const Tri& tr = m.tris[t];
            if (tr.v[0] >= m.nVerts || tr.v[1] >= m.nVerts || tr.v[2] >= m.nVerts)
                return false;
            const V3 &a = m.verts[tr.v[0]], &b = m.verts[tr.v[1]], &c = m.verts[tr.v[2]];
            const float d1 = Cross2(b.x - a.x, b.y - a.y, x - a.x, y - a.y);
            const float d2 = Cross2(c.x - b.x, c.y - b.y, x - b.x, y - b.y);
            const float d3 = Cross2(a.x - c.x, a.y - c.y, x - c.x, y - c.y);
            const bool neg = d1 < 0 || d2 < 0 || d3 < 0, pos = d1 > 0 || d2 > 0 || d3 > 0;
            if (neg && pos)
                return false;
            const float area = Cross2(b.x - a.x, b.y - a.y, c.x - a.x, c.y - a.y);
            if (std::fabs(area) < 1e-3f)
                return false;
            const float wa = Cross2(b.x - x, b.y - y, c.x - x, c.y - y) / area;
            const float wb = Cross2(c.x - x, c.y - y, a.x - x, a.y - y) / area;
            z = wa * a.z + wb * b.z + (1.0f - wa - wb) * c.z;
            return true;
        }

        int FindTri(const Mesh& m, const float p[3])
        {
            int best = -1;
            float bestDz = kZTolerance;
            for (unsigned t = 0; t < m.nTris; ++t)
            {
                float z;
                if (InTri(m, t, p[0], p[1], z) && std::fabs(z - p[2]) < bestDz)
                {
                    bestDz = std::fabs(z - p[2]);
                    best = static_cast<int>(t);
                }
            }
            return best;
        }

        V3 Centroid(const Mesh& m, unsigned t);

        // Off the mesh (inside furniture, a wall, a click on a table): the triangle whose
        // centroid is nearest in XY within kSnapDist and kZTolerance.
        constexpr float kSnapDist = 400.0f;
        int NearestTri(const Mesh& m, const float p[3], float& dist)
        {
            int best = -1;
            dist = kSnapDist;
            for (unsigned t = 0; t < m.nTris; ++t)
            {
                const Tri& tr = m.tris[t];
                if (tr.v[0] >= m.nVerts || tr.v[1] >= m.nVerts || tr.v[2] >= m.nVerts)
                    continue;
                const V3 c = Centroid(m, t);
                if (std::fabs(c.z - p[2]) > kZTolerance)
                    continue;
                const float d = std::sqrt((c.x - p[0]) * (c.x - p[0]) + (c.y - p[1]) * (c.y - p[1]));
                if (d < dist)
                {
                    dist = d;
                    best = static_cast<int>(t);
                }
            }
            return best;
        }

        V3 Centroid(const Mesh& m, unsigned t)
        {
            const Tri& tr = m.tris[t];
            const V3 &a = m.verts[tr.v[0]], &b = m.verts[tr.v[1]], &c = m.verts[tr.v[2]];
            return { (a.x + b.x + c.x) / 3, (a.y + b.y + c.y) / 3, (a.z + b.z + c.z) / 3 };
        }

        float Dist(const V3& a, const V3& b)
        {
            const float dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
            return std::sqrt(dx * dx + dy * dy + dz * dz);
        }

        bool Neighbour(const Mesh& m, unsigned t, int e, unsigned& n)
        {
            const Tri& tr = m.tris[t];
            if (tr.flags & (1u << e))
                return false;   // cross-mesh link (extra edge info), not followed in v1
            const std::uint16_t l = tr.link[e];
            if (l == kNoLink || l >= m.nTris)
                return false;
            n = l;
            return true;
        }

        bool AStar(const Mesh& m, unsigned start, unsigned goal, const V3& goalPt, std::vector<unsigned>& corridor)
        {
            std::vector<float> g(m.nTris, 1e30f);
            std::vector<int> parent(m.nTris, -1);
            std::vector<V3> cent(m.nTris);
            std::vector<bool> haveCent(m.nTris, false);
            auto C = [&](unsigned t) -> const V3& {
                if (!haveCent[t]) { cent[t] = Centroid(m, t); haveCent[t] = true; }
                return cent[t];
            };
            using Item = std::pair<float, unsigned>;
            std::priority_queue<Item, std::vector<Item>, std::greater<Item>> open;
            g[start] = 0;
            open.push({ Dist(C(start), goalPt), start });
            int expanded = 0;
            while (!open.empty())
            {
                const unsigned t = open.top().second;
                open.pop();
                if (t == goal)
                    break;
                if (++expanded > 40000)
                    return false;
                for (int e = 0; e < 3; ++e)
                {
                    unsigned n;
                    if (!Neighbour(m, t, e, n))
                        continue;
                    const float ng = g[t] + Dist(C(t), C(n));
                    if (ng < g[n])
                    {
                        g[n] = ng;
                        parent[n] = static_cast<int>(t);
                        open.push({ ng + Dist(C(n), goalPt), n });
                    }
                }
            }
            if (parent[goal] < 0 && goal != start)
                return false;
            corridor.clear();
            for (int t = static_cast<int>(goal); t >= 0; t = (static_cast<unsigned>(t) == start) ? -1 : parent[t])
                corridor.push_back(static_cast<unsigned>(t));
            std::reverse(corridor.begin(), corridor.end());
            return true;
        }

        // Shared edge of a and b as (left, right) seen walking from a into b.
        bool Portal(const Mesh& m, unsigned a, unsigned b, V3& left, V3& right)
        {
            const Tri& ta = m.tris[a];
            for (int e = 0; e < 3; ++e)
            {
                unsigned n;
                if (!Neighbour(m, a, e, n) || n != b)
                    continue;
                const V3& p = m.verts[ta.v[e]];
                const V3& q = m.verts[ta.v[(e + 1) % 3]];
                const V3 ca = Centroid(m, a);
                // Left of the travel direction has positive cross (x right, y forward).
                if (Cross2(p.x - ca.x, p.y - ca.y, q.x - ca.x, q.y - ca.y) > 0)
                    left = q, right = p;
                else
                    left = p, right = q;
                return true;
            }
            return false;
        }

        // True if every sample along a->b lies on one of the corridor's triangles.
        bool SegmentInCorridor(const Mesh& m, const std::vector<unsigned>& corridor, const V3& a, const V3& b)
        {
            const float len = std::sqrt((b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y));
            const int steps = (std::max)(1, static_cast<int>(len / 16.0f));
            size_t hint = 0;
            for (int k = 1; k < steps; ++k)
            {
                const float f = static_cast<float>(k) / steps;
                const float x = a.x + (b.x - a.x) * f, y = a.y + (b.y - a.y) * f;
                bool inside = false;
                // Samples move forward along the corridor: start looking near the last hit.
                for (size_t n = 0; n < corridor.size() && !inside; ++n)
                {
                    const size_t c = (hint + n) % corridor.size();
                    float z;
                    if (InTri(m, corridor[c], x, y, z))
                    {
                        inside = true;
                        hint = c;
                    }
                }
                if (!inside)
                    return false;
            }
            return true;
        }

        // Corridor -> waypoints: portal midpoints, then drop every point the walk can
        // skip in a straight line without leaving the corridor (greedy string pull).
        void Smooth(const Mesh& m, const std::vector<unsigned>& corridor, const std::vector<V3>& pts, std::vector<Point>& out)
        {
            size_t anchor = 0;
            while (anchor + 1 < pts.size())
            {
                size_t next = anchor + 1;
                for (size_t j = pts.size() - 1; j > anchor + 1; --j)
                    if (SegmentInCorridor(m, corridor, pts[anchor], pts[j]))
                    {
                        next = j;
                        break;
                    }
                out.push_back({ pts[next].x, pts[next].y, pts[next].z });
                anchor = next;
            }
        }
    }

    namespace
    {
        // SEH wrappers: no objects with destructors may live in a function using __try.
        // snapped: bit 0 = start snapped, bit 1 = goal snapped (goal moves to that centroid).
        bool SafeFindTris(const Mesh& m, const float* start, float* goal, int& s, int& g, int& snapped, bool snapStart)
        {
            __try
            {
                float d;
                snapped = 0;
                s = FindTri(m, start);
                if (s < 0 && snapStart && (s = NearestTri(m, start, d)) >= 0)
                    snapped |= 1;
                if (s < 0)
                {
                    g = -1;
                    return true;   // not this mesh: the start decides which mesh we path on
                }
                g = FindTri(m, goal);
                if (g < 0 && (g = NearestTri(m, goal, d)) >= 0)
                {
                    snapped |= 2;
                    const V3 c = Centroid(m, static_cast<unsigned>(g));
                    goal[0] = c.x; goal[1] = c.y; goal[2] = c.z;
                }
                return true;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                return false;
            }
        }
        int SafeAStar(const Mesh& m, unsigned s, unsigned g, const V3& goalPt, std::vector<unsigned>& corridor)
        {
            __try
            {
                return AStar(m, s, g, goalPt, corridor) ? 1 : 0;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                return -1;
            }
        }
        bool SafeBuild(const Mesh& m, const std::vector<unsigned>& corridor, std::vector<V3>& pts, std::vector<Point>& out)
        {
            __try
            {
                for (size_t i = 0; i + 1 < corridor.size(); ++i)
                {
                    V3 l, r;
                    if (Portal(m, corridor[i], corridor[i + 1], l, r))
                        pts.insert(pts.end() - 1, V3{ (l.x + r.x) / 2, (l.y + r.y) / 2, (l.z + r.z) / 2 });
                }
                Smooth(m, corridor, pts, out);
                return true;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                return false;
            }
        }
    }

    bool FindPath(const float goal[3], std::vector<Point>& out)
    {
        out.clear();
        PlayerCharacter* player = *g_thePlayer;
        if (!player || !player->parentCell)
            return false;
        const DWORD t0 = GetTickCount();
        std::vector<Mesh> meshes;
        if (!LoadMeshes(player->parentCell, meshes))
        {
            _MESSAGE("Path: no navmesh in the player's cell");
            return false;
        }
        const float start[3] = { player->posX, player->posY, player->posZ };
        // Pass 0: only a mesh the player stands on; pass 1: allow snapping the start.
        for (size_t it = 0; it < meshes.size() * 2; ++it)
        {
            const size_t mi = it % meshes.size();
            const bool snapStart = it >= meshes.size();
            const Mesh& m = meshes[mi];
            int s = -1, g = -1, snapped = 0;
            float goalOnMesh[3] = { goal[0], goal[1], goal[2] };
            if (!SafeFindTris(m, start, goalOnMesh, s, g, snapped, snapStart))
            {
                _MESSAGE("Path: fault reading navmesh %u", static_cast<unsigned>(mi));
                continue;
            }
            if (s < 0 || g < 0)
            {
                _MESSAGE("Path: mesh %u (%u tris): start tri %d, goal tri %d", static_cast<unsigned>(mi), m.nTris, s, g);
                continue;
            }
            if (snapped)
                _MESSAGE("Path: snapped %s%s to the navmesh", snapped & 1 ? "start " : "", snapped & 2 ? "goal" : "");
            std::vector<unsigned> corridor;
            const V3 goalPt = { goalOnMesh[0], goalOnMesh[1], goalOnMesh[2] };
            const int found = SafeAStar(m, static_cast<unsigned>(s), static_cast<unsigned>(g), goalPt, corridor);
            if (found != 1)
            {
                _MESSAGE("Path: no route on navmesh %u (%u tris) from tri %d to %d", static_cast<unsigned>(mi),
                         m.nTris, s, g);
                return false;
            }
            std::vector<V3> pts;
            pts.push_back({ start[0], start[1], start[2] });
            pts.push_back(goalPt);
            if (!SafeBuild(m, corridor, pts, out))
            {
                out.clear();
                _MESSAGE("Path: fault building waypoints");
                return false;
            }
            _MESSAGE("Path: %u triangles, %u waypoints, %lu ms (mesh %u of %u, %u tris)",
                     static_cast<unsigned>(corridor.size()), static_cast<unsigned>(out.size()),
                     GetTickCount() - t0, static_cast<unsigned>(mi), static_cast<unsigned>(meshes.size()), m.nTris);
            return true;
        }
        _MESSAGE("Path: start or goal not on this cell's navmesh (%u meshes)", static_cast<unsigned>(meshes.size()));
        return false;
    }
}
