#include "Cursor.h"
#include "BottomBar.h"
#include "AimedShot.h"
#include "TravelMap.h"
#include "CharSheet.h"

#include <Windows.h>
#include <cstdint>

#include "common/IDebugLog.h"
#include "nvse/GameUI.h"

#include "Addresses.h"
#include "Config.h"
#include "Picking.h"
#include "AutoTest.h"
#include "Move.h"
#include "Attack.h"
#include "Turns.h"

#include <algorithm>
#include <cmath>
#include "nvse/GameObjects.h"
#include "nvse/GameForms.h"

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

        bool g_clickPointValid = false;
        float g_clickPoint[3] = {};
        bool g_attackKeyDisabled = false;
        bool g_lmbWasDown = false;
        bool g_passAttack = false;
        bool g_rmbWasDown = false;

        // Right-click on a bottle or can out of combat: shoot it (weapon drawn), or say how.
        void RightClick()
        {
            PlayerCharacter* player = *g_thePlayer;
            TESObjectREFR* target = g_hovered;
            if (!player || turns::InCombat() || attack::Busy() || travelmap::IsOpen() || charsheet::IsOpen() || !IsTarget(target))
                return;
            if (!player->IsWeaponOut())
            {
                bar::Log("Draw your weapon to shoot that.");
                return;
            }
            float p[3];
            if (ShotPoint(target, p))
            {
                _MESSAGE("Click: right-click shoot at %08X", target->refID);
                attack::StartAtPoint(p, target);
            }
        }

        bool GameHasFocus()
        {
            DWORD pid = 0;
            GetWindowThreadProcessId(GetForegroundWindow(), &pid);
            return pid == GetCurrentProcessId();
        }

        // Left mouse is attack in vanilla. While the iso cursor is up, the click
        // belongs to the cursor, so the game must not see it. xNVSE's DisableKey
        // works on DirectInput codes (256 = left mouse) and is not saved.
        void SetAttackKeyDisabled(bool disabled)
        {
            if (disabled == g_attackKeyDisabled)
                return;
            g_attackKeyDisabled = disabled;
            autotest::RunConsoleLine(disabled ? "DisableKey 256" : "EnableKey 256");
        }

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
        // Only in gameplay; in menu mode the game drives the cursor itself, and the left
        // button must reach the menu (DisableKey 256 also blocks clicks in the pause menu).
        if (*(im + kModeOffset) != 1)
        {
            SetAttackKeyDisabled(false);
            g_lmbWasDown = true;   // a click that closes a menu doesn't also move the player
            return;
        }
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

        // The character sheet holds player controls itself; leave the button alone while it's up.
        SetAttackKeyDisabled(!g_passAttack && !charsheet::IsOpen());
        const bool down = GameHasFocus() && (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
        if (down && !g_lmbWasDown)
            Click();
        g_lmbWasDown = down;
        const bool rdown = GameHasFocus() && (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
        if (rdown && !g_rmbWasDown)
            RightClick();
        g_rmbWasDown = rdown;
    }

    bool IsInteractive(TESObjectREFR* ref)
    {
        if (!ref || !ref->baseForm)
            return false;
        switch (ref->baseForm->typeID)
        {
        case kFormType_TESObjectACTI: case kFormType_BGSTalkingActivator: case kFormType_BGSTerminal:
        case kFormType_TESObjectARMO: case kFormType_TESObjectBOOK: case kFormType_TESObjectCLOT:
        case kFormType_TESObjectCONT: case kFormType_TESObjectDOOR: case kFormType_IngredientItem:
        case kFormType_TESObjectLIGH: case kFormType_TESObjectMISC: case kFormType_TESFlora:
        case kFormType_TESFurniture: case kFormType_TESObjectWEAP: case kFormType_TESAmmo:
        case kFormType_TESNPC: case kFormType_TESCreature: case kFormType_TESKey:
        case kFormType_AlchemyItem: case kFormType_BGSNote:
            return true;
        default:
            return false;
        }
    }

    // With the weapon drawn outside combat, a click on one of these shoots at it instead of
    // picking it up or using it: bottles and cans on a fence (Back in the Saddle), barrels,
    // targets. Alt+click shoots at whatever is under the cursor.
    bool ShotPoint(TESObjectREFR* ref, float out[3]);
    bool IsShootable(TESObjectREFR* ref)
    {
        if (!ref || !ref->baseForm)
            return false;
        switch (ref->baseForm->typeID)
        {
        case kFormType_TESObjectMISC: case kFormType_TESObjectACTI: case kFormType_BGSMovableStatic:
            return true;   // not plain statics: floors, rocks and walls still mean "walk there"
        default:
            return false;
        }
    }

    bool IsTarget(TESObjectREFR* ref)
    {
        if (!IsShootable(ref))
            return false;
        const auto* b = static_cast<TESBoundObject*>(ref->baseForm);
        const float height = static_cast<float>(b->bounds[5] - b->bounds[2]);
        return height > 0.0f && height < 80.0f;
    }

    // Point to shoot at: just above a small object's origin (its rendered position), else the
    // clicked point. Bottles and cans sit on their origin, and one lying on its side is only a
    // few units tall, so aiming at its middle by its upright size flies over it.
    bool ShotPoint(TESObjectREFR* ref, float out[3])
    {
        if (ref && ref->baseForm)
        {
            const auto* b = static_cast<TESBoundObject*>(ref->baseForm);
            const float height = static_cast<float>(b->bounds[5] - b->bounds[2]);
            if (height > 0.0f && height < 80.0f)
            {
                float o[3] = { ref->posX, ref->posY, ref->posZ };
                if (NiNode* n = ref->GetNiNode())
                {
                    const float* t = reinterpret_cast<const float*>(reinterpret_cast<std::uint8_t*>(n) + 0x8C);
                    if (std::isfinite(t[0]) && std::fabs(t[0] - ref->posX) < 200.0f && std::fabs(t[2] - ref->posZ) < 200.0f)
                        { o[0] = t[0]; o[1] = t[1]; o[2] = t[2]; }
                }
                out[0] = o[0]; out[1] = o[1];
                out[2] = o[2] + (std::min)(4.0f, height * 0.4f);
                return true;
            }
        }
        if (!g_hoverHit)
            return false;
        for (int i = 0; i < 3; ++i) out[i] = g_hoverPoint[i];
        return true;
    }

    void PassAttackKey(bool pass)
    {
        g_passAttack = pass;
        SetAttackKeyDisabled(!pass);
    }

    void Click()
    {
        {
            float sx, sy;
            if (GetPos(sx, sy) && (charsheet::OnClick(sx, sy) || travelmap::OnClick(sx, sy) || aimed::OnClick(sx, sy) || bar::OnClick(sx, sy)))
                return;
        }
        TESObjectREFR* target = g_hovered;
        PlayerCharacter* player = *g_thePlayer;
        if (!player)
            return;
        if (turns::InCombat())
        {
            // Turn-based: clicks only act on your own turn, and a click on a
            // combatant is an attack.
            if (!turns::IsPlayerTurn() || attack::Busy())
            {
                _MESSAGE("Click: ignored (%s)", attack::Busy() ? "attack in progress" : "not your turn");
                return;
            }
            if (Actor* foe = turns::CombatantFor(target))
            {
                turns::PlayerAttack(foe);
                return;
            }
        }
        if (!turns::InCombat() && !attack::Busy() && player->IsWeaponOut())
        {
            const bool force = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
            float p[3];
            if ((force || IsShootable(target)) && ShotPoint(target, p))
            {
                _MESSAGE("Click: shoot at %08X (type %u)%s", target ? target->refID : 0u,
                         target && target->baseForm ? static_cast<unsigned>(target->baseForm->typeID) : 0u,
                         force ? " [Alt]" : "");
                attack::StartAtPoint(p, target);
                return;
            }
        }
        if (IsInteractive(target))
        {
            const float dx = target->posX - player->posX, dy = target->posY - player->posY,
                        dz = target->posZ - player->posZ;
            const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (dist <= GetConfig().activateReach)
            {
                _MESSAGE("Click: activate %08X (type %u) at %.0f units", target->refID,
                         static_cast<unsigned>(target->baseForm->typeID), dist);
                CALL_MEMBER_FN(target, Activate)(player, 0, 0, 1);
                return;
            }
            _MESSAGE("Click: %08X is %.0f units away (reach %.0f): walking there first",
                     target->refID, dist, GetConfig().activateReach);
            const float p[3] = { target->posX, target->posY, target->posZ };
            move::Start(p, target);
            return;
        }
        if (g_hoverHit)
        {
            for (int i = 0; i < 3; ++i) g_clickPoint[i] = g_hoverPoint[i];
            g_clickPointValid = true;
            _MESSAGE("Click: point (%.0f, %.0f, %.0f)%s", g_clickPoint[0], g_clickPoint[1], g_clickPoint[2],
                     target ? " on a static" : " on ground");
            move::Start(g_clickPoint);
        }
    }

    bool LastClickPoint(float out[3])
    {
        if (!g_clickPointValid)
            return false;
        for (int i = 0; i < 3; ++i) out[i] = g_clickPoint[i];
        return true;
    }

    void Hide()
    {
        g_hovered = nullptr;
        g_hoverHit = false;
        SetAttackKeyDisabled(false);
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
