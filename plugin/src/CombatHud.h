#pragma once
// On-screen combat panel (Fallout 1/2 style): turn order with the active
// combatant marked, each one's health, and the player's AP. Built from
// Data\Menus\FNVIsometric\combat_hud.xml, injected into the HUD at runtime.

namespace fnviso::hud
{
    struct Row
    {
        const char* name;
        float hp, hpMax;
        bool active, player;
    };
    // Show the panel with these rows and a title line (e.g. "ROUND 2 - YOUR TURN  60/80 AP").
    void Show(const char* title, const Row* rows, int count);
    // Line under the rows for the hovered target (to-hit chance); null hides it.
    void SetTarget(const char* line);
    void Hide();
}
