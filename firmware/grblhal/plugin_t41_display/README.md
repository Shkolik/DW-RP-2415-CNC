# plugin_t41_display

grblHAL plugin for a Teensy 4.1 (i.MXRT1062) motion controller that streams machine
status to an RP2040 UI coprocessor over a **hardware I²C link** (Teensy `Wire2` /
LPI2C4 as master), lets the UI's `SET ORIGIN` key be handled inside grblHAL, and
**(since v1.4.x, 2026-12-24) serves the panel's SD file browser over the keypad UART**:
directory listing, run a file (`stream_file`), cancel (soft reset) and job-end notice.

The wire format, CRC, state codes and keycode alphabet are defined in
[`docs/interface.md`](../../../docs/interface.md) — that document is normative, this plugin
implements section 1.1, 2 and 3.1 of it.

---

## 1. What it does

* Sends one fixed **48 byte** frame every **50 ms** (20 Hz), as **one I²C transaction**.
* Frame: `0xA5`, version `2`, sequence, 24 byte payload, a 16-byte machine-position
  block, `wcs` (active work coordinate system id 0=G54 … 8=G59.3; byte 43, formerly
  reserved `0`), CRC-16/CCITT-FALSE (little endian, over bytes 0..43), two reserved
  bytes.
* Payload: our state code, grblHAL alarm code, `flags_a` (limits / motor fault / probe /
  coolant), `flags_b` (hard & soft limits, jog mode, homed, MPG mode), X/Y/Z/A **work**
  position (WPos) in 0.001 mm, programmed feed rate and spindle RPM. The machine-position
  block carries X/Y/Z/A MPos (same units) for the panel's MPos page.
* Claims the `O` (`0x4F`) keycode from the keypad plugin and enqueues
  `G10 L20 P0 X0 Y0 Z0` through `grbl.enqueue_gcode()`.
* **Panel command link (file browser, v1.4.x):** in `keypress_preview` it first feeds the
  byte to `panel_link_feed()` — packets are framed `0x02 HEX(cmd) HEX(len) HEX(payload)
  HEX(chk)` (ASCII hex so no `0x00` byte ever reaches the keypad, which would swallow
  it), while in a packet every byte is consumed. Replies are text lines written directly
  to LPUART6 TX (`LPUART6->DATA`, polled TDRE) — Teensy pin 1 = JP13 pin 1 —, which
  reaches the RP2040 UART0 RX on GP29 through the **J2.1 ↔ J6.2 jumper**. Commands:
  `PING`, `LIST`, `RUN` (`stream_file()`), `CANCEL`
  (`grbl.enqueue_realtime_command(CMD_RESET)`), `STAT`, `WCS` (enqueue `G5x`, id as
  one payload byte → `[WCS_OK]` / `[WCS_ERR]`); unsolicited `[JOB_END]` when
  `stream_is_file()` falls (sent from the 50 ms frame task). `panel_fs_ready()` mounts
  the SD card on demand via `sdcard_getfs()` (grblHAL does not automount by default).
  Normative protocol: `docs/interface.md` §3.4; design/traps/why: `docs/file-browser.md`.
* Registers an `on_report_options` hook so it shows up in `$I` and accepts the
  `,DISPLAY` opt-in token.
* Counts frames the RP2040 did not acknowledge. That counter is the only link-health
  signal in the plugin and is not reported anywhere — see §3.1.

Nothing else is touched: no per-axis fault logic (the only fault information this machine
has is the global `MOTOR_FAULT` input on ST0 / pin 36, which the core turns into
**alarm 17**), no changes to the stepper or real-time code.

---

## 2. Pins

| Signal | Teensy 4.1 | T41U5XBB | RP2040-Zero |
|---|---|---|---|
| SDA | pin **25** (LPI2C4 SDA) | JP5 pin 4, net `SDA` | GP14 |
| SCL | pin **24** (LPI2C4 SCL) | JP5 pin 5, net `SCL` | GP15 |
| GND | — | JP5 pin 6 | GND |

JP5 is the board's I²C header and the link is a real I²C bus: the Teensy drives it with
its LPI2C4 peripheral (`Wire2`), the RP2040 answers with its I²C1 slave peripheral. Nothing
is bit-banged.

> ⚠ **The net names are not in pin order.** `SDA` is pin 25 and `SCL` is pin 24, the
> opposite of the naive "24 comes first" reading. This matches the Teensy core's own
> LPI2C4 table (`WireIMXRT.cpp`, `i2c4_hardware`: `sda_pins = {25}`, `scl_pins = {24}`)
> and the board schematic. Do not "fix" the numbers.

Pin 41 (JP5 pin 3, net `KPSTR` / `AUXINPUT4`) is **not used by this plugin at all** — the
old SPI build used it as a chip select. The `I2C_STROBE_ENABLE` guard is kept only because
enabling it turns on grblHAL's I²C driver, not because the plugin wants pin 41.

JP5's two signal pins must stay available to this plugin, so **`I2C_ENABLE` and
`I2C_STROBE_ENABLE` must both be 0**; there are `#error` guards for both (and for
`DISPLAY_ENABLE & DISPLAY_I2C`, because `grbl/driver_opts.h` would force `I2C_ENABLE` on
for such a display id and hand pins 24/25 to the driver). The reasoning changed with the
I²C move: the old guard was "the driver would break the link", the new one is "the driver
would claim the same pins and the same LPI2C4 peripheral".

The UART keycode link is separate: `KEYPAD_STREAM 1` = `SERIAL1_PORT 6` = LPUART6 on
Teensy pins 0/1 = the `Ser1` header JP13. See `../patches/`.

---

## 3. The I²C link

* **400 kHz** Fast mode (`Wire2.setClock(400000)`), 7-bit slave address **`0x42`**.
* Init sequence: `Wire2.setSDA(25); Wire2.setSCL(24); Wire2.begin(); Wire2.setClock(400000);`
  — in that order, because `begin()` leaves the peripheral at 100 kHz.
* One frame = `START, 0x84 (0x42 << 1 | W), 48 bytes, STOP`. There is **no
  register/offset byte**: byte 0 of the transfer is the frame's `sync` field.
* 48 data bytes plus the address byte is 441 clocked bits, so a frame is ≈ **1.15 ms** of
  bus time including start/stop and ACK slots — about 2.3 % of a 50 ms period.
* Write only. The master never reads, the slave never transmits, so there is no
  `onRequest` handler and no read-side clock-stretch deadlock.

### 3.1 One transaction, never split

`Wire2.write(frame, 48)` copies into the core's transmit buffer, and
`Wire2.endTransmission()` turns the whole buffer into a single START…STOP transaction. The
important numbers, from the installed core (Teensyduino 1.62.0, `libraries/Wire/`):

| Fact | Where |
|---|---|
| `BUFFER_LENGTH` is **136** | `WireIMXRT.h:35` |
| transmit buffer is `BUFFER_LENGTH + 1` bytes, byte 0 is the address | `WireIMXRT.h:174`, `beginTransmission()` at `WireIMXRT.h:80-84` |
| `write()` truncates at `BUFFER_LENGTH + 1`, i.e. 136 payload bytes | `WireIMXRT.cpp:35-61` |

A 48-byte frame plus the address byte is 49 bytes, so it fits with 88 bytes to spare and
**one 48-byte transaction is what actually goes on the wire**. `plugin_t41_display_wire.cpp`
carries a `static_assert` so that a future core with a smaller buffer fails the build
instead of silently splitting the frame.

### 3.2 Link health

`Wire2.endTransmission()` returns:

| Value | Meaning (in this core) |
|---|---|
| `0` | ACK — address and all 48 bytes went out, STOP issued |
| `2` | NACK — address or data, the core does not distinguish (`WireIMXRT.cpp:134-138`) |
| `4` | no address byte, lost arbitration, bus-idle timeout (16 ms), SCL-stretch timeout, or the 50 ms generic timeout (`WireIMXRT.cpp:99-100, 123-143`) |
| `5` | LPI2C FIFO error (`WireIMXRT.cpp:128-132`) |

`1` and `3` (Arduino's "data too long" / "NACK on data") are **never returned** by the
iMXRT implementation. Any non-zero value is treated as "no link": the plugin increments a
counter and carries on. It does not retry and does not wait for the slave — the next frame
is 50 ms away (interface.md 2.5). Read the counter with `t41_display_link_errors()` from a
debugger; it is deliberately not added to `$I`.

### 3.3 Blocking behaviour

`endTransmission()` is a polled transfer, not a DMA one: the task that calls it waits for
the bus, which for a healthy 48-byte frame is the ~1.15 ms of bus time. It does **not**
disable interrupts, it calls `yield()` in its polling loop, and it is bounded by the core's
own timeouts (16 ms waiting for an idle bus, ~15 ms of permitted SCL stretching, 50 ms for
the transfer), so a dead or absent RP2040 cannot hang the foreground task. The 50 ms task is
re-queued *before* the frame is built and sent, so the frame period does not drift by that
time.

### 3.4 Why there is a `.cpp` file

`plugin_t41_display.c` is C, like every other grblHAL plugin, but `Wire2` is a C++ object.
`plugin_t41_display_wire.cpp` is a 30-line shim holding the three Wire2 calls behind two
`extern "C"` functions. The frame layout, CRC, payload, state mapping and timing all stay
in the C plugin, and the shim has no protocol logic. This is the same pattern the grblHAL
iMXRT1062 driver already uses for SPI (`src/t4_spi.cpp`).

---

## 4. The 50 ms task

`display_init()` queues `send_frame_task` with a 20 ms delay (first frame shortly after
init). The task then:

1. re-queues itself with `task_add_delayed(send_frame_task, NULL, 50)` **before** doing any
   work, so the 50 ms period does not drift by the ~1.15 ms the transaction takes;
2. builds the frame from the live grblHAL state;
3. sends it as one I²C transaction.

It runs from the normal grblHAL foreground task queue, never from an interrupt, so the
stepper/real-time path is unaffected. If a frame is NACKed the plugin does not retry — the
next one is 50 ms away.

---

## 5. Where the data comes from

| Frame field | Source |
|---|---|
| `state` | `state_get()` at init, then the `grbl.on_state_change` hook; mapped to the codes in interface.md 2.3 (grblHAL's `sys_state_t` bits are never sent) |
| `alarm` | `sys.alarm` (`alarm_code_t`), 0 outside ALARM/ESTOP, 17 = `Alarm_MotorFault` |
| `flags_a` limits | `limit_signals_merge(hal.limits.get_state())` |
| `flags_a` motor fault | `hal.control.get_state().motor_fault` (the ST0 input) |
| `flags_a` probe | `hal.probe.get_state().triggered` |
| `flags_a` flood/mist | `hal.coolant.get_state()` |
| `flags_b` hard limits | `settings.limits.flags.hard_enabled` |
| `flags_b` soft limits | `settings.limits.soft_enabled.mask` |
| `flags_b` jog mode | `keypad.on_jogmode_changed` hook (fast/slow/step) |
| `flags_b` homed | `sys.homed` against `sys.homing` (all axes that have homing enabled are homed) |
| `flags_b` MPG mode | `sys.mpg_mode` |
| payload X/Y/Z/A (WPos) | `system_convert_array_steps_to_mpos(mpos, sys.position)` gives MPos in mm; `wpos[i] = mpos[i] - gc_get_offset(i, true)` (the core's WPos formula), mm × 1000 |
| `mpos` block (MPos) | `mpos[]` from the same conversion, mm × 1000 |
| `feed` | `gc_state.feed_rate` — the programmed feed rate, always mm/min (the parser converts imperial F words) |
| `spindle` | `spindle_get(-1)->param->rpm_overridden` while the spindle is on, else 0 |

`gc_state.feed_rate` is deliberately the *programmed* rate, per interface.md 2.2. If the
UI ever wants the rate actually being executed, `st_get_realtime_rate()` is the drop-in
replacement (that is what the core I2C display plugin uses).

---

## 6. How to enable it

In `my_machine.h` (see `../patches/my_machine.h.patch`):

```c
#define BOARD_T41U5XBB                 // the board this plugin is wired for
#define USB_SERIAL_CDC          2      // USB console (already the default)
#define KEYPAD_ENABLE           2      // keypad plugin, serial stream mode
#define KEYPAD_STREAM           1      // see below - must not be the USB console
#define DISPLAY_ENABLE          250    // 250 = local/custom id for this plugin
#define MOTOR_FAULT_ENABLE      1      // ST0 (pin 36) -> alarm 17
#define SERIAL1_PORT            6      // LPUART6 = pins 0/1 = JP13 "Ser1"
#define SERIAL_PORT             5      // see ../patches/README.md
```

and leave `I2C_ENABLE` / `I2C_STROBE_ENABLE` off (that is the default). The plugin
`#error`s if either is on, because grblHAL's I²C driver would claim the same two pins.

**`DISPLAY_ENABLE 250` is a local/custom id.** The ids registered with grblHAL are
`DISPLAY_I2C_INTERFACE` (9), `DISPLAY_I2C_LEDS` (17) and `DISPLAY_I2C_OLED_1` (33) — see
`grbl/plugins.h`. Using one of those builds grblHAL's own display plugin instead. 250
also has bit 0 clear, so it does not trigger the `(DISPLAY_ENABLE & DISPLAY_I2C)` path in
`grbl/driver_opts.h` that would switch `I2C_ENABLE` on.

`KEYPAD_STREAM` must be set explicitly: with `USB_SERIAL_CDC` the default is stream 0,
the USB console, and the keypad plugin would consume the command channel. On this machine
the console is Ethernet (see `../patches/README.md`), which makes it worse rather than
better: stream 0 is a USB port nobody is talking to, so the keypad would appear dead while
the Ethernet console kept working.

### Build integration

`CMakeLists.txt` follows the OLED plugin convention (an INTERFACE library exporting the
sources and this directory as an include dir), now with both
`plugin_t41_display.c` and `plugin_t41_display_wire.cpp`.

For the PlatformIO build in `iMXRT1062/grblHAL_Teensy4` (`src_dir = src`,
`src_filter = +<src/*>` — only files directly in `src` are compiled) copy
`plugin_t41_display.c`, `plugin_t41_display.h` **and `plugin_t41_display_wire.cpp`** into
that `src` directory. The `.cpp` is picked up automatically, exactly like the driver's own
`t4_spi.cpp`; it needs C++17, which the Teensy 4 core already requires for every C++ TU
(`IntervalTimer.h` uses `if constexpr` and `std::is_arithmetic_v`). The
`#include "keypad/keypad.h"` in the plugin resolves against the same `src` include root.
`display_init()` is called by `grbl/plugins_init.h` when `DISPLAY_ENABLE` is non-zero, so
no other file has to be edited.

---

## 7. The `O` key

`O` (`0x4F`) is claimed through the keypad plugin's `keypad.on_keypress_preview` hook:

* the hook previously installed (if any) is called first and its verdict is respected;
* on `O` the line `G10 L20 P0 X0 Y0 Z0` is passed to `grbl.enqueue_gcode()` and the hook
  returns `true` so the keypad plugin ignores the key. This is "set origin" / "Zero all
  axes": `P0` is the active work coordinate system, whose offset is set so the current
  position reads X0 Y0 Z0. No axis moves;
* every other keycode returns `false` and is handled by the keypad plugin as usual.

`keypad.c` drops every key except `?`, `~`, `0x18`, `0x8B`, `X` and `H` while in ALARM or
ESTOP **before** the preview hook runs, so set-origin cannot be triggered from an alarm —
and, for the same reason, panel command packets are not processed in ALARM/ESTOP (the
panel then uses the whitelisted raw `0x18` = CMD_RESET from its STOP key instead).
`protocol_enqueue_gcode()` additionally refuses a new line unless the state is idle, jog,
alarm or tool change; a refused line is silently dropped here (there is nothing useful to
display on a 4-line panel).

`display_release()` restores all hooks (and only if they still point at this plugin).

---

## 8. Things to check on hardware

* Scope SDA/SCL: 400 kHz expected, 9 clocks per byte and a clean STOP. On the first
  transaction the RP2040 must ACK address `0x42`; with the RP2040 held in reset the ACK
  disappears and `t41_display_link_errors()` climbs.
* `$I` should list `[T41 Display]` with `1.4.3 - (I2C status link)`, and `$I+`/`$I-`
  should show the `,DISPLAY` option.
* Pin 41 is no longer touched: `$pins` still lists it as an aux input (`Aux4`) because the
  driver's pin table is static, but the plugin no longer configures it or drives it.
* Both 2.2 kΩ pull-ups are on the daughter board and go to 3V3_T41, so the bus idles high
  and the Teensy can still address the RP2040 even if the RP2040 is held in reset.
* After a reset the first frame is sent ~20 ms after `display_init()`, before homing or
  position is meaningful — the UI should treat frames as best-effort until it sees a
  stable sequence number.
