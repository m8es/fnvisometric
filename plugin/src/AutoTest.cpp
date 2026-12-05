#include "AutoTest.h"

#include <Windows.h>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>
#include <cstring>

#include "common/IDebugLog.h"
#include "nvse/PluginAPI.h"
#include "nvse/GameAPI.h"
#include "nvse/GameObjects.h"
#include "nvse/GameForms.h"
#include "nvse/GameTypes.h"
#include "nvse/GameTiles.h"
#include "nvse/GameUI.h"

#include "Addresses.h"
#include "Attack.h"
#include "AimedShot.h"
#include "Config.h"
#include "IsoCamera.h"
#include "Cursor.h"
#include "Move.h"
#include "Occlusion.h"
#include "Turns.h"
#include "HeadFilter.h"
#include "TravelMap.h"
#include "CharSheet.h"
#include "Picking.h"
#include "Version.h"

namespace fnviso::autotest
{
    namespace
    {
        using SaveScreenshotFn = void(__cdecl*)(const char* path);

        enum class Stage { Off, WaitMenu, Loading, Settle, Steps, Quit, Done };

        struct Step
        {
            const char* name;
            void (*action)();
            unsigned waitMs = 0;   // 0 = kStepWaitMs
        };

        void NoOp() {}
        void Announce() { QueueUIMessage("FNV Isometric " FNVISO_VERSION_STRING " loaded", 0, nullptr, nullptr, 4.0f, false); }
        void RotateRight() { camera::RotateSteps(1); }
        void RotateBack() { camera::RotateSteps(-1); }
        void ZoomIn() { camera::ZoomSteps(2); }
        void ZoomOut() { camera::ZoomSteps(-4); }
        void CameraOff() { camera::SetActive(false); }
        void CursorCrate() { cursor::SetPos(0.70f, 0.50f); }
        void CursorGround() { cursor::SetPos(0.30f, 0.35f); }
        void ClickGround() { cursor::Click(); }
        // Far point back toward the start, down-right on screen; screenshot ~1 s in.
        void AimFar() { cursor::SetPos(0.75f, 0.78f); }   // above the bottom bar
        void LogMove()
        {
            PlayerCharacter* p = *g_thePlayer;
            _MESSAGE("AutoTest:   player at (%.0f, %.0f, %.0f), %s", p ? p->posX : 0.f, p ? p->posY : 0.f,
                     p ? p->posZ : 0.f, move::IsMoving() ? "moving" : "stopped");
        }
        void ClickAndLog() { cursor::Click(); LogMove(); }

        void RunConsole(const char* line);

        // Interior roof-cut check: needs [AutoTest] sInteriorCell (an interior editor ID).
        void GoInterior()
        {
            const char* cell = GetConfig().autoTestInterior;
            if (!*cell)
            {
                _MESSAGE("AutoTest:   no sInteriorCell set, interior steps are no-ops");
                return;
            }
            char line[200];
            std::snprintf(line, sizeof(line), "coc %s", cell);
            RunConsole(line);
        }
        void CutsOff() { occlusion::SetSuspended(true); }

        // Ranged-attack test: give the player a one-handed pistol from FalloutNV.esm and
        // ammo for it (test only, never saved). Found by scanning form IDs, so no
        // hard-coded IDs: the first playable-looking WEAP of type OneHandPistol whose
        // ammo is a plain AMMO form.
        void ArmPistol()
        {
            const char* chosenName = nullptr;
            UInt32 weapId = 0, ammoId = 0;
            for (UInt32 id = 0x800; id < 0x00200000 && !weapId; ++id)
            {
                TESForm* f = LookupFormByID(id);
                if (!f || f->typeID != kFormType_TESObjectWEAP)
                    continue;
                auto* w = static_cast<TESObjectWEAP*>(f);
                if (w->eWeaponType != 3 || w->value.value == 0 || !w->ammo.ammo ||
                    w->ammo.ammo->typeID != kFormType_TESAmmo)
                    continue;
                const char* name = GetFullName(w);
                if (!name || !*name || !std::strcmp(name, "<no name>"))
                    continue;
                weapId = id;
                ammoId = w->ammo.ammo->refID;
                chosenName = name;
            }
            if (!weapId)
            {
                _MESSAGE("AutoTest:   no pistol found, attacks stay unarmed");
                return;
            }
            _MESSAGE("AutoTest:   arming \"%s\" %08X with ammo %08X (%s)", chosenName, weapId, ammoId,
                     GetFullName(LookupFormByID(ammoId)));
            char line[96];
            std::snprintf(line, sizeof(line), "player.additem %08X 1", weapId);
            RunConsole(line);
            std::snprintf(line, sizeof(line), "player.additem %08X 60", ammoId);
            RunConsole(line);
            std::snprintf(line, sizeof(line), "player.equipitem %08X 0 1", weapId);
            RunConsole(line);
        }

        void CombatAttack();

        // Melee test: a one-handed melee weapon (type 1) with a name and a value.
        void ArmMelee()
        {
            for (UInt32 id = 0x800; id < 0x00200000; ++id)
            {
                TESForm* f = LookupFormByID(id);
                if (!f || f->typeID != kFormType_TESObjectWEAP)
                    continue;
                auto* w = static_cast<TESObjectWEAP*>(f);
                if (w->eWeaponType != 1 || w->value.value == 0)
                    continue;
                const char* name = GetFullName(w);
                if (!name || !*name || !std::strcmp(name, "<no name>"))
                    continue;
                _MESSAGE("AutoTest:   arming melee \"%s\" %08X", name, id);
                char line[96];
                std::snprintf(line, sizeof(line), "player.additem %08X 1", id);
                RunConsole(line);
                std::snprintf(line, sizeof(line), "player.equipitem %08X 0 1", id);
                RunConsole(line);
                return;
            }
            _MESSAGE("AutoTest:   no melee weapon found");
        }
        void MeleeForceMiss()
        {
            attack::TestForceChance(0);
            _MESSAGE("AutoTest:   melee attack with a forced MISS roll");
            CombatAttack();
        }
        void MeleeNormal()
        {
            attack::TestForceChance(-1);
            _MESSAGE("AutoTest:   melee attack with a normal roll");
            CombatAttack();
        }

        // Combat prototype: needs [AutoTest] sHostileForm (hex base form ID of a hostile creature).
        void SpawnHostile()
        {
            const char* form = GetConfig().autoTestHostile;
            if (!*form)
            {
                _MESSAGE("AutoTest:   no sHostileForm set, combat steps are no-ops");
                return;
            }
            // Test only (never saved): lots of health instead of god mode, so damage taken
            // during frozen turns shows up in the log.
            RunConsole("player.setav health 400");
            char line[96];
            std::snprintf(line, sizeof(line), "player.placeatme %s 2", form);
            RunConsole(line);
        }
        void CombatLog() { turns::LogState("step"); }
        void CombatEndTurn() { turns::EndPlayerTurn(); turns::LogState("after end turn"); }
        // Pathing test indoors: walk to a spot 600 units away diagonally; the log shows
        // whether the navmesh route was found and each waypoint reached.
        float g_crossStart[3] = {};
        // Cross-cell path: a point past the next exterior cell edge (cells are 4096 units).
        void PathCrossCell()
        {
            PlayerCharacter* p = *g_thePlayer;
            if (!p)
                return;
            g_crossStart[0] = p->posX; g_crossStart[1] = p->posY; g_crossStart[2] = p->posZ;
            const float cellX = std::floor(p->posX / 4096.0f);
            const float edge = (cellX + 1.0f) * 4096.0f;
            const float goal[3] = { edge + 500.0f, p->posY, p->posZ };
            _MESSAGE("AutoTest:   cross-cell walk from (%.0f, %.0f) to (%.0f, %.0f), cell edge at x=%.0f", p->posX,
                     p->posY, goal[0], goal[1], edge);
            move::Start(goal);
        }
        void PathBack()
        {
            PlayerCharacter* p = *g_thePlayer;
            if (!p)
                return;
            // Back to where the cross-cell walk started, so the combat steps begin at the usual spot.
            const float goal[3] = { g_crossStart[0], g_crossStart[1], g_crossStart[2] };
            _MESSAGE("AutoTest:   walk back to (%.0f, %.0f)", goal[0], goal[1]);
            move::Start(goal);
        }
        void PathInterior()
        {
            PlayerCharacter* p = *g_thePlayer;
            if (!p)
                return;
            const float goal[3] = { p->posX + 420.0f, p->posY + 420.0f, p->posZ };
            move::Start(goal);
        }
        // M4 groundwork: what does dialogue look like in the iso view today?
        // Talk to the nearest NPC (the saloon has Trudy), then close with Tab.
        void LogDialogue()
        {
            const std::uint8_t* menu = *reinterpret_cast<std::uint8_t* const*>(0x011D9510);
            if (!menu)
            {
                _MESSAGE("AutoTest:   no dialogue open");
                return;
            }
            _MESSAGE("AutoTest:   dialogue state %d, goodbye %d, zoomed %.2f, response shown %d",
                     *reinterpret_cast<const int*>(menu + 0x28), *reinterpret_cast<const int*>(menu + 0x2C),
                     *reinterpret_cast<const float*>(menu + 0x128), menu[0x104]);
        }
        // Trudy (Prospector Saloon owner) has real dialogue; generic patrons only bark.
        // Her ref is persistent in FalloutNV.esm: find it by scanning form IDs for a
        // Character whose base is named "Trudy", then start a conversation from the console.
        // Talking test: every living, enabled NPC in the player's cell, named ones first
        // (generic patrons only bark). Each 07h* step moves next to the next candidate and
        // activates it, until a conversation opens.
        std::vector<TESObjectREFR*> g_talkers;
        size_t g_talkNext = 0;
        void TalkNearest()
        {
            PlayerCharacter* p = *g_thePlayer;
            g_talkers.clear();
            g_talkNext = 0;
            if (!p || !p->parentCell)
                return;
            std::vector<TESObjectREFR*> generic;
            for (UInt32 id = 0x800; id < 0x00200000; ++id)
            {
                TESForm* f = LookupFormByID(id);
                if (!f || f->typeID != 0x3B)
                    continue;
                auto* r = static_cast<TESObjectREFR*>(f);
                if (r->parentCell != p->parentCell || !r->baseForm || (r->flags & 0x800) /* disabled */)
                    continue;
                auto* a = static_cast<Actor*>(r);
                if (a->avOwner.Fn_03(16) <= 0.0f)
                    continue;
                const char* name = GetFullName(r->baseForm);
                _MESSAGE("AutoTest:   NPC %08X \"%s\" at (%.0f, %.0f)", r->refID, name, r->posX, r->posY);
                if (std::strstr(name, "Settler") || std::strstr(name, "Gambler") || std::strstr(name, "Patron"))
                    generic.push_back(r);
                else
                    g_talkers.push_back(r);
            }
            g_talkers.insert(g_talkers.end(), generic.begin(), generic.end());
            _MESSAGE("AutoTest:   %u talk candidates", static_cast<unsigned>(g_talkers.size()));
        }
        void TalkNext()
        {
            if (*reinterpret_cast<void* const*>(0x011D9510) || g_talkNext >= g_talkers.size())
                return;
            TESObjectREFR* r = g_talkers[g_talkNext++];
            _MESSAGE("AutoTest:   trying %08X \"%s\"", r->refID, GetFullName(r->baseForm));
            char line[64];
            std::snprintf(line, sizeof(line), "player.moveto %08X", r->refID);
            RunConsole(line);
            std::snprintf(line, sizeof(line), "%08X.Activate player", r->refID);
            RunConsole(line);
        }
        void CloseDialogue()
        {
            LogDialogue();
            // TapKey doesn't reach menus. Do what DialogMenu::DoIdle does when the speaker
            // can't talk any more: DialogMenu::Close (0x00762160, thiscall), then
            // fCameraTransitionTime (+0x108) = 0 and eDialogState (+0x28) = eCameraZoomOut (4);
            // the menu zooms back out and goes away on its own.
            if (auto* menu = *reinterpret_cast<std::uint8_t* const*>(0x011D9510))
            {
                if (*reinterpret_cast<int*>(menu + 0x28) == 4)
                    return;
                _MESSAGE("AutoTest:   ending the conversation");
                using CloseFn = void(__thiscall*)(void*);
                reinterpret_cast<CloseFn>(0x00762160)(menu);
                *reinterpret_cast<float*>(menu + 0x108) = 0.0f;
                *reinterpret_cast<int*>(menu + 0x28) = 4;
            }
        }
        // End the turn with the bar's END TURN button (HUD rect 148..282 x 864..898).
        void ClickEndTurnButton()
        {
            cursor::SetPos(215.0f / 1280.0f, 881.0f / 960.0f);
            cursor::Click();
        }
        void AimOpen()
        {
            Actor* foe = turns::NearestCombatant();
            _MESSAGE("AutoTest:   aimed panel on %08X -> %s", foe ? foe->refID : 0u,
                     aimed::Open(foe) ? "open" : "refused");
        }
        void AimHead()
        {
            attack::TestForceChance(100);   // make sure the head shot lands, to see the limb hit
            aimed::TestClickPart(0);
        }
        void AimAfter()
        {
            attack::TestForceChance(-1);
            CombatLog();
        }
        void CombatHover()
        {
            Actor* foe = turns::NearestCombatant();
            turns::DebugHover(foe);
            _MESSAGE("AutoTest:   hover %08X", foe ? foe->refID : 0u);
        }
        void CombatAttack()
        {
            Actor* foe = turns::NearestCombatant();
            _MESSAGE("AutoTest:   attack %08X -> %s", foe ? foe->refID : 0u,
                     foe && turns::PlayerAttack(foe) ? "started" : "refused");
        }
        void CutsOn() { occlusion::SetSuspended(false); }
        // Shooting at things (Back in the Saddle): a bottle placed in front of the player,
        // shot with the out-of-combat free shot. Test only, never saved.
        TESObjectREFR* g_bottle = nullptr;
        float g_bottleWas[3] = {};
        UInt32 g_bottleBase = 0;
        float RenderedZ(TESObjectREFR* r)
        {
            NiNode* n = r ? r->GetNiNode() : nullptr;
            return n ? reinterpret_cast<const float*>(reinterpret_cast<std::uint8_t*>(n) + 0x8C)[2] : -1.0f;
        }
        bool Breakable(TESForm* f)
        {
            auto* d = f ? DYNAMIC_CAST(f, TESForm, BGSDestructibleObjectForm) : nullptr;
            return d && d->data;
        }
        // Survey: bottles placed in the cells around the player (Sunny's fence bottles in
        // Goodsprings), with their base type and whether they break. Returns a breakable base.
        UInt32 SurveyNearbyBottles()
        {
            PlayerCharacter* p = *g_thePlayer;
            TESObjectCELL* here = p ? p->parentCell : nullptr;
            TESWorldSpace* ws = here ? here->worldSpace : nullptr;
            if (!ws)
                return 0;
            using CellAtFn = TESObjectCELL*(__thiscall*)(TESWorldSpace*, SInt32, SInt32);
            const SInt32 cx = static_cast<SInt32>(std::floor(p->posX / 4096.0f)), cy = static_cast<SInt32>(std::floor(p->posY / 4096.0f));
            UInt32 found = 0, breakable = 0;
            for (SInt32 gx = cx - 3; gx <= cx + 3; ++gx)
                for (SInt32 gy = cy - 3; gy <= cy + 3; ++gy)
                {
                    TESObjectCELL* c = reinterpret_cast<CellAtFn>(0x005875A0)(ws, gx, gy);
                    if (!c)
                        continue;
                    for (auto* node = c->objectList.Head(); node; node = node->next)
                    {
                        TESObjectREFR* r = node->data;
                        TESForm* b = r ? r->baseForm : nullptr;
                        const char* name = b ? GetFullName(b) : nullptr;
                        if (!name || !(std::strstr(name, "Bottle") || std::strstr(name, "Sarsaparilla") || std::strstr(name, "Can")))
                            continue;
                        const bool br = Breakable(b);
                        if (found++ < 24)
                            _MESSAGE("AutoTest:   nearby \"%s\" ref %08X base %08X type %u at (%.0f, %.0f, %.0f) disabled %d breakable %d",
                                     name, r->refID, b->refID, static_cast<unsigned>(b->typeID), r->posX, r->posY, r->posZ,
                                     (r->flags & 0x800) ? 1 : 0, br ? 1 : 0);
                        if (br && !breakable)
                            breakable = b->refID;
                    }
                }
            _MESSAGE("AutoTest:   %u bottles/cans in the cells around the player, breakable base %08X", found, breakable);
            return breakable;
        }
        // What makes Sunny's bottles count: dump the bottle's script (variables, event bytecode).
        void DumpScript(TESForm* base)
        {
            auto* sf = base ? DYNAMIC_CAST(base, TESForm, TESScriptableForm) : nullptr;
            Script* sc = sf ? sf->script : nullptr;
            if (!sc)
            {
                _MESSAGE("AutoTest:   base %08X has no script", base ? base->refID : 0u);
                return;
            }
            _MESSAGE("AutoTest:   base %08X script %08X, %u bytes, %u vars, text %s", base->refID, sc->refID,
                     sc->info.dataLength, sc->info.varCount, sc->text ? "yes" : "no");
            if (sc->text)
                _MESSAGE("AutoTest:   script text: %.1500s", sc->text);
            for (auto* v = sc->varList.Head(); v; v = v->next)
                if (v->data)
                    _MESSAGE("AutoTest:   script var %u \"%s\"", v->data->idx, v->data->name.CStr());
            const UInt8* d = static_cast<const UInt8*>(sc->data);
            const UInt32 n = d ? (sc->info.dataLength < 512 ? sc->info.dataLength : 512) : 0;
            char hex[3 * 64 + 1];
            for (UInt32 i = 0; i < n; i += 64)
            {
                int k = 0;
                for (UInt32 j = i; j < n && j < i + 64; ++j)
                    k += std::snprintf(hex + k, sizeof(hex) - k, "%02X ", d[j]);
                _MESSAGE("AutoTest:   script %04X: %s", i, hex);
            }
        }
        // Sunny's fence bottle (base 0010A1F6, scripted): a copy placed in front of the player,
        // with Back in the Saddle (0010A214) marked running in memory only (never saved), so its
        // hit block can count. Logs the quest's variables before and after the shot.
        TESObjectREFR* g_fenceBottle = nullptr;
        float g_fenceWas[3] = {};
        UInt8 g_questFlagsWas = 0;
        bool g_questTouched = false;
        void QuestVars(const char* when)
        {
            auto* q = static_cast<TESQuest*>(LookupFormByID(0x0010A214));
            if (!q || q->typeID != kFormType_TESQuest)
            {
                _MESSAGE("AutoTest:   quest 0010A214 not found");
                return;
            }
            char buf[400];
            int k = std::snprintf(buf, sizeof(buf), "quest \"%s\" flags %02X stage %u vars:", q->editorName.CStr(),
                                  q->flags, static_cast<unsigned>(q->currentStage));
            if (q->scriptEventList && q->scriptEventList->m_vars)
                for (auto* v = q->scriptEventList->m_vars->Head(); v && k < 360; v = v->next)
                    if (v->data)
                        k += std::snprintf(buf + k, sizeof(buf) - k, " %u=%g", v->data->id, v->data->data);
            _MESSAGE("AutoTest:   %s: %s", when, buf);
        }
        void FenceBottleGo()
        {
            g_fenceBottle = nullptr;
            PlayerCharacter* p = *g_thePlayer;
            DumpScript(LookupFormByID(0x0010A1F6));
            if (!p)
                return;
            RunConsole("player.placeatme 0010A1F6 1");
            if (auto* q = static_cast<TESQuest*>(LookupFormByID(0x0010A214)))
                if (q->typeID == kFormType_TESQuest)
                {
                    g_questFlagsWas = q->flags;
                    q->flags |= 1;
                    g_questTouched = true;
                }
            QuestVars("before");
        }
        void FenceBottlePlace()
        {
            PlayerCharacter* p = *g_thePlayer;
            TESObjectCELL* cell = p ? p->parentCell : nullptr;
            float best = 1e9f;
            TESWorldSpace* ws = cell ? cell->worldSpace : nullptr;
            using CellAtFn = TESObjectCELL*(__thiscall*)(TESWorldSpace*, SInt32, SInt32);
            const SInt32 cx = p ? static_cast<SInt32>(std::floor(p->posX / 4096.0f)) : 0;
            const SInt32 cy = p ? static_cast<SInt32>(std::floor(p->posY / 4096.0f)) : 0;
            for (SInt32 gx = cx - 1; gx <= cx + 1; ++gx)
                for (SInt32 gy = cy - 1; gy <= cy + 1; ++gy)
                {
                    TESObjectCELL* c = ws ? reinterpret_cast<CellAtFn>(0x005875A0)(ws, gx, gy) : cell;
                    if (!c)
                        continue;
                    for (auto* node = c->objectList.Head(); node; node = node->next)
                    {
                        TESObjectREFR* r = node->data;
                        if (!r || !r->baseForm || r->baseForm->refID != 0x0010A1F6 || r->refID < 0xFF000000)
                            continue;
                        const float d = std::hypot(r->posX - p->posX, r->posY - p->posY);
                        if (d < best) { best = d; g_fenceBottle = r; }
                    }
                    if (!ws)
                        break;
                }
            if (!g_fenceBottle)
            {
                _MESSAGE("AutoTest:   placed fence bottle not found");
                return;
            }
            const float h = p->rotZ;
            const float x = p->posX + 300.0f * std::sin(h), y = p->posY + 300.0f * std::cos(h);
            using SetPosFn = void(__cdecl*)(TESObjectREFR*, char, float);
            reinterpret_cast<SetPosFn>(0x005C0740)(g_fenceBottle, 'X', x);
            reinterpret_cast<SetPosFn>(0x005C0740)(g_fenceBottle, 'Y', y);
            reinterpret_cast<SetPosFn>(0x005C0740)(g_fenceBottle, 'Z', p->posZ + 40.0f);
            _MESSAGE("AutoTest:   fence bottle copy %08X moved to (%.0f, %.0f, %.0f)", g_fenceBottle->refID, x, y, p->posZ + 40.0f);
        }
        void FenceBottleShoot()
        {
            PlayerCharacter* p = *g_thePlayer;
            if (!g_fenceBottle || !p)
                return;
            g_fenceWas[0] = g_fenceBottle->posX; g_fenceWas[1] = g_fenceBottle->posY; g_fenceWas[2] = g_fenceBottle->posZ;
            _MESSAGE("AutoTest:   fence bottle at (%.0f, %.0f, %.0f), disabled %d, 3D %p, weapon out %d",
                     g_fenceBottle->posX, g_fenceBottle->posY, g_fenceBottle->posZ, (g_fenceBottle->flags & 0x800) ? 1 : 0,
                     static_cast<void*>(g_fenceBottle->GetNiNode()), p->IsWeaponOut() ? 1 : 0);
            float pt[3] = { g_fenceBottle->posX, g_fenceBottle->posY, g_fenceBottle->posZ + 2.0f };
            cursor::ShotPoint(g_fenceBottle, pt);
            _MESSAGE("AutoTest:   free shot at the fence bottle -> %s", attack::StartAtPoint(pt, g_fenceBottle) ? "started" : "refused");
        }
        void FenceBottleAfter()
        {
            if (g_fenceBottle)
            {
                const float dx = g_fenceBottle->posX - g_fenceWas[0], dy = g_fenceBottle->posY - g_fenceWas[1],
                            dz = g_fenceBottle->posZ - g_fenceWas[2];
                _MESSAGE("AutoTest:   fence bottle moved %.0f units (%.0f, %.0f, %.0f), disabled %d, 3D %p, rendered z %.0f",
                         std::sqrt(dx * dx + dy * dy + dz * dz), dx, dy, dz, (g_fenceBottle->flags & 0x800) ? 1 : 0,
                         static_cast<void*>(g_fenceBottle->GetNiNode()), RenderedZ(g_fenceBottle));
            }
            QuestVars("after");
            if (g_questTouched)
                if (auto* q = static_cast<TESQuest*>(LookupFormByID(0x0010A214)))
                    q->flags = g_questFlagsWas;
            g_questTouched = false;
        }

        void BottleSpawn()
        {
            RunConsole("killall");
            g_bottle = nullptr;
            g_bottleBase = SurveyNearbyBottles();
            UInt32 anyBottle = 0;
            for (UInt32 id = 0x800; id < 0x00200000 && !g_bottleBase; ++id)
            {
                TESForm* f = LookupFormByID(id);
                if (!f || f->typeID != kFormType_TESObjectMISC)
                    continue;
                const char* name = GetFullName(f);
                if (name && std::strstr(name, "Bottle"))
                {
                    // Prefer one that breaks when shot (has destruction data), like Sunny's.
                    const bool breaks = Breakable(f);
                    if (!anyBottle)
                        anyBottle = id;
                    if (breaks)
                    {
                        g_bottleBase = id;
                        _MESSAGE("AutoTest:   breakable bottle base \"%s\" %08X", name, id);
                    }
                }
            }
            if (!g_bottleBase && anyBottle)
            {
                g_bottleBase = anyBottle;
                _MESSAGE("AutoTest:   no breakable bottle, using \"%s\" %08X", GetFullName(LookupFormByID(anyBottle)), anyBottle);
            }
            if (!g_bottleBase)
                return;
            char line[96];
            std::snprintf(line, sizeof(line), "player.placeatme %08X 1", g_bottleBase);
            RunConsole(line);
            // Back in the Saddle hands you a Varmint Rifle: use that (a bullet, not a beam).
            UInt32 rifle = 0, ammo = 0;
            for (UInt32 id = 0x800; id < 0x00200000 && !rifle; ++id)
            {
                TESForm* f = LookupFormByID(id);
                if (!f || f->typeID != kFormType_TESObjectWEAP)
                    continue;
                const char* name = GetFullName(f);
                auto* w = static_cast<TESObjectWEAP*>(f);
                (void)w;
                if (name && !std::strcmp(name, "Varmint Rifle"))
                    rifle = id;
            }
            for (UInt32 id = 0x800; id < 0x00200000 && rifle && !ammo; ++id)
            {
                TESForm* f = LookupFormByID(id);
                const char* name = f && f->typeID == kFormType_TESAmmo ? GetFullName(f) : nullptr;
                if (name && !std::strcmp(name, "5.56mm Round"))
                    ammo = id;
            }
            if (!rifle || !ammo)
            {
                _MESSAGE("AutoTest:   no Varmint Rifle (%08X) or 5.56mm ammo (%08X), using a pistol", rifle, ammo);
                ArmPistol();
                return;
            }
            _MESSAGE("AutoTest:   arming Varmint Rifle %08X", rifle);
            std::snprintf(line, sizeof(line), "player.additem %08X 1", rifle);
            RunConsole(line);
            std::snprintf(line, sizeof(line), "player.additem %08X 40", ammo);
            RunConsole(line);
            std::snprintf(line, sizeof(line), "player.equipitem %08X 0 1", rifle);
            RunConsole(line);
        }
        void BottleFind()
        {
            PlayerCharacter* p = *g_thePlayer;
            TESObjectCELL* cell = p ? p->parentCell : nullptr;
            float best = 1e9f;
            if (cell)
                for (auto* node = cell->objectList.Head(); node; node = node->next)
                {
                    TESObjectREFR* r = node->data;
                    if (!r || !r->baseForm || r->baseForm->refID != g_bottleBase)
                        continue;
                    const float d = std::hypot(r->posX - p->posX, r->posY - p->posY);
                    if (d < best)
                    {
                        best = d;
                        g_bottle = r;
                    }
                }
            if (!g_bottle)
            {
                _MESSAGE("AutoTest:   placed bottle not found in the cell");
                return;
            }
            // Put it on the ground 300 units in front of the player (placeatme drops it on the player).
            const float h = p->rotZ;
            const float x = p->posX + 300.0f * std::sin(h), y = p->posY + 300.0f * std::cos(h);
            using SetPosFn = void(__cdecl*)(TESObjectREFR*, char, float);
            reinterpret_cast<SetPosFn>(0x005C0740)(g_bottle, 'X', x);
            reinterpret_cast<SetPosFn>(0x005C0740)(g_bottle, 'Y', y);
            reinterpret_cast<SetPosFn>(0x005C0740)(g_bottle, 'Z', p->posZ + 40.0f);
            _MESSAGE("AutoTest:   bottle %08X moved to (%.0f, %.0f, %.0f), 300 units in front", g_bottle->refID, x, y, p->posZ + 40.0f);
        }
        void BottleShoot()
        {
            PlayerCharacter* p = *g_thePlayer;
            if (!g_bottle || !p)
                return;
            g_bottleWas[0] = g_bottle->posX; g_bottleWas[1] = g_bottle->posY; g_bottleWas[2] = g_bottle->posZ;
            _MESSAGE("AutoTest:   bottle %08X at (%.0f, %.0f, %.0f), %.0f units away; shooting", g_bottle->refID,
                     g_bottle->posX, g_bottle->posY, g_bottle->posZ,
                     std::hypot(g_bottle->posX - p->posX, g_bottle->posY - p->posY));
            float pt[3] = { g_bottle->posX, g_bottle->posY, g_bottle->posZ + 2.0f };
            cursor::ShotPoint(g_bottle, pt);
            _MESSAGE("AutoTest:   free shot -> %s", attack::StartAtPoint(pt, g_bottle) ? "started" : "refused");
        }
        void BottleAfter()
        {
            if (!g_bottle)
                return;
            const float dx = g_bottle->posX - g_bottleWas[0], dy = g_bottle->posY - g_bottleWas[1],
                        dz = g_bottle->posZ - g_bottleWas[2];
            _MESSAGE("AutoTest:   bottle moved %.0f units (%.0f, %.0f, %.0f), disabled %d, 3D %p, rendered z %.0f", std::sqrt(dx * dx + dy * dy + dz * dz),
                     dx, dy, dz, (g_bottle->flags & 0x800) ? 1 : 0, static_cast<void*>(g_bottle->GetNiNode()), RenderedZ(g_bottle));
        }

        // Travel map test. Vanilla fast travel autosaves (bSaveOnTravel); tests never save,
        // so that setting is switched off in memory first (Setting at 0x011D8980: vtbl, value, name).
        bool NoTravelSave()
        {
            auto* setting = reinterpret_cast<std::uint8_t*>(0x011D8980);
            const char* name = *reinterpret_cast<const char* const*>(setting + 8);
            if (!name || std::strncmp(name, "bSaveOnTravel", 13) != 0)
            {
                _MESSAGE("AutoTest:   bSaveOnTravel setting not where expected (\"%s\"), travel steps skipped",
                         name ? name : "(null)");
                return false;
            }
            setting[4] = 0;
            _MESSAGE("AutoTest:   %s = 0 for this run", name);
            return true;
        }
        bool g_travelOk = false;
        int g_travelDest = -1;
        void ClearFoes()
        {
            g_travelOk = NoTravelSave();
            RunConsole("killall");
            RunConsole("tmm 1 1 1");   // test only, never saved: every map marker shown and travelable
        }
        // The "revise your character" box (leaving Goodsprings) pauses the game and blocks travel:
        // close it the way a player would (Enter picks its default button), then by command.
        void CloseMenus()
        {
            if (!travelmap::MenuPaused())
                return;
            _MESSAGE("AutoTest:   a pausing menu is open, closing it");
            RunConsole("TapKey 28");
            RunConsole("CloseAllMenus");
        }
        void MapOpen()
        {
            if (!g_travelOk)
                return;
            _MESSAGE("AutoTest:   pausing menu open: %s", travelmap::MenuPaused() ? "yes" : "no");
            _MESSAGE("AutoTest:   travel map -> %s", travelmap::Open() ? "open" : "refused");
        }
        void MapHover()
        {
            g_travelDest = travelmap::IsOpen() ? travelmap::TestPickDestination() : -1;
            float sx, sy;
            if (travelmap::TestMarkerScreenPos(g_travelDest, sx, sy))
            {
                cursor::SetPos(sx, sy);
                _MESSAGE("AutoTest:   hover \"%s\" at (%.3f, %.3f)", travelmap::TestMarkerName(g_travelDest), sx, sy);
            }
            else
                _MESSAGE("AutoTest:   no travel destination on the map");
        }
        void MapClick()
        {
            if (g_travelDest >= 0)
                cursor::Click();
            _MESSAGE("AutoTest:   map walking: %s", travelmap::Walking() ? "yes" : "no");
        }
        void LogPlace()
        {
            LogMove();
            PlayerCharacter* p = *g_thePlayer;
            TESObjectCELL* c = p ? p->parentCell : nullptr;
            _MESSAGE("AutoTest:   cell %08X (%s), map open %d", c ? c->refID : 0u,
                     c && c->worldSpace ? "exterior" : "interior", travelmap::IsOpen() ? 1 : 0);
        }

        // Pick at a grid of screen points and log what the game's activation caster finds.
        void PickGrid()
        {
            const float pts[][2] = { {0.5f, 0.5f}, {0.5f, 0.35f}, {0.5f, 0.65f}, {0.3f, 0.5f}, {0.7f, 0.5f},
                                     {0.2f, 0.2f}, {0.8f, 0.2f}, {0.2f, 0.8f}, {0.8f, 0.8f} };
            float f[6];
            if (camera::GetFrustum(f))
                _MESSAGE("AutoTest:   frustum l %.4f r %.4f t %.4f b %.4f near %.1f far %.1f", f[0], f[1], f[2], f[3], f[4], f[5]);
            for (const auto& p : pts)
            {
                float o[3], d[3], ro[3], rd[3];
                if (camera::ScreenRay(p[0], p[1], o, d) && camera::RigRay(p[0], p[1], ro, rd))
                    _MESSAGE("AutoTest:   ray (%.2f, %.2f) cam o(%.0f %.0f %.0f) d(%.3f %.3f %.3f) | rig o(%.0f %.0f %.0f) d(%.3f %.3f %.3f)",
                             p[0], p[1], o[0], o[1], o[2], d[0], d[1], d[2], ro[0], ro[1], ro[2], rd[0], rd[1], rd[2]);
                picking::Hit hit;
                const DWORD t0 = GetTickCount();
                picking::PickAt(p[0], p[1], hit);
                const DWORD ms = GetTickCount() - t0;
                char desc[256];
                picking::Describe(hit, desc, sizeof(desc));
                _MESSAGE("AutoTest:   pick (%.2f, %.2f) -> %s [%lu ms]", p[0], p[1], desc, ms);
            }
        }

        // Each step runs its action, waits kStepWaitMs, then takes a screenshot.
        // ---- Research for the Fallout-style character sheet (M10): chargen menus and data ----
        void LogOpenMenus(const char* when)
        {
            auto* im = reinterpret_cast<std::uint8_t*>(InterfaceManager::GetSingleton());
            TileMenu*** arr = reinterpret_cast<TileMenu***>(0x011F350C);
            char buf[300];
            int k = std::snprintf(buf, sizeof(buf), "%s: mode %d, menus:", when, im ? im[0x0C] : -1);
            if (*arr)
                for (UInt32 t = kMenuType_Min; t <= kMenuType_Max && k < 280; ++t)
                    if (TileMenu* m = (*arr)[t - kMenuType_Min])
                    {
                        Tile::Value* v = m->GetValue(Tile::kTileValue_visible);
                        k += std::snprintf(buf + k, sizeof(buf) - k, " %u(vis %g)", t, v ? v->num : -1.0f);
                    }
            _MESSAGE("AutoTest:   %s", buf);
        }
        void SheetBefore()
        {
            // The test save already tags Guns, Speech and Unarmed: clear them, as on a new game.
            RunConsole("SetPlayerTagSkill Guns 0");
            RunConsole("SetPlayerTagSkill Speech 0");
            RunConsole("SetPlayerTagSkill Unarmed 0");
            charsheet::TestLog("before");
        }
        void SheetVitomatic()
        {
            LogOpenMenus("before the Vit-o-matic");
            RunConsole("ShowLoveTesterMenuParams 40");   // what Doc's Vit-o-matic runs
        }
        void SheetCheckOpen()
        {
            LogOpenMenus("after the Vit-o-matic");
            _MESSAGE("AutoTest:   sheet open: %s", charsheet::IsOpen() ? "yes" : "no");
            if (!charsheet::IsOpen())
                _MESSAGE("AutoTest:   opening it directly -> %s", charsheet::TestOpen() ? "open" : "failed");
        }
        void SheetEdit()
        {
            charsheet::TestSpecial(0, false);   // Strength down one
            for (int k = 0; k < 10; ++k) charsheet::TestSpecial(5, true);   // Agility up while points last
            for (int k = 0; k < 10; ++k) charsheet::TestSpecial(4, true);   // then Intelligence
            for (int k = 0; k < 10; ++k) charsheet::TestSpecial(6, true);   // then Luck
            charsheet::TestTag(0);    // Barter
            charsheet::TestTag(4);    // Lockpick
            charsheet::TestTag(8);    // Science
            charsheet::TestTag(9);    // a fourth: refused
            _MESSAGE("AutoTest:   %d traits listed", charsheet::TestTraitCount());
            charsheet::TestTrait(0);
            charsheet::TestTrait(1);
            charsheet::TestTrait(2);  // a third: refused
        }
        void SheetHover() { cursor::SetPos(0.70f, (150.0f + 3 * 34.0f + 12.0f) / 960.0f); }   // over Guns
        void SheetDone() { _MESSAGE("AutoTest:   sheet done -> %s", charsheet::TestDone() ? "closed" : "still open"); }
        void SheetAfter() { charsheet::TestLog("after"); }
        void SheetTagScreen() { RunConsole("SetTagSkills 3"); }
        void SheetTraitScreen() { RunConsole("ShowTraitSelectMenu"); }
        void SheetMenus() { LogOpenMenus("now"); }

        // ---- Goodsprings tutorial checks: campfire crafting, thrown dynamite, a fight with allies ----
        TESObjectREFR* FindNearbyNamed(const char* needle, float& bestDist)
        {
            PlayerCharacter* p = *g_thePlayer;
            TESObjectCELL* here = p ? p->parentCell : nullptr;
            TESObjectREFR* best = nullptr;
            bestDist = 1e12f;
            if (!here)
                return nullptr;
            TESWorldSpace* ws = here->worldSpace;
            using CellAtFn = TESObjectCELL*(__thiscall*)(TESWorldSpace*, SInt32, SInt32);
            const SInt32 cx = static_cast<SInt32>(std::floor(p->posX / 4096.0f)), cy = static_cast<SInt32>(std::floor(p->posY / 4096.0f));
            for (SInt32 gx = cx - 2; gx <= cx + 2; ++gx)
                for (SInt32 gy = cy - 2; gy <= cy + 2; ++gy)
                {
                    TESObjectCELL* c = ws ? reinterpret_cast<CellAtFn>(0x005875A0)(ws, gx, gy) : here;
                    if (c)
                        for (auto* node = c->objectList.Head(); node; node = node->next)
                        {
                            TESObjectREFR* r = node->data;
                            const char* n = r && r->baseForm ? GetFullName(r->baseForm) : nullptr;
                            if (!n || !std::strstr(n, needle) || (r->flags & 0x800))
                                continue;
                            const float d = std::hypot(r->posX - p->posX, r->posY - p->posY);
                            if (d < bestDist) { bestDist = d; best = r; }
                        }
                    if (!ws)
                        return best;
                }
            return best;
        }
        TESObjectREFR* g_campfire = nullptr;
        UInt32 FindBaseNamed(UInt32 type1, UInt32 type2, const char* name)
        {
            for (UInt32 id = 0x800; id < 0x00200000; ++id)
            {
                TESForm* f = LookupFormByID(id);
                if (!f || (f->typeID != type1 && f->typeID != type2))
                    continue;
                const char* n = GetFullName(f);
                if (n && !std::strcmp(n, name))
                    return id;
            }
            return 0;
        }
        void TutClear() { RunConsole("killall"); }
        void TutGoToTown()
        {
            // One move to Sunny's fence (a crash followed killall plus three setpos jumps of ~10 km
            // in the same frame: a fresh corpse in a cell being unloaded).
            RunConsole("player.moveto 0010A204");
        }
        void TutCampfire()
        {
            float d;
            g_campfire = FindNearbyNamed("Campfire", d);
            if (!g_campfire)
                g_campfire = FindNearbyNamed("campfire", d);
            if (!g_campfire)
            {
                // None in the loaded cells: put one down (test only, never saved).
                const UInt32 base = FindBaseNamed(kFormType_TESObjectACTI, kFormType_TESFurniture, "Campfire");
                _MESSAGE("AutoTest:   no campfire nearby, placing base %08X", base);
                if (base)
                {
                    char line[64];
                    std::snprintf(line, sizeof(line), "player.placeatme %08X 1", base);
                    RunConsole(line);
                    g_campfire = FindNearbyNamed("Campfire", d);
                }
            }
            PlayerCharacter* p = *g_thePlayer;
            if (!g_campfire || !p)
            {
                _MESSAGE("AutoTest:   no campfire within two cells of (%.0f, %.0f)", p ? p->posX : 0.0f, p ? p->posY : 0.0f);
                return;
            }
            _MESSAGE("AutoTest:   campfire %08X \"%s\" type %u at (%.0f, %.0f, %.0f), %.0f away, interactive %d",
                     g_campfire->refID, GetFullName(g_campfire->baseForm), static_cast<unsigned>(g_campfire->baseForm->typeID),
                     g_campfire->posX, g_campfire->posY, g_campfire->posZ, d, cursor::IsInteractive(g_campfire) ? 1 : 0);
            char line[64];
            std::snprintf(line, sizeof(line), "player.setpos x %.0f", g_campfire->posX + 120.0f);
            RunConsole(line);
            std::snprintf(line, sizeof(line), "player.setpos y %.0f", g_campfire->posY);
            RunConsole(line);
            std::snprintf(line, sizeof(line), "player.setpos z %.0f", g_campfire->posZ + 30.0f);
            RunConsole(line);
        }
        void TutCampfireUse()
        {
            PlayerCharacter* p = *g_thePlayer;
            if (!g_campfire || !p)
                return;
            // What a click on it does in the iso view (cursor.cpp: activate when in reach).
            CALL_MEMBER_FN(g_campfire, Activate)(p, 0, 0, 1);
        }
        void TutCampfireMenu()
        {
            LogOpenMenus("campfire");
            TileMenu*** arr = reinterpret_cast<TileMenu***>(0x011F350C);
            _MESSAGE("AutoTest:   crafting menu open: %s", *arr && (*arr)[kMenuType_Recipe - kMenuType_Min] ? "yes" : "no");
        }
        void TutCloseMenus() { RunConsole("CloseAllMenus"); }
        void TutDynamiteArm()
        {
            UInt32 dyn = 0;
            for (UInt32 id = 0x800; id < 0x00200000 && !dyn; ++id)
            {
                TESForm* f = LookupFormByID(id);
                const char* n = f && f->typeID == kFormType_TESObjectWEAP ? GetFullName(f) : nullptr;
                if (n && !std::strcmp(n, "Dynamite"))
                    dyn = id;
            }
            _MESSAGE("AutoTest:   dynamite %08X", dyn);
            if (!dyn)
                return;
            char line[64];
            std::snprintf(line, sizeof(line), "player.additem %08X 6", dyn);
            RunConsole(line);
            std::snprintf(line, sizeof(line), "player.equipitem %08X 0 1", dyn);
            RunConsole(line);
        }
        void TutDynamiteThrow()
        {
            PlayerCharacter* p = *g_thePlayer;
            if (!p)
                return;
            TESObjectWEAP* w = p->GetEquippedWeapon();
            const float h = p->rotZ;
            const float pt[3] = { p->posX + 600.0f * std::sin(h), p->posY + 600.0f * std::cos(h), p->posZ };
            _MESSAGE("AutoTest:   throwing %s at 600 units -> %s", w ? GetFullName(w) : "nothing",
                     attack::StartAtPoint(pt, nullptr) ? "started" : "refused");
        }
        void TutFightSpawn()
        {
            RunConsole("killall");
            RunConsole("player.setav health 1500");   // see the whole fight; damage per hit is logged for balance
            // Two townsfolk on your side, then the hostiles.
            const UInt32 settler = FindBaseNamed(kFormType_TESNPC, kFormType_TESNPC, "Goodsprings Settler");
            _MESSAGE("AutoTest:   ally base %08X", settler);
            if (settler)
            {
                char line[64];
                std::snprintf(line, sizeof(line), "player.placeatme %08X 2", settler);
                RunConsole(line);
            }
            // Fight as a new character would in the tutorial: with the 9mm pistol Sunny hands out.
            if (const UInt32 gun = FindBaseNamed(kFormType_TESObjectWEAP, kFormType_TESObjectWEAP, "9mm Pistol"))
            {
                char line[80];
                std::snprintf(line, sizeof(line), "player.additem %08X 1", gun);
                RunConsole(line);
                if (const UInt32 ammo = FindBaseNamed(kFormType_TESAmmo, kFormType_TESAmmo, "9mm Round"))
                {
                    std::snprintf(line, sizeof(line), "player.additem %08X 60", ammo);
                    RunConsole(line);
                }
                std::snprintf(line, sizeof(line), "player.equipitem %08X", gun);
                RunConsole(line);
                _MESSAGE("AutoTest:   armed with 9mm Pistol %08X", gun);
            }
            SpawnHostile();
            SpawnHostile();
            RunConsole("player.RestoreAV Health 2000");   // start the fight at full health (balance numbers)
        }
        void TutFightTurn()
        {
            turns::LogState("fight");
            if (turns::InCombat() && turns::IsPlayerTurn() && !attack::Busy())
            {
                Actor* foe = turns::NearestCombatant();
                const bool ok = foe && turns::PlayerAttack(foe);
                _MESSAGE("AutoTest:   player attacks %08X -> %s", foe ? foe->refID : 0u, ok ? "started" : "refused, ending turn");
                if (!ok)
                    turns::EndPlayerTurn();
            }
        }
        void TutFightEnd() { turns::LogState("fight end"); RunConsole("killall"); }

        // Talking-head gallery (sSuite=heads): every named Goodsprings speaker, one by one.
        // Up to 0.18.3 only one conversation ever opened, and on the wrong stop: Sunny's
        // conversation came up during the Easy Pete stop (same saloon), while every console
        // "Activate" on the others did nothing. Now each stop: move the player there, wait,
        // check the speaker's 3D and distance (bring the speaker over if still far), wake
        // their AI package, start the conversation the way a click does (TESObjectREFR::Activate),
        // and name each screenshot from the speaker actually in the open conversation.
        const char* const kHeadNames[] = { "Doc Mitchell", "Sunny Smiles", "Trudy", "Chet", "Easy Pete", "Ringo",
                                            "Joe Cobb", "Victor", "Pretty Sarah", "Billy Knight",
                                            "Goodsprings Settler" };
        std::vector<UInt32> g_heads;
        std::vector<TESObjectREFR*> g_allActors;   // every living actor ref, to recognise the speaker
        std::vector<UInt32> g_headsShot;            // speakers already captured (filtered and raw)
        size_t g_headNext = 0;
        int g_headTries = 0;
        bool g_headRaw = false;
        bool g_headsDone = false;
        char g_shotName[64] = "";
        int g_speakerOffset = -1;                   // where in DialogMenu the speaker pointer was found
        void* OpenDialogMenu() { return *reinterpret_cast<void* const*>(0x011D9510); }
        void HeadsFind()
        {
            g_heads.clear();
            g_allActors.clear();
            g_headsShot.clear();
            g_headNext = 0;
            g_headTries = 0;
            bool settler = false;
            for (UInt32 id = 0x800; id < 0x00200000; ++id)
            {
                TESForm* f = LookupFormByID(id);
                if (!f || (f->typeID != 0x3B && f->typeID != 0x3C))
                    continue;
                auto* r = static_cast<TESObjectREFR*>(f);
                if (!r->baseForm)
                    continue;
                g_allActors.push_back(r);
                const char* name = GetFullName(r->baseForm);
                if (!name || !*name)
                    continue;
                // A wanted speaker whose cell isn't loaded (Trudy, inside the saloon) can read
                // 0 health until her 3D is up: only judge health on loaded actors.
                const float health = static_cast<Actor*>(r)->avOwner.Fn_03(16);
                if ((r->flags & 0x820) || (r->GetNiNode() && health <= 0.0f))
                {
                    for (const char* want : kHeadNames)
                        if (!std::strcmp(name, want) && std::strcmp(name, "Goodsprings Settler"))
                            _MESSAGE("AutoTest:   skipping %08X \"%s\": flags %08X, health %.0f, 3D %s", id, name,
                                     r->flags, health, r->GetNiNode() ? "loaded" : "not loaded");
                    continue;
                }
                for (const char* want : kHeadNames)
                    if (!std::strcmp(name, want))
                    {
                        if (!std::strcmp(name, "Goodsprings Settler"))
                        {
                            if (settler)
                                break;
                            settler = true;
                        }
                        // one ref per name
                        bool dup = false;
                        for (UInt32 h : g_heads)
                            if (!std::strcmp(GetFullName(static_cast<TESObjectREFR*>(LookupFormByID(h))->baseForm), name))
                                dup = true;
                        if (!dup)
                        {
                            g_heads.push_back(id);
                            _MESSAGE("AutoTest:   speaker %08X \"%s\"", id, name);
                        }
                        break;
                    }
            }
            _MESSAGE("AutoTest:   %u speakers to visit (%u actor refs known)", static_cast<unsigned>(g_heads.size()),
                     static_cast<unsigned>(g_allActors.size()));
        }
        // The NPC the open conversation is with: DialogMenu holds a pointer to the speaker's
        // ref somewhere in its first bytes. Find it by matching against the known actor refs
        // (no guessing at unknown pointers), and remember the offset once found.
        TESObjectREFR* CurrentSpeaker()
        {
            auto* menu = static_cast<std::uint8_t*>(OpenDialogMenu());
            if (!menu)
                return nullptr;
            PlayerCharacter* player = *g_thePlayer;
            auto known = [&](void* p) -> TESObjectREFR* {
                if (!p || p == player)
                    return nullptr;
                for (TESObjectREFR* r : g_allActors)
                    if (r == p)
                        return r;
                return nullptr;
            };
            if (g_speakerOffset >= 0)
                if (TESObjectREFR* r = known(*reinterpret_cast<void**>(menu + g_speakerOffset)))
                    return r;
            for (int off = 0x28; off < 0x180; off += 4)
                if (TESObjectREFR* r = known(*reinterpret_cast<void**>(menu + off)))
                {
                    if (off != g_speakerOffset)
                        _MESSAGE("AutoTest:   speaker pointer found at DialogMenu+0x%X", off);
                    g_speakerOffset = off;
                    return r;
                }
            return nullptr;
        }
        bool HeadShot(UInt32 id)
        {
            for (UInt32 h : g_headsShot)
                if (h == id)
                    return true;
            return false;
        }
        // Called just before every gallery screenshot: name it from the conversation that is
        // actually open (head_<Speaker>[_raw]), or from the step when none is.
        void HeadRefreshName()
        {
            g_shotName[0] = 0;
            if (!OpenDialogMenu())
                return;
            TESObjectREFR* s = CurrentSpeaker();
            const char* name = s && s->baseForm ? GetFullName(s->baseForm) : nullptr;
            std::snprintf(g_shotName, sizeof(g_shotName), "head_%s%s", name && *name ? name : "unknown",
                          g_headRaw ? "_raw" : "");
            for (char* c = g_shotName; *c; ++c)
                if (*c == ' ')
                    *c = '_';
            if (s && g_headRaw && !HeadShot(s->refID))
                g_headsShot.push_back(s->refID);
        }
        TESObjectREFR* HeadTarget()
        {
            if (g_headNext >= g_heads.size())
                return nullptr;
            return static_cast<TESObjectREFR*>(LookupFormByID(g_heads[g_headNext]));
        }
        float DistToPlayer(TESObjectREFR* r)
        {
            PlayerCharacter* p = *g_thePlayer;
            if (!p || !r)
                return -1.0f;
            const float dx = r->posX - p->posX, dy = r->posY - p->posY, dz = r->posZ - p->posZ;
            return std::sqrt(dx * dx + dy * dy + dz * dz);
        }
        void LogHeadTarget(const char* when, TESObjectREFR* r)
        {
            PlayerCharacter* p = *g_thePlayer;
            if (!r || !p)
                return;
            auto* a = static_cast<Actor*>(r);
            const int sitSleep = a->baseProcess ? a->baseProcess->GetSitSleepState() : -1;
            const int level = a->baseProcess ? static_cast<int>(a->baseProcess->processLevel) : -1;
            TESObjectREFR* s = OpenDialogMenu() ? CurrentSpeaker() : nullptr;
            _MESSAGE("AutoTest:   [%s] %08X \"%s\": %.0f units away, cell %08X%s (player cell %08X%s), 3D %s, "
                     "sit/sleep state %d, process level %d, dialogue %s%s",
                     when, r->refID, GetFullName(r->baseForm), DistToPlayer(r),
                     r->parentCell ? r->parentCell->refID : 0u, r->parentCell && r->parentCell->IsInterior() ? " interior" : "",
                     p->parentCell ? p->parentCell->refID : 0u, p->parentCell && p->parentCell->IsInterior() ? " interior" : "",
                     r->GetNiNode() ? "loaded" : "NOT loaded", sitSleep, level,
                     OpenDialogMenu() ? "open with " : "not open", s ? GetFullName(s->baseForm) : (OpenDialogMenu() ? "?" : ""));
        }
        void HeadGo()
        {
            g_headRaw = false;
            headfilter::Suspend(false);
            // Skip speakers already captured by an earlier stop (a conversation that opened by itself).
            while (g_headNext < g_heads.size() && HeadShot(g_heads[g_headNext]))
            {
                _MESSAGE("AutoTest:   %08X already captured, skipping", g_heads[g_headNext]);
                ++g_headNext;
            }
            TESObjectREFR* r = HeadTarget();
            if (!r)
            {
                g_headsDone = true;
                return;
            }
            _MESSAGE("AutoTest:   visiting %08X \"%s\" (attempt %d)", r->refID, GetFullName(r->baseForm), g_headTries + 1);
            if (OpenDialogMenu())
                CloseDialogue();
            RunConsole("CloseAllMenus");
            // Go to the speaker (test only, never saved).
            char line[64];
            std::snprintf(line, sizeof(line), "player.moveto %08X", r->refID);
            RunConsole(line);
        }
        // Midday for the gallery: at night most of Goodsprings is asleep and would not talk.
        void HeadsNoon() { RunConsole("set GameHour to 12"); }
        // The iso world with and without the [Look] grade, at the default and a wide zoom.
        void LookGraded() { headfilter::SuspendWorld(false); }
        void LookRaw() { headfilter::SuspendWorld(true); }
        void LookWide() { headfilter::SuspendWorld(false); camera::ZoomSteps(-4); }
        void LookWideRaw() { headfilter::SuspendWorld(true); }
        void LookDone() { headfilter::SuspendWorld(false); camera::ZoomSteps(4); }
        // After the move: if the speaker's 3D isn't up, or they are more than ~200 units away
        // or in another cell, bring them to the player; then have their AI re-pick its package
        // (the hour was just changed to noon, but a sleeper keeps sleeping until re-evaluated).
        void HeadNear()
        {
            TESObjectREFR* r = HeadTarget();
            if (!r || OpenDialogMenu())
            {
                LogHeadTarget("near", r);
                return;
            }
            LogHeadTarget("arrived", r);
            PlayerCharacter* p = *g_thePlayer;
            char line[64];
            const float d = DistToPlayer(r);
            if (!r->GetNiNode() || d > 200.0f || r->parentCell != p->parentCell)
            {
                std::snprintf(line, sizeof(line), "%08X.moveto player", r->refID);
                RunConsole(line);
            }
            std::snprintf(line, sizeof(line), "%08X.evp", r->refID);
            RunConsole(line);
        }
        void HeadTalk()
        {
            TESObjectREFR* r = HeadTarget();
            PlayerCharacter* p = *g_thePlayer;
            LogHeadTarget("talk", r);
            if (!r || !p || OpenDialogMenu())
                return;
            // The same call a click on an NPC makes (Cursor.cpp).
            CALL_MEMBER_FN(r, Activate)(p, 0, 0, 1);
            _MESSAGE("AutoTest:   activated %08X: dialogue menu %s", r->refID, OpenDialogMenu() ? "open" : "not open (yet)");
        }
        void HeadRetry()
        {
            TESObjectREFR* r = HeadTarget();
            if (!r || OpenDialogMenu())
                return;
            LogHeadTarget("retry", r);
            static int attempt = 0;
            char line[64];
            if (attempt++ % 2 == 0)
            {
                // Bring them right up (out of a bed or chair) and click again.
                std::snprintf(line, sizeof(line), "%08X.moveto player", r->refID);
                RunConsole(line);
                CALL_MEMBER_FN(r, Activate)(*g_thePlayer, 0, 0, 1);
                _MESSAGE("AutoTest:   no conversation yet with %08X: moved them to the player and activated again", r->refID);
            }
            else
            {
                std::snprintf(line, sizeof(line), "%08X.StartConversation player", r->refID);
                _MESSAGE("AutoTest:   no conversation yet with %08X, retrying (%s)", r->refID, line);
                RunConsole(line);
            }
        }
        // Same conversation without the Fallout 1/2 filter, for a before/after pair.
        void HeadRaw()
        {
            if (!OpenDialogMenu())
                return;
            headfilter::Suspend(true);
            g_headRaw = true;
        }
        void HeadClose()
        {
            headfilter::Suspend(false);
            g_headRaw = false;
            TESObjectREFR* r = HeadTarget();
            if (!r)
                return;   // past the last speaker
            LogDialogue();
            TESObjectREFR* s = OpenDialogMenu() ? CurrentSpeaker() : nullptr;
            _MESSAGE("AutoTest:   stop for \"%s\": dialogue menu %s%s%s", GetFullName(r->baseForm),
                     OpenDialogMenu() ? "open, speaker " : "NOT open", s ? GetFullName(s->baseForm) : (OpenDialogMenu() ? "unknown" : ""),
                     s && s != r ? " (not the planned speaker)" : "");
            CloseDialogue();
            // Next speaker once this one is captured, or after two tries.
            if (HeadShot(r->refID) || ++g_headTries >= 2)
            {
                if (!HeadShot(r->refID))
                    _MESSAGE("AutoTest:   giving up on \"%s\"", GetFullName(r->baseForm));
                ++g_headNext;
                g_headTries = 0;
            }
        }
#define FNVISO_HEAD_STEPS(n) { "13_go" #n, HeadGo, 6000 }, { "13_near" #n, HeadNear, 2500 }, { "13_talk" #n, HeadTalk, 3000 }, \
                             { "13_retry" #n, HeadRetry, 3000 }, { "13_retry2" #n, HeadRetry, 4000 }, \
                             { "13_raw" #n, HeadRaw, 1500 }, { "13_close" #n, HeadClose, 2500 }
        const Step kHeadSteps[] = {
            { "14_noon", HeadsNoon, 3000 },
            { "14_look", LookGraded, 2000 }, { "14_look_raw", LookRaw, 1500 },
            { "14_look_wide", LookWide, 2500 }, { "14_look_wide_raw", LookWideRaw, 1500 },
            { "14_look_done", LookDone, 1500 },
            { "13_find", HeadsFind, 500 },
            FNVISO_HEAD_STEPS(01), FNVISO_HEAD_STEPS(02), FNVISO_HEAD_STEPS(03), FNVISO_HEAD_STEPS(04),
            FNVISO_HEAD_STEPS(05), FNVISO_HEAD_STEPS(06), FNVISO_HEAD_STEPS(07), FNVISO_HEAD_STEPS(08),
            FNVISO_HEAD_STEPS(09), FNVISO_HEAD_STEPS(10), FNVISO_HEAD_STEPS(11), FNVISO_HEAD_STEPS(12),
            FNVISO_HEAD_STEPS(13), FNVISO_HEAD_STEPS(14), FNVISO_HEAD_STEPS(15), FNVISO_HEAD_STEPS(16),
            FNVISO_HEAD_STEPS(17), FNVISO_HEAD_STEPS(18), FNVISO_HEAD_STEPS(19), FNVISO_HEAD_STEPS(20),
        };
#undef FNVISO_HEAD_STEPS

        // ---- Doc Mitchell's checkup (sSuite=doc), from Jeremy's autosave at VCG01 55 -------------
        void DocState(const char* when)
        {
            TESForm* q = LookupFormByID(0x00104C1C);
            TESForm* door = LookupFormByID(0x00103E61);
            PlayerCharacter* p = *g_thePlayer;
            const std::uint8_t* menu = *reinterpret_cast<std::uint8_t* const*>(0x011D9510);
            _MESSAGE("AutoTest:   doc %s: VCG01 stage %d, door %s, dialogue %s, sheet %s, cell %08X, player (%.0f, %.0f)",
                     when, q && q->typeID == kFormType_TESQuest ? static_cast<TESQuest*>(q)->currentStage : -1,
                     door ? ((door->flags & 0x00800000) ? "locked (destroyed)" : "open") : "?", menu ? "open" : "closed",
                     charsheet::IsOpen() ? "open" : "closed",
                     p && p->parentCell ? p->parentCell->refID : 0u, p ? p->posX : 0.f, p ? p->posY : 0.f);
        }
        // The Vit-o-matic only works after Doc's "go on, give it a try" (VCG01 60, normally set
        // when the player reaches it).
        void DocReachVit()
        {
            NoTravelSave();   // the walk out of the house must not autosave
            DocState("start");
            RunConsole("SetStage VCG01 60");
            // The tester's script also wants objective 30 shown (Doc's stage-60 line shows it).
            RunConsole("SetObjectiveDisplayed VCG01 30 1");
        }
        // Console "ref.Activate player" does nothing here; activate the way a click does.
        bool ActivateRef(UInt32 id)
        {
            auto* ref = static_cast<TESObjectREFR*>(LookupFormByID(id));
            PlayerCharacter* player = *g_thePlayer;
            if (!ref || !player)
            {
                _MESSAGE("AutoTest:   %08X not found", id);
                return false;
            }
            CALL_MEMBER_FN(ref, Activate)(player, 0, 0, 1);
            return true;
        }
        void DocVitOMatic()
        {
            if (*reinterpret_cast<void* const*>(0x011D9510))
                RunConsole("TapKey 18");   // Doc's line at 60, if it opened a conversation
            DocState("before the Vit-o-matic");
            ActivateRef(0x00104C13);
        }
        void DocSheetApply()
        {
            if (!charsheet::IsOpen())
            {
                _MESSAGE("AutoTest:   sheet still not open, opening it directly");
                charsheet::TestOpen();
            }
            for (int i = 0; i < 5; ++i)
                charsheet::TestSpecial(i, true);   // the five free SPECIAL points
            charsheet::TestTag(1);
            charsheet::TestTag(9);
            charsheet::TestTag(12);
            charsheet::TestLog("doc suite, before Done");
            _MESSAGE("AutoTest:   sheet Done -> %s", charsheet::TestDone() ? "closed" : "still open");
        }
        void DocSheet()
        {
            DocState("after the Vit-o-matic");
            if (!charsheet::IsOpen())
            {
                // What VCG01VigorTesterSCRIPT does on activation; the sheet replaces the menu.
                _MESSAGE("AutoTest:   sheet not open after the Vit-o-matic, running its script lines");
                RunConsole("ShowLoveTesterMenuParams 40");
                RunConsole("SetStage VCG01 65");
            }
        }
        // Doc talks on his own at each stage; a player clicks through. E picks the highlighted line.
        // DialogMenu (0x011D9510): +0x28 state (2 = topic list), +0x40 response ListBox
        // (vtbl, then its item list: {ListBoxItem*, next}; ListBoxItem = {Tile*, MenuTopic*}).
        // A player's click on reply n is Menu::HandleClick (vtbl[3]) with id -1 and that tile.
        void* ReplyTile(std::uint8_t* menu, int n)
        {
            struct Node { void** item; Node* next; };
            __try
            {
                const Node* node = reinterpret_cast<const Node*>(menu + 0x44);
                for (int i = 0; node && i < n; ++i)
                    node = node->next;
                return node && node->item ? node->item[0] : nullptr;
            }
            __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
        }
        void DialogPick(int n)
        {
            auto* menu = *reinterpret_cast<std::uint8_t**>(0x011D9510);
            if (!menu || *reinterpret_cast<int*>(menu + 0x28) != 2)
                return;
            void* tile = ReplyTile(menu, n);
            if (!tile)
            {
                _MESSAGE("AutoTest:   no reply %d to pick", n);
                return;
            }
            _MESSAGE("AutoTest:   picking reply %d (tile %p)", n, tile);
            using ClickFn = void(__thiscall*)(void*, int, void*);
            reinterpret_cast<ClickFn>((*reinterpret_cast<void***>(menu))[3])(menu, -1, tile);
        }

        bool g_docWalked = false;
        void DocTick()
        {
            // A player follows Doc to the door (stage 115 and his door talk need the player there).
            TESForm* q = LookupFormByID(0x00104C1C);
            const int stage = q && q->typeID == kFormType_TESQuest ? static_cast<TESQuest*>(q)->currentStage : -1;
            if (stage >= 110 && stage < 200 && !g_docWalked)
            {
                g_docWalked = true;
                _MESSAGE("AutoTest:   following Doc to the door");
                RunConsole("player.moveto GSDocMitchellHouseIntDoorREF");
            }
            // At 115 the player talks to Doc (his door greeting leads to the Pip-Boy hand-back).
            static int s_talks = 0;
            if (stage >= 115 && stage < 200 && !*reinterpret_cast<void* const*>(0x011D9510) && s_talks < 4)
            {
                TESForm* door = LookupFormByID(0x00103E61);
                if (door && (door->flags & 0x00800000))
                {
                    ++s_talks;
                    _MESSAGE("AutoTest:   talking to Doc (try %d)", s_talks);
                    RunConsole("EnablePlayerControls");   // stage 110 leaves activation off
                    if (s_talks == 1)
                        RunConsole("player.moveto DocMitchellREF");   // talk on the next ticks, once there
                    else if (s_talks == 2)
                        ActivateRef(0x00104C0F);
                    else
                        RunConsole("DocMitchellREF.StartConversation player VCG01DocMitchellTopic076");
                }
            }
            if (*reinterpret_cast<void* const*>(0x011D9510))
            {
                LogDialogue();
                TESForm* door0 = LookupFormByID(0x00103E61);
                const bool doorLocked = door0 && (door0->flags & 0x00800000);
                if (doorLocked)
                    DialogPick(0);
                // Doc's goodbye ends with a script (casual/hardcore box, controls, VCG01 200) that
                // runs only when the line finishes: close only once the quest is done, or after 30 s.
                static int s_doneTicks = 0;
                if (!doorLocked && (stage >= 200 || ++s_doneTicks >= 12))
                {
                    _MESSAGE("AutoTest:   conversation over (VCG01 %d), closing it", stage);
                    RunConsole("CloseAllMenus");
                    s_doneTicks = 0;
                }
            }
            DocState("tick");
            if (auto* doc = static_cast<TESObjectREFR*>(LookupFormByID(0x00104C0F)))
                _MESSAGE("AutoTest:   Doc at (%.0f, %.0f)", doc->posX, doc->posY);
        }
        void DocPipOpen() { DocState("before the Pip-Boy"); RunConsole("TapKey 15"); }
        void DocPipClose() { RunConsole("TapKey 15"); }
        bool InGameplay()
        {
            auto* im = reinterpret_cast<std::uint8_t*>(InterfaceManager::GetSingleton());
            return im && im[0x0C] == 1 && !*reinterpret_cast<void* const*>(0x011D9510);
        }
        void DocClearMenus()
        {
            if (!InGameplay())
            {
                _MESSAGE("AutoTest:   a menu or conversation is still up before the door, closing it");
                RunConsole("CloseAllMenus");
            }
        }
        void DocDoor()
        {
            PlayerCharacter* p = *g_thePlayer;
            if (p && p->parentCell && !p->parentCell->IsInterior())
                return;   // already outside
            DocClearMenus();
            DocState("at the door");
            ActivateRef(0x00103E61);
        }
        // WASD steering: a real key press (SendInput) so the steering sees it the way it sees a player's.
        void SendKey(WORD vk, bool down)
        {
            INPUT in = {};
            in.type = INPUT_KEYBOARD;
            in.ki.wVk = vk;
            in.ki.wScan = static_cast<WORD>(MapVirtualKeyA(vk, MAPVK_VK_TO_VSC));
            in.ki.dwFlags = KEYEVENTF_SCANCODE | (down ? 0 : KEYEVENTF_KEYUP);
            SendInput(1, &in, sizeof(in));
        }
        // MessageMenu (1001): ListBox<int> of buttons at +0x40 (item list at +0x44, {Tile*, int}),
        // the same layout as the dialogue replies. Click button n the way a player would.
        bool ClickMessageButton(int n)
        {
            TileMenu*** arr = reinterpret_cast<TileMenu***>(0x011F350C);
            TileMenu* tm = *arr ? (*arr)[kMenuType_Message - kMenuType_Min] : nullptr;
            auto* menu = tm ? reinterpret_cast<std::uint8_t*>(tm->menu) : nullptr;
            if (!menu)
                return false;
            auto* tile = static_cast<Tile*>(ReplyTile(menu, n));
            if (!tile)
            {
                _MESSAGE("AutoTest:   message box has no button %d", n);
                return false;
            }
            Tile::Value* idv = tile->GetValue(Tile::kTileValue_id);
            const int id = idv ? static_cast<int>(idv->num) : -1;
            _MESSAGE("AutoTest:   clicking message box button %d (tile %p, id %d)", n, tile, id);
            __try
            {
                using ClickFn = void(__thiscall*)(void*, int, void*);
                reinterpret_cast<ClickFn>((*reinterpret_cast<void***>(menu))[3])(menu, id, tile);
            }
            __except (EXCEPTION_EXECUTE_HANDLER) { _MESSAGE("AutoTest:   the click faulted"); return false; }
            return true;
        }
        // The vanilla Hardcore Mode box opens a few seconds after leaving Doc's and pauses the game:
        // wait for it and close it first, or the steering steps measure a paused game.
        // Closing a vanilla box unanswered makes its quest script open it again (Hardcore Mode,
        // the Old World Blues signal): answer each with its first button ("No" / "OK").
        void AnswerBoxes()
        {
            // One click per step: the box closes on a later frame, so clicking again now would
            // land on the same box.
            if (travelmap::MenuPaused())
                ClickMessageButton(0);
        }
        void SteerPrep()
        {
            AnswerBoxes();
            CloseMenus();
            DocState("before steering");
        }
        void SteerD() { AnswerBoxes(); CloseMenus(); LogMove(); SendKey('D', true); }
        // D+W (up-right on screen): away from Doc's house, so the diagonal is not cut short by its wall.
        void SteerDW() { AnswerBoxes(); CloseMenus(); LogMove(); SendKey('W', true); }
        void SteerRelease() { SendKey('D', false); SendKey('W', false); LogMove(); }
        // Stand on the far side of Doc's house from the camera (camera yaw 45: it looks north-east,
        // so "behind" is north-east of the house). The house is the biggest static near the player.
        void BehindHouse()
        {
            SteerPrep();
            PlayerCharacter* p = *g_thePlayer;
            if (!p || !p->parentCell || p->parentCell->IsInterior())
                return;
            TESObjectREFR* best = nullptr;
            float bc[3] = {}, br = 0.0f;
            for (auto* node = p->parentCell->objectList.Head(); node; node = node->next)
            {
                TESObjectREFR* r = node->data;
                // Doc's house is a static collection (SCOLgsDocHouse02), so take any non-actor.
                const UInt8 bt = r && r->baseForm ? r->baseForm->typeID : 0;
                if (!bt || bt == kFormType_TESNPC || bt == kFormType_TESCreature || bt == kFormType_TESObjectDOOR)
                    continue;
                auto* n = reinterpret_cast<std::uint8_t*>(r->GetNiNode());
                if (!n)
                    continue;
                const float* c = *reinterpret_cast<const float* const*>(n + 0x20);   // NiSphere*
                if (!c)
                    continue;
                const float rad = c[3];
                const float dx = c[0] - p->posX, dy = c[1] - p->posY;
                // Prefer a static collection (Doc's house is SCOLgsDocHouse02) over rocks.
                const float score = rad * (bt == kFormType_BGSStaticCollection ? 4.0f : 1.0f);
                if (score > br * (best && best->baseForm->typeID == kFormType_BGSStaticCollection ? 4.0f : 1.0f) &&
                    rad < 3000.0f && dx * dx + dy * dy < 1500.0f * 1500.0f)
                {
                    best = r; br = rad; bc[0] = c[0]; bc[1] = c[1]; bc[2] = c[2];
                }
            }
            if (!best)
            {
                _MESSAGE("AutoTest:   no house found near the player");
                return;
            }
            const float k = 0.70710678f, off = br * 0.55f + 80.0f;
            char line[64];
            _MESSAGE("AutoTest:   house %08X (type %u) at (%.0f, %.0f, %.0f) radius %.0f", best->refID, best->baseForm->typeID, bc[0], bc[1], bc[2], br);
            std::snprintf(line, sizeof(line), "player.setpos x %.0f", bc[0] + k * off); RunConsole(line);
            std::snprintf(line, sizeof(line), "player.setpos y %.0f", bc[1] + k * off); RunConsole(line);
            std::snprintf(line, sizeof(line), "player.setpos z %.0f", p->posZ + 40.0f); RunConsole(line);
            LogMove();
        }
        // Stand where doc27 ended up hidden behind the east wall of Doc's house: the wall should be cut.
        void HugWall() { SteerPrep(); RunConsole("player.setpos x -72997"); RunConsole("player.setpos y 896"); LogMove(); }
        void DocOutside() { CloseMenus(); DocState("after the door"); }

        // sSuite=pipequip: does equipping the Pip-Boy overflow the stack without our camera rig?
        void PipCamOff() { camera::SetActive(false); DocState("camera off"); }
        void PipAdd() { RunConsole("player.additem PipBoy 1"); RunConsole("player.additem PipBoyGlove 1"); }
        void PipReset() { RunConsole("ResetPipBoyManager"); }
        // Hypothesis: the equip recursion only happens in third person (Doc's dialogue equips it
        // fine, and dialogue runs in first person). Camera off, first person, then equip.
        void PipFirstPerson()
        {
            using SetFirstPersonFn = bool(__thiscall*)(void*, bool);
            if (*g_thePlayer)
                reinterpret_cast<SetFirstPersonFn>(addr::PlayerCharacter_SetFirstPerson)(*g_thePlayer, true);
            _MESSAGE("AutoTest:   first person %d", *g_thePlayer ? !(*g_thePlayer)->bThirdPerson : -1);
        }
        void PipEquip1st() { _MESSAGE("AutoTest:   equipping the Pip-Boy (non-silent add a step earlier, third person)"); RunConsole("player.equipitem PipBoy"); }
        void PipCamOn() { camera::SetActive(true); }
        const Step kPipSteps[] = {
            { "pip_00_loaded", Announce },
            { "pip_01_cam_off", PipCamOff, 3000 },
            { "pip_02_add", PipAdd, 1000 },
            { "pip_03c_equip", PipEquip1st, 3000 },
            { "pip_03d_reset", PipReset, 2000 },
            { "pip_04_cam_on", PipCamOn, 2000 },
            { "pip_05_open", DocPipOpen, 3000 },
            { "pip_06_close", DocPipClose, 2000 },
        };

#define FNVISO_DOC_TICKS(n) { "doc_" #n "_tick", DocTick, 2500 }
        const Step kDocSteps[] = {
            { "doc_00_loaded",  Announce },
            { "doc_01_reach",   DocReachVit, 4000 },
            { "doc_01b_vit",    DocVitOMatic, 5000 },
            { "doc_02_sheet",   DocSheet, 4000 },
            { "doc_02b_apply",  DocSheetApply, 4000 },
            FNVISO_DOC_TICKS(03), FNVISO_DOC_TICKS(04), FNVISO_DOC_TICKS(05), FNVISO_DOC_TICKS(06),
            FNVISO_DOC_TICKS(07), FNVISO_DOC_TICKS(08), FNVISO_DOC_TICKS(09), FNVISO_DOC_TICKS(10),
            FNVISO_DOC_TICKS(11), FNVISO_DOC_TICKS(12), FNVISO_DOC_TICKS(13), FNVISO_DOC_TICKS(14),
            FNVISO_DOC_TICKS(15), FNVISO_DOC_TICKS(16), FNVISO_DOC_TICKS(17), FNVISO_DOC_TICKS(18),
            FNVISO_DOC_TICKS(19), FNVISO_DOC_TICKS(20), FNVISO_DOC_TICKS(21), FNVISO_DOC_TICKS(22),
            FNVISO_DOC_TICKS(23), FNVISO_DOC_TICKS(24), FNVISO_DOC_TICKS(25), FNVISO_DOC_TICKS(26),
            FNVISO_DOC_TICKS(27), FNVISO_DOC_TICKS(28), FNVISO_DOC_TICKS(29), FNVISO_DOC_TICKS(30),
            FNVISO_DOC_TICKS(31), FNVISO_DOC_TICKS(32), FNVISO_DOC_TICKS(33), FNVISO_DOC_TICKS(34),
            FNVISO_DOC_TICKS(35), FNVISO_DOC_TICKS(36), FNVISO_DOC_TICKS(37), FNVISO_DOC_TICKS(38),
            FNVISO_DOC_TICKS(39), FNVISO_DOC_TICKS(40), FNVISO_DOC_TICKS(41), FNVISO_DOC_TICKS(42),
            FNVISO_DOC_TICKS(43), FNVISO_DOC_TICKS(44), FNVISO_DOC_TICKS(45), FNVISO_DOC_TICKS(46), FNVISO_DOC_TICKS(47), FNVISO_DOC_TICKS(48), FNVISO_DOC_TICKS(49), FNVISO_DOC_TICKS(50), FNVISO_DOC_TICKS(51), FNVISO_DOC_TICKS(52), FNVISO_DOC_TICKS(53), FNVISO_DOC_TICKS(54), FNVISO_DOC_TICKS(55), FNVISO_DOC_TICKS(56), FNVISO_DOC_TICKS(57), FNVISO_DOC_TICKS(58), FNVISO_DOC_TICKS(59), FNVISO_DOC_TICKS(60), FNVISO_DOC_TICKS(61), FNVISO_DOC_TICKS(62), FNVISO_DOC_TICKS(63), FNVISO_DOC_TICKS(64), FNVISO_DOC_TICKS(65), FNVISO_DOC_TICKS(66),
            { "doc_50_pip_open",  DocPipOpen, 3000 },
            { "doc_51_pip_close", DocPipClose, 2000 },
            { "doc_52_rotate",    RotateRight },
            { "doc_53_rotate_back", RotateBack },
            { "doc_54_zoom_in",   ZoomIn },
            { "doc_55_zoom_out",  ZoomOut },
            { "doc_55b_clear",    DocClearMenus, 1500 },
            { "doc_56_door",      DocDoor, 9000 },
            { "doc_56b_door_again", DocDoor, 9000 },
            { "doc_57_outside_a", DocOutside, 300 },
            { "doc_58_outside_b", DocOutside, 300 },
            { "doc_59_outside_c", DocOutside, 300 },
            { "doc_60_pip_out",   DocPipOpen, 3000 },
            { "doc_61_pip_close", DocPipClose, 2000 },
            { "doc_61b_hardcore_wait", SteerPrep, 6000 },
            { "doc_61c_hardcore_close", SteerPrep, 1500 },
            { "doc_62_steer_right", SteerD, 1500 },
            { "doc_63_steer_up_right", SteerDW, 1500 },
            { "doc_64_steer_stop", SteerRelease, 1000 },
            { "doc_65_hug_wall", HugWall, 2500 },
            { "doc_65b_hug_wall_clear", SteerPrep, 2500 },
            { "doc_66_behind_house", BehindHouse, 3000 },
            { "doc_66b_behind_house", SteerPrep, 2000 },
        };
#undef FNVISO_DOC_TICKS

        const Step kSteps[] = {
            { "01_loaded",    Announce },
            { "02_rotated",   RotateRight },
            { "03_rotated_back", RotateBack },
            { "04_zoom_in",   ZoomIn },
            { "05_zoom_out",  ZoomOut },
            { "05b_pick",     PickGrid },
            { "05c_cursor_crate",  CursorCrate },
            { "05d_cursor_ground", CursorGround },
            { "05e_click_ground",  ClickGround },
            { "05f_walking",       LogMove },
            { "05f2_aim_far",      AimFar, 500 },
            { "05f3_mid_walk",     ClickAndLog, 900 },
            { "05f4_far_arrived",  LogMove, 4000 },
            { "05g_arrived",       LogMove },
            { "05h_cross_cell",    PathCrossCell, 1500 },
            { "05h2_cross_mid",    LogMove, 1500 },
            { "05h2b_cross_late",  LogMove, 4500 },
            { "05h3_cross_end",    LogMove, 6000 },
            { "05h4_back",         PathBack, 6000 },
            { "05h5_back_end",     LogMove, 1000 },
            { "08a_arm_pistol",    ArmPistol, 1500 },
            { "08_spawn_hostile",  SpawnHostile, 4000 },
            { "08b_combat",        CombatLog, 3000 },
            { "08b1_hover",        CombatHover, 800 },
            { "08b2_attack",       CombatAttack, 2500 },
            { "08b3_after_attack", CombatLog, 2500 },
            { "08b4_attack2",      CombatAttack, 2500 },
            { "08b5_after_attack2", CombatLog, 1500 },
            { "08c_end_turn",      ClickEndTurnButton, 1500 },
            { "08d_npc_turn",      CombatLog, 3000 },
            { "08d2_end_turn",     CombatEndTurn, 5000 },
            { "08e_later",         CombatLog, 3000 },
            { "08f_later",         CombatLog, 3000 },
            { "08g_round2",        CombatLog, 20000 },
            { "08h_attack_r2",     CombatAttack, 4000 },
            { "08i_after_r2",      CombatLog, 1500 },
            { "08i2_aim_open",     AimOpen, 1500 },
            { "08i3_aim_head",     AimHead, 4500 },
            { "08i4_after_aim",    AimAfter, 1500 },
            { "08j_arm_melee",     ArmMelee, 1500 },
            { "08k_spawn_melee",   SpawnHostile, 4000 },
            { "08l_combat",        CombatLog, 3000 },
            { "08m_melee_miss",    MeleeForceMiss, 5000 },
            { "08n_after_miss",    CombatLog, 1500 },
            { "08o_melee_hit",     MeleeNormal, 5000 },
            { "08p_after_hit",     CombatLog, 1500 },
            { "10a_bottle_spawn",  BottleSpawn, 2000 },
            { "10a2_bottle_place", BottleFind, 2000 },
            { "10b_bottle_shoot",  BottleShoot, 2500 },
            { "10c_bottle_after",  BottleAfter, 1000 },
            { "10d_bottle_shoot2", BottleShoot, 2500 },
            { "10e_bottle_after2", BottleAfter, 1000 },
            { "10f_fence_go",      FenceBottleGo, 2000 },
            { "10f2_fence_place",  FenceBottlePlace, 2000 },
            { "10g_fence_shoot",   FenceBottleShoot, 2500 },
            { "10h_fence_after",   FenceBottleAfter, 2000 },
            { "09a_clear_foes",    ClearFoes, 4000 },
            { "09b_map_open",      MapOpen, 1500 },
            { "09c_map_hover",     MapHover, 800 },
            { "09d_map_walk",      MapClick, 2500 },
            { "09e_travelled",     LogPlace, 15000 },
            { "09f_travelled2",    LogPlace, 3000 },
            // Journey stress: back and forth twice more (an earlier build hung mid-journey once).
            { "09f3_close_menus",  CloseMenus, 1500 },
            { "09g_map_open2",     MapOpen, 1000 },
            { "09g2_hover2",       MapHover, 500 },
            { "09g3_walk2",        MapClick, 15000 },
            { "09g4_back",         LogPlace, 2000 },
            { "09g5_close_menus",  CloseMenus, 1500 },
            { "09h_map_open3",     MapOpen, 1000 },
            { "09h2_hover3",       MapHover, 500 },
            { "09h3_walk3",        MapClick, 15000 },
            { "09h4_there",        LogPlace, 2000 },
            { "12a0_clear",        TutClear, 3000 },
            { "12a_town",          TutGoToTown, 6000 },
            { "12a2_close",        TutCloseMenus, 1500 },
            { "12b_campfire_find", TutCampfire, 3000 },
            { "12c_campfire_use",  TutCampfireUse, 2500 },
            { "12d_campfire_menu", TutCampfireMenu, 1000 },
            { "12e_close",         TutCloseMenus, 1500 },
            { "12f_dynamite_arm",  TutDynamiteArm, 2500 },
            { "12g_dynamite_throw", TutDynamiteThrow, 4000 },
            { "12h_dynamite_after", CombatLog, 1500 },
            { "12h2_dynamite_later", CombatLog, 3000 },
            { "12h3a_dynamite_rearm", TutDynamiteArm, 2500 },   // the throw leaves the hand empty
            { "12h3_dynamite_again", TutDynamiteThrow, 4000 },   // second throw uses the learned speed
            { "12h4_dynamite_after", CombatLog, 4500 },
            { "12i_fight_spawn",   TutFightSpawn, 3000 },
            { "12j_fight1",        TutFightTurn, 4000 },
            { "12j_fight2",        TutFightTurn, 4000 },
            { "12j_fight3",        TutFightTurn, 4000 },
            { "12j_fight4",        TutFightTurn, 4000 },
            { "12j_fight5",        TutFightTurn, 4000 },
            { "12j_fight6",        TutFightTurn, 4000 },
            { "12j_fight7",        TutFightTurn, 4000 },
            { "12j_fight8",        TutFightTurn, 4000 },
            { "12j_fight9",        TutFightTurn, 4000 },
            { "12j_fight10",        TutFightTurn, 4000 },
            { "12j_fight11",        TutFightTurn, 4000 },
            { "12j_fight12",        TutFightTurn, 4000 },
            { "12j_fight13",        TutFightTurn, 4000 },
            { "12j_fight14",        TutFightTurn, 4000 },
            { "12k_fight_end",     TutFightEnd, 2000 },
            { "07_interior",       GoInterior, 8000 },
            { "07b_interior_nocut", CutsOff },
            { "07c_interior_cut",  CutsOn },
            { "07d_interior_zoom_in", ZoomIn },
            { "07e_path_start",    PathInterior, 1500 },
            { "07f_path_mid",      LogMove, 2500 },
            { "07g_path_end",      LogMove, 4000 },
            { "07h_talk",          TalkNearest, 500 },
            { "07h2_talk1",        TalkNext, 4000 },
            { "07h3_talk2",        TalkNext, 4000 },
            { "07h4_talk3",        TalkNext, 4000 },
            { "07h5_talk4",        TalkNext, 4000 },
            { "07i_talking",       LogDialogue, 4000 },
            { "07j_close_talk",    CloseDialogue, 2500 },
            { "07k_close_again",   CloseDialogue, 2500 },
            { "11a_cs_before",     SheetBefore, 500 },
            { "11b_cs_vitomatic",  SheetVitomatic, 3000 },
            { "11c_cs_open",       SheetCheckOpen, 1500 },
            { "11d_cs_edit",       SheetEdit, 1500 },
            { "11e_cs_hover",      SheetHover, 1500 },
            { "11f_cs_done",       SheetDone, 1500 },
            { "11g_cs_after",      SheetAfter, 500 },
            { "11h_cs_tagscreen",  SheetTagScreen, 2500 },
            { "11i_cs_tag_gone",   SheetMenus, 500 },
            { "11j_cs_traitscreen", SheetTraitScreen, 2500 },
            { "11k_cs_trait_gone", SheetMenus, 500 },
            { "06_vanilla",   CameraOff },
        };
        constexpr DWORD kMenuWaitMs   = 8000;
        constexpr DWORD kLoadTimeout  = 90000;
        constexpr DWORD kSettleMs     = 6000;
        constexpr DWORD kStepWaitMs   = 2500;

        NVSEConsoleInterface* g_console = nullptr;
        Stage g_stage = Stage::Off;
        DWORD g_stageStart = 0;
        size_t g_step = 0;
        bool g_actionDone = false;
        int g_shots = 0;

        void Enter(Stage s)
        {
            g_stage = s;
            g_stageStart = GetTickCount();
        }

        DWORD Elapsed() { return GetTickCount() - g_stageStart; }

        void RunConsole(const char* line)
        {
            _MESSAGE("AutoTest: console \"%s\"", line);
            if (g_console)
                g_console->RunScriptLine(line, nullptr);
        }

        void Screenshot(const char* name)
        {
            const Config& c = GetConfig();
            char path[MAX_PATH];
            std::snprintf(path, sizeof(path), "%s\\%s_%s.bmp",
                          c.autoTestShotDir[0] ? c.autoTestShotDir : ".", FNVISO_VERSION_STRING, name);
            CreateDirectoryA(c.autoTestShotDir[0] ? c.autoTestShotDir : ".", nullptr);
            // A screenshot while Windows switches desktops (lock screen coming or going)
            // faulted in the renderer (0x008788DE): only shoot while the game is in front.
            DWORD pid = 0;
            GetWindowThreadProcessId(GetForegroundWindow(), &pid);
            if (pid != GetCurrentProcessId())
            {
                _MESSAGE("AutoTest: screenshot %s skipped (game window not in front)", name);
                return;
            }
            reinterpret_cast<SaveScreenshotFn>(addr::SaveScreenshot)(path);
            const DWORD attrs = GetFileAttributesA(path);
            const bool ok = attrs != INVALID_FILE_ATTRIBUTES;
            g_shots += ok ? 1 : 0;
            _MESSAGE("AutoTest: screenshot %s -> %s", path, ok ? "OK" : "MISSING (is bAllowScreenShot=1 and MSAA off?)");
            PlayerCharacter* player = *g_thePlayer;
            _MESSAGE("AutoTest:   camera %s, player heading %.1f deg at (%.0f, %.0f), %s",
                     camera::IsActive() ? "iso" : "vanilla",
                     player ? player->rotZ * 57.2957795f : -1.0f, player ? player->posX : 0.f,
                     player ? player->posY : 0.f, move::IsMoving() ? "moving" : "still");
            float cx = -1.0f, cy = -1.0f, hp[3] = {};
            cursor::GetPos(cx, cy);
            TESObjectREFR* hov = cursor::Hovered();
            const bool hit = cursor::HoverPoint(hp);
            _MESSAGE("AutoTest:   cursor (%.3f, %.3f), hovered %08X \"%s\", point %s(%.0f, %.0f, %.0f)",
                     cx, cy, hov ? hov->refID : 0u,
                     hov && hov->baseForm && hov->baseForm->GetTheName() ? hov->baseForm->GetTheName() : "",
                     hit ? "" : "none ", hp[0], hp[1], hp[2]);
        }

        void Finish(const char* why)
        {
            _MESSAGE("AutoTest: finished (%s). %d screenshots saved.", why, g_shots);
            if (GetConfig().autoTestQuit)
                Enter(Stage::Quit);
            else
                Enter(Stage::Done);
        }
    }

    void Init(NVSEConsoleInterface* console)
    {
        g_console = console;
        const Config& c = GetConfig();
        if (!c.autoTest)
            return;
        if (!c.autoTestSave[0])
        {
            _ERROR("AutoTest: bEnabled=1 but sSave is empty; not running.");
            return;
        }
        _MESSAGE("AutoTest: armed. Save \"%s\", screenshots to \"%s\".", c.autoTestSave, c.autoTestShotDir);
        Enter(Stage::WaitMenu);
    }

    void OnGameLoaded()
    {
        if (g_stage == Stage::Loading)
        {
            _MESSAGE("AutoTest: save loaded after %lu ms.", Elapsed());
            Enter(Stage::Settle);
        }
    }

    void OnMainLoop()
    {
        switch (g_stage)
        {
        case Stage::WaitMenu:
            if (Elapsed() > kMenuWaitMs)
            {
                char line[320];
                std::snprintf(line, sizeof(line), "load \"%s\"", GetConfig().autoTestSave);
                // The console load runs synchronously and PostLoadGame fires inside it,
                // so switch stage first or OnGameLoaded would miss it.
                Enter(Stage::Loading);
                RunConsole(line);
            }
            break;
        case Stage::Loading:
            if (Elapsed() > kLoadTimeout)
                Finish("timed out waiting for the save to load");
            break;
        case Stage::Settle:
            if (Elapsed() > kSettleMs)
            {
                g_step = 0;
                g_actionDone = false;
                Enter(Stage::Steps);
            }
            break;
        case Stage::Steps:
        {
            const bool heads = !std::strcmp(GetConfig().autoTestSuite, "heads");
            const bool doc = !std::strcmp(GetConfig().autoTestSuite, "doc");
            const bool pip = !std::strcmp(GetConfig().autoTestSuite, "pipequip");
            const Step* steps = heads ? kHeadSteps : doc ? kDocSteps : pip ? kPipSteps : kSteps;
            const size_t stepCount = heads ? sizeof(kHeadSteps) / sizeof(kHeadSteps[0])
                                     : doc ? sizeof(kDocSteps) / sizeof(kDocSteps[0])
                                     : pip ? sizeof(kPipSteps) / sizeof(kPipSteps[0])
                                           : sizeof(kSteps) / sizeof(kSteps[0]);
            if (heads && g_headsDone)
            {
                Finish("every speaker visited");
                break;
            }
            if (g_step >= stepCount)
            {
                Finish("all steps done");
                break;
            }
            if (*g_thePlayer && reinterpret_cast<Actor*>(*g_thePlayer)->avOwner.Fn_03(16) <= 0.0f)
            {
                // The game's own death screen and reload take over: stop here (no console calls).
                Screenshot("player_dead");
                Finish("the player died");
                break;
            }
            if (!g_actionDone)
            {
                // Message boxes (VCG04's "revise your character" after loads, travel and coc) sat
                // over whole stretches of the town suite: close them as a player would.
                if (!heads && !doc)
                    CloseMenus();
                _MESSAGE("AutoTest: step %s", steps[g_step].name);
                steps[g_step].action();
                g_actionDone = true;
                g_stageStart = GetTickCount();
            }
            else if (Elapsed() > (steps[g_step].waitMs ? steps[g_step].waitMs : kStepWaitMs))
            {
                if (heads)
                    HeadRefreshName();
                Screenshot(g_shotName[0] ? g_shotName : steps[g_step].name);
                ++g_step;
                g_actionDone = false;
            }
            break;
        }
        case Stage::Quit:
            if (Elapsed() > 1000)
            {
                Enter(Stage::Done);
                RunConsole("qqq");
            }
            break;
        default:
            break;
        }
    }

    void RunConsoleLine(const char* line) { RunConsole(line); }
}
