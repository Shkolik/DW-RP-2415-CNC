# Compile verification — plugin_t41_display

The plugin has been compiled against the **real** grblHAL sources, the real T41U5XBB board
map, the real `my_machine.h` **with both patches applied**, and the real Teensyduino 4
core headers (including the `Wire` library that `Wire2` comes from). It is not merely
"written to spec": it builds.

The link is I²C now, so there are two translation units — the C plugin and the small C++
shim that holds the `Wire2` calls — and both are checked.

## Environment used

| Item | Path |
|---|---|
| Compiler | `%LOCALAPPDATA%\Arduino15\packages\teensy\tools\teensy-compile\15.2.1\arm\bin\arm-none-eabi-gcc.exe` (15.2.1) and `...\arm-none-eabi-g++.exe` |
| Teensy 4 core headers | `%LOCALAPPDATA%\Arduino15\packages\teensy\hardware\avr\1.62.0\cores\teensy4` |
| Teensy libraries | `%LOCALAPPDATA%\Arduino15\packages\teensy\hardware\avr\1.62.0\libraries\{SPI,Wire}` |
| grblHAL tree | `../iMXRT1062/grblHAL_Teensy4/src` (copied to a scratch dir first) |

This is **not** a full firmware link — no PlatformIO, so `task.c` and the rest of the
framework are not built. It proves the translation units are valid: every include resolves,
every grblHAL symbol and struct member exists with the expected type, the `Wire2` object and
its methods exist with the expected signatures, and the code generates for Cortex-M7.

## What was done

```powershell
# 1. pristine copy of the driver tree
Copy-Item <grblHAL>\src  $work\src -Recurse

# 2. both patches applied (git apply reports "Applied patch ... cleanly")
git apply firmware\grblhal\patches\my_machine.h.patch
git apply firmware\grblhal\patches\T41U5XBB_map.h.patch

# 3. plugin dropped in where the PlatformIO src_filter (+<src/*>) will pick it up
Copy-Item firmware\grblhal\plugin_t41_display  $work\src\plugins\plugin_t41_display -Recurse

# 4. compile the C plugin to an object file
arm-none-eabi-gcc -c -Os -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare `
  -mcpu=cortex-m7 -mthumb -mfpu=fpv5-d16 -mfloat-abi=hard -fno-exceptions `
  -DARDUINO=10607 -DTEENSYDUINO=162 -DARDUINO_TEENSY41 -D__IMXRT1062__ -DF_CPU=600000000 `
  -DUSB_SERIAL -DLAYOUT_US_ENGLISH -DOVERRIDE_MY_MACHINE `
  -I $work\src -I <teensy4 core> -I <libraries>\SPI -I <libraries>\Wire `
  -include $work\src\my_machine.h `
  -o plugin.o $work\src\plugins\plugin_t41_display\plugin_t41_display.c

# 5. compile the Wire2 shim (C++, same flags, C++17)
arm-none-eabi-g++ -c -Os -std=gnu++17 -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare `
  -mcpu=cortex-m7 -mthumb -mfpu=fpv5-d16 -mfloat-abi=hard -fno-exceptions `
  -DARDUINO=10607 -DTEENSYDUINO=162 -DARDUINO_TEENSY41 -D__IMXRT1062__ -DF_CPU=600000000 `
  -DUSB_SERIAL -DLAYOUT_US_ENGLISH -DOVERRIDE_MY_MACHINE `
  -I $work\src -I <teensy4 core> -I <libraries>\SPI -I <libraries>\Wire `
  -include $work\src\my_machine.h `
  -o plugin_wire.o $work\src\plugins\plugin_t41_display\plugin_t41_display_wire.cpp

# 6. prove the C/C++ boundary resolves (no library resolution needed for -r)
arm-none-eabi-gcc -r plugin.o plugin_wire.o -o plugin_combined.o
```

`-std=gnu++17` is not a choice made here: the Teensy 4 core itself needs it
(`IntervalTimer.h` uses `if constexpr` and `std::is_arithmetic_v`), so every C++ translation
unit in this firmware, including the driver's own `t4_spi.cpp`, is built that way.

## Result

- Both compiles: **exit 0, zero warnings**. `gcc` and `g++` print no diagnostics at all.
- `-r` link of the two objects: **exit 0**, and no `t41_display_*` symbol is left undefined,
  so the C plugin and the C++ shim agree on the `extern "C"` interface.
- Object sizes: `plugin.o` 4 372 bytes, `plugin_wire.o` 1 356 bytes.

Defined external symbols in `plugin.o` (the C plugin):

```
00000374 T t41_display_link_errors
00000380 T display_init
000003f8 T display_release
```

Defined external symbols in `plugin_wire.o` (the Wire2 shim):

```
00000000 T t41_display_i2c_begin
0000002c T t41_display_i2c_send
```

`display_init` / `display_release` are present with C linkage, which is what
`grbl/plugins_init.h` calls (`#if DISPLAY_ENABLE → display_init();`). Both shim functions are
unmangled too, so the `.c` file can call them.

All symbols in `plugin.o` (local and external), for comparison with the previous SPI build:

```
00000000 00000004 b on_keypress_preview    00000018 00000020 b frame
00000000 00000010 d go_to_origin           00000034 00000018 t jogmode_changed
00000000 00000034 t keypress_preview       00000038 00000001 b seq
00000004 00000004 b on_jogmode_changed     0000003c 00000004 b link_errors
00000008 00000001 b jog_mode                0000004c 00000054 t state_to_code
0000000c 00000004 b on_state_change         000000a0 0000001c t onStateChanged
00000010 00000001 b state_code              000000bc 00000050 t report_options
00000014 00000004 b on_report_options       0000010c 00000268 t send_frame_task
                                            00000374 0000000c T t41_display_link_errors
                                            00000380 00000078 T display_init
                                            000003f8 00000068 T display_release
```

The former `spi_write_byte` / `spi_send_frame` / `spi_delay_half_bit` are gone; their work
is the single `i2c_send_frame` call, which the compiler inlined into `send_frame_task`.

### What the generated code proves

Disassembly of the shim (`arm-none-eabi-objdump -drC plugin_wire.o`) shows the required
call sequence and nothing else:

```
t41_display_i2c_begin:
   movs r1, #25          ; setSDA(25)
   bl   TwoWire::setSDA(unsigned char)
   movs r1, #24          ; setSCL(24)
   bl   TwoWire::setSCL(unsigned char)
   bl   TwoWire::begin()
   .word 0x00061a80      ; 400000
   b.w  TwoWire::setClock(unsigned long)

t41_display_i2c_send:
   strb 0x84, [Wire2 + txBuffer]   ; inlined beginTransmission(0x42) -> address << 1
   bl   TwoWire::write(unsigned char const*, unsigned int)   ; exactly one call
   cmp  r0, r5                     ; short write?
   b.w  TwoWire::endTransmission(unsigned char)              ; exactly one call
```

One `beginTransmission`, **one** `write(const uint8_t*, size_t)` for the whole frame, one
`endTransmission(1)` — no loop over chunks. With `BUFFER_LENGTH` = 136 (`WireIMXRT.h:35`)
and a 32-byte frame plus the address byte (33 bytes), a single 32-byte transaction is what
goes on the wire. `plugin_t41_display_wire.cpp` also carries
`static_assert(T41_DISPLAY_FRAME_SIZE <= BUFFER_LENGTH)`, so a future core with a smaller
buffer would fail this build rather than silently split the frame across two transactions.

## Side effects of this exercise

- Confirmed `Wire2` exists as `extern TwoWire` (`WireIMXRT.h:197`) and is LPI2C4
  (`WireIMXRT.cpp:460`, `i2c4_hardware`), with `setSDA`/`setSCL`/`begin`/`setClock`/
  `beginTransmission`/`write`/`endTransmission` all present and resolving.
- Confirmed `BUFFER_LENGTH` is **136** (`WireIMXRT.h:35`), the transmit buffer is
  `BUFFER_LENGTH + 1` bytes with the address pre-loaded at index 0 (`WireIMXRT.h:174`,
  `beginTransmission()` at `WireIMXRT.h:80-84`), and `write()` truncates only beyond 136
  payload bytes (`WireIMXRT.cpp:35-61`).
- Confirmed `endTransmission()` returns **0** for success, **2** for NACK, **4** for
  "no address / lost arbitration / bus-idle timeout / clock-stretch timeout / 50 ms
  timeout" and **5** for a FIFO error (`WireIMXRT.cpp:95-153`); codes **1** and **3** are
  never returned by the iMXRT implementation. The plugin treats any non-zero as "no link".
- Confirmed the patched board map still takes the `#else` branch and still supplies
  `SERIAL1_PORT` only under `#ifndef` (see `patches/README.md`).

Only warning worth knowing about: compiling without the documented `-Wno-unused-parameter`
produces exactly one diagnostic, `unused parameter 'val'` from the Teensy core's own
`WireIMXRT.h:205` (`TWBRemulation::operator=`). It is not from this plugin, and the
documented flags (and the grblHAL build) suppress it.

## Still unverified until it is on the bench

- The bus itself: 400 kHz clock, ACK from address `0x42`, one START/STOP pair per frame.
  The code path is verified, the electrical behaviour is not.
- The RP2040 slave's `onReceive` delivery per transaction and its SCL stretching.
- `MOTOR_FAULT` polarity end-to-end (drive fault → ST0 → Alarm 17). See `docs/design.md`
  §4 and §9 step 1.
- Full PlatformIO link (no PlatformIO installed on this machine): the two objects are
  checked in isolation, not linked into a firmware image.

---

## Full firmware build check — normal and optional backlash builds (2026-12-27)

Both variants were installed into temporary Arduino library folders and compiled with the
bundled Arduino CLI 1.6.0, Teensy board package 1.62.0, FQBN
`teensy:avr:teensy41`, using the real `C:\Projects\Workshop\iMXRT1062` driver checkout.
The active library in `Documents\Arduino\libraries` was not replaced, and nothing was
flashed to the machine.

```powershell
# Normal build
firmware\grblhal\install_arduino_library.ps1 `
  -DriverRepo C:\Projects\Workshop\iMXRT1062 `
  -ArduinoLibraries $env:TEMP\rp2415-verify-base `
  -LibraryName RP-2415_VerifyBase -Force

arduino-cli compile --fqbn teensy:avr:teensy41 `
  --library $env:TEMP\rp2415-verify-base\RP-2415_VerifyBase `
  $env:TEMP\rp2415-verify-base\RP-2415_VerifyBase\examples\grblHAL_Teensy4_Upload `
  --build-path $env:TEMP\rp2415-verify-base-build --warnings none

# Backlash build
firmware\grblhal\install_arduino_library.ps1 `
  -DriverRepo C:\Projects\Workshop\iMXRT1062 `
  -ArduinoLibraries $env:TEMP\rp2415-verify-backlash `
  -LibraryName RP-2415_VerifyBacklash -EnableBacklashCompensation -Force

arduino-cli compile --fqbn teensy:avr:teensy41 `
  --library $env:TEMP\rp2415-verify-backlash\RP-2415_VerifyBacklash `
  $env:TEMP\rp2415-verify-backlash\RP-2415_VerifyBacklash\examples\grblHAL_Teensy4_Upload `
  --build-path $env:TEMP\rp2415-verify-backlash-build --warnings none
```

Results:

| Build | Compile | FLASH | RAM1 variables | `settings` symbol |
|---|---:|---:|---:|---:|
| Normal | exit 0 | 316,932 code / 91,604 data | 177,088 | 0x1a4 (420 bytes) |
| Optional backlash | exit 0 | 317,820 code / 91,672 data | 177,120 | 0x1b0 (432 bytes) |

The backlash build's ELF contains `mc_backlash_init`, `mc_sync_backlash_position`, the
backlash state symbols, and the strings `backlash compensation` and `-axis backlash`.
The normal build has the original `settings` size and no compiled backlash settings.
The +12-byte `settings_t` growth in the backlash build is the reason the optional build
needs a settings backup/restore before flashing.

### Finding from the build check

The first attempt put `#define ENABLE_BACKLASH_COMPENSATION On` in `my_machine.h`. It
compiled, but the resulting firmware was still missing the feature: `settings.c` includes
`src/grbl/config.h` directly and does not include the driver's `my_machine.h`, so the
core kept its `Off` default. The optional patch now changes the actual default in
`src/grbl/config.h`. Do not move this define back to `my_machine.h`.

### Hardware status

The settings-read failure/reset and the appearance of `$160-$162` have now been observed
on the test board (see below). The reported stop/abort drift (#992) was reproduced on the
old backlash build, then fixed locally by `backlash_direction_fix.patch` and re-tested on
the same board. The physical lost-motion correction and upstream issue #452 remain
unverified.

### Active library update — 2026-12-27

The active Arduino library at
`C:\Users\Andrew\Documents\Arduino\libraries\RP-2415_T41U5XBB` was updated with:

```powershell
firmware\grblhal\install_arduino_library.ps1 `
  -DriverRepo C:\Projects\Workshop\iMXRT1062 `
  -ArduinoLibraries C:\Users\Andrew\Documents\Arduino\libraries `
  -LibraryName RP-2415_T41U5XBB `
  -EnableBacklashCompensation -Force
```

The previous library was backed up to
`C:\Users\Andrew\Documents\Arduino\libraries-backup\RP-2415_T41U5XBB-20261227`.
The installed library was then compiled from its own example sketch with Arduino CLI:
exit 0, FLASH 317,820 code / 91,672 data, `settings` symbol `0x1b0` (432 bytes), with
`mc_backlash_init` and `mc_sync_backlash_position` present. The active library is ready
for the user to flash.

Later on 2026-12-27 the active library was rebuilt again with
`backlash_direction_fix.patch` added to the optional build. The previous backlash-only
library was backed up to
`C:\Users\Andrew\Documents\Arduino\libraries-backup\RP-2415_T41U5XBB-20261227-before-dirfix`.
The direction-fix build compiles with FLASH 317,948 code / 91,672 data and contains
`st_get_last_dir`, `last_step_dir` and the updated `mc_sync_backlash_position`.

### Test board flash and configuration - 2026-12-27

The test board at `192.168.5.1` was flashed over USB from the active library
(`grblHAL_Teensy4_Upload`), using the Teensy Loader triggered by
`teensy_post_compile`. After reboot it reported the same build with `$160=0`, `$161=0`
and `$162=0`, confirming the optional feature is compiled into the running firmware.

The first boot after flashing reset the controller settings, as expected. The 107 settings
captured before the flash were restored; `$1` was then set to `255` and `$37` to `7` for
the machine's keep-all-drives-enabled policy. Test values were written:

```text
$160=0.02045   (X, 9 steps at 440 steps/mm)
$161=0.01907   (Y, 7 steps at 367 steps/mm)
$162=0.00000   (Z left off)
```

The test board's work offsets (G54/G55) were cleared by the settings reset and initially
could not be restored because the board was in Alarm with `Pn:F`; `$X` returned error 79
(critical-event lockout) and `G10` returned error 9. They were restored later while the
fault input was temporarily inverted: G54 = X28.312 Y4.620 Z0 and
G55 = X31.956 Y18.944 Z-1.324.

At that point **no motion test had been performed**, because `Pn:F` was asserted and the
board would not unlock. The fault-inversion test below was then run with the user's
explicit permission.

### Fault-inversion bench test - 2026-12-27

The motor-fault input was temporarily inverted in settings only, using the control-input
invert mask `$14`: bit 8 (`SIGNALS_MOTOR_FAULT_BIT`, value 256) was added to the saved
`$14=70`, giving `$14=326`. A soft reset then came up without `Pn:F`; `$X` unlocked the
board and the state was Idle.

With the X compensation value left at `$160=0.02045`, the following relative moves were
run (G91, F100/F600):

* `X+0.1`, `X-0.1`, `X+0.1`, `X-0.1` - each completed and the reported MPos returned to
  `0.000`.
* Ten repetitions of `X+0.5` / `X-0.5` at F600 - all completed; final status was Idle at
  `MPos:0.000,0.000,0.000`, with no alarm.

This proves the compensation build executes direction reversals and the controller
remains healthy. It does **not** prove the physical lost motion was corrected: no dial
indicator or QuickSet position capture was available, and the test board's drives were
not confirmed ready. The upstream stop/abort drift issue was therefore not physically
verified either.

`$14` was restored to `70` and the board was soft-reset. It is back in `ALARM:17` with
`Pn:F`, i.e. normal motor-fault protection is restored. The test board retains
`$1=255`, `$37=7`, `$160=0.02045`, `$161=0.01907`, `$162=0`; its G54/G55 offsets were
restored after the bench test.

### Backlash direction-resync fix - 2026-12-27

The reported #992 sequence was tested on the X axis with `$160=0.2` (deliberately large
so the extra compensation would be visible as timing) and `$14=326` (motor-fault input
temporarily inverted):

1. Queue `G91 G1 X2 F100`, then `G1 X-2 F100`.
2. Send feed hold (`!`) 0.4 s into the first move, so the reversal is planned but not
   executed.
3. Soft-reset (`Ctrl-X`), unlock, then time a 0.5 mm positive X move at F100.

Results:

| Firmware | Measured time for 0.5 mm move after stop/restart |
|---|---:|
| X compensation disabled (`$160=0`) | 0.533 s |
| Old backlash build (no direction fix) | 0.689 s |
| Backlash build + `backlash_direction_fix.patch` | 0.543 s |

The 0.156 s excess on the old build is consistent with the extra 0.2 mm compensation
move; the fixed build matches the no-compensation baseline within measurement noise.
This confirms the stale `dir_negative` state was the cause and that the local patch
resyncs it after reset.

The active library now contains the fix, and the test board was reflashed with it. After
the test, `$160` was restored to 0.02045, `$14` to 70, and the board was soft-reset into
normal `ALARM:17` with `Pn:F`. Work offsets were restored before the fault inversion was
removed. The remaining limitation is a stop inside a compensation move itself; that case
was not tested and is inherently ambiguous without tracking how much of the compensation
move executed.

### Stop-scenario matrix - 2026-12-27

The fixed firmware was then tested on X with `$160=0.2` and the fault input temporarily
inverted (`$14=326`). Each timing is for a 0.5 mm positive X move at F100 after the
scenario; a no-extra-compensation move measured about 0.45 s in this run, while a normal
one-time compensation on a real reversal measured about 0.53 s.

| Scenario | Result |
|---|---|
| Normal program end, last executed direction positive | MPos returned to start; next +0.5 mm move ~0.453 s (no extra compensation) |
| Normal program end, last executed direction negative | MPos returned to start; next +0.5 mm move ~0.532 s (normal one-time compensation, not drift) |
| Ctrl-Y gentle stop while moving with reversal queued | No alarm, position preserved; next +0.5 mm move ~0.455 s (no extra compensation) |
| Feed hold to Hold:0, then Ctrl-Y | No alarm; next +0.5 mm move ~0.455 s (no extra compensation) |
| Feed hold to Hold:0, then resume | Both queued moves completed; MPos returned to start |
| Feed hold to Hold:0, then Ctrl-X (controlled test above) | Old build ~0.689 s, fixed build ~0.543 s, no-comp baseline ~0.533 s |

Code inspection additionally confirms:

* `EXEC_STOP` (Ctrl-Y) preserves position and returns Idle after decelerating; it does not
  set `position_lost`.
* `EXEC_RESET` after Hold:0 preserves position, but drops queued moves.
* `mc_reset()` while moving sets `position_lost` and an abort alarm; re-home is mandatory
  regardless of the backlash fix.
* Normal program end does not drop queued moves and does not call the reset sync path.

Not separately tested: homing with the fix, Z/other axes, a stop inside a compensation
move, E-stop, and Ctrl-X while still moving.
