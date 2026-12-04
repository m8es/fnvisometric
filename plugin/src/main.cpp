// FNV Isometric: xNVSE plugin entry point.
// M0 goal: prove the toolchain. The plugin loads, checks the game version,
// writes FNVIsometric.log next to FalloutNV.exe, and prints a line to the
// in-game console once a save is loaded.

#include "nvse/PluginAPI.h"
#include "nvse/GameAPI.h"
#include "nvse/nvse_version.h"

#include "Version.h"
#include "Addresses.h"

IDebugLog     gLog("FNVIsometric.log");
PluginHandle  g_pluginHandle = kPluginHandle_Invalid;
NVSEMessagingInterface* g_messaging = nullptr;

namespace
{
    bool g_announced = false;

    void Announce()
    {
        if (g_announced)
            return;
        g_announced = true;
        Console_Print("FNV Isometric %s loaded (M0 toolchain check).", FNVISO_VERSION_STRING);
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
            g_announced = false;
            Announce();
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
    _MESSAGE("FNV Isometric %s: load", FNVISO_VERSION_STRING);

    g_pluginHandle = nvse->GetPluginHandle();
    g_messaging = static_cast<NVSEMessagingInterface*>(nvse->QueryInterface(kInterface_Messaging));
    if (!g_messaging || !g_messaging->RegisterListener(g_pluginHandle, "NVSE", MessageHandler))
    {
        _ERROR("Could not register the NVSE message listener.");
        return false;
    }

    _MESSAGE("Camera hook target (not hooked in M0): %08X", fnviso::addr::PlayerCharacter_UpdateCamera);
    return true;
}

} // extern "C"
