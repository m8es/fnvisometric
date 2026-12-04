#include "Freeze.h"

#include <Windows.h>
#include <algorithm>
#include <vector>
#include <cmath>
#include <cstdint>

#include "nvse/GameObjects.h"

#include "common/IDebugLog.h"

#include "Detour.h"

namespace fnviso::freeze
{
    namespace
    {
        constexpr std::uintptr_t kActorUpdate = 0x00888B50;          // Actor::Update(float)
        constexpr std::uintptr_t kActorUpdateMovement = 0x00886CB0;  // Actor::UpdateMovement(float, int)
        constexpr std::uintptr_t kActorUpdateAnimation = 0x00888070; // Actor::UpdateAnimation(float)
        constexpr std::uintptr_t kActorUpdateActorMover = 0x008B3230; // Actor::UpdateActorMover(float)
        constexpr std::uintptr_t kActorClearMoveModeAll = 0x00884C60; // Actor::ClearMoveModeAll() -> ActorMover::StopMoving

        Detour g_update, g_movement, g_animation, g_mover;
        bool g_ok = false;
        // Small list; lookups happen per actor per frame, linear is fine for a fight.
        std::vector<Actor*> g_frozen;
        struct Pin { Actor* actor; float pos[3]; int corrections; };
        std::vector<Pin> g_pins;
        constexpr std::size_t kActorMoverOffset = 0x190;              // Actor::pActorMover
        constexpr std::uintptr_t kMoveActorToLocation = 0x009DF010;   // ActorMover::MoveActorToLocation(const NiPoint3&)
        constexpr float kPinTolerance = 6.0f;

        bool Frozen(void* a)
        {
            return !g_frozen.empty() &&
                   std::find(g_frozen.begin(), g_frozen.end(), static_cast<Actor*>(a)) != g_frozen.end();
        }

        using F1 = void(__thiscall*)(void*, float);
        using F2 = void(__thiscall*)(void*, float, int);

        void __fastcall Hook_Update(void* actor, void*, float dt)
        {
            if (!Frozen(actor))
                reinterpret_cast<F1>(g_update.trampoline)(actor, dt);
        }
        void __fastcall Hook_Movement(void* actor, void*, float dt, int sleeping)
        {
            if (!Frozen(actor))
                reinterpret_cast<F2>(g_movement.trampoline)(actor, dt, sleeping);
        }
        void __fastcall Hook_Animation(void* actor, void*, float dt)
        {
            if (!Frozen(actor))
                reinterpret_cast<F1>(g_animation.trampoline)(actor, dt);
        }
        void __fastcall Hook_Mover(void* actor, void*, float dt)
        {
            if (!Frozen(actor))
                reinterpret_cast<F1>(g_mover.trampoline)(actor, dt);
        }
    }

    bool Install()
    {
        LogBytes("Actor::Update", kActorUpdate, 16);
        LogBytes("Actor::UpdateMovement", kActorUpdateMovement, 16);
        LogBytes("Actor::UpdateAnimation", kActorUpdateAnimation, 16);
        const bool a = InstallDetour(g_update, kActorUpdate, reinterpret_cast<void*>(&Hook_Update), "Actor::Update");
        const bool b = InstallDetour(g_movement, kActorUpdateMovement, reinterpret_cast<void*>(&Hook_Movement),
                                     "Actor::UpdateMovement");
        const bool c = InstallDetour(g_animation, kActorUpdateAnimation, reinterpret_cast<void*>(&Hook_Animation),
                                     "Actor::UpdateAnimation");
        LogBytes("Actor::UpdateActorMover", kActorUpdateActorMover, 16);
        const bool d = InstallDetour(g_mover, kActorUpdateActorMover, reinterpret_cast<void*>(&Hook_Mover),
                                     "Actor::UpdateActorMover");
        // Actor::Update is the one that matters (AI, combat, actions); movement and
        // animation make the stop look complete but are optional.
        g_ok = a;
        _MESSAGE("Freeze hooks: update %d, movement %d, animation %d, mover %d", a, b, c, d);
        return g_ok;
    }

    bool Available() { return g_ok; }

    void Set(Actor* actor, bool frozen)
    {
        auto it = std::find(g_frozen.begin(), g_frozen.end(), actor);
        if (frozen && it == g_frozen.end())
        {
            g_frozen.push_back(actor);
            auto* r = reinterpret_cast<TESObjectREFR*>(actor);
            g_pins.push_back({ actor, { r->posX, r->posY, r->posZ }, 0 });
            // Drop any path/velocity in progress so it doesn't coast on while stopped.
            using Fn = void(__thiscall*)(Actor*);
            reinterpret_cast<Fn>(kActorClearMoveModeAll)(actor);
        }
        else if (!frozen && it != g_frozen.end())
        {
            g_frozen.erase(it);
            g_pins.erase(std::remove_if(g_pins.begin(), g_pins.end(), [actor](const Pin& p) { return p.actor == actor; }),
                         g_pins.end());
        }
    }

    bool IsFrozen(Actor* actor) { return Frozen(actor); }
    void ReleaseAll()
    {
        for (const Pin& p : g_pins)
            if (p.corrections)
                _MESSAGE("Freeze: %08X was pulled back %d times", reinterpret_cast<TESObjectREFR*>(p.actor)->refID,
                         p.corrections);
        g_frozen.clear();
        g_pins.clear();
    }

    void PinFrozen()
    {
        // Anything still carrying the actor (character-controller velocity, the
        // lower process levels) gets undone: frozen means frozen in place.
        for (Pin& p : g_pins)
        {
            auto* r = reinterpret_cast<TESObjectREFR*>(p.actor);
            const float dx = r->posX - p.pos[0], dy = r->posY - p.pos[1], dz = r->posZ - p.pos[2];
            if (dx * dx + dy * dy + dz * dz <= kPinTolerance * kPinTolerance)
                continue;
            void* mover = *reinterpret_cast<void**>(reinterpret_cast<std::uint8_t*>(p.actor) + kActorMoverOffset);
            if (!mover)
                continue;
            using Fn = bool(__thiscall*)(void*, const float*);
            reinterpret_cast<Fn>(kMoveActorToLocation)(mover, p.pos);
            if (p.corrections++ == 0)
                _MESSAGE("Freeze: %08X slid %.0f units after freezing, pulling it back", r->refID,
                         std::sqrt(dx * dx + dy * dy));
        }
    }
}
