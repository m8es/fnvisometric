#include "InteriorFog.h"

#include <Windows.h>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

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
        std::vector<float*> g_live;      // live fog copies: near of each pair (far is the next float)
        void WriteLive(float extra);

        float& F(std::size_t off) { return *reinterpret_cast<float*>(g_light + off); }

        void Write(float extra)
        {
            F(kFogNear) = g_near + extra;
            F(kFogFar) = g_far + extra;
            if (g_clip > 0.0f)
                F(kFogClip) = g_clip + extra;
            WriteLive(extra);
            g_applied = extra;
        }

        void Restore()
        {
            if (g_light && g_applied > 0.0f)
                Write(0.0f);
            g_light = nullptr;
            g_applied = -1.0f;
            g_live.clear();
        }

        // ---- Live fog copy -------------------------------------------------------------
        // 0.19.1 showed the renderer doesn't read the cell's lighting data each frame: it keeps
        // its own copy made when the cell loads. Find that copy by value: look through the Sky
        // and TES singletons (and the objects they point to) for the cell's fog near/far pair,
        // log every hit, and drive the adjacent pairs together with the cell data.
        constexpr std::uintptr_t kSkyPtr = 0x011DEA20, kTesPtr = 0x011DEA10;

        bool ReadBlock(const void* src, void* dst, std::size_t n)
        {
            __try { std::memcpy(dst, src, n); return true; }
            __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }

        bool Readable(const void* p)
        {
            MEMORY_BASIC_INFORMATION mbi{};
            if (!VirtualQuery(p, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT)
                return false;
            const DWORD prot = mbi.Protect & 0xFF;
            return prot == PAGE_READWRITE || prot == PAGE_READONLY || prot == PAGE_EXECUTE_READWRITE || prot == PAGE_WRITECOPY;
        }

        void ScanBlock(const char* label, std::uint8_t* base, std::size_t size, int depth, int& hits)
        {
            if (!base || !Readable(base) || hits > 60)
                return;
            std::vector<std::uint8_t> buf(size);
            if (!ReadBlock(base, buf.data(), size))
                return;
            for (std::size_t off = 0; off + 4 <= size; off += 4)
            {
                float v; std::memcpy(&v, &buf[off], 4);
                if (v == g_near)
                {
                    for (std::size_t o2 = (off >= 0x20 ? off - 0x20 : 0); o2 + 4 <= size && o2 <= off + 0x20; o2 += 4)
                    {
                        float f; std::memcpy(&f, &buf[o2], 4);
                        if (f == g_far)
                        {
                            ++hits;
                            _MESSAGE("InteriorFog:   %s+%03X near %.0f, far at %+d", label, static_cast<unsigned>(off),
                                     v, static_cast<int>(o2) - static_cast<int>(off));
                            // Only drive pairs inside the Sky/TES objects: a matching pair among the
                            // globals could just as well be some unrelated setting.
                            if (o2 == off + 4 && std::strncmp(label, "globals", 7) != 0)
                                g_live.push_back(reinterpret_cast<float*>(base + off));
                        }
                    }
                }
                if (depth > 0)
                {
                    std::uint32_t ptr; std::memcpy(&ptr, &buf[off], 4);
                    if (ptr >= 0x00400000 && ptr < 0x7FFF0000 && (ptr & 3) == 0)
                    {
                        char sub[64];
                        std::snprintf(sub, sizeof(sub), "%s+%03X>", label, static_cast<unsigned>(off));
                        ScanBlock(sub, reinterpret_cast<std::uint8_t*>(ptr), 0x200, depth - 1, hits);
                    }
                }
            }
        }

        void FindLiveFog()
        {
            g_live.clear();
            int hits = 0;
            ScanBlock("Sky", *reinterpret_cast<std::uint8_t**>(kSkyPtr), 0x400, 1, hits);
            ScanBlock("TES", *reinterpret_cast<std::uint8_t**>(kTesPtr), 0x400, 1, hits);
            ScanBlock("globals", reinterpret_cast<std::uint8_t*>(0x011C0000), 0x60000, 0, hits);
            _MESSAGE("InteriorFog: %d places hold this cell's fog, %d near/far pairs will follow the camera",
                     hits, static_cast<int>(g_live.size()));
        }

        void SafePair(float* p, float a, float b)
        {
            __try { p[0] = a; p[1] = b; }
            __except (EXCEPTION_EXECUTE_HANDLER) {}
        }

        void WriteLive(float extra)
        {
            for (std::size_t i = 0; i < g_live.size(); ++i)
                SafePair(g_live[i], g_near + extra, g_far + extra);
        }

        int g_rescans = 0;
        DWORD g_nextRescan = 0;

        bool Plausible(float v) { return std::isfinite(v) && v >= -100000.0f && v <= 1000000.0f; }
    }

    namespace
    {
        bool Close(float a, float b) { return std::fabs(a - b) <= std::fabs(b) * 1e-4f + 1e-7f; }
        int g_constLogs = 0;
    }

    const float* PatchConstants(bool pixel, unsigned start, const float* data, unsigned count, float* scratch)
    {
        if (!g_light || g_applied <= 0.0f || !data || count == 0 || count > 256)
            return data;
        const float n0 = g_near, f0 = g_far, n1 = g_near + g_applied, f1 = g_far + g_applied;
        if (f0 <= n0)
            return data;
        const float a0 = 1.0f / (f0 - n0), b0 = -n0 * a0, a1 = 1.0f / (f1 - n1), b1 = -n1 * a1;
        const float* out = data;
        for (unsigned i = 0; i < count; ++i)
        {
            const float* v = data + i * 4;
            for (int c = 0; c < 3; ++c)
            {
                int form = 0; float x = 0, y = 0;
                if (v[c] == n0 && v[c + 1] == f0)                 { form = 1; x = n1; y = f1; }   // near, far
                else if (Close(v[c], n0) && Close(v[c + 1], a0))  { form = 2; x = n1; y = a1; }   // near, 1/(far-near)
                else if (Close(v[c], a0) && Close(v[c + 1], b0))  { form = 3; x = a1; y = b1; }   // linear: d*a + b
                else if (Close(v[c], f0) && Close(v[c + 1], a0))  { form = 4; x = f1; y = a1; }   // far, 1/(far-near)
                if (!form)
                    continue;
                if (out == data)
                {
                    std::memcpy(scratch, data, count * 4 * sizeof(float));
                    out = scratch;
                }
                scratch[i * 4 + c] = x;
                scratch[i * 4 + c + 1] = y;
                if (g_constLogs < 24)
                {
                    ++g_constLogs;
                    _MESSAGE("InteriorFog: %s shader constant c%u.%c form %d (%g, %g) -> (%g, %g)", pixel ? "pixel" : "vertex",
                             start + i, "xyzw"[c], form, v[c], v[c + 1], x, y);
                }
                break;
            }
        }
        return out;
    }

    namespace
    {
        // Black void: in the iso view the space around an interior shows the room's fog colour
        // (olive in Goodsprings houses). Fallout 1/2 had black there. LightingData +0x08 = fog
        // colour (RGBA bytes); the sky reads it for the interior fog and the clear colour.
        TESObjectCELL* g_voidCell = nullptr;
        std::uint32_t* g_voidColour = nullptr;
        std::uint32_t g_voidSaved = 0;

        void UpdateBlackVoid(TESObjectCELL* cell)
        {
            const bool want = GetConfig().interiorBlackVoid && camera::IsActive();
            if (cell != g_voidCell || !want)
            {
                if (g_voidColour)
                    *g_voidColour = g_voidSaved;
                g_voidColour = nullptr;
                g_voidCell = nullptr;
            }
            if (!want || g_voidColour || !cell || !cell->IsInterior())
                return;
            auto* light = *reinterpret_cast<std::uint8_t**>(reinterpret_cast<std::uint8_t*>(cell) + kCellLighting);
            if (!light)
                return;
            g_voidCell = cell;
            g_voidColour = reinterpret_cast<std::uint32_t*>(light + 0x08);
            g_voidSaved = *g_voidColour;
            *g_voidColour = g_voidSaved & 0xFF000000u;   // keep the alpha byte, colour black
            _MESSAGE("InteriorFog: cell %08X fog colour %08X -> black for the iso view", cell->refID, g_voidSaved);
        }
    }

    void Update()
    {
        {
            PlayerCharacter* p = *g_thePlayer;
            UpdateBlackVoid(p ? p->parentCell : nullptr);
        }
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
                    else
                    {
                        FindLiveFog();
                        g_rescans = 0;
                        g_nextRescan = GetTickCount() + 1000;
                    }
                }
            }
        }
        if (!g_light)
            return;
        // The renderer's copy may only appear a moment after the cell changes: look again a few times.
        if (g_live.empty() && g_rescans < 8 && GetTickCount() >= g_nextRescan)
        {
            ++g_rescans;
            g_nextRescan = GetTickCount() + 1000;
            FindLiveFog();
            if (!g_live.empty())
                g_applied = -1.0f;   // apply to the new copies straight away
        }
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
