# ui_firmware — DW RP-2415 CNC UI coprocessor

Final firmware for the Waveshare RP2040-Zero front-panel UI coprocessor.
Implements `docs/interface.md` (wire protocol, keycodes, panel command link §3.4) and
`docs/ui-pages.md` (screens: STATUS, MPos, OPTIONS → Actions / Jobs / Diagnostics →
Select WCS, START JOB? confirm, job screen, cancel prompt). No external libraries:
Arduino-Pico core + bundled pico-sdk.

> **Updated 2026-12-24 (SD file browser, plugin v1.4.3).** Three top-level screens are
> now **STATUS [0] · MPos [1] · OPTIONS [2]**; the old DIAG page became OPTIONS →
> Diagnostics. New: Jobs browser, START JOB? confirm screen, job screen (row 3 =
> `S<spindle> <filename>`), cancel prompt, STOP = hold then direct cancel, STOP =
> soft reset (`0x18`) in ALARM/ESTOP, UART0 RX on **GP29** for panel-link replies
> (`Serial1.setRX(29)`; jumper J2.1 ↔ J6.2). `ui_pages.cpp` is now the whole screen
> state machine plus the UART link client (`ui_pages_link_poll()` called from `loop()`);
> `link_send()` hex-encodes request packets. `lcd_puts_pad()` now latches at the string
> terminator. The authoritative description is `docs/ui-pages.md`; details and traps are
> in `docs/file-browser.md`. The older page sketches below remain for STATUS / MPos
> geometry and the banner, but where they differ from `docs/ui-pages.md` the latter
> wins.
>
> **Actions menu (2026-12-24):** OPTIONS → Actions → **Reset** / **Unlock** /
> **Select WCS** / **Toggle mist** / **Toggle flood**. Reset sends the plugin's
> `CANCEL` request outside ALARM/ESTOP and the raw `0x18` in ALARM/ESTOP; Unlock sends
> the keycode `X` and returns to STATUS; Select WCS sends the new `WCS` panel command
> and marks the active system (`*`) from status frame byte 43 (`wcs`). The two
> toggles send the keypad plugin's `M` / `C` coolant-toggle keycodes, stay on ACTIONS
> and show `ON` / `OFF` from the status frame's mist/flood flags. See
> `docs/ui-pages.md` §4.1–4.2.

## Files

| File | Contents |
|---|---|
| `ui_firmware.ino` | setup/loop plumbing, key → action policy, keycode sending |
| `lcd_hd44780.h/.cpp` | bare-metal 4-bit HD44780 driver, 4×20 shadow buffer, incremental flush |
| `keypad_scan.h/.cpp` | 1 kHz 4×4 matrix scan, 5 ms debounce, ghost rejection, stuck-key watchdog |
| `status_link.h/.cpp` | I²C1 slave frame receiver, CRC-16/CCITT-FALSE, counters, 500 ms OFFLINE timeout |
| `ui_pages.h/.cpp` | the three pages, page indicator, units toggle, alarm/fault banner |
| `keycodes.h` | key ids, key names, the interface.md §3.1 byte alphabet, UART setup |

## Loop architecture

`loop()` runs five things, none of which blocks for more than ~0.4 ms:

1. `status_link_poll()` — frame assembly and the OFFLINE timeout.
2. online edge → force a full LCD repaint (`interface.md` §2.5).
3. `keypad_task()` — 1 kHz scan, debounced press/release/STUCK events.
4. drain the event queue: local keys drive the UI, remote keys send bytes.
5. 4 Hz: `ui_pages_render()` into the shadow buffer; every pass:
   `lcd_flush_step(2)` writes at most two changed cells.
6. `ui_pages_link_poll()` — assembles reply lines from UART0 RX (GP29) for the panel
   command link; a reply that changes the UI triggers an immediate repaint.

Display refresh is 250 ms (4 Hz). A key is acted on within one 1 ms scan; the
keycode UART write is independent of display timing.

LCD cost: one changed cell = address set (if needed) + one byte = 4 nibble
writes ≈ 340 µs; a full 80-cell repaint ≈ 7 ms, spread over ~40 loop passes.
`lcd_flush_step()` keeps a `g_panel[][]` model of what the panel is showing and
only rewrites cells whose character changed (`docs/ui-pages.md` §7).

Keypad cost: 4 rows × 20 µs settle + ~16 `digitalRead()` ≈ 100 µs per 1 ms scan.

## Pin map (fixed)

| Function | Pins |
|---|---|
| LCD | RS GP0, E GP1, D4 GP2, D5 GP3, D6 GP4, D7 GP5 (R/W → GND) |
| Keypad rows | GP6, GP7, GP8, GP9 (logical rows 0–3) |
| Keypad cols | GP10, GP11, GP12, GP13 (logical cols 0–3) |
| I²C1 slave | SDA GP14, SCL GP15, 7-bit address 0x42 (`Wire1`) |
| UART keycodes | TX GP28 (UART0 TX, alternatve function), 115200 8N1 |
| USB debug | `Serial` (native USB CDC) |
| Spare | GP26, GP27, GP29 |

`Wire1`'s variant defaults are GP26/GP27, so `status_link_begin()` calls
`Wire1.setSDA(14)` / `Wire1.setSCL(15)` **before** `Wire1.begin(0x42)` — both
pins must be selected while the interface is stopped.

`keycode_uart_begin()` calls `Serial1.setTX(28)` and **disables the RX pin**
(`Serial1.setRX(UART_PIN_NOT_DEFINED)`): this board's default `Serial1` RX is
GP1, which is the LCD enable line here. USB `Serial` is debug only and never
shared with the keycode link.

## The status link is I²C (`status_link.cpp`)

Hardware I²C1 (`Wire1`) in **slave** mode, 7-bit address **0x42**, SDA GP14 /
SCL GP15, 400 kHz Fast mode set by the Teensy. Full board wiring is in
`../README.md`; the short form:

| RP2040-Zero | Signal | T41U5XBB (JP5) | Net on the header |
|---|---|---|---|
| GP14 | SDA | pin 4 | "SDA" net → Teensy **pin 25** (LPI2C4 SDA) |
| GP15 | SCL | pin 5 | "SCL" net → Teensy **pin 24** (LPI2C4 SCL) |
| GND | GND | pin 6 | common ground |

**The board nets SDA on JP5 pin 4 and SCL on pin 5, while the Teensy pin numbers
run the other way (SDA = 25, SCL = 24).** Wire by net name, not by the naive
"pin 24 is SDA" assumption, or the bus stays stuck.

Why this shape:

- Both ends are hardware peripherals: Teensy `Wire2` (LPI2C4) as master, RP2040
  `Wire1` (I²C1) as slave. No PIO state machine and no bit-banged clock, so
  clock gaps and bit-boundary resynchronisation are not a concern.
- **Write only.** The master never reads, so there is no `onRequest` handler and
  no clock-stretch deadlock on a read. The RP2040 may stretch SCL while it is
  busy; the Teensy honours stretching, so 400 kHz is a ceiling, not a guarantee.
- The 2.2 kΩ pull-ups to 3.3 V on the daughter board carry the bus. `Wire1`'s
  internal pull-ups are enabled by `begin()` as well, which is harmless.
- `Wire1.setSDA(14)` / `Wire1.setSCL(15)` must be called **before**
  `Wire1.begin(0x42)`: the variant's default `Wire1` pins are GP26/GP27, and
  `setSDA()`/`setSCL()` only take effect while the interface is stopped.

### Interrupt context vs main loop — the split that matters

`Wire1.onReceive()` runs in the **I2C1 interrupt handler**. It does exactly one
thing: pop `len` bytes out of Wire's RAM buffer into the 48-byte staging buffer,
record the transaction length and bump a sequence counter. No CRC, no decode, no
LCD, no bus access, no blocking, no `millis()`.

`status_link_poll()` (every `loop()` pass, main-loop context) copies the
published transaction out with interrupts briefly disabled, checks its length,
then runs the CRC and decodes the payload. A 340 µs LCD write can therefore
delay a frame's *validation* by one loop pass but can never corrupt or lose it:
Wire buffers 256 bytes and the ISR only copies.

### Framing is per transaction

One I²C transaction is one frame: `START, 0x84 (0x42<<1|W), 48 bytes, STOP`.
There is no register/offset byte, so byte 0 of the transfer is the frame's
`sync`. `onReceive` is called once per transaction (on STOP, and on a repeated
START) with that transaction's byte count, and each transaction starts a fresh
buffer — a short transaction is discarded whole and counted in `BAD`, it can
never be spliced onto the next one. A transaction longer than 48 bytes is `BAD`
too: Wire's receive buffer is 256 bytes, so the real length is visible and an
overlong frame is not silently truncated into something that passes the CRC.

## Protocol handling (`status_link.cpp`)

- 48-byte frames (protocol version 2), `sync = 0xA5`, `version = 2`, `seq`, 24-byte
  payload (x/y/z/a = WORK position WPos), 16-byte machine-position block (MPos
  X/Y/Z/A at bytes 27–42), CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF, no
  reflection, no final XOR) over bytes 0–43, little endian.
- A frame is accepted only when the transaction is exactly 48 bytes long **and**
  sync and CRC are correct; otherwise it is dropped silently, the previous
  payload is kept, and `BAD` increments (so `BAD` counts short/over-long
  transactions as well as sync and CRC failures).
- `OK` counts structurally valid frames (sync + CRC). A frame with a good CRC
  but `version != 2` counts as `OK` (the link is demonstrably working), sets
  `bad_version`, and makes page 0 show `BAD VERSION` in place of the status line
  while the link stays up (`interface.md` §4). No payload is decoded from it.
- `SEQ` is the last accepted sequence number; `GAP` counts frames where
  `seq != last + 1`.
- 500 ms without a valid frame → `link_up = false`, `state = 11` (`OFFLINE`),
  last values stay on screen with a `!` marker. The first frame afterwards sets
  a one-shot online edge that forces a full repaint.
- Payload decode: `state`, `alarm`, `flags_a`, `flags_b`, `x/y/z/a` (i32,
  0.001 mm, WORK position WPos — shown on page 0), `feed` (u16, mm/min), `spindle`
  (u16, RPM), plus the machine-position block `mx/my/mz/ma` (i32, 0.001 mm, MPos
  — shown on page 1), assembled byte-wise so there is no aliasing or endian
  assumption.

## Page layouts (20 columns, 0–19)

Column layouts follow `docs/ui-pages.md`. Two places where the documented ASCII
art is wider than 20 characters had to be resolved; both are noted here.

**Page 0 — STATUS**

```
row 0  <state>   <flags right aligned, ends col 15> <[n] at 17..19>
row 1  X<value 1..8> <Y at 10><value 12..19>
row 2  Z<value 1..8> <feed right aligned to col 19>
row 3  S<spindle> JOG <mode> <modifier>
```

The spec art puts the X value in a 10-column field and Y at column 14, which is
21 characters. The 8/8 split keeps both axes on the row with aligned decimal
points. Values get the largest number of decimals that fits (mm: up to 3,
inch: up to 4); when a value does not fit, fraction digits are dropped — integer
digits are never truncated. Feed is blank at 0, `mm/m` or `in/m` otherwise.
Row 0 flags, only the active ones, right-aligned ending at column 15: `X`,
`Y`, `Z` = that axis' limit switch is active (3-axis machine, A is never
shown), `P` (probe), `H` (homed), `F` (flood), `M` (mist), `S` (servo /
motor fault, alarm 17). Feed is shown on row 2 after the Z value.

The page indicator always sits at 17–19. When offline, row 0 reads `!OFFLINE`
(with no feed) and the indicator stays there.

**Page 1 — MPos (machine position)**

```
row 0  MPos         mm  [1]
rows 1..3  X / Y / Z value right aligned on column 18
```

The prose in §3 mentions a fourth row for A, but this machine is 3-axis
(`UI_AXIS_COUNT = 3`): A is not shown anywhere. MPos uses rows 1–3 for machine
X/Y/Z; page 0 rows 1–2 show the work position (WPos) instead. `ENTER` toggles
mm ⇄ inch here (display only, the wire format is always mm). The unit marker
sits at 14–15 because the page indicator owns 17–19.

**OPTIONS → Actions / Select WCS**

`OPTIONS` and `ACTIONS` are two-row scrolling windows (the alarm banner owns row 3);
`SELECT WCS` is a three-row window over `G54 … G59.3`. Its header shows the active
system and `*` marks it in the list. Reset = `CANCEL` request (outside ALARM/ESTOP)
or raw `0x18` (ALARM/ESTOP); Unlock sends `X` and returns to STATUS; Select WCS sends
the new `WCS` panel command with the WCS id. The last two entries, Toggle mist and
Toggle flood, send the keypad plugin's `M` / `C` coolant-toggle keycodes, stay on the
ACTIONS screen and show `ON` / `OFF` right-aligned from the received mist/flood
flags (`flags_a` bit7 / bit6). Details: `docs/ui-pages.md` §4.1–4.2.

**OPTIONS → Diagnostics (was page 2 — DIAG)**

```
row 0  DIAG          v2  [2]
row 1  OK <count>    BAD <count>
row 2  SEQ <n>       GAP <count>
row 3  KEY <name>    <uptime>
```

`v-` is shown until the first frame arrives. Counters saturate (OK at 7 digits,
BAD/GAP at 5) so a value can never grow into its label. Key names on this page
are the ≤7-character forms (`SCR_UP`, `SCR_DN`, `ORIGIN`, …); the long names
(`SCROLL_UP`, `SET_ORIGIN`) are used in the serial debug log.

## Alarm / fault banner

Row 3 is replaced on **every** page while `state == ALARM` or `state == ESTOP`:

| Condition | Row 3 |
|---|---|
| `alarm == 17` | `ALARM 17 MOTOR FAULT` (exactly 20) |
| other alarm code | `ALARM <code> <short text>` (`HARD LIMIT`, `SOFT LIMIT`, …) |
| `state == ESTOP` | `EMERGENCY STOP` |

The banner latches for 5 s after the condition clears and `ESC` clears it
immediately (and returns to STATUS).

## Key policy

- Jog keys (`LEFT`, `RIGHT`, `UP`, `DOWN`, `ZUP`, `ZDN`): one byte on press,
  `0x18` on release.
- `START`, `STOP`, `HOME`, `SET_ORIGIN`, `F1`, `F2`: one byte on press, no
  release byte.
- `ENTER`, `ESC`, `SCROLL_UP`, `SCROLL_DOWN`: local only, never transmitted (as
  keycodes; ENTER/ESC/SCROLL drive the screens, see `docs/ui-pages.md` §11).
- While a job is active the job screen consumes SCROLL, ENTER and the jog keys; STOP =
  feed hold in RUN, direct cancel (`CANCEL` request) in HOLD; ESC in HOLD opens the
  cancel prompt. In ALARM/ESTOP STOP sends raw `0x18` = soft reset on any screen.
- A key held > 30 s raises one stuck event → `0x18` once, then the key is
  ignored until it is released (no release byte is sent for it).
- Ghost rejection in `keypad_scan.cpp`: a row with more than one closed column
  produces no event at all (see `../README.md`).

## Serial debug

USB `Serial` (115200) prints one line per key event, e.g.
`press   START  r0 c2`, plus a boot banner. `Serial1` carries the keycodes **and**
the hex-encoded panel command packets (`0x02 HEX(cmd) HEX(len) HEX(payload) HEX(chk)`,
`docs/interface.md` §3.4); its RX (GP29) receives the display plugin's reply lines.

## Build

```powershell
$cli = "$env:LOCALAPPDATA\Programs\Arduino IDE\resources\app\lib\backend\resources\arduino-cli.exe"
& $cli compile --fqbn rp2040:rp2040:waveshare_rp2040_zero --warnings all "firmware\rp2040\ui_firmware"
```

Verified: exit code 0, no warnings at `--warnings all`
(66 960 bytes flash, 10 048 bytes RAM — the `Wire` library is now linked in,
hence the ~3.9 kB growth).

## Bench checklist for this firmware

1. LCD shows `!OFFLINE` with zeros before the Teensy is connected.
2. With the Teensy running: page 0 shows `IDLE` + feed, DIAG `OK` climbs,
   `BAD` = 0, `SEQ` +1 per frame, `KEY` responds to every panel key.
3. Pull the I²C wires (SDA/SCL): within 500 ms row 0 becomes `!OFFLINE`,
   values stay. `BAD` stays 0 — a missing bus yields no transaction at all.
4. Reconnect: full repaint, no stale cells.
5. Jog a key and confirm the axis jogs and stops on release.
6. Force an alarm (or a `17` motor fault) and check the banner, its 5 s latch
   and that `ESC` clears it.
