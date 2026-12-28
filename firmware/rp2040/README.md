# RP2040 UI coprocessor firmware

Firmware for the DW RP-2415 CNC front-panel UI coprocessor: a Waveshare
RP2040-Zero that drives the 20x4 character LCD, scans the 4x4 keypad, receives
status frames from the Teensy 4.1 as an I²C slave and sends keycodes back over
UART.

Normative specs (owned elsewhere, do not edit here):

- `docs/interface.md` — I²C status frame format, CRC, state codes, keycode alphabet
- `docs/ui-pages.md` — the screens (STATUS, MPos, OPTIONS → Actions / Jobs / Diagnostics → Select WCS), column layouts and key handling
- `docs/file-browser.md` — SD file browser design, implementation notes and traps
- `docs/design.md` — board design, key matrix wiring

## Sketches

| Sketch | Purpose |
|---|---|
| `lcd_test/` | Bring-up proof for the LCD wiring only: 4-bit init, self-test page, cycling frames |
| `keypad_test/` | Bring-up proof for the key matrix only: debounced press/release with names + raw row/col, raw matrix mirror |
| `ui_firmware/` | The real firmware: all screens incl. OPTIONS/Jobs/Actions/WCS/confirm/job screen, status link, keycodes, panel command link (see `ui_firmware/README.md`) |

No external libraries are used — Arduino-Pico core plus the bundled pico-sdk
headers only.

## Toolchain

- `arduino-cli` 1.6.0 (the copy bundled with the Arduino IDE 2.x is fine)
- core `rp2040:rp2040` **6.4.0**
- FQBN: `rp2040:rp2040:waveshare_rp2040_zero`

```powershell
$cli = "$env:LOCALAPPDATA\Programs\Arduino IDE\resources\app\lib\backend\resources\arduino-cli.exe"
```

### Build

Run from the repository root:

```powershell
& $cli compile --fqbn rp2040:rp2040:waveshare_rp2040_zero --warnings all "firmware\rp2040\lcd_test"
& $cli compile --fqbn rp2040:rp2040:waveshare_rp2040_zero --warnings all "firmware\rp2040\keypad_test"
& $cli compile --fqbn rp2040:rp2040:waveshare_rp2040_zero --warnings all "firmware\rp2040\ui_firmware"
```

Last verified: all three build with exit code 0 and no warnings at
`--warnings all` — lcd_test 55 456 B flash / 8 904 B RAM, keypad_test
56 312 B / 9 008 B, ui_firmware 66 960 B / 10 048 B.

### Flash

Either let arduino-cli drive the UF2 bootloader (board held in BOOTSEL):

```powershell
& $cli upload --fqbn rp2040:rp2040:waveshare_rp2040_zero -p COM7 "firmware\rp2040\ui_firmware"
```

or copy the UF2 by hand — hold BOOTSEL, tap RESET, then:

```powershell
& $cli compile --fqbn rp2040:rp2040:waveshare_rp2040_zero --export-binaries "firmware\rp2040\ui_firmware"
Copy-Item "firmware\rp2040\ui_firmware\build\rp2040.rp2040.waveshare_rp2040_zero\ui_firmware.ino.uf2" "X:\"
```

(`X:` = the drive letter of the `RPI-RP2` mass-storage volume that appears in BOOTSEL mode — use whatever letter Windows assigns.)

## Wiring

All logic is 3.3 V. Common ground between the RP2040-Zero, the panel and the
Teensy is mandatory.

### LCD — Hantronix HDM20416L-1-L30S, 4-bit, write only

| LCD pin | Signal | RP2040-Zero |
|---|---|---|
| 1 | VSS | GND |
| 2 | VDD | +5 V |
| 3 | V0 (contrast) | contrast pot wiper (see TBDs) |
| 4 | RS | GP0 |
| 5 | R/W | **GND** (write only, no busy flag) |
| 6 | E | GP1 |
| 7–10 | D0–D3 | not connected (4-bit mode) |
| 11 | D4 | GP2 |
| 12 | D5 | GP3 |
| 13 | D6 | GP4 |
| 14 | D7 | GP5 |
| 15 | A (backlight +) | +5 V via panel resistor (see TBDs) |
| 16 | K (backlight −) | GND |

### Keypad matrix — J5, 8-pin FPC

| J5 pin | FPC signal | RP2040-Zero | Logical |
|---|---|---|---|
| 1 | ROW1 | GP6 | row 0 |
| 2 | ROW2 | GP7 | row 1 |
| 3 | ROW3 | GP8 | row 2 |
| 4 | ROW4 | GP9 | row 3 |
| 5 | COL4 | GP13 | **col 3** |
| 6 | COL3 | GP12 | **col 2** |
| 7 | COL2 | GP11 | **col 1** |
| 8 | COL1 | GP10 | **col 0** |

Rows run GP6 = row 0 (top) … GP9 = row 3 (bottom), and columns run GP10 = col 0 …
GP13 = col 3, so the mapping is the natural `col_index = gpio - 10`. The schematic's net
names say the same thing (`KP_COL0` = GP10 … `KP_COL3` = GP13), so board, netlist and
firmware agree.

The FPC labels its pins `COL1…COL4` in the opposite direction to the GPIO numbering, which
is what makes this look reversed. What is still unverified is only **which physical key
column is "column 0"** — the panel's internal routing was not buzzed key by key. Press the
top-left key; it must report `ENTER r0 c0`. If it reports `c3`, flip the one array in
`ui_firmware/keypad_scan.cpp` and `keypad_test.ino`:

```cpp
static const uint8_t COL_PINS[4] = { 10, 11, 12, 13 };   // indexed by LOGICAL column
// if the panel is mirrored instead:  { 13, 12, 11, 10 }
```

Key map (confirmed from the panel legend photograph, row-major from top-left):

| | col 0 | col 1 | col 2 | col 3 |
|---|---|---|---|---|
| **row 0** | ENTER | ESC | START | F1 |
| **row 1** | SCROLL_UP | UP | STOP | F2 |
| **row 2** | LEFT | HOME | RIGHT | ZUP |
| **row 3** | SCROLL_DOWN | DOWN | SET_ORIGIN | ZDN |

The matrix is passive: a closed key measures ≈ 60 Ω pin to pin and there are
**no diodes**. Consequences:

- the internal column pull-ups are sufficient; no external pull-ups are fitted
  or configured;
- the matrix **ghosts**: with three corners of a rectangle pressed, the fourth
  corner reads closed. Both sketches therefore reject a row that shows more
  than one closed column — no key event and no keycode is produced for that row,
  rather than picking one arbitrarily. Releasing the ambiguity restores normal
  operation (the ghosted cell is debounced like any other).

### Status link — Teensy 4.1 → RP2040 (I²C, Teensy = master)

The link is I²C, not SPI. **Slave address `0x42`** (7-bit), **400 kHz** Fast
mode, write only: the Teensy writes 48-byte frames, the RP2040 never transmits.
Hardware on both ends: Teensy `Wire2` (LPI2C4) master, RP2040 `Wire1` (I²C1)
slave.

| Signal | RP2040-Zero | T41U5XBB connector | Teensy 4.1 | Direction |
|---|---|---|---|---|
| SDA | GP14 (I²C1 SDA) | JP5 pin 4 ("SDA" net) | pin 25 (LPI2C4 SDA) | Teensy → RP2040 |
| SCL | GP15 (I²C1 SCL) | JP5 pin 5 ("SCL" net) | pin 24 (LPI2C4 SCL) | Teensy → RP2040 |
| GND | GND | JP5 pin 6 | — | common |

**Watch the nets, not the pin numbers.** The board nets **SDA = JP5 pin 4** and
**SCL = JP5 pin 5**, but on the Teensy that is **SDA = pin 25** and
**SCL = pin 24** — the opposite of the naive "pin 24 is SDA, pin 25 is SCL"
assumption. Wire JP5-4 → Teensy 25 and JP5-5 → Teensy 24, as in the table
above. JP5 pin 2 (+3V3) stays **unconnected**: the two 3.3 V rails must not be
bridged (`docs/design.md` §5).

- Each frame is one transaction: `START, 0x84 (0x42<<1|W), 48 bytes, STOP`,
  with no register/offset byte — byte 0 of the transfer is the frame's `sync`.
- 2.2 kΩ pull-ups to 3.3 V on the daughter board, on both SDA and SCL.
- The RP2040 may stretch SCL while busy; the Teensy honours it, so 400 kHz is a
  ceiling.
- `I2C_ENABLE` and `I2C_STROBE_ENABLE` stay **0** in the Teensy build: the
  plugin drives LPI2C4 through `Wire2` directly (`docs/interface.md` §1.1).
- Link health: `Wire2.endTransmission()` returns non-zero when the RP2040 does
  not acknowledge — that is the "RP2040 is alive" signal.

### Keycode link — RP2040 → Teensy (UART)

| Signal | RP2040-Zero | Teensy 4.1 | Direction |
|---|---|---|---|
| TX | GP28 | pin 0 (RX1, JP13-2) | RP2040 → Teensy |
| GND | GND | GND (JP13-4) | common |

115200 8N1, single bytes only. **Every byte on this link is a keycode** — never
send text or newlines on it. USB `Serial` is the debug port and is a completely
separate interface.

### Spare pins

GP26, GP27 and GP29 are unconnected and unused. GP14 (SDA) and GP15 (SCL) now
carry the I²C status link, and GP28 the keycode UART.

## Keycodes sent to the Teensy

| Key | Byte | Notes |
|---|---|---|
| START | `0x7E` `~` | cycle start / resume |
| STOP | `0x21` `!` (ALARM/ESTOP: raw `0x18` = soft reset) | feed hold; hold→cancel in job screen |
| HOME | `0x48` `H` | homing cycle |
| SET ORIGIN | `0x4F` `O` | `G10 L20 P0 X0 Y0 Z0` |
| F1 | `0x68` `h` | cycle jog mode |
| F2 | `0x6D` `m` | cycle jog distance modifier |
| LEFT / RIGHT | `0x4C` / `0x52` | jog X− / X+ (held) |
| UP / DOWN | `0x46` / `0x42` | jog Y+ / Y− (held) |
| ZUP / ZDN | `0x55` / `0x44` | jog Z+ / Z− (held) |
| any jog release, or a key stuck > 30 s | `0x18` | jog cancel |

ENTER, ESC, SCROLL_UP and SCROLL_DOWN are local to the RP2040 and are never
transmitted (`docs/interface.md` §3.2).

## Known TBDs / bench checks

1. **Keypad orientation (30 s check).** The key map itself is confirmed, but
   confirm that J5 ROW1 is the physical *top* row and COL1 the physical *right*
   column as expected: flash `keypad_test`, press the top-left key, expect
   `PRESS ENTER r0 c0`. If it reports `r3 c3` the FPC is fitted rotated.
2. **Backlight.** The panel LED backlight is not switched by the RP2040: no
   control pin is allocated in the fixed pin map, so A/K go straight to +5 V /
   GND through the panel's own resistor. PWM dimming would need a spare pin
   (GP26/GP27) plus a transistor — not implemented.
3. **Contrast (V0).** Set by the carrier's contrast pot; there is no firmware
   control. Adjust for best contrast at room temperature after flashing.
4. **I²C slave on real hardware.** The receiver uses `Wire1` (hardware I²C1) in
   slave mode at address `0x42` on GP14/GP15, and it compiles against core
   6.4.0's `Wire` (slave `begin(uint8_t)`, `onReceive(void(*)(int))`), but it has
   not been exercised against the Teensy yet. First bench run: open OPTIONS →
   Diagnostics (was page 2, DIAG) and check `OK` climbs, `BAD` stays 0 and `SEQ` advances by one per
   frame. If `OK` never moves, check the SDA/SCL nets against the table above
   (JP5-4 = SDA = Teensy 25) before suspecting the firmware.
5. **Not confirmable without hardware:** that GP14/GP15 route to I²C1 without a
   pin-mux conflict on this board, that the 2.2 kΩ pull-ups give clean 400 kHz
   edges over the ribbon, and that the RP2040 slave keeps up with a 48-byte
   write every 50 ms while the LCD is being written. All three are timing/mux
   questions, not API questions.
6. **Panel timing margin.** The LCD driver uses fixed 40 µs instruction waits
   (no busy flag). Every panel write is delay-based; a slow or long-cable panel
   may need the wait raised (`lcd_nibble()` in `lcd_hd44780.cpp`).
