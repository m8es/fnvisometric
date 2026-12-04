#include "Cursor.h"

#include <Windows.h>
#include <cstdint>

#include "common/IDebugLog.h"
#include "nvse/GameUI.h"

#include "Addresses.h"
#include "Config.h"
#include "Picking.h"

namespace fnviso::cursor
{
    namespace
    {
        constexpr std::size_t kModeOffset = 0x0C;
        constexpr std::size_t kCursorTileOffset = 0x28;
        constexpr std::size_t kCursorPxX = 0x38;
        constexpr std::size_t kCursorPxY = 0x40;
        constexpr std::size_t kTileNodeOffset = 0x2C;   // Tile::node
        constexpr std::size_t kAVFlagsOffset = 0x30;    // NiAVObject::m_flags, bit 0 = app culled
        constexpr std::uint32_t kTileValueVisible = 0x0FA3;

        using ThisFn = void(__thiscall*)(void*);
        using SetPosFn = void(__thiscall*)(void*, float, float);
        using ScreenFn = float(__cdecl*)();
        using TileSetFloatFn = void(__thiscall*)(void* tile, std::uint32_t id, float value, bool propagate);

        bool g_shown = false;
        TESObjectREFR* g_hovered = nullptr;
        bool g_hoverHit = false;
        float g_hoverPoint[3] = {};

        std::uint8_t* IM() { return reinterpret_cast<std::uint8_t*>(InterfaceManager::GetSingleton()); }

        void SetTileShown(std::uint8_t* im, bool shown)
        {
            auto* tile = *reinterpret_cast<std::uint8_t**>(im + kCursorTileOffset);
            if (!tile)
                return;
            reinterpret_cast<TileSetFloatFn>(addr::Tile_SetFloat)(tile, kTileValueVisible, shown ? 1.0f : 0.0f, true);
            if (auto* node = *reinterpret_cast<std::uint8_t**>(tile + kTileNodeOffset))
            {
                auto& flags = *reinterpret_cast<std::uint32_t*>(node + kAVFlagsOffset);
                flags = shown ? (flags & ~1u) : (flags | 1u);
            }
        }
    }

    void Update()
    {
        auto* im = IM();
        if (!im || !GetConfig().showCursor)
            return;
        // Only in gameplay; in menu mode the game drives the cursor itself.
        if (*(im + kModeOffset) != 1)
            return;
        // Shows the tile (un-culls it, visible = 1) and applies this frame's mouse motion.
        reinterpret_cast<ThisFn>(addr::InterfaceManager_UpdateCursor)(im);
        g_shown = true;

        float sx, sy;
        picking::Hit hit;
        if (GetPos(sx, sy) && picking::PickAt(sx, sy, hit))
        {
            g_hovered = hit.ref;
            g_hoverHit = true;
            for (int i = 0; i < 3; ++i) g_hoverPoint[i] = hit.point[i];
        }
        else
        {
            g_hovered = nullptr;
            g_hoverHit = false;
        }
    }

    void Hide()
    {
        g_hovered = nullptr;
        g_hoverHit = false;
        auto* im = IM();
        if (!im || !g_shown)
            return;
        g_shown = false;
        if (*(im + kModeOffset) == 1)
            SetTileShown(im, false);
    }

    bool GetPos(float& sx, float& sy)
    {
        auto* im = IM();
        if (!im)
            return false;
        const float w = reinterpret_cast<ScreenFn>(addr::InterfaceManager_GetRealScreenWidth)();
        const float h = reinterpret_cast<ScreenFn>(addr::InterfaceManager_GetRealScreenHeight)();
        if (w <= 0.0f || h <= 0.0f)
            return false;
        sx = *reinterpret_cast<float*>(im + kCursorPxX) / w;
        sy = *reinterpret_cast<float*>(im + kCursorPxY) / h;
        return true;
    }

    void SetPos(float sx, float sy)
    {
        if (auto* im = IM())
            reinterpret_cast<SetPosFn>(addr::InterfaceManager_SetCursorPos)(im, sx, sy);
    }

    TESObjectREFR* Hovered() { return g_hovered; }

    bool HoverPoint(float out[3])
    {
        if (!g_hoverHit)
            return false;
        for (int i = 0; i < 3; ++i) out[i] = g_hoverPoint[i];
        return true;
    }
}
