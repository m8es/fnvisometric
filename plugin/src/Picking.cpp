#include "Picking.h"

#include <cstdio>
#include <cstdint>

#include "nvse/GameForms.h"
#include "nvse/GameObjects.h"
#include "nvse/GameUI.h"

#include "Addresses.h"
#include "IsoCamera.h"

namespace fnviso::picking
{
    namespace
    {
        struct NiPoint3Raw { float x, y, z; };
        using FindActivateREFRFn = TESObjectREFR*(__thiscall*)(void* viewCaster, const NiPoint3Raw* origin,
                                                              const NiPoint3Raw* dir, float distance,
                                                              float* outDistance, bool* outFuzzy);
        // InterfaceManager::pViewCaster (decomp: UpdateActivatePick reads it at +0x13C).
        constexpr std::size_t kViewCasterOffset = 0x13C;
    }

    bool PickAt(float sx, float sy, Hit& out, float maxDistance)
    {
        out = Hit{};
        float o[3], d[3];
        if (!camera::ScreenRay(sx, sy, o, d))
            return false;
        auto* im = reinterpret_cast<std::uint8_t*>(InterfaceManager::GetSingleton());
        if (!im)
            return false;
        void* caster = *reinterpret_cast<void**>(im + kViewCasterOffset);
        if (!caster)
            return false;

        const NiPoint3Raw origin{ o[0], o[1], o[2] };
        const NiPoint3Raw dir{ d[0], d[1], d[2] };
        float dist = 0.0f;
        bool fuzzy = false;
        TESObjectREFR* ref = reinterpret_cast<FindActivateREFRFn>(addr::ViewCaster_FindActivateREFR)(
            caster, &origin, &dir, maxDistance, &dist, &fuzzy);
        out.ref = ref;
        out.distance = ref ? dist : 0.0f;
        for (int i = 0; i < 3; ++i)
            out.point[i] = o[i] + d[i] * out.distance;
        return ref != nullptr;
    }

    void Describe(const Hit& hit, char* buf, unsigned size)
    {
        if (!hit.ref)
        {
            std::snprintf(buf, size, "nothing");
            return;
        }
        TESForm* base = hit.ref->baseForm;
        const char* name = base ? base->GetTheName() : "";
        std::snprintf(buf, size, "%08X \"%s\" (base type %u) at %.0f units",
                      hit.ref->refID, name && *name ? name : "<unnamed>",
                      base ? static_cast<unsigned>(base->typeID) : 0u, hit.distance);
    }
}
