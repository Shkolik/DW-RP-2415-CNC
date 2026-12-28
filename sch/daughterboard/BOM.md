# Bill of materials — `daughterboard_sot23`

Variant of the RP-2415 UI daughter board built for **JLCPCB** assembly. Same function and
same 40 × 66 mm outline as `sch/daughterboard/`; the only electrical difference is that the
fault OR is three single SOT-23-5 gates instead of one DIP-14 74HC32, plus their decoupling.

**Total: 28 parts** (26 fitted + 2 mechanical positions H1–H4 shared) — see the quantity
column. Everything except the connectors, the module and RV1 is 0805/SOT-23 and JLC-stocked.

## Active and semiconductor

| Ref | Qty | Value / part | Footprint | LCSC | Notes |
|---|---|---|---|---|---|
| U1, U3, U4 | 3 | **SN74LVC1G32DBVR** — single 2-input OR, SOT-23-5 | `Package_TO_SOT_SMD:SOT-23-5` | **C10096** | VCC 1.65–5.5 V, inputs overvoltage tolerant, so +5 V is in spec. Pinout 1=A, 2=B, 3=GND, 4=Y, 5=VCC |
| U2 | 1 | **Waveshare RP2040-Zero** module | `footprints:RP2040-Zero_Headers` (project) | — | Castellated module on 2.54 mm headers. Buy from Waveshare/LCSC; not a JLC part |
| RV1 | 1 | 10 kΩ linear trim pot, Bourns 3266W | `Potentiometer_THT:Potentiometer_Bourns_3266W_Vertical` | C118940 (Bourns 3266W-1-103LF, check stock) | Contrast divider: +5 V – wiper (V0) – GND. **Fitted**, not DNP |

## Passives (all 0805)

| Ref | Qty | Value | Footprint | LCSC | Notes |
|---|---|---|---|---|---|
| R1–R4 | 4 | **1 kΩ** | `Resistor_SMD:R_0805_2012Metric` | C17513 (1 kΩ 0805 1 %) | Ready~ pull-ups to +5 V, open-collector lines |
| C1, C5 | 2 | 100 nF | `Capacitor_SMD:C_0805_2012Metric` | C49678 | `+5V` decoupling |
| C2 | 1 | 10 µF | `Capacitor_SMD:C_0805_2012Metric` | C15850 | `+5V` bulk |
| C4 | 1 | 100 nF | `Capacitor_SMD:C_0805_2012Metric` | C49678 | LCD VDD |
| C6–C9 | 4 | 10 nF | `Capacitor_SMD:C_0805_2012Metric` | C1710 | Ready~ RC filter to GND |
| **C10, C11, C12** | 3 | **100 nF** | `Capacitor_SMD:C_0805_2012Metric` | C49678 | **New**: one per gate package, directly under its gate |

## Connectors

| Ref | Qty | Value | Footprint | LCSC | Notes |
|---|---|---|---|---|---|
| J1 | 1 | 1×3 2.54 mm pin header | `Connector_PinHeader_2.54mm:PinHeader_1x03_P2.54mm_Vertical` | C492401 (or any 1×3) | I²C: **1 = SDA, 2 = SCL, 3 = GND** — do not swap 1/2 |
| J2 | 1 | 1×3 2.54 mm pin header | `…PinHeader_1x03_P2.54mm_Vertical` | C492401 | UART: 1 = NC, 2 = RX, 3 = GND |
| J3 | 1 | 8-way 3.5 mm screw terminal | `TerminalBlock_4Ucon:TerminalBlock_4Ucon_1x08_P3.50mm_Vertical` | C91386 (4Ucon style) | Ready0–3, GND, +5 V in, ST0, GND |
| J4 | 1 | **1×9** 2.54 mm pin header | `…PinHeader_1x09_P2.54mm_Vertical` | C2338 (1×40 breakaway, cut to 9) | LCD: GND, +5 V, RS, E, D4–D7, **V0** |
| J5 | 1 | 1×8 2.54 mm pin header | `…PinHeader_1x08_P2.54mm_Vertical` | C2338 | Keypad |
| JP1 | 1 | 1×2 2.54 mm pin header + shunt | `…PinHeader_1x02_P2.54mm_Vertical` | C2338 + C124408 (shunt) | Separates `+5V_IN` from `+5V` |

## Mechanical

| Ref | Qty | Value | Footprint | Notes |
|---|---|---|---|---|
| H1–H4 | 4 | M3 mounting hole, 3.2 mm drill, 5.6 mm ring on both layers, net **GND** | `footprints:MountingHole_GND_3.2mm_M3` (project) | No part to order; the ring is copper on the board |

## Substitutions

- **Gate:** anything in the SN74LVC1G32 / 74LVC1G32 SOT-23-5 family works (TI SN74LVC1G32DBVR
  is C10096; Nexperia 74LVC1G32GW is a different package). The part must be the
  **overvoltage-tolerant LVC** type if you want 5 V inputs with a 5 V supply — which is the
  case here, so keep LVC/LVC1G.
- **R1–R4:** 1 kΩ was chosen over the DIP board's 7k5 for a stiffer pull-up on the
  open-collector Ready~ lines; anything 1 k–10 k works electrically.
- The RP2040-Zero is not JLC-stocked; it is hand-fitted on its headers along with the
  through-hole connectors and RV1.
