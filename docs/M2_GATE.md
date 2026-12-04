# M2 go/no-go: can we make New Vegas combat turn-based?

**Result: GO.** Tested unattended on Jeremy's PC (0.7.4-m2), Goodsprings, two spawned geckos plus settlers and a bighorner that joined the fight.

## What works

- **Turn order.** When anything targets the player, everyone nearby who is fighting anyone joins, settlers and wildlife included. Order follows Sequence (2 x Perception, as in Fallout 1/2). Late joiners go to the back; the dead drop out.
- **Real time stop per actor.** Off-turn actors skip `Actor::Update`, `UpdateMovement`, `UpdateAnimation` and `UpdateActorMover` (detours in `Freeze.cpp`). Their AI and combat state are kept, so they resume exactly where they stopped. Frozen frames are pixel-still.
- **NPCs act on their own turn only.** Gecko bites landed only during gecko turns (400 -> 370 -> 340 HP); the settler shot a gecko only during the settler's turn. No damage was taken during the player's turn.
- **Player turn.** AP = the Action Points stat. Walking by choice costs 1 AP per 64 units; being shoved costs nothing. Space ends the turn.
- **No crash, no hang, no measurable cost** from the per-actor hooks across a dozen runs.

## What we learned the hard way

- `SetRestrained` stops movement but also wipes the AI's intent; released actors stood around. Replaced by the update hooks.
- `DisablePlayerControls` with the movement flag makes the game's combat update skip every attack on the player (`Actor::UpdateCombat` checks PlayerCharacter+0x680 bit 1). On NPC turns we disable everything except movement and block the walk keys with xNVSE `DisableKey` instead.
- Disabling the POV control flips the player to first person, which the iso camera then draws as a stretched mesh. POV is left alone, and the camera re-forces third person every frame.

## Known issues (for M3)

- **One-off slide after freezing.** Some actors coast up to a few hundred units right after their turn ends (worst: a settler 1,400 units away). Near actors mostly stop dead. Likely Havok character-controller velocity or the middle-high process moving them outside the hooked functions.
- **NPC turns are time slices** (`fNpcTurnSeconds`, 4 s). A turn should end when the NPC has spent its AP: needs attack detection (M3).
- **Player attacks don't cost AP yet**, and left-click on an enemy doesn't attack yet (M3: weapon AP cost from VATS, hit chance from VATS math).
- No combat HUD yet: AP is only in the log.
