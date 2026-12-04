#pragma once
// M2 prototype: turn-based combat by time slices.
// When the player enters combat, every combatant is frozen (SetRestrained)
// except the one whose turn it is. Order follows Sequence (2 x Perception,
// as in Fallout 1/2). The player's turn lasts until their AP is spent (moving
// costs AP) or they end it; an NPC turn runs the game's own AI for a short
// slice. This is the go/no-go test for "can we freeze and release actors
// cleanly"; attacks costing AP and the combat HUD come in M3.

class Actor;

namespace fnviso::turns
{
    void Update();            // main loop, every frame
    void Reset();             // game loaded / view off: release everyone
    bool InCombat();
    bool IsPlayerTurn();
    float PlayerAP();         // AP left this turn (combat only)
    void EndPlayerTurn();     // hotkey / AutoTest
    void LogState(const char* tag);
}
