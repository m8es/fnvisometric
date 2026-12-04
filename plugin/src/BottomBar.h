#pragma once
// M5 (interface): Fallout-style bottom bar in the iso view. A message log of
// what happens in combat (who attacks whom, hits, misses, damage, deaths,
// turns), the player's HP, AP as a row of pips, and the active weapon with its
// attack cost. Menus\FNVIsometric\bottom_bar.xml, injected into HUDMainMenu.

namespace fnviso::bar
{
    void Update();                          // main loop while the iso view is on
    void Hide();                            // iso view off
    void Log(const char* fmt, ...);         // one line in the message log (newest at the bottom)
    // Left click at cursor position (0..1 screen space). True if the bar took it
    // (a button, or anywhere on the bar: no walking to the ground under it).
    bool OnClick(float sx, float sy);
}
