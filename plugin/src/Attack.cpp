#include "Attack.h"

#include <Windows.h>
#include <cmath>
#include <cstdint>
#include <cstdio>

#include "common/IDebugLog.h"
#include "nvse/GameObjects.h"
#include "nvse/GameForms.h"

#include "AutoTest.h"
#include "Cursor.h"
#include "Detour.h"
#include "Move.h"

namespace fnviso::attack
{
    namespace
    {
        // Projectile::Launch (cdecl). src/fallout/ai/combat/projectile.cpp
        constexpr std::uintptr_t kProjectileLaunch = 0x009BCA60;
        // ActionPoints::GetWeaponAttackActionPoints(TESObjectWEAP*, bool abVATS, bool abSpecial), cdecl.
        // src/staging/blk_00660000_od.cpp (applies the "adjust AP cost" perk entry).
        constexpr std::uintptr_t kWeaponAttackAP = 0x0066DCE0;
        // Actor::IsAttacking (thiscall): anim action 2..6. src/fallout/ai/actor.cpp
        constexpr std::uintptr_t kActorIsAttacking = 0x00894900;

        constexpr float kUnarmedCost = 20.0f;       // creature natural attacks, fallback
        constexpr float kMeleeRange = 150.0f;       // units, center to center
        constexpr DWORD kFaceMs = 200;              // turn toward the target before swinging
        constexpr DWORD kReadyMs = 700;             // after the weapon is out, before swinging
        constexpr DWORD kDrawMaxMs = 2500;          // give up waiting for the draw
        constexpr DWORD kPressMs = 250;             // how long the attack key is held
        constexpr DWORD kSwingTimeoutMs = 3000;
        constexpr DWORD kRetryAfterMs = 350;        // a swing shows up within a frame or two when the press lands
        constexpr int kMaxRetries = 2;              // the first press of a turn is often dropped (cause unknown)

        enum class Phase { Idle, Approach, Face, Draw, Press, Swing };

        Detour g_launch;
        Phase g_phase = Phase::Idle;
        Actor* g_target = nullptr;
        UInt32 g_targetId = 0;
        DWORD g_phaseStart = 0;
        bool g_sawAttack = false;
        int g_aimedShots = 0;
        DWORD g_drawnAt = 0;
        int g_retries = 0;

        PlayerCharacter* Player() { return *g_thePlayer; }

        void SetPhase(Phase p)
        {
            // Let the game see the attack key from the moment we turn to face the
            // target: a press in the same frame as EnableKey was being dropped.
            if (p == Phase::Face)
                cursor::PassAttackKey(true);
            g_phase = p;
            g_phaseStart = GetTickCount();
        }

        bool TargetCenter(Actor* t, float out[3])
        {
            if (!t)
                return false;
            if (NiNode* n = t->GetNiNode())
            {
                // NiAVObject world bound center (+0x20), radius (+0x2C).
                const float* c = reinterpret_cast<const float*>(reinterpret_cast<std::uint8_t*>(n) + 0x20);
                if (std::isfinite(c[0]) && std::isfinite(c[1]) && std::isfinite(c[2]) &&
                    std::fabs(c[0] - t->posX) < 1000.0f && std::fabs(c[1] - t->posY) < 1000.0f)
                {
                    out[0] = c[0]; out[1] = c[1]; out[2] = c[2];
                    return true;
                }
            }
            out[0] = t->posX; out[1] = t->posY; out[2] = t->posZ + 60.0f;
            return true;
        }

        float Dist2D(TESObjectREFR* a, TESObjectREFR* b)
        {
            const float dx = a->posX - b->posX, dy = a->posY - b->posY;
            return std::sqrt(dx * dx + dy * dy);
        }

        bool IsMelee(TESObjectWEAP* w) { return !w || w->eWeaponType <= 2; }

        void PressAttack(bool down)
        {
            if (down)
            {
                cursor::PassAttackKey(true);
                autotest::RunConsoleLine("HoldKey 256");
            }
            else
                autotest::RunConsoleLine("ReleaseKey 256");
        }

        void Finish()
        {
            cursor::PassAttackKey(false);
            g_phase = Phase::Idle;
            g_target = nullptr;
        }

        using LaunchFn = void*(__cdecl*)(void*, void*, void*, void*, float, float, float, float, float, void*, void*,
                                         int, int, float, float, void*);

        // Player shots during one of our attacks go at the target's body instead
        // of along the third-person weapon node. The spread offsets the game
        // already rolled (afSpreadHeading/Looking) are kept, so a low skill still misses.
        void* __cdecl Hook_Launch(void* proj, void* shooter, void* cc, void* weap, float ox, float oy, float oz,
                                  float zAngle, float xAngle, void* pick, void* homing, int alwaysHit, int noDamage,
                                  float spreadHeading, float spreadLooking, void* cell)
        {
            if (shooter && shooter == Player() && g_target &&
                (g_phase == Phase::Press || g_phase == Phase::Swing))
            {
                float c[3];
                if (TargetCenter(g_target, c))
                {
                    const float dx = c[0] - ox, dy = c[1] - oy, dz = c[2] - oz;
                    const float len = std::sqrt(dx * dx + dy * dy + dz * dz);
                    if (len > 1.0f)
                    {
                        zAngle = std::atan2(dx, dy) + spreadHeading;
                        xAngle = -std::asin(dz / len) + spreadLooking;
                        if (g_aimedShots++ == 0)
                            _MESSAGE("Attack: shot aimed at %08X, %.0f units, spread %.2f/%.2f deg", g_targetId, len,
                                     spreadHeading * 57.2958f, spreadLooking * 57.2958f);
                    }
                }
            }
            return reinterpret_cast<LaunchFn>(g_launch.trampoline)(proj, shooter, cc, weap, ox, oy, oz, zAngle,
                                                                   xAngle, pick, homing, alwaysHit, noDamage,
                                                                   spreadHeading, spreadLooking, cell);
        }

        float SafeWeaponCost(TESObjectWEAP* w)
        {
            using Fn = float(__cdecl*)(TESObjectWEAP*, bool, bool);
            __try
            {
                return reinterpret_cast<Fn>(kWeaponAttackAP)(w, true, false);
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                return -1.0f;
            }
        }
    }

    bool Install()
    {
        LogBytes("Projectile::Launch", kProjectileLaunch, 16);
        const bool ok = InstallDetour(g_launch, kProjectileLaunch, reinterpret_cast<void*>(&Hook_Launch),
                                      "Projectile::Launch");
        _MESSAGE("Attack hooks: projectile aim %d", ok);
        return ok;
    }

    float CostFor(Actor* actor)
    {
        if (!actor)
            return kUnarmedCost;
        TESObjectWEAP* w = actor->GetEquippedWeapon();
        if (!w)
            return kUnarmedCost;
        float c = SafeWeaponCost(w);
        if (!(c > 0.0f) || c > 200.0f)
            c = w->AP > 0.0f ? w->AP : kUnarmedCost;
        return c;
    }

    bool IsAttacking(Actor* actor)
    {
        if (!actor)
            return false;
        using Fn = bool(__thiscall*)(Actor*);
        __try
        {
            return reinterpret_cast<Fn>(kActorIsAttacking)(actor);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    bool Busy() { return g_phase != Phase::Idle; }

    void Cancel(const char* why)
    {
        if (g_phase == Phase::Idle)
            return;
        if (g_phase == Phase::Press)
            PressAttack(false);
        if (g_phase == Phase::Approach)
            move::Stop("attack cancelled");
        _MESSAGE("Attack: cancelled (%s)", why);
        Finish();
    }

    bool Start(Actor* target)
    {
        PlayerCharacter* player = Player();
        if (!player || !target || target == reinterpret_cast<Actor*>(player))
            return false;
        if (g_phase != Phase::Idle)
        {
            _MESSAGE("Attack: already attacking");
            return false;
        }
        g_target = target;
        g_targetId = target->refID;
        g_sawAttack = false;
        g_aimedShots = 0;
        g_retries = 0;
        TESObjectWEAP* w = player->GetEquippedWeapon();
        const float dist = Dist2D(player, target);
        _MESSAGE("Attack: %08X at %.0f units with %s (cost %.0f AP)", g_targetId, dist,
                 w ? "weapon" : "unarmed", CostFor(player));
        if (IsMelee(w) && dist > kMeleeRange)
        {
            const float p[3] = { target->posX, target->posY, target->posZ };
            move::Start(p);
            SetPhase(Phase::Approach);
        }
        else
            SetPhase(Phase::Face);
        return true;
    }

    bool HeadingOverride(float& heading)
    {
        PlayerCharacter* player = Player();
        if (g_phase == Phase::Idle || g_phase == Phase::Approach || !g_target || !player)
            return false;
        heading = std::atan2(g_target->posX - player->posX, g_target->posY - player->posY);
        return true;
    }

    void Update()
    {
        if (g_phase == Phase::Idle)
            return;
        PlayerCharacter* player = Player();
        if (!player || !g_target)
        {
            Cancel("no player/target");
            return;
        }
        const DWORD now = GetTickCount();
        const DWORD inPhase = now - g_phaseStart;
        switch (g_phase)
        {
        case Phase::Approach:
            if (Dist2D(player, g_target) <= kMeleeRange)
            {
                move::Stop("in melee range");
                SetPhase(Phase::Face);
            }
            else if (!move::IsMoving())
                Cancel("could not reach target");
            break;
        case Phase::Face:
            if (inPhase >= kFaceMs)
            {
                if (!player->IsWeaponOut())
                {
                    autotest::RunConsoleLine("player.SetAlert 1");
                    g_drawnAt = 0;
                    SetPhase(Phase::Draw);
                }
                else
                {
                    PressAttack(true);
                    SetPhase(Phase::Press);
                }
            }
            break;
        case Phase::Draw:
            // Wait for the draw to finish (weapon out), then a beat for the ready pose.
            if (player->IsWeaponOut() && !g_drawnAt)
                g_drawnAt = now;
            if ((g_drawnAt && now - g_drawnAt >= kReadyMs) || inPhase >= kDrawMaxMs)
            {
                PressAttack(true);
                SetPhase(Phase::Press);
            }
            break;
        case Phase::Press:
            if (IsAttacking(player))
                g_sawAttack = true;
            if (inPhase >= kPressMs)
            {
                PressAttack(false);
                SetPhase(Phase::Swing);
            }
            break;
        case Phase::Swing:
            if (IsAttacking(player))
                g_sawAttack = true;
            else if (!g_sawAttack && inPhase >= kRetryAfterMs && g_retries < kMaxRetries)
            {
                // The press was swallowed (still in a draw/stance transition): one more try.
                ++g_retries;
                _MESSAGE("Attack: no swing seen, pressing again (%d)", g_retries);
                PressAttack(true);
                SetPhase(Phase::Press);
                break;
            }
            else if (g_sawAttack || inPhase >= kRetryAfterMs)
            {
                _MESSAGE("Attack: done (%s, %d shots aimed)", g_sawAttack ? "attack seen" : "no attack anim",
                         g_aimedShots);
                Finish();
                break;
            }
            if (inPhase >= kSwingTimeoutMs)
                Cancel("swing timeout");
            break;
        default:
            break;
        }
    }
}
