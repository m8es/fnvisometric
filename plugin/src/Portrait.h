#pragma once
// Animated portrait talking heads (Jeremy, 2026-12-04): for speakers that have a portrait set
// (Textures\FNVIsometric\Portraits\<Full_Name>\mouth0..5.dds + eyes.dds), the dialogue head
// window shows the painted portrait instead of the game's 3D head, the way Fallout 1/2 did:
// mouth frames swapped from the game's own lip-sync data (the speaker's live phoneme weights,
// so every voiced line syncs with no per-line work), random blinks and a slight breathing sway.
// The speaker's 3D is hidden while the portrait shows, so the live background stays behind her.

struct IDirect3DDevice9;

namespace fnviso::portrait
{
    void Update();                       // main loop, every frame (also in menu mode)
    void Draw(IDirect3DDevice9* dev);    // from IDirect3DDevice9::Present, before the head filter
    void OnReset();                      // before IDirect3DDevice9::Reset
    bool Showing();                      // a portrait is drawn this conversation (head filter stays off)
}
