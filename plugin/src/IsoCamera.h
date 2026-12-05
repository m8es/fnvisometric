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
    void EnforceFarPlane();  // far clip reaches past the player from the rig (rig hook and main loop)
    void UpdateFov();        // main loop, every frame: iso FOV in the iso view, the player's own otherwise
    bool InDialogue();          // a conversation has the camera (DialogMenu open)
    void SetActive(bool on);
    void RotateSteps(int steps);   // +1 = 45 degrees clockwise
    void ZoomSteps(int steps);     // +1 = one zoom step closer

    // World-space ray through a screen point. sx, sy in [0,1], (0,0) = top-left.
    // Valid only while the iso view is active (uses the last rig transform).
    bool ScreenRay(float sx, float sy, float origin[3], float dir[3]);
    // Same ray built from our stored rig basis (diagnostics).
    bool RigRay(float sx, float sy, float origin[3], float dir[3]);
    // World camera frustum: left, right, top, bottom, near, far.
    bool GetFrustum(float out[6]);
    // Camera world position this frame (false before the first rig update).
    bool RigPosition(float out[3]);
    // Distance from the camera to the player this frame (0 when the iso view is off).
    float RigDistance();
}
