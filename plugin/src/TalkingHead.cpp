#include "TalkingHead.h"

#include <Windows.h>
#include <cstdint>

#include "common/IDebugLog.h"
#include "nvse/GameTiles.h"
#include "nvse/GameUI.h"

#include "Config.h"

namespace fnviso::talkinghead
{
    namespace
    {
        constexpr std::uintptr_t kDialogMenuSingleton = 0x011D9510;
        constexpr std::uintptr_t kTileReadFile = 0x00A01B00;
        const char* const kPath = "Data\\Menus\\FNVIsometric\\talking_head.xml";
        void* g_framedMenu = nullptr;

        Tile* DialogTile()
        {
            TileMenu*** arr = reinterpret_cast<TileMenu***>(0x011F350C);
            if (!*arr)
                return nullptr;
            return (*arr)[kMenuType_Dialog - kMenuType_Min];
        }

        Tile* ReadFile(Tile* parent, const char* path)
        {
            using Fn = Tile*(__thiscall*)(Tile*, const char*);
            __try
            {
                return reinterpret_cast<Fn>(kTileReadFile)(parent, path);
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                return nullptr;
            }
        }
    }

    void Update()
    {
        void* menu = *reinterpret_cast<void**>(kDialogMenuSingleton);
        if (!menu)
        {
            g_framedMenu = nullptr;
            return;
        }
        if (menu == g_framedMenu || !GetConfig().talkingHeadFrame)
            return;
        Tile* tile = DialogTile();
        if (!tile)
            return;
        g_framedMenu = menu;
        if (tile->GetChild("FNVIsoTalkingHead"))
            return;
        Tile* t = ReadFile(tile, kPath);
        _MESSAGE("TalkingHead: frame %s (ReadFile -> %p)", t ? "added" : "FAILED", static_cast<void*>(t));
    }
}
