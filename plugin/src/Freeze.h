#pragma once
// Per-actor time stop for turn-based combat. Hooks the actor's per-frame
// update, movement and animation; a frozen actor simply skips them, so its
// AI, combat state and animation pick up exactly where they stopped when it
// is released (unlike SetRestrained, which resets the AI).

class Actor;

namespace fnviso::freeze
{
    bool Install();               // at plugin load; false if any hook was refused
    bool Available();
    void Set(Actor* actor, bool frozen);
    bool IsFrozen(Actor* actor);
    void ReleaseAll();
    void PinFrozen();             // every frame: hold frozen actors where they were frozen
}
