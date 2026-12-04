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

## Runtime requirements

- xNVSE 6.4.9 or newer
- Later milestones: JIP LN NVSE, JohnnyGuitar NVSE, UIO

## Milestones

| | Milestone | Status |
| --- | --- | --- |
| M0 | Toolchain: the plugin loads and prints its version in the console | In progress |
| M1 | Isometric camera, cursor, click-to-move, roof hiding | Not started |
| M2 | Turn-based prototype (go or no-go gate) | Not started |
| M3 | Full turn-based combat | Not started |
| M4 | Talking-head dialogue | Not started |
| M5 | FO1/FO2-style interface | Not started |
| M6 | Beta | Not started |

## Opcode range

Before any release, an opcode range for script commands must be requested from the xNVSE team
([NVSE Opcode Base](https://geckwiki.com/index.php?title=NVSE_Opcode_Base)). M0 registers no commands.
