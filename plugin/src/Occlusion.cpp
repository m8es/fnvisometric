#include "Occlusion.h"

#include <Windows.h>
#include <cmath>
#include <cstdint>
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
        // NiAVObject layout (retail): +0x04 refcount, +0x20 world bound centre xyz,
        // +0x2C bound radius, +0x30 flags (bit 0 app culled).
        // NiNode: children NiTArray at +0x9C (data +0xA0, firstFree u16 +0xA6).
        constexpr std::size_t kRefCount = 0x04, kBound = 0x20, kRadius = 0x2C, kFlags = 0x30;
        constexpr std::size_t kChildData = 0xA0, kChildFirstFree = 0xA6;
        constexpr std::uint32_t kAppCulled = 1;
        constexpr DWORD kUpdateMs = 100;
        constexpr DWORD kOccluderHoldMs = 400;   // keep an occluder hidden a bit after it clears
        constexpr int kMaxDepth = 24;

        enum class Why : std::uint8_t { Roof, Occluder };
        struct Entry { Why why; DWORD lastWanted; };

        std::unordered_map<std::uint8_t*, Entry> g_hidden;
        DWORD g_lastUpdate = 0;
        TESObjectCELL* g_lastCell = nullptr;

        using AsNodeFn = void*(__thiscall*)(void*);
        using DeleteFn = void(__thiscall*)(void*, bool);

        std::uint32_t& Flags(std::uint8_t* o) { return *reinterpret_cast<std::uint32_t*>(o + kFlags); }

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

        // Interior roof cut: walk the loaded scene and hide leaves wholly above the head.
        void CollectRoofs(std::uint8_t* node, int depth, const float player[3], float cutZ, float radius2,
                          DWORD now, int& added)
        {
            if (!node || depth > kMaxDepth)
                return;
            const float* c = reinterpret_cast<const float*>(node + kBound);
            const float r = *reinterpret_cast<const float*>(node + kRadius);
            const float dx = c[0] - player[0], dy = c[1] - player[1];
            // Prune whole subtrees that are far away horizontally.
            const float reach = std::sqrt(radius2) + r;
            if (dx * dx + dy * dy > reach * reach)
                return;
            if (!AsNode(node))
            {
                // Leaf geometry: hide if its whole bound is above the cut height.
                if (c[2] - r > cutZ && dx * dx + dy * dy < radius2)
                    added += Hide(node, Why::Roof, now) ? 1 : 0;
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
                CollectRoofs(kids[i], depth + 1, player, cutZ, radius2, now, added);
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
        }
        const float pos[3] = { player->posX, player->posY, player->posZ };
        int added = 0;

        // Roofs: interiors only (exterior buildings are their own interior cells).
        if (cfg.cutRoofs && player->parentCell->IsInterior())
        {
            auto* tes = *reinterpret_cast<std::uint8_t**>(addr::g_TES);
            auto* root = tes ? *reinterpret_cast<std::uint8_t**>(tes + 0xC) : nullptr;
            CollectRoofs(root, 0, pos, pos[2] + cfg.roofCutHeight, cfg.roofCutRadius * cfg.roofCutRadius, now,
                         added);
        }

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
                for (const auto& h : hits)
                {
                    if (h.ref == reinterpret_cast<TESObjectREFR*>(player))
                        continue;
                    // Actors never get hidden; only world geometry.
                    if (h.ref && h.ref->baseForm &&
                        (h.ref->baseForm->typeID == kFormType_TESNPC || h.ref->baseForm->typeID == kFormType_TESCreature))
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
