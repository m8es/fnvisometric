# M1b research notes: cursor, picking, click-to-move

Working notes for the next part of Milestone 1. Addresses are Steam 1.4.0.525, from fnv_decomp.

## What M1a already gives us

- The world camera root is ours every frame (`PlayerCharacter::UpdateCamera` detour). The root uses the game's object
  frame: column 0 = right, 1 = forward, 2 = up. The NiCamera child turns that into camera space.
- The HUD reticle is hidden through `HUDMainMenu` tile slot 65 (`ReticleCenter`, tiles array at +0x28).
- The player faces the camera yaw, so WASD is screen-relative.

## Leads for the mouse cursor

- `InterfaceManager::GetCursorX/Y`, `SetCursorPos`, `GetMouseVisible`, `SetCursorAlpha` exist (names from the PDBs).
  The gameplay cursor is hidden and mouse deltas drive look. Plan: keep look disabled in iso view, accumulate mouse
  deltas into our own cursor position and draw it with the existing menu cursor tile, or our own HUD tile.

## Leads for picking under the cursor

- The activation pick runs once a frame from the AI task manager: `Interface::SetPickDistance(iActivatePickLength)`
  (0x007034c0) calls an InterfaceManager member at 0x00984f60 (the decomp's name at that address is an identical-code
  fold, so the real body still has to be found). It casts from the camera along its forward axis, which in iso view
  points at the player.
- Option A: during that pick only, swap the camera root to a ray through the cursor, then restore it. Activation,
  the "E) Talk" prompt and the HUD target name would then follow the mouse for free.
- Option B: our own ray cast with `NiPick::PickObjects` (0x00e98e20) against the cell's scene graph.

## Leads for click-to-move

- `PlayerCharacter::SetUnderAIControl(bool)` at 0x0093a5f0 (PDB name SetAIControlledToPosition) hands the player to
  the AI. With a travel package targeting a marker that we move to the clicked point (`AddScriptPackage`), the
  game's own pathing walks the player there, doors included.
- `PlayerCharacter::BuildPathToTarget` (0x00952d60) builds a navmesh path from the player to a ref. It is useful
  for previewing the path line and its AP cost in combat.
- The ESP needs: a persistent XMarker for the travel target and a travel package. Built in the GECK on the PC.
