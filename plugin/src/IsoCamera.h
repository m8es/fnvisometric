#pragma once
// Milestone 1: the isometric camera rig.
// Hooks PlayerCharacter::UpdateCamera. The game computes its normal
// third-person camera first (so audio, LOD and grass stay correct around the
// player), then we move the world camera root to a fixed-pitch orbit above
// the player and look down at them.

namespace fnviso::camera
{
    bool Install();          // called once from NVSEPlugin_Load
    void OnGameLoaded();     // after a save loads or a new game starts
    bool IsActive();
    void SetActive(bool on);
    void RotateSteps(int steps);   // +1 = 45 degrees clockwise
    void ZoomSteps(int steps);     // +1 = one zoom step closer
}
