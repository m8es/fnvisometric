# FNV Isometric: playtest guide (early alpha)

This build turns New Vegas into an isometric, turn-based game. It is an early alpha: expect rough
edges, and play on a new save or a backed-up one.

## Starting

1. Start the game from MO2 with the NVSE shortcut, as usual.
2. Load a save, or start a new game. On a new game the isometric view comes on when you get up
   from Doc Mitchell's bed after making your character. F10 turns it off and on again.
3. The console (~) shows "FNV Isometric <version> loaded" when the plugin is running.

## Controls

| Key | Action |
| --- | --- |
| F10 | Isometric view on or off |
| [ and ] | Rotate the view 45 degrees |
| Mouse wheel, = and - | Zoom in and out |
| Left click | Walk there; on a person, door or item: talk, open, pick up |
| W A S D | Walk, relative to the screen |
| Left click on an enemy (combat) | Attack (the odds show when you hover) |
| V or right-click on an enemy (combat) | Aimed shot: pick head, torso, arms or legs |
| Space, or END TURN on the bar | End your turn |
| Right-click on a bottle or can (weapon drawn, out of combat) | Shoot it (left-click works too) |
| M | Travel map |
| Tab, or PIP-BOY on the bar | Pip-Boy |

## What to try

- **Combat.** Every fight is turn-based. Moving costs AP in combat and is free outside it.
  The bottom bar shows the log, HP, AP and your weapon.
- **Aimed shots.** On your turn, V or right-click an enemy, then pick a body part. Aimed shots
  cost more AP (25% more).
- **Dialogue.** Talking to someone switches to a framed talking head, Fallout style.
- **Travel map.** Press M outside combat. Visited places are bright, places you only know about
  are dim. Click a bright one: your marker walks the roads to it while the clock runs, then you
  are there, with no loading screen. Destinations inside walled cities (the Strip, Freeside)
  finish with the game's normal fast travel for the last step.

- **Back in the Saddle.** With your weapon drawn, hover one of Sunny's bottles: its name shows
  above the bottom bar. Right-click (or left-click) to shoot it. A shot always counts for the
  quest, and the bottle gets knocked off the fence.
- **Fog of war.** The travel map is dark where you haven't been, and clears as you explore.
- **Goal for this build:** the Goodsprings tutorial quests, from Doc Mitchell's house to
  Ghost Town Gunfight or Run Goodsprings Run.

## Known rough edges

- If Sunny's bottles don't react, press F10, shoot them in the normal view, and press F10 again.
- Doors into interiors still show the normal loading screen (seamless interiors are a later milestone).
- VATS perks don't apply to aimed shots yet.
- The first trip out of Goodsprings shows the game's own "revise your character" prompt.
- If something misbehaves, F10 returns to the normal view.

## Reporting a problem

Say what you did and what happened, and send `FNVIsometric.log` (in the game folder, next to
`FalloutNV.exe`) and a screenshot if you can.
