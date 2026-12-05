#include "Move.h"

#include <Windows.h>
#include <cmath>
#include <cstdio>

#include "common/IDebugLog.h"
#include "nvse/GameObjects.h"
#include "nvse/GameOSDepend.h"

#include "AutoTest.h"
#include "Config.h"
#include "Pathing.h"

#include <vector>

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
        // Navmesh route: waypoints still ahead; the last one is g_target.
        std::vector<pathing::Point> g_path;
        size_t g_wp = 0;
        constexpr float kWaypointDist = 40.0f;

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
        g_path.clear();
        g_wp = 0;
        const float dx = point[0] - player->posX, dy = point[1] - player->posY;
        if (GetConfig().pathfinding && dx * dx + dy * dy > 64.0f * 64.0f && !pathing::FindPath(point, g_path))
            g_path.clear();
        if (!g_path.empty() && !target)
        {
            // The goal may have been snapped onto the navmesh (clicked inside furniture).
            g_target[0] = g_path.back().x;
            g_target[1] = g_path.back().y;
            g_target[2] = g_path.back().z;
        }
        _MESSAGE("Move: to (%.0f, %.0f, %.0f) from (%.0f, %.0f)%s, %s", point[0], point[1], point[2],
                 player->posX, player->posY, target ? ", then activate" : "",
                 g_path.size() > 1 ? "following the navmesh" : "straight line");
        for (size_t i = 0; i + 1 < g_path.size() && i < 12; ++i)
            _MESSAGE("Move:   waypoint %u (%.0f, %.0f, %.0f)", static_cast<unsigned>(i), g_path[i].x, g_path[i].y,
                     g_path[i].z);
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

    namespace
    {
        bool g_steering = false;
        unsigned g_steerKey = 0;
        // DIK codes for W, A, S, D and the arrows (masked from the game while steering).
        constexpr unsigned kSteerDik[] = { 0x11, 0x1E, 0x1F, 0x20, 0xC8, 0xCB, 0xCD, 0xD0 };

        void SteerKeys(bool on)
        {
            char line[48];
            for (unsigned k : kSteerDik)
            {
                std::snprintf(line, sizeof(line), "%s %u 1", on ? "DisableKey" : "EnableKey", k);
                autotest::RunConsoleLine(line);
            }
            if (on)
                g_steerKey = ForwardKey();
            if (g_steerKey)
                Hold(g_steerKey, on);
        }
    }

    bool Steer(float camYaw, bool allowed, float& heading)
    {
        float x = 0.0f, y = 0.0f;
        if (allowed && AnyManualMoveKey())
        {
            auto down = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; };
            if (down('W') || down(VK_UP))    y += 1.0f;
            if (down('S') || down(VK_DOWN))  y -= 1.0f;
            if (down('D') || down(VK_RIGHT)) x += 1.0f;
            if (down('A') || down(VK_LEFT))  x -= 1.0f;
        }
        if (x == 0.0f && y == 0.0f)
        {
            if (g_steering)
            {
                g_steering = false;
                SteerKeys(false);
            }
            return false;
        }
        if (!g_steering)
        {
            if (g_moving)
                Stop("WASD");
            g_steering = true;
            SteerKeys(true);
            static int s_logs = 0;
            if (s_logs++ < 3)
                _MESSAGE("Move: WASD steering (face the key direction, hold Forward %u)", g_steerKey);
        }
        // Bethesda heading: 0 = +Y, clockwise; screen up = camYaw, screen right = camYaw + 90.
        heading = camYaw + std::atan2(x, y);
        return true;
    }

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
        // Intermediate navmesh waypoints first; the final leg goes to g_target.
        while (g_wp + 1 < g_path.size())
        {
            const float wx = g_path[g_wp].x - player->posX, wy = g_path[g_wp].y - player->posY;
            if (wx * wx + wy * wy > kWaypointDist * kWaypointDist)
                break;
            ++g_wp;
            _MESSAGE("Move: waypoint %u reached", static_cast<unsigned>(g_wp));
        }
        const bool onPath = g_wp + 1 < g_path.size();
        const float aimX = onPath ? g_path[g_wp].x : g_target[0], aimY = onPath ? g_path[g_wp].y : g_target[1];
        const float hx = aimX - player->posX, hy = aimY - player->posY;
        // Bethesda heading: 0 = +Y (north), clockwise.
        g_heading = std::atan2(hx, hy);
        const float dx = g_target[0] - player->posX, dy = g_target[1] - player->posY;
        const float dist = std::sqrt(dx * dx + dy * dy);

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
