#include "Picking.h"

#include <cstdio>
#include <cstring>
#include <cstdint>
#include <Windows.h>

#include "nvse/GameForms.h"
#include "nvse/GameObjects.h"
#include "nvse/GameUI.h"
#include "nvse/GameAPI.h"

#include "Addresses.h"
#include "IsoCamera.h"

namespace fnviso::picking
{
    namespace
    {
        struct NiPoint3Raw { float x, y, z; };

        // Layout of NiPick (0x34 bytes) per the decomp's include/NiPick.h.
        struct alignas(4) NiPickRaw
        {
            std::uint32_t pickType;      // 0x00 FIND_ALL = 0
            std::uint32_t sortType;      // 0x04 SORT = 0
            std::uint32_t intersectType; // 0x08 TRIANGLE = 1
            std::uint32_t coordType;     // 0x0C WORLD = 1
            std::uint8_t  frontOnly;     // 0x10
            std::uint8_t  observeAppCull;// 0x11
            std::uint8_t  pad12[2];
            void*         root;          // 0x14 NiPointer<NiAVObject>
            void*         resultsVtbl;   // 0x18
            std::uint8_t** records;      // 0x1C Record**
            std::uint16_t maxSize, size, esize, growBy; // 0x20..0x27
            std::uint32_t validCount;    // 0x28
            std::uint32_t lastAdded;     // 0x2C
            std::uint8_t  flags30[4];    // 0x30
        };
        static_assert(sizeof(NiPickRaw) == 0x34, "NiPick size");

        // Record: +0 NiAVObject*, +8 NiPoint3 intersect, +0x14 float distance.
        using CtorFn = void*(__thiscall*)(NiPickRaw*, unsigned, unsigned);
        using DtorFn = void(__thiscall*)(NiPickRaw*);
        using PickFn = bool(__thiscall*)(NiPickRaw*, const NiPoint3Raw*, const NiPoint3Raw*, bool);
        using FindRefFn = TESObjectREFR*(__cdecl*)(void*);
        using FindActivateREFRFn = TESObjectREFR*(__thiscall*)(void*, const NiPoint3Raw*, const NiPoint3Raw*,
                                                              float, float*, bool*);

        void* TesRoot(std::size_t offset)
        {
            auto* tes = *reinterpret_cast<std::uint8_t**>(addr::g_TES);
            return tes ? *reinterpret_cast<void**>(tes + offset) : nullptr;
        }

        // Casts against one root. Calls onRecord(obj, point, dist) for each hit
        // in near-to-far order until it returns true.
        template <class F>
        bool PickRoot(void* root, const NiPoint3Raw& o, const NiPoint3Raw& d, F&& onRecord)
        {
            if (!root)
                return false;
            NiPickRaw pick;
            reinterpret_cast<CtorFn>(addr::NiPick_Ctor)(&pick, 0, 8);
            pick.observeAppCull = 1;
            pick.sortType = 0;
            // NiPointer assignment: take a reference; ~NiPick releases it.
            InterlockedIncrement(reinterpret_cast<volatile LONG*>(static_cast<std::uint8_t*>(root) + 4));
            pick.root = root;
            bool found = false;
            if (reinterpret_cast<PickFn>(addr::NiPick_PickObjects)(&pick, &o, &d, false))
            {
                for (std::uint32_t i = 0; i < pick.validCount && i < pick.size && !found; ++i)
                {
                    std::uint8_t* rec = pick.records[i];
                    if (!rec)
                        continue;
                    void* obj = *reinterpret_cast<void**>(rec);
                    const float* pt = reinterpret_cast<const float*>(rec + 0x8);
                    const float dist = *reinterpret_cast<const float*>(rec + 0x14);
                    found = onRecord(obj, pt, dist);
                }
            }
            reinterpret_cast<DtorFn>(addr::NiPick_Dtor)(&pick);
            return found;
        }
    }

    bool PickAt(float sx, float sy, Hit& out)
    {
        out = Hit{};
        float o[3], d[3];
        if (!camera::ScreenRay(sx, sy, o, d))
            return false;
        const NiPoint3Raw origin{ o[0], o[1], o[2] };
        const NiPoint3Raw dir{ d[0], d[1], d[2] };
        auto* player = reinterpret_cast<TESObjectREFR*>(*g_thePlayer);
        auto findRef = reinterpret_cast<FindRefFn>(addr::TESObjectREFR_FindReferenceFor3D);

        // Objects (actors, statics, containers, doors...).
        PickRoot(TesRoot(0xC), origin, dir, [&](void* obj, const float* pt, float dist) {
            TESObjectREFR* ref = obj ? findRef(obj) : nullptr;
            if (!ref || ref == player)
                return false;
            out.ref = ref;
            out.distance = dist;
            for (int i = 0; i < 3; ++i) out.point[i] = pt[i];
            return true;
        });

        // Terrain: a closer ground hit wins the point (but keeps no ref).
        float gdist = 0.0f, gpt[3] = {};
        const bool ground = PickRoot(TesRoot(0x10), origin, dir, [&](void*, const float* pt, float dist) {
            gdist = dist;
            for (int i = 0; i < 3; ++i) gpt[i] = pt[i];
            return true;
        });
        out.groundDistance = ground ? gdist : -1.0f;
        if (ground && (!out.ref || gdist < out.distance))
        {
            out.ref = nullptr;
            out.ground = true;
            out.distance = gdist;
            for (int i = 0; i < 3; ++i) out.point[i] = gpt[i];
        }
        return out.ref || out.ground;
    }

    TESObjectREFR* PickActivateCaster(float sx, float sy, float maxDistance)
    {
        float o[3], d[3];
        if (!camera::ScreenRay(sx, sy, o, d))
            return nullptr;
        auto* im = reinterpret_cast<std::uint8_t*>(InterfaceManager::GetSingleton());
        void* caster = im ? *reinterpret_cast<void**>(im + 0x13C) : nullptr;
        if (!caster)
            return nullptr;
        const NiPoint3Raw origin{ o[0], o[1], o[2] };
        const NiPoint3Raw dir{ d[0], d[1], d[2] };
        float dist = 0.0f;
        bool fuzzy = false;
        return reinterpret_cast<FindActivateREFRFn>(addr::ViewCaster_FindActivateREFR)(
            caster, &origin, &dir, maxDistance, &dist, &fuzzy);
    }

    void Describe(const Hit& hit, char* buf, unsigned size)
    {
        if (!hit.ref)
        {
            if (hit.ground)
                std::snprintf(buf, size, "ground at (%.0f, %.0f, %.0f), %.0f units",
                              hit.point[0], hit.point[1], hit.point[2], hit.distance);
            else
                std::snprintf(buf, size, "nothing");
            return;
        }
        TESForm* base = hit.ref->baseForm;
        const char* name = base ? base->GetTheName() : "";
        std::snprintf(buf, size, "%08X \"%s\" (base type %u) at (%.0f, %.0f, %.0f), %.0f units",
                      hit.ref->refID, name && *name ? name : "<unnamed>",
                      base ? static_cast<unsigned>(base->typeID) : 0u,
                      hit.point[0], hit.point[1], hit.point[2], hit.distance);
        const std::size_t n = std::strlen(buf);
        if (n + 1 < size)
            std::snprintf(buf + n, size - n, "; terrain %.0f", hit.groundDistance);
    }
}
