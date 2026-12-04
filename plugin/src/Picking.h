#pragma once
// Picking under a screen point in the isometric view, using the game's own
// activation caster (ViewCaster::FindActivateREFR), so the result is exactly
// what the game would treat as "the thing you are pointing at".

class TESObjectREFR;

namespace fnviso::picking
{
    struct Hit
    {
        TESObjectREFR* ref = nullptr;
        float distance = 0.0f;       // game units from the camera
        float point[3] = {};         // world point along the ray at that distance
    };

    // sx, sy in [0,1], (0,0) = top-left of the screen.
    bool PickAt(float sx, float sy, Hit& out, float maxDistance = 8000.0f);

    // Short description for logs: "FormID name (type)".
    void Describe(const Hit& hit, char* buf, unsigned size);
}
