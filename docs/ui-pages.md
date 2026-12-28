# UI specification — 20×4 character display

Panel: Hantronix HDM20416L-1-L30S, 20 columns × 4 rows, HD44780/KS0066U.
All strings below are written as one character per cell so the layouts are unambiguous:
`·` is a space.

Reference implementation: `firmware/rp2040/ui_firmware/` (`ui_pages.cpp` — screens, key handling,
panel-link client; `lcd_hd44780.cpp` — display; `ui_firmware.ino` — main loop).
The SD side lives in the Teensy display plugin (`firmware/grblhal/plugin_t41_display/`), linked
over the keypad UART. The wire protocol is in `docs/interface.md` §3.4; the file-browser design
and history are in `docs/file-browser.md`.

---

## 1. Screens

| # | Screen | Indicator | Purpose |
|---|---|---|---|
| 0 | STATUS | `[0]` | the screen you leave up while machining; shows work position (WPos) |
| 1 | MPos | `[1]` | machine position (MPos) X, Y, Z at full resolution, units toggle |
| 2 | OPTIONS | `[2]` | menu: **Actions**, **Jobs** and **Diagnostics** |

Sub-screens of OPTIONS (all keep the `[2]` indicator):

| Screen | Entered from | Leaves via |
|---|---|---|
| Diagnostics | OPTIONS → Diagnostics | `ESC` → OPTIONS |
| Jobs (file browser) | OPTIONS → Jobs | `ESC` at `/` → OPTIONS; `ESC` in a subdirectory → parent directory |
| Actions | OPTIONS → Actions | `ESC` → OPTIONS |
| Select WCS | ACTIONS → Select WCS | `ESC` → ACTIONS |
| START JOB? (confirm) | Jobs → `ENTER` on a runnable file | `ESC` → Jobs (list and cursor kept) |

While a file job is streamed the panel is **locked to the job screen**: the STATUS screen
rendered with the job's file name in place of the jog text (§8). It leaves that screen by
itself when the job ends (`[JOB_END]` from the plugin, whether finished, aborted or reset)
or after a cancel.

Navigation:

- From STATUS: `SCROLL down` → MPos, `SCROLL up` → OPTIONS.
- From MPos: `SCROLL up` → STATUS, `SCROLL down` → OPTIONS.
- From OPTIONS on: `SCROLL up/down` moves the menu/list selection instead of changing
  screen. `ESC` always finds the way back one level (sub-screen → OPTIONS → STATUS).
- The screen is not stored: power-up is always STATUS `[0]`, millimetres, no banner.

---

## 2. STATUS — page 0

Column ruler added for checking widths (0-based, one character per cell):

```
          1111111111
01234567890123456789
RUN            H [0]
X 123.456 Y   78.900
Z -12.300   1200mm/m
S8000    JOG FAST x1
```

Geometry, which is what the firmware actually emits:

| Field | Columns | Alignment |
|---|---|---|
| state text | 0–6 | left |
| status flags | right-aligned, ending at 15 | right (only active flags) |
| page indicator `[n]` | 17–19 | fixed |
| axis label `X` / `Y` | 0 / 10 | fixed |
| axis value | 1–8 / 12–19 | right, 8-character field |
| axis label `Z` | 0 | fixed |
| axis value | 1–8 | right, 8-character field |
| feed + unit | right-aligned ending at 19 | blank when feed = 0 |
| `S` + spindle RPM | 0–5 | left |
| jog state: `JOG` + mode + modifier | right-aligned ending at 19 | right |

This is a **3-axis machine** (X, Y, Z) — `UI_AXIS_COUNT = 3` in `ui_pages.h`. The A
axis is not shown anywhere: no A position row and no A limit flag, even though the
wire payload has an A slot. The freed right half of row 2 carries the feed readout.

Rules:

- Row 0: state text left-aligned (`IDLE`, `RUN`, `HOLD`, `ALARM`, `HOME`, `JOG`,
  `CHECK`, `DOOR`, `ESTOP`, `SLEEP`, `TOOL`, `OFFLINE`). Right after it, right-aligned
  to end at column 15 (column 16 stays blank before the page indicator at 17–19),
  the **status flags** — only the ones currently true, up to 8 characters:
  - `X`, `Y`, `Z` — that axis' limit switch is active
  - `P` — probe is triggered
  - `H` — machine is homed
  - `F` — flood on, `M` — mist on
  - `S` — servo (motor) fault: the controller's `MOTOR_FAULT` input, which grblHAL
    reports as alarm 17. It stays visible on row 0 while the input is active, including
    with the alarm banner on row 3.
- Rows 1–2 show the **work position** (WPos = MPos − work offset, so SET ORIGIN
  makes them read zero): axis letter, then the value right-aligned in an
  **8-character** field. Three decimals in mm, four in inch. The field is sized so that `-123.456` (8
  characters) exactly fills it; integer digits are never truncated, fractional digits
  are dropped instead. Row 2: `Z` and the value in columns 1–8, then the feed rate
  with its unit (`mm/m`, or `in/m` in inch mode) right-aligned to column 19, blank
  when the feed is zero. The feed fits beside the longest Z value (`Z·-123.456`).
- Row 3 (no job active): `S` followed by spindle RPM at the left, then the jog state
  right-aligned to column 19: `JOG <mode> <modifier>` where mode is `FAST`, `SLOW`,
  `STEP` and modifier is `x1`, `x.1`, `x.01` — e.g. `S8000 JOG FAST x1`.
  `S65535 JOG SLOW x.01` is exactly 20 columns. Only if the full form does not fit is
  the `JOG ` prefix dropped (`FAST x.01`).
- Row 3 (job active): `S<spindle> <filename>` — see §8.
- When the controller is in ALARM/ESTOP, row 3 is replaced by the alarm banner (§9).
  Row 0 still shows the state and flags.
- `BAD VERSION` and `!OFFLINE` replace the state text on row 0 and suppress the flags
  and the feed; `!OFFLINE` keeps the last known positions on rows 1–2 (they are stale,
  hence the `!`).

---

## 3. MPos — page 1

X, Y and Z **machine** coordinates (MPos) with full resolution, one per row, plus a unit
marker and the page indicator. This is the raw machine position — it does not change
when the work origin is set. The STATUS screen shows the work position (WPos = MPos −
work offset), which is what SET ORIGIN zeroes.

```
          1111111111
01234567890123456789
MPos          mm [1]
X          123.4560 
Y           78.9000 
Z          -12.3000 
```

Geometry: header `MPos` at 0–3, unit marker at 14–15, page indicator at 17–19;
rows 1–3 hold the axis letter at column 0 and the value right-aligned to column 18.

**No A axis.** The firmware is built for this 3-axis machine
(`UI_AXIS_COUNT = 3`), so there is no A position on STATUS or here. MPos exists to read
X, Y and Z at higher precision.

Press `ENTER` on page 1 to toggle mm ⇄ inch. The unit marker reflects the choice.
**The toggle is display-only** — the wire format is always mm (see `docs/interface.md` §2.2).

---

## 4. OPTIONS — page 2

```
OPTIONS           [2]
>Actions
 Jobs
```

- `OPTIONS` header on row 0, `[2]` at 17–19.
- Three entries, in this order: `Actions`, `Jobs`, `Diagnostics`. The selection marker
  `>` is at column 0 of the selected row, the name starts at column 1.
- The menu is a **two-row window** (rows 1–2): the third entry scrolls into view when it
  is selected, so no entry is ever hidden by the alarm banner on row 3. With `Diagnostics`
  selected the screen reads:

  ```
  OPTIONS           [2]
   Jobs
  >Diagnostics
  ```

- `SCROLL up/down` moves the selection (wraps over the three entries) and follows it
  with the window. Entering OPTIONS always starts with `Actions` selected.
- `ENTER` opens the selected entry; `ESC` returns to STATUS.
- Every other key is consumed (ignored) on this screen.

### 4.1 Actions (under OPTIONS)

```
ACTIONS           [2]
>Reset
 Unlock
```

with `Select WCS` selected (one more `SCROLL down`) the two-row window reads:

```
ACTIONS           [2]
 Unlock
>Select WCS
```

- **ACTIONS** is the same two-row window over five entries, in this order: **Reset**,
  **Unlock**, **Select WCS**, **Toggle mist**, **Toggle flood**. Entering it starts
  with Reset selected. `SCROLL up/down` wraps over the five; `ESC` returns to OPTIONS;
  every other key is consumed.
- **Reset** — soft-reset the controller. In ALARM/ESTOP it sends the raw `0x18`
  (the keypad plugin whitelists `CMD_RESET`); in every other state it sends the display
  plugin's `CANCEL` request, whose reply also returns the UI to STATUS. This is the
  reset for IDLE, and the same as STOP's reset in ALARM/ESTOP.
- **Unlock** — sends the single keycode `X` (`0x58`). The keypad plugin's built-in
  `case 'X'` runs `$X`, clearing an alarm lock when the controller allows it. `X` is
  whitelisted in ALARM/ESTOP too, so Unlock works from those states. (In IDLE it has
  no effect.) The UI returns to STATUS `[0]` immediately; if the alarm did not clear
  (e.g. a fault is still present or the drives are not ready yet) the banner is still
  shown there and you can go back to ACTIONS.
- **Select WCS** — opens the work coordinate system picker (§4.2).
- **Toggle mist** — sends the single keycode `M` (`0x4D`); the keypad plugin's
  `case 'M'` calls `enqueue_coolant_override(CMD_OVERRIDE_COOLANT_MIST_TOGGLE)` and
  flips mist. **Toggle flood** — sends `C` (`0x43`), its `case 'C'` calls the flood
  toggle. The core applies either toggle only in IDLE, RUN or HOLD. Both actions stay
  on ACTIONS and show their state at the right edge — `OFF` at columns 17–19, `ON` at
  18–19 — from status `flags_a` bit7 (mist) / bit6 (flood). The two-row window scrolls
  with the selection:

  ```
  ACTIONS           [2]
   Select WCS
  >Toggle mist     OFF
  ```

  ```
  ACTIONS           [2]
   Toggle mist     OFF
  >Toggle flood     ON
  ```

### 4.2 Select WCS (under Actions)

```
SELECT WCS G54    [2]
>*G54
 G55
 G56
```

- The header is `SELECT WCS <name>`: `<name>` is the active G5x system reported by the
  status frame (`wcs`, `docs/interface.md` §2.1). `[2]` at 17–19.
- Entries: `G54 G55 G56 G57 G58 G59 G59.1 G59.2 G59.3` (ids 0..8; COMPATIBILITY_LEVEL 0
  — all nine exist). A **three-row window** (rows 1–3) follows the selection.
  `>` in column 0 marks the selection, `*` in column 1 the active system; the cursor
  starts on the active system.
- `SCROLL up/down` moves the selection; `ENTER` sends the `WCS` command with that id;
  the plugin enqueues `G54` … `G59.3` via `grbl.enqueue_gcode()` (nothing moves).
  The header and `*` update from the next status frame. `ESC` returns to ACTIONS.
- In ALARM/ESTOP the keypad plugin drops command-packet bytes before the display
  plugin's preview hook (`docs/interface.md` §3.4), so Select WCS works in IDLE, JOG
  and the other normal states — Reset or Unlock first if the controller is in alarm.

---

## 5. Diagnostics (under OPTIONS)

```
DIAG       v2    [2]
OK    9980 BAD     7
SEQ    142 GAP     2
KEY UP         12.3s
```

| Row | Field | Meaning |
|---|---|---|
| 0 | `v2` | protocol version actually being received |
| 1 | `OK` / `BAD` counters | accepted frames / CRC-or-header failures |
| 2 | `SEQ` / `GAP` | last sequence number / sequence discontinuities |
| 3 | `KEY` / last key / uptime | last key name (or `--`), and seconds since boot |

`KEY` is the decoded panel key, in the same names used on the PCB legend
(`UP`, `DN`, `LEFT`, `RIGHT`, `ENTER`, ...). This screen is the bring-up tool: if `OK`
climbs and `BAD` stays at 0, the I²C link is good; if `KEY` responds to presses, the
keypad matrix and debounce are good.

`ESC` returns to OPTIONS. All other keys are consumed (ignored).

---

## 6. Jobs — file browser

Lists what the SD/FS stream plugin on the Teensy would list (same file filter as `$F`),
read over the panel command link (`docs/interface.md` §3.4). The plugin mounts the card on
demand; the panel waits up to 1.5 s for each `LIST` reply.

```
JOBS /           [2]
>test/
 sdfsdf/
 left_wing_FG2 38.1K
```

- **Row 0**: `JOBS ` + current directory, padded to columns 0–15, `[2]` at 17–19. If
  `JOBS <dir>` is longer than 16 characters the header is shortened to `JOBS ..` followed
  by the last 9 characters of the directory path (7 + 9 = 16 columns), e.g. a long path
  ending in `/gcode/parts` ends with `JOBS ..de/parts`.
- **Rows 1–3**: three entries of the current window. Column 0 is `>` on the selected
  entry, a space otherwise. Columns 1… show:
  - directory: `<name>/` (including the `..` entry, shown as `../`), clipped to the row.
  - file: the size right-aligned to column 19 (`B`, one-decimal `K`, one-decimal `M` —
    e.g. `512B`, `38.1K`, `1.2M`), and the name from column 1 clipped to the room left
    before the size minus one blank separator.
- **Order**: as returned by the SD directory scan (FatFs `readdir` order); not sorted.
  Hidden entries are skipped.
- **Filter**: same extension list as `$F` — `nc ncc ngc cnc gcode txt text tap macro`
  (case-insensitive, at most 5 characters). Files with names longer than 40 characters
  or containing `?`, `~` or `!` are listed but **not runnable**: `ENTER` on them does
  nothing (`UNUSABLE` in the `$F` listing). Unreadable/non-matching entries are absent.
- **Hierarchical / flat** follows the controller setting
  `settings.fs_options.hierarchical_listing` (`$650` bit 2):
  - **on** (hierarchical): the current directory's subdirectories are entries too
    (entered with `ENTER`; `..` is the first entry whenever the path is not `/` and
    means "parent directory"). Entries are bare names.
  - **off** (flat): no directories are shown; the whole tree (depth 10) is listed as
    files whose entry names are their **full paths** (e.g. `/sdfsdf/kraft-st-adapter.nc`),
    because there is no directory context to build a path from.
- **Navigation**:
  - `SCROLL up/down`: move the selection with wrap-around (`total` entries, the
    window of three re-requests the next slice when the selection leaves it). Ignored
    while a request is loading.
  - `ENTER` on a directory (or `..`): change directory, selection and window reset to
    the first entry, a new `LIST` is requested.
  - `ENTER` on a file: opens the START JOB? screen (§7).
  - `ESC`: in a subdirectory → parent directory and list it; at `/` → back to OPTIONS.
    During loading `ESC` cancels the wait and returns to OPTIONS.
- **Messages** (row 1; the rest is blank):
  - `Loading...` — request in flight.
  - `(no files)` — the directory has zero entries.
  - `No SD card` — the plugin attempted to mount the card and failed (`[ERR:4]`).
  - `SD error` — any other error reply from the plugin (`[ERR:n]`).
  - `No reply` — no `LIST` reply within 1.5 s (request lost / controller was busy).
- On this screen every key other than the ones above is consumed (jog, START, STOP etc.
  do not reach the controller).

---

## 7. START JOB? — confirmation screen

```
     START JOB?  [2]
left_wing_FG2.gcode
Size 38.1K
START=run ESC=back
```

- **Row 0**: `START JOB?` centred in the 20-column row (columns 5–14), `[2]` at 17–19.
- **Row 1**: the selected file name (clipped to 20 columns; in flat mode it may be the
  full path).
- **Row 2**: `Size ` + the file size formatted as in §6; while the request is in flight
  `Starting...`; if the plugin answered `[RUN_ERR:<n>]` the row shows `Cannot start: <n>`
  (grblHAL `status_code_t` value; `254` = no reply within 1.5 s, `255` = zero code).
- **Row 3**: `START=run ESC=back`.
- **START** sends a `RUN` request for the file (not a `~` keycode — the plugin calls
  `stream_file()`, the first lines execute and the job starts by itself). On `[RUN_OK]`
  the panel switches to the job screen (§8). A second START is ignored until the reply
  arrives or times out.
- **ESC** returns to the Jobs list with directory and cursor unchanged. The pending
  `RUN` error (if any) is cleared when a file is selected again.
- `ENTER` does **not** start anything (selection is the only action of ENTER in the
  browser; START is the run button). All other keys are consumed.

---

## 8. Job screen (while a file job is active)

The STATUS layout of §2 on page `[0]`, with the file name on row 3 in place of the jog
text:

```
RUN               [0]
X 123.456 Y   78.900
Z -12.300   1200mm/m
S12000 left_wing_FG2
```

- Row 3 = `S<spindle>` followed by one space and the file name, clipped to the columns
  left before column 19 (a long name is cut at the right edge, no ellipsis). If the
  spindle field leaves no room the name is omitted.
- Rows 0–2 are the normal STATUS content (state `RUN`/`HOLD`/..., flags, WPos, feed).
- **Input is locked**: `SCROLL up/down`, `ENTER` and the jog keys are consumed and do
  nothing (no keycode, no page change, no jog). `START`, `STOP`, `HOME`, `F1`, `F2` and
  `SET ORIGIN` keep their normal controller keycodes (START = `~` resume, STOP = see
  below). `ESC` does nothing while `RUN`.
- **STOP**:
  - while `RUN`: passed to the controller as `!` → feed hold → `HOLD`.
  - while `HOLD`: the job is **cancelled directly** — the panel sends a `CANCEL`
    request instead of a keycode; the plugin answers `[CANCEL_OK]` and soft-resets the
    controller (`grbl.enqueue_realtime_command(CMD_RESET)`), exactly the sender's abort.
    No confirmation is asked.
  - (A second STOP that arrives while the panel still sees `RUN` — e.g. a fast
    double-tap during deceleration — is just another feed-hold byte, which the
    controller ignores in HOLD. This acts as a natural debounce.)
- **ESC in HOLD** opens the cancel prompt (the cautious alternative to STOP):

  ```
  Cancel job?
  Enter=yes  Esc=no
  ```

  drawn padded over rows 2 and 3 (rows 0–1 stay).
  - `ENTER` → `CANCEL` request (same as STOP in HOLD).
  - `ESC` → dismiss, back to the job screen; the controller stays in HOLD (START
    resumes).
  - `START` passes to the controller (`~` resume); the prompt closes automatically as
    soon as the state leaves HOLD (also on reset or job end).
  - `STOP` in the prompt also cancels; all other keys are ignored while the prompt
    shows.
- `[CANCEL_OK]`, `[RUN_ERR]`-free end, or the unsolicited `[JOB_END]` (sent by the
  plugin when `stream_is_file()` goes from true to false — program end, error, abort
  or reset) end the job screen and return to STATUS page `[0]`.
- While the job is active the panel cannot page to MPos/OPTIONS (the lock above). After
  the job ends, navigation works normally again.
- If the controller raises ALARM/ESTOP during a job the banner replaces row 3 as
  usual; `STOP` then performs the soft reset of §10 (not a cancel request).

---

## 9. Alarm and fault banner

Whenever `state == ALARM` (1) or `ESTOP` the bottom row is replaced by a banner,
regardless of screen (except when it would overwrite the prompt of §8 — states are
mutually exclusive there):

| Condition | Row 3 |
|---|---|
| `alarm == 17` (motor fault) | `ALARM 17 MOTOR FAULT` (exactly 20) |
| other alarm code | `ALARM <code>` + the controller's short text if it fits |
| state == ESTOP | `EMERGENCY STOP` |

The banner latches: it stays for 5 s after the alarm clears, then the normal row 3
returns. `ESC` on STATUS/MPos clears the latch immediately.

The motor-fault banner is the only place the machine reports which *category* of fault
occurred — the 74HC32 OR collapses the four Ready~ lines, so the controller only ever
knows "a servo faulted", never which one. Axis identification needs an extra tap on the
Ready~ lines and is explicitly out of scope (`docs/design.md` §4).

---

## 10. Soft reset — STOP in ALARM/ESTOP, Actions → Reset

The keypad plugin lets only a few realtime bytes through in ALARM/ESTOP; `CMD_RESET`
(`0x18`) is one of them. Therefore, **on any screen while the controller state is
ALARM or ESTOP, pressing `STOP` sends the single byte `0x18`** (not `!`): the keypad
plugin passes it to `grbl.enqueue_realtime_command(CMD_RESET)`, i.e. the same soft
reset as Ctrl-X from a sender. It returns the controller to IDLE and clears the alarm.

Outside ALARM/ESTOP `0x18` would be taken as "jog cancel" by the keypad plugin, which
is why this is only done in those two states. In normal states STOP keeps its usual
meaning (§2/§8), and aborting a job goes through the plugin's `CANCEL` request.

**OPTIONS → Actions → Reset** gives the same soft reset from IDLE without needing a
sender: in ALARM/ESTOP it sends the raw `0x18` as above; in the other states it sends
the display plugin's `CANCEL` request, the plugin answers `[CANCEL_OK]` (which returns
the UI to STATUS) and calls `grbl.enqueue_realtime_command(CMD_RESET)`. See §4.1.

This is a convenience reset, **not a safety function**: the mains E-stop / controller
Halt input remain the safety devices, and they are independent of the panel firmware.

---

## 11. Key map

Actions depend on the screen and controller state. "Sent" = the single byte the key
produces when it is not consumed locally (`docs/interface.md` §3.1).

| Key | Main screens STATUS / MPos | OPTIONS | Jobs / confirm | Job screen (RUN/HOLD) |
|---|---|---|---|---|
| `SCROLL up` | STATUS → OPTIONS; MPos → STATUS | previous item (toggle) | select previous (wrap) | ignored |
| `SCROLL down` | STATUS → MPos; MPos → OPTIONS | next item (toggle) | select next (wrap) | ignored |
| `ENTER` | MPos: toggle mm ⇄ inch; STATUS: no-op | open selected item | Jobs: open dir / select file; confirm: no-op | ignored |
| `ESC` | MPos → STATUS; STATUS clears banner latch | STATUS; in sub-screens back one level | confirm → Jobs; Jobs: parent dir or OPTIONS; Diagnostics → OPTIONS | RUN: ignored; HOLD: cancel prompt (Enter=yes / Esc=no) |
| `START` | sent `~` cycle start | ignored | confirm: sends `RUN` request (starts job); elsewhere ignored | sent `~` resume (closes prompt on state change) |
| `STOP` | sent `!` feed hold; **ALARM/ESTOP: raw `0x18` soft reset** | ignored (ALARM/ESTOP: `0x18`) | ignored (ALARM/ESTOP: `0x18`) | RUN: sent `!` → HOLD; HOLD: `CANCEL` request (direct abort); prompt: cancel; ALARM/ESTOP: raw `0x18` |
| `HOME` | sent `H` | ignored | ignored | sent `H` |
| `SET ORIGIN` | sent `O` | ignored | ignored | sent `O` |
| `F1` | sent `h` (cycle jog mode) | ignored | ignored | sent `h` |
| `F2` | sent `m` (cycle jog modifier) | ignored | ignored | sent `m` |
| `left` / `right` | sent `L` / `R` jog X− / X+ | ignored | ignored | ignored |
| `up` / `down` | sent `F` / `B` jog Y+ / Y− | ignored | ignored | ignored |
| `UP` / `DN` | sent `U` / `D` jog Z+ / Z− | ignored | ignored | ignored |

Consumed keys produce no byte and no release byte. A passed press sends its keycode on
press; jog keys send `0x18` on release.

ACTIONS and Select WCS: `SCROLL up/down` moves the selection, `ENTER` runs the selected
action (Reset, Unlock, opens Select WCS, or the mist/flood toggle) — or in Select WCS
sends the chosen `G5x`; `ESC` goes back one level; every other key is consumed. The
mist/flood actions stay on ACTIONS and show their current `ON` / `OFF` state.

Keycode details (`docs/interface.md` §3.1):

- `SET ORIGIN` (`O`) is claimed by the display plugin on the Teensy and enqueues
  `G10 L20 P0 X0 Y0 Z0` — zero all axes in the active work coordinate system (nothing
  moves).
- `STOP` is `!` (`CMD_FEED_HOLD`); job cancel uses the `CANCEL` command (§8), not a
  keycode.
- `0x18` on jog release is consumed by the keypad plugin as "cancel jog"; in
  ALARM/ESTOP `0x18` is instead delivered as `CMD_RESET` (§10).
- Jog distances/speeds are grblHAL keypad-plugin settings on the Teensy, not panel
  state: the panel only sends the keycodes. Step jog moves `$53` per press, scaled by
  the F2 modifier (1 / 0.1 / 0.01); on the RP-2415 `$53 = 1.000` mm, so Step mode gives
  **1 / 0.1 / 0.01 mm**. (`$53` was 0.250 mm, grblHAL's 0.01 inch default.) In Slow and
  Fast mode the same modifier scales the jog speed instead: `$51` slow
  (600 mm/min), `$52` fast (3000 mm/min); step speed is `$50` = 100 mm/min.

---

## 12. Refresh and responsiveness

- Screen refresh **4 Hz** (250 ms). LCD writes are delay-based (no busy-flag read).
- Only changed cells are written. The firmware keeps a 4 × 20 shadow buffer and rewrites
  a cell only when its character differs.
- The flush is **chunked**: at most 2 changed cells are written per `loop()` pass, so the
  I²C receive path is never starved by a long LCD write. A worst-case full repaint is
  ~7 ms of LCD time spread across several passes rather than one blocking burst.
- Key presses are acted on immediately (within one 1 ms scan cycle), never waiting for
  the next refresh: the keycode UART send is independent of display timing. A key press
  that changes the screen calls for an immediate repaint; the LCD flush then catches up
  cell by cell over the next loop passes.
- Page changes force a full repaint of the new page (all cells rewritten).
- Panel-link replies are polled from UART0 RX (GP29) on every `loop()` pass; a complete
  reply line that changes the UI triggers an immediate repaint.
- `lcd_puts_pad(row, col, width, text)` pads with spaces after the string terminator
  (latched — bytes beyond the NUL are never read).
