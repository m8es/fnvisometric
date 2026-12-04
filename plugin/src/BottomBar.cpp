#include "BottomBar.h"

#include <Windows.h>
#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "common/IDebugLog.h"
#include "nvse/GameAPI.h"
#include "nvse/GameForms.h"
#include "nvse/GameObjects.h"
#include "nvse/GameTiles.h"
#include "nvse/GameUI.h"

#include "Attack.h"
#include "Config.h"
#include "IsoCamera.h"
#include "Turns.h"

namespace fnviso::bar
{
    namespace
    {
        constexpr std::uintptr_t kTileReadFile = 0x00A01B00;
        constexpr std::uintptr_t kTileSetFloat = 0x00A012D0;   // thiscall(id, value, propagate)
        constexpr std::uintptr_t kTileSetString = 0x00A01350;  // thiscall(id, const char*, propagate)
        const char* const kPath = "Data\\Menus\\FNVIsometric\\bottom_bar.xml";
        constexpr int kLogLines = 4, kPips = 10, kLineLen = 64;
        constexpr int kLogChars = 34;   // one line of the log column at font 1 (no wrapping)
        constexpr UInt32 kAV_ActionPoints = 12, kAV_Health = 16;

        Tile* g_hudSeen = nullptr;
        Tile* g_root = nullptr;
        Tile* g_log[kLogLines] = {};
        Tile* g_pip[kPips] = {};
        Tile *g_hp = nullptr, *g_ap = nullptr, *g_weap = nullptr, *g_info = nullptr;
        bool g_failed = false, g_visible = false;

        // Message log: kept here even while the bar is not built yet.
        char g_lines[kLogLines][kLineLen] = {};
        bool g_logDirty = true;

        // Last values pushed to tiles (only changes are sent).
        char g_cHp[32], g_cAp[32], g_cWeap[kLineLen], g_cInfo[kLineLen];
        int g_cLit = -1;

        void SetF(Tile* t, UInt32 id, float v)
        {
            using Fn = void(__thiscall*)(Tile*, UInt32, float, bool);
            if (t) reinterpret_cast<Fn>(kTileSetFloat)(t, id, v, true);
        }
        void SetS(Tile* t, const char* s)
        {
            using Fn = void(__thiscall*)(Tile*, UInt32, const char*, bool);
            if (t) reinterpret_cast<Fn>(kTileSetString)(t, Tile::kTileValue_string, *s ? s : " ", true);
        }
        void SetIfChanged(Tile* t, char* cache, size_t n, const char* s)
        {
            if (std::strncmp(cache, s, n - 1) == 0)
                return;
            std::snprintf(cache, n, "%s", s);
            SetS(t, s);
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

        // One-time diagnostic: the HUD's top tiles with positions, to pick vanilla
        // elements the bar should replace (HP, compass, AP gauges).
        void DumpTree(Tile* t, int depth)
        {
            if (!t || depth > 2)
                return;
            Tile::Value* x = t->GetValue(Tile::kTileValue_x);
            Tile::Value* y = t->GetValue(Tile::kTileValue_y);
            Tile::Value* w = t->GetValue(Tile::kTileValue_width);
            Tile::Value* h = t->GetValue(Tile::kTileValue_height);
            Tile::Value* v = t->GetValue(Tile::kTileValue_visible);
            _MESSAGE("Bar: HUD %*s%s x=%.0f y=%.0f w=%.0f h=%.0f vis=%.0f", depth * 2, "",
                     t->name.m_data ? t->name.m_data : "?", x ? x->num : -1.f, y ? y->num : -1.f, w ? w->num : -1.f,
                     h ? h->num : -1.f, v ? v->num : -1.f);
            auto* node = *reinterpret_cast<Tile::ChildNode**>(reinterpret_cast<char*>(t) + 0x04);
            for (int n = 0; node && n < 60; node = node->next, ++n)
                if (node->child)
                    DumpTree(node->child, depth + 1);
        }
        void SafeDump(Tile* t)
        {
            __try
            {
                DumpTree(t, 0);
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                _MESSAGE("Bar: HUD dump faulted");
            }
        }
        bool g_dumped = false;

        bool Ensure()
        {
            Tile* hud = HudTile();
            if (!hud)
                return false;
            if (hud != g_hudSeen)
            {
                g_hudSeen = hud;
                g_root = nullptr;
            }
            if (g_root)
                return true;
            if (g_failed)
                return false;
            g_root = hud->GetChild("FNVIsoBar");
            if (!g_root)
                g_root = ReadFile(hud, kPath);
            if (!g_root)
            {
                g_failed = true;
                _MESSAGE("Bar: could not load %s", kPath);
                return false;
            }
            char name[24];
            for (int i = 0; i < kLogLines; ++i)
            {
                std::snprintf(name, sizeof(name), "FNVIsoLog%d", i);
                g_log[i] = g_root->GetChild(name);
            }
            for (int i = 0; i < kPips; ++i)
            {
                std::snprintf(name, sizeof(name), "FNVIsoPip%d", i);
                g_pip[i] = g_root->GetChild(name);
            }
            g_hp = g_root->GetChild("FNVIsoHP");
            g_ap = g_root->GetChild("FNVIsoAPLabel");
            g_weap = g_root->GetChild("FNVIsoWeapon");
            g_info = g_root->GetChild("FNVIsoWeapInfo");
            g_cHp[0] = g_cAp[0] = g_cWeap[0] = g_cInfo[0] = 0;
            g_cLit = -1;
            g_logDirty = true;
            g_visible = false;
            if (!g_dumped)
            {
                g_dumped = true;
                SafeDump(hud);
            }
            _MESSAGE("Bar: loaded (log %p, hp %p, pip0 %p, weapon %p)", static_cast<void*>(g_log[0]),
                     static_cast<void*>(g_hp), static_cast<void*>(g_pip[0]), static_cast<void*>(g_weap));
            return true;
        }

        void Refresh(PlayerCharacter* p)
        {
            char buf[kLineLen];
            const float hp = p->avOwner.Fn_03(kAV_Health), hpMax = p->avOwner.Fn_01(kAV_Health);
            std::snprintf(buf, sizeof(buf), "HP %.0f/%.0f", hp, hpMax);
            SetIfChanged(g_hp, g_cHp, sizeof(g_cHp), buf);

            const float apMax = p->avOwner.Fn_01(kAV_ActionPoints);
            float ap = turns::InCombat() ? turns::PlayerAP() : p->avOwner.Fn_03(kAV_ActionPoints);
            if (ap < 0) ap = 0;
            std::snprintf(buf, sizeof(buf), "AP %.0f", ap);
            SetIfChanged(g_ap, g_cAp, sizeof(g_cAp), buf);
            int lit = apMax > 0 ? static_cast<int>(ap / apMax * kPips + 0.5f) : 0;
            if (lit > kPips) lit = kPips;
            if (lit != g_cLit)
            {
                g_cLit = lit;
                for (int i = 0; i < kPips; ++i)
                    SetF(g_pip[i], Tile::kTileValue_alpha, i < lit ? 255.0f : 50.0f);
            }

            TESObjectWEAP* w = p->GetEquippedWeapon();
            const char* wn = w ? GetFullName(w) : nullptr;
            SetIfChanged(g_weap, g_cWeap, sizeof(g_cWeap), wn && *wn ? wn : "Unarmed");
            std::snprintf(buf, sizeof(buf), "Attack: %.0f AP", attack::CostFor(reinterpret_cast<Actor*>(p)));
            SetIfChanged(g_info, g_cInfo, sizeof(g_cInfo), buf);

            if (g_logDirty)
            {
                g_logDirty = false;
                for (int i = 0; i < kLogLines; ++i)
                    SetS(g_log[i], g_lines[i]);
            }
        }

        bool SafeRefresh(PlayerCharacter* p)
        {
            __try
            {
                Refresh(p);
                return true;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                return false;
            }
        }
    }

    void Log(const char* fmt, ...)
    {
        char line[kLineLen];
        va_list args;
        va_start(args, fmt);
        std::vsnprintf(line, sizeof(line), fmt, args);
        va_end(args);
        if (std::strlen(line) > kLogChars)
        {
            line[kLogChars - 3] = '.';
            line[kLogChars - 2] = '.';
            line[kLogChars - 1] = '.';
            line[kLogChars] = 0;
        }
        for (int i = 0; i + 1 < kLogLines; ++i)
            std::memcpy(g_lines[i], g_lines[i + 1], kLineLen);
        std::memcpy(g_lines[kLogLines - 1], line, kLineLen);
        g_logDirty = true;
        _MESSAGE("Bar log: %s", line);
    }

    void Update()
    {
        if (!GetConfig().bottomBar)
        {
            Hide();
            return;
        }
        if (camera::InDialogue())
        {
            Hide();
            return;
        }
        PlayerCharacter* p = *g_thePlayer;
        if (!p || !Ensure())
            return;
        if (!g_visible)
        {
            SetF(g_root, Tile::kTileValue_visible, 1.0f);
            g_visible = true;
        }
        if (!SafeRefresh(p))
        {
            _MESSAGE("Bar: refresh faulted, bar disabled");
            g_failed = true;
            Hide();
        }
    }

    void Hide()
    {
        if (g_root && g_visible && HudTile() == g_hudSeen)
            SetF(g_root, Tile::kTileValue_visible, 0.0f);
        g_visible = false;
    }
}
