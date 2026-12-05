#include "BottomBar.h"

#include <Windows.h>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <cstdint>

#include "common/IDebugLog.h"
#include "nvse/GameAPI.h"
#include "nvse/GameForms.h"
#include "nvse/GameObjects.h"
#include "nvse/GameTiles.h"
#include "nvse/GameUI.h"

#include "Attack.h"
#include "AutoTest.h"
#include "Cursor.h"
#include "Config.h"
#include "IsoCamera.h"
#include "Turns.h"
#include "TravelMap.h"
#include "CharSheet.h"

namespace fnviso::bar
{
    namespace
    {
        constexpr std::uintptr_t kTileReadFile = 0x00A01B00;
        constexpr std::uintptr_t kTileSetFloat = 0x00A012D0;   // thiscall(id, value, propagate)
        constexpr std::uintptr_t kTileSetString = 0x00A01350;  // thiscall(id, const char*, propagate)
        const char* const kPath = "Data\\Menus\\FNVIsometric\\bottom_bar.xml";
        constexpr int kLogLines = 4, kPips = 10, kLineLen = 64;
        constexpr int kLogChars = 36;   // one line of the log column at font 1 (no wrapping)
        constexpr UInt32 kAV_ActionPoints = 12, kAV_Health = 16;

        // Bar and button rectangles in HUD space (1280x960), as laid out by
        // tools/gen_bottom_bar.py: bar left 640-500, top 960-12-136.
        constexpr float kBarL = 140.0f, kBarT = 812.0f, kBarR = 1040.0f, kBarB = 948.0f;
        constexpr int kButtons = 3;
        struct Btn { float l, t, r, b; };
        constexpr Btn kBtn[kButtons] = { { 148, 822, 282, 856 }, { 148, 864, 282, 898 }, { 148, 906, 282, 940 } };
        Tile* g_btnBg[kButtons] = {};
        Tile* g_btnText[kButtons] = {};
        float g_btnBgAlpha[kButtons] = { -1, -1, -1 };
        float g_btnTextAlpha[kButtons] = { -1, -1, -1 };

        Tile* g_hudSeen = nullptr;
        Tile* g_root = nullptr;
        Tile* g_log[kLogLines] = {};
        Tile* g_pip[kPips] = {};
        Tile *g_hp = nullptr, *g_ap = nullptr, *g_weap = nullptr, *g_info = nullptr, *g_hoverLbl = nullptr;
        bool g_failed = false, g_visible = false;

        // Message log: kept here even while the bar is not built yet.
        char g_lines[kLogLines][kLineLen] = {};
        bool g_logDirty = true;

        // Last values pushed to tiles (only changes are sent).
        char g_cHp[32], g_cAp[32], g_cWeap[kLineLen], g_cInfo[kLineLen], g_cHover[kLineLen];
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


        // Vanilla HUD pieces the bar replaces or would cover. Gauges are hidden (the bar
        // shows HP and AP); the activation prompt, enemy health and subtitles move up
        // above the bar. Originals are restored when the bar hides. HUD space 1280x960.
        struct Override { const char* name; UInt32 id; float value; Tile* tile; float saved; bool active; };
        Override g_over[] = {
            // Moved off-screen rather than hidden: the HUD re-shows it (damage, fades, after a
            // load) and our per-frame hide lost every other frame, so it flashed (test 6).
            // Off-screen alone didn't stick outdoors (the HUD re-lays it out on cell changes), so
            // it is moved, pushed sideways and hidden; whichever the HUD rewrites, the others hold.
            { "HitPoints",    Tile::kTileValue_y,       4000.0f, nullptr, 0, false },
            { "HitPoints",    Tile::kTileValue_x,       -4000.0f, nullptr, 0, false },
            { "HitPoints",    Tile::kTileValue_visible, 0.0f,    nullptr, 0, false },
            // ActionPoints itself stays put (the ammo count is laid out from it); only
            // its parts are changed, see g_apParts. The entry finds the tile.
            { "ActionPoints", Tile::kTileValue_alpha,   255.0f,  nullptr, 0, false },
            { "Info",         Tile::kTileValue_y,       700.0f,  nullptr, 0, false },
            { "EnemyHealth",  Tile::kTileValue_y,       752.0f,  nullptr, 0, false },
            { "Subtitles",    Tile::kTileValue_y,       580.0f,  nullptr, 0, false },
        };
        // Children of ActionPoints, matched by name, y and (if >= 0) x since names repeat:
        // the AP gauge and the weapon condition (CND) meter hide (there is no room for CND
        // between the bar and the ammo count, which is laid out from this tile).
        // weaponVis: the HUD shows this part only with a weapon equipped and sets it on equip, not
        // every frame, so on restore it gets 1/0 from the current weapon instead of the saved value.
        struct ChildOverride { const char* name; float y, x; UInt32 id; float value; Tile* tile; float saved; bool active; bool weaponVis = false; };
        ChildOverride g_apParts[] = {
            { "right_bracket",      -1.0f, -1.0f, Tile::kTileValue_visible, 0.0f,   nullptr, 0, false },
            { "meter",              41.0f, -1.0f, Tile::kTileValue_visible, 0.0f,   nullptr, 0, false },
            { "justify_right_text",  8.0f, -1.0f, Tile::kTileValue_visible, 0.0f,   nullptr, 0, false },
            { "justify_right_text", 80.0f, 80.0f, Tile::kTileValue_visible, 0.0f,   nullptr, 0, false, true },
            { "MeterBackground",    83.0f, -1.0f, Tile::kTileValue_visible, 0.0f,   nullptr, 0, false, true },
            { "meter",              83.0f, -1.0f, Tile::kTileValue_visible, 0.0f,   nullptr, 0, false, true },
        };

        void FindApParts(Tile* ap)
        {
            auto* node = *reinterpret_cast<Tile::ChildNode**>(reinterpret_cast<char*>(ap) + 0x04);
            for (int n = 0; node && n < 40; node = node->next, ++n)
            {
                Tile* c = node->child;
                if (!c || !c->name.m_data)
                    continue;
                Tile::Value* y = c->GetValue(Tile::kTileValue_y);
                Tile::Value* x = c->GetValue(Tile::kTileValue_x);
                for (auto& part : g_apParts)
                    if (!part.tile && !std::strcmp(c->name.m_data, part.name) &&
                        (part.y < 0 || (y && y->num == part.y)) && (part.x < 0 || (x && x->num == part.x)))
                    {
                        part.tile = c;
                        break;
                    }
            }
        }

        void ApplyOverrides(Tile* hud)
        {
            for (auto& o : g_over)
            {
                if (!o.tile)
                {
                    o.tile = hud->GetChild(o.name);
                    if (o.tile && !std::strcmp(o.name, "ActionPoints"))
                        FindApParts(o.tile);
                }
                if (!o.tile)
                    continue;
                Tile::Value* v = o.tile->GetValue(o.id);
                if (!v)
                    continue;
                if (!o.active)
                {
                    o.saved = v->num;
                    o.active = true;
                }
                if (v->num != o.value)   // the game re-evaluates some of these: hold them every frame
                    SetF(o.tile, o.id, o.value);
            }
            for (auto& part : g_apParts)
            {
                if (!part.tile)
                    continue;
                Tile::Value* v = part.tile->GetValue(part.id);
                if (!v)
                    continue;
                if (!part.active)
                {
                    part.saved = v->num;
                    part.active = true;
                }
                if (v->num != part.value)
                    SetF(part.tile, part.id, part.value);
            }
        }

        void RestoreOverrides()
        {
            for (auto& o : g_over)
            {
                if (o.tile && o.active)
                    SetF(o.tile, o.id, o.saved);
                o.active = false;
            }
            for (auto& part : g_apParts)
            {
                if (part.tile && part.active)
                {
                    float v = part.saved;
                    if (part.weaponVis)
                    {
                        PlayerCharacter* p = *g_thePlayer;
                        v = p && p->GetEquippedWeapon() ? 1.0f : 0.0f;
                    }
                    SetF(part.tile, part.id, v);
                }
                part.active = false;
            }
        }

        void ForgetOverrides()
        {
            for (auto& o : g_over)
            {
                o.tile = nullptr;
                o.active = false;
            }
            for (auto& part : g_apParts)
            {
                part.tile = nullptr;
                part.active = false;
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
                ForgetOverrides();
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
            for (int i = 0; i < kButtons; ++i)
            {
                std::snprintf(name, sizeof(name), "FNVIsoBtnBg%d", i);
                g_btnBg[i] = g_root->GetChild(name);
                std::snprintf(name, sizeof(name), "FNVIsoBtn%d", i);
                g_btnText[i] = g_root->GetChild(name);
                g_btnBgAlpha[i] = g_btnTextAlpha[i] = -1;
            }
            g_hp = g_root->GetChild("FNVIsoHP");
            g_ap = g_root->GetChild("FNVIsoAPLabel");
            g_weap = g_root->GetChild("FNVIsoWeapon");
            g_info = g_root->GetChild("FNVIsoWeapInfo");
            g_hoverLbl = g_root->GetChild("FNVIsoHover");
            g_cHp[0] = g_cAp[0] = g_cWeap[0] = g_cInfo[0] = g_cHover[0] = 0;
            g_cLit = -1;
            g_logDirty = true;
            g_visible = false;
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

            // Hover label above the bar: names a bottle or can under the cursor and how to shoot it.
            buf[0] = 0;
            TESObjectREFR* h = cursor::Hovered();
            if (h && !turns::InCombat() && cursor::IsTarget(h))
            {
                const char* hn = GetFullName(h->baseForm);
                if (!hn || !*hn)
                    hn = "Target";
                std::snprintf(buf, sizeof(buf), p->IsWeaponOut() ? "[ %s ]  Right-click to shoot" : "[ %s ]  Draw your weapon to shoot", hn);
            }
            SetIfChanged(g_hoverLbl, g_cHover, sizeof(g_cHover), buf[0] ? buf : " ");

            // Buttons: hover brightens the background; END TURN is dim unless it can be used.
            float sx = -1, sy = -1;
            cursor::GetPos(sx, sy);
            const float hx = sx * 1280.0f, hy = sy * 960.0f;
            for (int i = 0; i < kButtons; ++i)
            {
                const bool usable = i != 1 || (turns::InCombat() && turns::IsPlayerTurn());
                const bool hover = usable && hx >= kBtn[i].l && hx <= kBtn[i].r && hy >= kBtn[i].t && hy <= kBtn[i].b;
                const float bg = hover ? 140.0f : 45.0f, tx = usable ? 255.0f : 90.0f;
                if (bg != g_btnBgAlpha[i])
                    SetF(g_btnBg[i], Tile::kTileValue_alpha, g_btnBgAlpha[i] = bg);
                if (tx != g_btnTextAlpha[i])
                    SetF(g_btnText[i], Tile::kTileValue_alpha, g_btnTextAlpha[i] = tx);
            }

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
                ApplyOverrides(g_hudSeen);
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

    bool OnClick(float sx, float sy)
    {
        if (!g_visible)
            return false;
        const float hx = sx * 1280.0f, hy = sy * 960.0f;
        if (hx < kBarL || hx > kBarR || hy < kBarT || hy > kBarB)
            return false;
        int hit = -1;
        for (int i = 0; i < kButtons; ++i)
            if (hx >= kBtn[i].l && hx <= kBtn[i].r && hy >= kBtn[i].t && hy <= kBtn[i].b)
                hit = i;
        switch (hit)
        {
        case 0:
            _MESSAGE("Bar: PIP-BOY button");
            autotest::RunConsoleLine("TapKey 15");   // Tab: the game opens the Pip-Boy
            break;
        case 1:
            if (turns::InCombat() && turns::IsPlayerTurn())
            {
                _MESSAGE("Bar: END TURN button");
                turns::EndPlayerTurn();
            }
            else
                _MESSAGE("Bar: END TURN button (not your turn, ignored)");
            break;
        case 2:
            _MESSAGE("Bar: WAIT button");
            autotest::RunConsoleLine("TapKey 20");   // T: the game's wait menu (refused in combat)
            break;
        default:
            break;
        }
        return true;
    }

    void Update()
    {
        if (!GetConfig().bottomBar)
        {
            Hide();
            return;
        }
        auto* im = reinterpret_cast<std::uint8_t*>(InterfaceManager::GetSingleton());
        const bool menuMode = im && im[0x0C] != 1;   // a game menu (Pip-Boy, chargen, message box) is up
        if (camera::InDialogue() || travelmap::IsOpen() || charsheet::IsOpen() || menuMode)
        {
            // Bar off, but the vanilla gauges stay hidden (they showed behind message boxes).
            if (g_root && g_visible && HudTile() == g_hudSeen)
                SetF(g_root, Tile::kTileValue_visible, 0.0f);
            if (menuMode && g_hudSeen && HudTile() == g_hudSeen)
                ApplyOverrides(g_hudSeen);
            g_visible = false;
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
        if (HudTile() == g_hudSeen && g_hudSeen)
        {
            if (g_root && g_visible)
                SetF(g_root, Tile::kTileValue_visible, 0.0f);
            RestoreOverrides();   // no-op unless something is overridden
        }
        g_visible = false;
    }
}
