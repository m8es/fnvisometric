#pragma once
// Engine addresses for Fallout: New Vegas, Steam 1.4.0.525 ONLY.
// Source: momusdigital/fnv_decomp (byte-matching decompilation), names from the
// Xbox 360 development PDBs. Each entry gives the decomp file it was read from.
// Nothing here is hooked yet in M0; the camera milestone (M1) starts using them.

#include <cstdint>

namespace fnviso::addr
{
    // --- Camera (M1) -------------------------------------------------------
    // PlayerCharacter::UpdateCamera(bool abForce, bool skip)
    // src/fallout/ai/playercharacter.cpp. Computes 1st/3rd person and VATS camera.
    constexpr std::uintptr_t PlayerCharacter_UpdateCamera      = 0x0094AE40;
    // PlayerCharacter::UpdateChaseCamera. src/fallout/ai/playercharacter_gf_variant.cpp
    // Pulls the 3rd-person camera in on collision; bypassed by the iso rig.
    constexpr std::uintptr_t PlayerCharacter_UpdateChaseCamera = 0x0094A0C0;

    // --- Picking / mouse (M1) ---------------------------------------------
    // NiPick::PickObjects. src/gamebryo2.2/corelibs/nicollision/nipick.cpp
    constexpr std::uintptr_t NiPick_PickObjects                = 0x00E98E20;

    // --- Turn-based combat (M2/M3) ----------------------------------------
    // Actor::StartCombat. src/fallout/ai/actor.cpp
    constexpr std::uintptr_t Actor_StartCombat                 = 0x0089FCF0;
    // Actor::SetRestrained. src/fallout/ai/actor.cpp (freeze fallback)
    constexpr std::uintptr_t Actor_SetRestrained               = 0x008ACE50;
    // BSTimer / global time multiplier setter. src/bscore/bstimer.cpp
    constexpr std::uintptr_t BSTimer_SetGlobalTimeMultiplier   = 0x00AA4DB0;
    // VATSMenu::DoClick / UpdateChanceToHit / GetTargetPart / SetLimb
    // src/fallout/interface/menus/vatsmenu.cpp
    constexpr std::uintptr_t VATSMenu_DoClick                  = 0x007EECB0;
    constexpr std::uintptr_t VATSMenu_UpdateChanceToHit        = 0x007F07A0;
    constexpr std::uintptr_t VATSMenu_GetTargetPart            = 0x007F3CF0;
    constexpr std::uintptr_t VATSMenu_SetLimb                  = 0x007F3B40;

    // --- Dialogue (M4) ------------------------------------------------------
    // DialogMenu::Create / DoIdle / Close. src/fallout/interface/menus/dialogmenu.cpp
    constexpr std::uintptr_t DialogMenu_Create                 = 0x00761A20;
    constexpr std::uintptr_t DialogMenu_DoIdle                 = 0x00762950;
    constexpr std::uintptr_t DialogMenu_Close                  = 0x00762160;
    // MenuTopicManager::GetCurrentTopic. src/fallout/dialogue/menutopic.cpp
    constexpr std::uintptr_t MenuTopicManager_GetCurrentTopic  = 0x0083E4C0;
    // Render-to-texture path used by character creation (talking-head renders)
    // src/fallout/interface/forenderedmenu.cpp / forenderedmenuracesex.cpp
    constexpr std::uintptr_t FORenderedMenu_OnMenuOpen         = 0x007FC150;
    constexpr std::uintptr_t FORenderedMenuRaceSex_InitLight   = 0x007FE560;
}
