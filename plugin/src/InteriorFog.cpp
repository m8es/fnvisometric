#include "InteriorFog.h"

#include <cmath>
#include <cstdint>

#include "common/IDebugLog.h"
#include "nvse/GameObjects.h"
#include "nvse/GameForms.h"

#include "Config.h"
#include "IsoCamera.h"

namespace fnviso::interiorfog
{
    namespace
    {
        // TESObjectCELL+0x48: interior lighting (exteriors keep their grid coordinates there).
        // LightingData: +0x0C fog near, +0x10 fog far, +0x20 fog clip distance.
        constexpr std::size_t kCellLighting = 0x48;
        constexpr std::size_t kFogNear = 0x0C, kFogFar = 0x10, kFogClip = 0x20;

        TESObjectCELL* g_cell = nullptr;
        std::uint8_t* g_light = nullptr;
        float g_near = 0, g_far = 0, g_clip = 0;
        float g_applied = -1.0f;

        float& F(std::size_t off) { return *reinterpret_cast<float*>(g_light + off); }

        void Write(float extra)
        {
            F(kFogNear) = g_near + extra;
            F(kFogFar) = g_far + extra;
            if (g_clip > 0.0f)
                F(kFogClip) = g_clip + extra;
            g_applied = extra;
        }

        void Restore()
        {
            if (g_light && g_applied > 0.0f)
                Write(0.0f);
            g_light = nullptr;
            g_applied = -1.0f;
        }

        bool Plausible(float v) { return std::isfinite(v) && v >= -100000.0f && v <= 1000000.0f; }
    }

    void Update()
    {
        if (!GetConfig().interiorFogFix)
            return;
        PlayerCharacter* p = *g_thePlayer;
        TESObjectCELL* cell = p ? p->parentCell : nullptr;
        if (cell != g_cell)
        {
            Restore();
            g_cell = cell;
            if (cell && cell->IsInterior())
            {
                auto* light = *reinterpret_cast<std::uint8_t**>(reinterpret_cast<std::uint8_t*>(cell) + kCellLighting);
                if (light)
                {
                    g_light = light;
                    g_near = F(kFogNear); g_far = F(kFogFar); g_clip = F(kFogClip);
                    const bool ok = Plausible(g_near) && Plausible(g_far) && Plausible(g_clip) && g_far > 0.0f;
                    _MESSAGE("InteriorFog: cell %08X fog near %.0f far %.0f clip %.0f%s", cell->refID,
                             g_near, g_far, g_clip, ok ? "" : " (unexpected, left alone)");
                    if (!ok)
                        g_light = nullptr;
                }
            }
        }
        if (!g_light)
            return;
        // Push the fog out by the camera's distance plus a margin, so the room around the
        // player reads as clearly as it does from the normal close camera.
        const float d = camera::RigDistance();
        const float extra = d > 0.0f ? d + 500.0f : 0.0f;
        if (std::fabs(extra - g_applied) > 1.0f)
        {
            Write(extra);
            _MESSAGE("InteriorFog: fog pushed out by %.0f (near %.0f far %.0f clip %.0f)", extra,
                     F(kFogNear), F(kFogFar), F(kFogClip));
        }
    }
}
