#pragma once
// Picking under a screen point in the isometric view. Casts the camera ray
// through the scene graph with Gamebryo's NiPick, the same path the console
// uses for click-to-select, so it works at any distance from the player.

#include <vector>

class TESObjectREFR;

namespace fnviso::picking
{
    struct Hit
    {
        TESObjectREFR* ref = nullptr; // first non-player reference along the ray
        float distance = 0.0f;        // game units from the camera
        float point[3] = {};          // world intersection point
        bool ground = false;          // true if point came from terrain only (no ref)
        float groundDistance = -1.0f; // terrain hit distance, -1 if none (diagnostics)
    };

    // sx, sy in [0,1], (0,0) = top-left of the screen.
    // Returns true if anything (ref or terrain) was hit.
    bool PickAt(float sx, float sy, Hit& out);

    // Old path through ViewCaster::FindActivateREFR; kept for comparison logs.
    TESObjectREFR* PickActivateCaster(float sx, float sy, float maxDistance);

    // Short description for logs.
    void Describe(const Hit& hit, char* buf, unsigned size);

    struct RayHit
    {
        void* object;          // NiAVObject leaf that was hit
        TESObjectREFR* ref;    // owning reference, may be null
        float distance;
    };
    // Every object hit along a ray up to maxDist, near to far, including
    // app-culled ones (so hidden occluders keep reporting).
    void RayHits(const float o[3], const float d[3], float maxDist, std::vector<RayHit>& out);
}
