# SD file browser and "run job from SD" — design & implementation notes

**Status: implemented and bench-tested (2026-12-24).** Teensy display plugin
**T41 Display v1.4.3** (`firmware/grblhal/plugin_t41_display/`) + RP2040 UI firmware
(`firmware/rp2040/ui_firmware/`). The status-frame protocol stayed at **version 2**; the status
link (I²C) was not touched. Normative wire protocol: `docs/interface.md` §3.4. UI layout and
key handling: `docs/ui-pages.md` §4–§11.

This note keeps the *why*: decisions, what the controller already provided, and the
traps that cost time. Read this first when something needs changing.

---

## 1. What it does

On the panel: **OPTIONS → Jobs** lists the SD card (dirs + filtered G-code files),
`ENTER` selects, **START** runs the file, the STATUS screen shows the job's filename in
place of the jog text, `STOP` feed-holds and a second `STOP` (or ESC → prompt → ENTER)
cancels it with a soft reset. When the job ends the panel returns to the main screen.

- **Filtered extensions only**, same list as the controller's `$F`.
- **Directories** are browsable when the controller is set to hierarchical listing;
  otherwise a flat recursive file list.
- **ENTER only selects** — it never runs; only START does.
- **SCROLL/jog keys are not repurposed**: on the main screens SCROLL still changes
  screen; on lists it moves the selection; during a job SCROLL/jog are ignored.
- The teensy **mounts the SD card on demand** — the sender need not be connected.
- No PCB change: one wire jumper **J2 pin 1 ↔ J6 pin 2**.

---

## 2. Decisions taken (2026-12-24)

| Topic | Decision |
|---|---|
| Transport | **Option B**: jumper **J2 pin 1** (Teensy pin 1 = LPUART6 TX) to **J6 pin 2** (RP2040 **GP29** = UART0 RX). Request packets still go on the keypad UART (GP28 → Teensy pin 0). |
| Selecting a file | `ENTER` only selects / opens a directory; the job runs on **START** at the confirmation screen. |
| File filter | only filtered extensions (`nc ncc ngc cnc gcode txt text tap macro`). |
| Directories | follow `settings.fs_options.hierarchical_listing`: on → browse dirs (incl. `..`), off → flat recursive list. |
| Scroll / Up-Down | jog keys not repurposed; SCROLL cycles screens on STATUS/MPos and moves the selection in lists. |
| Screens | top level **STATUS [0] · MPos [1] · OPTIONS [2]**; Diagnostics, Jobs and Actions are under OPTIONS (Actions → Select WCS); sub-screens keep `[2]`. |
| Job screen | STATUS layout, row 3 = `S<spindle> <filename>`; UI locked (SCROLL, ENTER, jog ignored). |
| Hold / cancel | STOP: RUN → feed hold; HOLD → **direct cancel**, no prompt. ESC in HOLD → two-row prompt `Cancel job?` / `Enter=yes  Esc=no`. |
| Job end | `[JOB_END]` from the plugin → main screen. |
| Alarm / ESTOP | STOP on any screen sends raw `0x18` → soft reset (the keypad whitelist lets CMD_RESET through). |
| Panic | the user's mains **E-stop** stays the safety device; the controller's Halt input is E-stop-class (needs reset) and is not used for this. No extra hardware button was added. |
| List order | FatFs readdir order, not sorted. |

---

## 3. What the controller already provides (reference)

The Teensy runs the SD card plugin and file-streaming plugin (`$I`):

* `SDCARD v1.30` — mounts the microSD: `$FM` mount, `$FU` unmount.
* `FS stream v1.17` — listing and streaming a file into the G-code parser.
* Enabled by `SDCARD_ENABLE 2` in `my_machine.h` (pulls in `FS_ENABLE`).

Console commands (for reference; the panel does not use them): `$F` filtered list,
`$F+` all, `$F=<file>` run, `$FR` rewind, `$FD=`/`$FMD=`/`$FRD=` delete/mkdir/rmdir,
`$FF=yes` format, `$F<` dump, `$FI` info, `$CWD=`/`$PWD` (`fs_stream.c:910-926`).
`filetypes[]` is `static` in `fs_stream.c` — the plugin duplicates the list; keep in
sync.

### Streaming API (plugin calls it directly)

* `status_code_t stream_file(sys_state_t state, char *fname)` — `fs_stream.c:557`,
  `sdcard/fs_stream.h`. Needs FS mounted and IDLE/CHECK. Opens the file, redirects
  `hal.stream.read` to the file reader, drops console input except realtime, restores
  the stream at the end. Program lines execute as they are parsed — **no cycle start
  needed**; the plugin's `RUN` calls this. No nesting.
* `stream_get_job_info()` (`fs_stream.c:975`) → `{name[50], size, pos, line_number}`
  while `stream_is_file()` — ready-made progress data (not used by the UI yet).
* Job end = `stream_is_file()` true → false; the plugin watches that transition in its
  50 ms frame task and sends `[JOB_END]`. (No hook chaining needed, works for finish,
  error, abort and reset.)

### Directory API used by the plugin

`vfs_opendir(path)`, `vfs_readdir(dir)` → `name[255], size, st_mode.directory/hidden`,
`vfs_closedir`. Absolute paths only; the plugin never changes the console CWD.

---

## 4. Transport (as built)

### The jumper

* J2 pin 1 = Teensy pin 1 = LPUART6 TX (no net on the board); J6 pin 2 = GP29
  (RP2040-Zero module pin 4). J6: 1 = 3V3, 2 = GP29, 3 = GP27, 4 = GP26.
* RP2040: `Serial1.setRX(29)` (`keycodes.h` `KEYCODE_UART_RX_PIN`), TX stays GP28.
* Teensy: `uartConfig()` in `uart.c` already muxes LPUART6 TX pin 1 and enables the
  transmitter when the keypad plugin claims the stream. The display plugin cannot
  reopen the stream (`serial1Init()` returns NULL once claimed), so it writes the
  register directly: wait `LPUART6_STAT & LPUART_STAT_TDRE`, write `LPUART6_DATA`.
  The keypad stream is not in grblHAL's output connections, so nothing else writes
  this wire.
* No change to the I²C status link or the 48-byte v2 frame.

### Framing: ASCII hex behind `0x02`

```
0x02  HEX(cmd)  HEX(len)  HEX(payload[len])  HEX(chk)      chk = XOR(cmd,len,payload)
```

**Why hex, not binary:** the keypad plugin calls the preview hook only for a
non-zero keycode (`keypad_process_keypress`: `if(keycode) { if(preview) ... }`).
A `0x00` byte is silently swallowed. A binary packet hit this immediately: PING
(`02 01 00 01`) happened to survive, LIST's start index `00 00` never did. Hex makes
every byte after the marker a printable ASCII digit. (This was found with a temporary
USB debug bridge on the RP2040 — PING with payloads worked except when a byte was 0.)

The display plugin's `keypress_preview` calls `panel_link_feed()` first; while in a
packet every byte is swallowed (returns true) and the keypad switch never sees it.
Non-hex aborts the packet; 120 ms timeout drops a stalled one. A `0x02` restarts.

### Commands / replies (normative table in `docs/interface.md` §3.4)

`PING(1)`, `LIST(2)` (u16 LE start + path), `RUN(3)` (path), `CANCEL(4)`, `STAT(5)`,
`WCS(6)` (one byte WCS id, added for Actions → Select WCS).
Replies (`\r\n` lines): `[PONG]`, `[E:<flags>|<size>|<name>]`,
`[END:<total>|<hier>]`, `[RUN_OK]`/`[RUN_ERR:<status>]`, `[CANCEL_OK]`,
`[STAT:mounted|hier|streaming]`, `[WCS_OK]`/`[WCS_ERR]`, `[ERR:n]`; unsolicited `[JOB_END]`.

### Alarm-state limitation (by design of the keypad plugin)

`keypad_process_keypress()` filters bytes **before** the preview hook when the state
has `STATE_ESTOP|STATE_ALARM` (only `? ~ 0x18 X H` etc. are whitelisted). So in
ALARM/ESTOP:

- command packets do not reach the plugin → the UI's LIST/RUN time out ("No reply");
- the UI does not send packets then: **STOP on any screen sends the single raw byte
  `0x18`**, which the keypad passes to `case CMD_RESET` → soft reset. (Outside
  ALARM/ESTOP `0x18` is intercepted as jog-cancel, so the plugin's `CANCEL` command is
  used there instead.)

### What was suspected but was NOT a problem

The keypad plugin's keycode ring is only `KEYBUF_SIZE 8` bytes and each byte queues an
immediate task (pool 40). It was suspected to drop bursts, but after removing zero
bytes even 12-byte packets and real LIST requests worked — the Teensy foreground drains
the ring fast enough at 115200. No keypad plugin change was made.

### UI timeouts

`UI_REPLY_TIMEOUT_MS 1500`: LIST shows `No reply`; RUN shows `Cannot start: 254`.
A LIST timeout/error is cleared on the next request; a new file selection clears the
RUN error.

---

## 5. Mounting the SD card (the second big trap)

grblHAL does **not** automount by default: `DEFAULT_FS_SD_AUTOMOUNT Off`
(`config.h:2234`) and this controller's setting `$650 = 4` has `sd_mount_on_boot = 0`
(bit 2 = hierarchical_listing only). After a power cycle `$F` from the console gives
`error:65`; `$FM` then `$F` lists the card. The sender sends `$FM` when it connects —
that's why its browser saw files while the panel did not.

**Fix:** `panel_fs_ready()` calls **`sdcard_getfs()`** (`sdcard/sdcard.h`; it calls
`sdcard_mount()` when `device.fs == NULL`) before `LIST`, `RUN` and `STAT`. No console
output involved. If it returns NULL: `LIST` replies `[ERR:4]` → UI shows `No SD card`;
`RUN` replies `[RUN_ERR:4]`.

Traps on the way there:

1. `vfs_opendir("/")` is **always non-NULL** — the VFS has a hidden `fs_null` root
   mount that returns an empty directory handle when no card is mounted. Using it as
   a mounted test made LIST reply `[END:0|1]` → `(no files)` forever.
2. `system_execute_line("$FM", hal.stream.write)` was tried first: `$FM` is not
   redirectable so it needs the base stream, and its `ok` reply is written to the
   active output stream (at boot the USB CDC stream). Avoid; `sdcard_getfs()` is the
   proper API.
3. Note the sending of `$FM` while the card is already mounted was seen to drop the
   console connection once — not investigated, not on the path taken.

---

## 6. UI as implemented (summary; see `docs/ui-pages.md`)

* Top level STATUS `[0]` · MPos `[1]` · OPTIONS `[2]`.
  STATUS: SCROLL↓→MPos, SCROLL↑→OPTIONS. MPos: SCROLL↑→STATUS, ↓→OPTIONS, ENTER
  toggles units. OPTIONS: `Actions` / `Jobs` / `Diagnostics` in a two-row scrolling
  window, SCROLL moves the selection, ENTER opens, ESC→STATUS.
* **Jobs**: header `JOBS <dir>` (clipped to `JOBS ..` + last 9 chars when long),
  3-entry window, `>` marker, dirs shown as `name/`, files show a right-aligned size
  (`B` / `K` / `M` one decimal). `..` is a selectable entry. ESC goes up / back.
* **Confirm**: centred `START JOB?`, file name, `Size …` (or `Starting...` /
  `Cannot start: n`), `START=run ESC=back`. START sends RUN; ESC back; ENTER no-op.
* **Job screen**: STATUS with row 3 `S<spindle> <filename>` (name clipped to the
  room); SCROLL / ENTER / jog ignored.
* **Escalation**: STOP in RUN → `!` → HOLD. STOP in HOLD → `CANCEL` request directly
  (no prompt). ESC in HOLD → `Cancel job?` / `Enter=yes  Esc=no` over rows 2–3; ENTER
  (or STOP) cancels, ESC dismisses, START resumes; the prompt auto-closes when the
  state leaves HOLD.
* A very fast double-tap of STOP that still sees RUN on screen just sends another
  feed-hold (ignored in HOLD) — accepted as natural debounce.
* Plugin `[CANCEL_OK]` / `[JOB_END]` / `RUN_OK` handling returns the UI to the main
  screen. Job end or reset → main screen; an alarm shows the banner and STOP can
  reset.

---

## 7. Where the code is

### Teensy plugin `firmware/grblhal/plugin_t41_display/plugin_t41_display.c` (v1.4.3)

| Area | Functions |
|---|---|
| Reply TX (direct LPUART6) | `panel_tx_char`, `panel_tx_str`, `panel_reply_line` |
| Filter | `panel_filetypes[]`, `panel_ext_allowed`, `panel_name_usable` |
| Listing | `panel_list_t`, `panel_list_add`, `panel_scan_flat`, `panel_cmd_list` |
| Mount on demand | `panel_fs_ready` → `sdcard_getfs()` |
| Commands | `panel_cmd_run` (`stream_file`), `panel_cmd_cancel` (`grbl.enqueue_realtime_command(CMD_RESET)`), `panel_cmd_stat`, `panel_dispatch` |
| Request framing | `panel_link_feed` (hex decode state machine: `panel_req_*`, `panel_hex_*`) |
| Hooks | `keypress_preview` calls `panel_link_feed((uint8_t)c)` first; `send_frame_task` emits `[JOB_END]` on the `stream_is_file()` falling edge |
| Includes added | `grbl/settings.h`, `grbl/stream.h`, `grbl/vfs.h`, `sdcard/fs_stream.h`, `sdcard/sdcard.h`, `<ctype.h>` |

The file in the Arduino library
(`%USERPROFILE%\Documents\Arduino\libraries\grblHAL_Teensy4\src\plugins\plugin_t41_display\`) must
be kept in sync with the repo copy — the build uses the library copy.

### RP2040 `firmware/rp2040/ui_firmware/`

| Area | Where |
|---|---|
| Request TX (hex packet), list/run/cancel requests | `ui_pages.cpp` — `link_hex_byte`, `link_send`, `list_request`, `run_request`, `cancel_request` |
| Reply parsing | `handle_line`, `ui_pages_link_poll` (called every `loop()`) |
| Screens | `render_status` (job name / prompt), `render_detail`, `render_options`, `render_diag`, `render_jobs`, `render_confirm`, `render_actions`, `render_wcs`, `ui_pages_render` |
| Navigation / state | `jobs_move`, `jobs_enter`, `enter_jobs`, `path_parent`, `path_join`, `alt_key`, `job_key`, `ui_pages_handle_key` |
| UART RX enable | `keycodes.h`: `KEYCODE_UART_RX_PIN 29`, `keycode_uart_begin()` `setRX(29)` |
| `lcd_puts_pad` fix | `lcd_hd44780.cpp` (latch after NUL, see §9) |
| Main loop | `ui_firmware.ino`: calls `ui_pages_link_poll()`; presses are consumed/forwarded according to `ui_pages_handle_key()` (records `g_key_consumed[]` so release bytes are not sent for consumed presses) |

The status link (`status_link.*`) and the 48-byte frame are untouched.

---

## 8. Limits and caveats

* File names > 40 chars, or containing `?`, `~`, `!`: listed but marked with flags
  bit1 (`UNUSABLE`); ENTER on them does nothing. The controller's `stream_file()`
  would refuse them too.
* Listing is not sorted; order is FatFs readdir order. Hidden entries skipped.
* 3 entries per `LIST` page; the UI re-requests when the selection leaves the window;
  wrap-around by `total`.
* `RUN` while not idle/mounted: plugin returns `[RUN_ERR:<status>]`; the UI shows the
  code. A `RUN` sent from an ALARM state gets no reply (bytes filtered) → timeout 254.
* The request path payload is limited to `PANEL_PATH_MAX` 128 (path ≤ 126 = storage
  limit `MAX_PATHLEN` anyway); length byte is u8; UI buffer 160.
* Long blocking in the preview hook: reply lines are written with TDRE polling; a
  listing page of 3 entries is tens of bytes (a few ms), worst-case names 40 chars.
  Request TX from RP2040: `Serial1.write` is one contiguous write of ≤ ~270 hex chars
  (≈ 23 ms at 115200) for a long path; typical paths are short.
* Flat mode names are full paths; the confirm screen shows them clipped to 20 cols.
* If the card is removed while mounted, listing/`RUN` fail via errors/timeouts — no
  special UI message beyond the generic `SD error`/`No reply`/`Cannot start: n`.
* Soft reset from the panel (STOP in HOLD/cancel prompt/ALARM) is a **convenience**,
  not a safety function. The mains E-stop stays the safety device.
* `STOP` in ALARM/ESTOP sends raw `0x18`; this relies on the keypad plugin's
  whitelist for those states. Re-check if the grblHAL library is updated.

---

## 9. Traps encountered (don't repeat these)

1. **0x00 bytes never reach the preview hook** (`if(keycode)`), so binary request
   packets stall. Use the ASCII-hex framing.
2. **ALARM/ESTOP filters bytes before the preview hook** — packets don't work then;
   raw `0x18` does (whitelisted as CMD_RESET there), packets+CANCEL do in other states.
3. **SD is not automounted**; `vfs_opendir("/")` does not prove it is mounted
   (`fs_null` root); use `sdcard_getfs()`.
4. **`lcd_puts_pad()` read past the string terminator** (`text[i] != '\0' ? text[i] : ' '`
   without stopping at the NUL), so short literals were padded with whatever followed
   them in rodata — the confirm title showed `START JOB? Canno [2]` because
   `"Cannot start: %u"` was placed right after `"START JOB?"`. Fixed by latching at the
   terminator. `START JOB?` is now centred (col 5). Also affected the cancel prompt and
   any short-literal pad use.
5. **Temporary diagnostic firmware** that auto-sent `LIST /` every 2 s reset the
   browser to root — do not leave such self-tests in flashed firmware.
6. `$FM` via `system_execute_line()` writes to the active output stream; not for the
   panel path.

---

## 10. Build / deploy

* Plugin: edit `firmware/grblhal/plugin_t41_display/`, copy
  `plugin_t41_display.c` / `.h` / `_wire.cpp` into
  `%USERPROFILE%\Documents\Arduino\libraries\grblHAL_Teensy4\src\plugins\plugin_t41_display\`,
  build with `arduino-cli compile --fqbn teensy:avr:teensy41` (build path scratch),
  upload from Arduino IDE (or with arduino-cli when the Teensy USB COM port exists).
  `$I` should show `[PLUGIN:T41 Display v1.4.3]`.
* RP2040: `arduino-cli compile --fqbn rp2040:rp2040:waveshare_rp2040_zero <sketch dir>`
  then `upload -p COM13`. Build path was `%TEMP%\dsh-scratch\ui_build`.
* Bring-up tip: the panel's UART0 RX (GP29) is independent of the USB CDC debug port
  (RP2040 `Serial`), so temporary debug prints on `Serial` don't disturb the link.

---

## 11. Not done / possible follow-ups

* Progress percentage on the job screen (`stream_get_job_info()`: `pos/size/line`).
* Sorting the list; nicer long-name display (middle ellipsis).
* A dedicated `[NOMEDIA]` reply vs. the generic `[ERR:4]`; the UI's `[STAT]` reply
  parsing is not used yet (STAT exists for bring-up).
* Physical reset button: not needed — STOP in ALARM/ESTOP covers soft reset, STOP in
  HOLD cancels the job; spare GPIOs GP26/GP27 remain free.
* Documentation reorganisation (planned).
