#pragma once
// M3: attacks in turn-based combat.
// - Melee: the same to-hit roll; a lost roll swings at nothing (Actor::FindMeleeTarget hook).
// - Player: left-click a combatant on your turn. The player turns to face it
//   and attacks with the equipped weapon (the game's own attack, animation,
//   ammo and damage). Ranged shots are aimed at the target's body by
//   steering the projectile at launch; the game's weapon spread (skill,
//   condition, crouch) still applies, so misses happen the Fallout way.
// - Everyone: AP cost of an attack is the game's VATS cost for the weapon
//   (ActionPoints::GetWeaponAttackActionPoints), so perks that change VATS
//   costs apply.

class Actor;
class TESObjectREFR;

namespace fnviso::attack
{
    bool Install();                 // plugin load: projectile aim hook
    void Update();                  // main loop, every frame
    bool Start(Actor* target);      // player attacks target; false if refused (logged)
    // Out of combat: shoot (or swing) at a world point, e.g. a bottle on a fence. No to-hit roll;
    // the weapon's own spread applies. ref is what was clicked (for the log), may be null.
    bool StartAtPoint(const float point[3], TESObjectREFR* ref);
    void Cancel(const char* why);
    bool Busy();                    // player attack in progress
    bool HeadingOverride(float& heading);

    int HitChance(Actor* attacker, Actor* target);   // percent, Fallout-style
    void TestForceChance(int pct);  // AutoTest: next rolls use pct (-1 = normal)

    // Aimed shots (Fallout 2 called shots). Body parts of a target, their to-hit
    // modifier and the skeleton node a ranged shot is steered at.
    constexpr int kParts = 6;
    const char* PartName(int part);             // "Head", "Torso", ...
    int PartModifier(int part);                 // added to the hit chance (e.g. -40 head)
    bool PartAvailable(Actor* target, int part);// the target's skeleton has this part
    constexpr float kAimedCostMult = 1.25f;     // an aimed attack costs 25% more AP
    int AimedChance(Actor* attacker, Actor* target, int part);
    bool StartAimed(Actor* target, int part);
    bool StartImpl(Actor* target);              // internal: Start/StartAimed body   // like Start, aimed at a body part
    float ChargeFor(Actor* actor);              // AP to charge for the attack now starting (aimed costs more)
    float CostFor(Actor* actor);    // AP one attack costs this actor
    bool IsAttacking(Actor* actor); // Actor::IsAttacking (attack animation running)
}
