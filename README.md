# DW RP-2415 CNC

A **Dispense Works RP-2415** fluid-dispensing CNC converted into a **3-axis CNC mill**
(X / Y / Z). The stock motion controller is replaced by a **T41U5XBB** board carrying a
Teensy 4.1 running **grblHAL**. The machine's existing operator panel is adapted to the
new electronics through a custom daughter board — a 20×4 character LCD, a 4×4 keypad,
and an SD-card file browser that can run a job straight from the card.

This repository is the project's complete record: hardware design, the KiCad project,
firmware for both microcontrollers, the interface and UI specifications, and the FreeCAD
model of the control-panel mount.

**State (2026-12-24):** running on the machine; keypad UI, SD file browser and
run-from-SD bench-tested. Teensy display plugin **v1.4.3**.

---

## System at a glance

```
                    ┌──────────────────────────────┐
   SD card / USB /  │  T41U5XBB  +  Teensy 4.1     │  grblHAL 1.1f — motion, alarms,
   Ethernet         │  grblHAL + display plugin    │  the only place safety logic lives
                    └───────┬──────────────┬───────┘
                            │ I²C          │ UART
                            ▼              ▼
                    ┌──────────────────────────────┐
                    │  Daughter board              │  20×4 LCD + backlight
                    │  RP2040-Zero UI coprocessor  │  4×4 keypad, contrast pot
                    │  + drive fault OR (ST0)      │
                    └──────────────────────────────┘
```

- **Teensy 4.1 on T41U5XBB** runs grblHAL (iMXRT1062 driver) with the
  `plugin_t41_display` plugin. It does the motion, reads the limits and control inputs,
  drives the spindle output, and streams status to the panel.
- **Daughter board** (`sch/daughterboard/`) — joins the T41U5XBB's I²C header (JP5),
  the Ser1 UART header (JP13) and the drive-fault signals:
  - **Waveshare RP2040-Zero** UI coprocessor: HD44780-compatible 20×4 LCD, 4×4 keypad
    matrix scan, menus, the file browser, contrast trim pot (RV1);
  - three **SN74LVC1G32** single-gate ORs combine the four Teknic SSt-Eclipse drive
    `Ready~` signals into the T41U5XBB `ST0` fault input (grblHAL `Alarm 17`);
  - one **+5 V** rail, fed from the T41U5XBB through the 8-way terminal J3 and shunt
    JP1 (no separate 3.3 V net — the RP2040-Zero makes its own);
  - connectors: **J1** I²C to JP5 · **J2** UART to JP13 · **J3** 8-way terminal
    (Ready0–3, GND, +5V in, ST0, GND) · **J4** LCD 1×9 · **J5** keypad 1×8 ·
    **J6** spare GPIO (3V3, GP26, GP27, GP29) · **RV1** contrast.
  - a short wire jumper **J2 pin 1 ↔ J6 pin 2** connects the Teensy's UART TX (pin 1)
    to RP2040 **GP29** (UART0 RX). It is the reply path of the panel command link
    (added 2026-12-24 and now part of the PCB).

> **Safety:** the panel is a convenience interface, never a safety device. The mains
> E-stop and the controller's Halt input remain independent of the firmware. Halt is
> E-stop class — clearing it needs a reset; a reset from the panel (STOP in
> ALARM/ESTOP) is a convenience soft reset only.

## What the panel does

- **STATUS** — state + flags, work position (WPos), feed rate, spindle and jog state.
- **MPos** — machine position X/Y/Z, most decimals that fit; `ENTER` toggles mm ⇄ inch
  (display only).
- **OPTIONS** — menu with **Actions**, **Jobs** (SD file browser) and **Diagnostics**
  (link health).
- **Jobs** — filtered SD listing (same extensions as grblHAL's `$F`), directories
  browsable when the controller is set to hierarchical listing, flat list otherwise;
  `ENTER` selects, **START** runs the file from the card and the job screen replaces the
  jog text with the file name.
- **OPTIONS → Actions** — **Reset** (soft reset: raw `0x18` in ALARM/ESTOP, the plugin's
  `CANCEL` request otherwise), **Unlock** (`$X`) and **Select WCS** (pick G54–G59.3; the
  active system is marked with `*`). **Toggle mist** / **Toggle flood** flip the
  coolant outputs and stay on ACTIONS showing `ON` or `OFF`.
- **STOP** — feed hold while `RUN`; once in `HOLD` a second STOP cancels the job
  (soft reset). `ESC` in `HOLD` opens the cautious `Cancel job?` prompt instead.
- **STOP in ALARM/ESTOP** sends the controller's reset realtime byte — the sender's
  Ctrl-X equivalent. The SD card is mounted on demand, so the panel works without a
  computer / sender connected.

Details: `docs/ui-pages.md` (screens, layouts, key map) and `docs/file-browser.md`
(the SD browser — decisions, implementation notes and the traps found on the way).

## Repository layout

| Path | What |
|---|---|
| `cad/` | FreeCAD model of the control-panel mount: `teensy mount.FCStd` (parts + layout) and `*.step` parts; `teensy4.1_t41ux5bb_breakout_board.STEP` is the board reference. `*.FCBak` is FreeCAD's backup. |
| `docs/` | Specifications and design notes (see the table below). |
| `firmware/grblhal/` | Teensy side: the `plugin_t41_display` grblHAL plugin, grblHAL config patches, the library installer (`install_arduino_library.ps1`), installation guide, verification notes. |
| `firmware/rp2040/` | RP2040 side: `ui_firmware/` (the real UI) plus `lcd_test/` and `keypad_test/` bring-up sketches. |
| `sch/daughterboard/` | KiCad project: `daughterboard.kicad_sch`, `.kicad_pcb`, `.kicad_pro`, `.kicad_dru`, footprints, `BOM.md`, `NETLIST.md`, README. |
| `tools/` | `QS 6.4.1.zip` — Teknic QuickSet installer (vendor software for the servo drives). |

## Firmware

| Component | Path | Notes |
|---|---|---|
| Teensy display plugin | `firmware/grblhal/plugin_t41_display/` | grblHAL plugin **T41 Display v1.4.3**. Sends the 48-byte v2 status frame at 20 Hz over I²C, claims the `SET ORIGIN` key (`G10 L20 P0 X0 Y0 Z0`), and serves the panel command link: SD listing, run a file (`stream_file`), cancel, `JOB_END`. Its README has the details. |
| grblHAL config | `firmware/grblhal/patches/` | Unified diffs for the grblHAL Teensy 4.x tree: `my_machine.h` (BOARD_T41U5XBB, KEYPAD_ENABLE 2, KEYPAD_STREAM 1, DISPLAY_ENABLE 250, MOTOR_FAULT_ENABLE 1, ETHERNET_ENABLE 1, SDCARD_ENABLE 2, SERIAL1_PORT 6, …) and `T41U5XBB_map.h`. Optional `backlash_compensation.patch` compiles in native `$160-$162` compensation; `backlash_direction_fix.patch` adds the local stop/abort direction resync. The installer enables both with `-EnableBacklashCompensation`. See the README there. |
| RP2040 UI | `firmware/rp2040/ui_firmware/` | UI screens, LCD driver, keypad scan, status link, panel client (`Serial1` TX GP28 / RX GP29 via `keycodes.h`). |
| Bring-up sketches | `firmware/rp2040/lcd_test/`, `firmware/rp2040/keypad_test/` | LCD wiring proof and key-matrix proof/test tool. |

### Interfaces in one table

| Link | Wiring | Carries |
|---|---|---|
| I²C status | Teensy `Wire2` (LPI2C4) master → RP2040 `Wire1` slave `0x42`; SDA GP14 / SCL GP15 via JP5 | 48-byte **status frame v2**, 20 Hz: state, alarm, flags, WPos, MPos, feed, spindle |
| UART, RP2040 → Teensy | GP28 (UART0 TX) → Teensy pin 0 (LPUART6 RX), 115200 | single-byte keycodes; hex-framed panel command packets (`0x02 HEX(cmd) HEX(len) HEX(payload) HEX(chk)`) |
| UART, Teensy → RP2040 | Teensy pin 1 (LPUART6 TX) → jumper J2.1 ↔ J6.2 → GP29 (UART0 RX) | text reply lines from the display plugin (`[E:…]`, `[END:…]`, `[RUN_OK]`, `[JOB_END]`, …) |

The normative wire description is `docs/interface.md` — §2 status frame, §3 keycode
alphabet and panel command link (§3.4). The 48-byte frame and keycode alphabet are
unchanged from protocol **version 2**; the panel command link was added in 2026-12-24.

## Documentation map

| Document | Contents |
|---|---|
| `docs/design.md` | Hardware design and decisions: board, power, links and pin maps, keypad, LCD, bring-up order. |
| `docs/interface.md` | Normative interface: physical links, status frame layout/CRC and golden frame, keycode alphabet, panel command link, versioning. |
| `docs/ui-pages.md` | UI specification: screens (STATUS / MPos / OPTIONS / Jobs / confirm / job / prompt), exact 20×4 layouts, key map, stop/reset semantics. |
| `docs/file-browser.md` | SD file browser and run-from-SD: design decisions, implementation notes, where the code is, limits, the traps hit on the way. |
| `docs/servo-and-backlash.md` | Servo fault diagnosis and QuickSet tuning, calibration vs backlash measurement, the T41U5XBB keep-enabled behavior, and the native grblHAL backlash-compensation build and its cautions. |
| `firmware/grblhal/plugin_t41_display/README.md` | Display plugin: frame contents, I²C error counter, panel link, hooks. |
| `firmware/grblhal/patches/README.md` | The grblHAL configuration patches, including the optional backlash-compensation patch, and how to apply them. |
| `firmware/grblhal/INSTALL.md` | Installing the Teensy grblHAL library: Windows PowerShell installer, manual method for any OS, multiple machines. |
| `firmware/grblhal/VERIFICATION.md` | How the plugin was compile-checked without a full firmware link. |
| `firmware/rp2040/README.md`, `firmware/rp2040/ui_firmware/README.md` | RP2040 toolchain, build/flash, wiring, UI firmware internals and bench checklist. |
| `sch/daughterboard/README.md`, `BOM.md`, `NETLIST.md` | Daughter board notes. These date from the generator-script era — a banner in them says which parts are historical. |
| `docs/E2-3L_SERVO_DRIVER_manual.pdf` | Vendor manual for the E2-3L servo driver. |

Note: the KiCad generator scripts (`sch/daughterboard/tools/`) were retired and removed
on 2026-12-24; the KiCad files are now maintained directly in KiCad, so the older
“regenerate with …” passages in the sch texts are historical only.

## Build and flash (short version)

Exact commands and the compiler/board details are in the per-component READMEs.

- **Teensy / grblHAL** — run the installer (Windows PowerShell 5.1):
  `powershell -NoProfile -ExecutionPolicy Bypass -File firmware\grblhal\install_arduino_library.ps1`.
  It asks for your grblHAL Teensy 4.x driver checkout, applies the patches in
  `firmware/grblhal/patches/`, adds `plugin_t41_display` and installs the library as
  `RP-2415_T41U5XBB`. Then Arduino IDE → Tools → Board → Teensy 4.1 →
  File → Examples → RP-2415_T41U5XBB → grblHAL_Teensy4_Upload → Upload.
  The manual route (any OS) is in `firmware/grblhal/INSTALL.md`.
  `$I` should list `[PLUGIN:T41 Display v1.4.3 …]`.
  For the optional backlash-compensation build, add `-EnableBacklashCompensation`; read
  `docs/servo-and-backlash.md` first — that build changes the settings layout and requires
  a settings backup/restore.
- **RP2040** — Arduino-Pico core, FQBN
  `rp2040:rp2040:waveshare_rp2040_zero`, sketch `firmware/rp2040/ui_firmware/`
  (see `firmware/rp2040/README.md` for `arduino-cli` and upload commands).
- KiCad files: `sch/daughterboard/daughterboard.kicad_pro`.

## History in one paragraph

The original controller was a fluid-dispensing motion controller; the conversion keeps
the machine and its existing operator panel — adapted to the new electronics through the
daughter board — and replaces the motion control with a grblHAL-controlled 3-axis mill.
The design decisions and several corrections to earlier
assumptions are recorded in `docs/design.md` §2; the SD browser (added last) is
documented in `docs/file-browser.md` including the things that bit us: a 0x00 byte the
keypad plugin never shows to hooks, the VFS root that exists even when the SD card is
not mounted, and a padding routine that read past a string's terminator.

## License

The project's own code and documentation are released under the **MIT License** — see
`LICENSE`. Third-party reference material included as-is (the servo-drive manual and
the Teknic QuickSet installer) remains subject to its own terms.
