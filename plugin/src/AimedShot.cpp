#include "AimedShot.h"

#include <Windows.h>
#include <cstdint>
#include <cstdio>
#include <initializer_list>

#include "common/IDebugLog.h"
#include "nvse/GameAPI.h"
#include "nvse/GameForms.h"
#include "nvse/GameObjects.h"
#include "nvse/GameTiles.h"
#include "nvse/GameUI.h"

#include "Attack.h"
#include "AutoTest.h"
#include "BottomBar.h"
#include "Cursor.h"
#include "Turns.h"

namespace fnviso::aimed
{
    namespace
    {
        constexpr std::uintptr_t kTileReadFile = 0x00A01B00;
        constexpr std::uintptr_t kTileSetFloat = 0x00A012D0;
        constexpr std::uintptr_t kTileSetString = 0x00A01350;
        const char* const kPath = "Data\\Menus\\FNVIsometric\\aimed_shot.xml";
        // Row rectangles in HUD space, as tools/gen_aimed_shot.py lays them out.
        constexpr float kRowX = 68.0f, kRowY = 302.0f, kRowW = 404.0f, kRowH = 34.0f, kRowStep = 38.0f;
        constexpr float kPanelL = 60.0f, kPanelT = 250.0f, kPanelR = 480.0f, kPanelB = 580.0f;
        constexpr int kVatsKey = 47;      // DirectInput V
        constexpr int kRightMouse = 257;

        Tile* g_hudSeen = nullptr;
        Tile* g_root = nullptr;
        Tile* g_row[attack::kParts] = {};
        Tile* g_rowBg[attack::kParts] = {};
        Tile* g_pct[attack::kParts] = {};
        Tile* g_ap[attack::kParts] = {};
        bool g_failed = false;
        bool g_open = false;
        Actor* g_target = nullptr;
        bool g_avail[attack::kParts] = {};
        int g_hover = -2;
        bool g_keysHeld = false;
        bool g_vWas = false, g_rmbWas = false;

        void SetF(Tile* t, UInt32 id, float v)
        {
            using Fn = void(__thiscall*)(Tile*, UInt32, float, bool);
            if (t) reinterpret_cast<Fn>(kTileSetFloat)(t, id, v, true);
        }
        void SetS(Tile* t, const char* s)
        {
            using Fn = void(__thiscall*)(Tile*, UInt32, const char*, bool);
            if (t) reinterpret_cast<Fn>(kTileSetString)(t, Tile::kTileValue_string, s, true);
        }
        Tile* HudTile()
        {
            TileMenu*** arr = reinterpret_cast<TileMenu***>(0x011F350C);
            return *arr ? (*arr)[kMenuType_HUDMain - kMenuType_Min] : nullptr;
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
                g_hudSeen = hud;
                g_root = nullptr;
            }
            if (g_root)
                return true;
            if (g_failed)
                return false;
            g_root = hud->GetChild("FNVIsoAim");
            if (!g_root)
                g_root = ReadFile(hud, kPath);
            if (!g_root)
            {
                g_failed = true;
                _MESSAGE("Aim: could not load %s", kPath);
                return false;
            }
            char name[24];
            for (int i = 0; i < attack::kParts; ++i)
            {
                std::snprintf(name, sizeof(name), "FNVIsoAimRow%d", i);
                g_row[i] = g_root->GetChild(name);
                std::snprintf(name, sizeof(name), "FNVIsoAimRowBg%d", i);
                g_rowBg[i] = g_root->GetChild(name);
                std::snprintf(name, sizeof(name), "FNVIsoAimPct%d", i);
                g_pct[i] = g_root->GetChild(name);
                std::snprintf(name, sizeof(name), "FNVIsoAimAP%d", i);
                g_ap[i] = g_root->GetChild(name);
            }
            _MESSAGE("Aim: panel loaded (row0 %p)", static_cast<void*>(g_row[0]));
            return true;
        }

        // The game's VATS key and right mouse (aim) are off while iso combat runs.
        void HoldKeys(bool hold)
        {
            if (hold == g_keysHeld)
                return;
            g_keysHeld = hold;
            char line[32];
            std::snprintf(line, sizeof(line), "%s %d", hold ? "DisableKey" : "EnableKey", kVatsKey);
            autotest::RunConsoleLine(line);
            std::snprintf(line, sizeof(line), "%s %d", hold ? "DisableKey" : "EnableKey", kRightMouse);
            autotest::RunConsoleLine(line);
        }

        int RowAt(float sx, float sy)
        {
            const float hx = sx * 1280.0f, hy = sy * 960.0f;
            if (hx < kRowX || hx > kRowX + kRowW)
                return -1;
            for (int i = 0; i < attack::kParts; ++i)
            {
                const float t = kRowY + kRowStep * i;
                if (hy >= t && hy <= t + kRowH)
                    return i;
            }
            return -1;
        }

        void Fire(int part)
        {
            Actor* target = g_target;
            if (!g_avail[part])
            {
                _MESSAGE("Aim: %s not available on this target", attack::PartName(part));
                return;
            }
            Close("fired");
            _MESSAGE("Aim: %s of %08X", attack::PartName(part), target ? target->refID : 0u);
            turns::PlayerAttack(target, part);
        }

        bool Dead(Actor* a)
        {
            return !a || a->avOwner.Fn_03(16) <= 0.0f;
        }
    }

    bool IsOpen() { return g_open; }

    bool Open(Actor* target)
    {
        PlayerCharacter* p = *g_thePlayer;
        if (!p || !target || !turns::InCombat() || !turns::IsPlayerTurn() || attack::Busy() || Dead(target))
        {
            _MESSAGE("Aim: can't open now");
            return false;
        }
        if (!Ensure())
            return false;
        g_target = target;
        Actor* me = reinterpret_cast<Actor*>(p);
        const float cost = attack::CostFor(me) * attack::kAimedCostMult;
        const char* name = GetFullName(target->baseForm);
        char line[80];
        std::snprintf(line, sizeof(line), "AIMED SHOT: %s", name && *name ? name : "target");
        SetS(g_root->GetChild("FNVIsoAimTitle"), line);
        for (int i = 0; i < attack::kParts; ++i)
        {
            g_avail[i] = attack::PartAvailable(target, i);
            std::snprintf(line, sizeof(line), "%d. %s", i + 1, attack::PartName(i));
            SetS(g_row[i], line);
            if (g_avail[i])
                std::snprintf(line, sizeof(line), "%d%%", attack::AimedChance(me, target, i));
            else
                std::snprintf(line, sizeof(line), "--");
            SetS(g_pct[i], line);
            std::snprintf(line, sizeof(line), "%.0f AP", cost);
            SetS(g_ap[i], g_avail[i] ? line : " ");
            for (Tile* t : { g_row[i], g_pct[i], g_ap[i] })
                SetF(t, Tile::kTileValue_alpha, g_avail[i] ? 255.0f : 90.0f);
            SetF(g_rowBg[i], Tile::kTileValue_alpha, 0.0f);
        }
        SetF(g_root, Tile::kTileValue_visible, 1.0f);
        g_open = true;
        g_hover = -2;
        _MESSAGE("Aim: open on %08X (%.0f AP per aimed attack)", target->refID, cost);
        return true;
    }

    void Close(const char* why)
    {
        if (!g_open)
            return;
        g_open = false;
        if (g_root && HudTile() == g_hudSeen)
            SetF(g_root, Tile::kTileValue_visible, 0.0f);
        _MESSAGE("Aim: closed (%s)", why);
    }

    void Release()
    {
        Close("iso view off");
        HoldKeys(false);
    }

    bool OnClick(float sx, float sy)
    {
        if (!g_open)
            return false;
        const int row = RowAt(sx, sy);
        if (row >= 0)
            Fire(row);
        else
        {
            const float hx = sx * 1280.0f, hy = sy * 960.0f;
            if (hx < kPanelL || hx > kPanelR || hy < kPanelT || hy > kPanelB)
                Close("clicked outside");
        }
        return true;
    }

    void TestClickPart(int part)
    {
        if (part >= 0 && part < attack::kParts)
            OnClick((kRowX + 20.0f) / 1280.0f, (kRowY + kRowStep * part + kRowH * 0.5f) / 960.0f);
    }

    void Update()
    {
        const bool combat = turns::InCombat();
        HoldKeys(combat);
        if (g_open && (!combat || !turns::IsPlayerTurn() || attack::Busy() || Dead(g_target)))
            Close("turn or target changed");

        // V or right-click on your turn opens the panel (hovered enemy, else the nearest).
        const bool focus = GetForegroundWindow() != nullptr;
        const bool v = focus && (GetAsyncKeyState('V') & 0x8000) != 0;
        const bool rmb = focus && (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
        if (combat && turns::IsPlayerTurn())
        {
            if (rmb && !g_rmbWas && g_open)
                Close("right-click");
            else if ((v && !g_vWas) || (rmb && !g_rmbWas))
            {
                Actor* t = turns::CombatantFor(cursor::Hovered());
                if (!t && v)
                    t = turns::NearestCombatant();
                if (t)
                    Open(t);
            }
        }
        g_vWas = v;
        g_rmbWas = rmb;

        if (!g_open)
            return;
        float sx, sy;
        const int row = cursor::GetPos(sx, sy) ? RowAt(sx, sy) : -1;
        if (row != g_hover)
        {
            for (int i = 0; i < attack::kParts; ++i)
                SetF(g_rowBg[i], Tile::kTileValue_alpha, (i == row && g_avail[i]) ? 110.0f : 0.0f);
            g_hover = row;
        }
    }
}
