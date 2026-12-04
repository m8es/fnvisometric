#pragma once
// M4: Fallout-style talking head. While a conversation is open the game's own
// dialogue close-up (live, lip-synced face) is framed by a window from
// Menus\FNVIsometric\talking_head.xml, injected into DialogMenu.
namespace fnviso::talkinghead
{
    void Update();   // main loop, every frame (also in menu mode)
    bool IsFramed(); // a conversation is open and wears our frame (the head filter draws then)
}
