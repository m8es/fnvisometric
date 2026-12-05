// FNV Isometric: xNVSE plugin entry point.
// Loads on Steam 1.4.0.525 only, writes FNVIsometric.log next to FalloutNV.exe,
// installs the isometric camera (M1) and prints its state in the console.

#include "nvse/PluginAPI.h"
#include "nvse/GameAPI.h"
#include "nvse/GameForms.h"
#include "nvse/GameObjects.h"
#include "nvse/GameUI.h"
#include "nvse/GameTiles.h"
#include "nvse/nvse_version.h"

#include "Version.h"
#include "Addresses.h"
#include "Config.h"
#include "IsoCamera.h"
#include "Cursor.h"
#include "Move.h"
#include "Occlusion.h"
#include "Turns.h"
#include "Freeze.h"
#include "Attack.h"
#include "TalkingHead.h"
#include "BottomBar.h"
#include "AimedShot.h"
#include "TravelMap.h"
#include "CharSheet.h"
#include "Fog.h"
#include "InteriorFog.h"
#include "AutoTest.h"

IDebugLog     gLog("FNVIsometric.log");
PluginHandle  g_pluginHandle = kPluginHandle_Invalid;
bool          g_isoAfterIntro = false;   // new game: turn the iso view on after character creation
bool          g_sawRaceSex = false;
NVSEMessagingInterface* g_messaging = nullptr;

namespace
{
    bool g_announced = false;

    void Announce()
    {
        if (g_announced)
            return;
        g_announced = true;
        Console_Print("FNV Isometric %s loaded. Isometric camera: %s (F10 toggles).",
                      FNVISO_VERSION_STRING, fnviso::camera::IsActive() ? "on" : "off");
        _MESSAGE("Announced in console.");
    }

    void MessageHandler(NVSEMessagingInterface::Message* msg)
    {
        switch (msg->type)
        {
        case NVSEMessagingInterface::kMessage_PostLoad:
            _MESSAGE("PostLoad: all plugins loaded.");
            break;
        case NVSEMessagingInterface::kMessage_PostLoadGame:
        case NVSEMessagingInterface::kMessage_NewGame:
            fnviso::occlusion::RestoreAll();
            fnviso::turns::Reset();
            fnviso::travelmap::OnGameLoaded();
            fnviso::charsheet::OnGameLoaded();
            fnviso::camera::OnGameLoaded();
            g_announced = false;
            Announce();
            fnviso::autotest::OnGameLoaded();
            if (msg->type == NVSEMessagingInterface::kMessage_NewGame)
            {
                // The opening in Doc Mitchell's house is the game's own character creation
                // (Vit-o-matic, questionnaire, mirror): keep the normal camera until the
                // player first steps outside.
                fnviso::camera::SetActive(false);
                g_isoAfterIntro = fnviso::GetConfig().cameraEnabledOnLoad;
                g_sawRaceSex = false;
                _MESSAGE("New game: iso view waits until the player first goes outside");
            }
            else
                g_isoAfterIntro = false;
            break;
        case NVSEMessagingInterface::kMessage_MainGameLoop:
            // The cursor and its hover pick run here, not in the camera hook: during the
            // player update the camera still holds a narrower FOV than the one rendered,
            // which skews screen rays away from the centre.
            if (fnviso::camera::IsActive())
            {
                fnviso::cursor::Update();
                fnviso::move::Update();
                fnviso::attack::Update();
                fnviso::occlusion::Update();
                fnviso::turns::Update();
            }
            if (fnviso::camera::IsActive())
            {
                fnviso::talkinghead::Update();
                fnviso::bar::Update();
                fnviso::travelmap::Update();
                fnviso::charsheet::Update();
                fnviso::aimed::Update();
            }
            else
            {
                fnviso::bar::Hide();
                fnviso::travelmap::Release();
                fnviso::aimed::Release();
            }
            fnviso::camera::UpdateFov();
            fnviso::camera::EnforceFarPlane();
            fnviso::interiorfog::Update();
            fnviso::charsheet::Background();
            fnviso::fog::Tick();
            if (g_isoAfterIntro)
            {
                // Iso view on as the player gets up: the face/body screen (RaceSexMenu) closing
                // is when Doc helps you out of bed. Stepping outside is the fallback.
                TileMenu*** menus = reinterpret_cast<TileMenu***>(0x011F350C);
                const bool raceSexOpen = *menus && (*menus)[kMenuType_RaceSex - kMenuType_Min];
                if (raceSexOpen)
                    g_sawRaceSex = true;
                PlayerCharacter* p = *g_thePlayer;
                const bool outside = p && p->parentCell && p->parentCell->worldSpace;
                if ((g_sawRaceSex && !raceSexOpen) || outside)
                {
                    g_isoAfterIntro = false;
                    fnviso::camera::SetActive(true);
                    _MESSAGE("New game: %s, iso view on", outside ? "outside for the first time" : "character created");
                }
            }
            fnviso::autotest::OnMainLoop();
            break;
        default:
            break;
        }
    }
}

extern "C" {

bool NVSEPlugin_Query(const NVSEInterface* nvse, PluginInfo* info)
{
    _MESSAGE("FNV Isometric %s: query", FNVISO_VERSION_STRING);

    info->infoVersion = PluginInfo::kInfoVersion;
    info->name        = "FNVIsometric";
    info->version     = FNVISO_VERSION_PACKED;

    if (nvse->nvseVersion < PACKED_NVSE_VERSION)
    {
        _ERROR("xNVSE too old (got %08X, need %08X).", nvse->nvseVersion, PACKED_NVSE_VERSION);
        return false;
    }

    if (nvse->isEditor)
    {
        // Nothing to do in the GECK yet.
        return false;
    }

    // Every engine address in Addresses.h is for Steam 1.4.0.525 only.
    if (nvse->runtimeVersion != RUNTIME_VERSION_1_4_0_525)
    {
        _ERROR("Unsupported game build %08X. FNV Isometric needs Steam 1.4.0.525 (%08X).",
               nvse->runtimeVersion, RUNTIME_VERSION_1_4_0_525);
        return false;
    }

    return true;
}

bool NVSEPlugin_Load(NVSEInterface* nvse)
{
    IDebugLog::SetAutoFlush(true);
    _MESSAGE("FNV Isometric %s: load", FNVISO_VERSION_STRING);

    g_pluginHandle = nvse->GetPluginHandle();
    g_messaging = static_cast<NVSEMessagingInterface*>(nvse->QueryInterface(kInterface_Messaging));
    if (!g_messaging || !g_messaging->RegisterListener(g_pluginHandle, "NVSE", MessageHandler))
    {
        _ERROR("Could not register the NVSE message listener.");
        return false;
    }

    fnviso::LoadConfig();
    fnviso::fog::Install(nvse, g_pluginHandle);
    fnviso::autotest::Init(static_cast<NVSEConsoleInterface*>(nvse->QueryInterface(kInterface_Console)));
    if (!fnviso::camera::Install())
        _ERROR("Isometric camera disabled: could not hook PlayerCharacter::UpdateCamera.");
    fnviso::attack::Install();
    if (!fnviso::freeze::Install())
        _MESSAGE("Turn-based freeze hooks unavailable; falling back to SetRestrained.");
    return true;
}

} // extern "C"
