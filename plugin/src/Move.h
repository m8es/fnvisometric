#pragma once
// Click-to-move, first pass. Steers the player toward a clicked point by
// facing it and holding the player's own Forward key (through xNVSE's input
// hook), so the game's movement, animation and collision do the rest.
// No pathfinding yet: it stops when it arrives, when the player gets stuck,
// or when WASD is pressed. Outside combat only; moving in combat will cost AP.

class TESObjectREFR;

namespace fnviso::move
{
    // Walk to a world point. If target is set, activate it on arrival.
    void Start(const float point[3], TESObjectREFR* target = nullptr);
    void Stop(const char* reason);
    void Update();               // every frame from the main loop
    bool IsMoving();
    // Heading the camera hook should apply while moving (radians).
    bool HeadingOverride(float& heading);
}
