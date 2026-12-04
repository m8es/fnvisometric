#include "TalkingHead.h"

#include <Windows.h>
#include <cstdint>

#include "common/IDebugLog.h"
#include "nvse/GameTiles.h"
#include "nvse/GameUI.h"

#include "Config.h"
#include "HeadFilter.h"
#include "Portrait.h"

namespace fnviso::talkinghead
{
    namespace
    {
        constexpr std::uintptr_t kDialogMenuSingleton = 0x011D9510;
        constexpr std::uintptr_t kTileReadFile = 0x00A01B00;
        const char* const kPath = "Data\\Menus\\FNVIsometric\\talking_head.xml";
        void* g_framedMenu = nullptr;
        constexpr std::uintptr_t kTileSetFloat = 0x00A012D0;  // thiscall(id, value, propagate)

        // FO2-style layout: the speaker's name sits centred under the head window
        // (in the 1280x960 menu space; window bottom edge at 0.58 * 960 = 557).
        void LayoutName(void* menu)
        {
            __try
            {
                Tile* name = reinterpret_cast<Tile**>(static_cast<char*>(menu) + 0x30)[1];
                if (!name)
                    return;
                Tile::Value* w = name->GetValue(Tile::kTileValue_width);
                // The label is right-justified: x is where the text ends.
                float x = 635.0f + (w && w->num > 0 ? w->num : 0.0f) * 0.5f;
                using Fn = void(__thiscall*)(Tile*, UInt32, float, bool);
                Tile::Value* cx = name->GetValue(Tile::kTileValue_x);
                Tile::Value* cy = name->GetValue(Tile::kTileValue_y);
                if (!cx || cx->num != x)
                    reinterpret_cast<Fn>(kTileSetFloat)(name, Tile::kTileValue_x, x, true);
                if (!cy || cy->num != 560.0f)
                    reinterpret_cast<Fn>(kTileSetFloat)(name, Tile::kTileValue_y, 560.0f, true);
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
            }
        }
        void* g_dumpedMenu = nullptr;

        float Val(Tile* t, UInt32 id, bool* formula = nullptr)
        {
            Tile::Value* v = t->GetValue(id);
            if (formula)
                *formula = v && v->action;
            return v ? v->num : -1.0f;
        }

        // Diagnostic: the DialogMenu tile tree with positions, so the FO2-style
        // layout (reply text and topics under the head) can be placed from data.
        void DumpTree(Tile* t, int depth)
        {
            if (!t || depth > 5)
                return;
            bool fx = false, fy = false;
            float x = Val(t, Tile::kTileValue_x, &fx), y = Val(t, Tile::kTileValue_y, &fy);
            _MESSAGE("TalkingHead: %*s%s x=%.0f%s y=%.0f%s w=%.0f h=%.0f vis=%.0f wrap=%.0f", depth * 2, "",
                t->name.m_data ? t->name.m_data : "?", x, fx ? "(f)" : "", y, fy ? "(f)" : "",
                Val(t, Tile::kTileValue_width), Val(t, Tile::kTileValue_height),
                Val(t, Tile::kTileValue_visible), Val(t, Tile::kTileValue_wrapwidth));
            // Children: a doubly linked list whose head node pointer sits at +0x04.
            auto* node = *reinterpret_cast<Tile::ChildNode**>(reinterpret_cast<char*>(t) + 0x04);
            for (int n = 0; node && n < 40; node = node->next, ++n)
                if (node->child)
                    DumpTree(node->child, depth + 1);
        }

        void SafeDump(Tile* root, void* menu)
        {
            __try
            {
                Tile** tiles = reinterpret_cast<Tile**>(reinterpret_cast<char*>(menu) + 0x30);
                for (int i = 0; i < 4; ++i)
                    _MESSAGE("TalkingHead: pTiles[%d] = %s", i,
                             tiles[i] && tiles[i]->name.m_data ? tiles[i]->name.m_data : "(null)");
                DumpTree(root, 0);
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                _MESSAGE("TalkingHead: tile dump faulted");
            }
        }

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

    bool IsFramed()
    {
        void* menu = *reinterpret_cast<void**>(kDialogMenuSingleton);
        return menu && menu == g_framedMenu;
    }

    void Update()
    {
        static bool filterTried = false;
        if (!filterTried)
        {
            filterTried = true;
            headfilter::Install();
        }
        portrait::Update();
        void* menu = *reinterpret_cast<void**>(kDialogMenuSingleton);
        if (!menu)
        {
            g_framedMenu = nullptr;
            g_dumpedMenu = nullptr;
            return;
        }
        // Once per conversation, after the first line is on screen: log the tile tree.
        if (menu != g_dumpedMenu && *reinterpret_cast<int*>(static_cast<char*>(menu) + 0x28) == 2 &&
            *reinterpret_cast<bool*>(static_cast<char*>(menu) + 0x104))
        {
            g_dumpedMenu = menu;
            if (Tile* root = DialogTile())
                SafeDump(root, menu);
        }
        if (!GetConfig().talkingHeadFrame)
            return;
        LayoutName(menu);
        if (menu == g_framedMenu)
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
