#include "Turns.h"

#include <Windows.h>
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <vector>

#include "common/IDebugLog.h"
#include "nvse/GameObjects.h"
#include "nvse/GameForms.h"
#include "nvse/GameOSDepend.h"

#include "AutoTest.h"
#include "Config.h"
#include "Move.h"
#include "Freeze.h"
#include "Attack.h"
#include "CombatHud.h"
#include "BottomBar.h"
#include "Cursor.h"
#include "nvse/GameAPI.h"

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
        // Per-turn bookkeeping for whoever is active (player or NPC).
        bool g_activeWasAttacking = false;
        int g_attacksThisTurn = 0;
        DWORD g_lastActivity = 0;      // last attack or real movement by the active NPC
        bool g_playerDied = false;     // set when the player dies in a fight; no console calls on a corpse
        bool g_nudged = false;
        int g_hitsThisSwing = 0;       // hits the active NPC landed since its attack animation started
        struct HpMark { UInt32 id; float hp; };
        std::vector<HpMark> g_lastHp;  // everyone's health last frame (hits during an NPC turn)         // the idle NPC's AI was restarted once this turn
        DWORD g_attackEnded = 0;
        DWORD g_attackStarted = 0;
        constexpr DWORD kMaxSwingMs = 1500;     // an attack animation longer than this no longer holds the turn
        float g_npcLastPos[2] = {};
        constexpr float kNpcFallbackAP = 60.0f;
        constexpr DWORD kNpcIdleMs = 3000;      // NPC that neither moves nor attacks for this long is done
        constexpr float kNpcApGrace = 2.0f;     // a creature's half-step while lining up a bite shouldn't cost it the bite
        constexpr DWORD kAfterAttackMs = 400;   // let the hit land before the next turn

        // Actor::GetCombatTarget (0x008A0360), thiscall: the actor's combat controller target.
        Actor* CombatTarget(Actor* a)
        {
            using Fn = Actor*(__thiscall*)(Actor*);
            return reinterpret_cast<Fn>(0x008A0360)(a);
        }

        float AV(Actor* a, UInt32 code) { return a->avOwner.Fn_03(code); }
        float g_playerHpAtTurnStart = 0.0f;
        const char* Name(Actor* a)
        {
            const char* n = a ? GetFullName(a->baseForm) : nullptr;
            return n && *n ? n : "Someone";
        }
        float BaseAV(Actor* a, UInt32 code) { return a->avOwner.Fn_01(code); }

        // The vanilla HUD AP meter shows the player's ActionPoints actor value. In
        // combat we keep that value equal to the turn's AP, so the meter is the
        // combat AP display. Actor::DamageActorValue (vtable 0x3AC); the sign
        // convention is checked on first use by reading the value back.
        int g_damageSign = 0;          // 0 = unknown, +1/-1 = multiply delta by this
        DWORD g_lastApSync = 0;
        bool DamageAV(Actor* a, UInt32 av, float v)
        {
            using Fn = void(__thiscall*)(Actor*, UInt32, float, Actor*);
            __try
            {
                reinterpret_cast<Fn>((*reinterpret_cast<void***>(a))[0x3AC / 4])(a, av, v, nullptr);
                return true;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                return false;
            }
        }
        void SyncPlayerAPMeter(PlayerCharacter* player, float target, bool force)
        {
            const DWORD now = GetTickCount();
            if (!force && now - g_lastApSync < 100)
                return;
            g_lastApSync = now;
            Actor* a = reinterpret_cast<Actor*>(player);
            if (target < 0.0f) target = 0.0f;
            const float cur = AV(a, kAV_ActionPoints);
            const float delta = target - cur;
            if (std::fabs(delta) < 0.5f)
                return;
            if (g_damageSign == 0)
            {
                if (!DamageAV(a, kAV_ActionPoints, delta))
                {
                    g_damageSign = 2; // unusable
                    _MESSAGE("Turns: AP meter sync unavailable (DamageActorValue faulted)");
                    return;
                }
                const float after = AV(a, kAV_ActionPoints);
                if (std::fabs(after - target) < std::fabs(delta) * 0.5f)
                    g_damageSign = 1;
                else
                {
                    g_damageSign = -1;
                    DamageAV(a, kAV_ActionPoints, -(after - cur)); // undo
                    DamageAV(a, kAV_ActionPoints, -delta);
                }
                _MESSAGE("Turns: AP meter sync: %.1f -> %.1f (target %.1f), sign %d", cur,
                         AV(a, kAV_ActionPoints), target, g_damageSign);
                return;
            }
            if (g_damageSign == 1 || g_damageSign == -1)
                DamageAV(a, kAV_ActionPoints, delta * g_damageSign);
        }

        // Full AP for a player turn. Read once when combat starts, before the meter
        // sync touches the live value (which then holds the turn's AP, not the max).
        float g_playerMaxAP = 0.0f;
        float PlayerMaxAP(PlayerCharacter* player)
        {
            if (g_playerMaxAP <= 0.0f)
                g_playerMaxAP = AV(reinterpret_cast<Actor*>(player), kAV_ActionPoints);
            return g_playerMaxAP;
        }

        DWORD g_lastPanel = 0;
        Actor* g_debugHover = nullptr;   // AutoTest: pretend the cursor is on this actor
        DWORD g_debugHoverAt = 0;
        void UpdatePanel(PlayerCharacter* player, bool force)
        {
            const DWORD now = GetTickCount();
            if (!force && now - g_lastPanel < 150)
                return;
            g_lastPanel = now;
            hud::Row rows[8];
            static char names[8][48];
            int n = 0;
            for (size_t i = 0; i < g_order.size() && n < 8; ++i)
            {
                Actor* a = g_order[i].actor;
                const bool isPlayer = a == reinterpret_cast<Actor*>(player);
                const char* base = isPlayer ? "You" : GetFullName(a->baseForm);
                // Same-named foes get a number (Gecko 1, Gecko 2); allies are tagged.
                int same = 0, index = 0;
                for (size_t j = 0; j < g_order.size(); ++j)
                    if (g_order[j].actor != reinterpret_cast<Actor*>(player) &&
                        !std::strcmp(GetFullName(g_order[j].actor->baseForm), base))
                    {
                        ++same;
                        if (j < i) ++index;
                    }
                bool ally = false;
                if (!isPlayer)
                {
                    Actor* t = CombatTarget(a);
                    ally = t && t != reinterpret_cast<Actor*>(player) &&
                           CombatTarget(t) == reinterpret_cast<Actor*>(player);
                }
                if (same > 1)
                    std::snprintf(names[n], sizeof(names[n]), "%s %d%s", base, index + 1, ally ? " (ally)" : "");
                else
                    std::snprintf(names[n], sizeof(names[n]), "%s%s", base, ally ? " (ally)" : "");
                rows[n] = { names[n], AV(a, kAV_Health), BaseAV(a, kAV_Health), i == g_turn, isPlayer };
                ++n;
            }
            char title[96];
            const bool mine = !g_order.empty() && g_order[g_turn].actor == reinterpret_cast<Actor*>(player);
            if (mine)
                std::snprintf(title, sizeof(title), "ROUND %d - YOUR TURN   %.0f / %.0f AP", g_round,
                              g_ap < 0 ? 0.0f : g_ap, g_playerMaxAP);
            else
                std::snprintf(title, sizeof(title), "ROUND %d - %s", g_round,
                              g_order.empty() ? "" : GetFullName(g_order[g_turn].actor->baseForm));
            hud::Show(title, rows, n);

            // Hovering a combatant on your turn shows the odds, Fallout style.
            Actor* hovered = nullptr;
            if (mine && g_debugHover && now - g_debugHoverAt < 3000)
                hovered = g_debugHover;
            else if (mine)
                for (auto& c : g_order)
                    if (reinterpret_cast<TESObjectREFR*>(c.actor) == cursor::Hovered() &&
                        c.actor != reinterpret_cast<Actor*>(player))
                        hovered = c.actor;
            if (hovered)
            {
                char line[96];
                std::snprintf(line, sizeof(line), "%s: %d%% to hit, %.0f AP", GetFullName(hovered->baseForm),
                              attack::HitChance(reinterpret_cast<Actor*>(player), hovered),
                              attack::CostFor(reinterpret_cast<Actor*>(player)));
                hud::SetTarget(line);
            }
            else
                hud::SetTarget(nullptr);
        }

        void Hud(const char* fmt, ...)
        {
            char buf[128];
            va_list va;
            va_start(va, fmt);
            std::vsnprintf(buf, sizeof(buf), fmt, va);
            va_end(va);
            QueueUIMessage(buf, 0, nullptr, nullptr, 1.5f, false);
        }



        bool IsDead(Actor* a) { return AV(a, kAV_Health) <= 0.0f; }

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
            // Fighting stays enabled too: disabling it holsters the weapon, so every turn
            // began with a draw that swallowed the first attack press. The attack key is
            // already blocked outside our own attacks (cursor::PassAttackKey).
            autotest::RunConsoleLine(enabled ? "EnablePlayerControls" : "DisablePlayerControls 0 1 0 0 1 1 1");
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
        std::vector<Actor*>* g_scanBystanders = nullptr;   // filled by ScanCombatants when set

        // Fallout 2 style: during a fight, people nearby who aren't in it stand still too
        // (bFreezeBystanders). One that gets hurt is let go so it can react, and joins the
        // order the moment it picks a fight.
        struct Bystander { Actor* actor; UInt32 id; float hp; };
        std::vector<Bystander> g_bystanders;

        void ReleaseBystander(size_t i, const char* why)
        {
            if (freeze::Available())
                freeze::Set(g_bystanders[i].actor, false);
            _MESSAGE("Turns: bystander %08X released (%s)", g_bystanders[i].id, why);
            g_bystanders.erase(g_bystanders.begin() + i);
        }

        void UpdateBystanders(const std::vector<Actor*>& seen)
        {
            if (!GetConfig().freezeBystanders || !freeze::Available())
                return;
            for (Actor* a : seen)
                if (std::none_of(g_bystanders.begin(), g_bystanders.end(), [a](const Bystander& b) { return b.actor == a; }))
                {
                    freeze::Set(a, true);
                    g_bystanders.push_back({ a, a->refID, AV(a, kAV_Health) });
                    _MESSAGE("Turns: bystander %08X (%s) holds still", a->refID, Name(a));
                }
            for (size_t i = 0; i < g_bystanders.size();)
            {
                Bystander& b = g_bystanders[i];
                const bool stillThere = std::find(seen.begin(), seen.end(), b.actor) != seen.end();
                if (!stillThere)
                    ReleaseBystander(i, "joined the fight or left");
                else if (AV(b.actor, kAV_Health) < b.hp - 0.5f)
                    ReleaseBystander(i, "got hurt");
                else
                    ++i;
            }
        }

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
                {
                    if (g_inCombat && g_scanBystanders)
                        g_scanBystanders->push_back(a);
                    continue;
                }
                // Fighting the player, or (once a fight is on) fighting anyone in it: geckos busy
                // with the settlers on the player's side keep the fight going (the 0.17.15 run ended
                // combat with three geckos alive because none was targeting the player that moment).
                if (t == reinterpret_cast<Actor*>(player) ||
                    (g_inCombat && !IsDead(t) && std::any_of(g_order.begin(), g_order.end(),
                                                              [t](const Combatant& c) { return c.actor == t; })))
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
            g_activeWasAttacking = false;
            g_attacksThisTurn = 0;
            g_nudged = false;
            g_lastActivity = g_turnStart;
            g_attackEnded = 0;
            g_ap = c.actor == reinterpret_cast<Actor*>(player) ? PlayerMaxAP(player) : AV(c.actor, kAV_ActionPoints);
            if (c.actor == reinterpret_cast<Actor*>(player))
            {
                g_lastPos[0] = player->posX;
                g_lastPos[1] = player->posY;
                SetPlayerControls(true);
            }
            else
            {
                if (g_ap <= 0.0f)
                    g_ap = kNpcFallbackAP;
                g_npcLastPos[0] = c.actor->posX;
                g_npcLastPos[1] = c.actor->posY;
                attack::Cancel("turn over");
                SetPlayerControls(false);
            }
            if (c.actor == reinterpret_cast<Actor*>(player))
                bar::Log("Round %d: your turn (%.0f AP).", g_round, g_ap);
            else
                g_playerHpAtTurnStart = player ? AV(reinterpret_cast<Actor*>(player), kAV_Health) : 0.0f;
            _MESSAGE("Turns: round %d, turn of %08X (seq %d, %.0f AP, attack costs %.0f)%s", g_round, c.refID,
                     c.sequence, g_ap, attack::CostFor(c.actor),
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
            if (!g_bystanders.empty())
                _MESSAGE("Turns: %u bystanders released", static_cast<unsigned>(g_bystanders.size()));
            g_bystanders.clear();   // freeze::ReleaseAll above let them go
            SetPlayerControls(true);
            if (g_inCombat && *g_thePlayer && !g_playerDied)
                autotest::RunConsoleLine("player.RestoreAV ActionPoints 1000");
            if (g_inCombat)
            {
                _MESSAGE("Turns: combat over (%s) after %d rounds", why, g_round);
                bar::Log("Combat is over.");
            }
            g_inCombat = false;
            g_order.clear();
            g_lastHp.clear();
            g_playerMaxAP = 0.0f;
            hud::Hide();
        }
    }

    void Reset() { EndCombat("reset"); }
    bool InCombat() { return g_inCombat; }
    bool IsPlayerTurn()
    {
        return g_inCombat && !g_order.empty() && g_order[g_turn].actor == reinterpret_cast<Actor*>(*g_thePlayer);
    }
    float PlayerAP() { return IsPlayerTurn() ? g_ap : 0.0f; }

    Actor* CombatantFor(TESObjectREFR* ref)
    {
        if (!g_inCombat || !ref || ref == *g_thePlayer)
            return nullptr;
        for (auto& c : g_order)
            if (reinterpret_cast<TESObjectREFR*>(c.actor) == ref)
                return c.actor;
        return nullptr;
    }

    void DebugHover(Actor* a)
    {
        g_debugHover = a;
        g_debugHoverAt = GetTickCount();
    }

    Actor* NearestCombatant()
    {
        PlayerCharacter* p = *g_thePlayer;
        Actor* best = nullptr;
        float bestD = 0.0f;
        if (!p)
            return nullptr;
        for (auto& c : g_order)
        {
            if (c.actor == reinterpret_cast<Actor*>(p) || CombatTarget(c.actor) != reinterpret_cast<Actor*>(p))
                continue;
            const float dx = c.actor->posX - p->posX, dy = c.actor->posY - p->posY, d = dx * dx + dy * dy;
            if (!best || d < bestD)
                best = c.actor, bestD = d;
        }
        return best;
    }

    bool PlayerAttack(Actor* target, int part)
    {
        if (!IsPlayerTurn() || !target)
            return false;
        float cost = attack::CostFor(reinterpret_cast<Actor*>(*g_thePlayer));
        if (part >= 0)
            cost *= attack::kAimedCostMult;
        if (std::round(g_ap) < std::round(cost))   // as shown: "17 AP left, costs 17" is enough
        {
            _MESSAGE("Turns: attack refused, %.0f AP left and it costs %.0f", g_ap, cost);
            Hud("Not enough AP (%.0f of %.0f)", g_ap, cost);
            return false;
        }
        return part >= 0 ? attack::StartAimed(target, part) : attack::Start(target);
    }

    void EndPlayerTurn()
    {
        if (IsPlayerTurn())
        {
            _MESSAGE("Turns: player ends turn with %.1f AP", g_ap);
            move::Stop("end turn");
            attack::Cancel("end turn");
            NextTurn();
        }
    }

    int Combatants(Actor** out, int max)
    {
        int n = 0;
        for (auto& c : g_order)
            if (n < max && c.actor && c.actor != reinterpret_cast<Actor*>(*g_thePlayer))
                out[n++] = c.actor;
        return n;
    }

    void LogState(const char* tag)
    {
        PlayerCharacter* player = *g_thePlayer;
        _MESSAGE("Turns[%s]: combat %d, round %d, turn %u/%u, %s AP %.1f, player hp %.0f/%.0f, AP meter %.0f, freeze %s", tag,
                 g_inCombat, g_round, static_cast<unsigned>(g_turn), static_cast<unsigned>(g_order.size()),
                 IsPlayerTurn() ? "player" : "active NPC", g_ap,
                 player ? AV(player, kAV_Health) : -1.f, player ? BaseAV(player, kAV_Health) : -1.f,
                 player ? AV(player, kAV_ActionPoints) : -1.f,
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

        // The player died: let go of everything at once and stay out of the game's own
        // death and reload path (the 0.17.11 test crashed in it while combat still held on).
        if (g_inCombat && IsDead(reinterpret_cast<Actor*>(player)))
        {
            _MESSAGE("Turns: player died, combat released");
            g_playerDied = true;
            EndCombat("player died");
            return;
        }

        // Balance diagnostics: every drop in the player's health, and who was swinging then.
        {
            static float lastHp = -1.0f;
            const float hp = AV(reinterpret_cast<Actor*>(player), kAV_Health);
            if (g_inCombat && lastHp > 0.0f && hp < lastHp - 0.5f)
            {
                char who[160] = "";
                size_t len = 0;
                for (auto& c : g_order)
                    if (c.actor != reinterpret_cast<Actor*>(player) && attack::IsAttacking(c.actor) && len < sizeof(who) - 12)
                        len += std::snprintf(who + len, sizeof(who) - len, " %08X", c.refID);
                _MESSAGE("Turns: player hit for %.0f (%.0f -> %.0f) on %08X's turn; attacking now:%s", lastHp - hp, lastHp,
                         hp, g_order.empty() ? 0u : g_order[g_turn].refID, len ? who : " nobody");
            }
            lastHp = hp;
        }

        if (now - g_lastScan >= kScanMs)
        {
            g_lastScan = now;
            int hostile = 0;
            std::vector<Actor*> bystanders;
            g_scanBystanders = &bystanders;
            std::vector<Actor*> foes = ScanCombatants(player, hostile);
            g_scanBystanders = nullptr;
            if (g_inCombat)
                UpdateBystanders(bystanders);
            if (hostile > 0 && !IsDead(player))
                g_lastSeenCombat = now;
            if (!g_inCombat && hostile > 0 && !IsDead(player))
            {
                g_playerDied = false;
                g_inCombat = true;
                g_round = 1;
                g_playerMaxAP = AV(reinterpret_cast<Actor*>(player), kAV_ActionPoints);
                g_turn = 0;
                BuildOrder(player, foes);
                {
                    static const char* kDiff[] = { "Very Easy", "Easy", "Normal", "Hard", "Very Hard" };
                    const UInt8 d = player->gameDifficulty;
                    _MESSAGE("Turns: combat starts with %u combatants (difficulty %s%s)", static_cast<unsigned>(g_order.size()),
                             d < 5 ? kDiff[d] : "?", player->isHardcore ? ", Hardcore" : "");
                    // Balance data: each combatant's base, level, health, AP and (creatures) bite damage.
                    for (auto& c : g_order)
                    {
                        TESForm* base = reinterpret_cast<TESObjectREFR*>(c.actor)->baseForm;
                        const bool creature = base && base->typeID == kFormType_TESCreature;
                        char bite[32] = "";
                        if (creature)
                            std::snprintf(bite, sizeof(bite), ", bite damage %u",
                                          static_cast<unsigned>(static_cast<TESCreature*>(base)->attackDmg.damage));
                        _MESSAGE("Turns:   %08X base %08X %s hp %.0f, attack %.0f AP%s", c.refID, base ? base->refID : 0u,
                                 Name(c.actor), AV(c.actor, kAV_Health), attack::CostFor(c.actor), bite);
                    }
                }
                bar::Log("Combat!");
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
                        bar::Log("%s is down.", Name(a));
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

        Actor* active = g_order[g_turn].actor;
        // While others act, the meter shows empty (as in Fallout, AP is spent until your turn).
        SyncPlayerAPMeter(player, IsPlayerTurn() ? g_ap : 0.0f, false);
        UpdatePanel(player, false);
        // Attacks cost AP: charged once when the attack animation starts.
        const bool attacking = attack::IsAttacking(active);
        if (attacking && !g_activeWasAttacking)
        {
            const float cost = attack::ChargeFor(active);
            g_attackStarted = now;
            g_lastActivity = now;
            if (!IsPlayerTurn() && g_ap + kNpcApGrace < cost)   // the shuffle into position costs a little: 29 AP still pays a 30 AP bite
            {
                // The AI swung without the AP for it: the turn is over, the swing waits.
                _MESSAGE("Turns: %08X ends turn (tried an attack with %.0f AP, needs %.0f)", active->refID,
                         g_ap < 0 ? 0.0f : g_ap, cost);
                g_activeWasAttacking = false;
                NextTurn();
                return;
            }
            g_ap -= cost;
            ++g_attacksThisTurn;
            _MESSAGE("Turns: %08X attacks (-%.0f AP, %.0f left)", active->refID, cost, g_ap < 0 ? 0.0f : g_ap);
            UpdatePanel(*g_thePlayer, true);
        }
        // One paid attack, one hit. A gecko's bite animation can chain several bites while
        // it reads as a single attack (seen: 2 paid attacks, 7 bites). Every hit after the
        // first in a swing is charged as another attack, and the turn ends when AP runs out.
        {
            if (attacking && !g_activeWasAttacking)
                g_hitsThisSwing = 0;
            int hits = 0;
            for (auto& c : g_order)
            {
                if (c.actor == active)
                    continue;
                const float hp = AV(c.actor, kAV_Health);
                auto it = std::find_if(g_lastHp.begin(), g_lastHp.end(), [&](const HpMark& m) { return m.id == c.refID; });
                if (it == g_lastHp.end())
                    g_lastHp.push_back({ c.refID, hp });
                else
                {
                    if (hp < it->hp - 0.5f)
                        ++hits;
                    it->hp = hp;
                }
            }
            if (!IsPlayerTurn() && hits > 0)
            {
                g_hitsThisSwing += hits;
                if (g_hitsThisSwing > 1 || g_attacksThisTurn == 0)
                {
                    const float cost = attack::CostFor(active);
                    g_ap -= cost;
                    ++g_attacksThisTurn;
                    _MESSAGE("Turns: %08X landed another hit in the same swing (-%.0f AP, %.0f left)", active->refID, cost,
                             g_ap < 0 ? 0.0f : g_ap);
                    UpdatePanel(*g_thePlayer, true);
                    if (std::round(g_ap) < std::round(cost))
                    {
                        _MESSAGE("Turns: %08X ends turn (hits used up its AP, %d attacks)", active->refID, g_attacksThisTurn);
                        g_activeWasAttacking = false;
                        NextTurn();
                        return;
                    }
                }
            }
        }
        if (!attacking && g_activeWasAttacking)
            g_attackEnded = now;
        g_activeWasAttacking = attacking;
        const bool settling = (attacking && now - g_attackStarted < kMaxSwingMs) ||
                              (!attacking && g_attackEnded && now - g_attackEnded < kAfterAttackMs);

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
                move::Stop("out of AP");
                if (!attack::Busy() && !settling)
                {
                    _MESSAGE("Turns: player out of AP");
                    NextTurn();
                }
                return;
            }
            // Fallout 2 style: once your last attack has played out and you can't
            // afford another, the turn passes on its own (you can still walk first:
            // this only fires after an attack, never while you're moving).
            if (cfg.autoEndTurn && g_attacksThisTurn > 0 && !attack::Busy() && !settling &&
                !move::IsMoving() && !ManualMove() &&
                std::round(g_ap) < std::round(attack::CostFor(reinterpret_cast<Actor*>(player))))
            {
                _MESSAGE("Turns: player can't afford another attack (%.0f AP), turn ends", g_ap);
                Hud("Out of AP for attacks: turn ends");
                EndPlayerTurn();
                return;
            }
            const bool spaceDown = (GetAsyncKeyState(cfg.keyEndTurn) & 0x8000) != 0;
            static bool wasDown = false;
            if (spaceDown && !wasDown && !attack::Busy())
                EndPlayerTurn();
            wasDown = spaceDown;
            return;
        }

        // NPC turn: the game's own AI acts; it pays AP for walking and attacking,
        // and the turn ends when it cannot afford another attack, runs dry, or idles.
        const float dx = active->posX - g_npcLastPos[0], dy = active->posY - g_npcLastPos[1];
        const float moved = std::sqrt(dx * dx + dy * dy);
        if (moved > 1.0f && moved < 500.0f && !attacking)
        {
            g_ap -= moved / cfg.moveUnitsPerAP;
            if (moved > 2.0f)
                g_lastActivity = now;
        }
        g_npcLastPos[0] = active->posX;
        g_npcLastPos[1] = active->posY;
        const char* why = nullptr;
        if (!settling)
        {
            if (g_ap <= 0.0f)
                why = "out of AP";
            else if (g_attacksThisTurn > 0 && g_ap + kNpcApGrace < attack::CostFor(active))
                why = "can't afford another attack";
            else if (now - g_lastActivity >= kNpcIdleMs)
            {
                // An NPC standing next to its target without swinging (geckos that spawned on
                // top of the player, or that swung once and then waited out the AI's own attack
                // cooldown with AP to spare): restart its fight once before giving up.
                Actor* t = CombatTarget(active);
                if (!g_nudged && t && AV(t, kAV_Health) > 0.0f)
                {
                    g_nudged = true;
                    g_lastActivity = now;
                    char line[64];
                    std::snprintf(line, sizeof(line), "%08X.StartCombat %08X", active->refID, t->refID);
                    autotest::RunConsoleLine(line);
                    _MESSAGE("Turns: %08X idle on its turn, restarting its attack on %08X", active->refID, t->refID);
                }
                else
                    why = "idle";
            }
        }
        if (!why && now - g_turnStart >= static_cast<DWORD>(cfg.npcTurnSeconds * 1000.0f))
            why = "time cap";
        if (why)
        {
            _MESSAGE("Turns: %08X ends turn (%s, %d attacks, %.0f AP left)", active->refID, why, g_attacksThisTurn,
                     g_ap < 0 ? 0.0f : g_ap);
            if (g_attacksThisTurn > 0)
            {
                PlayerCharacter* pc = *g_thePlayer;
                const float lost = pc ? g_playerHpAtTurnStart - AV(reinterpret_cast<Actor*>(pc), kAV_Health) : 0.0f;
                if (lost >= 0.5f)
                    bar::Log("%s hit you: -%.0f HP", Name(active), lost);
                else if (CombatTarget(active) == reinterpret_cast<Actor*>(pc))
                    bar::Log("%s missed you.", Name(active));
            }
            NextTurn();
        }
    }
}
