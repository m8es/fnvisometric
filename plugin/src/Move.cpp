#include "Move.h"

#include <Windows.h>
#include <cmath>
#include <cstdio>

#include "common/IDebugLog.h"
#include "nvse/GameObjects.h"
#include "nvse/GameOSDepend.h"

#include "AutoTest.h"
#include "Config.h"

namespace fnviso::move
{
    namespace
    {
        constexpr float kArriveDist = 30.0f;      // units, 2D
        constexpr DWORD kStuckWindowMs = 1200;
        constexpr float kStuckMinTravel = 24.0f;  // must cover this per window
        constexpr DWORD kMaxMoveMs = 60000;

        bool g_moving = false;
        float g_target[3] = {};
        TESObjectREFR* g_activate = nullptr;
        UInt32 g_activateId = 0;
        float g_heading = 0.0f;
        unsigned g_heldKey = 0;
        DWORD g_start = 0, g_windowStart = 0;
        float g_windowPos[2] = {};

        unsigned ForwardKey()
        {
            OSInputGlobals* in = *g_OSInputGlobals;
            unsigned k = in ? in->keyBinds[OSInputGlobals::kControlType_Keyboard][0] : 0;
            return (k && k != 0xFF) ? k : 0x11; // DIK_W
        }

        void Hold(unsigned key, bool held)
        {
            char line[48];
            std::snprintf(line, sizeof(line), "%s %u", held ? "HoldKey" : "ReleaseKey", key);
            autotest::RunConsoleLine(line);
        }

        bool AnyManualMoveKey()
        {
            // Player pressing WASD (or arrows) takes over.
            const int keys[] = { 'W', 'A', 'S', 'D', VK_UP, VK_DOWN, VK_LEFT, VK_RIGHT };
            DWORD pid = 0;
            GetWindowThreadProcessId(GetForegroundWindow(), &pid);
            if (pid != GetCurrentProcessId())
                return false;
            for (int k : keys)
                if (GetAsyncKeyState(k) & 0x8000)
                    return true;
            return false;
        }
    }

    void Start(const float point[3], TESObjectREFR* target)
    {
        PlayerCharacter* player = *g_thePlayer;
        if (!player)
            return;
        for (int i = 0; i < 3; ++i) g_target[i] = point[i];
        g_activate = target;
        g_activateId = target ? target->refID : 0;
        g_start = g_windowStart = GetTickCount();
        g_windowPos[0] = player->posX;
        g_windowPos[1] = player->posY;
        if (!g_moving)
        {
            g_heldKey = ForwardKey();
            Hold(g_heldKey, true);
        }
        g_moving = true;
        _MESSAGE("Move: to (%.0f, %.0f, %.0f) from (%.0f, %.0f)%s", point[0], point[1], point[2],
                 player->posX, player->posY, target ? ", then activate" : "");
    }

    void Stop(const char* reason)
    {
        if (!g_moving)
            return;
        g_moving = false;
        Hold(g_heldKey, false);
        PlayerCharacter* player = *g_thePlayer;
        _MESSAGE("Move: stop (%s) at (%.0f, %.0f)", reason, player ? player->posX : 0.0f,
                 player ? player->posY : 0.0f);
        g_activate = nullptr;
    }

    bool IsMoving() { return g_moving; }

    bool HeadingOverride(float& heading)
    {
        if (!g_moving)
            return false;
        heading = g_heading;
        return true;
    }

    void Update()
    {
        if (!g_moving)
            return;
        PlayerCharacter* player = *g_thePlayer;
        if (!player)
        {
            Stop("no player");
            return;
        }
        const float dx = g_target[0] - player->posX, dy = g_target[1] - player->posY;
        const float dist = std::sqrt(dx * dx + dy * dy);
        // Bethesda heading: 0 = +Y (north), clockwise.
        g_heading = std::atan2(dx, dy);

        const float reach = GetConfig().activateReach * 0.8f;
        if (g_activate && dist <= reach)
        {
            TESObjectREFR* target = g_activate;
            const UInt32 id = g_activateId;
            Stop("in reach");
            if (target->refID == id)
            {
                _MESSAGE("Move: activate %08X on arrival", id);
                CALL_MEMBER_FN(target, Activate)(player, 0, 0, 1);
            }
            return;
        }
        if (!g_activate && dist <= kArriveDist)
        {
            Stop("arrived");
            return;
        }
        if (AnyManualMoveKey())
        {
            Stop("manual input");
            return;
        }
        const DWORD now = GetTickCount();
        if (now - g_start > kMaxMoveMs)
        {
            Stop("timeout");
            return;
        }
        if (now - g_windowStart >= kStuckWindowMs)
        {
            const float mx = player->posX - g_windowPos[0], my = player->posY - g_windowPos[1];
            if (std::sqrt(mx * mx + my * my) < kStuckMinTravel)
            {
                Stop("stuck");
                return;
            }
            g_windowStart = now;
            g_windowPos[0] = player->posX;
            g_windowPos[1] = player->posY;
        }
    }
}
