#include "Attack.h"

#include <Windows.h>
#include <cmath>
#include <cstdint>
#include <algorithm>
#include <cstdio>

#include "common/IDebugLog.h"
#include "nvse/GameObjects.h"
#include "nvse/GameForms.h"
#include "nvse/NiObjects.h"
#include "nvse/NiPoint.h"

#include "AutoTest.h"
#include "BottomBar.h"
#include "Config.h"
#include "Cursor.h"
#include "Detour.h"
#include "Move.h"
#include "Turns.h"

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
        // Actor::FindMeleeTarget (thiscall, returns the ref the swing connects with).
        // Called from Actor::MeleeAttack 0x00899200. src/fallout/ai/actor.cpp
        constexpr std::uintptr_t kFindMeleeTarget = 0x008990F0;

        constexpr float kUnarmedCost = 20.0f;       // creature natural attacks, fallback
        constexpr float kMeleeRange = 150.0f;       // units, center to center
        constexpr DWORD kFaceMs = 200;              // turn toward the target before swinging
        constexpr DWORD kReadyMs = 450;             // after the weapon is out, before swinging
        constexpr DWORD kDrawTapMs = 150;           // attack-key tap that draws a holstered weapon
        constexpr DWORD kDrawMaxMs = 2500;          // give up waiting for the draw
        constexpr DWORD kPressMs = 250;             // how long the attack key is held
        constexpr DWORD kRangedHoldMaxMs = 600;     // longest trigger hold waiting for a shot
        constexpr DWORD kSwingTimeoutMs = 3000;
        constexpr DWORD kRetryAfterMs = 300;        // a swing shows up within a frame or two when the press lands
        constexpr int kMaxRetries = 2;              // the first press of a turn is often dropped (cause unknown)

        enum class Phase { Idle, Approach, Face, Draw, Press, Swing };

        Detour g_launch;
        Detour g_findMelee;
        int g_meleeWhiffs = 0;
        int g_forceChance = -1;
        Phase g_phase = Phase::Idle;
        Actor* g_target = nullptr;
        UInt32 g_targetId = 0;
        DWORD g_phaseStart = 0;
        bool g_sawAttack = false;
        int g_aimedShots = 0;
        bool g_willHit = true;          // rolled once per attack (ranged)
        float g_missYaw = 0.0f, g_missPitch = 0.0f;
        int g_lastChance = 0;
        DWORD g_drawnAt = 0;
        int g_retries = 0;
        bool g_drawKeyDown = false;
        float g_targetHpBefore = 0.0f;
        // Everyone else in the fight too: a swing or a stray shot can land on a
        // different foe than the one clicked, and the log should name the one hurt.
        constexpr int kMaxSnap = 16;
        Actor* g_snapActor[kMaxSnap] = {};
        float g_snapHp[kMaxSnap] = {};
        int g_snapCount = 0;
        int g_aimPart = -1;             // body part of the current attack, -1 = not aimed
        // Free shot: out of combat, at a point (a bottle on a fence, a can, a barrel) instead of an actor.
        bool g_free = false;
        float g_point[3] = {};
        TESObjectREFR* g_freeRef = nullptr;
        TESObjectCELL* g_freeCell = nullptr;
        float g_freeRefPos[3] = {};

        // Bottles and cans on Sunny's fence (Back in the Saddle) must break when shot. The
        // projectile can graze a tiny target and leave it standing, so a shot at one that left it
        // where it was counts as a hit: the object takes the damage directly.
        // Knock-off for an assured hit: the bottle tips over and drops off the fence away from
        // the shooter, as a bullet would knock it (Sunny's bottles don't break in the base game).
        struct Topple
        {
            TESObjectREFR* ref = nullptr;
            float from[3] = {}, to[3] = {};
            float rotX0 = 0;
            int frame = 0;
        } g_topple;
        constexpr int kToppleFrames = 18;

        bool GroundUnder(TESObjectREFR* ref, float x, float y, float& z)
        {
            TESObjectCELL* c = ref->parentCell;
            if (!c || !c->worldSpace || c->cellState != TESObjectCELL::kCellLoadState_Attached || !c->land)
                return false;
            using HFn = bool(__thiscall*)(TESObjectCELL*, const NiPoint3*, float*);
            NiPoint3 pt;
            pt.x = x; pt.y = y; pt.z = 0.0f;
            __try
            {
                return reinterpret_cast<HFn>(0x005547C0)(c, &pt, &z) && z != 0.0f;
            }
            __except (1)
            {
                return false;
            }
        }

        void StartTopple(TESObjectREFR* ref, float fromX, float fromY)
        {
            float dx = ref->posX - fromX, dy = ref->posY - fromY;
            const float len = std::sqrt(dx * dx + dy * dy);
            if (len < 1.0f) { dx = 0; dy = 1; } else { dx /= len; dy /= len; }
            g_topple.ref = ref;
            g_topple.frame = 0;
            g_topple.rotX0 = ref->rotX;
            g_topple.from[0] = ref->posX; g_topple.from[1] = ref->posY; g_topple.from[2] = ref->posZ;
            // The reference's position isn't updated while physics moves the object (a placed
            // bottle that fell to the ground still reads its drop height): start from the
            // rendered position instead.
            if (NiNode* n = ref->GetNiNode())
            {
                const float* t = reinterpret_cast<const float*>(reinterpret_cast<std::uint8_t*>(n) + 0x8C);
                if (std::isfinite(t[2]) && std::fabs(t[0] - ref->posX) < 300.0f && std::fabs(t[2] - ref->posZ) < 300.0f)
                    { g_topple.from[0] = t[0]; g_topple.from[1] = t[1]; g_topple.from[2] = t[2]; }
            }
            g_topple.to[0] = g_topple.from[0] + dx * 30.0f;
            g_topple.to[1] = g_topple.from[1] + dy * 30.0f;
            // Ends a little higher, on its side, so the physics drops it onto whatever is below
            // (placing it on the ground on its side pushed it into the terrain and it fell through).
            g_topple.to[2] = g_topple.from[2] + 12.0f;
            _MESSAGE("Attack: %08X knocked off: (%.0f, %.0f, %.0f) -> (%.0f, %.0f, %.0f)", ref->refID, g_topple.from[0], g_topple.from[1],
                     g_topple.from[2], g_topple.to[0], g_topple.to[1], g_topple.to[2]);
        }

        void TickTopple()
        {
            TESObjectREFR* r = g_topple.ref;
            if (!r)
                return;
            if (r->parentCell == nullptr || (r->flags & 0x800))
            {
                g_topple.ref = nullptr;
                return;
            }
            const int f = ++g_topple.frame;
            const float t = static_cast<float>(f) / kToppleFrames;
            // Up a little, then falling (a short arc), while it tips over.
            const float arc = 8.0f * std::sin(t * 3.14159f);
            using SetPosFn = void(__cdecl*)(TESObjectREFR*, char, float);
            const auto setPos = reinterpret_cast<SetPosFn>(0x005C0740);
            setPos(r, 'X', g_topple.from[0] + (g_topple.to[0] - g_topple.from[0]) * t);
            setPos(r, 'Y', g_topple.from[1] + (g_topple.to[1] - g_topple.from[1]) * t);
            setPos(r, 'Z', g_topple.from[2] + (g_topple.to[2] - g_topple.from[2]) * t + arc);
            if (f == 1)
            {
                char line[64];
                std::snprintf(line, sizeof(line), "%08X.SetAngle X %.0f", r->refID,
                              g_topple.rotX0 * 57.29578f + 90.0f);
                autotest::RunConsoleLine(line);
            }
            if (f >= kToppleFrames)
                g_topple.ref = nullptr;
        }

        void AssureHit(TESObjectREFR* ref)
        {
            if (!ref || !cursor::IsTarget(ref))
                return;
            const float moved = std::fabs(ref->posX - g_freeRefPos[0]) + std::fabs(ref->posY - g_freeRefPos[1]) +
                                std::fabs(ref->posZ - g_freeRefPos[2]);
            if (moved > 1.0f)
            {
                _MESSAGE("Attack: %08X was hit (moved %.0f units)", ref->refID, moved);
                return;
            }
            // Tell the object's script it was hit, as the engine does when a bullet connects
            // (Sunny's bottles count in an OnHit block), then damage it (breakable ones break).
            using MarkFn = bool(__cdecl*)(TESForm* target, BaseExtraList* extra, UInt32 eventMask);
            constexpr std::uintptr_t kMarkScriptEvent = 0x005AC750;   // MarkBaseExtraListScriptEvent
            PlayerCharacter* player = *g_thePlayer;
            TESObjectWEAP* w = player ? player->GetEquippedWeapon() : nullptr;
            const bool onHit = reinterpret_cast<MarkFn>(kMarkScriptEvent)(player, &ref->extraDataList, 0x80);
            const bool onHitWith = w && reinterpret_cast<MarkFn>(kMarkScriptEvent)(w, &ref->extraDataList, 0x100);
            char line[64];
            std::snprintf(line, sizeof(line), "%08X.DamageObject 1000", ref->refID);
            autotest::RunConsoleLine(line);
            _MESSAGE("Attack: %08X still in place after the shot: applied the hit (OnHit %d, OnHitWith %d, %s)", ref->refID,
                     onHit ? 1 : 0, onHitWith ? 1 : 0, line);
            if (player && !(ref->flags & 0x800) && ref->GetNiNode())
                StartTopple(ref, player->posX, player->posY);
        }
        bool HasTarget() { return g_target != nullptr || g_free; }

        struct Part { const char* name; int modifier; const char* nodes[3]; };
        const Part kPartList[kParts] = {
            { "Head",      -40, { "Bip01 Head", "Bip01 Neck1", "Bip01 Neck" } },
            { "Torso",       0, { "Bip01 Spine2", "Bip01 Spine1", "Bip01 Spine" } },
            { "Left Arm",  -30, { "Bip01 L UpperArm", "Bip01 L Forearm", nullptr } },
            { "Right Arm", -30, { "Bip01 R UpperArm", "Bip01 R Forearm", nullptr } },
            { "Left Leg",  -20, { "Bip01 L Thigh", "Bip01 L Calf", nullptr } },
            { "Right Leg", -20, { "Bip01 R Thigh", "Bip01 R Calf", nullptr } },
        };

        // Skeleton node of a body part (NiAVObject::GetObject by name), or null.
        void* FindPartNode(Actor* t, int part)
        {
            if (!t || part < 0 || part >= kParts)
                return nullptr;
            NiNode* root = t->GetNiNode();
            if (!root)
                return nullptr;
            for (const char* name : kPartList[part].nodes)
            {
                if (!name)
                    break;
                void* n = nullptr;
                __try
                {
                    n = root->GetObject(name);
                }
                __except (EXCEPTION_EXECUTE_HANDLER)
                {
                    n = nullptr;
                }
                if (n)
                    return n;
            }
            return nullptr;
        }

        // World position of a node: NiAVObject world transform translate at +0x8C (+0x88 was a rotation element).
        bool NodeWorldPos(void* node, const Actor* t, float out[3])
        {
            const float* p = reinterpret_cast<const float*>(static_cast<std::uint8_t*>(node) + 0x8C);
            if (!std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2]) ||
                std::fabs(p[0] - t->posX) > 400.0f || std::fabs(p[1] - t->posY) > 400.0f)
                return false;
            out[0] = p[0]; out[1] = p[1]; out[2] = p[2];
            return true;
        }
        DWORD g_startTick = 0;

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
            if (g_aimPart >= 0)
                if (void* node = FindPartNode(t, g_aimPart))
                    if (NodeWorldPos(node, t, out))
                        return true;
            if (NiNode* n = t->GetNiNode())
            {
                // NiAVObject world bound: NiSphere* at +0x20 (centre xyz, radius).
                const float* c = *reinterpret_cast<const float* const*>(reinterpret_cast<std::uint8_t*>(n) + 0x20);
                if (c && std::isfinite(c[0]) && std::isfinite(c[1]) && std::isfinite(c[2]) &&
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
            g_aimPart = -1;
            g_free = false;
            g_freeRef = nullptr;
            cursor::PassAttackKey(false);
            g_phase = Phase::Idle;
            g_target = nullptr;
        }

        constexpr float kGravity = 9.8f * 69.99f;   // game units / s^2 (Havok gravity, 70 units a metre)
        constexpr float kMinLob = 0.70f;            // ~40 degrees: a Fallout-style lob that clears fences and porches
        // Measured over five test throws (0.28 to 0.46): what's thrown by hand leaves at
        // about 0.37 of the projectile's listed speed. Each throw refines it per projectile.
        constexpr float kThrowScale = 0.37f;
        constexpr float kThrowGravity = 0.6f;
        UInt32 g_lobRef = 0;
        DWORD g_lobAt = 0, g_lobNext = 0;
        float g_lobAim[3] = {};
        // Thrown weapons leave the hand slower than the projectile's speed says (measured
        // about 0.4x for dynamite). Learned from each throw's first moments, per projectile.
        const void* g_lobForm = nullptr;
        float g_lobScale = 1.0f, g_lobExpect = 0.0f;   // horizontal speed we asked for
        float g_lobFirst[3] = {};
        DWORD g_lobFirstAt = 0;
        struct ThrowScale { const void* form; float scale; };
        ThrowScale g_throwScales[8] = {};
        float LearnedScale(const void* form)
        {
            for (auto& t : g_throwScales)
                if (t.form == form)
                    return t.scale;
            return kThrowScale;
        }
        void Learn(const void* form, float scale)
        {
            for (auto& t : g_throwScales)
                if (t.form == form || !t.form)
                {
                    t.form = form;
                    t.scale = scale;
                    return;
                }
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
            BGSProjectile* lobProj = nullptr;
            float lobSpeed = 0.0f;
            if (shooter && shooter == Player() && HasTarget() &&
                (g_phase == Phase::Press || g_phase == Phase::Swing))
            {
                float c[3] = { g_point[0], g_point[1], g_point[2] };
                if (g_free || TargetCenter(g_target, c))
                {
                    const float dx = c[0] - ox, dy = c[1] - oy, dz = c[2] - oz;
                    const float len = std::sqrt(dx * dx + dy * dy + dz * dz);
                    if (len > 1.0f)
                    {
                        // A rolled hit goes straight at the body: the game's own spread (0.5 degrees and
                        // up) made rolled hits slip past small creatures; the Fallout roll already decided.
                        if (g_willHit && !g_free)
                            spreadHeading = spreadLooking = 0.0f;
                        zAngle = std::atan2(dx, dy) + spreadHeading + (g_willHit ? 0.0f : g_missYaw);
                        xAngle = -std::asin(dz / len) + spreadLooking + (g_willHit ? 0.0f : g_missPitch);
                        // Arcing projectiles (thrown dynamite and grenades, launchers): lob them so
                        // the arc lands on the point instead of falling short of a straight aim.
                        const auto* pf = static_cast<const BGSProjectile*>(proj);
                        const auto* wf = static_cast<const TESObjectWEAP*>(weap);
                        const bool thrown = wf && (wf->eWeaponType == TESObjectWEAP::kWeapType_OneHandGrenade ||
                                                   wf->eWeaponType == TESObjectWEAP::kWeapType_OneHandThrown);
                        // Thrown dynamite falls slower than full gravity (measured: its arc peaked right over
                        // a 500-unit target and landed 400 past it, about 0.6 g).
                        const float grav = pf && pf->gravity > 0.01f ? pf->gravity * kGravity * (thrown ? kThrowGravity : 1.0f) : 0.0f;
                        if (grav > 0.0f && pf->speed > 1.0f)
                        {
                            const float v2 = pf->speed * pf->speed, x = std::sqrt(dx * dx + dy * dy);
                            const float disc = v2 * v2 - grav * (grav * x * x + 2.0f * dz * v2);
                            float theta = disc >= 0.0f && x > 1.0f ? std::atan((v2 - std::sqrt(disc)) / (grav * x))
                                                                   : 0.7854f;   // out of reach: 45 degrees, as far as it goes
                            // A flat (or downhill) low solution skims the ground and stops short when it
                            // first touches: throw it up at least kMinLob and slow it to match, so it drops
                            // onto the point instead of bouncing along.
                            // Only for things thrown by hand: a launcher's fast shell slowed to a lob
                            // just pops at the muzzle (seen with the 40640-speed grenade round).
                            if (thrown && disc >= 0.0f && x > 1.0f && theta < kMinLob)
                            {
                                const float ct = std::cos(kMinLob), h = x * std::tan(kMinLob) - dz;
                                if (h > 1.0f)
                                {
                                    lobSpeed = std::sqrt(grav * x * x / (2.0f * ct * ct * h));
                                    theta = kMinLob;
                                }
                            }
                            g_lobExpect = 0.0f;
                            if (lobSpeed > 0.0f)
                            {
                                g_lobExpect = lobSpeed * std::cos(theta);
                                g_lobScale = LearnedScale(pf);
                                lobSpeed /= g_lobScale;   // ask for more so what comes out is right
                            }
                            xAngle = -theta + spreadLooking + (g_willHit ? 0.0f : g_missPitch);
                            if (thrown)
                                lobProj = const_cast<BGSProjectile*>(pf);
                            if (g_aimedShots == 0 && thrown)
                                _MESSAGE("Attack: lobbed (speed %.0f -> %.0f, gravity %.2f): %.1f deg up for %.0f units, %.0f down%s",
                                         pf->speed, lobSpeed > 0.0f ? lobSpeed : pf->speed, pf->gravity, theta * 57.2958f,
                                         x, -dz, disc >= 0.0f ? "" : " (out of reach)");
                            g_lobAim[0] = c[0], g_lobAim[1] = c[1], g_lobAim[2] = c[2];
                        }
                        if (g_aimedShots == 0)
                            _MESSAGE("Attack: launch proj %08X weap %08X (type %d), alwaysHit %d noDamage %d", pf ? pf->refID : 0u,
                                     wf ? wf->refID : 0u, wf ? wf->eWeaponType : -1, alwaysHit, noDamage);
                        if (g_aimedShots++ == 0)
                            _MESSAGE("Attack: shot aimed at %08X from (%.0f, %.0f, %.0f) to (%.0f, %.0f, %.0f), %.0f units, spread %.2f/%.2f deg, %s (%d%%)", g_targetId,
                                     ox, oy, oz, c[0], c[1], c[2], len, spreadHeading * 57.2958f, spreadLooking * 57.2958f,
                                     g_willHit ? "hit roll" : "MISS roll", g_lastChance);
                    }
                }
            }
            // A missed roll also lands no damage: beam weapons (lasers) can still clip a
            // target near the muzzle even when aimed wide.
            if (shooter && shooter == Player() && HasTarget() && !g_willHit &&
                (g_phase == Phase::Press || g_phase == Phase::Swing))
            {
                noDamage = 1;
                homing = nullptr;
            }
            const float savedSpeed = lobProj ? lobProj->speed : 0.0f;
            if (lobProj && lobSpeed > 0.0f)
                lobProj->speed = lobSpeed;
            void* out = reinterpret_cast<LaunchFn>(g_launch.trampoline)(proj, shooter, cc, weap, ox, oy, oz, zAngle,
                                                                        xAngle, pick, homing, alwaysHit, noDamage,
                                                                        spreadHeading, spreadLooking, cell);
            if (lobProj)
            {
                lobProj->speed = savedSpeed;
                // Follow it for a few seconds: where it really lands, and whether it goes off.
                auto* r = static_cast<TESObjectREFR*>(out);
                g_lobRef = r ? r->refID : 0;
                g_lobAt = GetTickCount();
                g_lobNext = g_lobAt;
                g_lobForm = lobProj;
                g_lobFirstAt = 0;
            }
            return out;
        }

        // Thrown-projectile tracker (diagnostics): logs the flight every 250 ms for 6 s.
        void TickLob()
        {
            if (!g_lobRef)
                return;
            const DWORD now = GetTickCount();
            if (now < g_lobNext)
                return;
            auto* r = static_cast<TESObjectREFR*>(LookupFormByID(g_lobRef));
            const unsigned ms = now - g_lobAt;
            if (!r || r->parentCell == nullptr || (r->flags & 0x820))
            {
                _MESSAGE("Attack: thrown %08X gone after %u ms (exploded or removed)", g_lobRef, ms);
                g_lobRef = 0;
                return;
            }
            float p[3] = { r->posX, r->posY, r->posZ };
            if (NiNode* n = r->GetNiNode())
            {
                // World translate is at +0x88 on most nodes; the thrown dynamite's root read one
                // float later (x came out as 0/1). Take whichever lines up with the reference.
                const float* t = reinterpret_cast<const float*>(reinterpret_cast<std::uint8_t*>(n) + 0x88);
                for (int k = 0; k < 2; ++k, ++t)
                    if (std::isfinite(t[0]) && std::isfinite(t[2]) && std::fabs(t[0] - r->posX) < 3000.0f &&
                        std::fabs(t[1] - r->posY) < 3000.0f)
                    {
                        p[0] = t[0], p[1] = t[1], p[2] = t[2];
                        break;
                    }
            }
            // The first ~150 ms (still in the air): measure how fast it really left the hand.
            if (!g_lobFirstAt)
            {
                g_lobFirst[0] = p[0], g_lobFirst[1] = p[1], g_lobFirst[2] = p[2];
                g_lobFirstAt = now;
                g_lobNext = now;   // next frame
                return;
            }
            if (g_lobFirstAt != 1 && now - g_lobFirstAt >= 120)
            {
                const float hx = p[0] - g_lobFirst[0], hy = p[1] - g_lobFirst[1];
                const float v = std::sqrt(hx * hx + hy * hy) * 1000.0f / static_cast<float>(now - g_lobFirstAt);
                if (g_lobExpect > 1.0f && v > 1.0f)
                {
                    const float actual = v / (g_lobExpect / g_lobScale);   // relative to the speed we set
                    _MESSAGE("Attack: thrown %08X left the hand at %.0f units/s across (wanted %.0f): scale %.2f",
                             g_lobRef, v, g_lobExpect, actual);
                    if (actual > 0.1f && actual < 1.5f)
                        Learn(g_lobForm, 0.5f * (LearnedScale(g_lobForm) + actual));
                }
                g_lobFirstAt = 1;
            }
            if (g_lobFirstAt != 1)
            {
                g_lobNext = now;
                return;
            }
            g_lobNext = now + 250;
            const float ex = p[0] - g_lobAim[0], ey = p[1] - g_lobAim[1];
            _MESSAGE("Attack: thrown %08X at %u ms: (%.0f, %.0f, %.0f), %.0f units from the aim point", g_lobRef, ms, p[0],
                     p[1], p[2], std::sqrt(ex * ex + ey * ey));
            if (ms > 6000)
                g_lobRef = 0;
        }

        using FindMeleeFn = void*(__thiscall*)(Actor*);

        // A melee swing that lost its to-hit roll connects with nothing: the
        // animation and swing sound play, no damage lands (Fallout-style miss).
        void* __fastcall Hook_FindMeleeTarget(Actor* self, void*)
        {
            void* found = reinterpret_cast<FindMeleeFn>(g_findMelee.trampoline)(self);
            if (found && self == reinterpret_cast<Actor*>(Player()) && g_target && !g_willHit &&
                (g_phase == Phase::Press || g_phase == Phase::Swing))
            {
                if (g_meleeWhiffs++ == 0)
                    _MESSAGE("Attack: melee swing at %08X whiffs (MISS roll, %d%%)", g_targetId, g_lastChance);
                return nullptr;
            }
            return found;
        }

        int SafeAnimAction(Actor* a)
        {
            __try
            {
                return a && a->baseProcess ? a->baseProcess->GetCurrentAnimAction() : -9;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                return -8;
            }
        }
        int SafeWeaponOut(Actor* a)
        {
            __try
            {
                return a->IsWeaponOut() ? 1 : 0;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                return -1;
            }
        }
        DWORD g_lastTrace = 0;
        int g_lastTraceKey = 0x7FFFFFFF;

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
        LogBytes("Actor::FindMeleeTarget", kFindMeleeTarget, 16);
        const bool okMelee = InstallDetour(g_findMelee, kFindMeleeTarget,
                                           reinterpret_cast<void*>(&Hook_FindMeleeTarget), "Actor::FindMeleeTarget");
        _MESSAGE("Attack hooks: projectile aim %d, melee miss %d", ok, okMelee);
        return ok;
    }

    float CostFor(Actor* actor)
    {
        if (!actor)
            return kUnarmedCost;
        // Creatures (geckos, coyotes...) bite and claw: their attacks cost fCreatureAttackAP.
        // At the 20 AP of a punch a gecko bit three times a turn for 30 each, far deadlier
        // than in real time, where you get two or three shots in for each bite.
        if (const TESForm* base = reinterpret_cast<TESObjectREFR*>(actor)->baseForm;
            base && base->typeID == kFormType_TESCreature && !actor->GetEquippedWeapon())
            return GetConfig().creatureAttackAP;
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
        if (g_phase == Phase::Press || g_drawKeyDown)
            PressAttack(false);
        g_drawKeyDown = false;
        if (g_phase == Phase::Approach)
            move::Stop("attack cancelled");
        _MESSAGE("Attack: cancelled (%s)", why);
        Finish();
    }

    void TestForceChance(int pct) { g_forceChance = pct; }

    int HitChance(Actor* attacker, Actor* target)
    {
        // Close to Fallout 2: weapon skill, + Perception-scaled range allowance,
        // - 4 per "hex" (64 units) past it, clamped to 5..95. Melee: skill + 20.
        if (!attacker || !target)
            return 0;
        TESObjectWEAP* w = attacker->GetEquippedWeapon();
        const UInt32 skillAV = w ? w->weaponSkill : 38; // 38 = Unarmed
        float skill = attacker->avOwner.Fn_03(skillAV);
        if (!(skill >= 0.0f && skill <= 300.0f))
            skill = 30.0f;
        float chance;
        if (IsMelee(w))
            chance = skill + 20.0f;
        else
        {
            const float per = attacker->avOwner.Fn_03(6);
            const float hexes = Dist2D(attacker, target) / 64.0f;
            const float allowed = 2.0f * (per > 0 ? per : 5.0f);
            chance = skill + 30.0f - 4.0f * (hexes > allowed ? hexes - allowed : 0.0f);
        }
        if (chance < 5.0f) chance = 5.0f;
        if (chance > 95.0f) chance = 95.0f;
        return static_cast<int>(chance);
    }

    bool Start(Actor* target)
    {
        g_aimPart = -1;
        return StartImpl(target);
    }

    bool StartAtPoint(const float point[3], TESObjectREFR* ref)
    {
        PlayerCharacter* player = Player();
        if (!player || g_phase != Phase::Idle)
            return false;
        g_aimPart = -1;
        g_target = nullptr;
        g_targetId = ref ? ref->refID : 0;
        g_free = true;
        g_freeRef = ref;
        g_freeCell = player->parentCell;
        if (ref)
        {
            g_freeRefPos[0] = ref->posX; g_freeRefPos[1] = ref->posY; g_freeRefPos[2] = ref->posZ;
        }
        for (int i = 0; i < 3; ++i)
            g_point[i] = point[i];
        g_sawAttack = false;
        g_aimedShots = 0;
        g_retries = 0;
        g_meleeWhiffs = 0;
        g_startTick = GetTickCount();
        g_lastChance = 100;
        g_willHit = true;   // no Fallout roll at things: the weapon's own spread decides
        TESObjectWEAP* w = player->GetEquippedWeapon();
        const float dist = std::hypot(point[0] - player->posX, point[1] - player->posY);
        _MESSAGE("Attack: free shot at %08X (%.0f, %.0f, %.0f), %.0f units, %s", g_targetId, point[0], point[1],
                 point[2], dist, w ? "weapon" : "unarmed");
        if (IsMelee(w) && dist > kMeleeRange)
        {
            move::Start(point);
            SetPhase(Phase::Approach);
        }
        else
            SetPhase(Phase::Face);
        return true;
    }

    bool StartAimed(Actor* target, int part)
    {
        if (part < 0 || part >= kParts || !PartAvailable(target, part))
            return false;
        g_aimPart = part;
        if (!StartImpl(target))
        {
            g_aimPart = -1;
            return false;
        }
        return true;
    }

    const char* PartName(int part) { return part >= 0 && part < kParts ? kPartList[part].name : "?"; }
    int PartModifier(int part) { return part >= 0 && part < kParts ? kPartList[part].modifier : 0; }
    bool PartAvailable(Actor* target, int part)
    {
        // Torso always works (falls back to the body's centre).
        return part == 1 || FindPartNode(target, part) != nullptr;
    }
    int AimedChance(Actor* attacker, Actor* target, int part)
    {
        int c = HitChance(attacker, target) + PartModifier(part);
        return c < 5 ? 5 : c > 95 ? 95 : c;
    }
    float ChargeFor(Actor* actor)
    {
        const float c = CostFor(actor);
        return (g_aimPart >= 0 && g_phase != Phase::Idle && actor == reinterpret_cast<Actor*>(Player()))
                   ? c * kAimedCostMult : c;
    }

    bool StartImpl(Actor* target)
    {
        PlayerCharacter* player = Player();
        if (!player || !target || target == reinterpret_cast<Actor*>(player))
            return false;
        if (g_phase != Phase::Idle)
        {
            _MESSAGE("Attack: already attacking");
            return false;
        }
        TESObjectWEAP* w = player->GetEquippedWeapon();
        g_target = target;
        g_targetId = target->refID;
        g_sawAttack = false;
        g_aimedShots = 0;
        g_retries = 0;
        g_meleeWhiffs = 0;
        g_startTick = GetTickCount();
        g_targetHpBefore = target->avOwner.Fn_03(16);
        g_snapCount = turns::Combatants(g_snapActor, kMaxSnap);
        for (int i = 0; i < g_snapCount; ++i)
            g_snapHp[i] = g_snapActor[i]->avOwner.Fn_03(16);
        // Fallout-style to-hit roll for ranged attacks; a miss steers the shot
        // just wide of the target (enough to clear a man-sized body at range).
        g_lastChance = g_forceChance >= 0 ? g_forceChance
                       : g_aimPart >= 0 ? AimedChance(player, target, g_aimPart) : HitChance(player, target);
        g_willHit = static_cast<int>(GetTickCount() * 2654435761u % 100u) < g_lastChance;
        {
            const float d = (std::max)(Dist2D(player, target), 64.0f);
            const float wide = std::atan2(60.0f, d) + 0.03f;                 // radians off-centre
            const float side = (GetTickCount() & 1) ? 1.0f : -1.0f;
            g_missYaw = side * wide;
            g_missPitch = ((GetTickCount() >> 1) & 1 ? 0.5f : -0.3f) * wide;
        }
        _MESSAGE("Attack: %08X at %.0f units with %s (cost %.0f AP, %d%% to hit, rolled %s)", g_targetId,
                 Dist2D(player, target), w ? "weapon" : "unarmed",
                 CostFor(player) * (g_aimPart >= 0 ? kAimedCostMult : 1.0f), g_lastChance,
                 g_willHit ? "hit" : "miss");
        const float dist = Dist2D(player, target);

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
        if (g_phase == Phase::Idle || g_phase == Phase::Approach || !HasTarget() || !player)
            return false;
        heading = g_free ? std::atan2(g_point[0] - player->posX, g_point[1] - player->posY)
                         : std::atan2(g_target->posX - player->posX, g_target->posY - player->posY);
        // Without the melee hook, a lost roll swings wide of the target instead.
        if (!g_findMelee.installed && !g_willHit && (g_phase == Phase::Press || g_phase == Phase::Swing) &&
            IsMelee(player->GetEquippedWeapon()))
            heading += g_missYaw > 0 ? 1.2f : -1.2f;
        return true;
    }

    void Update()
    {
        TickTopple();
        TickLob();
        if (g_phase == Phase::Idle)
            return;
        PlayerCharacter* player = Player();
        if (!player || !HasTarget())
        {
            Cancel("no player/target");
            return;
        }
        if (g_free && player->parentCell != g_freeCell)
        {
            Cancel("changed cell");
            return;
        }
        const DWORD now = GetTickCount();
        const DWORD inPhase = now - g_phaseStart;
        {
            // Diagnostic trace: weapon-out flag, anim action (0 equip, 1 unequip, 2 attack ...,
            // 9 reload, -1 none), attacking; logged on change, at most every 100 ms.
            const int wo = SafeWeaponOut(player), aa = SafeAnimAction(player), at = IsAttacking(player) ? 1 : 0;
            const int key = (static_cast<int>(g_phase) << 16) | ((wo & 3) << 12) | ((aa & 0xFF) << 4) | at;
            if (key != g_lastTraceKey && now - g_lastTrace >= 100)
            {
                g_lastTraceKey = key;
                g_lastTrace = now;
                _MESSAGE("Attack:   t=%lu phase %d weaponOut %d animAction %d attacking %d", now - g_startTick,
                         static_cast<int>(g_phase), wo, aa, at);
            }
        }
        switch (g_phase)
        {
        case Phase::Approach:
            if ((g_free ? std::hypot(g_point[0] - player->posX, g_point[1] - player->posY) : Dist2D(player, g_target)) <= kMeleeRange)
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
                    // SetAlert does not draw the player's weapon; the attack key does (the
                    // game spends a press on a holstered weapon drawing it). Tap it to draw.
                    _MESSAGE("Attack: weapon holstered, drawing (%lu ms since start)", now - g_startTick);
                    PressAttack(true);
                    g_drawKeyDown = true;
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
            if (g_drawKeyDown && inPhase >= kDrawTapMs)
            {
                autotest::RunConsoleLine("ReleaseKey 256");
                g_drawKeyDown = false;
            }
            if (player->IsWeaponOut() && !g_drawnAt)
            {
                g_drawnAt = now;
                _MESSAGE("Attack: weapon out after %lu ms of drawing", inPhase);
            }
            if (!g_drawKeyDown && ((g_drawnAt && now - g_drawnAt >= kReadyMs) || inPhase >= kDrawMaxMs))
            {
                if (!g_drawnAt)
                    _MESSAGE("Attack: draw not seen after %lu ms, pressing anyway", inPhase);
                PressAttack(true);
                SetPhase(Phase::Press);
            }
            break;
        case Phase::Press:
            if (IsAttacking(player))
                g_sawAttack = true;
            // Ranged: keep the trigger held until the shot starts (the first press of a
            // turn was being spent raising a lowered gun), released at once after that so
            // automatics fire one burst. Melee: a short tap (a long hold is a power attack).
            if (IsMelee(player->GetEquippedWeapon()) ? inPhase >= kPressMs
                                                      : (g_sawAttack && inPhase >= 60) || inPhase >= kRangedHoldMaxMs)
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
                _MESSAGE("Attack: no swing seen, pressing again (%d, %lu ms since start)", g_retries, now - g_startTick);
                PressAttack(true);
                SetPhase(Phase::Press);
                break;
            }
            else if (g_sawAttack || inPhase >= kRetryAfterMs)
            {
                _MESSAGE("Attack: done (%s, %d shots aimed, %lu ms)", g_sawAttack ? "attack seen" : "no attack anim",
                         g_aimedShots, now - g_startTick);
                if (g_sawAttack && g_free)
                {
                    _MESSAGE("Attack: free shot at %08X done", g_freeRef ? g_freeRef->refID : 0u);
                    if (g_freeRef && g_freeRef->parentCell == g_freeCell)
                        AssureHit(g_freeRef);
                }
                else if (g_sawAttack)
                {
                    const char* name = GetFullName(g_target->baseForm);
                    if (!name || !*name)
                        name = "the target";
                    float dmg = g_targetHpBefore - g_target->avOwner.Fn_03(16);
                    if (dmg < 0.5f)
                    {
                        // Nothing on the one we aimed at: did it land on someone else?
                        for (int i = 0; i < g_snapCount; ++i)
                        {
                            Actor* other = g_snapActor[i];
                            if (other == g_target || !other || !other->baseForm)
                                continue;
                            const float d = g_snapHp[i] - other->avOwner.Fn_03(16);
                            if (d >= 0.5f)
                            {
                                const char* n2 = GetFullName(other->baseForm);
                                _MESSAGE("Attack: aimed at %08X, damage landed on %08X (-%.0f)", g_target->refID,
                                         other->refID, d);
                                name = n2 && *n2 ? n2 : "someone else";
                                dmg = d;
                                g_aimPart = -1;
                                break;
                            }
                        }
                    }
                    if (dmg >= 0.5f)
                        g_aimPart >= 0 ? bar::Log("You hit %s's %s: -%.0f HP", name, PartName(g_aimPart), dmg)
                                       : bar::Log("You hit %s: -%.0f HP", name, dmg);
                    else if (!g_willHit)
                        bar::Log("You missed %s (%d%%).", name, g_lastChance);
                    else if (TESObjectWEAP* w = player->GetEquippedWeapon(); w && !IsMelee(w) && w->attackDmg.damage > 0 &&
                                                                           g_target->avOwner.Fn_03(16) > 0.0f)
                    {
                        // The roll said hit but the bullet found no body (it can slip between a frozen
                        // creature's collision pieces): the roll decides, as in Fallout, so the damage lands.
                        float d = static_cast<float>(w->attackDmg.damage);
                        if (g_aimPart == 0)   // head
                            d *= 2.0f;
                        char line[64];
                        std::snprintf(line, sizeof(line), "%08X.DamageAV Health %.0f", g_target->refID, d);
                        autotest::RunConsoleLine(line);
                        _MESSAGE("Attack: rolled hit on %08X found no body, applying %.0f weapon damage", g_target->refID, d);
                        g_aimPart >= 0 ? bar::Log("You hit %s's %s: -%.0f HP", name, PartName(g_aimPart), d)
                                       : bar::Log("You hit %s: -%.0f HP", name, d);
                    }
                    else
                        bar::Log("You hit %s: no damage", name);
                }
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
