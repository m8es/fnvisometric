#include "Freeze.h"

#include <Windows.h>
#include <algorithm>
#include <vector>

#include "common/IDebugLog.h"

#include "Detour.h"

namespace fnviso::freeze
{
    namespace
    {
        constexpr std::uintptr_t kActorUpdate = 0x00888B50;          // Actor::Update(float)
        constexpr std::uintptr_t kActorUpdateMovement = 0x00886CB0;  // Actor::UpdateMovement(float, int)
        constexpr std::uintptr_t kActorUpdateAnimation = 0x00888070; // Actor::UpdateAnimation(float)

        Detour g_update, g_movement, g_animation;
        bool g_ok = false;
        // Small list; lookups happen per actor per frame, linear is fine for a fight.
        std::vector<Actor*> g_frozen;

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
        // Actor::Update is the one that matters (AI, combat, actions); movement and
        // animation make the stop look complete but are optional.
        g_ok = a;
        _MESSAGE("Freeze hooks: update %d, movement %d, animation %d", a, b, c);
        return g_ok;
    }

    bool Available() { return g_ok; }

    void Set(Actor* actor, bool frozen)
    {
        auto it = std::find(g_frozen.begin(), g_frozen.end(), actor);
        if (frozen && it == g_frozen.end())
            g_frozen.push_back(actor);
        else if (!frozen && it != g_frozen.end())
            g_frozen.erase(it);
    }

    bool IsFrozen(Actor* actor) { return Frozen(actor); }
    void ReleaseAll() { g_frozen.clear(); }
}
