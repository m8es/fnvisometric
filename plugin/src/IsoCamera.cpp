#include "IsoCamera.h"

#include <Windows.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "common/IDebugLog.h"
#include "nvse/GameObjects.h"
#include "nvse/GameSettings.h"
#include "nvse/GameUI.h"
#include "nvse/GameTiles.h"
#include "nvse/NiObjects.h"

#include "AutoTest.h"
#include "Addresses.h"
#include "Config.h"
#include "Cursor.h"
#include "Move.h"
#include "Attack.h"
#include "Occlusion.h"
#include "Turns.h"
#include "Detour.h"
#include "Picking.h"
#include <vector>

namespace fnviso::camera
{
    namespace
    {
        constexpr float kPi = 3.14159265358979f;
        constexpr float kDeg = kPi / 180.0f;

        // ---- Engine access, all for Steam 1.4.0.525 ------------------------
        struct Vec3 { float x, y, z; };
        struct Mat33 { float m[3][3]; };            // NiMatrix3, row major
        struct NiUpdateDataStub { float time; std::uint32_t flags; std::uint32_t pad[2]; };

        // NiAVObject local transform: rotate at +0x34, translate at +0x58 (xNVSE NiObjects.h).
        constexpr std::size_t kLocalRotate    = 0x34;
        constexpr std::size_t kLocalTranslate = 0x58;

        using UpdateCameraFn  = void(__thiscall*)(void* player, bool force, bool skip);
        using GetCameraRootFn = void*(__fastcall*)(void* sceneGraph);
        using NiUpdateFn      = void(__thiscall*)(void* avObject, NiUpdateDataStub& data);

        void* WorldSceneGraph()
        {
            return *reinterpret_cast<void**>(addr::g_WorldSceneGraph);
        }

        // ---- State ---------------------------------------------------------
        Detour g_detour;
        bool   g_active = false;
        float  g_yaw = 45.0f * kDeg;         // current (eased) yaw
        float  g_targetYaw = 45.0f * kDeg;   // snapped target yaw
        float  g_distance = 1600.0f;
        DWORD  g_lastTick = 0;
        bool   g_keyDown[256] = {};
        // Last rig transform, for screen rays.
        bool   g_rigValid = false;
        Vec3   g_rigPos{}, g_rigDir{}, g_rigRight{}, g_rigUp{};

        bool GameHasFocus()
        {
            DWORD pid = 0;
            GetWindowThreadProcessId(GetForegroundWindow(), &pid);
            return pid == GetCurrentProcessId();
        }

        float g_idleHeading = 0.0f;
        bool g_idleHeadingValid = false;

        bool ManualMoveHeld()
        {
            if (!GameHasFocus())
                return false;
            const int keys[] = { 'W', 'A', 'S', 'D', VK_UP, VK_DOWN, VK_LEFT, VK_RIGHT };
            for (int k : keys)
                if (GetAsyncKeyState(k) & 0x8000)
                    return true;
            return false;
        }

        int g_wheelLogs = 0;

        // Mouse wheel through a low-level mouse hook on its own thread: the game reads the mouse
        // through DirectInput, and the InterfaceManager wheel field never changed in play (no wheel
        // line in any 0.19.x log). A WH_MOUSE_LL hook sees the wheel whatever DirectInput does.
        volatile LONG g_wheelAccum = 0;
        volatile LONG g_middleDown = 0;     // middle button, as the low-level hook saw it
        HHOOK g_wheelHook = nullptr;

        LRESULT CALLBACK WheelProc(int code, WPARAM wp, LPARAM lp)
        {
            if (code == HC_ACTION && (wp == WM_MBUTTONDOWN || wp == WM_MBUTTONUP))
                InterlockedExchange(&g_middleDown, wp == WM_MBUTTONDOWN ? 1 : 0);
            if (code == HC_ACTION && wp == WM_MOUSEWHEEL)
            {
                DWORD pid = 0;
                GetWindowThreadProcessId(GetForegroundWindow(), &pid);
                static int s_raw = 0;
                if (s_raw++ < 5)
                    _MESSAGE("Camera: wheel hook saw %d (foreground pid %lu, ours %lu)",
                             static_cast<short>(HIWORD(reinterpret_cast<const MSLLHOOKSTRUCT*>(lp)->mouseData)), pid,
                             GetCurrentProcessId());
                if (pid == GetCurrentProcessId())
                {
                    const auto* m = reinterpret_cast<const MSLLHOOKSTRUCT*>(lp);
                    InterlockedExchangeAdd(&g_wheelAccum, static_cast<short>(HIWORD(m->mouseData)));
                }
            }
            return CallNextHookEx(nullptr, code, wp, lp);
        }

        DWORD WINAPI WheelThread(LPVOID)
        {
            g_wheelHook = SetWindowsHookExW(WH_MOUSE_LL, WheelProc, GetModuleHandleW(nullptr), 0);
            _MESSAGE("Camera: mouse-wheel hook %s", g_wheelHook ? "installed" : "failed");
            if (!g_wheelHook)
                return 0;
            MSG msg;
            while (GetMessageW(&msg, nullptr, 0, 0) > 0)
            {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            return 0;
        }

        // Keys reach the game: focus, no menu (InterfaceManager+0x0C == 1), no conversation.
        bool GameplayInput()
        {
            auto* im = reinterpret_cast<std::uint8_t*>(InterfaceManager::GetSingleton());
            return GameHasFocus() && im && im[0x0C] == 1 && *reinterpret_cast<void* const*>(0x011D9510) == nullptr;
        }

        // True once per key press (edge-triggered).
        bool Pressed(int vk)
        {
            if (vk <= 0 || vk > 255)
                return false;
            const bool down = (GetAsyncKeyState(vk) & 0x8000) != 0;
            const bool edge = down && !g_keyDown[vk];
            g_keyDown[vk] = down;
            return edge;
        }

        void HandleInput()
        {
            if (!GameHasFocus())
                return;
            const Config& c = GetConfig();
            if (Pressed(c.keyToggle))
            {
                SetActive(!g_active);
                _MESSAGE("Isometric camera %s by hotkey.", g_active ? "on" : "off");
            }
            if (!g_active)
                return;
            if (Pressed(c.keyRotateLeft))  g_targetYaw -= 45.0f * kDeg;
            if (Pressed(c.keyRotateRight)) g_targetYaw += 45.0f * kDeg;
            if (Pressed(c.keyZoomIn))  g_distance = (std::max)(c.minDistance, g_distance - c.zoomStep);
            if (Pressed(c.keyZoomOut)) g_distance = (std::min)(c.maxDistance, g_distance + c.zoomStep);

            // Mouse wheel zoom: InterfaceManager+0x44 holds this frame's wheel delta
            // (multiples of 120; InterfaceManager::GetMouseWheel 0x0070EC70 reads it).
            // Middle-mouse drag turns the camera freely; the cursor stays where the drag began.
            {
                static bool s_dragging = false;
                static float s_ax = 0.0f, s_ay = 0.0f;
                const bool middle = (GetAsyncKeyState(VK_MBUTTON) & 0x8000) != 0 || g_middleDown != 0;
                float sx, sy;
                if (c.dragRotate > 0.0f && middle && GameplayInput() && cursor::GetPos(sx, sy))
                {
                    if (!s_dragging)
                    {
                        s_dragging = true;
                        s_ax = sx; s_ay = sy;
                        static int s_logs = 0;
                        if (s_logs++ < 3)
                            _MESSAGE("Camera: middle-mouse drag rotate");
                    }
                    else if (sx != s_ax)
                    {
                        g_targetYaw += (sx - s_ax) * c.dragRotate * kDeg;
                        g_yaw = g_targetYaw;
                        cursor::SetPos(s_ax, s_ay);
                    }
                }
                else
                    s_dragging = false;
            }

            const LONG hooked = InterlockedExchange(&g_wheelAccum, 0);
            if (c.wheelZoom && g_wheelHook)
            {
                if (hooked != 0 && GameplayInput())
                {
                    const float notches = hooked / 120.0f;
                    g_distance = (std::min)(c.maxDistance,
                                            (std::max)(c.minDistance, g_distance - notches * c.zoomStep * 0.5f));
                    if (g_wheelLogs++ < 8)
                        _MESSAGE("Camera: wheel %ld (hook), distance %.0f", hooked, g_distance);
                }
            }
            else if (c.wheelZoom)
            {
                static float s_lastWheel = 0.0f;
                auto* im = reinterpret_cast<std::uint8_t*>(InterfaceManager::GetSingleton());
                const float w = im ? *reinterpret_cast<float*>(im + 0x44) : 0.0f;
                if (w != 0.0f && w != s_lastWheel)
                {
                    const float notches = w / 120.0f;
                    g_distance = (std::min)(c.maxDistance,
                                            (std::max)(c.minDistance, g_distance - notches * c.zoomStep * 0.5f));
                    if (g_wheelLogs++ < 8)
                        _MESSAGE("Camera: wheel %.0f, distance %.0f", w, g_distance);
                }
                s_lastWheel = w;
            }
        }

        Vec3 Cross(const Vec3& a, const Vec3& b)
        {
            return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
        }

        Vec3 Normalize(const Vec3& v)
        {
            const float len = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
            return len > 1e-6f ? Vec3{ v.x / len, v.y / len, v.z / len } : Vec3{ 0, 0, 1 };
        }

        // ---- Field of view ---------------------------------------------------
        // The player's world FOV comes from fDefaultWorldFOV; the console "fov" command sets it
        // live (not saved in the save game). The iso view swaps in fFOV and puts the player's own
        // value back for dialogue (the talking head close-up), menus and the normal camera.
        float g_baseFov = 0.0f;       // the player's own world FOV
        float g_fovApplied = -1.0f;   // what we last set, -1 = nothing yet

        float BaseFov()
        {
            if (g_baseFov <= 0.0f)
            {
                double v = 0.0;
                g_baseFov = (GetNumericIniSetting("fDefaultWorldFOV:Display", &v) && v >= 40.0 && v <= 120.0)
                                ? static_cast<float>(v) : 75.0f;
                _MESSAGE("Camera: player's world FOV %.0f, iso view FOV %.0f", g_baseFov, GetConfig().isoFov);
            }
            return g_baseFov;
        }

        float DistanceScale()
        {
            const float iso = GetConfig().isoFov;
            if (iso <= 0.0f)
                return 1.0f;
            return std::tan(BaseFov() * 0.5f * kDeg) / std::tan(iso * 0.5f * kDeg);
        }

        void SetFov(float fov)
        {
            if (std::fabs(fov - g_fovApplied) < 0.01f)
                return;
            g_fovApplied = fov;
            char line[32];
            std::snprintf(line, sizeof(line), "fov %.1f", fov);
            autotest::RunConsoleLine(line);
        }

        void ApplyRig()
        {
            PlayerCharacter* player = *g_thePlayer;
            void* sceneGraph = WorldSceneGraph();
            if (!player || !sceneGraph)
                return;
            auto getRoot = reinterpret_cast<GetCameraRootFn>(addr::BSSceneGraph_GetCameraRoot);
            void* root = getRoot(sceneGraph);
            if (!root)
                return;

            const Config& c = GetConfig();

            // The iso view must draw the third-person body. Anything that flips the
            // player to first person (scripts, DisablePlayerControls POV, F key) is undone.
            if (!player->bThirdPerson)
            {
                using SetFirstPersonFn = bool(__thiscall*)(void*, bool);
                reinterpret_cast<SetFirstPersonFn>(addr::PlayerCharacter_SetFirstPerson)(player, false);
            }

            // Ease yaw toward the snapped target so rotation reads as a smooth turn.
            const DWORD now = GetTickCount();
            const float dt = g_lastTick ? (std::min)(0.1f, (now - g_lastTick) / 1000.0f) : 0.0f;
            g_lastTick = now;
            const float blend = 1.0f - std::exp(-c.rotateSpeed * dt);
            g_yaw += (g_targetYaw - g_yaw) * (dt > 0 ? blend : 1.0f);

            // Face the player "up the screen" so W/A/S/D move up/left/down/right on screen.
            // Interim until click-to-move; the mouse no longer turns the player in this view.
            // Heading is always driven here so the mouse (now the cursor) never turns the player:
            // - walking to a clicked point: face the destination;
            // - WASD held: face up-screen so keys move relative to the screen;
            // - idle: keep whatever we faced last (no snap back after a click-move).
            float moveHeading;
            if (attack::HeadingOverride(moveHeading))
                g_idleHeading = moveHeading;
            else if (move::HeadingOverride(moveHeading))
                g_idleHeading = moveHeading;
            else if (c.faceMoveDirection && move::Steer(g_targetYaw, GameplayInput(), moveHeading))
                g_idleHeading = moveHeading;
            else if (c.lockHeadingToCamera && !c.faceMoveDirection && (!g_idleHeadingValid || ManualMoveHeld()))
                g_idleHeading = g_targetYaw;
            else if (!g_idleHeadingValid)
                g_idleHeading = g_targetYaw;
            g_idleHeadingValid = true;
            {
                using SetHeadingFn = void(__thiscall*)(void*, float);
                reinterpret_cast<SetHeadingFn>(addr::MobileObject_SetHeading)(player, g_idleHeading);
            }

            // A narrow lens from farther away flattens perspective toward the orthographic look of
            // pre-rendered isometric art; scale the distance so fDistance keeps the same framing.
            const float distance = g_distance * DistanceScale();
            const float pitch = c.pitchDegrees * kDeg;
            // Direction the camera looks: Bethesda yaw 0 = +Y (north), clockwise.
            const Vec3 dir = Normalize({ std::cos(pitch) * std::sin(g_yaw),
                                         std::cos(pitch) * std::cos(g_yaw),
                                         -std::sin(pitch) });
            const Vec3 focus = { player->posX, player->posY, player->posZ + c.focusHeight };
            const Vec3 pos = { focus.x - dir.x * distance,
                               focus.y - dir.y * distance,
                               focus.z - dir.z * distance };

            // The camera ROOT uses the game's object frame, not NiCamera's: local X = right,
            // Y = forward, Z = up (vanilla builds it as MakeZRotation(heading) * MakeXRotation(pitch)).
            // The NiCamera child below it carries the fixed turn into camera space.
            // Column j of the matrix = world direction of local axis j.
            const Vec3 right = Normalize(Cross(dir, { 0, 0, 1 }));
            const Vec3 up = Cross(right, dir);
            Mat33 rot{};
            rot.m[0][0] = right.x; rot.m[0][1] = dir.x; rot.m[0][2] = up.x;
            rot.m[1][0] = right.y; rot.m[1][1] = dir.y; rot.m[1][2] = up.y;
            rot.m[2][0] = right.z; rot.m[2][1] = dir.z; rot.m[2][2] = up.z;

            auto* base = static_cast<std::uint8_t*>(root);
            *reinterpret_cast<Mat33*>(base + kLocalRotate) = rot;
            *reinterpret_cast<Vec3*>(base + kLocalTranslate) = pos;

            NiUpdateDataStub data{};
            reinterpret_cast<NiUpdateFn>(addr::NiAVObject_Update)(root, data);

            g_rigPos = pos; g_rigDir = dir; g_rigRight = right; g_rigUp = up;
            g_rigValid = true;
            EnforceFarPlane();
        }

        // HUDMainMenu keeps its tiles in an array at +0x28; slot 65 is "ReticleCenter"
        // (decomp: src/fallout/interface/menus/hudmainmenu_ctx_variant.cpp). The HUD
        // rewrites its visibility on every HUD-mode change, so we hide it every frame.
        constexpr std::size_t kHudTilesOffset = 0x28;
        constexpr int kHudReticleTile = 65;
        constexpr std::uint32_t kTileValueVisible = 0x0FA3;
        using TileSetFloatFn = void(__thiscall*)(void* tile, std::uint32_t id, float value, bool propagate);

        void SetReticleVisible(bool visible)
        {
            void* hud = InterfaceManager::GetMenuByType(1004);
            if (!hud)
                return;
            void* tile = reinterpret_cast<void**>(static_cast<std::uint8_t*>(hud) + kHudTilesOffset)[kHudReticleTile];
            if (tile)
                reinterpret_cast<TileSetFloatFn>(addr::Tile_SetFloat)(tile, kTileValueVisible, visible ? 1.0f : 0.0f, true);
        }

        // DialogMenu singleton (0x011D9510, null when no conversation). The menu starts in
        // eCameraZoomIn and waits for the game's dialogue camera to frame the speaker's
        // face; with the iso rig on top that never finished and the text never showed.
        // So while it exists the game's own camera runs: the face close-up is our
        // talking head. +0x28 = DialogState.
        bool g_inDialogue = false;
        DWORD g_dialogueOpenedAt = 0;

        // The talking head is the game's own dialogue close-up, shot from the player's side. A
        // speaker who stays turned away (Pretty Sarah) showed the back of her head. Find the
        // speaker in DialogMenu (an Actor pointer among its first fields: Character vtable
        // 0x01086A6C) and, if they are standing and facing away, turn them to the player.
        Actor* DialogueSpeaker(const std::uint8_t* menu)
        {
            PlayerCharacter* player = *g_thePlayer;
            for (int off = 0x28; off < 0x180; off += 4)
            {
                __try
                {
                    auto* p = *reinterpret_cast<std::uint8_t* const*>(menu + off);
                    if (p && p != reinterpret_cast<std::uint8_t*>(player) &&
                        *reinterpret_cast<const std::uintptr_t*>(p) == 0x01086A6C)
                        return reinterpret_cast<Actor*>(p);
                }
                __except (EXCEPTION_EXECUTE_HANDLER) {}
            }
            return nullptr;
        }
        // A seated speaker can't turn (Pretty Sarah, sit/sleep state 4, -82 degrees off): instead
        // the camera goes round to their face side, at the same distance and height the game's
        // close-up used, looking at the head. Turning standing speakers (0.19.19) changed their
        // saved rotation, so the camera does it for everyone now.
        Actor* g_speaker = nullptr;
        bool g_speakerLogged = false;   // decided for this conversation (from the game's first shot)
        bool g_moveCam = false;
        float g_camDist = 0.0f, g_camRise = 0.0f;
        Vec3 g_camFwd = { 0.0f, 1.0f, 0.0f };
        void FindSpeaker()
        {
            // Wait for the game's zoom-in to settle (Doc's first shot was still 457 units out).
            if (g_speaker || GetTickCount() - g_dialogueOpenedAt < 600)
                return;
            const auto* menu = *reinterpret_cast<const std::uint8_t* const*>(0x011D9510);
            g_speaker = menu && *g_thePlayer ? DialogueSpeaker(menu) : nullptr;
        }
        // Head position: the "Bip01 Head" node's world translate when it is set and near the actor,
        // otherwise the actor's position plus a head height (heads6: the node read (0, 0, 0)).
        bool HeadPos(Actor* a, Vec3& out, bool& fromNode)
        {
            fromNode = false;
            const int sit = a->baseProcess ? a->baseProcess->GetSitSleepState() : 0;
            out = { a->posX, a->posY, a->posZ + (sit != 0 ? 100.0f : 120.0f) };
            NiNode* root = a->GetNiNode();
            if (!root)
                return true;
            void* n = nullptr;
            __try { n = root->GetObject("Bip01 Head"); }
            __except (EXCEPTION_EXECUTE_HANDLER) { n = nullptr; }
            if (!n)
                return true;
            const float* p = reinterpret_cast<const float*>(static_cast<std::uint8_t*>(n) + 0x8C);
            static int s_nodeLogs = 0;
            if (s_nodeLogs++ < 3)
                _MESSAGE("Camera:   head node %p reads (%.0f, %.0f, %.0f)", n, p[0], p[1], p[2]);
            if (!std::isfinite(p[0]) || !std::isfinite(p[2]) || (p[0] == 0.0f && p[1] == 0.0f && p[2] == 0.0f) ||
                std::fabs(p[0] - a->posX) > 150.0f || std::fabs(p[1] - a->posY) > 150.0f ||
                p[2] < a->posZ || p[2] > a->posZ + 200.0f)
                return true;
            out = { p[0], p[1], p[2] };
            fromNode = true;
            return true;
        }
        void FrameSpeaker()
        {
            FindSpeaker();
            Actor* a = g_speaker;
            void* sceneGraph = WorldSceneGraph();
            if (!a || !sceneGraph)
                return;
            void* root = reinterpret_cast<GetCameraRootFn>(addr::BSSceneGraph_GetCameraRoot)(sceneGraph);
            Vec3 head;
            bool headFromNode = false;
            if (!root || !HeadPos(a, head, headFromNode))
                return;
            auto* base = static_cast<std::uint8_t*>(root);
            // World position of the game's shot (+0x8C); the local one is relative to the root's
            // parent, which in the dialogue close-up isn't the world (heads6 read (-137, 87, 120)).
            const Vec3 cam = *reinterpret_cast<const Vec3*>(base + 0x8C);
            auto* parent = *reinterpret_cast<std::uint8_t**>(base + 0x18);
            // Facing: the actor's rendered root (seated actors face their chair, which rotZ may
            // not say); its local Y axis is forward (column 1 of the world rotation at +0x68).
            Vec3 fwd = { std::sin(a->rotZ), std::cos(a->rotZ), 0.0f };
            {
                const float* m = reinterpret_cast<const float*>(reinterpret_cast<std::uint8_t*>(a->GetNiNode()) + 0x68);
                const float fx = m[1], fy = m[4], len = std::sqrt(fx * fx + fy * fy);
                if (std::isfinite(len) && len > 0.5f && len < 1.5f)
                    fwd = { fx / len, fy / len, 0.0f };
            }
            const float hx = cam.x - head.x, hy = cam.y - head.y;
            const float flat = std::sqrt(hx * hx + hy * hy);
            if (flat < 1.0f)
                return;
            // Decide once, from the game's own first close-up (afterwards the root holds our shot).
            if (!g_speakerLogged)
            {
                g_speakerLogged = true;
                const float cosOff = (hx * fwd.x + hy * fwd.y) / flat;
                // Too far round, or so close the shot is from inside their head (Pretty Sarah: 24 units).
                g_moveCam = cosOff < 0.34f || flat < 60.0f;
                // A speaker turns their head to the player (heads8: Pretty Sarah's body faced south but
                // her face east, toward the player). Look from the player's side, 55 degrees round (a
                // three-quarter view) so the player's own body isn't in the way.
                if (g_moveCam)
                {
                    PlayerCharacter* pl = *g_thePlayer;
                    const float px = pl->posX - a->posX, py = pl->posY - a->posY;
                    const float pl2 = std::sqrt(px * px + py * py);
                    if (pl2 > 1.0f)
                    {
                        const float c = std::cos(0.96f), sn = std::sin(0.96f);
                        const float ux = px / pl2, uy = py / pl2;
                        g_camFwd = { ux * c - uy * sn, ux * sn + uy * c, 0.0f };
                    }
                    else
                        g_camFwd = fwd;
                }
                g_camRise = 6.0f;
                // In front of the face, but never through a wall or stair in between. Only placed
                // things count: her own hair and hat have no reference (heads7 stopped at 30 units).
                g_camDist = 80.0f;
                if (g_moveCam)
                {
                    const float o[3] = { head.x, head.y, head.z };
                    const float d[3] = { g_camFwd.x, g_camFwd.y, 0.0f };
                    static std::vector<picking::RayHit> hits;
                    picking::RayHits(o, d, g_camDist, hits);
                    for (const auto& h : hits)
                        if (h.ref && h.ref != reinterpret_cast<TESObjectREFR*>(a) &&
                            h.ref != reinterpret_cast<TESObjectREFR*>(*g_thePlayer) && h.distance > 20.0f)
                        {
                            g_camDist = (std::max)(45.0f, h.distance - 10.0f);
                            break;
                        }
                }
                _MESSAGE("Camera: speaker %08X, close-up camera %.0f degrees off their face (%.0f units away; "
                         "rotZ %.0f, rendered facing %.0f)%s, camera %.0f units in front",
                         a->refID, std::acos((std::max)(-1.0f, (std::min)(1.0f, cosOff))) * 57.2957795f, flat,
                         a->rotZ * 57.2957795f, std::atan2(fwd.x, fwd.y) * 57.2957795f,
                         g_moveCam ? ": moving the camera round to their face" : "", g_camDist);
            }
            if (!g_moveCam)
                return;
            static int s_frameLogs = 0;
            if (s_frameLogs < 6)
            {
                ++s_frameLogs;
                _MESSAGE("Camera:   head (%.0f, %.0f, %.0f) from %s, actor at (%.0f, %.0f, %.0f), camera root before our shot (%.0f, %.0f, %.0f)",
                         head.x, head.y, head.z, headFromNode ? "the head node" : "the actor position",
                         a->posX, a->posY, a->posZ, cam.x, cam.y, cam.z);
                _MESSAGE("Camera:   camera root parent %p", static_cast<void*>(parent));
            }
            const Vec3 pos = { head.x + g_camFwd.x * g_camDist, head.y + g_camFwd.y * g_camDist, head.z + g_camRise };
            const Vec3 dir = Normalize({ head.x - pos.x, head.y - pos.y, head.z - pos.z });
            const Vec3 right = Normalize(Cross(dir, { 0, 0, 1 }));
            const Vec3 up = Cross(right, dir);
            Mat33 rot{};
            rot.m[0][0] = right.x; rot.m[0][1] = dir.x; rot.m[0][2] = up.x;
            rot.m[1][0] = right.y; rot.m[1][1] = dir.y; rot.m[1][2] = up.y;
            rot.m[2][0] = right.z; rot.m[2][1] = dir.z; rot.m[2][2] = up.z;
            // World to the parent's frame: local = P^T (world - parent position), Rlocal = P^T R.
            Mat33 lr = rot;
            Vec3 lp = pos;
            if (parent)
            {
                const auto& P = *reinterpret_cast<const Mat33*>(parent + 0x68);
                const Vec3 pt = *reinterpret_cast<const Vec3*>(parent + 0x8C);
                const Vec3 w = { pos.x - pt.x, pos.y - pt.y, pos.z - pt.z };
                lp = { P.m[0][0] * w.x + P.m[1][0] * w.y + P.m[2][0] * w.z,
                       P.m[0][1] * w.x + P.m[1][1] * w.y + P.m[2][1] * w.z,
                       P.m[0][2] * w.x + P.m[1][2] * w.y + P.m[2][2] * w.z };
                for (int i = 0; i < 3; ++i)
                    for (int j = 0; j < 3; ++j)
                        lr.m[i][j] = P.m[0][i] * rot.m[0][j] + P.m[1][i] * rot.m[1][j] + P.m[2][i] * rot.m[2][j];
            }
            *reinterpret_cast<Mat33*>(base + kLocalRotate) = lr;
            *reinterpret_cast<Vec3*>(base + kLocalTranslate) = lp;
            NiUpdateDataStub data{};
            reinterpret_cast<NiUpdateFn>(addr::NiAVObject_Update)(root, data);
        }

        bool DialogueOpen()
        {
            const void* menu = *reinterpret_cast<void* const*>(0x011D9510);
            const bool open = menu != nullptr;
            if (open != g_inDialogue)
            {
                g_inDialogue = open;
                g_dialogueOpenedAt = GetTickCount();
                g_speaker = nullptr;
                g_speakerLogged = false;
                _MESSAGE("Camera: dialogue %s, %s", open ? "opened" : "closed",
                         open ? "handing the camera to the game's dialogue close-up" : "iso view back");
            }
            return open;
        }

        // The Pip-Boy pages (inventory, stats, map) draw on the first-person arm: while one is up the
        // game's own camera runs, or the Pip-Boy opens invisible (test 6).
        bool g_inPipBoy = false;
        bool PipBoyOpen()
        {
            // The menu objects outlive their pages (0.19.9 took "allocated" for "open" and never
            // showed the iso view): look at InterfaceManager's open-menu stack (+0x114, ids, 0-ended).
            auto* im = reinterpret_cast<std::uint8_t*>(InterfaceManager::GetSingleton());
            bool open = false;
            static bool s_wasMenu = false;
            static int s_stackLogs = 0;
            const bool menuMode = im && im[0x0C] != 1;
            if (menuMode)
            {
                const auto* stack = reinterpret_cast<const UInt32*>(im + 0x114);
                for (int i = 0; i < 10; ++i)   // no early stop at 0: entries can sit past a gap
                    if (stack[i] == kMenuType_Inventory || stack[i] == kMenuType_Stats || stack[i] == kMenuType_Map)
                        open = true;
                // Fallback: a Pip-Boy page's menu tile is up and visible.
                auto*** arr = reinterpret_cast<Tile***>(0x011F350C);
                if (!open && *arr)
                    for (UInt32 id : { (UInt32)kMenuType_Inventory, (UInt32)kMenuType_Stats, (UInt32)kMenuType_Map })
                        if (Tile* t = (*arr)[id - kMenuType_Min])
                            if (Tile::Value* v = t->GetValue(Tile::kTileValue_visible); v && v->num != 0.0f)
                                open = true;
                if (!s_wasMenu && s_stackLogs < 10)
                {
                    ++s_stackLogs;
                    _MESSAGE("Camera: menu mode %d, stack %u %u %u %u %u, Pip-Boy %s", im[0x0C], stack[0], stack[1],
                             stack[2], stack[3], stack[4], open ? "yes" : "no");
                }
            }
            s_wasMenu = menuMode;
            if (open != g_inPipBoy)
            {
                g_inPipBoy = open;
                _MESSAGE("Camera: Pip-Boy %s", open ? "opened, handing the camera to the game" : "closed, iso view back");
            }
            return open;
        }

        int g_cameraDepth = 0;
        void __fastcall Hook_UpdateCamera(void* player, void* /*edx*/, bool force, bool skip)
        {
            // Re-entry (equipping the Pip-Boy overflowed the stack, test run 7): the rig's own
            // SetFirstPerson(false) can update the camera again. Inner calls run vanilla only.
            if (g_cameraDepth > 0)
            {
                static int s_logs = 0;
                if (s_logs++ < 5)
                    _MESSAGE("Camera: UpdateCamera re-entered (depth %d), inner call left to the game", g_cameraDepth);
                reinterpret_cast<UpdateCameraFn>(g_detour.trampoline)(player, force, skip);
                return;
            }
            struct Depth { Depth() { ++g_cameraDepth; } ~Depth() { --g_cameraDepth; } } depth;
            reinterpret_cast<UpdateCameraFn>(g_detour.trampoline)(player, force, skip);
            HandleInput();
            const bool pip = PipBoyOpen();
            const bool rig = g_active && !DialogueOpen() && !pip;
            if (!rig)
            {
                float unused;
                move::Steer(0.0f, false, unused);   // lets go of the steering keys
                if (g_active && g_inDialogue && !pip && GetConfig().faceSpeaker)
                    FrameSpeaker();
            }
            if (rig)
            {
                ApplyRig();
                if (GetConfig().hideCrosshair)
                    SetReticleVisible(false);
            }
        }
    }

    namespace
    {
        // SceneGraph::GetFarDistance (0x008786B0): the sky/atmosphere update copies it into the
        // world camera's far plane. Indoors it is the cell's clip distance, capped by a constant
        // (5000 in Doc Mitchell's house, exactly the rig's distance at FOV 20).
        Detour g_farDetour;
        float __fastcall Hook_GetFarDistance(void* sceneGraph, void* /*edx*/)
        {
            float farDist = reinterpret_cast<float(__thiscall*)(void*)>(g_farDetour.trampoline)(sceneGraph);
            if (g_active && g_rigValid && !g_inDialogue)
            {
                const float want = g_distance * DistanceScale() + GetConfig().farMargin;
                static int s_logs = 0;
                if (farDist < want && s_logs++ < 4)
                    _MESSAGE("Camera: scene far distance %.0f raised to %.0f for the iso rig", farDist, want);
                if (farDist < want)
                    farDist = want;
            }
            return farDist;
        }
    }

    namespace
    {
        float ReadFloatSafe(const float* p)
        {
            __try { return *p; }
            __except (EXCEPTION_EXECUTE_HANDLER) { return 0.0f; }
        }
    }

    bool Install()
    {
        LogBytes("SceneGraph::GetFarDistance", 0x008786B0, 16);
        const bool farHooked = InstallDetour(g_farDetour, 0x008786B0, reinterpret_cast<void*>(&Hook_GetFarDistance),
                                             "SceneGraph::GetFarDistance");
        {
            // The interior cap GetFarDistance applies (0x010C26D8). If the hook could not go in,
            // raise the cap itself so a cell clip of 0 gives a far plane past the rig.
            auto* cap = reinterpret_cast<float*>(0x010C26D8);
            const float v = ReadFloatSafe(cap);
            _MESSAGE("Camera: interior far cap %.0f%s", v, farHooked ? "" : ", hook failed: raising it to 20000");
            DWORD old = 0;
            if (!farHooked && v > 0.0f && v < 20000.0f && VirtualProtect(cap, 4, PAGE_READWRITE, &old))
            {
                *cap = 20000.0f;
                VirtualProtect(cap, 4, old, &old);
            }
        }
        LogBytes("PlayerCharacter::UpdateCamera", addr::PlayerCharacter_UpdateCamera, 16);
        return InstallDetour(g_detour, addr::PlayerCharacter_UpdateCamera,
                             reinterpret_cast<void*>(&Hook_UpdateCamera), "PlayerCharacter::UpdateCamera");
    }

    void OnGameLoaded()
    {
        const Config& c = GetConfig();
        g_yaw = g_targetYaw = c.startYawDegrees * kDeg;
        g_distance = c.distance;
        g_lastTick = 0;
        g_idleHeadingValid = false;
        g_wheelLogs = 0;
        // The wheel hook goes in after DirectInput has its exclusive mouse (which hooks the wheel
        // itself and doesn't pass it on): low-level hooks run newest first, so ours sees it first.
        static bool s_wheelThread = false;
        if (c.wheelZoom && !s_wheelThread)
        {
            s_wheelThread = true;
            CloseHandle(CreateThread(nullptr, 0, WheelThread, nullptr, 0, nullptr));
        }
        SetActive(c.cameraEnabledOnLoad);
    }

    void UpdateFov()
    {
        const Config& c = GetConfig();
        if (c.isoFov <= 0.0f)
            return;
        // Same rule as the rig: iso FOV unless dialogue or a Pip-Boy page has the camera. Any
        // menu used to count, so a message box ("revise your character", tutorials, level up)
        // put FOV 75 on the far-back rig and the scene shrank to a speck behind the box.
        const bool dialogue = *reinterpret_cast<void* const*>(0x011D9510) != nullptr;
        const bool iso = g_active && !dialogue && !g_inPipBoy;
        if (!iso && g_fovApplied < 0.0f)
            return;   // never touched it: leave the player's FOV alone
        SetFov(iso ? c.isoFov : BaseFov());
    }

    bool IsActive() { return g_active; }
    bool InDialogue() { return g_inDialogue; }

    namespace
    {
        struct NiPoint3Raw { float x, y, z; };
        using ViewPointToRayFn = void(__thiscall*)(void* cam, float vx, float vy, NiPoint3Raw* origin,
                                                   NiPoint3Raw* dir);

        // SEH-guarded copy so probing a wrong guess can never crash the game.
        bool SafeRead(const void* src, void* dst, std::size_t n)
        {
            __try
            {
                std::memcpy(dst, src, n);
                return true;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                return false;
            }
        }

        bool SaneFrustum(const float* f)
        {
            return f[0] < -0.01f && f[1] > 0.01f && f[2] > 0.01f && f[3] < -0.01f &&
                   f[4] > 0.0f && f[5] > f[4] * 10.0f && f[1] < 20.0f && f[2] < 20.0f;
        }

        std::uint8_t* g_camera = nullptr;
        std::size_t g_frustumOffset = 0;
        bool g_cameraLogged = false;

        // The rendering NiCamera is the first child of the camera root.
        // Offsets differ between references (decomp vs xNVSE), so try the
        // candidates and keep the one whose frustum looks like a frustum and
        // whose world position matches the rig we just wrote.
        std::uint8_t* WorldCamera()
        {
            void* sceneGraph = WorldSceneGraph();
            if (!sceneGraph)
                return nullptr;
            auto getRoot = reinterpret_cast<GetCameraRootFn>(addr::BSSceneGraph_GetCameraRoot);
            auto* root = static_cast<std::uint8_t*>(getRoot(sceneGraph));
            std::uint8_t* candidates[4] = {};
            void** children = nullptr;
            if (root && SafeRead(root + 0xA0, &children, 4) && children)
                SafeRead(children, &candidates[0], 4);
            auto* sg = static_cast<std::uint8_t*>(sceneGraph);
            SafeRead(sg + 0xAC, &candidates[1], 4);
            SafeRead(sg + 0xDC, &candidates[2], 4);
            candidates[3] = root;
            const std::size_t offsets[2] = { 0xDC, 0xEC };
            for (int ci = 0; ci < 4; ++ci)
            {
                std::uint8_t* cam = candidates[ci];
                if (!cam)
                    continue;
                float world[3] = {};
                SafeRead(cam + 0x8C, world, sizeof(world));
                for (std::size_t off : offsets)
                {
                    float f[6] = {};
                    if (!SafeRead(cam + off, f, sizeof(f)))
                        continue;
                    const bool sane = SaneFrustum(f);
                    if (!g_cameraLogged)
                        _MESSAGE("Camera probe: cand %d %p +%X frustum %.3f %.3f %.3f %.3f n %.1f f %.0f world (%.0f %.0f %.0f) rig (%.0f %.0f %.0f)%s",
                                 ci, cam, static_cast<unsigned>(off), f[0], f[1], f[2], f[3], f[4], f[5],
                                 world[0], world[1], world[2], g_rigPos.x, g_rigPos.y, g_rigPos.z,
                                 sane ? " <- sane" : "");
                    if (sane && !g_camera)
                    {
                        g_camera = cam;
                        g_frustumOffset = off;
                    }
                }
            }
            g_cameraLogged = true;
            std::uint8_t* found = g_camera;
            g_camera = nullptr; // re-probe each call (cheap); keeps up with cell changes
            return found;
        }
    }

    float RigDistance()
    {
        return g_active ? g_distance * DistanceScale() : 0.0f;
    }

    bool RigPosition(float out[3])
    {
        if (!g_active || !g_rigValid)
            return false;
        out[0] = g_rigPos.x; out[1] = g_rigPos.y; out[2] = g_rigPos.z;
        return true;
    }

    bool GetFrustum(float out[6])
    {
        auto* camera = WorldCamera();
        if (!camera)
            return false;
        const float* f = reinterpret_cast<const float*>(camera + g_frustumOffset);
        for (int i = 0; i < 6; ++i) out[i] = f[i];
        return true;
    }

    // The iso rig sits ~5000 units from the player, but interiors draw only out to the room's
    // own clip distance (and fog mods change that further): the far plane then cut straight
    // through the room around the player, leaving floating wall shards and a void (0.19.4-0.19.6).
    // Only ever raised, never lowered.
    void EnforceFarPlane()
    {
        if (!g_active || !g_rigValid || g_inDialogue)
            return;
        auto* camera = WorldCamera();
        if (!camera)
            return;
        float* f = reinterpret_cast<float*>(camera + g_frustumOffset);
        const float want = g_distance * DistanceScale() + GetConfig().farMargin;
        static DWORD s_lastLog = 0;
        static int s_periodic = 0;
        if (GetTickCount() - s_lastLog > 2000 && s_periodic < 15)
        {
            s_lastLog = GetTickCount();
            ++s_periodic;
            _MESSAGE("Camera: far plane check: camera %p far %.0f near %.1f (want %.0f)", camera, f[5], f[4], want);
        }
        static float s_lastSeen = -1.0f;
        static int s_logs = 0;
        if (f[5] < want)
        {
            if (f[5] != s_lastSeen && s_logs++ < 12)
                _MESSAGE("Camera: far plane %.0f is short of the rig (%.0f + margin): raised to %.0f", f[5],
                         g_distance * DistanceScale(), want);
            s_lastSeen = f[5];
            f[5] = want;
        }
    }

    bool ScreenRay(float sx, float sy, float origin[3], float dirOut[3])
    {
        if (!g_active || !g_rigValid)
            return false;
        auto* camera = WorldCamera();
        if (!camera)
            return false;
        const float* frustum = reinterpret_cast<const float*>(camera + g_frustumOffset);
        const float l = frustum[0], r = frustum[1], t = frustum[2], b = frustum[3];
        const float vx = l + (r - l) * sx;          // left to right
        const float vy = t - (t - b) * sy;          // top to bottom
        // Let the camera build the ray from its own world transform, the way
        // NiCamera::WindowPointToRay does.
        NiPoint3Raw o{}, d{};
        reinterpret_cast<ViewPointToRayFn>(addr::NiCamera_ViewPointToRay)(camera, vx, vy, &o, &d);
        origin[0] = o.x; origin[1] = o.y; origin[2] = o.z;
        dirOut[0] = d.x; dirOut[1] = d.y; dirOut[2] = d.z;
        return true;
    }

    bool RigRay(float sx, float sy, float origin[3], float dirOut[3])
    {
        float f[6];
        if (!g_active || !g_rigValid || !GetFrustum(f))
            return false;
        const float vx = f[0] + (f[1] - f[0]) * sx;
        const float vy = f[2] - (f[2] - f[3]) * sy;
        const Vec3 d = Normalize({ g_rigDir.x + g_rigRight.x * vx + g_rigUp.x * vy,
                                   g_rigDir.y + g_rigRight.y * vx + g_rigUp.y * vy,
                                   g_rigDir.z + g_rigRight.z * vx + g_rigUp.z * vy });
        origin[0] = g_rigPos.x; origin[1] = g_rigPos.y; origin[2] = g_rigPos.z;
        dirOut[0] = d.x; dirOut[1] = d.y; dirOut[2] = d.z;
        return true;
    }

    void RotateSteps(int steps) { g_targetYaw += steps * 45.0f * kDeg; }

    void ZoomSteps(int steps)
    {
        const Config& c = GetConfig();
        g_distance = (std::min)(c.maxDistance, (std::max)(c.minDistance, g_distance - steps * c.zoomStep));
    }

    void SetActive(bool on)
    {
        if (on && !g_detour.installed)
            return;
        g_active = on;
        g_rigValid = false;
        if (!on && GetConfig().hideCrosshair)
            SetReticleVisible(true);
        if (!on)
        {
            move::Stop("camera off");
            attack::Cancel("camera off");
            occlusion::RestoreAll();
            turns::Reset();
            cursor::Hide();
        }
        // The isometric view needs the player's body drawn, so force third person.
        PlayerCharacter* player = *g_thePlayer;
        if (on && player && !player->bThirdPerson)
        {
            using SetFirstPersonFn = bool(__thiscall*)(void*, bool);
            reinterpret_cast<SetFirstPersonFn>(addr::PlayerCharacter_SetFirstPerson)(player, false);
        }
    }
}
