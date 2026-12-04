# M3 notes: attacks and the AP economy (0.8.x)

Tested on the PC with AutoTest (Goodsprings, two geckos plus settlers).

## What works
- Left-click a combatant on your turn: the player faces it and attacks with the
  equipped weapon (draws it first; melee walks into range). Unarmed hits land
  (4 to 7 damage per punch on a gecko).
- Every attack costs the weapon's VATS AP (ActionPoints::GetWeaponAttackActionPoints
  0x0066DCE0, perks apply), charged when Actor::IsAttacking (0x00894900) rises.
- NPC turns end on AP: "can't afford another attack", "tried an attack with N AP",
  out of AP, or 3 s idle. fNpcTurnSeconds (12) is only a safety cap.
- The vanilla HUD AP bar shows combat AP: the player's ActionPoints value is kept
  equal to the turn's AP with Actor::DamageActorValue (vtable 0x3AC, sign
  self-calibrated = +1), empty on others' turns, restored when combat ends.
- Turn-order panel (Menus\FNVIsometric\combat_hud.xml, injected into HUDMainMenu
  with Tile::ReadFile 0x00A01B00): round, whose turn, player AP, every combatant's
  HP, numbered same-name foes, "(ally)" tags, active row marked and full opacity.

## Lessons
- An injected root rect ignores its own x/y; put offsets on the children.
- HUD text ignores red/green/blue set at runtime (system colour wins); use alpha.
- The first attack press of a player turn is usually dropped by the game; a
  second press 350 ms later lands. Cause unknown; two quick retries cover it.
- An NPC frozen mid-turn did not drift: the earlier "slide" was a logging artifact.

- Ranged (0.9.x, tested with a Hand Laser): player shots are steered at the
  target's body in Projectile::Launch. A Fallout-style roll decides hit or miss
  (skill + 30 - 4 per hex past 2 x PE hexes; melee skill + 20; 5..95). A miss
  is aimed wide and launched with abDoNoDamage (beams clipped targets anyway).
  Tested: hit rolls 18 damage, miss rolls 0.
- Hovering a combatant on your turn shows "Gecko: 51% to hit, 20 AP" under the panel.

- Click-to-move pathfinding (0.9.7): A* over the player's cell navmesh
  (TESObjectCELL+0x64 -> BSSimpleArray<NavMesh*>; NavMesh+0x2C verts, +0x3C tris,
  16-byte triangles with neighbour links), corridor string-pull. Off-mesh goals
  snap to the nearest triangle (400 units). Tested in the Prospector Saloon:
  3-waypoint dog-leg around an obstacle instead of walking into it.

## Open
- Pathing does not cross navmesh or cell borders yet (edges flagged as extra-info
  links are skipped), so a click in another cell or on an unlinked mesh walks to
  the nearest reachable point.
- Melee hits are still physical (no roll yet).
- Click-to-move still has no pathfinding.
