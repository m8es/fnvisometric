#pragma once
// Fallout 1/2 style overworld travel map. M (or the bar's MAP key) opens a full-screen map of
// the current world with every discovered location on it; clicking one you have visited walks
// the party marker across the map, then hands over to the game's own fast travel (time passes,
// the same rules and refusals as the Pip-Boy map).

namespace fnviso::travelmap
{
    void Update();                       // main loop while the iso view is on
    bool Open();                         // false if not possible now (logged)
    void Close(const char* why);
    void Release();                      // iso view off
    void OnGameLoaded();                 // a save loaded: forget any journey (its state was never saved)
    bool IsOpen();
    bool OnClick(float sx, float sy);    // left click; true if the map took it

    // AutoTest helpers.
    int  TestPickDestination();          // index of a travelable marker away from the player, -1 if none
    bool TestMarkerScreenPos(int index, float& sx, float& sy);
    const char* TestMarkerName(int index);
    bool Walking();
    bool MenuPaused();   // a game-pausing menu (message box, level up, Pip-Boy...) is open
}
