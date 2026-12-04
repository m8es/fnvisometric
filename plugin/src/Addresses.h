#pragma once
// Engine addresses for Fallout: New Vegas, Steam 1.4.0.525 ONLY.
// Source: momusdigital/fnv_decomp (byte-matching decompilation), names from the
// Xbox 360 development PDBs. Each entry gives the decomp file it was read from.
// M1 hooks PlayerCharacter_UpdateCamera; the rest are used by later milestones.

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
    // PlayerCharacter::SetFirstPerson(bool abFirst). src/fallout/ai/playercharacter.cpp
    constexpr std::uintptr_t PlayerCharacter_SetFirstPerson    = 0x00950110;
    // Main::GetWorldSceneGraph() returns this global. src/fallout_shared/tes.cpp
    constexpr std::uintptr_t g_WorldSceneGraph                 = 0x011DEB7C;
    // BSSceneGraph::GetCameraRoot (__fastcall, child 0 of the scene graph).
    // src/fallout_shared/tesobjectcell.cpp
    constexpr std::uintptr_t BSSceneGraph_GetCameraRoot        = 0x00558310;
    // NiAVObject::Update(NiUpdateData&). src/gamebryo2.2/corelibs/nimain/niavobject.cpp
    constexpr std::uintptr_t NiAVObject_Update                 = 0x00A59C90;

    // MobileObject::SetHeading(float radians), vtable slot. src/fallout/ai/mobileobject.cpp
    constexpr std::uintptr_t MobileObject_SetHeading           = 0x00931B60;

    // --- Picking / mouse (M1) ---------------------------------------------
    // ViewCaster::FindActivateREFR(const NiPoint3* origin, const NiPoint3* dir, float dist,
    //                              float* outDist, bool* outFuzzy). The game's activation caster.
    // src/havok/unplaced/viewcaster_o2_variant_od_oy_noo2_variant.cpp
    constexpr std::uintptr_t ViewCaster_FindActivateREFR       = 0x00631D60;
    // NiPick::PickObjects. src/gamebryo2.2/corelibs/nicollision/nipick.cpp
    constexpr std::uintptr_t NiPick_PickObjects                = 0x00E98E20;
    // NiPick::NiPick(uiResultsInitialSize, uiResultsGrowBy), thiscall. Object size 0x34.
    constexpr std::uintptr_t NiPick_Ctor                       = 0x00E98F20;
    // NiPick::~NiPick, thiscall.
    constexpr std::uintptr_t NiPick_Dtor                       = 0x00E98FA0;
    // TESObjectREFR::FindReferenceFor3D(NiAVObject*), cdecl.
    constexpr std::uintptr_t TESObjectREFR_FindReferenceFor3D  = 0x0056F930;
    // TES* g_TES. TES+0xC = pObjRoot, TES+0x10 = land root (console pick uses +0xC).
    // NiCamera::ViewPointToRay(float vx, float vy, NiPoint3& origin, NiPoint3& dir), thiscall.
    constexpr std::uintptr_t NiCamera_ViewPointToRay           = 0x00A703A0;
    // TES::GetLandHeight(const NiPoint3& pos, float& outZ) -> bool, thiscall on g_TES.
    // (decomp labels 0x004572E0 PickWorldDistance; the debug PDB links it to GetLandHeight
    // and the body is the cell lookup + TESObjectLAND height query.)
    constexpr std::uintptr_t TES_GetLandHeight                 = 0x004572E0;
    // InterfaceManager cursor. Fields: +0x0C menu mode (1 = gameplay, 2 = menu),
    // +0x28 cursor Tile*, +0x38/+0x40 cursor position in real screen pixels.
    constexpr std::uintptr_t InterfaceManager_UpdateCursor      = 0x007118D0; // thiscall
    constexpr std::uintptr_t InterfaceManager_SetCursorPos      = 0x007151B0; // thiscall (float x01, float y01)
    constexpr std::uintptr_t InterfaceManager_GetRealScreenWidth  = 0x00706E50; // cdecl float()
    constexpr std::uintptr_t InterfaceManager_GetRealScreenHeight = 0x00706E20; // cdecl float()
    constexpr std::uintptr_t g_TES                             = 0x011DEA10;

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

    // --- UI ----------------------------------------------------------------
    // Tile::SetFloat(UInt32 valueID, float, bool propagate). xNVSE GameTiles.h
    constexpr std::uintptr_t Tile_SetFloat                     = 0x00A012D0;

    // --- Tools -----------------------------------------------------------
    // SaveScreenshot(const char* path), cdecl. Writes a .bmp of the back buffer.
    // src/staging/blk_00860000_od.cpp. Needs bAllowScreenShot=1 and no MSAA.
    constexpr std::uintptr_t SaveScreenshot                    = 0x00878860;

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
