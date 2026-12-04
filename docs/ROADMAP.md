# Roadmap

Jeremy's road map for the mod (2026-12-04). Each phase builds on the one before it. The milestones (M0 to M10) in the README are the building blocks under phases 1 and 2.

| # | Phase | What it means | Status |
| --- | --- | --- | --- |
| 1 | Proof of concept | Every core system works end to end in a real playthrough: iso camera, click-to-move, turn-based combat, talking heads, travel map, character sheet. The proof is a fully completable Goodsprings tutorial (Doc Mitchell through Back in the Saddle and Ghost Town Gunfight) in the iso view. | **In progress.** M0 to M4 done; M6 travel map with fog in testing; character sheet (M10) working; the Goodsprings tutorial is being run through by AutoTest (bottles, campfire crafting, dynamite, the gecko fight). |
| 2 | UI makeover | Interface closer to Fallout 1 and 2 with a modern touch, all new art (no Interplay or Bethesda art shipped): bottom bar, character sheet, inventory, Pip-Boy, dialogue, barter, loot, travel map art, called-shot panel. | Started: bottom bar (M5), travel map, character sheet layout. Character sheet look is on hold until the UI choices are made. |
| 1b | **Balance (near the top of the list)** | The tutorial build must feel fair in turn-based play: damage per turn on both sides, hit chances, AP costs, how many attacks an NPC gets per turn, explosives. Balance is then carried into phase 3 for the rest of the game. | **In progress.** Each hit on the player is now logged with who dealt it, to find why geckos hit for 30 to 180 a turn. |
| 3 | Stable, reliable mechanics | No hiccups: no stuck turns, idle NPCs, wrong messages, crashes, or input getting lost; every combat edge case (death, fleeing, companions, explosives, ranged and melee, aimed shots) behaves. Automated test runs cover each one. | Groundwork: AutoTest covers combat, explosives, menus and travel; issues found are fixed as they come up. |
| 4 | Quest compatibility | Make sure no quest breaks because of iso view, turn-based combat or the travel map. Where one does, change the quest handling or the mechanic so it works (scripted scenes, timed events, escort and follow quests, VATS-dependent steps, forced first-person moments, arena fights, Hoover Dam battle). | Not started. Plan: a quest-by-quest audit list, AutoTest scripts for the risky ones, patches in the ESP. |
| 5 | Polish and refining | Feel, balance (AP costs, hit chances, damage per turn), animation timing, camera, sounds, performance, settings menu. | Not started (small polish happens along the way). |
| 6 | TTW integration | Tale of Two Wastelands support: everything above for the Fallout 3 side (Capital Wasteland travel map, FO3 quests audit, FO3 interiors and roofs). | Not started. |
| 7 | Quest mods and overhauls | Compatibility patches for the big quest mods and overhauls. | Not started. |
| 8 | Patches on request | General patches for other mods as users request them. | Not started. |

## Phase 1 open items

- Dynamite thrown in iso lands on the point and goes off (throw speed calibration in testing).
- Balance the tutorial build (Jeremy: near the top of the list): gecko damage per turn is far too high (30 to 180), the player's unarmed hits are weak (4 HP at 43%).
- After the tutorial build is complete: decide the UI look together (phase 2).
- Tag skills on a fresh new game (character sheet).
- Ghost Town Gunfight: turn-based fight with many townsfolk allies.
- Merge the m9-fog branch once stable.
