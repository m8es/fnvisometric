#pragma once
// Interior fog vs. the far-back iso camera. Interior cells fog (and clip) from a few thousand
// units out, measured from the camera. The iso camera sits ~5000 units from the player, so
// indoors the whole room drowned in fog colour (Doc Mitchell's house went solid yellow).
// While the iso view is on, the current interior cell's fog near/far and clip distance are
// pushed out by the camera distance; the cell's own values come back when the player leaves.
namespace fnviso::interiorfog
{
    void Update();   // main loop, every frame
    // Shader constants on their way to the GPU: fog parameters built from this cell's fog are
    // swapped for the pushed-out ones. Returns data, or scratch (count*4 floats, count <= 256)
    // holding the patched copy.
    // Black void: true while it applies, with the room's fog colour as a D3DCOLOR (alpha ignored),
    // the colour the game clears the screen to indoors.
    bool VoidColour(unsigned long& fogColour);
    const float* PatchConstants(bool pixel, unsigned start, const float* data, unsigned count, float* scratch);
}
