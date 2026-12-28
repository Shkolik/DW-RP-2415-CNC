# grblHAL configuration patches

Two base unified diffs against the unmodified grblHAL Teensy 4.x driver (verified against
the 1.1.7 library in the checkout used for this machine, 2026-12-24), plus **optional
backlash diffs** that compile in native backlash compensation and fix its stop/abort
direction resync. The driver checkout stays unmodified:
`../install_arduino_library.ps1` applies the base patches to a scratch copy and installs
the result as the `RP-2415_T41U5XBB` Arduino library. `../INSTALL.md` describes that route
and the manual (any OS) one.

The base diffs were generated from the real files and verified to apply cleanly:

```
# from the grblHAL Teensy 4.x checkout (here a sibling of this project, ../iMXRT1062/grblHAL_Teensy4)
git apply -p1 "..\..\DW RP-2415 CNC\firmware\grblhal\patches\my_machine.h.patch"
git apply -p1 "..\..\DW RP-2415 CNC\firmware\grblhal\patches\T41U5XBB_map.h.patch"
```

(Adjust the relative path if your grblHAL checkout sits elsewhere.)

(they touch `src/my_machine.h` and `src/boards/T41U5XBB_map.h`, so `-p1` from the driver
root; a plain `patch -p1` works too). All four patch files are LF-only and ASCII/cp1252
clean, the patches preserve that.

The optional backlash diffs are applied only when the installer is given
`-EnableBacklashCompensation`. They touch core files and do not depend on the other
patches:

```
git apply -p1 "..\..\DW RP-2415 CNC\firmware\grblhal\patches\backlash_compensation.patch"
git apply -p1 "..\..\DW RP-2415 CNC\firmware\grblhal\patches\backlash_direction_fix.patch"
```

Both are standalone patches against the unmodified driver.

---

## my_machine.h.patch

| Change | Verified against |
|---|---|
| `#define BOARD_T41U5XBB` (was commented out) | `src/driver.h:106-107` selects `boards/T41U5XBB_map.h` for this symbol |
| `#define KEYPAD_ENABLE 2` (serial stream mode) | `src/keypad/keypad.c:24` builds for `KEYPAD_ENABLE > 0 && <= 2`; the `2` branch is `keypad.c:484-553` |
| `#define KEYPAD_STREAM 1` | `src/grbl/driver_opts2.h:410-417`: with `USB_SERIAL_CDC` the default would be `0`, i.e. the USB console stream. Stream 1 is the second UART (`uart.c:361-386`, `.instance = 1`) |
| `#define DISPLAY_ENABLE 250` | `src/grbl/plugins_init.h:226-229` calls `display_init()` when non-zero; 9/17/33 are `DISPLAY_I2C_INTERFACE`/`DISPLAY_I2C_LEDS`/`DISPLAY_I2C_OLED_1` in `src/grbl/plugins.h:177-179`. 250 also has bit 0 (`DISPLAY_I2C`) clear, so it does not force `I2C_ENABLE` on |
| `#define MOTOR_FAULT_ENABLE 1` | `src/boards/T41U5XBB_map.h:157-159` maps it to `AUXINPUT0_PIN` (36, ST0); `src/grbl/pin_bits_masks.h:158-159` binds the input |
| `#define SERIAL1_PORT 6` | `src/uart.c:255-279`: `SERIAL1_PORT == 6` is LPUART6 on RX 0 / TX 1 — the T41U5XBB `Ser1` header JP13. `SERIAL1_PORT == 1` (the board map default) is LPUART1 on pins 25/24 (`uart.c:203-227`) |
| `#define SERIAL_PORT 5` | **not in the original change list — required, see below** |
| `#define ETHERNET_ENABLE 1` | The console runs over Ethernet. Was set in the running Arduino library but missing from the earlier patch. |
| `#define SDCARD_ENABLE 2` | SD card + FS stream; the panel's SD file browser is built on it (`docs/file-browser.md` §3). |
| `#define HOMING_PULLOFF_ENABLE 1` | Per-axis homing pulloff distance settings. |
| `#define TELNET_ENABLE 1`, `#define WEBSOCKET_ENABLE 1` | Ethernet console services (they sit inside `#if ETHERNET_ENABLE`). |
| `#define NETWORK_IPMODE 0` | Static IP (default `192.168.5.1`) — this machine's network setting. |
| `#define USB_SERIAL_WAIT 1`, `#define BAUD_RATE 115200` | Carried over from the running Arduino library. Both are inert with `USB_SERIAL_CDC 2` (the WAIT is only read by the Arduino USB implementation). |

### 2026-12-24: the patch was completed to match the running library

The earlier version of `my_machine.h.patch` stopped at the settings shown above through
`SERIAL_PORT`. Comparing with the Arduino library that actually runs on the machine
(`%USERPROFILE%\Documents\Arduino\libraries\grblHAL_Teensy4\src\my_machine.h`) showed
the settings in the next six rows were also enabled and had never been written into the
patch. They are in it now. (The old Arduino-only copy also contains an unreferenced
`src/boards/T41U5XBB_servo_map.h` which is not in the driver repository and is not part
of the library this patch set produces.)

### `USB_SERIAL_CDC 2` needs no change

`src/my_machine.h:55-57` already does:

```c
#ifndef USB_SERIAL_CDC
#define USB_SERIAL_CDC          2
#endif
```

so the USB port stays configured as a CDC console. The patch leaves it alone (adding an
explicit `#define` would only duplicate the default). With `USB_SERIAL_CDC` set,
`src/driver.c:3178-3180` connects the USB stream as the console and the LPUART streams are
only registered, not claimed.

On **this** machine the console actually runs over **Ethernet**; USB is used only for
firmware uploads. That does not change any of the above, but it does change what goes
wrong if `KEYPAD_STREAM` is left at its default, which is why the patch sets it explicitly
and why it must not be removed:

> With `USB_SERIAL_CDC` the default is `0` — the USB port. The keypad plugin would then
> claim the USB port, and on an Ethernet console the keypad would be listening to a port
> nobody uses: the Ethernet console keeps working, so the first symptom is not "the PC
> lost the machine" but "the panel's keys do nothing".

`KEYPAD_STREAM 1` puts the keypad on serial stream 1 = `SERIAL1_PORT` = LPUART6 = pins 0/1
= JP13, which is where the RP2040's keycode UART is wired. Nothing else may use stream 1.

### Why `SERIAL_PORT 5` is also needed (found while verifying)

`src/uart.c:189-191` contains

```c
#if SERIAL1_PORT == SERIAL_PORT
#error Conflicting use of UART peripherals!
#endif
```

and `src/driver.h:130-132` defaults `SERIAL_PORT` to **6**

```c
#ifndef SERIAL_PORT
#define SERIAL_PORT                 6
#endif
```

so `SERIAL1_PORT 6` on its own is a **hard compile error**. `SERIAL_PORT` is the *primary*
UART stream; with `USB_SERIAL_CDC 2` it is never claimed (`driver.c:3178-3184` connects
`usb_serialInit()`, and `SERIAL_STREAM` is only defined when `USB_SERIAL_CDC == 0`,
`driver_opts.h:137-138`). Moving it to LPUART5 (pins 34/35, `uart.c:105-129`) is therefore
inert: `uartConfig()` never runs for that stream, so pins 34/35 are not muxed — they only
appear in `$pins` as an unused UART.

Pin 34/35 were chosen because they are `AUXINPUT2`/`AUXINPUT3` (ST2/ST3), which are only
claimed when `ENCODER_ENABLE` or `MOTOR_WARNING_ENABLE` is on — both are off in this build.
The alternatives are worse: `SERIAL_PORT 8` would be pins 21/20 (Y/X limit inputs) and
`SERIAL_PORT 7` pins 28/29 (MPG mode / safety door).

If you would rather not move `SERIAL_PORT`, the alternative is to relax the `#error` in
`src/uart.c:189` instead — the hardware is fine either way, because the LPUART6 stream is
only ever claimed once (as stream 1, by the keypad plugin). The `my_machine.h` route needs
no change to driver source, so that is what the patch does.

---

## T41U5XBB_map.h.patch

The final `#else` branch (line 179-183) hard-defines `SERIAL1_PORT 1` with no `#ifndef`
guard:

```c
#else
#define SERIAL1_PORT		1
#define UART1_RX    		(25u) // Not used, for info only
#define UART1_TX    		(24u) // Not used, for info only
#endif
```

The patch wraps it:

```c
#else
#ifndef SERIAL1_PORT
#define SERIAL1_PORT		1
#define UART1_RX    		(25u) // Not used, for info only
#define UART1_TX    		(24u) // Not used, for info only
#endif // SERIAL1_PORT
#endif
```

so a `SERIAL1_PORT` from `my_machine.h` wins. No other pin assignment is touched:
`UART1_RX`/`UART1_TX` are "for info only" and are not referenced anywhere in the driver
(verified by grep — they appear only in the board map files).

Note that this branch is the one taken in our configuration: `I2C_ENABLE` is 0 and
`RGB_LED_ENABLE` is 0, so the map falls through to the UART case. The `#if I2C_ENABLE`
branch (pins 24/25 as I2C) and the `#elif RGB_LED_ENABLE` branch (pin 24 as neopixel) are
untouched.

**Still needed with the I²C link — and now load-bearing.** With `I2C_ENABLE` 0 the map does
not claim 24/25, but its `#else` branch still says `SERIAL1_PORT 1`, and LPUART1 *is* pins
25/24 (`uart.c:203-227`). Left unpatched, the keypad's stream 1 would be configured on the
two pins the display link uses for SDA/SCL, and grblHAL would mux the I²C bus onto a UART.
So the patch is not cosmetic any more: it is what keeps the keycode UART and the I²C status
link from fighting over pins 24/25. The `UART1_RX 25` / `UART1_TX 24` comment lines in the
map are exactly the trap — the board's Ser1 header is on pins 0/1, never 24/25.

---

## Why the I²C driver has to stay off

JP5 is the board's I²C header and the display plugin now uses it **as** an I²C bus, with
the Teensy's LPI2C4 peripheral (`Wire2`) as master. grblHAL's own I²C driver would be a
second owner of the same peripheral, so it must stay off:

* `I2C_ENABLE` sets `I2C_PORT 4` — `T41U5XBB_map.h:173-176`, `I2C_SCL4 24`, `I2C_SDA4 25`
  — which is the same LPI2C4 and the same two pins the display link uses. `i2c.c` would
  also install its own interrupt vector on `IRQ_LPI2C4` and run the bus at 100 kHz.
* `I2C_STROBE_ENABLE` claims pin **41** — `T41U5XBB_map.h:153-155`,
  `I2C_STROBE_PIN AUXINPUT4_PIN` (41). The display plugin no longer uses pin 41 at all
  (it was the SPI chip select), but enabling the strobe still has to be refused, because
  `grbl/driver_opts.h:193-199` forces `I2C_ENABLE 1` whenever `I2C_STROBE_ENABLE` is set —
  so the strobe would drag LPI2C4 and pins 24/25 in with it.

Both options default to 0 (`grbl/driver_opts.h:162-164` and `:201-203`), and neither is
forced on by our configuration:

* `I2C_STROBE_ENABLE` is only forced on by `KEYPAD_ENABLE == 1`
  (`driver_opts.h:149-153`) — we use `KEYPAD_ENABLE 2`.
* `I2C_ENABLE` is only forced on by the `#if` at `driver_opts.h:193`, which includes
  `(DISPLAY_ENABLE & DISPLAY_I2C)`. `250 & 1 == 0`, so the custom display id does not
  trigger it. (This is why 250 was chosen over, say, 251.)

`plugin_t41_display.c` has `#error` guards for all three conditions, so a future
configuration change cannot silently hand LPI2C4 to a second driver. The wording of the
guards changed with the move to I²C: the reason is no longer "it would break the link"
bit-banging, it is "the driver would claim the same pins and the same peripheral".

---

## backlash_compensation.patch (optional)

Changes the core default in `src/grbl/config.h` from `Off` to `On`:

```c
#define ENABLE_BACKLASH_COMPENSATION On // RP-2415 optional build ...
```

This is grblHAL's **native** core backlash compensation, not a plugin. It belongs in
`src/grbl/config.h`, not `my_machine.h`: core source files such as `settings.c` include
`config.h` directly and do not include the driver's `my_machine.h`. Putting the define in
`my_machine.h` therefore compiles the driver but leaves the core's settings and motion
code on the `Off` default. The optional patch changes the actual core default.

With it compiled in, the settings appear as `$160` (X), `$161` (Y) and `$162` (Z), in
millimetres. They default to `0`, so compiling the feature in does not activate
compensation.

### Read this before flashing the backlash build

* **It changes the settings layout.** The option adds one `float backlash` per axis to
  `axis_settings_t`, and therefore grows `settings_t`. `SETTINGS_VERSION` is still 23,
  so the version byte alone does not trigger the normal migration path. The controller
  will very likely report a settings-read failure and restore defaults on first boot
  after this build is flashed. Back up the controller settings (SenderNG's **Grbl
  settings → Back up**, or capture `$$`, `$#`, `$N`, `$pins`) **before** flashing, then restore and
  verify `$100-$102`, `$110-$112`, `$120-$122`, `$130-$132` and `$0` before any motion.
* **It is open-loop.** The compensation is a calculated move inserted on direction
  reversal. It uses the configured value, rounded to whole steps, and does not read the
  servo encoder. It cannot correct random slip, drive faults, tuning error or a Z-axis
  drop, and applying it before those are fixed can make them worse.
* **The stop/abort drift is fixed locally, not upstream.**
  [grblHAL/core #992](https://github.com/grblHAL/core/issues/992) reports permanent
  position drift of one backlash offset after a stop/abort when a reversal was already
  planned. The second optional patch addresses that case; see below.
  [grblHAL/core #452](https://github.com/grblHAL/core/issues/452) still reports small
  position drift with imperial screws and is not addressed. Treat the feature as
  experimental on this machine until the axis has been validated.
* **Do not enable Z compensation until Z is mechanically safe.** A vertical axis that
  can fall when the drive is disabled is a safety problem, not a compensation problem.

The full diagnostic and measurement procedure is in
[`docs/servo-and-backlash.md`](../../../docs/servo-and-backlash.md).

---

## backlash_direction_fix.patch (optional, part of the backlash build)

This local patch addresses [grblHAL/core #992](https://github.com/grblHAL/core/issues/992):
after a stop/abort, the next program can insert one extra compensation move because
`dir_negative` was updated when the reversal was *planned*, while the reset dropped that
reversal before it executed. `mc_sync_backlash_position()` resynced `target_prev` but not
`dir_negative`.

The patch:

* adds a persistent `last_step_dir` record in `stepper.c`, updated in the step ISR only
  when a step pulse is actually emitted (after the homing lock mask);
* exposes it through `st_get_last_dir()` in `stepper.h` / `stepper.c`;
* makes `mc_sync_backlash_position()` resync `dir_negative` from that last actual
  direction for axes with valid history.

It is compiled only when `ENABLE_BACKLASH_COMPENSATION` is on. The installer applies it
automatically with `-EnableBacklashCompensation`.

Tested on the T41U5XBB test board: old firmware inserted the extra compensation after a
stop with a reversal queued; the patched firmware did not. Details are in
[`../VERIFICATION.md`](../VERIFICATION.md).

Remaining limitation: a stop *inside* a compensation move is still ambiguous (the axis is
partway through taking up lost motion). Re-home after any stop if the machine must be
trusted, especially if the stop happened during a compensation move. The patch does not
address #452.
