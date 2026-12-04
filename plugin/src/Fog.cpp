#include "Fog.h"

#include <Windows.h>
#include <algorithm>
#include <cmath>
#include <cstring>

#include "common/IDebugLog.h"
#include "nvse/PluginAPI.h"
#include "nvse/GameAPI.h"
#include "nvse/GameForms.h"
#include "nvse/GameObjects.h"

#include "Config.h"

namespace fnviso::fog
{
    namespace
    {
        // The playable Mojave on the WastelandNV map: x from -143360, y down from 147456,
        // 249856 units across, drawn on the inner 0.796875 of the map texture from 0.1015625.
        constexpr float kOriginX = -143360.0f, kOriginY = 147456.0f, kSpan = 249856.0f;
        constexpr float kUV0 = 0.1015625f, kUVSpan = 0.796875f;
        constexpr UInt32 kWastelandNV = 0x000DA726;
        constexpr UInt32 kRecord = 0x464F4757;   // 'FOGW'
        constexpr UInt32 kRecordVersion = 1;

        NVSESerializationInterface* g_ser = nullptr;
        unsigned char g_grid[kGrid * kGrid] = {};
        bool g_init = false;
        DWORD g_next = 0;

        void Clear()
        {
            std::memset(g_grid, 0, sizeof(g_grid));
            g_init = false;
        }

        void OnSave(void*)
        {
            if (!g_ser)
                return;
            unsigned char buf[kGrid * kGrid + 1];
            buf[0] = g_init ? 1 : 0;
            std::memcpy(buf + 1, g_grid, sizeof(g_grid));
            g_ser->WriteRecord(kRecord, kRecordVersion, buf, sizeof(buf));
        }

        void OnLoad(void*)
        {
            Clear();
            if (!g_ser)
                return;
            UInt32 type, version, length;
            while (g_ser->GetNextRecordInfo(&type, &version, &length))
            {
                if (type == kRecord && version == kRecordVersion && length == kGrid * kGrid + 1)
                {
                    unsigned char buf[kGrid * kGrid + 1];
                    g_ser->ReadRecordData(buf, length);
                    g_init = buf[0] != 0;
                    std::memcpy(g_grid, buf + 1, sizeof(g_grid));
                }
            }
            int n = 0;
            for (unsigned char c : g_grid)
                n += c ? 1 : 0;
            _MESSAGE("Fog: loaded, %d of %d squares explored%s", n, kGrid * kGrid, g_init ? "" : " (new to fog of war)");
        }

        void OnNewGame(void*) { Clear(); }
    }

    void Install(NVSEInterface* nvse, unsigned pluginHandle)
    {
        g_ser = static_cast<NVSESerializationInterface*>(nvse->QueryInterface(kInterface_Serialization));
        if (!g_ser)
        {
            _MESSAGE("Fog: no serialization interface, exploration is not kept between sessions");
            return;
        }
        g_ser->SetSaveCallback(pluginHandle, OnSave);
        g_ser->SetLoadCallback(pluginHandle, OnLoad);
        g_ser->SetNewGameCallback(pluginHandle, OnNewGame);
    }

    bool Initialized() { return g_init; }
    void MarkInitialized() { g_init = true; }

    bool Explored(int col, int row)
    {
        return col >= 0 && row >= 0 && col < kGrid && row < kGrid && g_grid[row * kGrid + col] != 0;
    }

    void Reveal(float x, float y)
    {
        const float radius = GetConfig().fogRevealRadius;
        const float gx = (x - kOriginX) / kSpan * kGrid;
        const float gy = (kOriginY - y) / kSpan * kGrid;
        const float gr = radius / kSpan * kGrid;
        const int c0 = (std::max)(0, static_cast<int>(std::floor(gx - gr)));
        const int c1 = (std::min)(kGrid - 1, static_cast<int>(std::floor(gx + gr)));
        const int r0 = (std::max)(0, static_cast<int>(std::floor(gy - gr)));
        const int r1 = (std::min)(kGrid - 1, static_cast<int>(std::floor(gy + gr)));
        for (int r = r0; r <= r1; ++r)
            for (int c = c0; c <= c1; ++c)
            {
                const float dx = c + 0.5f - gx, dy = r + 0.5f - gy;
                if (std::sqrt(dx * dx + dy * dy) < gr + 0.5f)
                    g_grid[r * kGrid + c] = 1;
            }
    }

    void Tick()
    {
        const DWORD now = GetTickCount();
        if (now < g_next)
            return;
        g_next = now + 1000;
        PlayerCharacter* p = *g_thePlayer;
        TESObjectCELL* cell = p ? p->parentCell : nullptr;
        TESWorldSpace* w = cell ? cell->worldSpace : nullptr;
        if (w && w->refID == kWastelandNV)
            Reveal(p->posX, p->posY);
    }

    void SquareUV(int col, int row, float& u, float& v)
    {
        u = kUV0 + kUVSpan * (col + 0.5f) / kGrid;
        v = kUV0 + kUVSpan * (row + 0.5f) / kGrid;
    }

    float SquareSizeUV() { return kUVSpan / kGrid; }
}
