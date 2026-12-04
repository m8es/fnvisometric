#pragma once
// Unattended in-game test run, driven from xNVSE's main-loop message.
// Off unless [AutoTest] bEnabled=1 in FNVIsometric.ini. It loads a named save,
// walks the camera through rotate/zoom/toggle, saves a screenshot after each
// step with the game's own screenshot function, logs the result, and quits
// without saving. Needs bAllowScreenShot=1 in Fallout.ini [Display].

struct NVSEConsoleInterface;

namespace fnviso::autotest
{
    void Init(NVSEConsoleInterface* console);
    void OnMainLoop();       // every frame
    void OnGameLoaded();     // after PostLoadGame
    // Runs one console line through xNVSE (also used outside tests). Logs it.
    void RunConsoleLine(const char* line);
}
