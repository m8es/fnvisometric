#include "Occlusion.h"

#include <Windows.h>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <vector>

#include "common/IDebugLog.h"
#include "nvse/GameObjects.h"
#include "nvse/GameForms.h"

#include "Addresses.h"
#include "Config.h"
#include "IsoCamera.h"
#include "Picking.h"

namespace fnviso::occlusion
{
    namespace
    {
        // NiAVObject layout (retail, 0x9C): +0x04 refcount, +0x20 NiSphere* world bound
        // (centre xyz, radius), +0x24 property list, +0x30 flags (bit 0 app culled),
        // +0x8C world translate. Up to 0.19.15 the bound was read inline at +0x20/+0x2C,
        // which is the pointer's bits and the property count: every bound test was garbage.
        // NiNode: children NiTArray at +0x9C (data +0xA0, firstFree u16 +0xA6).
        constexpr std::size_t kRefCount = 0x04, kBound = 0x20, kFlags = 0x30;
        constexpr std::size_t kChildData = 0xA0, kChildFirstFree = 0xA6;
        constexpr std::uint32_t kAppCulled = 1;
        constexpr DWORD kUpdateMs = 100;
        constexpr DWORD kOccluderHoldMs = 400;   // keep an occluder hidden a bit after it clears
        constexpr int kMaxDepth = 24;

        enum class Why : std::uint8_t { Roof, Occluder, Effect };
        struct Entry { Why why; DWORD lastWanted; };

        std::unordered_map<std::uint8_t*, Entry> g_hidden;
        DWORD g_lastUpdate = 0;
        TESObjectCELL* g_lastCell = nullptr;

        using AsNodeFn = void*(__thiscall*)(void*);
        using DeleteFn = void(__thiscall*)(void*, bool);

        std::uint32_t& Flags(std::uint8_t* o) { return *reinterpret_cast<std::uint32_t*>(o + kFlags); }

        // World bound sphere: centre xyz and radius, or null.
        const float* BoundOf(std::uint8_t* o) { return *reinterpret_cast<const float* const*>(o + kBound); }

        void AddRef(std::uint8_t* o) { InterlockedIncrement(reinterpret_cast<volatile LONG*>(o + kRefCount)); }
        void Release(std::uint8_t* o)
        {
            if (InterlockedDecrement(reinterpret_cast<volatile LONG*>(o + kRefCount)) == 0)
                reinterpret_cast<DeleteFn>((*reinterpret_cast<void***>(o))[0])(o, true);
        }

        void* AsNode(std::uint8_t* o) { return reinterpret_cast<AsNodeFn>((*reinterpret_cast<void***>(o))[3])(o); }

        bool Hide(std::uint8_t* o, Why why, DWORD now)
        {
            auto it = g_hidden.find(o);
            if (it != g_hidden.end())
            {
                it->second.lastWanted = now;
                return false;
            }
            if (Flags(o) & kAppCulled)
                return false; // hidden by the game already: not ours to touch
            AddRef(o);
            Flags(o) |= kAppCulled;
            g_hidden.emplace(o, Entry{ why, now });
            return true;
        }

        void Unhide(std::uint8_t* o)
        {
            Flags(o) &= ~kAppCulled;
            Release(o);
        }

        // Interior light-ray effects (Effects\Ambient\...\*LightRays*.nif): glowing dusty sunbeam
        // planes that read fine at eye level, but from the iso camera's height and distance the
        // camera looks through all of them at once and the whole room drowns in yellow
        // (Doc Mitchell's house). Found by model path when the player enters an interior.
        std::vector<TESObjectREFR*> g_rays;

        bool ModelPathHas(TESForm* base, const char* needle)
        {
            // TESObjectSTAT: TESBoundObject (0x30) then TESModel; TESModel+4 = path (char*, u16 len).
            if (!base || base->typeID != kFormType_TESObjectSTAT)
                return false;
            const char* path = nullptr;
            char buf[160] = {};
            __try
            {
                path = *reinterpret_cast<const char**>(reinterpret_cast<std::uint8_t*>(base) + 0x34);
                if (!path)
                    return false;
                for (int i = 0; i < 159 && path[i]; ++i)
                    buf[i] = static_cast<char>(path[i] >= 'A' && path[i] <= 'Z' ? path[i] + 32 : path[i]);
            }
            __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
            return std::strstr(buf, needle) != nullptr;
        }

        // Lamps and chandeliers stay whole: the roof cut took a chandelier's lit globes (high
        // bound centres) and left its dark frame hanging (doc35). Matched by base type LIGH or
        // model name; ceiling lights and fans whose model names don't match are still cut by
        // the roof cut, but whole (doc36), which reads fine.
        using FindRefFn = TESObjectREFR*(__cdecl*)(void*);
        bool IsLightFixture(TESObjectREFR* r)
        {
            if (!r || !r->baseForm)
                return false;
            if (r->baseForm->typeID == kFormType_TESObjectLIGH)
                return true;
            return ModelPathHas(r->baseForm, "lamp") || ModelPathHas(r->baseForm, "chandelier") ||
                   ModelPathHas(r->baseForm, "lantern") || ModelPathHas(r->baseForm, "lightbulb");
        }
        bool LeafIsLight(std::uint8_t* leaf)
        {
            return IsLightFixture(reinterpret_cast<FindRefFn>(addr::TESObjectREFR_FindReferenceFor3D)(leaf));
        }

        void FindRays(TESObjectCELL* cell)
        {
            g_rays.clear();
            if (!cell || !cell->IsInterior() || !GetConfig().hideLightRays)
                return;
            for (auto* node = cell->objectList.Head(); node; node = node->next)
            {
                TESObjectREFR* r = node->data;
                if (r && ModelPathHas(r->baseForm, "lightray"))
                    g_rays.push_back(r);
            }
            if (!g_rays.empty())
                _MESSAGE("Occlusion: %u light-ray effects in this room will be hidden from the iso camera",
                         static_cast<unsigned>(g_rays.size()));
        }

        // Interior roof cut: walk the loaded scene and hide leaves wholly above the head.
        void CollectRoofs(std::uint8_t* node, int depth, const float player[3], float cutZ, float centreZ,
                          float radius2, DWORD now, int& added)
        {
            if (!node || depth > kMaxDepth)
                return;
            const float* c = BoundOf(node);
            if (!c)
                return;
            const float r = c[3];
            const float dx = c[0] - player[0], dy = c[1] - player[1];
            // Prune whole subtrees that are far away horizontally.
            const float reach = std::sqrt(radius2) + r;
            if (dx * dx + dy * dy > reach * reach)
                return;
            if (!AsNode(node))
            {
                // Leaf geometry: hide if its whole bound is above the cut height, or if it sits high
                // even though its bound reaches lower: hanging lamps, upper wall sections and beams
                // have wide bounding spheres and used to stay up there, floating over the player.
                if ((c[2] - r > cutZ || c[2] > centreZ) && dx * dx + dy * dy < radius2 && !LeafIsLight(node) &&
                    Hide(node, Why::Roof, now))
                {
                    ++added;
                    static int s_logged = 0;
                    if (s_logged < 60)
                    {
                        ++s_logged;
                        TESObjectREFR* ref = reinterpret_cast<FindRefFn>(addr::TESObjectREFR_FindReferenceFor3D)(node);
                        _MESSAGE("Occlusion:   roof cut %08X (type %u) centre z %+.0f r %.0f",
                                 ref ? ref->refID : 0, ref && ref->baseForm ? ref->baseForm->typeID : 0,
                                 c[2] - player[2], r);
                    }
                }
                return;
            }
            if (Flags(node) & kAppCulled)
            {
                // A node we hid (or the game hid): its children are hidden with it.
                return;
            }
            auto** kids = *reinterpret_cast<std::uint8_t***>(node + kChildData);
            const std::uint16_t n = *reinterpret_cast<const std::uint16_t*>(node + kChildFirstFree);
            if (!kids)
                return;
            for (std::uint16_t i = 0; i < n; ++i)
                CollectRoofs(kids[i], depth + 1, player, cutZ, centreZ, radius2, now, added);
        }

        // Exterior corridor: the pick ray missed the walls of Doc Mitchell's house when the player
        // stood right behind them (doc30: no hit, the player hidden). Walk the loaded scene instead
        // and hide every world leaf whose bound lies on the camera-to-player segment, above the
        // feet. Subtrees whose bound misses the segment are skipped, so this stays cheap.
        float SegDist(const float c[3], const float cam[3], const float d[3], float segLen, float& along)
        {
            const float v[3] = { c[0] - cam[0], c[1] - cam[1], c[2] - cam[2] };
            along = v[0] * d[0] + v[1] * d[1] + v[2] * d[2];
            const float t = along < 0.0f ? 0.0f : (along > segLen ? segLen : along);
            const float px = v[0] - d[0] * t, py = v[1] - d[1] * t, pz = v[2] - d[2] * t;
            return std::sqrt(px * px + py * py + pz * pz);
        }
        void CollectCorridor(std::uint8_t* node, int depth, const float cam[3], const float d[3], float segLen,
                             const float* feet, TESObjectREFR* player, DWORD now, int& added)
        {
            if (!node || depth > kMaxDepth || (Flags(node) & kAppCulled))
                return;
            const float* c = BoundOf(node);
            if (!c)
                return;
            const float r = c[3];
            float along = 0.0f;
            const float off = SegDist(c, cam, d, segLen, along);
            if (r <= 0.0f || off > r)
                return;
            if (AsNode(node))
            {
                auto** kids = *reinterpret_cast<std::uint8_t***>(node + kChildData);
                const std::uint16_t n = *reinterpret_cast<const std::uint16_t*>(node + kChildFirstFree);
                if (kids)
                    for (std::uint16_t i = 0; i < n; ++i)
                        CollectCorridor(kids[i], depth + 1, cam, d, segLen, feet, player, now, added);
                return;
            }
            // A wall shell's bound centre can sit a little past the player (the house's middle) while
            // its near side is in front: allow a third of the radius beyond.
            const float feetZ = feet[2];
            if (r > 1200.0f || c[2] < feetZ + 40.0f || along < 0.0f || along > segLen + r * 0.3f)
                return;   // ground pieces, huge shells and things past the player stay
            if (off > r * 0.6f + 24.0f || r < 40.0f)
                return;
            // Standing on it or inside its bound (a porch, a rock): never hide what is under the player.
            {
                // Near the middle of its footprint and the bound reaches below the feet. A house the
                // player stands behind also holds them in its sphere, but off to the side.
                const float fx = c[0] - feet[0], fy = c[1] - feet[1];
                if (fx * fx + fy * fy < 0.25f * r * r && c[2] - r < feetZ + 10.0f)
                    return;
            }
            TESObjectREFR* ref = reinterpret_cast<FindRefFn>(addr::TESObjectREFR_FindReferenceFor3D)(node);
            if (!ref || ref == player || !ref->baseForm)
                return;   // terrain, water, sky
            const UInt8 t = ref->baseForm->typeID;
            if (t == kFormType_TESNPC || t == kFormType_TESCreature || IsLightFixture(ref))
                return;
            added += Hide(node, Why::Occluder, now) ? 1 : 0;
        }
        void RoofsSafe(std::uint8_t* root, const float pos[3], float cutZ, float centreZ, float radius2,
                       DWORD now, int& added)
        {
            __try { CollectRoofs(root, 0, pos, cutZ, centreZ, radius2, now, added); }
            __except (EXCEPTION_EXECUTE_HANDLER) {}
        }
        void CorridorSafe(std::uint8_t* root, const float cam[3], const float d[3], float segLen, const float* feet,
                          TESObjectREFR* player, DWORD now, int& added)
        {
            __try { CollectCorridor(root, 0, cam, d, segLen, feet, player, now, added); }
            __except (EXCEPTION_EXECUTE_HANDLER) {}
        }
    }

    void RestoreAll()
    {
        for (auto& kv : g_hidden)
            Unhide(kv.first);
        if (!g_hidden.empty())
            _MESSAGE("Occlusion: restored %u hidden pieces", static_cast<unsigned>(g_hidden.size()));
        g_hidden.clear();
        g_lastCell = nullptr;
    }

    namespace { bool g_suspended = false; }

    void SetSuspended(bool suspended)
    {
        g_suspended = suspended;
        if (suspended)
            RestoreAll();
    }

    void Update()
    {
        const Config& cfg = GetConfig();
        if (g_suspended || (!cfg.cutRoofs && !cfg.cutOccluders))
            return;
        const DWORD now = GetTickCount();
        if (now - g_lastUpdate < kUpdateMs)
            return;
        g_lastUpdate = now;

        PlayerCharacter* player = *g_thePlayer;
        if (!player || !player->parentCell)
            return;
        if (player->parentCell != g_lastCell)
        {
            RestoreAll();
            g_lastCell = player->parentCell;
            FindRays(player->parentCell);
        }
        const float pos[3] = { player->posX, player->posY, player->posZ };
        int added = 0;

        // Roofs: interiors only (exterior buildings are their own interior cells).
        if (cfg.cutRoofs && player->parentCell->IsInterior())
        {
            auto* tes = *reinterpret_cast<std::uint8_t**>(addr::g_TES);
            auto* root = tes ? *reinterpret_cast<std::uint8_t**>(tes + 0xC) : nullptr;
            RoofsSafe(root, pos, pos[2] + cfg.roofCutHeight, pos[2] + cfg.roofCutCentre,
                      cfg.roofCutRadius * cfg.roofCutRadius, now, added);
        }

        for (TESObjectREFR* r : g_rays)
            if (auto* n = r->GetNiNode())
                added += Hide(reinterpret_cast<std::uint8_t*>(n), Why::Effect, now) ? 1 : 0;

        // Occluders: pieces between the camera and the player's chest.
        float cam[3];
        if (cfg.cutOccluders && camera::RigPosition(cam))
        {
            const float target[3] = { pos[0], pos[1], pos[2] + 70.0f };
            float d[3] = { target[0] - cam[0], target[1] - cam[1], target[2] - cam[2] };
            const float len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            if (len > 1.0f)
            {
                for (float& v : d) v /= len;
                static std::vector<picking::RayHit> hits;
                picking::RayHits(cam, d, len - 60.0f, hits);
                // Corridor: every static piece of the room whose bound reaches the camera-to-player
                // line (not just the ones the ray hits). The ray left wall ends, corner posts and
                // second wall layers standing, drawn as black stubs in front of the player.
                if (!player->parentCell->IsInterior())
                {
                    auto* tes = *reinterpret_cast<std::uint8_t**>(addr::g_TES);
                    auto* root = tes ? *reinterpret_cast<std::uint8_t**>(tes + 0xC) : nullptr;
                    CorridorSafe(root, cam, d, len - 30.0f, pos,
                                 reinterpret_cast<TESObjectREFR*>(player), now, added);
                }
                if (player->parentCell->IsInterior())
                {
                    const float segLen = len - 60.0f;
                    for (auto* node = player->parentCell->objectList.Head(); node; node = node->next)
                    {
                        TESObjectREFR* r = node->data;
                        if (!r || !r->baseForm || r == reinterpret_cast<TESObjectREFR*>(player))
                            continue;
                        const UInt8 t = r->baseForm->typeID;
                        if (t == kFormType_TESNPC || t == kFormType_TESCreature || t == kFormType_TESObjectDOOR ||
                            IsLightFixture(r))
                            continue;
                        auto* n = reinterpret_cast<std::uint8_t*>(r->GetNiNode());
                        if (!n)
                            continue;
                        const float* c = BoundOf(n);
                        if (!c)
                            continue;
                        const float rad = c[3];
                        // Floors, ceilings-as-one-piece and small bits stay. A piece whose bound reaches
                        // down to the floor may be (or include) floor: leave those to the pick ray, which
                        // only takes what really blocks the view (0.19.16 cut floor patches and lamps).
                        if (rad < 40.0f || rad > 600.0f || c[2] < pos[2] + 40.0f || c[2] - rad < pos[2] + 10.0f)
                            continue;
                        const float v[3] = { c[0] - cam[0], c[1] - cam[1], c[2] - cam[2] };
                        const float along = v[0] * d[0] + v[1] * d[1] + v[2] * d[2];
                        if (along < 0.0f || along > segLen)
                            continue;   // behind the camera or beyond the player
                        const float px = v[0] - d[0] * along, py = v[1] - d[1] * along, pz = v[2] - d[2] * along;
                        const float off = std::sqrt(px * px + py * py + pz * pz);
                        if (off < rad * 0.5f + 32.0f)
                            added += Hide(n, Why::Occluder, now) ? 1 : 0;
                    }
                }
                // Second ray, to the head, ending just short of it: the chest ray stops 60 units early
                // (so it never catches the floor), which missed a wall the player stood right behind
                // (outside Doc Mitchell's house: the wall came back and hid the player).
                static std::vector<picking::RayHit> headHits;
                {
                    const float head[3] = { pos[0], pos[1], pos[2] + 115.0f };
                    float hd[3] = { head[0] - cam[0], head[1] - cam[1], head[2] - cam[2] };
                    const float hlen = std::sqrt(hd[0] * hd[0] + hd[1] * hd[1] + hd[2] * hd[2]);
                    headHits.clear();
                    if (hlen > 30.0f)
                    {
                        for (float& v : hd) v /= hlen;
                        picking::RayHits(cam, hd, hlen - 20.0f, headHits);
                    }
                }
                hits.insert(hits.end(), headHits.begin(), headHits.end());
                for (const auto& h : hits)
                {
                    if (h.ref == reinterpret_cast<TESObjectREFR*>(player))
                        continue;
                    // Actors never get hidden; only world geometry.
                    if (h.ref && h.ref->baseForm &&
                        (h.ref->baseForm->typeID == kFormType_TESNPC || h.ref->baseForm->typeID == kFormType_TESCreature))
                        continue;
                    if (IsLightFixture(h.ref))
                        continue;
                    added += Hide(static_cast<std::uint8_t*>(h.object), Why::Occluder, now) ? 1 : 0;
                }
            }
        }

        // Bring back what is no longer wanted.
        int restored = 0;
        for (auto it = g_hidden.begin(); it != g_hidden.end();)
        {
            const DWORD hold = it->second.why == Why::Occluder ? kOccluderHoldMs : 0;
            if (now - it->second.lastWanted > hold + kUpdateMs)
            {
                Unhide(it->first);
                it = g_hidden.erase(it);
                ++restored;
            }
            else
                ++it;
        }
        if (added || restored)
            _MESSAGE("Occlusion: +%d -%d, %u hidden", added, restored, static_cast<unsigned>(g_hidden.size()));
    }
}
