# FNV Isometric

A mod that turns Fallout: New Vegas into an isometric, turn-based CRPG: an FO1/FO2-style camera and interface,
turn-based combat with Action Points, and talking-head dialogue.

- **Design and milestone plan:** [Technical design (Claude Doc)](https://claude.ai/artifact/QPqs4e5uTWkZS34N189RBY),
  summarized in [docs/DESIGN.md](docs/DESIGN.md).
- **Game build:** Steam Fallout: New Vegas **1.4.0.525** only. Engine addresses come from the
  [fnv_decomp](https://github.com/momusdigital/fnv_decomp) project, and the plugin refuses to load on any other build.
- **No game files** are in this repository, and none ever should be.

## Layout

| Path | What it holds |
| --- | --- |
| `plugin/` | The xNVSE plugin (C++): camera, turns, picking, talking heads, HUD widgets |
| `plugin/src/Addresses.h` | Engine function addresses from the decomp, with the source file for each |
| `esp/` | The ESP's GECK scripts, kept as text so they can be reviewed |
| `ui/menus/` | Replacement UI XML (FO1/FO2-style screens), loaded through UIO |
| `tools/` | Setup and build scripts for the Windows PC |
| `docs/` | Design notes |

## Building (Windows)

You need Visual Studio with **Desktop development with C++** and Git.

```powershell
powershell -ExecutionPolicy Bypass -File tools\setup.ps1    # once: fetch the pinned xNVSE sources into extern\
powershell -ExecutionPolicy Bypass -File tools\build.ps1    # build Release and deploy into MO2
# With Visual Studio 2022 instead of 2026:
powershell -ExecutionPolicy Bypass -File tools\build.ps1 -Toolset v143
```

The build copies `FNVIsometric.dll` to `E:\MO2 Isometric Fallout New Vegas\mods\FNV Isometric\NVSE\Plugins\`.
Enable **FNV Isometric** in MO2's left pane. To deploy somewhere else, pass `/p:FNVIsoModDir=<folder>\`.

## Controls (isometric view)

| Key | Action |
| --- | --- |
| F10 | Isometric view on or off |
| [ and ] | Rotate the view 45 degrees |
| = and -, mouse wheel | Zoom in and out |
| W A S D | Move up, left, down and right on screen (works alongside click-to-move) |
| Left click | Move, talk, open, pick up; attack in combat |
| Space, or END TURN on the bar | End your turn in combat |
| V or right-click (combat, your turn) | Aimed shot panel: pick a body part |
| M | Travel map: click a visited location to travel there along the roads, no loading screen |

All keys and camera values are in `NVSE\Plugins\FNVIsometric.ini`.

## Unattended testing

With `[AutoTest] bEnabled=1` in the ini, the plugin loads the named save, steps the camera through rotate, zoom and
off, saves a screenshot after each step, logs the results to `FNVIsometric.log` and quits without saving. It needs
`bAllowScreenShot=1` in Fallout.ini and anti-aliasing off, and it runs fine with the monitor off when the game is
windowed.

## Runtime requirements

- xNVSE 6.4.9 or newer
- Later milestones: JIP LN NVSE, JohnnyGuitar NVSE, UIO

## Road map

The phases (proof of concept, UI makeover, stable mechanics, quest compatibility, polish, TTW, quest-mod patches, patches on request) are in [docs/ROADMAP.md](docs/ROADMAP.md). The milestones below are the building blocks of phases 1 and 2.

## Milestones

| | Milestone | Status |
| --- | --- | --- |
| M0 | Toolchain: the plugin loads and prints its version in the console | Done |
| M1 | Isometric camera, cursor, click-to-move, roof hiding | Done (0.6.x): picking, hover/click, click-to-move (no pathfinding yet), roof and occluder cutting |
| M2 | Turn-based prototype (go or no-go gate) | GO (0.7.5): per-actor freeze, turn order by Sequence, moving costs AP |
| M3 | Full turn-based combat | Done (0.11.6): click-to-attack (melee and ranged), VATS AP costs, Fallout-style hit roll for ranged and melee (a lost melee roll swings at nothing), hover odds, AP-driven NPC turns, HUD AP meter, turn-order panel, weapon stays drawn between turns. Navmesh pathfinding across navmesh pieces and exterior cell borders |
| M4 | Talking-head dialogue | Done (0.10.13): conversations hand the camera to the game's lip-synced close-up, framed Fallout-style (black surround, amber border, name under the head, replies and topics below) |
| M5 | FO1/FO2-style interface | In progress (0.12.8): bottom bar with combat message log, HP, AP pips, weapon and attack cost, PIP-BOY / END TURN / WAIT buttons; replaces the vanilla HP/AP gauges in the iso view |
| M6 | Fallout-style world travel map (overworld, discovered locations only) | In progress (0.15.x): full-screen travel map of discovered locations; journeys ride the road network under the map with no loading screen (road network and approach from Immersive Travel). Fog of war next |
| M7 | Seamless-feeling interiors (animated doors, minimal load fade) | Planned |
| M8 | Beta | Not started |

## Opcode range

Before any release, an opcode range for script commands must be requested from the xNVSE team
([NVSE Opcode Base](https://geckwiki.com/index.php?title=NVSE_Opcode_Base)). M0 registers no commands.
