#pragma once
// M10: Fallout 1/2 style one-page character sheet. When Doc Mitchell's Vit-o-matic opens the
// game's SPECIAL machine, the sheet takes its place: SPECIAL, three tag skills and up to two
// traits on one page, with derived stats. The game's later tag-skill and trait screens of the
// same character creation are then skipped (their choices are already made).
// Menus\FNVIsometric\char_sheet.xml (tools/gen_char_sheet.py), injected into HUDMainMenu.

namespace fnviso::charsheet
{
    void Update();                       // main loop, every frame
    bool IsOpen();
    bool OnClick(float sx, float sy);    // left click at cursor (0..1 screen space); true if taken
    void OnGameLoaded();                 // new game or load: forget this session's choices
    void Background();                   // main loop, camera on or off: Doc's hand-off and rescue

    // AutoTest
    bool TestOpen();                     // open the sheet directly (as the Vit-o-matic would)
    void TestSpecial(int i, bool plus);
    void TestTag(int skill);
    void TestTrait(int i);
    bool TestDone();
    int TestTraitCount();
    void TestLog(const char* when);
}
