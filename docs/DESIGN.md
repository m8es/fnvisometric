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
