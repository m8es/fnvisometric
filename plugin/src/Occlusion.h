#pragma once
// Keeps the player visible from the isometric camera:
//  - Roof cut (interiors): hides geometry whose bounds sit wholly above the
//    player's head, so ceilings and upper floors don't block the view.
//  - Occluder cut: hides geometry pieces on the camera-to-player line.
// Works per geometry leaf with the scene graph's app-culled flag, never on
// forms or saves, and restores everything when the view is switched off.

namespace fnviso::occlusion
{
    void Update();     // every frame from the main loop while the iso view is on
    void RestoreAll(); // view off, game loaded, etc.
    void SetSuspended(bool suspended); // temporarily off (AutoTest comparisons)
}
