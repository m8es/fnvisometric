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

namespace fnviso::attack
{
    bool Install();                 // plugin load: projectile aim hook
    void Update();                  // main loop, every frame
    bool Start(Actor* target);      // player attacks target; false if refused (logged)
    void Cancel(const char* why);
    bool Busy();                    // player attack in progress
    bool HeadingOverride(float& heading);

    int HitChance(Actor* attacker, Actor* target);   // percent, Fallout-style
    void TestForceChance(int pct);  // AutoTest: next rolls use pct (-1 = normal)
    float CostFor(Actor* actor);    // AP one attack costs this actor
    bool IsAttacking(Actor* actor); // Actor::IsAttacking (attack animation running)
}
