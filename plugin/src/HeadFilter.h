#pragma once
// Fallout 1/2 style look for the talking head (Jeremy, 2026-12-04): while a conversation
// is open, the head window (the game's live close-up inside our frame) is redrawn
// through a shader: chunky pixels, a limited colour palette with ordered dithering,
// a warm grade and darker edges, so the speaker reads like the old pre-rendered heads.
// All new code, no Fallout art. Only the rectangle inside the frame is touched.

namespace fnviso::headfilter
{
    bool Install();    // hooks IDirect3DDevice9::Present / Reset (call once at startup)
    bool Available();
    void Suspend(bool on);   // AutoTest: before/after screenshots
    void SuspendWorld(bool on);   // AutoTest: the iso view without the world grade
    // The iso view also gets a full-screen "pre-rendered" grade ([Look] in the ini).
}
