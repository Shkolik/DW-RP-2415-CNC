# Design — 20×4 LCD + 4×4 keypad UI coprocessor for T41U5XBB

Status: design decisions final except items explicitly marked **TBD**.
This document supersedes the inherited handoff wherever they disagree; §2 lists every
correction and the evidence for it.

---

## 1. System overview

```
                    ┌──────────────────────────────┐
   Teknic SSt-Eclipse ×4                   │        T41U5XBB (Teensy 4.1)  │
   Ready~ (OC, low = ready)                │                              │
        │                                  │  ST0 = pin 36 (JP7.2)        │
        ├── 7.5K ── +5V ─────┐             │        ▲                     │
        │                    │             │        │                     │
        ├────────────────────┴──► 74HC32 ──┼────────┘  (OR of 4 faults)   │
        │        (U1, +5V)       pin 8      │                              │
        │                                  │                              │
        │                                  │  JP5 (I²C hdr)  JP13 (Ser1)  │
        │                                  │   [I²C 2w]        [UART]      │
        │                                  └───────┬──────────┬───────────┘
        │                                          │          │
        │                    ┌─────────────────────▼──────────▼──────────┐
        │                    │        Daughter board (this project)       │
        │                    │   RP2040-Zero  →  4-bit LCD   +   keypad   │
        │                    └────────────────────────────────────────────┘
        │
   Servo fault path is hardware-only and never passes through the RP2040.
```

Two links, both 3.3 V logic, both documented in `docs/interface.md`:

| Link | Direction | Carries |
|---|---|---|
| I²C (Teensy master) | Teensy → RP2040 | 48-byte status frame (v2), 20 Hz |
| UART 115200 | both ways (see `docs/interface.md` §1.2) | keycodes + file-browser command packets → Teensy; reply lines ← Teensy (added 2026-12-24, jumper J2.1 ↔ J6.2 = GP29 RX) |

Division of labour:

- **Teensy** — motion, servo fault alarm, and the only place safety logic lives. Sends
  status; receives keycodes. Does no LCD work.
- **RP2040** — LCD, keypad scan, formatting, menus. Receives status; sends keycodes.
  Also browses the Teensy's SD card and runs a selected file (file browser, added
  2026-12-24: see `docs/file-browser.md`, `docs/interface.md` §3.4, `docs/ui-pages.md` §4–§11).
  Has **no** connection to the servo Ready~ lines and no fault inputs.
- **74HC32** — ORs the four Ready~ signals into ST0. The only component on those lines.

---

## 2. Corrections to the inherited handoff

These were checked against the actual T41U5XBB schematic (`teensy 4.1x209.sch`, Eagle
XML, in `grblHAL-teensy-4.x\teensy 4.1x209.zip`) and the grblHAL iMXRT1062 sources.
Each one changes a decision, so they are listed first.

### 2.1 There is no SPI header on the T41U5XBB

The board's exposed connectors are: 5 × axis driver headers (1×4), limit screw terminals,
control screw terminals, spindle (1×4, JP12), I²C (1×6, **JP5**), digital inputs (2×3,
**JP7**), relay TTL (2×6, JP10), relay voltage (1×3, JP11), and Ser1 (**JP13**, 1×4).
No SPI header exists.

Worse, the Teensy's SPI0 pins are already spent on the board's spindle circuitry:
pin 11 = spindle dir, pin 12 = spindle enable, pin 13 = spindle PWM (all three go to the
spindle output stage and the 0–10 V converter). SPI1/SPI2 live on the SD-card/Ethernet
bottom pads (42–47), which the handoff correctly wanted to avoid.

**Decision:** use JP5 for what it is — an I²C bus — with **hardware I²C on both ends**.
JP5 pin 4 is the `SDA` net (Teensy pin 25, LPI2C4 SDA) and pin 5 the `SCL` net (Teensy
pin 24, LPI2C4 SCL), so the link is `Wire2` as master and the RP2040's I²C1 as a hardware
slave. Nothing is bit-banged.

`I2C_ENABLE` still stays **0**: the plugin drives `Wire2` directly instead of going
through grblHAL's I²C driver, which keeps the bus private to the display link and stops
the driver claiming the pins for EEPROM/keypad use.

An earlier revision of this design bit-banged SPI on these same pins. I²C is strictly
better here — the header is already an I²C header, both chips have the peripheral, the
link drops from three signals to two, and the slave's ACK gives a free "is the
coprocessor alive?" signal. Pin 41 (`KPSTR` / AUXINPUT4) is consequently **not used at
all** any more.

⚠ **The board's net names are easy to misread.** `SDA` is pin 25 and `SCL` is pin 24,
the opposite of the naive "pin 24, then 25" assumption. Check this against the
schematic before laying out the connector.

### 2.2 Ser1 is on Teensy pins 0/1, not 24/25

JP13 (Ser1) is wired: pin 1 = TX1 = Teensy pin 1, pin 2 = RX1 = Teensy pin 0,
pin 3 = 3V3A, pin 4 = GND.

But `T41U5XBB_map.h` ends with

```c
#else
 #define SERIAL1_PORT  1      /* LPUART1 on pins 24/25 */
```

and that branch is taken for our build configuration, so Serial1 would be configured on
pins 24/25 — which are the I²C pins we need for the status link, and which are *not* on the Ser1
header. The define has no `#ifndef` guard, so it cannot be overridden from
`my_machine.h` without a redefinition warning.

**Decision:** patch the map to wrap that define in `#ifndef SERIAL1_PORT` and set
`SERIAL1_PORT 6` (LPUART6, pins 0/1). Patch supplied in `firmware/grblhal/patches/`.

### 2.3 `KEYPAD_STREAM` must be set explicitly, or the keypad eats the USB console

With `USB_SERIAL_CDC` enabled, `driver_opts.h` defaults `KEYPAD_STREAM` to **0**, which is
the USB serial stream. The keypad plugin would then consume keycodes from the USB console
and the machine could not be commanded from the PC.

**Decision:** `#define KEYPAD_STREAM 1` (Serial1) in `my_machine.h`.

### 2.4 The existing schematic uses the wrong logic family

The inherited `sch/servo_fault/servo_fault.kicad_sch` sketch (since removed) contained
three `74xx:74LS32` instances. A 74LS32
is a 5 V TTL part: at VCC = 3.3 V it is out of spec (VIH ≈ 2 V but VOL/VOH are not
guaranteed, and LS inputs source current). The whole point of the 3.3 V supply was that
74HC's thresholds are compatible with a 3.3 V ready-high.

**Decision:** 74HC32 only (or 74AHC32). The KiCad symbol must be `74xx:74HC32`.

### 2.5 `$745` does not invert the motor-fault input on this driver

grblHAL does have per-axis fault support in the core (`X_MOTOR_FAULT_PIN` …), and settings
`$744` (enable mask) and `$745` (invert mask). The handoff's statement that the driver has
no per-axis support is wrong in principle — but irrelevant in practice, because this board
exposes exactly one fault input.

More importantly, the iMXRT1062 driver reads the pin **raw**:

```c
/* driver.c */
signals.motor_fault = DIGITAL_IN(motor_fault_pin->gpio);
```

`$745` only feeds `config->inverted` for the I/O-port description; it does not change this
read. So **high = fault, unconditionally**, which is exactly what the 74HC32 produces.

**Decision:** no inversion setting is needed. Verify with `$pins` (ST0 = Motor fault) and
`$I` (a `F` in the `[SIGNALS:]` field when a drive is faulted). Alarm code is 17.

### 2.6 The "SET ORIGIN" key cannot be a keycode

The keypad plugin's serial mode maps every received byte to one of a fixed set of single
characters; it cannot accept a multi-character G-code line. There is no keycode for
"G10 L20 P0 X0 Y0 Z0".

**Decision:** the RP2040 sends `O`; the display plugin claims it through
`keypad.on_keypress_preview` and enqueues the G-code itself. This keeps the action on the
controller (where the machine state and work offsets live) instead of reimplementing it.

The action is **set origin** (the sender's "Zero all axes"), not "go to origin":
`G10 L20 P0 X0 Y0 Z0` sets the offset of the active work coordinate system (`P0`) so the
current machine position reads X0 Y0 Z0. Nothing moves — the earlier `G90 G0 X0 Y0 Z0`
was a rapid move to the current zero and was replaced because it is dangerous and useless.

### 2.7 Soft reset from the panel (updated 2026-12-24)

`ESC` is a purely local UI key and never becomes a keycode.

In serial mode `keypad.c` intercepts `0x18` (CAN) as "key released / cancel jog" outside
ALARM/ESTOP, so there it cannot reset the controller. In **ALARM/ESTOP** keypad.c passes
`0x18` through and whitelists it as `CMD_RESET`; the panel's `STOP` key sends that raw
`0x18` on any screen in those two states. While not in alarm, a job is aborted/cancelled
through the display plugin's `CANCEL` command, which calls
`grbl.enqueue_realtime_command(CMD_RESET)` directly (the sender's Ctrl-X equivalent).
See `docs/interface.md` §3.1/§3.4 and `docs/ui-pages.md` §8/§10. The physical Halt input is
E-stop-class and still needs a reset after clearing; the mains E-stop stays the safety
device. The panel soft reset is a convenience only.

### 2.8 Contrast pot wiring

"10 kΩ pot from V0 to GND" is not a usable divider. The standard circuit is: pot across
+5 V and GND, wiper to V0. Corrected in §9.

### 2.9 The RP2040 link pins are assigned to the hardware I²C and UART

The handoff assigns CS = GP14, SCK = GP15, MOSI = GP26, UART TX = GP27. With the link now
I²C, what matters is only that SDA and SCL land on an I²C-capable pin pair. RP2040 I²C1
takes SDA ∈ {GP2, GP6, GP10, GP14, GP18, GP22, GP26} and SCL ∈ {GP3, GP7, GP11, GP15,
GP19, GP23, GP27}. GP0–GP5 are the LCD and GP6–GP13 the keypad, so the only free I²C1
pairs are (GP14, GP15) and (GP26, GP27).

**Decision:** I²C1 slave on **GP14 = SDA, GP15 = SCL**, UART0 TX on **GP28**. The LCD and
keypad pins are unchanged; **GP26 and GP27 stay spare**. (GP29 was later taken as UART0
RX for the SD file-browser reply wire — jumper J2 pin 1 ↔ J6 pin 2, `docs/interface.md` §1.2.)
This uses `Wire1` (I²C1) and `Serial1` (UART0) with no PIO anywhere in the link.

---

## 3. Teensy 4.1 resource map (verified)

Every Teensy pin 0–41 is connected on this board (verified pin-by-pin from the Eagle
netlist). There is no free pin on the through-hole rows. The only usable breakout points
are the two headers that carry otherwise-idle functions:

| Header | Pin | Net | Teensy pin | Used for |
|---|---|---|---|---|
| JP5 (I²C, 1×6) | 1 | PANIC | 14 | not used (Halt input) |
| | 2 | +3V3 | — | **not connected** — see §5: the fault reference comes from JP13 pin 3, and bridging the two 3.3 V rails is forbidden |
| | 3 | KPSTR | 41 | not used |
| | 4 | SDA | **25** (LPI2C4 SDA) | **I²C SDA** |
| | 5 | SCL | **24** (LPI2C4 SCL) | **I²C SCL** |
| | 6 | GND | — | ground |
| JP13 (Ser1, 1×4) | 1 | TX1 | 1 | not connected (debug only) |
| | 2 | RX1 | 0 | **keycode UART RX** |
| | 3 | 3V3A | — | 3.3 V reference for the fault path |
| | 4 | GND | — | ground |
| JP7 (digital in, 2×3) | 2 | ST0 | 36 | **servo fault OR** |
| | 1 | +3V3 | — | not used |
| | 5 | GND | — | ground |

Required build configuration (patch in `firmware/grblhal/patches/`):

```c
#define BOARD_T41U5XBB
#define USB_SERIAL_CDC      2   /* keep the USB console */
#define SERIAL1_PORT        6   /* LPUART6 on pins 0/1 = JP13 */
#define KEYPAD_ENABLE       2   /* serial-stream keypad */
#define KEYPAD_STREAM       1   /* the serial stream, NOT the USB console */
#define MOTOR_FAULT_ENABLE  1   /* ST0 */
#define DISPLAY_ENABLE      250 /* local id for this plugin */
#define ETHERNET_ENABLE     1   /* console over Ethernet */
#define SDCARD_ENABLE       2   /* SD card + FS stream, the panel file browser */
#define HOMING_PULLOFF_ENABLE 1
#define TELNET_ENABLE       1
#define WEBSOCKET_ENABLE    1
#define NETWORK_IPMODE      0   /* static IP, default 192.168.5.1 */
/* I2C_ENABLE and I2C_STROBE_ENABLE must stay undefined (off) */
```

---

## 4. Servo fault path

Topology is the handoff's. The voltage domain is now **5 V throughout**, which is why the
daughter board carries no 3.3 V rail at all.

- Ready~ is open-collector, **no internal pull-up**, rated 40 V / 100 mA,
  **low = ready**, **high-Z = fault**.
- Four 7.5 kΩ pull-ups to **+5 V** on the daughter board, one per drive.
- **10 nF from each Ready~ line to GND (C6–C9).** The cables are ~1 m and the lines are
  only weakly pulled up; τ = 75 µs with 7.5 kΩ, which is nothing for a DC fault signal but
  stops pickup tripping the OR.
- 74HC32 (U1), VCC = **+5 V**, 100 nF across pins 14/7.

```
Ready0 ──┬── 7.5K ── +5V     gate A: 1 = R0, 2 = R1, 3 = outA
         └── U1 pin 1        gate B: 4 = R2, 5 = R3, 6 = outB   (3 servos: pin 5 = GND)
Ready1 ──┬── 7.5K ── +5V     gate C: 9 = outA, 10 = outB, 8 = ST0
         └── U1 pin 2        gate D: 12 = GND, 13 = GND, 11 = open
Ready2 ──┬── 7.5K ── +5V
         └── U1 pin 4
Ready3 ──┬── 7.5K ── +5V
         └── U1 pin 5
```

Each Ready~ line also has 10 nF to GND.

**What ST0 actually drives (verified from the board's Eagle schematic):** JP7 pin 2 (`S0I`)
goes through a **1 kΩ series resistor (R21)** to node `STIN0`, which has a **47 kΩ pull-up
to 3.3 V (R19)** and feeds the input of a **74LVC2G17 Schmitt buffer (IC14)**, whose output
is the Teensy's pin 36. So the receiver is a 3.3 V-powered buffer behind 1 kΩ + 47 kΩ, not
a bare Teensy pin.

Why this and not the alternatives — settled, do not revisit:

- **Passive diode OR is rejected.** Nothing weak can pull `STIN0` low against 47 kΩ, and
  the buffer needs a real edge either way. A push-pull driver is required.
- **The 74HC32 must be push-pull.** As above.
- **The RP2040 must not be in this path.** It has boot and hang failure modes; the HC32
  does not.
- **Why 5 V, and why 3.3 V was the wrong choice.** The HC32's VIH at 5 V VCC is 3.5 V, so a
  Ready~ pulled up to 3.3 V would sit *below* the threshold. Pulling the lines to 5 V and
  powering the HC32 from 5 V puts driver and receiver in one domain with the widest margin.
  On the receiving side the 74LVC2G17 is an **LVC** part: its inputs are specified to 5.5 V
  independently of VCC, so a 5 V drive into a 3.3 V-powered buffer is in spec. The 1 kΩ
  series resistor bounds the current, and in the high state the node sits at ≈4.96 V because
  the 47 kΩ only draws ≈35 µA.

Consequence, accepted: the OR destroys axis identity. The controller sees only Alarm 17.
Per-axis identification would need a separate tap (e.g. a PCF8574 on the Ready~ lines) and
is out of scope.

### 4.1 Two consequences of a 5 V fault path

1. **The fault path lives with the machine's 5 V, not with the Teensy.** If the daughter
   board is unpowered while the Teensy is alive — programming over USB with the machine off
   — U1's output is high-Z, the board's 47 kΩ pulls ST0 high and the controller reports
   **Alarm 17** with nothing actually wrong. That is the fail-safe direction (it refuses to
   move) and is expected; clear it after power-up.
2. **With the Teknic drives unpowered, Ready~ is high-Z**, so the pull-ups assert the fault
   and the controller shows Alarm 17. Power the drives before homing. Normal for a servo
   machine.

Feed the daughter board's +5 V from the **T41U5XBB +5 V rail** (J3 pin 6) rather than from
an independent supply: that keeps the fault path alive whenever the controller is, and keeps
everything in one 5 V domain.

---

## 5. Power architecture

**One rail: +5 V.** The daughter board has no 3.3 V rail — the RP2040-Zero makes its own
3.3 V internally for its own logic, the LCD is a 5 V part driven by 3.3 V signals, and the
fault logic is 5 V.

| Rail | Source | Loads |
|---|---|---|
| **+5V** | T41U5XBB +5 V rail, via J3 pin 6 and shunt JP1 | RP2040-Zero 5 V input, LCD VDD + backlight (backlight through the cable), U1, R1–R4 pull-ups, RV1 |
| *(none)* | — | no 3.3 V net on this board; no `3V3_T41`, no `3V3_RP` |

The two-rail rule of the previous revision is gone. There is exactly one supply net to get
wrong, and it cannot be bridged to anything.

### 5.1 5 V budget

| Load | Current |
|---|---|
| RP2040-Zero (incl. its regulator losses) | 25–45 mA |
| LCD logic (datasheet IDD) | 2 mA |
| LCD backlight, 10 Ω in the cable (VF ≈ 4.2 V) | ≈ 80 mA |
| 74HC32 + four Ready~ pull-ups (only when faulted) | ≈ 3 mA |
| **Total** | **≈ 110–130 mA** |

The T41U5XBB documents "up to 150 mA to off-board devices" on its 5 V rail when USB-powered.
This fits, with little headroom — which is another reason the backlight resistor stays in the
cable (fixed current, no board loss) and why no series diode is used in the 5 V feed.

### 5.2 Programming the two MCUs when installed

Both MCUs are on the machine's 5 V rail, and both are programmed over USB. The rule that
makes this safe is simple: **two regulated 5 V sources must never meet at the same node.**
Either isolate them (jumper — no voltage drop) or OR them (Schottky — 0.3 V drop, and on
this board that would dim the backlight, so it is not used).

- **Teensy + USB while the machine is up: safe, no isolation needed.** The T41U5XBB ties
  the board's +5 V to the Teensy's **VIN** through jumper **JP105**, not to USB VBUS
  (`M1.U5V` is a dead-end net on the board). The Teensy's own VBUS→VIN path is a diode, so
  with 5 V already on VIN the diode is reverse-biased and USB contributes nothing. The
  laptop is not loaded and nothing fights.
- **RP2040-Zero + USB while the board's 5 V is alive: NOT safe.** The Zero's 5 V pad is the
  same node as its USB VBUS, so plugging USB in while J3 pin 6 is live ties two supplies
  together — the one genuinely dangerous combination on this board.

Hence **JP1, a 2-pin header with a removable shunt in the daughter board's 5 V feed.**
Shunt fitted for normal running; pull it off to let the Zero's USB power the Zero alone.
A shunt is far more convenient than a solder blob when this is done every time the
firmware changes.

Practical procedure:

| Task | Procedure |
|---|---|
| Program the **Teensy** | Machine may be on or off. Plug USB into the Teensy and download. If the machine is off, the laptop also powers the board and the daughter board (≈110–130 mA) — fine for any USB port. |
| Program the **RP2040-Zero** | Open **JP1** (or power everything down and unplug the Teensy's USB), then plug USB into the Zero (BOOT + RESET for the UF2 bootloader). This guarantees the Zero's VBUS is the only source. |
| Normal running | JP1 shunted, both USBs unplugged. |

If the laptop ever does complain about the load when programming the Teensy with the machine
off, cut **JP105** on the T41U5XBB and feed the board from the machine 5 V rail instead —
that separates the board from USB entirely. Do not cut it and then leave the board unfed.

---

## 6. Daughter board — block diagram and net list

```
                      +5V (from T41U5XBB J3.6, via JP1)
                        │
   J3 (3.5 mm, 8-way)   ├──────────────┬──────────────────┐
   R0 R1 R2 R3          │              │                  │
   GND +5V ST0 GND ─────┤        ┌─────▼─────┐      ┌─────▼─────┐
        │  │  │  │       │        │ RP2040-   │      │  LCD      │
        └──┴──┴──┴─┐     │        │ Zero (U2) │      │ (J4, 1x9) │
                    │     │        └───────────┘      └───────────┘
              ┌─────▼─────┴──┐           ▲
              │ U1 74HC32    │           │ I2C (J1) / UART (J2)
              │ +5V, C1 100n │           │
              │ pin 8 ───────┼──► ST0 ───┘ (back out via J3 pin 7)
              └──────────────┘
```

### 6.1 Reference designators and nets

| Ref | Part | Notes |
|---|---|---|
| U1 | 74HC32, DIP-14 | VCC 14 = +5V, GND 7, C1 = 100 nF across |
| U2 | Waveshare RP2040-Zero | castellated, soldered down; its 3V3 pin is left unconnected |
| J1 | 1×3, 2.54 mm | I²C SDA/SCL/GND; cable adapts to the 6-way JP5 |
| J2 | 1×3, 2.54 mm | UART TX/RX/Gnd, matches Ser1 on the T41U5XBB |
| J3 | 8-way, 3.5 mm | Ready~ ×4, GND, +5 V, ST0, GND |
| J4 | 1×9, 2.54 mm | LCD, inc. V0 on pin 9 |
| J5 | 1×8, 2.54 mm | keypad |
| JP1 | 1×2 header + shunt | daughter board +5 V disconnect for programming |
| R1–R4 | 7.5 kΩ | Ready~ pull-ups to +5 V |
| C6–C9 | 10 nF | Ready~ line filtering |
| RV1 | 10 kΩ linear pot | contrast divider, **fitted** — wiper to J4 pin 9 (see §8) |
| C1 | 100 nF | U1 decoupling |
| C2 | 10 µF | +5 V bulk at J3 |
| C5 | 100 nF | +5 V at J3 |
| C4 | 100 nF | LCD VDD at J4 |

Removed from the previous revision, and why: **R5** (backlight resistor — there is 10 Ω in
the cable), **R6/R7** (I²C pull-ups — the T41U5XBB already has R20/R22 to 3.3 V on SDA/SCL),
**C3** (there is no 3.3 V rail left), **J6** (merged into J3).

### 6.2 Connector pinouts

**J1 — I²C (1×3 header)**

| Pin | Signal | Teensy side | Daughter board |
|---|---|---|---|
| 1 | **I2C_SDA** | JP5 pin 4 (Teensy pin 25) | RP2040 GP14 |
| 2 | **I2C_SCL** | JP5 pin 5 (Teensy pin 24) | RP2040 GP15 |
| 3 | GND | JP5 pin 6 | GND |

The Teensy end is a 6-way header (JP5) and this end is 3-way, so the cable is an adapter:
JP5 pins 4/5/6 → J1 pins 1/2/3. JP5 pins 1–3 (PANIC, +3V3, KPSTR) are left unconnected —
in particular **JP5 pin 2 must not be wired**, it is the Teensy's 3.3 V and connecting it
would tie two supplies together.

⚠ **SDA is pin 1 and SCL is pin 2. Swapping them does not damage anything — it just means
the bus never works.** Check this before powering up.

No I²C pull-ups on the daughter board: **R20 (SDA) and R22 (SCL) already exist on the
T41U5XBB**, both to the Teensy's 3.3 V, which is the correct reference for this bus.

**J2 — UART (1×3 header)**

The T41U5XBB "Ser1" header is silkscreened **TX / RX / Gnd** left to right, so this end
matches it pin for pin:

| Pin | Signal | Teensy side | Daughter board |
|---|---|---|---|
| 1 | NC (Teensy TX) | JP13 pin 1 | — |
| 2 | **KP_UART_TX** | JP13 pin 2 (Teensy RX, pin 0) | RP2040 GP28 |
| 3 | GND | JP13 pin 3 | GND |

Only the RP2040→Teensy direction is used. The Teensy's TX pin is not connected, which also
means nothing the controller prints can ever reach the keycode link.

**J3 — servo fault + power (3.5 mm, 8-way)**

| Pin | Signal |
|---|---|
| 1 | READY0~ (drive 1) |
| 2 | READY1~ (drive 2) |
| 3 | READY2~ (drive 3) |
| 4 | READY3~ (drive 4, or tie to pin 5 for 3 servos) |
| 5 | GND |
| 6 | +5 V in (from the T41U5XBB +5 V rail) |
| 7 | ST0 (U1 pin 8) → T41U5XBB **JP7 pin 2** |
| 8 | GND (ST0 return) → T41U5XBB **JP7 pin 5** |

ST0 and its return are in the same terminal block as the Ready~ lines. Run two discrete
wires to JP7 pins 2 and 5 — JP7 is a 2×3 header and cannot be mated directly.

**J4 — LCD (1×9)**

| Pin | Signal | Module pin(s) |
|---|---|---|
| 1 | GND | 1 (VSS) |
| 2 | +5 V | 2 (VDD) |
| 3 | LCD_RS → GP0 | 4 |
| 4 | LCD_E → GP1 | 6 |
| 5 | LCD_D4 → GP2 | 11 |
| 6 | LCD_D5 → GP3 | 12 |
| 7 | LCD_D6 → GP4 | 13 |
| 8 | LCD_D7 → GP5 | 14 |
| 9 | **V0** (contrast, RV1 wiper) | 3 |

Nine wires reach the panel. Everything else the LCD needs is handled in the module's own
cable, which is being reused:

- **R/W (5) and K (16) are tied to GND** at the ribbon connector.
- **VDD (2) and A (15) are tied to +5 V** at the ribbon, with the existing **10 Ω in the
  wire** setting the backlight current.
- D0–D3 (7–10) unused: 4-bit mode.

**Pin 9 is the change the bench forced.** The panel had been running with V0 strapped to
VSS, i.e. maximum contrast, and it looked fine on the bench — but measured, the setting it
actually wants is about **10 % above ground**, not at ground. Strapping V0 to VSS can only
ever give the maximum, so the divider has to exist. V0 therefore goes to the wiper of
**RV1, which is now a fitted part** (§8), and the ribbon's 1–3 bridge gets cut.

**J5 — keypad (1×8)** — *pinout confirmed by continuity*

| Pin | FPC signal | To | Notes |
|---|---|---|---|
| 1 | ROW1 | GP6 | row 0 |
| 2 | ROW2 | GP7 | row 1 |
| 3 | ROW3 | GP8 | row 2 |
| 4 | ROW4 | GP9 | row 3 |
| 5 | COL4 | GP13 | column 3 |
| 6 | COL3 | GP12 | column 2 |
| 7 | COL2 | GP11 | column 1 |
| 8 | COL1 | GP10 | column 0 |

**Settled on the bench.** Pressing the top-left key reported `r0 c3` on the first build,
which proves the panel's leftmost key column arrives on **GP13**, not GP10. The board is
therefore wired **column 0 = GP13 (J5 pin 8) … column 3 = GP10 (J5 pin 5)**, and the net
names say so too (`KP_COL0` = GP13 … `KP_COL3` = GP10). Rows are unaffected and were right
first time.

This is the one place where a straight-through ribbon looks obvious and isn't: the FPC
labels its pins `COL1…COL4` running opposite to the GPIO order. Two earlier revisions of
this document guessed the other way, and the only thing that settled it was pressing the
key. The firmware carries the same fact as `KP_MIRROR_COLUMNS`, which must always agree
with the board.

**J8 — removed.** It used to be a single pad carrying the RV1 wiper, as a "fit it later if
contrast ever needs it" hatch. The bench answered the question: contrast *does* need it, so
the wiper now goes straight to J4 pin 9 and the pad is gone from the schematic and the BOM.

---

### 6.3 RP2040-Zero pin map (verified against the module)

The module is 18.0 × 23.5 mm, castellated, 2.54 mm pitch, with **three** populated edges:
9 pins on the left, 5 along the edge away from the USB connector, 9 on the right — 23 pins,
20 GPIO. Read off the module itself and cross-checked against published geometry.

| Edge | Order | Signals |
|---|---|---|
| Left, USB end → far end | 9 | 5V, GND, 3V3, GP29, GP28, GP27, GP26, GP15, GP14 |
| Far edge, left → right | 5 | GP13, GP12, GP11, GP10, GP9 |
| Right, USB end → far end | 9 | GP0, GP1, GP2, GP3, GP4, GP5, GP6, GP7, GP8 |

Rows are **15.24 mm** apart (0.6″), pins on 2.54 mm pitch. Only GP0–GP15 and GP26–GP29
come out on the edge; GP16–GP25 exist only as solder pads on the underside.

The module is mounted on 2.54 mm pin headers standing above the board, so the daughter
board carries **1.0 mm holes** at those positions — which also accepts soldering the
castellated edges directly if that is ever preferred.

What each pin does here:

| Signal | GPIO | Edge position | Net |
|---|---|---|---|
| LCD_RS | GP0 | right, USB end | J4.3 |
| LCD_E | GP1 | right | J4.4 |
| LCD_D4 | GP2 | right | J4.5 |
| LCD_D5 | GP3 | right | J4.6 |
| LCD_D6 | GP4 | right | J4.7 |
| LCD_D7 | GP5 | right | J4.8 |
| KP_ROW0 | GP6 | right | J5.1 |
| KP_ROW1 | GP7 | right | J5.2 |
| KP_ROW2 | GP8 | right | J5.3 |
| KP_ROW3 | GP9 | far edge | J5.4 |
| KP_COL0 | GP10 | far edge | J5.8 |
| KP_COL1 | GP11 | far edge | J5.7 |
| KP_COL2 | GP12 | far edge | J5.6 |
| KP_COL3 | GP13 | far edge | J5.5 |
| I2C_SDA | GP14 | left, far end | J1.1 |
| I2C_SCL | GP15 | left | J1.2 |
| spare | GP26, GP27 | left | breakout pads |
| KP_UART_TX | GP28 | left | J2.2 |
| spare | GP29 | left | breakout pad |
| — | 5V, GND, 3V3 | left, USB end | +5V, GND, NC |

GP26, GP27, GP29 and 3V3 are brought to a small breakout pad field so the spare pins are
usable later without rework.

---

## 7. Keypad

Matrix, 4 rows × 4 columns, **8-pin FPC tail, buzzed out and confirmed**:

- Pin order left to right: `ROW1 | ROW2 | ROW3 | ROW4 | COL4 | COL3 | COL2 | COL1`.
- Closed-key resistance ≈ 60 Ω pin-to-pin, so the matrix is **passive — no diodes**.
  That also means it will ghost if three corners of a rectangle are pressed at once.
  The firmware decodes a single key per scan and rejects ambiguous scans (more than one
  column low on a row) rather than inventing a combination.
- 60 Ω against the RP2040's internal pull-ups (~50 kΩ) gives a solid logic low with a
  large margin, so **no external pull-ups are needed** on the columns. The 10 kΩ pads are
  kept as an unpopulated option only.
- Keys: ENTER, ESC, START, F1, SCROLL up, up, STOP, F2, left, HOME, right, UP,
  SCROLL down, down, SET ORIGIN, DN (16).
- Scanning: drive one row low, read the four columns with internal pull-ups, restore.
  Debounce ≥ 5 ms, both edges, in firmware.

Still **TBD**: the electrical-to-visual correspondence — that ROW1 is the top row and COL1
is the left column. That is the natural reading of the buzz-out and it matches the panel
legend below, but it is a 30-second check with `firmware/rp2040/keypad_test`, which prints the raw
row/col for every event.

Panel legend (photographed, read row-major left to right):

| | col 1 | col 2 | col 3 | col 4 |
|---|---|---|---|---|
| **row 1** (top) | ENTER | ESC | START | F1 |
| **row 2** | SCROLL ↑ | ↑ | STOP | F2 |
| **row 3** | ← | HOME | → | UP |
| **row 4** | SCROLL ↓ | ↓ | SET ORIGIN | DN |

This matches the assumed layout in `docs/ui-pages.md` §6 exactly, so no remapping is expected:
the four arrows jog X/Y, `UP`/`DN` jog Z, and the rest are the documented actions.

Key semantics and the resulting keycode bytes are in `docs/ui-pages.md` §6 and
`docs/interface.md` §3.

---

## 8. LCD electrical

- Hantronix HDM20416L-1-L30S, 20×4, KS0066U / HD44780-compatible.
- VDD = 5 V. **Inputs are driven at 3.3 V and that is in spec**: VIH = 2.2 V min
  (datasheet), VIL = 0.6 V max, IDD = 2.0 mA.
- 4-bit mode, R/W tied to GND, **no busy-flag read**. All waits are delay-based.
  A divider on D7 is wrong here: D7 is bidirectional, and a 10K/20K divider that protects
  the RP2040 from a 5 V busy output also attenuates the RP2040's write-high to ≈ 2.2 V,
  which is exactly at the VIH limit. Skipping busy costs a few milliseconds per refresh
  and removes the risk.
- **Nine wires reach the panel** (J4): GND, +5 V, RS, E, D4, D5, D6, D7 and **V0**. The
  rest is done in the module's own ribbon, which is reused:
  - VSS (1), R/W (5) and K (16) tie to GND;
  - **V0 (3) now comes from the RV1 wiper** — the ribbon's 1–3 jumper must be cut;
  - VDD (2) and A (15) tie to +5 V, with the **existing 10 Ω in the wire** setting the
    backlight current;
  - D0–D3 (7–10) unused.
- **Panel connector verified on the actual module:** the 16-way header is standard order,
  and the owner confirmed **pin 15 = A, pin 16 = K** with the connector in the correct
  orientation.
- **Contrast is a fitted divider, and this was measured, not assumed.** The panel ran for
  years with V0 strapped to VSS, which is the maximum-contrast end of the range, and it
  looked acceptable. Measured on the bench with the real contrast control, the setting it
  actually wants is **≈10 % above ground**, so the strap was wrong — it can only ever give
  the maximum. RV1 (10 kΩ) sits across **+5 V and GND** with its **wiper on V0**, which is
  the correct circuit for this panel; it is a fitted part, and J4 pin 9 exists to carry it.
- Backlight is fixed, not PWM'd: A and +5 V are joined in the cable, K to GND, current set
  by the 10 Ω already in the wire (≈80 mA at VF ≈ 4.2 V). Nothing for the board to do, and
  no backlight current flows through the PCB.

---

## 9. Assembly and bring-up order

1. **Fault path first, controller only.** Breadboard U1 + the four pull-ups + 10 nF caps,
   powered from the **T41U5XBB +5 V rail** (the +5 V terminal or JP11 pin 3) — *not* from a
   bench supply that shares no ground with the controller. Then check: all drives ready →
   ST0 low; unplug one Ready~ → ST0 high; `$I` shows `F`; reset produces **Alarm 17**. Do
   this before the RP2040 exists, so a fault is never attributed to the coprocessor. Note
   that with the drives unpowered the pull-ups assert the fault — that is correct.
2. **LCD test** (`firmware/rp2040/lcd_test`) — panel, contrast (**RV1 wiper → V0, ≈10 % above GND**), backlight.
3. **Keypad test** (`firmware/rp2040/keypad_test`) — confirm ROW1 is the top row and COL1 the left
   column; the electrical mapping is already known.
4. **Link test** (`firmware/rp2040/ui_firmware` Diagnostics screen — now OPTIONS → Diagnostics —
   + the Teensy plugin) — `OK` climbing, `BAD` = 0, `GAP` = 0, `SEQ` cycling.
5. **Keycodes** — each panel key, confirming the controller does the expected thing.
6. Only then cut the PCB.

## 10. KiCad status

The project lives in **`sch/daughterboard/`**: schematic, footprint library, board and
design rules. (The generator scripts that originally produced these files were retired
and removed on 2026-12-24; the KiCad files are now maintained directly in KiCad.)

**Schematic** — 74HC32, RP2040-Zero, LCD 1×9, keypad 1×8, I²C 1×3, UART 1×3, the 8-way
Ready~/power/ST0 terminal, shunt JP1, and the DNP contrast escape hatch. 28 nets.
KiCad ERC: **0 errors**, 13 `lib_symbol_mismatch` warnings inherent to embedding our own
symbol copies. (The netlist-extraction check that accompanied the generated files went
with the generator scripts.)

**Board** — **40.0 × 66.0 mm**, 2 layers, ground pour on both sides with **thermal-relief**
pad connections, 4 × 3.2 mm M3 holes tied to GND, passives on the bottom, **38 plated
through vias** (1.2 mm pad / 0.5 mm drill — 22 for routing, 16 stitching the ground),
297 tracks: 30 × 0.5 mm, 2 × 0.45, 5 × 0.4, 240 × 0.3, 20 × 0.25.

**This board is built by a board house, so every hole is plated** — the vias, the header
holes and the three 3.2 mm mounting holes. The earlier revision was designed for milling at
home and used hand-soldered wire links in place of vias; the geometry is identical (1.2 mm
pad, 0.5 mm drill), so nothing about the routing changed when the links became vias, but
there is now nothing to hand-fit.

Two settings survive from the milled revision, because they suit this layout either way:

- **Zone clearance 0.45 mm.** The 2.54 mm header pads leave only a 0.84 mm gap; at the
  usual 0.25 mm the pour squeezes a 0.34 mm copper sliver in there that the cutter has to
  route around for nothing. At 0.45 mm no copper survives between header pins, so only the
  real pads get isolated — which is what was asked for.
- **One thermal spoke is enough** (`min_resolved_spokes` 1 in the project rules). The price
  of that 0.45 mm clearance is that a GND pad *inside* a pin field has room for a spoke on
  one side only. One spoke is still a connection; demanding two would force the slivers
  back.

**DRC** — every copper-defect class is zero: clearance, shorting, track width, annular
ring, hole size, courtyard overlap, edge clearance, thermal spokes. **4
`unconnected_items` remain, all GND pour connectivity** — no signal net is open, and the
four are regions of the same ground plane rather than any pad left floating.

The pour is real — **21 filled polygons**, verified by counting `filled_polygon` in the
file rather than trusting the settings. It lands in several regions per layer; the 16
stitching vias join most of them, and four joins remain. Closing those needs 2–3 vias
placed by eye in KiCad where two regions are actually adjacent — every automatic attempt
either missed (the stitcher only places where 0.95 mm is free) or picked spots outside the
pour altogether. That is a two-minute job in the editor and a poor one to automate blind.
The superseded `sch/servo_fault/` sketch has been removed.

Remaining work: stitch the ground regions if you want a clean DRC report, and a caliper
check of the module footprint before milling.
