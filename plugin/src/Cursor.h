#pragma once
// Gameplay mouse cursor for the isometric view. Reuses the game's own menu
// cursor tile and its mouse handling (InterfaceManager::UpdateCursor), and
// keeps track of what is under it.

class TESObjectREFR;

namespace fnviso::cursor
{
    // Called once per frame from the camera hook while the iso view is on.
    void Update();
    // Hide the cursor again (iso view switched off).
    void Hide();

    // Cursor position in [0,1] screen space. False if unknown.
    bool GetPos(float& sx, float& sy);
    // Move the cursor (used by AutoTest).
    void SetPos(float sx, float sy);

    // Reference under the cursor last frame (non-player, interactive or not).
    TESObjectREFR* Hovered();
    // World point under the cursor last frame; false if nothing was hit.
    bool HoverPoint(float out[3]);

    // True if left-clicking this reference should interact with it.
    bool IsInteractive(TESObjectREFR* ref);

    // Act on a left click at the cursor (also called by AutoTest).
    // Interactive target in reach -> activate it as the player.
    // Otherwise remembers the clicked world point (click-to-move target).
    void Click();
    // A small thing worth shooting at (bottle, can, target): shootable type, under 80 units tall.
    // The hover label offers it, right-click shoots it, and a shot at one always counts.
    bool IsTarget(TESObjectREFR* ref);
    // Where a free shot at ref goes (AutoTest uses the same aim). False if nothing to aim at.
    bool ShotPoint(TESObjectREFR* ref, float out[3]);
    // Let the game see left mouse (attack) while we press it for the player.
    void PassAttackKey(bool pass);

    // Last clicked ground/static point, for click-to-move. False if none.
    bool LastClickPoint(float out[3]);
}
