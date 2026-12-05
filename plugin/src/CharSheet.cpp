#include "CharSheet.h"

#include <Windows.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "common/IDebugLog.h"
#include "nvse/GameAPI.h"
#include "nvse/GameForms.h"
#include "nvse/GameObjects.h"
#include "nvse/GameTiles.h"
#include "nvse/GameUI.h"

#include "AutoTest.h"
#include "Config.h"
#include "Cursor.h"
#include "IsoCamera.h"

namespace fnviso::charsheet
{
    namespace
    {
        constexpr std::uintptr_t kTileReadFile = 0x00A01B00;
        constexpr std::uintptr_t kTileSetFloat = 0x00A012D0;
        constexpr std::uintptr_t kTileSetString = 0x00A01350;
        const char* const kPath = "Data\\Menus\\FNVIsometric\\char_sheet.xml";

        // Mirrors tools/gen_char_sheet.py.
        constexpr float kSpL = 70, kSpT = 150, kSpRow = 50, kSpW = 450;
        constexpr float kSpMinusX = 432, kSpPlusX = 474, kBtnW = 38, kBtnH = 34;
        constexpr float kSkL = 900, kSkT = 150, kSkRow = 34, kSkW = 350;
        constexpr float kTrL = 70, kTrT = 640, kTrRow = 30, kTrColW = 360;
        constexpr int kTrRows = 8;
        constexpr float kResetX = 900, kDoneX = 1090, kBtnY = 902, kBigW = 160, kBigH = 40;
        constexpr int kSpecial = 7, kSkills = 13, kTraits = 16, kDerived = 9;
        constexpr int kPointsTotal = 40, kTagsNeeded = 3, kTraitsMax = 2;
        constexpr int kMenuLoveTester = 1074, kMenuTagSkills = 1048, kMenuTraitSelect = 1076;

        struct Special { const char* name; const char* av; UInt32 avCode; const char* desc; };
        const Special kSpecialList[kSpecial] = {
            { "STRENGTH", "Strength", 5, "Raw muscle. Sets how much you can carry and how hard your melee blows land, and feeds Melee Weapons." },
            { "PERCEPTION", "Perception", 6, "Your senses. Spot enemies sooner on the compass; feeds Energy Weapons, Explosives and Lockpick." },
            { "ENDURANCE", "Endurance", 7, "Toughness. More hit points, better poison and radiation resistance, more implants; feeds Survival and Unarmed." },
            { "CHARISMA", "Charisma", 8, "Presence. Makes companions braver and tougher; feeds Barter and Speech." },
            { "INTELLIGENCE", "Intelligence", 9, "Learning. More skill points each level; feeds Medicine, Repair and Science." },
            { "AGILITY", "Agility", 10, "Speed and coordination. More action points in combat; feeds Guns and Sneak." },
            { "LUCK", "Luck", 11, "Fortune. Raises your critical chance and nudges every skill up a little." },
        };
        // Skill: governing SPECIAL index, AV code, console name.
        struct Skill { const char* name; const char* av; UInt32 avCode; int gov; const char* desc; };
        const Skill kSkillList[kSkills] = {
            { "Barter", "Barter", 32, 3, "Getting a fair price. Lowers what you pay and raises what traders give you." },
            { "Energy Weapons", "EnergyWeapons", 34, 1, "Laser and plasma weapons: damage, accuracy and how fast they wear." },
            { "Explosives", "Explosives", 35, 1, "Grenades, mines and launchers, and disarming traps." },
            { "Guns", "Guns", 41, 5, "Pistols, rifles, shotguns and other firearms." },
            { "Lockpick", "Lockpick", 36, 1, "Opening locked doors and containers." },
            { "Medicine", "Medicine", 37, 4, "How well stimpaks and other healing items work." },
            { "Melee Weapons", "MeleeWeapons", 38, 0, "Knives, machetes, bats and other close-range weapons." },
            { "Repair", "Repair", 39, 4, "Fixing weapons and armor, and making ammunition." },
            { "Science", "Science", 40, 4, "Hacking terminals and working with chemistry and technology." },
            { "Sneak", "Sneak", 42, 5, "Staying hidden, stealing and sneak attacks." },
            { "Speech", "Speech", 43, 3, "Talking your way past trouble and into better deals." },
            { "Survival", "Survival", 44, 2, "Cooking and crafting at campfires, and getting more from food." },
            { "Unarmed", "Unarmed", 45, 2, "Fists, brass knuckles and power fists." },
        };
        const char* const kWords[11] = { "", "Very Bad", "Bad", "Poor", "Fair", "Average", "Good", "Very Good", "Great", "Excellent", "Heroic" };

        struct Trait { UInt32 id; std::string name; };
        struct TraitDesc { const char* name; const char* desc; };
        const TraitDesc kTraitDesc[] = {
            { "Built to Destroy", "Your critical chance goes up, but your weapons wear out faster." },
            { "Fast Shot", "Guns and energy weapons fire faster, but they are less accurate." },
            { "Four Eyes", "Better Perception while wearing glasses, worse without them." },
            { "Good Natured", "Better at Barter, Medicine, Repair, Science and Speech, worse at the combat skills." },
            { "Heavy Handed", "Melee and unarmed attacks hit harder, but their critical hits are weaker." },
            { "Kamikaze", "More action points, but your damage threshold is lower." },
            { "Loose Cannon", "You throw and place explosives faster, but you can't throw as far." },
            { "Small Frame", "More Agility, but your limbs are easier to cripple." },
            { "Trigger Discipline", "Guns and energy weapons are more accurate, but they fire slower." },
            { "Wild Wasteland", "Strange and silly things turn up in the wasteland." },
            { "Claustrophobia", "Stronger outdoors, weaker indoors." },
            { "Early Bird", "Sharper in the morning, duller at night." },
            { "Hoarder", "Stronger when your pack is heavy, weaker when it isn't." },
            { "Hot Blooded", "You deal more damage when badly hurt, but think and move worse." },
            { "Logan's Loophole", "A lower level cap, but chems last longer and you can't get addicted." },
            { "Skilled", "A bonus to every skill, but you earn experience more slowly." },
        };

        // Choices (kept for this game session, so "Rebuild Character" starts from them).
        int g_sp[kSpecial] = { 5, 5, 5, 5, 5, 5, 5 };
        bool g_tag[kSkills] = {};
        bool g_trait[kTraits] = {};
        bool g_have = false;              // the sheet was filled in this session
        bool g_appliedTag[kSkills] = {};
        std::vector<UInt32> g_appliedTraits;

        std::vector<Trait> g_traits;
        bool g_traitsScanned = false;

        // Tile handles
        Tile *g_hudSeen = nullptr, *g_root = nullptr;
        bool g_failed = false;
        Tile *g_name = nullptr, *g_points = nullptr, *g_tags = nullptr, *g_descHead = nullptr, *g_desc = nullptr, *g_hint = nullptr;
        Tile *g_spHi[kSpecial] = {}, *g_spName[kSpecial] = {}, *g_spVal[kSpecial] = {}, *g_spWord[kSpecial] = {};
        Tile *g_spMinusBg[kSpecial] = {}, *g_spPlusBg[kSpecial] = {}, *g_spMinus[kSpecial] = {}, *g_spPlus[kSpecial] = {};
        Tile *g_dsName[kDerived] = {}, *g_dsVal[kDerived] = {};
        Tile *g_skHi[kSkills] = {}, *g_skTag[kSkills] = {}, *g_skName[kSkills] = {}, *g_skVal[kSkills] = {};
        Tile *g_trHi[kTraits] = {}, *g_trBox[kTraits] = {}, *g_trBoxO[kTraits] = {}, *g_trName[kTraits] = {};
        Tile *g_resetBg = nullptr, *g_doneBg = nullptr;

        bool g_open = false;
        bool g_pendingOpen = false;       // the Vit-o-matic menu is being closed; open next gameplay frame
        bool g_controlsHeld = false;
        int g_hover = -1;                 // hovered item id (see ItemAt)
        int g_skipLogged = 0;
        DWORD g_doneTick = 0;             // when DONE was pressed (Rebuild Character runs the screens back to back)

        // Tag check: after SetPlayerTagSkill, add the +15 ourselves if the game didn't.
        int g_tagCheckFrames = 0;
        int g_tagPhase = 0;
        bool g_docSkipped = false;        // Doc's couch test and trait form skipped this checkup
        int g_tagNext = 0;                // next skill to (un)tag in phase 1               // 1: waiting to tag, 2: waiting to check the bonus
        float g_tagBefore[kSkills] = {};
        bool g_tagChanged[kSkills] = {};

        void SetF(Tile* t, UInt32 id, float v)
        {
            using Fn = void(__thiscall*)(Tile*, UInt32, float, bool);
            if (t) reinterpret_cast<Fn>(kTileSetFloat)(t, id, v, true);
        }
        void Text(Tile* t, const char* s)
        {
            using Fn = void(__thiscall*)(Tile*, UInt32, const char*, bool);
            if (t) reinterpret_cast<Fn>(kTileSetString)(t, Tile::kTileValue_string, s && *s ? s : " ", true);
        }
        TileMenu* MenuTile(int type)
        {
            TileMenu*** arr = reinterpret_cast<TileMenu***>(0x011F350C);
            return *arr ? (*arr)[type - kMenuType_Min] : nullptr;
        }
        Tile* HudTile() { return MenuTile(kMenuType_HUDMain); }
        bool GameplayMode()
        {
            auto* im = reinterpret_cast<std::uint8_t*>(InterfaceManager::GetSingleton());
            return im && im[0x0C] == 1;
        }
        Tile* ReadFile(Tile* parent, const char* path)
        {
            using Fn = Tile*(__thiscall*)(Tile*, const char*);
            __try
            {
                return reinterpret_cast<Fn>(kTileReadFile)(parent, path);
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                return nullptr;
            }
        }
        Tile* Child(const char* fmt, int i)
        {
            char name[40];
            std::snprintf(name, sizeof(name), fmt, i);
            return g_root->GetChild(name);
        }
        bool Ensure()
        {
            Tile* hud = HudTile();
            if (!hud)
                return false;
            if (hud != g_hudSeen)
            {
                g_hudSeen = hud;
                g_root = nullptr;
            }
            if (g_root)
                return true;
            if (g_failed)
                return false;
            g_root = hud->GetChild("FNVIsoSheet");
            if (!g_root)
                g_root = ReadFile(hud, kPath);
            if (!g_root)
            {
                g_failed = true;
                _MESSAGE("Sheet: could not load %s", kPath);
                return false;
            }
            g_name = g_root->GetChild("FNVIsoSheetName");
            g_points = g_root->GetChild("FNVIsoSheetPoints");
            g_tags = g_root->GetChild("FNVIsoSheetTags");
            g_descHead = g_root->GetChild("FNVIsoSheetDeHead");
            g_desc = g_root->GetChild("FNVIsoSheetDesc");
            g_hint = g_root->GetChild("FNVIsoSheetHint");
            g_resetBg = g_root->GetChild("FNVIsoSheetResetBg");
            g_doneBg = g_root->GetChild("FNVIsoSheetDoneBg");
            for (int i = 0; i < kSpecial; ++i)
            {
                g_spHi[i] = Child("FNVIsoSheetSpHi%d", i);
                g_spName[i] = Child("FNVIsoSheetSpName%d", i);
                g_spVal[i] = Child("FNVIsoSheetSpVal%d", i);
                g_spWord[i] = Child("FNVIsoSheetSpWord%d", i);
                g_spMinusBg[i] = Child("FNVIsoSheetSpMinusBg%d", i);
                g_spPlusBg[i] = Child("FNVIsoSheetSpPlusBg%d", i);
                g_spMinus[i] = Child("FNVIsoSheetSpMinus%d", i);
                g_spPlus[i] = Child("FNVIsoSheetSpPlus%d", i);
            }
            for (int i = 0; i < kDerived; ++i)
            {
                g_dsName[i] = Child("FNVIsoSheetDsName%d", i);
                g_dsVal[i] = Child("FNVIsoSheetDsVal%d", i);
            }
            for (int i = 0; i < kSkills; ++i)
            {
                g_skHi[i] = Child("FNVIsoSheetSkHi%d", i);
                g_skTag[i] = Child("FNVIsoSheetSkTag%d", i);
                g_skName[i] = Child("FNVIsoSheetSkName%d", i);
                g_skVal[i] = Child("FNVIsoSheetSkVal%d", i);
            }
            for (int i = 0; i < kTraits; ++i)
            {
                g_trHi[i] = Child("FNVIsoSheetTrHi%d", i);
                g_trBox[i] = Child("FNVIsoSheetTrBox%d", i);
                g_trBoxO[i] = Child("FNVIsoSheetTrBoxO%d", i);
                g_trName[i] = Child("FNVIsoSheetTrName%d", i);
            }
            _MESSAGE("Sheet: panel loaded (name %p, skill0 %p, trait0 %p)", static_cast<void*>(g_name),
                     static_cast<void*>(g_skName[0]), static_cast<void*>(g_trName[0]));
            return true;
        }

        void ScanTraits()
        {
            if (g_traitsScanned)
                return;
            g_traitsScanned = true;
            auto consider = [](UInt32 id) {
                TESForm* f = LookupFormByID(id);
                if (!f || f->typeID != kFormType_BGSPerk)
                    return;
                auto* pk = static_cast<BGSPerk*>(f);
                const char* n = pk->fullName.name.CStr();
                if (pk->data.isTrait && pk->data.isPlayable && n && *n && g_traits.size() < kTraits)
                    g_traits.push_back({ id, n });
            };
            for (UInt32 id = 0x800; id < 0x00200000; ++id)
                consider(id);
            for (UInt32 mod = 1; mod < 0x10; ++mod)
                for (UInt32 lo = 0x800; lo < 0x20000; ++lo)
                    consider((mod << 24) | lo);
            std::sort(g_traits.begin(), g_traits.end(), [](const Trait& a, const Trait& b) { return a.name < b.name; });
            _MESSAGE("Sheet: %u traits available", static_cast<unsigned>(g_traits.size()));
        }
        const char* TraitDescFor(const std::string& n)
        {
            for (const auto& d : kTraitDesc)
                if (n == d.name)
                    return d.desc;
            return "";
        }

        int PointsLeft()
        {
            int sum = 0;
            for (int v : g_sp) sum += v;
            return kPointsTotal - sum;
        }
        int TagCount() { int n = 0; for (bool t : g_tag) n += t; return n; }
        int TraitCount() { int n = 0; for (int i = 0; i < kTraits; ++i) n += g_trait[i]; return n; }
        int SkillValue(int i)
        {
            const int luck = g_sp[6];
            int v = 2 + 2 * g_sp[kSkillList[i].gov] + (luck + 1) / 2;
            if (g_tag[i])
                v += 15;
            return v;
        }

        void Refresh()
        {
            char buf[160];
            PlayerCharacter* p = *g_thePlayer;
            const char* pn = p ? GetFullName(p->baseForm) : nullptr;
            std::snprintf(buf, sizeof(buf), "Name: %s     Level 1", pn && *pn ? pn : "Courier");
            Text(g_name, buf);
            for (int i = 0; i < kSpecial; ++i)
            {
                Text(g_spName[i], kSpecialList[i].name);
                std::snprintf(buf, sizeof(buf), "%02d", g_sp[i]);
                Text(g_spVal[i], buf);
                Text(g_spWord[i], kWords[g_sp[i]]);
                // The panel tint is the HUD colour, the glyphs too: keep the button faint and dim
                // the glyph when the button can't be used.
                const bool canMinus = g_sp[i] > 1, canPlus = g_sp[i] < 10 && PointsLeft() > 0;
                SetF(g_spMinusBg[i], Tile::kTileValue_alpha, canMinus ? 30.0f : 10.0f);
                SetF(g_spPlusBg[i], Tile::kTileValue_alpha, canPlus ? 30.0f : 10.0f);
                SetF(g_spMinus[i], Tile::kTileValue_alpha, canMinus ? 255.0f : 70.0f);
                SetF(g_spPlus[i], Tile::kTileValue_alpha, canPlus ? 255.0f : 70.0f);
            }
            std::snprintf(buf, sizeof(buf), "POINTS LEFT: %d", PointsLeft());
            Text(g_points, buf);

            const int S = g_sp[0], P = g_sp[1], E = g_sp[2], C = g_sp[3], I = g_sp[4], A = g_sp[5], L = g_sp[6];
            (void)P;
            const struct { const char* n; int v; const char* fmt; } ds[kDerived] = {
                { "Hit Points", 100 + 20 * E, "%d" },
                { "Action Points", 65 + 3 * A, "%d" },
                { "Carry Weight", 150 + 10 * S, "%d" },
                { "Melee Damage", S / 2, "+%d" },
                { "Critical Chance", L, "%d%%" },
                { "Poison Resistance", (E - 1) * 5, "%d%%" },
                { "Rad Resistance", (E - 1) * 2, "%d%%" },
                { "Skill Points/Level", 10 + I / 2, "%d" },
                { "Companion Nerve", C * 5, "%d%%" },
            };
            for (int i = 0; i < kDerived; ++i)
            {
                Text(g_dsName[i], ds[i].n);
                std::snprintf(buf, sizeof(buf), ds[i].fmt, ds[i].v);
                Text(g_dsVal[i], buf);
            }
            for (int i = 0; i < kSkills; ++i)
            {
                Text(g_skName[i], kSkillList[i].name);
                std::snprintf(buf, sizeof(buf), "%d%%", SkillValue(i));
                Text(g_skVal[i], buf);
                SetF(g_skTag[i], Tile::kTileValue_alpha, g_tag[i] ? 255.0f : 0.0f);
            }
            std::snprintf(buf, sizeof(buf), "TAGGED: %d of %d", TagCount(), kTagsNeeded);
            Text(g_tags, buf);
            for (int i = 0; i < kTraits; ++i)
            {
                const bool used = i < static_cast<int>(g_traits.size());
                Text(g_trName[i], used ? g_traits[i].name.c_str() : " ");
                SetF(g_trBoxO[i], Tile::kTileValue_alpha, used ? 120.0f : 0.0f);
                SetF(g_trBox[i], Tile::kTileValue_alpha, used && g_trait[i] ? 255.0f : 0.0f);
            }
            const bool ready = PointsLeft() == 0 && TagCount() == kTagsNeeded;
            SetF(g_doneBg, Tile::kTileValue_alpha, ready ? 110.0f : 30.0f);
            SetF(g_resetBg, Tile::kTileValue_alpha, 60.0f);
            if (ready)
                Text(g_hint, "Ready. Press DONE to step out as this character.");
            else if (PointsLeft() > 0)
                Text(g_hint, "Spend all your SPECIAL points and tag three skills.");
            else
                Text(g_hint, "Tag three skills to finish.");
        }

        // Items: 0..6 SPECIAL row, 10..16 minus, 20..26 plus, 30..42 skills, 50..65 traits,
        // 80 reset, 81 done. -1 nothing.
        bool In(float x, float y, float l, float t, float w, float h) { return x >= l && x < l + w && y >= t && y < t + h; }
        // The sheet's menu space is 960 units tall and as wide as the screen shape makes it
        // (1707 at 16:9), not a stretched 1280: hit-testing in 1280 put every button to the
        // right of where it's drawn on a widescreen.
        float SheetWidth()
        {
            using ScreenFn = float(__cdecl*)();
            const float w = reinterpret_cast<ScreenFn>(0x00706E50)();
            const float h = reinterpret_cast<ScreenFn>(0x00706E20)();
            return (w > 0.0f && h > 0.0f) ? 960.0f * w / h : 1280.0f;
        }

        int ItemAt(float sx, float sy)
        {
            const float x = sx * SheetWidth(), y = sy * 960.0f;
            for (int i = 0; i < kSpecial; ++i)
            {
                const float t = kSpT + i * kSpRow;
                if (In(x, y, kSpMinusX, t, kBtnW, kBtnH)) return 10 + i;
                if (In(x, y, kSpPlusX, t, kBtnW, kBtnH)) return 20 + i;
                if (In(x, y, kSpL - 6, t - 4, kSpW + 12, kSpRow - 6)) return i;
            }
            for (int i = 0; i < kSkills; ++i)
                if (In(x, y, kSkL - 6, kSkT + i * kSkRow - 2, kSkW + 12, kSkRow - 2)) return 30 + i;
            for (int i = 0; i < kTraits && i < static_cast<int>(g_traits.size()); ++i)
            {
                const float l = kTrL + (i / kTrRows) * kTrColW, t = kTrT + (i % kTrRows) * kTrRow;
                if (In(x, y, l - 6, t - 2, kTrColW - 10, kTrRow - 2)) return 50 + i;
            }
            if (In(x, y, kResetX, kBtnY, kBigW, kBigH)) return 80;
            if (In(x, y, kDoneX, kBtnY, kBigW, kBigH)) return 81;
            return -1;
        }
        void Describe(int item)
        {
            if (item >= 0 && item < 30)
            {
                const int i = item % 10;
                Text(g_descHead, kSpecialList[i].name);
                Text(g_desc, kSpecialList[i].desc);
            }
            else if (item >= 30 && item < 50)
            {
                const Skill& s = kSkillList[item - 30];
                char buf[220];
                std::snprintf(buf, sizeof(buf), "%s  (from %s%s)", s.desc, kSpecialList[s.gov].av,
                              g_tag[item - 30] ? "; tagged: +15" : "");
                Text(g_descHead, s.name);
                Text(g_desc, buf);
            }
            else if (item >= 50 && item < 80)
            {
                const Trait& t = g_traits[item - 50];
                Text(g_descHead, t.name.c_str());
                Text(g_desc, TraitDescFor(t.name));
            }
            else if (item == 80)
            {
                Text(g_descHead, "RESET");
                Text(g_desc, "Start over: every SPECIAL at 5, five points to spend, no tags or traits.");
            }
            else if (item == 81)
            {
                Text(g_descHead, "DONE");
                Text(g_desc, "Keep this character. You can change it again at the end of Doc Mitchell's checkup.");
            }
        }
        void Highlight(int item)
        {
            if (item == g_hover)
                return;
            auto lit = [](int it, float a) {
                if (it >= 0 && it < 30) SetF(g_spHi[it % 10], Tile::kTileValue_alpha, a);
                else if (it >= 30 && it < 50) SetF(g_skHi[it - 30], Tile::kTileValue_alpha, a);
                else if (it >= 50 && it < 80) SetF(g_trHi[it - 50], Tile::kTileValue_alpha, a);
            };
            lit(g_hover, 0.0f);
            lit(item, 45.0f);
            g_hover = item;
            if (item >= 0)
                Describe(item);
        }

        // Doc Mitchell's checkup (VCG01, "Ain't That a Kick in the Head") is still under way.
        bool DocsCheckupRunning()
        {
            TESForm* f = LookupFormByID(0x00104C1C);
            if (!f || f->typeID != kFormType_TESQuest)
                return false;
            return static_cast<TESQuest*>(f)->currentStage < 200;
        }

        // After the skip, Doc's farewell (105), the walk to the door (110) and the door talk that
        // hands over the Pip-Boy (115) are the game's own. If the chain stalls (seen in 0.19.4: the
        // quest sat at 110 with the door locked and the controls half off), nudge it on, and in the
        // end do the door talk's work ourselves so the player is never shut in.
        int g_docStage = -1;
        DWORD g_docStageTick = 0;
        DWORD g_docSkipTick = 0;
        bool g_docRescued = false;
        int g_docNudges = 0;

        // One console line per tick, each logged (run 5 crashed with a stack overflow somewhere in
        // the old all-at-once rescue, right after EnablePlayerControls).
        const char* const kRescueLines[] = {
            // Editor IDs: xNVSE's parser reads "00103E61.X" as a number and never runs it.
            "GSDocMitchellHouseIntDoorREF.SetDestroyed 0",
            "EnablePlayerControls",
            // Never EquipItem the Pip-Boy from the console: the engine recurses forever in
            // Actor::EquipItem (stack overflow, camera on or off, test runs 5-11 and pipequip).
            "player.additem PipBoy 1 1",
            "player.additem PipBoyGlove 1 1",
            "ResetPipBoyManager",
        };
        int g_rescueNext = -1;
        DWORD g_rescueTick = 0;

        void RescueFromDocsHouse(int stage)
        {
            g_docRescued = true;
            g_rescueNext = 0;
            g_rescueTick = 0;
            _MESSAGE("Sheet: Doc's hand-off stalled at VCG01 %d: unlocking his door, giving the Pip-Boy, controls back", stage);
        }

        void TickRescue()
        {
            if (g_rescueNext < 0)
                return;
            const DWORD now = GetTickCount();
            if (now - g_rescueTick < 400)
                return;
            g_rescueTick = now;
            const int n = static_cast<int>(sizeof(kRescueLines) / sizeof(kRescueLines[0]));
            if (g_rescueNext >= n)
            {
                g_rescueNext = -1;
                _MESSAGE("Sheet: rescue done");
                return;
            }
            const char* line = kRescueLines[g_rescueNext];
            _MESSAGE("Sheet: rescue %d/%d: %s", g_rescueNext + 1, n, line);
            if (!std::strcmp(line, "*camera off"))
                camera::SetActive(false);
            else if (!std::strcmp(line, "*camera on"))
                camera::SetActive(true);
            else if (line[0] != '*')
                autotest::RunConsoleLine(line);
            ++g_rescueNext;
        }

        void TickDocHandOff()
        {
            TickRescue();
            if (!g_docSkipped || g_docRescued)
                return;
            TESForm* f = LookupFormByID(0x00104C1C);
            if (!f || f->typeID != kFormType_TESQuest)
                return;
            const int stage = static_cast<TESQuest*>(f)->currentStage;
            const DWORD now = GetTickCount();
            if (stage != g_docStage)
            {
                _MESSAGE("Sheet: VCG01 stage %d -> %d", g_docStage, stage);
                g_docStage = stage;
                g_docStageTick = now;
            }
            if (stage >= 200 || !g_docSkipTick)
                return;
            // Doc's door talk already unlocked his door: the hand-off happened, stop watching
            // (no second, unprompted conversation; test run 21).
            if (stage >= 110)
                if (TESForm* door = LookupFormByID(0x00103E61); door && !(door->flags & 0x00800000))
                {
                    g_docRescued = true;
                    _MESSAGE("Sheet: Doc's door is open at VCG01 %d: hand-off done", stage);
                    return;
                }
            // A conversation or menu holds the clock: Doc may simply still be talking.
            auto* im = reinterpret_cast<std::uint8_t*>(InterfaceManager::GetSingleton());
            if (camera::InDialogue() || !im || im[0x0C] != 1)
            {
                // A conversation is Doc doing his part (from 115 on, it's his door talk that hands
                // back the gear): the rescue only counts time with no conversation open.
                g_docStageTick = now;
                return;
            }
            const DWORD still = now - g_docStageTick;
            if (stage < 110 && still > 15000 && g_docNudges < 2)
            {
                ++g_docNudges;
                g_docStageTick = now;
                _MESSAGE("Sheet: VCG01 idle at %d for 15 s: SetStage VCG01 110", stage);
                autotest::RunConsoleLine("SetStage VCG01 110");
            }
            else if (stage >= 110 && stage < 115 && still > 45000 && g_docNudges < 3)
            {
                g_docNudges = 3;
                g_docStageTick = now;
                _MESSAGE("Sheet: VCG01 idle at %d for 45 s: SetStage VCG01 115 (Doc's door talk)", stage);
                autotest::RunConsoleLine("SetStage VCG01 115");
            }
            else if (stage >= 115 && still > 15000 && g_docNudges < 4)
            {
                // At 115 Doc's door greeting gives the gear; if he doesn't start it, start it.
                g_docNudges = 4;
                _MESSAGE("Sheet: VCG01 idle at %d for 15 s: Doc starts the door talk", stage);
                autotest::RunConsoleLine("DocMitchellREF.StartConversation player");
            }
            else if ((stage >= 115 && still > 35000) || (now - g_docSkipTick > 120000 && still > 45000))
            {
                // Doc's door talk already unlocked his door (destroyed flag 0x00800000 cleared): done.
                TESForm* door = LookupFormByID(0x00103E61);
                if (door && !(door->flags & 0x00800000))
                {
                    g_docRescued = true;
                    _MESSAGE("Sheet: Doc's door is open at VCG01 %d: hand-off done", stage);
                    return;
                }
                RescueFromDocsHouse(stage);
            }
        }

        void HoldControls(bool hold)
        {
            if (hold == g_controlsHeld)
                return;
            g_controlsHeld = hold;
            autotest::RunConsoleLine(hold ? "DisablePlayerControls 1 1 1 0 1 1 1" : "EnablePlayerControls");
            autotest::RunConsoleLine(hold ? "DisableKey 257" : "EnableKey 257");
        }

        void Open()
        {
            if (!Ensure())
                return;
            ScanTraits();
            PlayerCharacter* p = *g_thePlayer;
            if (!g_have && p)
            {
                // Start from the character as it is (a fresh courier is all 5s).
                int sum = 0;
                for (int i = 0; i < kSpecial; ++i)
                {
                    int v = static_cast<int>(p->avOwner.Fn_01(kSpecialList[i].avCode) + 0.5f);
                    g_sp[i] = (std::max)(1, (std::min)(10, v));
                    sum += g_sp[i];
                }
                if (sum > kPointsTotal)
                    for (int& v : g_sp) v = 5;
            }
            g_open = true;
            g_hover = -1;
            HoldControls(true);
            SetF(g_root, Tile::kTileValue_visible, 1.0f);
            Refresh();
            Text(g_descHead, "CHARACTER");
            Text(g_desc, "Set your S.P.E.C.I.A.L., tag three skills and pick up to two traits. Hover anything to read about it.");
            _MESSAGE("Sheet: open (SPECIAL %d %d %d %d %d %d %d, %d points left)", g_sp[0], g_sp[1], g_sp[2], g_sp[3],
                     g_sp[4], g_sp[5], g_sp[6], PointsLeft());
        }
        void Close(const char* why)
        {
            if (!g_open)
                return;
            g_open = false;
            if (g_root && HudTile() == g_hudSeen)
                SetF(g_root, Tile::kTileValue_visible, 0.0f);
            HoldControls(false);
            _MESSAGE("Sheet: closed (%s)", why);
        }

        void Apply()
        {
            PlayerCharacter* p = *g_thePlayer;
            char line[96];
            for (int i = 0; i < kSpecial; ++i)
            {
                std::snprintf(line, sizeof(line), "player.SetAV %s %d", kSpecialList[i].av, g_sp[i]);
                autotest::RunConsoleLine(line);
            }
            (void)p;
            // Tags go in a few frames later, once the new SPECIAL and traits have settled into
            // the skills, so the tag's own +15 can be measured (TickTagCheck).
            g_tagPhase = 1;
            g_tagCheckFrames = 5;
            // Traits: drop ones no longer picked, add new ones.
            std::vector<UInt32> want;
            for (int i = 0; i < static_cast<int>(g_traits.size()); ++i)
                if (g_trait[i])
                    want.push_back(g_traits[i].id);
            for (UInt32 id : g_appliedTraits)
                if (std::find(want.begin(), want.end(), id) == want.end())
                {
                    std::snprintf(line, sizeof(line), "player.RemovePerk %08X", id);
                    autotest::RunConsoleLine(line);
                }
            for (UInt32 id : want)
                if (std::find(g_appliedTraits.begin(), g_appliedTraits.end(), id) == g_appliedTraits.end())
                {
                    std::snprintf(line, sizeof(line), "player.AddPerk %08X", id);
                    autotest::RunConsoleLine(line);
                }
            g_appliedTraits = want;
            g_have = true;
            g_doneTick = GetTickCount();
            _MESSAGE("Sheet: applied SPECIAL %d %d %d %d %d %d %d, %d tags, %u traits", g_sp[0], g_sp[1], g_sp[2],
                     g_sp[3], g_sp[4], g_sp[5], g_sp[6], TagCount(), static_cast<unsigned>(want.size()));
        }

        // A few frames after tagging: the tag must add 15 to the skill. If the game's command
        // only set the flag, add (or take back) the 15 ourselves.
        void TickTagCheck()
        {
            if (g_tagPhase == 0 || --g_tagCheckFrames > 0)
                return;
            PlayerCharacter* p = *g_thePlayer;
            if (!p)
            {
                g_tagPhase = 0;
        g_tagNext = 0;
                return;
            }
            char line[96];
            if (g_tagPhase == 1)
            {
                // One tag change every few frames: several in the same frame, only the last took.
                if (g_tagNext == 0)
                    for (int i = 0; i < kSkills; ++i)
                    {
                        g_tagChanged[i] = g_tag[i] != g_appliedTag[i];
                        if (g_tagChanged[i])
                            g_tagBefore[i] = p->avOwner.Fn_01(kSkillList[i].avCode);
                    }
                while (g_tagNext < kSkills && !g_tagChanged[g_tagNext])
                    ++g_tagNext;
                if (g_tagNext < kSkills)
                {
                    std::snprintf(line, sizeof(line), "SetPlayerTagSkill %s %d", kSkillList[g_tagNext].av, g_tag[g_tagNext] ? 1 : 0);
                    autotest::RunConsoleLine(line);
                    ++g_tagNext;
                    g_tagCheckFrames = 3;
                    return;
                }
                g_tagNext = 0;
                g_tagPhase = 2;
                g_tagCheckFrames = 5;
                return;
            }
            g_tagPhase = 0;
            for (int i = 0; i < kSkills; ++i)
            {
                if (!g_tagChanged[i])
                    continue;
                const float now = p->avOwner.Fn_01(kSkillList[i].avCode);
                const float want = g_tag[i] ? 15.0f : -15.0f;
                const float got = now - g_tagBefore[i];
                if (std::fabs(got - want) > 3.0f)
                {
                    std::snprintf(line, sizeof(line), "player.ModAV %s %.0f", kSkillList[i].av, want - got);
                    autotest::RunConsoleLine(line);
                }
                _MESSAGE("Sheet: %s %s: %.0f -> %.0f%s", g_tag[i] ? "tagged" : "untagged", kSkillList[i].name,
                         g_tagBefore[i], now, std::fabs(got - want) > 3.0f ? " (bonus added by the sheet)" : "");
                g_appliedTag[i] = g_tag[i];
                g_tagChanged[i] = false;
            }
        }

        void Act(int item)
        {
            if (item >= 10 && item < 10 + kSpecial)
            {
                int& v = g_sp[item - 10];
                if (v > 1) --v;
            }
            else if (item >= 20 && item < 20 + kSpecial)
            {
                int& v = g_sp[item - 20];
                if (v < 10 && PointsLeft() > 0) ++v;
            }
            else if (item >= 30 && item < 30 + kSkills)
            {
                bool& t = g_tag[item - 30];
                if (t || TagCount() < kTagsNeeded) t = !t;
            }
            else if (item >= 50 && item < 50 + kTraits)
            {
                bool& t = g_trait[item - 50];
                if (t || TraitCount() < kTraitsMax) t = !t;
            }
            else if (item == 80)
            {
                for (int& v : g_sp) v = 5;
                for (bool& t : g_tag) t = false;
                for (bool& t : g_trait) t = false;
            }
            else if (item == 81)
            {
                if (PointsLeft() != 0 || TagCount() != kTagsNeeded)
                {
                    Refresh();
                    return;
                }
                Apply();
                Close("done");
                return;
            }
            else
                return;
            Refresh();
            Describe(item);
        }
    }

    bool IsOpen() { return g_open; }

    bool OnClick(float sx, float sy)
    {
        if (!g_open)
            return false;
        const int item = ItemAt(sx, sy);
        _MESSAGE("Sheet: click at %.3f %.3f (sheet %.0f %.0f) -> item %d", sx, sy, sx * SheetWidth(), sy * 960.0f, item);
        Act(item);
        return true;
    }

    // Main loop, whatever the camera: Doc's hand-off and the rescue (the rescue turns the
    // camera off around the Pip-Boy equip and must still finish).
    void Background()
    {
        TickDocHandOff();
    }

    void OnGameLoaded()
    {
        g_open = false;
        g_pendingOpen = false;
        g_controlsHeld = false;
        g_have = false;
        g_tagCheckFrames = 0;
        g_tagPhase = 0;
        g_docSkipped = false;
        g_docRescued = false;
        g_docSkipTick = 0;
        g_docStage = -1;
        g_docNudges = 0;
        g_rescueNext = -1;
        for (int& v : g_sp) v = 5;
        for (int i = 0; i < kSkills; ++i) g_tag[i] = g_appliedTag[i] = false;
        for (bool& t : g_trait) t = false;
        g_appliedTraits.clear();
    }

    void Update()
    {
        TickTagCheck();
        if (!GetConfig().charSheet)
            return;
        if (g_root && HudTile() != g_hudSeen)
        {
            g_root = nullptr;   // HUD rebuilt (load): the panel goes with it
            g_open = false;
            g_controlsHeld = false;
        }
        // The Vit-o-matic opened the game's SPECIAL machine: the sheet replaces it.
        if (MenuTile(kMenuLoveTester) && !g_pendingOpen && !g_open)
        {
            _MESSAGE("Sheet: Vit-o-matic menu opened, replacing it with the character sheet");
            autotest::RunConsoleLine("CloseAllMenus");
            g_pendingOpen = true;
        }
        if (g_pendingOpen && !MenuTile(kMenuLoveTester) && GameplayMode())
        {
            g_pendingOpen = false;
            Open();
        }
        // Later screens of the same character creation (Doc's tag-skill test, the trait form):
        // already chosen on the sheet, so they close straight away. Only during Doc Mitchell's
        // checkup (the Tag! perk later uses the same screen).
        if (g_have && !g_open)
        {
            const bool tagScreen = MenuTile(kMenuTagSkills) != nullptr, traitScreen = MenuTile(kMenuTraitSelect) != nullptr;
            if ((tagScreen || traitScreen) && (DocsCheckupRunning() || GetTickCount() - g_doneTick < 120000))
            {
                if (g_skipLogged++ < 20)
                    _MESSAGE("Sheet: %s screen skipped (chosen on the sheet)", tagScreen ? "tag skill" : "trait");
                autotest::RunConsoleLine("SetTagSkills 0");
                autotest::RunConsoleLine("CloseAllMenus");
            }
        }
        // Doc's checkup: once he has reacted to the Vit-o-matic (VCG01 75 -> 76 -> 79 run back to
        // back), the couch psych test (tag skills) and the trait form only repeat what the sheet
        // already set. Jump to 105: Doc's "that about does it", the walk to the door (110), and
        // the Pip-Boy and gear at the door (115). Waits for the sheet's tags to be in, because
        // Doc's farewell gear depends on IsPlayerTagSkill.
        // Only once Doc's stage-79 line ("take a seat on my couch") has finished and its
        // conversation closed: skipping mid-conversation left Doc stuck "talking", so his farewell
        // SayTo never played, he never walked to the door and would not talk again (test runs 12-17).
        static DWORD s_talkClosed = 0;
        if (camera::InDialogue())
            s_talkClosed = 0;
        else if (!s_talkClosed)
            s_talkClosed = GetTickCount();
        if (!g_open && !g_pendingOpen && !g_docSkipped && g_tagPhase == 0 && DocsCheckupRunning() &&
            s_talkClosed && GetTickCount() - s_talkClosed > 1500)
        {
            const int stage = static_cast<TESQuest*>(LookupFormByID(0x00104C1C))->currentStage;
            if (stage >= 79 && stage < 105)
            {
                g_docSkipped = true;
                g_docSkipTick = GetTickCount();
                _MESSAGE("Sheet: Doc's checkup at stage %d: skipping the couch test and trait form (SetStage VCG01 105)", stage);
                // Doc's "relax for this next test, have a seat" greeting (INFO 00107223) wins while
                // objective 40 ("Sit down on the couch") is not completed: complete it, or he says it
                // forever and the door talk never comes (test 6).
                autotest::RunConsoleLine("SetObjectiveDisplayed VCG01 40 1");
                autotest::RunConsoleLine("SetObjectiveCompleted VCG01 40 1");
                // The psych test's word-association greeting (INFO 0010558F) would otherwise come
                // first at the door, ahead of the farewell that hands back the Pip-Boy (test run
                // 18; Jeremy's "loop about the next test" in test 6). Do what the test would have
                // done: its quest variables, and its greetings marked as said.
                autotest::RunConsoleLine("set VCG01.bBeganTest to 1");
                autotest::RunConsoleLine("set VCG01.bGiveTest to 0");
                for (UInt32 id : { 0x0010558Fu, 0x00107223u })
                    if (TESForm* info = LookupFormByID(id); info && info->typeID == kFormType_TESTopicInfo)
                        reinterpret_cast<std::uint8_t*>(info)[0x22] = 1;   // TESTopicInfo::saidOnce
                autotest::RunConsoleLine("SetStage VCG01 105");
            }
        }
        if (!g_open)
            return;
        float sx, sy;
        Highlight(cursor::GetPos(sx, sy) ? ItemAt(sx, sy) : -1);
    }

    // ---- AutoTest ----
    bool TestOpen()
    {
        Open();
        return g_open;
    }
    void TestSpecial(int i, bool plus) { if (g_open) Act((plus ? 20 : 10) + i); }
    void TestTag(int skill) { if (g_open) Act(30 + skill); }
    void TestTrait(int i) { if (g_open) Act(50 + i); }
    bool TestDone()
    {
        if (!g_open)
            return false;
        Act(81);
        return !g_open;
    }
    int TestTraitCount() { return static_cast<int>(g_traits.size()); }
    void TestLog(const char* when)
    {
        PlayerCharacter* p = *g_thePlayer;
        if (!p)
            return;
        char buf[300];
        int k = std::snprintf(buf, sizeof(buf), "%s: SPECIAL", when);
        for (int i = 0; i < kSpecial; ++i)
            k += std::snprintf(buf + k, sizeof(buf) - k, " %.0f", p->avOwner.Fn_01(kSpecialList[i].avCode));
        k += std::snprintf(buf + k, sizeof(buf) - k, ", skills");
        for (int i = 0; i < kSkills && k < 280; ++i)
            k += std::snprintf(buf + k, sizeof(buf) - k, " %.0f/%.0f", p->avOwner.Fn_01(kSkillList[i].avCode),
                               p->avOwner.Fn_03(kSkillList[i].avCode));
        _MESSAGE("Sheet: %s", buf);
    }
}
