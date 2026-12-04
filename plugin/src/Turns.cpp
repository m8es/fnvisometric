#include "Turns.h"

#include <Windows.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

#include "common/IDebugLog.h"
#include "nvse/GameObjects.h"
#include "nvse/GameForms.h"
#include "nvse/GameOSDepend.h"

#include "AutoTest.h"
#include "Config.h"
#include "Move.h"
#include "Freeze.h"

namespace fnviso::turns
{
    namespace
    {
        // ProcessLists (0x011E0E80) +0x04 MobileObjectProcessArray: NiTPrimitiveArray,
        // data pointer at +0x08, firstFree (u16) at +0x0E.
        constexpr std::uintptr_t kProcessArrayData = 0x011E0E88;
        constexpr std::uintptr_t kProcessArrayCount = 0x011E0E8E;
        constexpr UInt8 kRefTypeCharacter = 0x3B, kRefTypeCreature = 0x3C;
        constexpr UInt32 kAV_Perception = 6, kAV_ActionPoints = 12, kAV_Health = 16;
        constexpr float kCombatRadius = 5000.0f;
        constexpr DWORD kScanMs = 250;
        constexpr DWORD kCombatEndGraceMs = 2000;

        struct Combatant
        {
            Actor* actor;
            UInt32 refID;
            int sequence;
        };

        bool g_inCombat = false;
        std::vector<Combatant> g_order;
        std::vector<UInt32> g_restrained;   // refIDs we restrained
        size_t g_turn = 0;
        DWORD g_turnStart = 0, g_lastScan = 0, g_lastSeenCombat = 0;
        float g_ap = 0.0f;
        float g_lastPos[2] = {};
        bool g_controlsDisabled = false;
        int g_round = 0;

        float AV(Actor* a, UInt32 code) { return a->avOwner.Fn_03(code); }

        // Actor::GetCombatTarget (0x008A0360), thiscall: the actor's combat controller target.
        Actor* CombatTarget(Actor* a)
        {
            using Fn = Actor*(__thiscall*)(Actor*);
            return reinterpret_cast<Fn>(0x008A0360)(a);
        }

        bool IsDead(Actor* a) { return AV(a, kAV_Health) <= 0.0f; }
        float BaseAV(Actor* a, UInt32 code) { return a->avOwner.Fn_01(code); }

        bool ManualMove()
        {
            const int keys[] = { 'W', 'A', 'S', 'D', VK_UP, VK_DOWN, VK_LEFT, VK_RIGHT };
            for (int k : keys)
                if (GetAsyncKeyState(k) & 0x8000)
                    return true;
            return false;
        }

        void Console(const char* fmt, UInt32 id, int v)
        {
            char line[64];
            std::snprintf(line, sizeof(line), fmt, id, v);
            autotest::RunConsoleLine(line);
        }

        void Restrain(Actor* a, bool on)
        {
            const UInt32 id = a->refID;
            if (freeze::Available())
            {
                // Time stop: the actor keeps its AI state and resumes where it left off.
                auto it = std::find(g_restrained.begin(), g_restrained.end(), id);
                freeze::Set(a, on);
                if (on && it == g_restrained.end())
                    g_restrained.push_back(id);
                else if (!on && it != g_restrained.end())
                    g_restrained.erase(it);
                return;
            }
            auto it = std::find(g_restrained.begin(), g_restrained.end(), id);
            if (on && it == g_restrained.end())
            {
                Console("%08X.SetRestrained %d", id, 1);
                g_restrained.push_back(id);
            }
            else if (!on && it != g_restrained.end())
            {
                Console("%08X.SetRestrained %d", id, 0);
                g_restrained.erase(it);
            }
        }

        void SetPlayerControls(bool enabled)
        {
            if (enabled == !g_controlsDisabled)
                return;
            g_controlsDisabled = !enabled;
            // NPCs will not attack a player whose *movement* control is disabled
            // (Actor::UpdateCombat checks PlayerCharacter+0x680 bit 1). So keep that
            // flag clear, disable everything else, and block the walk keys ourselves.
            autotest::RunConsoleLine(enabled ? "EnablePlayerControls" : "DisablePlayerControls 0 1 1 0 1 1 1");
            OSInputGlobals* in = *g_OSInputGlobals;
            for (int ctl = 0; ctl < 4; ++ctl) // forward, back, strafe left, strafe right
            {
                const unsigned key = in ? in->keyBinds[OSInputGlobals::kControlType_Keyboard][ctl] : 0xFF;
                if (key == 0 || key == 0xFF)
                    continue;
                char line[32];
                std::snprintf(line, sizeof(line), "%s %u", enabled ? "EnableKey" : "DisableKey", key);
                autotest::RunConsoleLine(line);
            }
            if (!enabled)
                move::Stop("not your turn");
        }

        // Everyone near the player who is fighting anyone takes part (Fallout 1/2: the
        // whole fight is turn-based, settlers included). hostileToPlayer counts the
        // ones targeting the player, which decides when combat starts and ends.
        std::vector<Actor*> ScanCombatants(PlayerCharacter* player, int& hostileToPlayer)
        {
            hostileToPlayer = 0;
            std::vector<Actor*> out;
            auto** data = *reinterpret_cast<TESObjectREFR***>(kProcessArrayData);
            const UInt16 n = *reinterpret_cast<const UInt16*>(kProcessArrayCount);
            if (!data)
                return out;
            for (UInt16 i = 0; i < n; ++i)
            {
                TESObjectREFR* r = data[i];
                if (!r || r == player || (r->typeID != kRefTypeCharacter && r->typeID != kRefTypeCreature))
                    continue;
                Actor* a = static_cast<Actor*>(r);
                const float dx = a->posX - player->posX, dy = a->posY - player->posY;
                if (dx * dx + dy * dy > kCombatRadius * kCombatRadius)
                    continue;
                if (IsDead(a))
                    continue;
                Actor* t = CombatTarget(a);
                if (!t)
                    continue;
                if (t == reinterpret_cast<Actor*>(player))
                    ++hostileToPlayer;
                out.push_back(a);
            }
            return out;
        }

        void StartTurn()
        {
            if (g_order.empty())
                return;
            g_turnStart = GetTickCount();
            Combatant& c = g_order[g_turn];
            PlayerCharacter* player = *g_thePlayer;
            for (auto& o : g_order)
                if (o.actor != reinterpret_cast<Actor*>(player))
                    Restrain(o.actor, o.actor != c.actor);
            if (c.actor != reinterpret_cast<Actor*>(player) && !freeze::Available())
            {
                // Released from SetRestrained, the AI does not pick its fight back up by
                // itself: restart it against the target it already had.
                Actor* t = CombatTarget(c.actor);
                if (t)
                {
                    char line[64];
                    std::snprintf(line, sizeof(line), "%08X.StartCombat %08X", c.refID, t->refID);
                    autotest::RunConsoleLine(line);
                }
            }
            if (c.actor == reinterpret_cast<Actor*>(player))
            {
                g_ap = AV(c.actor, kAV_ActionPoints);
                g_lastPos[0] = player->posX;
                g_lastPos[1] = player->posY;
                SetPlayerControls(true);
            }
            else
                SetPlayerControls(false);
            _MESSAGE("Turns: round %d, turn of %08X (seq %d)%s", g_round, c.refID, c.sequence,
                     c.actor == reinterpret_cast<Actor*>(player) ? " [player]" : "");
        }

        void NextTurn()
        {
            if (g_order.empty())
                return;
            if (++g_turn >= g_order.size())
            {
                g_turn = 0;
                ++g_round;
            }
            StartTurn();
        }

        void BuildOrder(PlayerCharacter* player, const std::vector<Actor*>& foes)
        {
            g_order.clear();
            g_order.push_back({ player, player->refID, static_cast<int>(2 * AV(player, kAV_Perception)) });
            for (Actor* a : foes)
                g_order.push_back({ a, a->refID, static_cast<int>(2 * AV(a, kAV_Perception)) });
            std::stable_sort(g_order.begin(), g_order.end(),
                             [](const Combatant& a, const Combatant& b) { return a.sequence > b.sequence; });
        }

        void EndCombat(const char* why)
        {
            if (freeze::Available())
                freeze::ReleaseAll();
            else
                for (UInt32 id : std::vector<UInt32>(g_restrained))
                    Console("%08X.SetRestrained %d", id, 0);
            g_restrained.clear();
            SetPlayerControls(true);
            if (g_inCombat)
                _MESSAGE("Turns: combat over (%s) after %d rounds", why, g_round);
            g_inCombat = false;
            g_order.clear();
        }
    }

    void Reset() { EndCombat("reset"); }
    bool InCombat() { return g_inCombat; }
    bool IsPlayerTurn()
    {
        return g_inCombat && !g_order.empty() && g_order[g_turn].actor == reinterpret_cast<Actor*>(*g_thePlayer);
    }
    float PlayerAP() { return g_ap; }

    void EndPlayerTurn()
    {
        if (IsPlayerTurn())
        {
            _MESSAGE("Turns: player ends turn with %.1f AP", g_ap);
            move::Stop("end turn");
            NextTurn();
        }
    }

    void LogState(const char* tag)
    {
        PlayerCharacter* player = *g_thePlayer;
        _MESSAGE("Turns[%s]: combat %d, round %d, turn %u/%u, player AP %.1f, player hp %.0f/%.0f, freeze %s", tag,
                 g_inCombat, g_round, static_cast<unsigned>(g_turn), static_cast<unsigned>(g_order.size()), g_ap,
                 player ? AV(player, kAV_Health) : -1.f, player ? BaseAV(player, kAV_Health) : -1.f,
                 freeze::Available() ? "hooks" : "SetRestrained");
        for (auto& c : g_order)
        {
            const bool restrained =
                std::find(g_restrained.begin(), g_restrained.end(), c.refID) != g_restrained.end();
            Actor* tgt = c.actor == reinterpret_cast<Actor*>(player) ? nullptr : CombatTarget(c.actor);
            _MESSAGE("Turns[%s]:   %08X seq %d hp %.0f/%.0f at (%.0f, %.0f) target %08X%s", tag, c.refID, c.sequence,
                     AV(c.actor, kAV_Health), BaseAV(c.actor, kAV_Health), c.actor->posX, c.actor->posY,
                     tgt ? tgt->refID : 0u,
                     restrained ? " frozen" : "");
        }
    }

    void Update()
    {
        const Config& cfg = GetConfig();
        PlayerCharacter* player = *g_thePlayer;
        if (!cfg.turnBased || !player)
            return;
        const DWORD now = GetTickCount();

        if (now - g_lastScan >= kScanMs)
        {
            g_lastScan = now;
            int hostile = 0;
            std::vector<Actor*> foes = ScanCombatants(player, hostile);
            if (hostile > 0 && !IsDead(player))
                g_lastSeenCombat = now;
            if (!g_inCombat && hostile > 0)
            {
                g_inCombat = true;
                g_round = 1;
                g_turn = 0;
                BuildOrder(player, foes);
                _MESSAGE("Turns: combat starts with %u combatants", static_cast<unsigned>(g_order.size()));
                StartTurn();
            }
            else if (g_inCombat)
            {
                if (now - g_lastSeenCombat > kCombatEndGraceMs)
                {
                    EndCombat("no hostiles");
                    return;
                }
                // Newcomers join at the end of the order; the dead drop out.
                for (Actor* a : foes)
                    if (std::none_of(g_order.begin(), g_order.end(), [a](const Combatant& c) { return c.actor == a; }))
                    {
                        g_order.push_back({ a, a->refID, static_cast<int>(2 * AV(a, kAV_Perception)) });
                        if (!(g_order[g_turn].actor == a))
                            Restrain(a, true);
                        _MESSAGE("Turns: %08X joins", a->refID);
                    }
                for (size_t i = 0; i < g_order.size();)
                {
                    Actor* a = g_order[i].actor;
                    if (a != reinterpret_cast<Actor*>(player) && IsDead(a))
                    {
                        _MESSAGE("Turns: %08X is out", g_order[i].refID);
                        Restrain(a, false);
                        const bool wasActive = (i == g_turn);
                        g_order.erase(g_order.begin() + i);
                        if (i < g_turn) --g_turn;
                        if (g_turn >= g_order.size()) g_turn = 0;
                        if (wasActive) StartTurn();
                        continue;
                    }
                    ++i;
                }
            }
        }
        if (!g_inCombat || g_order.empty())
            return;
        if (freeze::Available())
            freeze::PinFrozen();

        if (IsPlayerTurn())
        {
            // Moving costs AP: 1 AP per fMoveUnitsPerAP units walked.
            const float dx = player->posX - g_lastPos[0], dy = player->posY - g_lastPos[1];
            const float moved = std::sqrt(dx * dx + dy * dy);
            // Only walking the player chose costs AP (not being shoved by a foe).
            if (moved > 1.0f && moved < 500.0f && (move::IsMoving() || ManualMove()))
                g_ap -= moved / cfg.moveUnitsPerAP;
            g_lastPos[0] = player->posX;
            g_lastPos[1] = player->posY;
            if (g_ap <= 0.0f)
            {
                g_ap = 0.0f;
                _MESSAGE("Turns: player out of AP");
                move::Stop("out of AP");
                NextTurn();
                return;
            }
            const bool spaceDown = (GetAsyncKeyState(cfg.keyEndTurn) & 0x8000) != 0;
            static bool wasDown = false;
            if (spaceDown && !wasDown)
                EndPlayerTurn();
            wasDown = spaceDown;
        }
        else if (now - g_turnStart >= static_cast<DWORD>(cfg.npcTurnSeconds * 1000.0f))
            NextTurn();
    }
}
