# Design summary

The full design lives in the [Claude Doc](https://claude.ai/artifact/QPqs4e5uTWkZS34N189RBY). Decisions made so far:

- **Every fight is turn-based**, with no real-time toggle (Jeremy, 2026-12-04).
- **Moving costs AP in combat** and is free outside combat (Jeremy, 2026-12-04).
- Exploration stays real time, with click-to-move.
- AP pool = the game's Action Points value; attack cost = the weapon's VATS AP cost.
- Hit chance and called shots reuse the VATS math and limb list.
- Talking heads are live renders of each NPC's head through the character-creation render-to-texture path.
- The interface copies the FO1/FO2 layout with **new art only**; no Interplay or Bethesda art is shipped.

## Parts

| Part | Built with | Lives in |
| --- | --- | --- |
| Camera, picking, click-to-move, turn manager, AP and hit chance, talking-head render, HUD widgets | xNVSE plugin, C++ | `plugin/` |
| Settings menu, start-up scripts, perk and stat rebalance, per-cell roof lists | ESP and GECK scripts | `esp/` |
| HUD bar, character sheet, inventory, Pip-Boy, dialogue and combat panels | UI XML and DDS textures | `ui/menus/` |

## Requested features (Jeremy, 2026-12-04)

| Feature | Plan | Risk |
| --- | --- | --- |
| Mouse-wheel zoom | Done in 0.12.9: the wheel zooms the iso camera (InterfaceManager wheel delta), alongside = and - | Low |
| WASD movement alongside click-to-move | Already in since M1: W A S D move in screen directions, and a click-to-move is cancelled by WASD | Done |
| Seamless interiors with animated doors | Click a door: the door's open animation plays (doors that have one), the screen holds the last exterior frame while the interior loads behind a very short fade, and the camera lands at the same angle inside. True no-load streaming is not possible: interiors are separate cells the engine loads on demand. Drawing the exterior around interiors would need hand-placed exterior backdrops per building (LOD or a render-to-texture panorama), so it is planned as a per-location polish pass for the big towns first | High |
| Fallout 1/2-style overworld travel map | A new full-screen map menu (own art, drawn over the game's world map texture at runtime, which is not shipped) with a party marker that walks across it along the route, a travel clock, then the game's own fast travel to the chosen location. Only discovered map markers are selectable, exactly as vanilla. Random encounters on the way are a possible later addition | Medium |
