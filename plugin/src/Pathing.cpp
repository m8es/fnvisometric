#include "Pathing.h"

#include <Windows.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <queue>
#include <unordered_map>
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
        //   NavMesh+0x4C/+0x50  EdgeExtraInfo buffer/size (12 bytes: int type, portal[8]); type 1 = not walkable
        constexpr std::size_t kExtraBuf = 0x4C, kExtraSize = 0x50;
        // NavMesh::GetMatchingEdge (thiscall): the triangle across a flagged (cross-mesh) edge,
        // in whichever navmesh owns it (another mesh of this cell or a neighbouring cell).
        constexpr std::uintptr_t kMatchNavMesh = 0x0068F670;
        struct EdgeRef { void* mesh; std::uint16_t tri; std::uint16_t pad; int edge; };
        constexpr unsigned kMaxMeshes = 24;
        constexpr int kMaxExpanded = 60000;
        constexpr std::uint16_t kNoLink = 0xFFFF;
        constexpr unsigned kMaxTris = 60000;
        constexpr float kZTolerance = 160.0f;

        struct Tri { std::uint16_t v[3]; std::uint16_t link[3]; std::uint32_t flags; };
        struct V3 { float x, y, z; };

        struct Mesh
        {
            void* nm = nullptr;             // the game's NavMesh
            const std::uint8_t* extra = nullptr;   // EdgeExtraInfo buffer (12 bytes each)
            unsigned nExtra = 0;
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

        bool LoadMesh(void* nm, Mesh& m)
        {
            m.nm = nm;
            if (!Read(nm, kVertBuf, m.verts) || !Read(nm, kVertSize, m.nVerts) || !Read(nm, kTriBuf, m.tris) ||
                !Read(nm, kTriSize, m.nTris))
                return false;
            if (!Read(nm, kExtraBuf, m.extra) || !Read(nm, kExtraSize, m.nExtra) || !m.extra || m.nExtra > 65535)
            {
                m.extra = nullptr;
                m.nExtra = 0;
            }
            return m.verts && m.tris && m.nVerts && m.nTris && m.nTris <= kMaxTris && m.nVerts <= kMaxTris * 3;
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
                if (LoadMesh(nm, m))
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

        // Off the mesh (inside furniture, a wall, a click on a table): the triangle whose
        // centroid is nearest in XY within kSnapDist and kZTolerance.
        constexpr float kSnapDist = 400.0f;
        int NearestTri(const Mesh& m, const float p[3], float& dist)
        {
            int best = -1;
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

        // ---- The search graph: nodes are (mesh index, triangle), keyed (mi << 16) | tri.
        // Meshes reached through cross-mesh edges are added on the fly.
        using Key = std::uint32_t;
        Key MakeKey(unsigned mi, unsigned t) { return (static_cast<Key>(mi) << 16) | t; }
        unsigned KMesh(Key k) { return k >> 16; }
        unsigned KTri(Key k) { return k & 0xFFFF; }

        struct Graph
        {
            std::vector<Mesh> meshes;
            int crossLinks = 0;   // cross-mesh edges followed (for the log)

            const Mesh& M(Key k) const { return meshes[KMesh(k)]; }
            V3 C(Key k) const { return Centroid(M(k), KTri(k)); }

            int IndexOf(void* nm)
            {
                for (size_t i = 0; i < meshes.size(); ++i)
                    if (meshes[i].nm == nm)
                        return static_cast<int>(i);
                if (meshes.size() >= kMaxMeshes)
                    return -1;
                Mesh m;
                if (!LoadMesh(nm, m))
                    return -1;
                meshes.push_back(m);
                return static_cast<int>(meshes.size() - 1);
            }

            bool Cross(const Mesh& m, unsigned t, int e, Key& out)
            {
                const Tri& tr = m.tris[t];
                const std::uint16_t xi = tr.link[e];
                if (m.extra && xi < m.nExtra)
                {
                    int type = 0;
                    if (Read(m.extra, xi * 12u, type) && type == 1)
                        return false;
                }
                EdgeRef in{ m.nm, static_cast<std::uint16_t>(t), 0, e }, res{ nullptr, 0, 0, 0 };
                using Fn = bool(__thiscall*)(void*, const EdgeRef*, EdgeRef*);
                if (!reinterpret_cast<Fn>(kMatchNavMesh)(m.nm, &in, &res) || !res.mesh)
                    return false;
                const int mi = IndexOf(res.mesh);
                if (mi < 0 || res.tri >= meshes[mi].nTris)
                    return false;
                out = MakeKey(static_cast<unsigned>(mi), res.tri);
                ++crossLinks;
                return true;
            }

            // Neighbour across edge e (same mesh or, for a flagged edge, another mesh).
            bool Neighbour(Key k, int e, Key& n)
            {
                const Mesh& m = M(k);
                const unsigned t = KTri(k);
                const Tri& tr = m.tris[t];
                if (tr.flags & (1u << e))
                    return Cross(m, t, e, n);
                const std::uint16_t l = tr.link[e];
                if (l == kNoLink || l >= m.nTris)
                    return false;
                n = MakeKey(KMesh(k), l);
                return true;
            }
        };

        bool InNode(const Graph& gr, Key k, float x, float y, float& z)
        {
            return InTri(gr.M(k), KTri(k), x, y, z);
        }

        // A* from start to the triangle containing goalPt (or, when goal is known, that
        // node). If the goal triangle is never found, the nearest node reached within
        // kSnapDist of the goal ends the path there.
        struct NodeRec { float g; Key parent; bool closed; };
        bool AStar(Graph& gr, Key start, Key goal, bool goalKnown, V3& goalPt, std::vector<Key>& corridor)
        {
            std::unordered_map<Key, NodeRec> rec;
            using Item = std::pair<float, Key>;
            std::priority_queue<Item, std::vector<Item>, std::greater<Item>> open;
            rec[start] = { 0.0f, start, false };
            open.push({ Dist(gr.C(start), goalPt), start });
            int expanded = 0;
            Key found = start, nearest = start;
            bool reached = goalKnown ? start == goal : false;
            float nearestD = 1e30f;
            if (!goalKnown)
            {
                float z;
                if (InNode(gr, start, goalPt.x, goalPt.y, z) && std::fabs(z - goalPt.z) < kZTolerance)
                    reached = true;
            }
            while (!open.empty() && !reached)
            {
                const Key k = open.top().second;
                open.pop();
                float gk;
                {
                    NodeRec& r = rec[k];   // no reference kept: inserts below may rehash
                    if (r.closed)
                        continue;
                    r.closed = true;
                    gk = r.g;
                }
                const V3 ck = gr.C(k);
                const float dGoal = std::sqrt((ck.x - goalPt.x) * (ck.x - goalPt.x) + (ck.y - goalPt.y) * (ck.y - goalPt.y));
                if (dGoal < nearestD && std::fabs(ck.z - goalPt.z) < kZTolerance)
                {
                    nearestD = dGoal;
                    nearest = k;
                }
                if (goalKnown ? k == goal : false)
                {
                    found = k;
                    reached = true;
                    break;
                }
                if (!goalKnown)
                {
                    float z;
                    if (InNode(gr, k, goalPt.x, goalPt.y, z) && std::fabs(z - goalPt.z) < kZTolerance)
                    {
                        found = k;
                        reached = true;
                        break;
                    }
                }
                if (++expanded > kMaxExpanded)
                    break;
                for (int e = 0; e < 3; ++e)
                {
                    Key n;
                    if (!gr.Neighbour(k, e, n))
                        continue;
                    const float ng = gk + Dist(ck, gr.C(n));
                    auto it = rec.find(n);
                    if (it == rec.end() || (!it->second.closed && ng < it->second.g))
                    {
                        rec[n] = { ng, k, false };
                        open.push({ ng + Dist(gr.C(n), goalPt), n });
                    }
                }
            }
            if (reached && goalKnown)
                found = goal;
            if (!reached)
            {
                if (nearestD > kSnapDist)
                    return false;
                found = nearest;          // goal off the reachable mesh: stop at the closest point
                goalPt = gr.C(nearest);
            }
            corridor.clear();
            for (Key k = found;; k = rec[k].parent)
            {
                corridor.push_back(k);
                if (k == start || corridor.size() > 100000)
                    break;
            }
            std::reverse(corridor.begin(), corridor.end());
            return corridor.front() == start;
        }

        // Shared edge of a and b as (left, right) seen walking from a into b.
        bool Portal(Graph& gr, Key a, Key b, V3& left, V3& right)
        {
            const Mesh& m = gr.M(a);
            const Tri& ta = m.tris[KTri(a)];
            for (int e = 0; e < 3; ++e)
            {
                Key n;
                if (!gr.Neighbour(a, e, n) || n != b)
                    continue;
                const V3& p = m.verts[ta.v[e]];
                const V3& q = m.verts[ta.v[(e + 1) % 3]];
                const V3 ca = Centroid(m, KTri(a));
                if (Cross2(p.x - ca.x, p.y - ca.y, q.x - ca.x, q.y - ca.y) > 0)
                    left = q, right = p;
                else
                    left = p, right = q;
                return true;
            }
            return false;
        }

        // True if every sample along a->b lies on one of the corridor's triangles.
        bool SegmentInCorridor(const Graph& gr, const std::vector<Key>& corridor, const V3& a, const V3& b)
        {
            const float len = std::sqrt((b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y));
            const int steps = (std::max)(1, static_cast<int>(len / 16.0f));
            size_t hint = 0;
            for (int k = 1; k < steps; ++k)
            {
                const float f = static_cast<float>(k) / steps;
                const float x = a.x + (b.x - a.x) * f, y = a.y + (b.y - a.y) * f;
                bool inside = false;
                for (size_t n = 0; n < corridor.size() && !inside; ++n)
                {
                    const size_t c = (hint + n) % corridor.size();
                    float z;
                    if (InNode(gr, corridor[c], x, y, z))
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
        void Smooth(const Graph& gr, const std::vector<Key>& corridor, const std::vector<V3>& pts, std::vector<Point>& out)
        {
            size_t anchor = 0;
            while (anchor + 1 < pts.size())
            {
                size_t next = anchor + 1;
                for (size_t j = pts.size() - 1; j > anchor + 1; --j)
                    if (SegmentInCorridor(gr, corridor, pts[anchor], pts[j]))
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
        // Start: the triangle under the player on any loaded mesh, else the nearest one.
        // Goal: the same on the player's cell's meshes; -1 = search for it while expanding.
        bool SafeFindEnds(const Graph& gr, const float* start, const float* goal, Key& s, Key& g, bool& goalKnown,
                          bool& startSnapped)
        {
            __try
            {
                int si = -1, smi = -1;
                for (size_t i = 0; i < gr.meshes.size() && si < 0; ++i)
                    if ((si = FindTri(gr.meshes[i], start)) >= 0)
                        smi = static_cast<int>(i);
                startSnapped = false;
                if (si < 0)
                {
                    float best = kSnapDist;
                    for (size_t i = 0; i < gr.meshes.size(); ++i)
                    {
                        float d = best;
                        const int t = NearestTri(gr.meshes[i], start, d);
                        if (t >= 0 && d < best)
                        {
                            best = d;
                            si = t;
                            smi = static_cast<int>(i);
                        }
                    }
                    startSnapped = si >= 0;
                }
                if (si < 0)
                    return false;
                s = MakeKey(static_cast<unsigned>(smi), static_cast<unsigned>(si));
                goalKnown = false;
                for (size_t i = 0; i < gr.meshes.size() && !goalKnown; ++i)
                {
                    const int t = FindTri(gr.meshes[i], goal);
                    if (t >= 0)
                    {
                        g = MakeKey(static_cast<unsigned>(i), static_cast<unsigned>(t));
                        goalKnown = true;
                    }
                }
                return true;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                return false;
            }
        }
        int SafeAStar(Graph& gr, Key s, Key g, bool goalKnown, V3& goalPt, std::vector<Key>& corridor)
        {
            __try
            {
                return AStar(gr, s, g, goalKnown, goalPt, corridor) ? 1 : 0;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                return -1;
            }
        }
        bool SafeBuild(Graph& gr, const std::vector<Key>& corridor, std::vector<V3>& pts, std::vector<Point>& out)
        {
            __try
            {
                for (size_t i = 0; i + 1 < corridor.size(); ++i)
                {
                    V3 l, r;
                    if (Portal(gr, corridor[i], corridor[i + 1], l, r))
                        pts.insert(pts.end() - 1, V3{ (l.x + r.x) / 2, (l.y + r.y) / 2, (l.z + r.z) / 2 });
                }
                Smooth(gr, corridor, pts, out);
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
        Graph gr;
        if (!LoadMeshes(player->parentCell, gr.meshes))
        {
            _MESSAGE("Path: no navmesh in the player's cell");
            return false;
        }
        const unsigned cellMeshes = static_cast<unsigned>(gr.meshes.size());
        const float start[3] = { player->posX, player->posY, player->posZ };
        Key s = 0, g = 0;
        bool goalKnown = false, startSnapped = false;
        if (!SafeFindEnds(gr, start, goal, s, g, goalKnown, startSnapped))
        {
            _MESSAGE("Path: player is not on this cell's navmesh (%u meshes)", cellMeshes);
            return false;
        }
        V3 goalPt = { goal[0], goal[1], goal[2] };
        std::vector<Key> corridor;
        const int found = SafeAStar(gr, s, g, goalKnown, goalPt, corridor);
        if (found != 1)
        {
            _MESSAGE("Path: no route (%s, %u meshes searched, %d cross-mesh links)%s",
                     goalKnown ? "goal on this cell's navmesh" : "goal off this cell's navmesh",
                     static_cast<unsigned>(gr.meshes.size()), gr.crossLinks, found < 0 ? " - FAULT" : "");
            return false;
        }
        std::vector<V3> pts;
        pts.push_back({ start[0], start[1], start[2] });
        pts.push_back(goalPt);
        if (!SafeBuild(gr, corridor, pts, out))
        {
            out.clear();
            _MESSAGE("Path: fault building waypoints");
            return false;
        }
        unsigned meshesOnPath = 0, prev = 0xFFFFFFFF;
        for (Key k : corridor)
            if (KMesh(k) != prev)
            {
                ++meshesOnPath;
                prev = KMesh(k);
            }
        _MESSAGE("Path: %u triangles, %u waypoints, %lu ms (%u mesh segments, %u meshes loaded, %u in cell, %d cross links%s%s)",
                 static_cast<unsigned>(corridor.size()), static_cast<unsigned>(out.size()), GetTickCount() - t0,
                 meshesOnPath, static_cast<unsigned>(gr.meshes.size()), cellMeshes, gr.crossLinks,
                 startSnapped ? ", start snapped" : "", goalKnown ? "" : ", goal found by search");
        return true;
    }
}
