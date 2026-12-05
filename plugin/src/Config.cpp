#include "Config.h"

#include <Windows.h>
#include <cstdlib>

#include "common/IDebugLog.h"

namespace fnviso
{
    namespace
    {
        Config g_config;
        constexpr const char* kIniPath = "Data\\NVSE\\Plugins\\FNVIsometric.ini";

    }

    const Config& GetConfig() { return g_config; }

    void LoadConfig()
    {
        Config c;
        // GetPrivateProfile* resolves relative paths against the Windows folder, so build an absolute path.
        char full[MAX_PATH] = {};
        GetFullPathNameA(kIniPath, MAX_PATH, full, nullptr);

        auto rf = [&](const char* s, const char* k, float d) {
            char buf[64] = {};
            GetPrivateProfileStringA(s, k, "", buf, sizeof(buf), full);
            return buf[0] ? static_cast<float>(std::atof(buf)) : d;
        };
        auto ri = [&](const char* s, const char* k, int d) {
            return static_cast<int>(GetPrivateProfileIntA(s, k, d, full));
        };

        c.cameraEnabledOnLoad = ri("Camera", "bEnabledOnLoad", c.cameraEnabledOnLoad) != 0;
        c.pitchDegrees        = rf("Camera", "fPitch", c.pitchDegrees);
        c.isoFov              = rf("Camera", "fFOV", c.isoFov);
        if (c.isoFov != 0.0f && (c.isoFov < 5.0f || c.isoFov > 120.0f)) c.isoFov = 20.0f;
        c.worldGrade          = ri("Look", "bWorldGrade", c.worldGrade) != 0;
        c.gradeSharpen        = rf("Look", "fSharpen", c.gradeSharpen);
        c.gradeClarity        = rf("Look", "fClarity", c.gradeClarity);
        c.gradeContrast       = rf("Look", "fContrast", c.gradeContrast);
        c.gradeSaturation     = rf("Look", "fSaturation", c.gradeSaturation);
        c.gradeCrush          = rf("Look", "fCrushBlacks", c.gradeCrush);
        if (c.gradeCrush < 0.0f || c.gradeCrush > 0.5f) c.gradeCrush = 0.04f;
        c.gradeWarmth         = rf("Look", "fWarmth", c.gradeWarmth);
        c.gradeVignette       = rf("Look", "fVignette", c.gradeVignette);
        c.gradeLevels         = ri("Look", "iLevels", c.gradeLevels);
        c.startYawDegrees     = rf("Camera", "fStartYaw", c.startYawDegrees);
        c.distance            = rf("Camera", "fDistance", c.distance);
        c.minDistance         = rf("Camera", "fMinDistance", c.minDistance);
        c.maxDistance         = rf("Camera", "fMaxDistance", c.maxDistance);
        c.zoomStep            = rf("Camera", "fZoomStep", c.zoomStep);
        c.wheelZoom           = ri("Camera", "bWheelZoom", c.wheelZoom) != 0;
        c.focusHeight         = rf("Camera", "fFocusHeight", c.focusHeight);
        c.rotateSpeed         = rf("Camera", "fRotateSpeed", c.rotateSpeed);
        c.dragRotate          = rf("Camera", "fDragRotate", c.dragRotate);
        c.hideCrosshair       = ri("Camera", "bHideCrosshair", c.hideCrosshair) != 0;
        c.showCursor          = ri("Camera", "bShowCursor", c.showCursor) != 0;
        c.activateReach       = rf("Camera", "fActivateReach", c.activateReach);
        c.pathfinding         = ri("Camera", "bPathfinding", c.pathfinding) != 0;
        c.talkingHeadFrame    = ri("Dialogue", "bTalkingHeadFrame", c.talkingHeadFrame) != 0;
        c.bottomBar           = ri("Interface", "bBottomBar", c.bottomBar) != 0;
        c.travelMap           = ri("Interface", "bTravelMap", c.travelMap) != 0;
        c.charSheet           = ri("Interface", "bCharSheet", c.charSheet) != 0;
        c.keyTravelMap        = ri("Keys", "iTravelMap", c.keyTravelMap);
        c.seamlessTravel      = ri("Travel", "bSeamless", c.seamlessTravel) != 0;
        c.travelSpeed         = rf("Travel", "fTravelSpeed", c.travelSpeed);
        c.walkSpeed           = rf("Travel", "fWalkSpeed", c.walkSpeed);
        c.travelHeight        = rf("Travel", "fTravelHeight", c.travelHeight);
        c.fogStyle            = ri("Travel", "iFogStyle", c.fogStyle);
        c.fogRevealRadius     = rf("Travel", "fFogRevealRadius", c.fogRevealRadius);
        c.hudPixelAspect      = rf("Interface", "fHudPixelAspect", c.hudPixelAspect);
        if (c.hudPixelAspect < 0.5f || c.hudPixelAspect > 3.0f) c.hudPixelAspect = 1.3333f;
        if (c.fogStyle < 0 || c.fogStyle > 3) c.fogStyle = 1;
        if (c.travelSpeed < 500.0f) c.travelSpeed = 500.0f;
        if (c.walkSpeed < 50.0f) c.walkSpeed = 50.0f;
        c.headFilter          = ri("Dialogue", "bHeadFilter", c.headFilter) != 0;
        c.headFilterPreset    = ri("Dialogue", "iHeadFilterPreset", c.headFilterPreset);
        c.headFilterPixel     = ri("Dialogue", "iHeadFilterPixel", c.headFilterPixel);
        c.headFilterLevels    = ri("Dialogue", "iHeadFilterLevels", c.headFilterLevels);
        c.headFilterDither    = rf("Dialogue", "fHeadFilterDither", c.headFilterDither);
        c.portraits           = ri("Dialogue", "bPortraits", c.portraits) != 0;
        c.portraitHideSpeaker = ri("Dialogue", "bPortraitHideSpeaker", c.portraitHideSpeaker) != 0;
        c.portraitScale       = rf("Dialogue", "fPortraitScale", c.portraitScale);
        c.portraitOffsetY     = rf("Dialogue", "fPortraitOffsetY", c.portraitOffsetY);
        if (c.portraitScale < 0.3f || c.portraitScale > 3.0f) c.portraitScale = 1.0f;
        c.headRect[0]         = rf("Dialogue", "fHeadRectLeft", c.headRect[0]);
        c.headRect[1]         = rf("Dialogue", "fHeadRectTop", c.headRect[1]);
        c.headRect[2]         = rf("Dialogue", "fHeadRectRight", c.headRect[2]);
        c.headRect[3]         = rf("Dialogue", "fHeadRectBottom", c.headRect[3]);
        c.cutRoofs            = ri("View", "bCutRoofs", c.cutRoofs) != 0;
        c.interiorFogFix      = ri("View", "bInteriorFogFix", c.interiorFogFix) != 0;
        c.interiorBlackVoid   = ri("View", "bInteriorBlackVoid", c.interiorBlackVoid) != 0;
        c.hideLightRays       = ri("View", "bHideLightRays", c.hideLightRays) != 0;
        c.roofCutHeight       = rf("View", "fRoofCutHeight", c.roofCutHeight);
        c.roofCutCentre       = rf("View", "fRoofCutCentre", c.roofCutCentre);
        c.farMargin           = rf("View", "fFarMargin", c.farMargin);
        c.roofCutRadius       = rf("View", "fRoofCutRadius", c.roofCutRadius);
        c.cutOccluders        = ri("View", "bCutOccluders", c.cutOccluders) != 0;
        c.turnBased           = ri("Combat", "bTurnBased", c.turnBased) != 0;
        c.moveUnitsPerAP      = rf("Combat", "fMoveUnitsPerAP", c.moveUnitsPerAP);
        c.creatureAttackAP    = rf("Combat", "fCreatureAttackAP", c.creatureAttackAP);
        if (c.creatureAttackAP < 5.0f) c.creatureAttackAP = 5.0f;
        c.freezeBystanders    = ri("Combat", "bFreezeBystanders", c.freezeBystanders) != 0;
        c.autoEndTurn         = ri("Combat", "bAutoEndTurn", c.autoEndTurn) != 0;
        c.npcTurnSeconds      = rf("Combat", "fNpcTurnSeconds", c.npcTurnSeconds);
        c.keyEndTurn          = ri("Keys", "iEndTurn", c.keyEndTurn);
        if (c.moveUnitsPerAP < 1.0f) c.moveUnitsPerAP = 1.0f;
        c.lockHeadingToCamera = ri("Camera", "bScreenRelativeMovement", c.lockHeadingToCamera) != 0;
        c.faceMoveDirection   = ri("Camera", "bFaceMoveDirection", c.faceMoveDirection) != 0;
        c.faceSpeaker         = ri("Camera", "bFaceSpeaker", c.faceSpeaker) != 0;
        c.keyToggle           = ri("Keys", "iToggleCamera", c.keyToggle);
        c.keyRotateLeft       = ri("Keys", "iRotateLeft", c.keyRotateLeft);
        c.keyRotateRight      = ri("Keys", "iRotateRight", c.keyRotateRight);
        c.keyZoomIn           = ri("Keys", "iZoomIn", c.keyZoomIn);
        c.keyZoomOut          = ri("Keys", "iZoomOut", c.keyZoomOut);
        c.autoTest     = ri("AutoTest", "bEnabled", 0) != 0;
        c.autoTestQuit = ri("AutoTest", "bQuitWhenDone", 1) != 0;
        GetPrivateProfileStringA("AutoTest", "sSave", "", c.autoTestSave, sizeof(c.autoTestSave), full);
        GetPrivateProfileStringA("AutoTest", "sScreenshotDir", "", c.autoTestShotDir, sizeof(c.autoTestShotDir), full);
        GetPrivateProfileStringA("AutoTest", "sInteriorCell", "", c.autoTestInterior, sizeof(c.autoTestInterior), full);
        GetPrivateProfileStringA("AutoTest", "sSuite", "", c.autoTestSuite, sizeof(c.autoTestSuite), full);
        GetPrivateProfileStringA("AutoTest", "sHostileForm", "", c.autoTestHostile, sizeof(c.autoTestHostile), full);
        g_config = c;

        _MESSAGE("Config from %s: pitch %.1f, yaw %.1f, distance %.0f (%.0f to %.0f), fov %.0f, world grade %d",
                 full, c.pitchDegrees, c.startYawDegrees, c.distance, c.minDistance, c.maxDistance, c.isoFov,
                 c.worldGrade ? 1 : 0);
    }
}
