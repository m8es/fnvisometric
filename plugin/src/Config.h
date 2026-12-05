#pragma once
// Settings read from Data\NVSE\Plugins\FNVIsometric.ini (shipped in the mod folder).

namespace fnviso
{
    struct Config
    {
        bool  cameraEnabledOnLoad = true;   // start in isometric view after loading a save
        float pitchDegrees        = 35.0f;  // angle below the horizon (35 = the pre-rendered Fallout look)
        float isoFov              = 20.0f;  // iso view field of view (degrees); small = near-orthographic, 0 = game's own
        // World look while the iso view is on (a full-screen grade, our own shader)
        bool  worldGrade          = false;
        float gradeSharpen        = 0.6f;   // fine detail ("crunchy" texture)
        float gradeClarity        = 0.35f;  // local contrast over a wider radius
        float gradeContrast       = 1.15f;
        float gradeSaturation     = 0.6f;   // 1 = unchanged
        float gradeCrush          = 0.04f;  // blacks below this go black
        float gradeWarmth         = 0.4f;   // warm highlights, cool shadows (0 = neutral)
        float gradeVignette       = 0.35f;
        int   gradeLevels         = 0;      // >1: cut each channel to this many levels with fine dither
        float startYawDegrees     = 45.0f;  // 0 = looking north, clockwise
        float distance            = 1150.0f;// game units from the focus point (about 70 units = 1 m)
        float minDistance         = 450.0f;
        float maxDistance         = 3200.0f;
        float zoomStep            = 150.0f;
        float focusHeight         = 90.0f;  // look at the player's chest, not the feet
        float rotateSpeed         = 10.0f;  // how fast yaw eases to the target, per second
        float dragRotate          = 270.0f; // middle-mouse drag: degrees per screen width (0 = off)
        bool  hideCrosshair       = true;   // the aiming reticle means nothing from above
        bool  showCursor          = true;   // mouse cursor in gameplay while the iso view is on
        float activateReach       = 300.0f; // left-click interacts with targets this close to the player
        bool  interiorFogFix      = false;
        bool  interiorBlackVoid   = true;   // interiors: black around the rooms in the iso view, not fog colour
        bool  hideLightRays       = true;   // interiors: hide light-ray sunbeam effects from the iso camera   // interiors: push the cell's fog out by the iso camera's distance
        bool  cutRoofs            = true;   // interiors: hide geometry above the player's head
        float roofCutHeight       = 200.0f; // units above the player's feet
        float farMargin           = 6000.0f; // far clip at least this far beyond the player from the iso rig
        float roofCutCentre       = 264.0f; // pieces centred this far above the feet go too, even if they reach lower
        float roofCutRadius       = 4000.0f;
        bool  cutOccluders        = true;   // hide pieces between the camera and the player
        bool  turnBased           = true;   // M2 prototype: turn-based combat
        float moveUnitsPerAP      = 64.0f;  // in combat, walking this far costs 1 AP
        bool  pathfinding         = true;
        bool  talkingHeadFrame    = true;   // frame the dialogue close-up Fallout-style
        bool  headFilter          = false;  // Fallout 1/2 look on the talking head (pixels, palette, dither)
        int   headFilterPreset    = 2;      // 1 subtle, 2 strong
        int   headFilterPixel     = 0;      // cell size in screen pixels, 0 = from the preset and resolution
        int   headFilterLevels    = 0;      // levels per colour channel, 0 = from the preset
        float headFilterDither    = -1.0f;  // 0..1.5, below 0 = from the preset
        bool  portraits           = true;   // painted, lip-synced portraits for speakers that have a set (Textures\FNVIsometric\Portraits)
        bool  portraitHideSpeaker = true;   // hide the speaker's 3D while their portrait shows
        float portraitScale       = 1.0f;   // 1 = cover the head window
        float portraitOffsetY     = 0.0f;   // fraction of the window height, + moves down
        float headRect[4]         = { 0.3339f, 0.0229f, 0.6649f, 0.5771f };   // inside of the head frame, screen fractions
        bool  bottomBar           = true;
        bool  wheelZoom           = true;   // mouse wheel zooms the iso camera
        bool  travelMap           = true;   // Fallout-style overworld travel map
        bool  charSheet           = true;   // Fallout 1/2 style character sheet at the Vit-o-matic
        int   keyTravelMap        = 0x4D;   // M
        bool  seamlessTravel      = true;   // ride the roads under the map instead of a loading screen
        float travelSpeed         = 6000.0f;// journey speed, game units per real second
        float walkSpeed           = 280.0f; // on-foot pace that sets how much game time a journey costs
        int   fogStyle            = 1;      // travel map fog of war: 0 off, 1 cloud, 2 static, 3 burnt map
        float fogRevealRadius     = 6000.0f;
        float hudPixelAspect      = 1.3333f;// screen width/height of a HUD unit: 1.333 for 16:9, 1.2 for 16:10, 1 for 4:3// exploring clears the fog this far around you
        float travelHeight        = 800.0f; // ride this high above the ground (clear of mines and traps)
        float creatureAttackAP    = 30.0f;  // AP a creature's bite or claw costs in a turn (60 AP: two bites)
        bool  freezeBystanders    = true;   // people near a fight who aren't in it hold still until it ends
        bool  autoEndTurn         = true;   // pass the turn after an attack when AP can't pay for another
        float npcTurnSeconds      = 12.0f;  // safety cap on an NPC turn (normally ends on AP)
        int   keyEndTurn          = 0x20;   // Space
        bool  lockHeadingToCamera = true;   // WASD move relative to the screen
        bool  faceMoveDirection   = true;   // WASD turns the character to face where it walks
        bool  faceSpeaker         = true;   // a speaker turned away from the player turns to face them (talking head)
        int   keyToggle           = 0x79;   // VK_F10
        int   keyRotateLeft       = 0xDB;   // VK_OEM_4  '['
        int   keyRotateRight      = 0xDD;   // VK_OEM_6  ']'
        int   keyZoomIn           = 0xBB;   // VK_OEM_PLUS '='
        int   keyZoomOut          = 0xBD;   // VK_OEM_MINUS '-'

        // Unattended test run (for testing on the dev PC with nobody at the keyboard).
        bool        autoTest = false;
        char        autoTestSave[260] = {};      // save name as shown in the load menu, without extension
        char        autoTestInterior[128] = {};  // optional interior cell editor ID for the roof-cut steps
        char        autoTestSuite[16] = {};      // "" = full test, "heads" = talking-head gallery
        char        autoTestHostile[32] = {};    // optional hostile base form (hex) for the combat steps
        char        autoTestShotDir[260] = {};   // folder for .bmp screenshots
        bool        autoTestQuit = true;         // quit the game when the run ends
    };

    const Config& GetConfig();
    void LoadConfig();
}
