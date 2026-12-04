#include "TravelMap.h"

#include <Windows.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "common/IDebugLog.h"
#include "nvse/GameAPI.h"
#include "nvse/GameForms.h"
#include "nvse/GameObjects.h"
#include "nvse/GameTiles.h"
#include "nvse/GameTypes.h"
#include "nvse/GameUI.h"
#include "nvse/NiPoint.h"

#include "AutoTest.h"
#include "Config.h"
#include "Cursor.h"
#include "IsoCamera.h"
#include "Turns.h"

namespace fnviso::travelmap
{
    namespace
    {
        // Engine (Steam 1.4.0.525).
        constexpr std::uintptr_t kTileReadFile = 0x00A01B00;
        constexpr std::uintptr_t kTileSetFloat = 0x00A012D0;
        constexpr std::uintptr_t kTileSetString = 0x00A01350;
        constexpr std::uintptr_t kBuildMapMarkerList = 0x005882A0;   // TESWorldSpace::BuildMapMarkerList(bool)
        constexpr std::uintptr_t kGetWorldMapData = 0x00586400;      // TESWorldSpace::GetWorldMapData
        constexpr std::uintptr_t kGetWorldMapTexture = 0x00586440;   // TESWorldSpace::GetWorldMapTextureName
        constexpr std::uintptr_t kAdjustMapMarkerCoord = 0x00588E40; // TESWorldSpace::AdjustMapMarkerCoord(NiPoint3&, bool)
        constexpr std::uintptr_t kGetMapMarkerData = 0x00569060;     // TESObjectREFR::GetMapMarkerData
        constexpr std::uintptr_t kIsFastTravelAllowed = 0x0093D660;  // PlayerCharacter (queues the refusal message)
        constexpr std::uintptr_t kTargetLocCtor = 0x00456540;        // PLAYER_TARGET_LOC::PLAYER_TARGET_LOC
        constexpr std::uintptr_t kRequestPositionPlayer = 0x0093BE30;// PlayerCharacter::RequestPositionPlayer
        constexpr std::uintptr_t kWorldMapScale = 0x01075010;        // double, world map page uv scale
        constexpr std::uintptr_t kWorldMapOffset = 0x01075008;       // double, world map page uv offset
        constexpr UInt32 kWastelandNV = 0x000DA726;

        const char* const kPath = "Data\\Menus\\FNVIsometric\\travel_map.xml";
        // Mirrors tools/gen_travel_map.py.
        constexpr int kMarkers = 256, kTrail = 40;
        constexpr float kFrameL = 40.0f, kFrameT = 96.0f, kFrameW = 1200.0f, kFrameH = 760.0f;
        constexpr float kMarkerSize = 10.0f, kHoverRadius = 14.0f;
        constexpr int kRightMouse = 257;

        struct MapData { SInt32 w, h; SInt16 nwX, nwY, seX, seY; };
        struct Marker
        {
            TESObjectREFR* ref;
            float u, v;            // [0,1] on the map image
            float wx, wy;          // world position
            bool travel;           // visited: can fast travel
            char name[64];
        };

        Tile* g_hudSeen = nullptr;
        Tile* g_root = nullptr;
        Tile* g_image = nullptr;
        Tile* g_m[kMarkers] = {};
        Tile* g_trail[kTrail] = {};
        Tile *g_party = nullptr, *g_ring = nullptr, *g_hoverBox = nullptr;
        Tile *g_name = nullptr, *g_info = nullptr, *g_title = nullptr, *g_clock = nullptr;
        bool g_failed = false;
        bool g_open = false;
        bool g_controlsHeld = false;
        bool g_keyWas = false, g_rmbWas = false;
        TESObjectCELL* g_openCell = nullptr;

        TESWorldSpace* g_world = nullptr;
        float g_nwX = 0, g_nwY = 0, g_seX = 1, g_seY = 1;
        float g_imgL = kFrameL, g_imgT = kFrameT, g_imgW = kFrameW, g_imgH = kFrameH;
        std::vector<Marker> g_markers;
        int g_hover = -1;
        bool g_haveParty = false;
        float g_partyU = 0, g_partyV = 0;
        float g_lastExtX = 0, g_lastExtY = 0;
        TESWorldSpace* g_lastExtWorld = nullptr;

        // The walk across the map before the game's fast travel takes over.
        bool g_walking = false;
        int g_dest = -1;
        DWORD g_walkStart = 0, g_walkMs = 0;
        float g_fromU = 0, g_fromV = 0;
        float g_travelHours = 0;

        void SetF(Tile* t, UInt32 id, float v)
        {
            using Fn = void(__thiscall*)(Tile*, UInt32, float, bool);
            if (t) reinterpret_cast<Fn>(kTileSetFloat)(t, id, v, true);
        }
        void SetS(Tile* t, UInt32 id, const char* s)
        {
            using Fn = void(__thiscall*)(Tile*, UInt32, const char*, bool);
            if (t) reinterpret_cast<Fn>(kTileSetString)(t, id, s, true);
        }
        void Text(Tile* t, const char* s) { SetS(t, Tile::kTileValue_string, s && *s ? s : " "); }
        void Place(Tile* t, float x, float y)
        {
            SetF(t, Tile::kTileValue_x, x);
            SetF(t, Tile::kTileValue_y, y);
        }
        Tile* HudTile()
        {
            TileMenu*** arr = reinterpret_cast<TileMenu***>(0x011F350C);
            return *arr ? (*arr)[kMenuType_HUDMain - kMenuType_Min] : nullptr;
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
            g_root = hud->GetChild("FNVIsoMap");
            if (!g_root)
                g_root = ReadFile(hud, kPath);
            if (!g_root)
            {
                g_failed = true;
                _MESSAGE("Map: could not load %s", kPath);
                return false;
            }
            char name[24];
            for (int i = 0; i < kMarkers; ++i)
            {
                std::snprintf(name, sizeof(name), "FNVIsoMapM%d", i);
                g_m[i] = g_root->GetChild(name);
            }
            for (int i = 0; i < kTrail; ++i)
            {
                std::snprintf(name, sizeof(name), "FNVIsoMapTrail%d", i);
                g_trail[i] = g_root->GetChild(name);
            }
            g_image = g_root->GetChild("FNVIsoMapImage");
            g_party = g_root->GetChild("FNVIsoMapParty");
            g_ring = g_root->GetChild("FNVIsoMapPartyRing");
            g_hoverBox = g_root->GetChild("FNVIsoMapHover");
            g_name = g_root->GetChild("FNVIsoMapName");
            g_info = g_root->GetChild("FNVIsoMapInfo");
            g_title = g_root->GetChild("FNVIsoMapTitle");
            g_clock = g_root->GetChild("FNVIsoMapClock");
            _MESSAGE("Map: panel loaded (image %p, marker0 %p)", static_cast<void*>(g_image),
                     static_cast<void*>(g_m[0]));
            return true;
        }

        // Movement and the game's aim (right mouse) are off while the map is up.
        void HoldControls(bool hold)
        {
            if (hold == g_controlsHeld)
                return;
            g_controlsHeld = hold;
            if (hold)
            {
                autotest::RunConsoleLine("DisablePlayerControls 1 0 0 0 0 0 0");
                autotest::RunConsoleLine("DisableKey 257");
            }
            else if (!turns::InCombat())   // combat owns the controls (and right mouse) once it starts
            {
                autotest::RunConsoleLine("EnablePlayerControls");
                autotest::RunConsoleLine("EnableKey 257");
            }
        }

        TESWorldSpace* RootWorld(TESWorldSpace* w)
        {
            for (int guard = 0; w && w->parent && guard < 8; ++guard)
                w = w->parent;
            return w;
        }
        TESWorldSpace* PlayerWorld()
        {
            PlayerCharacter* p = *g_thePlayer;
            TESObjectCELL* c = p ? p->parentCell : nullptr;
            return c ? c->worldSpace : nullptr;
        }

        // World position -> [0,1] on the map image, as MapMenu::WorldToMapCoord does for the
        // world map page.
        void WorldToUV(float x, float y, float& u, float& v)
        {
            NiPoint3 pt;
            pt.x = x;
            pt.y = y;
            pt.z = 0.0f;
            using AdjFn = void(__thiscall*)(TESWorldSpace*, NiPoint3*, bool);
            if (g_world)
                reinterpret_cast<AdjFn>(kAdjustMapMarkerCoord)(g_world, &pt, false);
            u = (pt.x - g_nwX) / (g_seX - g_nwX);
            v = (pt.y - g_nwY) / (g_seY - g_nwY);
            const double scale = *reinterpret_cast<const double*>(kWorldMapScale);
            const double offset = *reinterpret_cast<const double*>(kWorldMapOffset);
            u = static_cast<float>(u * scale + offset);
            v = static_cast<float>(v * scale + offset);
        }
        float HudX(float u) { return g_imgL + u * g_imgW; }
        float HudY(float v) { return g_imgT + v * g_imgH; }

        struct RefNode { TESObjectREFR* ref; RefNode* next; };

        void FreeList(RefNode* head)
        {
            RefNode* n = head ? head->next : nullptr;
            while (n)
            {
                RefNode* next = n->next;
                FormHeap_Free(n);
                n = next;
            }
            if (head)
                FormHeap_Free(head);
        }

        bool LoadWorld(TESWorldSpace* world)
        {
            using DataFn = MapData*(__thiscall*)(TESWorldSpace*);
            using TexFn = const char*(__thiscall*)(TESWorldSpace*);
            MapData* md = reinterpret_cast<DataFn>(kGetWorldMapData)(world);
            if (!md || !md->w || !md->h)
            {
                _MESSAGE("Map: world %08X has no world map data", world->refID);
                return false;
            }
            g_world = world;
            g_nwX = static_cast<float>(md->nwX * 4096);
            g_nwY = static_cast<float>(md->nwY * 4096 + 4096);
            g_seX = static_cast<float>(md->seX * 4096 + 4096);
            g_seY = static_cast<float>(md->seY * 4096);
            const float s = (std::min)(kFrameW / md->w, kFrameH / md->h);
            g_imgW = md->w * s;
            g_imgH = md->h * s;
            g_imgL = kFrameL + (kFrameW - g_imgW) * 0.5f;
            g_imgT = kFrameT + (kFrameH - g_imgH) * 0.5f;
            const char* tex = reinterpret_cast<TexFn>(kGetWorldMapTexture)(world);
            SetS(g_image, Tile::kTileValue_filename, tex && *tex ? tex : "interface\\shared\\solid.dds");
            Place(g_image, g_imgL, g_imgT);
            SetF(g_image, Tile::kTileValue_width, g_imgW);
            SetF(g_image, Tile::kTileValue_height, g_imgH);
            SetF(g_image, Tile::kTileValue_alpha, tex && *tex ? 255.0f : 40.0f);
            _MESSAGE("Map: world %08X \"%s\" map %dx%d cells NW(%d,%d) SE(%d,%d) texture \"%s\" uv scale %.3f offset %.3f",
                     world->refID, world->fullName.name.m_data ? world->fullName.name.m_data : "", md->w, md->h,
                     md->nwX, md->nwY, md->seX, md->seY, tex ? tex : "(none)",
                     *reinterpret_cast<const double*>(kWorldMapScale), *reinterpret_cast<const double*>(kWorldMapOffset));
            return true;
        }

        void CollectMarkers()
        {
            g_markers.clear();
            using ListFn = RefNode*(__thiscall*)(TESWorldSpace*, bool);
            using MdFn = ExtraMapMarker::MarkerData*(__thiscall*)(TESObjectREFR*);
            RefNode* list = reinterpret_cast<ListFn>(kBuildMapMarkerList)(g_world, false);
            int seen = 0;
            for (RefNode* n = list; n && n->ref; n = n->next)
            {
                ++seen;
                TESObjectREFR* ref = n->ref;
                if (ref->flags & 0x800)   // disabled
                    continue;
                TESObjectCELL* cell = ref->parentCell;
                if (!cell || RootWorld(cell->worldSpace) != g_world)
                    continue;
                ExtraMapMarker::MarkerData* md = reinterpret_cast<MdFn>(kGetMapMarkerData)(ref);
                if (!md || !(md->flags & ExtraMapMarker::kFlag_Visible))
                    continue;
                if (static_cast<int>(g_markers.size()) >= kMarkers)
                    break;
                Marker m = {};
                m.ref = ref;
                m.wx = ref->posX;
                m.wy = ref->posY;
                WorldToUV(m.wx, m.wy, m.u, m.v);
                m.travel = (md->flags & ExtraMapMarker::kFlag_CanTravel) != 0;
                const char* nm = md->fullName.name.m_data;
                std::snprintf(m.name, sizeof(m.name), "%s", nm && *nm ? nm : "Unknown location");
                g_markers.push_back(m);
            }
            FreeList(list);
            int travel = 0;
            for (const Marker& m : g_markers)
                travel += m.travel ? 1 : 0;
            _MESSAGE("Map: %d markers in the world, %d discovered, %d travelable", seen,
                     static_cast<int>(g_markers.size()), travel);
        }

        void ShowMarkers()
        {
            for (int i = 0; i < kMarkers; ++i)
            {
                if (i >= static_cast<int>(g_markers.size()))
                {
                    SetF(g_m[i], Tile::kTileValue_alpha, 0.0f);
                    continue;
                }
                const Marker& m = g_markers[i];
                const bool inside = m.u >= 0.0f && m.u <= 1.0f && m.v >= 0.0f && m.v <= 1.0f;
                Place(g_m[i], HudX(m.u) - kMarkerSize * 0.5f, HudY(m.v) - kMarkerSize * 0.5f);
                SetF(g_m[i], Tile::kTileValue_alpha, !inside ? 0.0f : m.travel ? 255.0f : 110.0f);
            }
        }

        void PlaceParty(float u, float v)
        {
            Place(g_party, HudX(u) - 7.0f, HudY(v) - 7.0f);
            Place(g_ring, HudX(u) - 10.0f, HudY(v) - 10.0f);
        }

        // Rough walking time from the straight-line distance, the way FastTravel scales it
        // (distance / speed, game hours at the current timescale). The game computes the real one.
        float EstimateHours(float wx0, float wy0, float wx1, float wy1)
        {
            const float d = std::sqrt((wx1 - wx0) * (wx1 - wx0) + (wy1 - wy0) * (wy1 - wy0));
            float timescale = 30.0f;
            if (TESForm* f = LookupFormByID(0x3A))   // TimeScale global
                if (f->typeID == kFormType_TESGlobal)
                    timescale = static_cast<TESGlobal*>(f)->data;
            const float speed = 220.0f;   // a little under the run speed, roads are not straight
            return d / speed / 3600.0f * timescale;
        }

        void Describe(int i)
        {
            char line[160];
            if (i < 0)
            {
                Text(g_name, " ");
                SetF(g_hoverBox, Tile::kTileValue_alpha, 0.0f);
                std::snprintf(line, sizeof(line), "%d locations discovered. Click one you have visited to travel.",
                              static_cast<int>(g_markers.size()));
                Text(g_info, line);
                return;
            }
            const Marker& m = g_markers[i];
            Text(g_name, m.name);
            const float x = HudX(m.u), y = HudY(m.v);
            Place(g_name, (std::min)(x + 12.0f, 1100.0f), y - 30.0f);
            Place(g_hoverBox, x - 9.0f, y - 9.0f);
            SetF(g_hoverBox, Tile::kTileValue_alpha, 120.0f);
            if (!m.travel)
                std::snprintf(line, sizeof(line), "%s: not visited yet", m.name);
            else if (g_haveParty)
            {
                const float h = EstimateHours(g_lastExtX, g_lastExtY, m.wx, m.wy);
                if (h < 1.0f)
                    std::snprintf(line, sizeof(line), "%s: under an hour away", m.name);
                else
                    std::snprintf(line, sizeof(line), "%s: about %.0f hours away", m.name, h);
            }
            else
                std::snprintf(line, sizeof(line), "%s", m.name);
            Text(g_info, line);
        }

        int MarkerAt(float sx, float sy)
        {
            const float hx = sx * 1280.0f, hy = sy * 960.0f;
            int best = -1;
            float bestD = kHoverRadius * kHoverRadius;
            for (int i = 0; i < static_cast<int>(g_markers.size()); ++i)
            {
                const float dx = HudX(g_markers[i].u) - hx, dy = HudY(g_markers[i].v) - hy;
                const float d = dx * dx + dy * dy;
                if (d <= bestD)
                {
                    bestD = d;
                    best = i;
                }
            }
            return best;
        }

        void Hover(int i)
        {
            if (i == g_hover)
                return;
            g_hover = i;
            Describe(i);
        }

        void SetClock()
        {
            float hour = 0.0f, days = 0.0f;
            if (TESForm* f = LookupFormByID(0x38))   // GameHour
                if (f->typeID == kFormType_TESGlobal)
                    hour = static_cast<TESGlobal*>(f)->data;
            if (TESForm* f = LookupFormByID(0x39))   // GameDaysPassed
                if (f->typeID == kFormType_TESGlobal)
                    days = static_cast<TESGlobal*>(f)->data;
            hour += g_travelHours;
            const int day = static_cast<int>(days + g_travelHours / 24.0f) + 1;
            const float h = std::fmod(hour, 24.0f);
            char line[64];
            std::snprintf(line, sizeof(line), "Day %d   %02d:%02d", day, static_cast<int>(h),
                          static_cast<int>((h - std::floor(h)) * 60.0f));
            Text(g_clock, line);
        }

        void StartTravel(int i)
        {
            const Marker& m = g_markers[i];
            PlayerCharacter* p = *g_thePlayer;
            using AllowedFn = bool(__thiscall*)(PlayerCharacter*);
            if (!p || !reinterpret_cast<AllowedFn>(kIsFastTravelAllowed)(p))
            {
                _MESSAGE("Map: fast travel to \"%s\" refused by the game", m.name);
                Text(g_info, "You can't travel right now.");
                return;
            }
            g_dest = i;
            g_walking = true;
            g_walkStart = GetTickCount();
            g_fromU = g_haveParty ? g_partyU : m.u;
            g_fromV = g_haveParty ? g_partyV : m.v;
            const float du = m.u - g_fromU, dv = m.v - g_fromV;
            const float dist = std::sqrt(du * du + dv * dv);
            g_walkMs = static_cast<DWORD>((std::max)(800.0f, (std::min)(3200.0f, 700.0f + dist * 4500.0f)));
            const float hours = g_haveParty ? EstimateHours(g_lastExtX, g_lastExtY, m.wx, m.wy) : 0.0f;
            _MESSAGE("Map: travelling to \"%s\" (%08X), walk %u ms on the map, about %.1f game hours",
                     m.name, m.ref->refID, static_cast<unsigned>(g_walkMs), hours);
            char line[120];
            std::snprintf(line, sizeof(line), "Travelling to %s...", m.name);
            Text(g_info, line);
            Text(g_name, " ");
            SetF(g_hoverBox, Tile::kTileValue_alpha, 0.0f);
            for (int t = 0; t < kTrail; ++t)
                SetF(g_trail[t], Tile::kTileValue_alpha, 0.0f);
        }

        void FinishTravel()
        {
            g_walking = false;
            if (g_dest < 0 || g_dest >= static_cast<int>(g_markers.size()))
                return;
            TESObjectREFR* ref = g_markers[g_dest].ref;
            PlayerCharacter* p = *g_thePlayer;
            Close("arrived on the map");
            if (!p || !ref)
                return;
            // What MapMenu::StartFastTravel does: a target location naming the marker, which
            // the player's position request turns into PlayerCharacter::FastTravel.
            void* loc = FormHeap_Allocate(0x34);
            if (!loc)
                return;
            using CtorFn = void*(__thiscall*)(void*);
            reinterpret_cast<CtorFn>(kTargetLocCtor)(loc);
            *reinterpret_cast<TESObjectREFR**>(static_cast<char*>(loc) + 0x30) = ref;
            using ReqFn = void(__thiscall*)(PlayerCharacter*, void*);
            reinterpret_cast<ReqFn>(kRequestPositionPlayer)(p, loc);
            _MESSAGE("Map: fast travel requested to %08X", ref->refID);
        }

        void UpdateWalk()
        {
            const DWORD el = GetTickCount() - g_walkStart;
            const float t = (std::min)(1.0f, static_cast<float>(el) / static_cast<float>(g_walkMs));
            const Marker& m = g_markers[g_dest];
            const float u = g_fromU + (m.u - g_fromU) * t, v = g_fromV + (m.v - g_fromV) * t;
            PlaceParty(u, v);
            SetF(g_party, Tile::kTileValue_alpha, 255.0f);
            SetF(g_ring, Tile::kTileValue_alpha, 200.0f);
            // Trail of dots behind the marker, Fallout style.
            for (int i = 0; i < kTrail; ++i)
            {
                const float f = (i + 0.5f) / kTrail;
                if (f > t)
                {
                    SetF(g_trail[i], Tile::kTileValue_alpha, 0.0f);
                    continue;
                }
                Place(g_trail[i], HudX(g_fromU + (m.u - g_fromU) * f) - 2.5f, HudY(g_fromV + (m.v - g_fromV) * f) - 2.5f);
                SetF(g_trail[i], Tile::kTileValue_alpha, 200.0f);
            }
            g_travelHours = t * (g_haveParty ? EstimateHours(g_lastExtX, g_lastExtY, m.wx, m.wy) : 0.0f);
            SetClock();
            if (t >= 1.0f)
                FinishTravel();
        }

        void TrackExterior()
        {
            PlayerCharacter* p = *g_thePlayer;
            TESWorldSpace* w = PlayerWorld();
            if (p && w)
            {
                g_lastExtWorld = RootWorld(w);
                g_lastExtX = p->posX;
                g_lastExtY = p->posY;
            }
        }
    }

    bool IsOpen() { return g_open; }
    bool Walking() { return g_walking; }

    bool Open()
    {
        PlayerCharacter* p = *g_thePlayer;
        if (!p || turns::InCombat() || camera::InDialogue())
        {
            _MESSAGE("Map: can't open now");
            return false;
        }
        if (!Ensure())
            return false;
        TESWorldSpace* world = RootWorld(PlayerWorld());
        if (!world)
            world = g_lastExtWorld;
        if (!world)
        {
            TESForm* f = LookupFormByID(kWastelandNV);
            world = f && f->typeID == kFormType_TESWorldSpace ? static_cast<TESWorldSpace*>(f) : nullptr;
        }
        if (!world || !LoadWorld(world))
            return false;
        CollectMarkers();
        ShowMarkers();
        g_haveParty = g_lastExtWorld == world;
        if (g_haveParty)
        {
            WorldToUV(g_lastExtX, g_lastExtY, g_partyU, g_partyV);
            PlaceParty(g_partyU, g_partyV);
            _MESSAGE("Map: party at (%.0f, %.0f) -> uv (%.3f, %.3f)", g_lastExtX, g_lastExtY, g_partyU, g_partyV);
        }
        SetF(g_party, Tile::kTileValue_alpha, g_haveParty ? 255.0f : 0.0f);
        SetF(g_ring, Tile::kTileValue_alpha, g_haveParty ? 200.0f : 0.0f);
        for (int t = 0; t < kTrail; ++t)
            SetF(g_trail[t], Tile::kTileValue_alpha, 0.0f);
        const char* wn = world->fullName.name.m_data;
        char title[96];
        std::snprintf(title, sizeof(title), "TRAVEL MAP: %s", wn && *wn ? wn : "WASTELAND");
        for (char* c = title; *c; ++c)
            *c = static_cast<char>(std::toupper(static_cast<unsigned char>(*c)));
        Text(g_title, title);
        g_travelHours = 0.0f;
        SetClock();
        g_hover = -2;
        Hover(-1);
        g_walking = false;
        g_dest = -1;
        SetF(g_root, Tile::kTileValue_visible, 1.0f);
        g_open = true;
        g_openCell = p->parentCell;
        HoldControls(true);
        _MESSAGE("Map: open");
        return true;
    }

    void Close(const char* why)
    {
        if (!g_open)
            return;
        g_open = false;
        g_walking = false;
        if (g_root && HudTile() == g_hudSeen)
            SetF(g_root, Tile::kTileValue_visible, 0.0f);
        HoldControls(false);
        _MESSAGE("Map: closed (%s)", why);
    }

    void Release()
    {
        Close("iso view off");
    }

    bool OnClick(float sx, float sy)
    {
        if (!g_open)
            return false;
        if (g_walking)
            return true;
        const int i = MarkerAt(sx, sy);
        if (i < 0)
            return true;
        if (!g_markers[i].travel)
        {
            _MESSAGE("Map: \"%s\" is not visited yet", g_markers[i].name);
            return true;
        }
        StartTravel(i);
        return true;
    }

    void Update()
    {
        TrackExterior();
        if (!GetConfig().travelMap)
            return;
        const bool focus = GetForegroundWindow() != nullptr;
        const bool key = focus && (GetAsyncKeyState(GetConfig().keyTravelMap) & 0x8000) != 0;
        const bool rmb = focus && (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
        if (g_open && (turns::InCombat() || camera::InDialogue()))
            Close("combat or dialogue");
        if (key && !g_keyWas && !g_walking)
        {
            if (g_open)
                Close("map key");
            else
                Open();
        }
        else if (rmb && !g_rmbWas && g_open && !g_walking)
            Close("right-click");
        g_keyWas = key;
        g_rmbWas = rmb;
        if (!g_open)
            return;
        if (HudTile() != g_hudSeen)
        {
            Close("HUD reloaded");
            return;
        }
        PlayerCharacter* p = *g_thePlayer;
        if (!g_walking && p && p->parentCell != g_openCell)
        {
            Close("player changed cell");
            return;
        }
        if (g_walking)
        {
            UpdateWalk();
            return;
        }
        float sx, sy;
        Hover(cursor::GetPos(sx, sy) ? MarkerAt(sx, sy) : -1);
    }

    int TestPickDestination()
    {
        int best = -1;
        float bestD = 0.0f;
        for (int i = 0; i < static_cast<int>(g_markers.size()); ++i)
        {
            const Marker& m = g_markers[i];
            if (!m.travel || m.u < 0.02f || m.u > 0.98f || m.v < 0.02f || m.v > 0.98f)
                continue;
            const float d = std::sqrt((m.wx - g_lastExtX) * (m.wx - g_lastExtX) + (m.wy - g_lastExtY) * (m.wy - g_lastExtY));
            // The nearest visited location that is clearly somewhere else.
            if (d > 8000.0f && (best < 0 || d < bestD))
            {
                best = i;
                bestD = d;
            }
        }
        return best;
    }

    bool TestMarkerScreenPos(int i, float& sx, float& sy)
    {
        if (i < 0 || i >= static_cast<int>(g_markers.size()))
            return false;
        sx = HudX(g_markers[i].u) / 1280.0f;
        sy = HudY(g_markers[i].v) / 960.0f;
        return true;
    }

    const char* TestMarkerName(int i)
    {
        return i >= 0 && i < static_cast<int>(g_markers.size()) ? g_markers[i].name : "";
    }
}
