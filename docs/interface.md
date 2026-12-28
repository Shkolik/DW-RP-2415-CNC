# Interface specification — Teensy 4.1 ⇄ RP2040 UI coprocessor

Status: **normative**. Both the grblHAL plugin (`firmware/grblhal/plugin_t41_display/`) and the
RP2040 firmware (`firmware/rp2040/ui_firmware/`) implement this document. Change it here first.

Physical layer, frame layout, checksum, keycode alphabet and timing all live in this file.

---

## 1. Physical links

Two independent links between the T41U5XBB and the daughter board. Both are 3.3 V logic.
**Common ground is mandatory** — the boards are on the same 5 V/GND distribution.

### 1.1 I²C status link (Teensy master → RP2040 slave)

| Signal | Teensy 4.1 | T41U5XBB connector | RP2040-Zero | Direction |
|---|---|---|---|---|
| SDA | pin 25 (LPI2C4 SDA) | JP5 pin 4 ("SDA" net) | GP14 (I2C1 SDA) | Teensy → RP2040 (write only) |
| SCL | pin 24 (LPI2C4 SCL) | JP5 pin 5 ("SCL" net) | GP15 (I2C1 SCL) | Teensy → RP2040 |
| GND | — | JP5 pin 6 | GND | common |

- **JP5 is the board's I²C header, used as an I²C bus.** Both ends use a hardware
  peripheral: Teensy `Wire2` (LPI2C4) as master, RP2040 `Wire1` (I²C1) as slave.
- `I2C_ENABLE` **and** `I2C_STROBE_ENABLE` stay **0** in the Teensy build: the plugin
  drives LPI2C4 through `Wire2` directly rather than through grblHAL's I²C driver. If
  either were enabled the driver would claim pins 24/25 (and the driver-side strobe would
  take pin 41).
- **400 kHz** (Fast mode). `Wire2.setClock(400000)`. A 48-byte frame is 432 clocked bits
  plus start/stop/address overhead ≈ **1.15 ms**.
- **Slave address `0x42`** (7-bit). Chosen clear of 0x50 (EEPROM), 0x49 (grblHAL keypad)
  and 0x3C/0x3D (OLED).
- Each frame is one complete transaction: `START, 0x84 (addr<<1|W), 48 bytes, STOP`.
  There is no register/offset byte — byte 0 of the transfer is the frame's `sync`.
- **Write only.** The master never reads and the slave never transmits, so there is no
  `onRequest` handler and no clock-stretch deadlock on a read.
- The slave may **stretch SCL** (the RP2040 acknowledges late while busy); the master
  honours stretching, and the 400 kHz figure is a ceiling, not a guarantee.
- **2.2 kΩ pull-ups to 3.3 V** on the daughter board, on both SDA and SCL.
- **Link health comes free:** `Wire2.endTransmission()` returns non-zero when the slave
  does not acknowledge. That is a direct "the RP2040 is alive" signal — there is no
  equivalent on the old SPI link.

### 1.2 UART link (RP2040 ↔ Teensy — keycodes and panel commands)

| Signal | Teensy 4.1 | T41U5XBB connector / jumper | RP2040-Zero | Direction |
|---|---|---|---|---|
| TX (panel → Teensy) | pin 0 (RX1) | JP13 pin 2 | GP28 (UART0 TX) | RP2040 → Teensy |
| return TX (Teensy → panel) | pin 1 (TX1) | JP13 pin 1 → **jumper J2 pin 1 ↔ J6 pin 2** | GP29 (UART0 RX) | Teensy → RP2040 |
| GND    | —          | JP13 pin 4 | GND | common |

- 115200 baud, 8 data bits, no parity, 1 stop bit, no flow control. RP2040 side:
  `Serial1.setTX(28); Serial1.setRX(29); Serial1.begin(115200);` (both valid UART0
  alternates).
- **Return wire** (added with the file browser): Teensy pin 1 = LPUART6 TX has no net
  on the daughter board. J2 pin 1 is that pin and J6 pin 2 is net GP29; a 3 mm wire
  jumper joins them, no PCB change. Without the jumper request packets still go out
  but no reply line ever arrives (the panel shows `No reply`).
- **RP2040 → Teensy:** normally single keycode bytes, one per key press/release
  (§3.1). In addition the panel sends **framed command packets** for the SD file
  browser over the same wire (§3.4).
- The Teensy side is grblHAL's **keypad plugin in serial-stream mode**
  (`KEYPAD_ENABLE 2`, `KEYPAD_STREAM 1`). It consumes ordinary bytes as raw keycodes.
  **A plain ASCII text character is a keycode** (`L`, `R`, `H`, `O`, `m`, ...) — never
  send text, logs, prompts, keepalives or newlines as plain bytes on this link.
  Command packets are hidden behind the `0x02` marker (§3.4): every byte up to the end
  of the packet is an ASCII hex digit and is swallowed by the display plugin in
  `keypad.on_keypress_preview` before the keypad switch sees it.
- **Teensy → RP2040:** plain text reply lines from the display plugin, CRLF
  terminated, written directly to LPUART6 TX (`LPUART6->DATA` with TDRE polling). The
  grblHAL serial driver enabled the transmitter when the keypad plugin claimed
  LPUART6; the display plugin cannot reopen the stream (`serial1Init()` returns NULL
  once claimed) and does not re-configure the UART. The keypad stream is not in
  grblHAL's output connections, so no other output shares this wire.

---

## 2. Status frame

One frame is **48 bytes, fixed length, no variable-length payload** — protocol
version **2**. Fixed length lets the slave use a plain 48-byte receive buffer and makes
resynchronisation trivial.

### 2.1 Layout

| Offset | Size | Field | Notes |
|---|---|---|---|
| 0 | 1 | `sync` | always `0xA5` |
| 1 | 1 | `version` | protocol version, currently `0x02` |
| 2 | 1 | `seq` | 0–255, increments every frame, wraps |
| 3 | 24 | `payload` | see 2.2; the X/Y/Z/A in it are the WORK position |
| 27 | 16 | `mpos` | machine position block: MPos X, Y, Z, A as `i32`, 0.001 mm each (X at 27, Y at 31, Z at 35, A at 39) |
| 43 | 1 | `wcs` | active work coordinate system: `0`=G54, `1`=G55, `2`=G56, `3`=G57, `4`=G58, `5`=G59, `6`=G59.1, `7`=G59.2, `8`=G59.3 (was reserved `0`) |
| 44 | 2 | `crc` | CRC-16/CCITT-FALSE, little endian, over bytes 0–43 |
| 46 | 2 | reserved | `0x00` |

Total 48 bytes. All multi-byte integers are **little endian**.

Version 2 (this protocol) replaced version 1 (32 bytes, machine position only, CRC over
bytes 0–27). Both ends must be flashed together: the RP2040 shows `BAD VERSION` on
page 0 when it receives a structurally valid frame whose version byte is not 2.

### 2.2 Payload

| Offset (in payload) | Type | Field | Meaning |
|---|---|---|---|
| 0 | `u8` | `state` | machine state code, table 2.3 |
| 1 | `u8` | `alarm` | grblHAL alarm code (0 = none); `17` = motor fault |
| 2 | `u8` | `flags_a` | bit0 X limit, bit1 Y limit, bit2 Z limit, bit3 A limit, bit4 **motor fault**, bit5 probe, bit6 flood, bit7 mist |
| 3 | `u8` | `flags_b` | bit0 hard limits on, bit1 soft limits on, bit2–3 jog mode (0 fast, 1 slow, 2 step), bit4 machine homed, bit5 MPG mode, bit6–7 jog distance modifier index (0 = ×1, 1 = ×0.1, 2 = ×0.01; 3 unused) |
| 4 | `i32` | `x` | X **work position** (WPos), units of 0.001 mm (µm) |
| 8 | `i32` | `y` | Y work position |
| 12 | `i32` | `z` | Z work position |
| 16 | `i32` | `a` | A work position (0 on a 3-axis machine) |
| 20 | `u16` | `feed` | programmed feed rate, mm/min (clamp to 65535) |
| 22 | `u16` | `spindle` | spindle speed, RPM (clamp to 65535), 0 = stopped |

Positions are millimetres × 1000.

**Work position (payload `x/y/z/a`).** `WPos = MPos − work offset`; the offset is
G5x + G92 + tool length, i.e. grblHAL's `gc_get_offset(idx, true)` — the same
subtraction the core makes for `WPos` status reports. The STATUS page shows the work
position, so SET ORIGIN (`G10 L20 P0 X0 Y0 Z0`) makes it read 0.000.

**Machine position (`mpos` block, bytes 27–42).** Four `i32` values in the same
0.001 mm units:

| Offset in frame | Field |
|---|---|
| 27 | MPos X |
| 31 | MPos Y |
| 35 | MPos Z |
| 39 | MPos A (0 on a 3-axis machine) |

`MPos` is the value grblHAL works in after `system_convert_array_steps_to_mpos()`; the
`MPos` page (page 1) shows this block. It does not move when the work origin is set.

The Teensy does the conversion, the work-offset subtraction and fills both blocks; the
RP2040 only formats. Inch/millimetre display is an RP2040-side choice and does not change
the wire format.

`i32` at 0.001 mm gives ±2 147 483.647 mm, which is ample.

**Work coordinate system id (`wcs`, frame byte 43).** The id is grblHAL's
`gc_state.modal.g5x_offset.id` for the active G5x system: 0 = G54 … 5 = G59, then the
three extended systems G59.1/G59.2/G59.3 = 6..8 (the driver's COMPATIBILITY_LEVEL 0 has
all nine). The RP2040 shows it on the Select WCS screen. The byte was reserved (always
`0`) in the first v2 release; an old plugin therefore reads as G54 in a new UI. Flash
both ends together as for the rest of the version-2 protocol.

### 2.3 State codes

These are **our own** codes, not grblHAL's `sys_state_t` enum, so that the two firmwares
can be updated independently.

| Code | Name | Display text |
|---|---|---|
| 0 | Idle | `IDLE` |
| 1 | Alarm | `ALARM` |
| 2 | Check mode | `CHECK` |
| 3 | Homing | `HOME` |
| 4 | Jog | `JOG` |
| 5 | Running | `RUN` |
| 6 | Hold / feed hold | `HOLD` |
| 7 | Safety door | `DOOR` |
| 8 | Sleep | `SLEEP` |
| 9 | Emergency stop | `ESTOP` |
| 10 | Tool change | `TOOL` |
| 11 | Offline | `OFFLINE` |

Code 11 is sent by the RP2040 only (locally generated when the link is dead), never by
the Teensy.

### 2.4 CRC-16/CCITT-FALSE

Standard "CRC-16/CCITT-FALSE": polynomial `0x1021`, initial value `0xFFFF`, input not
reflected, output not reflected, no final XOR. Transmission order: low byte first.

Reference implementation (identical in both firmwares):

```c
static uint16_t crc16_ccitt_false(const uint8_t *data, size_t len)
{
    uint16_t crc = 0xFFFF;
    while (len--) {
        crc ^= (uint16_t)(*data++) << 8;
        for (uint8_t i = 0; i < 8; i++)
            crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
    }
    return crc;
}
```

Check value: `crc16_ccitt_false("123456789", 9) == 0x29B1` (verified).

### 2.5 Golden test frame

Both implementations should reproduce this frame byte-for-byte. It is the unit test for
the encoder and the decoder:

IDLE, no alarm, no flags_a, homed (flags_b bit4), **work** position X = 123.456 mm,
Y = −78.900 mm, Z = 0, A = 0, feed = 1200 mm/min, spindle = 8000, seq = 0;
**machine** position X = 133.456 mm (X work offset = +10.000 mm), Y = −78.900 mm,
Z = 0, A = 0.

```
a5 02 00  00 00 00 10  40 e2 01 00  cc cb fe ff  00 00 00 00
00 00 00 00  b0 04 40 1f  50 09 02 00  cc cb fe ff  00 00 00 00
00 00 00 00  00  ad 7b  00 00
```

- payload (bytes 3..26): `00 00 00 10 40 e2 01 00 cc cb fe ff 00 00 00 00 00 00 00 00 b0 04 40 1f`
  (x/y/z/a here are the WORK position)
- mpos block (bytes 27..42): `50 09 02 00 cc cb fe ff 00 00 00 00 00 00 00 00`
  (X = 133456, Y = −78900, Z = 0, A = 0)
- byte 43 `wcs`: `00` = G54 (the example's active work coordinate system)
- CRC (bytes 44..45, little endian): `ad 7b` → `0x7BAD`
- bytes 46..47 reserved: `00 00`

`y = −78900` is `0xFFFECBCC`, transmitted as `cc cb fe ff` — a good endianness and
sign-extension test.

### 2.5 Timing and error handling

- Teensy sends a frame every **50 ms** (20 Hz). Not faster: the RP2040 screen only
  refreshes at 4–5 Hz, and 20 Hz leaves headroom for retries.
- RP2040 rules:
  - A frame is accepted only if `sync == 0xA5`, `version == 2` and the CRC matches.
  - The slave reassembles **per I²C transaction**: `onReceive` delivers exactly the bytes
    of one transaction. A transaction shorter than 48 bytes (master reset mid-frame,
    glitch) is discarded whole and counted as bad — it can never be spliced onto the next
    one, because every transaction starts a fresh buffer.
  - On CRCs error, drop the frame silently and keep the previous data.
  - If no valid frame has arrived for **500 ms**, the RP2040 sets state = 11 (`OFFLINE`)
    and displays the last known values greyed/dimmed (inverted marker `!`).
  - On the first valid frame after OFFLINE, force a full screen redraw.
- The Teensy treats a non-zero `Wire2.endTransmission()` (slave NACK, i.e. RP2040 absent,
  held in reset, or not yet initialised) as "no link" and simply carries on; the next frame
  is 50 ms away. It never blocks waiting for the slave.
- The Teensy never retries a frame.

---

## 3. UART keycode alphabet

The RP2040 sends **single bytes**, chosen from grblHAL's keypad-plugin alphabet. The
alphabet is not ours to invent: these are the exact characters `keypad.c`
(`keypad_process_keypress`) switches on, plus the realtime command characters.

### 3.1 Keys that act on the controller

| Panel key | Byte | Effect inside grblHAL |
|---|---|---|
| `START` | `0x7E` `~` | `CMD_CYCLE_START` — cycle start / resume |
| `STOP` | `0x21` `!` | `CMD_FEED_HOLD` — feed hold |
| `HOME` | `0x48` `H` | `$H` — run homing cycle |
| *(Actions → Unlock)* | `0x58` `X` | keypad plugin's built-in Unlock case: runs `$X`. `keypad.c` whitelists `X` in ALARM/ESTOP as well, so this works from the Actions menu there. |
| *(Actions → Toggle mist)* | `0x4D` `M` | keypad plugin's built-in mist override: `enqueue_coolant_override(CMD_OVERRIDE_COOLANT_MIST_TOGGLE)` flips mist. The core applies it in IDLE, RUN or HOLD only. |
| *(Actions → Toggle flood)* | `0x43` `C` | keypad plugin's built-in flood override: `enqueue_coolant_override(CMD_OVERRIDE_COOLANT_FLOOD_TOGGLE)` flips flood. Same IDLE/RUN/HOLD condition. |
| `SET ORIGIN` | `0x4F` `O` | claimed by the display plugin → enqueue `G10 L20 P0 X0 Y0 Z0`: zero all axes in the active work coordinate system (current position becomes X0 Y0 Z0; nothing moves) |
| `F1` | `0x68` `h` | cycle jog mode (fast → slow → step) |
| `F2` | `0x6D` `m` | cycle jog distance modifier (×1 → ×10 → ×100) |
| `left` | `0x4C` `L` | jog X− |
| `right` | `0x52` `R` | jog X+ |
| `up` | `0x46` `F` | jog Y+ |
| `down` | `0x42` `B` | jog Y− |
| `UP` (Z up) | `0x55` `U` | jog Z+ |
| `DN` (Z down) | `0x44` `D` | jog Z− |

Jog keys are **held**: send the jog byte once on press, and `0x18` (`CAN`) on release.
`keypad.c` maps `0x18` onto "key released → cancel jog", which is exactly the desired
behaviour and is why a release byte exists at all.

**`0x18` and soft reset.** `keypad_enqueue_keycode` intercepts `0x18` as jog-cancel
only while the state is **not** ALARM/ESTOP. In ALARM/ESTOP the byte is passed on and
`keypad_process_keypress` whitelists `CMD_RESET`, so `0x18` reaches
`grbl.enqueue_realtime_command(CMD_RESET)` — a soft reset. The RP2040 uses exactly
this: on **any screen while the controller state is ALARM or ESTOP, `STOP` sends the
single raw byte `0x18`** instead of `!` (`docs/ui-pages.md` §10). Outside those states a
raw `0x18` is jog-cancel, never a reset.

**Cancel / reset while not in alarm** goes through the display plugin's `CANCEL`
command (§3.4): the RP2040 sends the packet, the plugin answers `[CANCEL_OK]` and
calls `grbl.enqueue_realtime_command(CMD_RESET)` directly. The panel does this on
`STOP` while the job screen shows HOLD (second press) and on `ENTER` in the ESC cancel
prompt (`docs/ui-pages.md` §8). In ALARM/ESTOP the keypad plugin would drop the packet
bytes before the preview hook, hence the raw `0x18` path above. The physical Halt
input is an E-stop-class input that itself needs a reset after clearing; it is not a
soft-reset input. Soft reset from the panel is a convenience, not a safety function —
the mains E-stop / Halt path stays independent of the panel firmware.

`OPTIONS → Actions → Reset` uses the same two routes: in ALARM/ESTOP it sends the raw
`0x18`, while in every other state it sends the `CANCEL` request (`[CANCEL_OK]` returns
the UI to STATUS). The STOP-key behaviour above is unchanged.

### 3.2 Keys that stay local to the RP2040

`ENTER`, `ESC`, `SCROLL up`, `SCROLL down` are **never sent as keycodes**. They drive
the UI screens (screen select, menu/list navigation, units toggle, confirm screen,
cancel prompt) entirely inside the RP2040. While a job is active `SCROLL`, `ENTER` and
the jog keys are also consumed; on the OPTIONS / Actions / WCS / Jobs / confirm / Diagnostics screens
all keys other than the navigation ones are consumed (`docs/ui-pages.md` §11).

### 3.3 Rules

- Send a jog byte **at most once per press** (repeat/jog-continuous is handled by grblHAL
  as a long jog; do not stream repeats).
- Never send a bare byte that is not in the table above (or command framing, §3.4).
  In particular never send `$`, `\r`, `\n`, `?` or plain ASCII text outside a packet.
- If the keypad scan detects a stuck key (`> 30 s` held), send `0x18` once and ignore the
  key until it is released.
- There is no acknowledgement and no retry: a lost keycode is a missed keypress.

### 3.4 Panel command link (SD file browser)

Used by the RP2040 screen firmware and the display plugin (`plugin_t41_display.c`,
`panel_*` functions; panel side `ui_pages.cpp`, `link_send` / `handle_line`). The
status frame (v2) is unchanged.

**Requests — RP2040 → plugin, keypad UART (GP28 → Teensy pin 0):**

```
0x02  HEX(cmd)  HEX(len)  HEX(payload[len])  HEX(chk)
```

- `HEX(x)` = two uppercase ASCII hex digits per logical byte.
- Logical bytes: `cmd`, `len` (0–140), payload, and `chk` = XOR of `cmd`, `len` and
  every payload byte.
- **Why hex:** the keypad plugin only calls `keypad.on_keypress_preview` for a
  non-zero keycode (`if(keycode) { ... preview ... }`); a `0x00` byte is dropped
  silently. A raw binary packet with a zero byte (the LIST start index `00 00`, or a
  zero checksum) therefore stalls. Every byte after the `0x02` marker is a printable
  ASCII hex digit, so nothing on the wire is ever zero. A `0x02` inside a packet
  restarts the packet.
- The display plugin feeds each byte to `panel_link_feed()` at the top of its
  `keypress_preview` hook before chaining to the previous hook. While a packet is in
  progress (after `0x02`) it returns `true` and the byte is swallowed; the keypad
  switch never sees it. A non-hex byte aborts the packet (state reset, byte returned
  to normal keypad processing). A partial packet times out after 120 ms.
- In ALARM/ESTOP `keypad_process_keypress` returns before the preview hook for these
  bytes, so command packets are not processed then (the panel uses raw `0x18` for
  STOP there, §3.1).

| cmd | name | payload | reply |
|---|---|---|---|
| 1 | `PING` | — | `[PONG]` |
| 2 | `LIST` | `start_lo start_hi` (u16 LE) + `path` bytes, e.g. `/` or `/sdfsdf` | up to 3 × `[E:<flags>|<size>|<name>]`, then `[END:<total>|<hier>]` |
| 3 | `RUN` | `path` bytes, absolute e.g. `/test/left_wing_FG2.gcode` | `[RUN_OK]` or `[RUN_ERR:<status>]` |
| 4 | `CANCEL` | — | `[CANCEL_OK]`, then soft reset |
| 5 | `STAT` | — | `[STAT:<mounted>|<hier>|<streaming>]` |
| 6 | `WCS` | one byte: work coordinate system id, `0`=G54 … `8`=G59.3 | `[WCS_OK]` or `[WCS_ERR]` |

**Replies — plugin → RP2040, LPUART6 TX (Teensy pin 1 → jumper → GP29):** plain text
lines, `\r\n` terminated, assembled by the RP2040 until `\n`.

- `[E:<flags>|<size>|<name>]` — one listing entry. `flags`: bit0 = directory,
  bit1 = file not runnable (name > 40 chars or contains `? ~ !`). `size` = byte count
  (0 for directories). `name` = bare entry name in hierarchical mode, full path for
  files in flat mode, `..` for the parent entry.
- `[END:<total>|<hier>]` — end of the `LIST` page. `total` = entries in the whole
  directory (the page carries at most 3); `hier` = current
  `settings.fs_options.hierarchical_listing`.
- `[RUN_OK]` / `[RUN_ERR:<n>]` — result of `stream_file(state_get(), path)` (`n` is
  grblHAL's `status_code_t`; `1` bad path length, `4` file system not mounted and
  mount failed, `99` built without FS).
- `[CANCEL_OK]` — sent first, then `grbl.enqueue_realtime_command(CMD_RESET)`.
- `[STAT:<mounted>|<hier>|<streaming>]` — mount state (after a `sdcard_getfs()`
  attempt), listing mode and `stream_is_file()`.
- `[WCS_OK]` — the G5x selection g-code (`gc_coord_system_to_str(id)`) was accepted by
  `grbl.enqueue_gcode()`; nothing moves. The new active system shows up in the status
  frame's `wcs` byte (2.1) and on the Select WCS screen.
- `[WCS_ERR]` — unknown id, or the core refused the line (a line is pending, or the
  state is not idle / jog / alarm / tool change). The active system is unchanged.
- `[ERR:<n>]` — bad request / unknown command: `0` unknown command, `1` short LIST,
  `2` path too long, `3` checksum mismatch, `4` `LIST` after the on-demand mount
  failed.
- Unsolicited `[JOB_END]` — emitted from the display plugin's 50 ms frame task when
  `stream_is_file()` changes from true to false (program end, error, abort, reset).

**Listing (plugin side):**

- `LIST` walks the file system with `vfs_opendir` / `vfs_readdir` from the request's
  `start` index; only the 3 entries of that window are sent, `total` counts all.
  Order is the SD `readdir` order (not sorted); hidden entries skipped.
- Hierarchical mode on: directories are entries; for any path other than `/` a
  synthetic `..` entry is emitted first. Entries are bare names.
- Flat mode: recursive scan (depth 10), files only, reported as full paths.
- File filter = `fs_stream.c` `filetypes[]` (duplicated in the plugin, keep in sync):
  `nc ncc ngc cnc gcode txt text tap macro` (extension ≤ 5 chars, case-insensitive).
  Usability mirrors `fs_stream.c` `filename_valid()` (≤ 40 chars, no `? ~ !`).
- Paths are absolute; the plugin does not touch the console CWD.

**SD mount on demand.** grblHAL does not automount by default
(`DEFAULT_FS_SD_AUTOMOUNT Off`; this controller's `$650 = 4` = hierarchical listing
only, `sd_mount_on_boot = 0`). A sender normally sends `$FM` on connect. The plugin
calls **`sdcard_getfs()`** (SD plugin API; it calls `sdcard_mount()` when
`device.fs == NULL`) before `LIST`, `RUN` and `STAT`. Two traps that were hit:

- `vfs_opendir("/")` is **not** a mounted test: the VFS keeps a hidden `fs_null` root
  mount that returns an (empty) directory handle while no card is mounted.
- Do not call `system_execute_line("$FM", hal.stream.write)` from the panel path:
  `$FM` is not redirectable and its `ok` reply goes to the active output stream (at
  boot the USB CDC stream), not to the panel link.

---

## 4. Versioning

`version` is bumped when either the frame layout or the keycode table changes
incompatibly. Both firmwares refuse to operate across a version mismatch:

- RP2040 displays `BAD VERSION` in place of the status line and keeps showing the link
  as up (so the frame format is demonstrably working).
- The Teensy plugin is not required to do anything; the RP2040 is the only consumer.
- The panel command link (§3.4) is versioned by the plugin / RP2040 firmware pair
  (`$I` reports e.g. `T41 Display v1.4.3`); it is independent of the status frame
  version and of the keycode alphabet. The status frame stayed at protocol version 2
  when the file browser was added.

The `wcs` byte at offset 43 was a reserved zero byte in the first v2 release; since
2026-12-24 it carries the active work coordinate system (2.1). That is not a layout
change and does not bump the version, but an old plugin sends `0` there, which a new UI
would read as G54 — flash both ends together.
