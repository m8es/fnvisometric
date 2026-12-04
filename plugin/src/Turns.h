#pragma once
// Turn-based combat (M2 freeze + M3 AP economy).
// When the player enters combat, every combatant is frozen
// except the one whose turn it is (freeze hooks). Order follows Sequence (2 x Perception,
// as in Fallout 1/2). The player's turn lasts until their AP is spent (moving
// costs AP) or they end it; an NPC turn runs the game's own AI for its
// turn until it runs out of AP, cannot afford another attack, or idles.
// Attacks cost the weapon's VATS AP for everyone (see Attack.h).

class Actor;
class TESObjectREFR;

namespace fnviso::turns
{
    void Update();            // main loop, every frame
    void Reset();             // game loaded / view off: release everyone
    bool InCombat();
    bool IsPlayerTurn();
    float PlayerAP();         // AP left this turn (combat only)
    void EndPlayerTurn();     // hotkey / AutoTest
    Actor* CombatantFor(TESObjectREFR* ref);   // ref if it is a non-player combatant
    bool PlayerAttack(Actor* target, int part = -1);   // checks AP, then attack::Start / StartAimed (part >= 0)
    Actor* NearestCombatant();
    void DebugHover(Actor* a);                 // AutoTest: show the target line for a for 3 s                 // closest non-player combatant (AutoTest)
    int Combatants(Actor** out, int max);      // non-player combatants this fight
    void LogState(const char* tag);
}
