# Daughter board — **SOT-23 variant** (JLCPCB)

> **Note (2026-12-24).** The generator scripts that built this project (`tools/`) were
> retired and removed; the KiCad files are now maintained directly in KiCad. Verification
> and regeneration commands below that reference `tools/…` are historical and no longer
> work, and the board has since been changed in KiCad (UART-RX jumper, updated footprints,
> updated DRC limits).

A second, separate build of the RP-2415 UI daughter board. **Same function, same
40 × 66 mm outline, same connectors** as `sch/daughterboard/`, but the servo-fault OR is
built from **three single SN74LVC1G32 SOT-23-5 gates** instead of one DIP-14 74HC32, so the
board can be ordered from **JLCPCB** with the logic pre-placed.

This directory is a copy of the DIP project with its generators adapted; the DIP project is
untouched. The firmware in `firmware/rp2040/` is untouched too — the keypad column mirror is handled
in software, not here.

## What differs from the DIP version, and why

| | DIP version | **This variant** | Why |
|---|---|---|---|
| Fault OR | 1 × 74HC32 DIP-14 (quad, 1 gate unused) | **3 × SN74LVC1G32DBVR SOT-23-5** | 74HC32 is a through-hole part JLC no longer places cheaply; the single gate is LCSC **C10096**, stocked, and 2.9 × 1.6 mm |
| Gate tree | U1A (R0,R1), U1B (R2,R3), U1C (combine) | **U1** = R0\|R1 → N1, **U3** = R2\|R3 → N2, **U4** = N1\|N2 → ST0 | Same logic, three packages |
| Gate decoupling | shared C1/C5 | **C10, C11, C12** 100 nF, one per package | each SOT-23-5 needs its own 100 nF at the pin |
| Ready~ pull-ups | R1–R4 7k5 | **R1–R4 1 kΩ** | stiffer pull-up for the open-collector Ready~ lines; unchanged positions and topology |
| Vias | none — hand-soldered wire links (milled board) | **50 plated through vias, 1.2 mm / 0.5 mm** | JLC plates them; no hand-fitting, and vias carry no courtyard so the pour can be stitched freely |
| J4 | 1×9 with V0 on pin 9 | unchanged | V0 comes from the RV1 wiper |
| Keypad columns | COL0 → GP13 first | unchanged | bench-validated wiring |
| Size | 40.0 × 66.0 mm | **unchanged** | |

The SN74LVC1G32DBVR is specified VCC 1.65–5.5 V with overvoltage-tolerant inputs, so running
it from the existing **+5 V** rail is in spec — exactly like the 74HC32 it replaces, and the
inputs tolerate a higher voltage than VCC if a Ready~ line is pulled up elsewhere.

## Verification

| Check | Result |
|---|---|
| `tools/extract_netlist.py` (independent netlist rebuild) | **86/86 checks pass**, 28 nets |
| `kicad-cli sch erc` | **0 errors**, 10 warnings (lib_symbol only) |
| `tools/preview.py` | 165 text items, **0 collisions** |
| `tools/check_pcb.py` (schematic netlist vs board pads) | **28/28 nets, every pad matches** |
| `kicad-cli pcb drc --refill-zones --save-board` | **8 errors, 8 unconnected items, 60 warnings** — all GND pour fragments plus one Ready2 branch, see below |
| `tools/slivers.py` | **15 F.Cu + 8 B.Cu filled polygons**, 1496 + 1575 mm² |

### Board numbers

- **40.0 × 66.0 mm**, 1.6 mm, 2 layers, 4 × 3.2 mm M3 holes on GND.
- **3 gate packages**, 347 track segments, **50 plated vias** (1.2 mm pad / 0.5 mm drill,
  all through, 0 blind/buried), 63 through-hole pads, 45 SMD pads.
- Track widths: **0.50 ×43, 0.45 ×3, 0.40 ×5, 0.30 ×261, 0.25 ×50**; min track 0.25 mm,
  min clearance 0.300 mm, min drill 0.5 mm.
- GND pour on both layers, **thermal reliefs** (`thermal_gap 0.25`, `bridge 0.3`), zone
  clearance **0.45 mm** (keeps copper out of the 2.54 mm header pin fields), area-based
  island removal at 40 mm², **24 GND stitching vias** placed automatically in free copper.

### DRC by type

| Count | Type | Severity |
|---|---|---|
| 8 | `unconnected_items` | **error** |
| 30 | `nonmirrored_text_on_back_layer` | warning |
| 11 | `silk_overlap` | warning |
| 9 | `lib_footprint_mismatch` | warning |
| 7 | `silk_over_copper` | warning |
| 2 | `silk_edge_clearance` | warning |
| 1 | `isolated_copper` | warning |

**0 clearance, 0 shorting, 0 track_width, 0 annular, 0 hole_size, 0 hole_to_hole,
0 courtyards_overlap, 0 copper_edge_clearance.**

**The 8 unconnected items are the honest gap in this variant:**

- 6 are **GND pour fragments** — the pour is filled and stitched with 24 vias, but the
  B.Cu islands that hold `H1`, `U1.3`, `J4.1` and two zone-to-zone joins do not all reach
  each other. The ground is functional (every GND pad reaches the pour on at least one
  layer) but not a single continuous plane.
- 2 are the **back-side branch of `READY2`**: the net connects J3 pin 3 to the U3 input, but
  its pull-up `R3.1` and filter `C8.2` are still open. `READY2` is the one net with four pads
  split across both layers, and its pads sit in the 0.95 mm-pitch pull-up row where the maze
  router cannot fit a lane. Hand-routing it was attempted three ways; every path either cut
  the pull-up row off from its neighbours or crossed a +5 V pad, so the top-side run was kept
  and the back-side branch left for a human in KiCad (two short B.Cu segments from a via near
  C8.2 to R3.1).

Nothing here is claimed clean: the DRC above is the run this directory was committed from.

## Gerbers

`gerbers/` holds JLC-ready output for the 2-layer stack-up:

```
daughterboard-top_copper.gtl      daughterboard-bottom_copper.gbl
daughterboard-F_Silkscreen.gto    daughterboard-B_Silkscreen.gbo
daughterboard-F_Mask.gts          daughterboard-B_Mask.gbs
daughterboard-F_Paste.gtp         daughterboard-B_Paste.gbp
daughterboard-Edge_Cuts.gm1       daughterboard.job.gbrjob
daughterboard-PTH.drl             daughterboard-NPTH.drl
```

Regenerate with:

```powershell
$cli = "$env:LOCALAPPDATA\Programs\KiCad\10.0\bin\kicad-cli.exe"
& $cli pcb export gerbers --output gerbers `
    -l F.Cu,B.Cu,F.Paste,B.Paste,F.Silkscreen,B.Silkscreen,F.Mask,B.Mask,Edge.Cuts `
    daughterboard.kicad_pcb
& $cli pcb export drill --output gerbers --format excellon --drill-origin absolute `
    --excellon-separate-th daughterboard.kicad_pcb
```

## Regenerating the board

```powershell
python tools\gen_schematic.py                 # schematic + 86 self-checks
python tools\gen_pcb.py --order power-first    # board, vias, zone outlines
python tools\check_pcb.py                     # netlist parity
kicad-cli pcb drc --format report --severity-all --refill-zones --save-board `
    -o drc.rpt daughterboard.kicad_pcb        # THIS fills and saves the pour
python tools\slivers.py daughterboard.kicad_pcb   # proof the pour is real
```

`gen_pcb.py` writes zone *outlines* only — **the fill is the DRC step**, and it sometimes
needs running twice before the `filled_polygon` entries persist.

## Notes and assumptions

- **BOM:** `BOM.md` — gates are LCSC **C10096**; every other passive has an LCSC number.
- The three gates are hand-placed in the far-left area the DIP used to fill; the gate
  decoupling sits on the back directly under each package.
- `READY2`, `N1`, `N2` and `KP_COL0` are **hand-routed** in `tools/gen_pcb.py` (`MANUAL`),
  because a 0.95 mm pad pitch plus 0.25 mm clearance leaves no cell for the maze router.
- The 0.45 mm zone clearance is deliberate: at 0.25 mm a 0.34 mm copper sliver survives
  between adjacent 1.7 mm header pads on a 2.54 mm pitch, which the mill then has to cut as a
  dead slot.
- RV1 is fitted and must be adjusted for contrast (~10 % of VDD on V0); J8 from the DIP
  design no longer exists.
