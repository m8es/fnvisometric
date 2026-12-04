#pragma once
// Interior fog vs. the far-back iso camera. Interior cells fog (and clip) from a few thousand
// units out, measured from the camera. The iso camera sits ~5000 units from the player, so
// indoors the whole room drowned in fog colour (Doc Mitchell's house went solid yellow).
// While the iso view is on, the current interior cell's fog near/far and clip distance are
// pushed out by the camera distance; the cell's own values come back when the player leaves.
namespace fnviso::interiorfog
{
    void Update();   // main loop, every frame
}
