#include "CombatHud.h"

#include <Windows.h>
#include <cstdio>
#include <cstring>

#include "common/IDebugLog.h"
#include "nvse/GameTiles.h"
#include "nvse/GameUI.h"

namespace fnviso::hud
{
    namespace
    {
        // Tile::ReadFile(const char* path), thiscall on the parent: parses a menu XML
        // and adds the result as a child. src/bsmenu/tile_ob1_variant.cpp
        constexpr std::uintptr_t kTileReadFile = 0x00A01B00;
        constexpr std::uintptr_t kTileSetFloat = 0x00A012D0;   // (id, value, propagate)
        constexpr std::uintptr_t kTileSetString = 0x00A01350;  // (id, const char*, propagate)
        constexpr int kRows = 8;
        const char* const kPaths[] = { "Data\\Menus\\FNVIsometric\\combat_hud.xml",
                                       "Menus\\FNVIsometric\\combat_hud.xml" };

        Tile* g_panel = nullptr;
        Tile* g_title = nullptr;
        Tile* g_target = nullptr;
        char g_targetLast[96] = {};
        int g_shownRows = 0;
        Tile* g_row[kRows] = {};
        bool g_failed = false;
        char g_last[8][96] = {};
        bool g_lastActive[8] = {};
        Tile* g_hudSeen = nullptr;

        void SetF(Tile* t, UInt32 id, float v)
        {
            using Fn = void(__thiscall*)(Tile*, UInt32, float, bool);
            if (t) reinterpret_cast<Fn>(kTileSetFloat)(t, id, v, true);
        }
        void SetS(Tile* t, UInt32 id, const char* s)
        {
            using Fn = void(__thiscall*)(Tile*, UInt32, const char*, bool);
            if (t) reinterpret_cast<Fn>(kTileSetString)(t, id, s, true);
        }

        Tile* HudTile()
        {
            TileMenu*** arr = reinterpret_cast<TileMenu***>(0x011F350C);
            if (!*arr)
                return nullptr;
            return (*arr)[kMenuType_HUDMain - kMenuType_Min];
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

        bool Ensure()
        {
            Tile* hud = HudTile();
            if (!hud)
                return false;
            if (hud != g_hudSeen)
            {
                // HUD rebuilt (new game / load): our tiles went with the old one.
                g_hudSeen = hud;
                g_panel = nullptr;
                std::memset(g_last, 0, sizeof(g_last));
            }
            if (g_panel)
                return true;
            if (g_failed)
                return false;
            g_panel = hud->GetChild("FNVIsoCombat");
            if (!g_panel)
            {
                for (const char* p : kPaths)
                {
                    Tile* t = ReadFile(hud, p);
                    _MESSAGE("Hud: ReadFile(\"%s\") -> %p", p, static_cast<void*>(t));
                    if (t)
                    {
                        g_panel = hud->GetChild("FNVIsoCombat");
                        if (!g_panel)
                            g_panel = t;
                        break;
                    }
                }
            }
            if (!g_panel)
            {
                g_failed = true;
                _MESSAGE("Hud: combat panel unavailable (menu XML not found or not parsed)");
                return false;
            }
            g_title = g_panel->GetChild("FNVIsoTitle");
            g_target = g_panel->GetChild("FNVIsoTarget");
            g_targetLast[0] = 0;
            for (int i = 0; i < kRows; ++i)
            {
                char name[16];
                std::snprintf(name, sizeof(name), "FNVIsoRow%d", i);
                g_row[i] = g_panel->GetChild(name);
            }
            _MESSAGE("Hud: combat panel ready (title %p, row0 %p)", static_cast<void*>(g_title),
                     static_cast<void*>(g_row[0]));
            return true;
        }
    }

    void Show(const char* title, const Row* rows, int count)
    {
        if (!Ensure())
            return;
        SetF(g_panel, Tile::kTileValue_visible, 1.0f);
        g_shownRows = count < kRows ? count : kRows;
        SetS(g_title, Tile::kTileValue_string, title);
        for (int i = 0; i < kRows; ++i)
        {
            Tile* t = g_row[i];
            if (!t)
                continue;
            if (i >= count)
            {
                SetF(t, Tile::kTileValue_visible, 0.0f);
                continue;
            }
            const Row& r = rows[i];
            char line[96];
            std::snprintf(line, sizeof(line), "%s %s  %.0f/%.0f HP", r.active ? ">" : "  ", r.name, r.hp, r.hpMax);
            // The HUD's system colour overrides text colours, so the active row is
            // marked by full opacity (others dimmed) besides the ">" marker.
            SetF(t, Tile::kTileValue_alpha, r.active ? 255.0f : 190.0f);
            const float red = r.active ? 255.0f : r.player ? 120.0f : 255.0f;
            const float green = r.active ? 255.0f : r.player ? 255.0f : 182.0f;
            const float blue = r.active ? 255.0f : r.player ? 120.0f : 66.0f;
            SetF(t, Tile::kTileValue_red, red);
            SetF(t, Tile::kTileValue_green, green);
            SetF(t, Tile::kTileValue_blue, blue);
            // Colour first, then the text: a text tile picks its colour up when the string is rebuilt.
            if (std::strcmp(g_last[i], line) != 0 || g_lastActive[i] != r.active)
            {
                SetS(t, Tile::kTileValue_string, " ");
                SetS(t, Tile::kTileValue_string, line);
                std::snprintf(g_last[i], sizeof(g_last[i]), "%s", line);
                g_lastActive[i] = r.active;
            }
            SetF(t, Tile::kTileValue_visible, 1.0f);
        }
    }

    void SetTarget(const char* line)
    {
        if (!g_panel || !g_target)
            return;
        if (!line)
        {
            SetF(g_target, Tile::kTileValue_visible, 0.0f);
            g_targetLast[0] = 0;
            return;
        }
        if (std::strcmp(line, g_targetLast) != 0)
        {
            SetS(g_target, Tile::kTileValue_string, line);
            std::snprintf(g_targetLast, sizeof(g_targetLast), "%s", line);
        }
        // Right under the last visible row (rows start at y 94, 26 apart).
        SetF(g_target, Tile::kTileValue_y, 94.0f + 26.0f * g_shownRows + 8.0f);
        SetF(g_target, Tile::kTileValue_visible, 1.0f);
    }

    void Hide()
    {
        if (g_panel && HudTile() == g_hudSeen)
            SetF(g_panel, Tile::kTileValue_visible, 0.0f);
    }
}
