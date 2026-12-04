#pragma once
// Fallout 2 style aimed shots in iso combat. On your turn, V or right-click on an
// enemy opens a panel of body parts with their hit chance and AP cost; clicking
// one attacks that part (ranged shots are steered at that part of the skeleton).
// The game's own VATS key and right mouse are held off during iso combat.
class Actor;

namespace fnviso::aimed
{
    void Update();                           // main loop while the iso view is on
    bool Open(Actor* target);                // false if not possible now (logged)
    void Close(const char* why);
    void Release();                          // iso view off: close and give V / right mouse back
    bool IsOpen();
    bool OnClick(float sx, float sy);        // left click; true if the panel took it
    void TestClickPart(int part);            // AutoTest: click a row
}
