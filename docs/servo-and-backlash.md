# Servo diagnosis, QuickSet tuning and grblHAL backlash compensation

This note is for the DW RP-2415's **Teknic SSt-Eclipse servo drives** and the Teensy
grblHAL controller. It is based on the vendor manual in
[`E2-3L_SERVO_DRIVER_manual.pdf`](E2-3L_SERVO_DRIVER_manual.pdf) (version 1.92,
October 2025), the QuickSet 6.4.1 help installed from
[`tools/QS 6.4.1.zip`](../tools/QS%206.4.1.zip), and the grblHAL iMXRT1062 checkout used
by this project (core build 20261212).

> **Safety first.** A vertical axis can fall when its drive is disabled, loses power, or
> shuts down on a fault. Do not put hands, tools or a good part under Z while testing.
> Lower and mechanically support Z before disabling it, or use a properly rated brake or
> counterbalance. Stop using Z for cutting until the drop is explained and fixed.

---

## 1. What the symptoms point to

The reported behaviour is:

* sometimes short, sometimes long;
* random on the **same** region of the leadscrew;
* more noticeable on small moves;
* a Z move up followed by a drop of a few hundred millimetres;
* a measured reversal lost motion of 0.02-0.03 mm.

That is **not the usual signature of leadscrew wear**. Wear or pitch error is repeatable
at a given screw position. Backlash is repeatable for a given direction change. Random
short/long results at the same position point to one of these instead:

1. **Mechanical slip** between the motor and the table: coupling clamp/set screw, key,
   pulley, leadscrew nut/flange, thrust bearing or a loose motor mount. A servo can hold
   its shaft and report no error while the load slips.
2. **The drive's step input losing or gaining counts**: step-input filter too wide for
   the controller pulse width, non-even step/encoder resolution, electrical noise, or
   step/direction wiring. The SSt-Eclipse manual explicitly says drifting, walking or
   repeatability problems are likely to be step/direction wiring or electrical noise
   (manual §"Step & Direction Signaling", p.19).
3. **A servo/drive problem**: tracking-error or RMS-torque shutdown, too-high gains,
   mechanical binding, encoder/commutation fault, or a Z-axis load that the drive cannot
   hold. A drive shutdown removes motor torque; on a vertical axis gravity then does the
   rest.

The 0.02-0.03 mm reversal lost motion is real, but it is a **separate** issue from random
errors. It is small enough to be plausible lost motion, and large enough to matter on
small moves: 0.02 mm is 20% of a 0.1 mm move and only 0.2% of a 10 mm move. That is why
small-interval calibration looks so bad even when the fixed error is modest.

**Do not try to tune or compensate this away yet.** First find out whether the motor
reached the commanded position, whether the drive stayed enabled, and whether the
coupling moved. Backlash compensation cannot fix random slip, missed pulses or a falling Z.

---

## 2. Read-only snapshot of this controller (2026-12-27)

The controller was queried read-only over its Ethernet console at `192.168.5.1:23`.
No motion command, reset, unlock or setting write was sent. At that moment it reported:

```
<Alarm|MPos:0.000,0.000,0.000|...|Pn:F|...>
[VER:1.1f.20261212:]
[DRIVER:iMXRT1062@600MHz] [DRIVER VERSION:261104]
[BOARD:T41U5XBB]
```

`Pn:F` is the motor-fault input; `$pins` confirms pin 36 is the fault input. The controller
being in Alarm with the fault asserted is consistent with the drives being unpowered or
off, but verify that before assuming it is harmless. Do not clear it until the drives and
their Ready~ wiring are checked.

The relevant settings were:

| Setting | Value | Meaning |
|---|---:|---|
| `$0` | 5.0 | step pulse width, µs |
| `$1` | 25 | step idle delay, ms |
| `$29` | 0.0 | step pulse delay, applied after a direction change, µs |
| `$37` | 4 | steppers to keep enabled after `$1`: Z only (mask 4) |
| `$2` / `$3` / `$4` | 0 / 0 / 7 | step invert / direction invert / enable invert |
| `$22` / `$23` / `$27` | 3 / 0 / 0.5 | homing enabled / direction mask / pull-off |
| `$100` / `$101` / `$102` | 440 / 367 / 560 | X / Y / Z steps per mm |
| `$110` / `$111` / `$112` | 5000 | X / Y / Z max rate, mm/min |
| `$120` / `$121` / `$122` | 200 / 200 / 100 | X / Y / Z acceleration, mm/s² |
| `$130` / `$131` / `$132` | 635 / 380 / 76 | X / Y / Z max travel, mm |

`$160`, `$161` and `$162` are absent because the installed firmware was compiled without
backlash compensation.

`$37=4` is the intended setting for keeping only Z enabled, but it can only work if the
breakout board's Z enable output is independent. On an unmodified T41U5XBB all five axis
enable signals are tied together; see §6.1. The test board still had `$100-$102 =
440/367/560` at the last query. The real machine's `$100-$102` were recalculated by the
user as SIEG was changed; the final reported setting is 1:2 electronic gearing with X/Y
around 177 steps/mm (about 0.00565 mm/step). The values in this snapshot are historical.
The real machine is a v2.07 board and is deliberately kept fully enabled.

From those numbers:

| Axis | One step | Max step rate at `$110-$112` | 10 µs pulse feasible at max rate? |
|---|---:|---:|---|
| X | 0.002273 mm | 36.7 kHz | Yes |
| Y | 0.002725 mm | 30.6 kHz | Yes |
| Z | 0.001786 mm | 46.7 kHz | Yes |

Max step rate = `max rate (mm/min) / 60 × steps/mm`. All three axes can therefore use
10 µs step pulses at their present maximum rates. That matters for the step-input filter
check in §5.

The X/Y/Z steps/mm values are unusual, non-round numbers. They may be legitimate
calibration for the machine's mechanics, but they also make the drive's step-resolution
and electronic-gearing settings worth checking carefully: a non-even step/encoder
relationship can cause the drive to round commanded positions and look like random lost
steps (see §5.3).

---

## 3. Before touching anything

1. **Stop Z work.** Lower Z, remove tool and workpiece, and block/support the head
   mechanically. If the machine has no Z brake or counterbalance, treat any drive disable
   or fault as a possible drop.
2. **Do not hot-plug motor or encoder cables.** Power down before connecting/disconnecting
   a motor or encoder.
3. **Back up the controller settings.** In SenderNG's **Grbl settings** dialog use
   **Back up** (or capture `$$`, `$#`, `$N`, `$I`, `$pins` and save the text). The backlash build
   in §8 changes the settings layout; see that section before flashing anything.
4. **Back up each drive.** Once QuickSet is online, use **File > Save System Configuration**
   (`.mts`) and **File > Save Configuration File** (`.mtr`) for each drive, and print the
   **Configuration Report**. Keep these files named by axis and date.
5. **Never load an unknown `.mtr` file.** A motor configuration file contains motor
   winding/encoder data, gains, limits and safety settings. Loading the wrong one can make
   the motor run away. Only restore a file known to belong to that drive and motor.
6. **Do not use QuickSet's internal stimulus or the ADT-E manual-enable switch on Z**
   unless Z is mechanically supported and the travel is clear.

---

## 4. Separate calibration error from backlash

Use a rigid dial indicator or a DRO on the axis, not a cut part. Keep the spindle off.
Record values in millimetres and also as a percentage of the commanded move.

### 4.1 Scale / calibration check

* Make **long, same-direction moves** (for example 50 mm or 100 mm), with a short dwell
  (`G4 P0.5`) before reading the indicator.
* Repeat at least five times, from several starting positions, and in both directions.
* Calculate the average error and the spread. A repeatable error proportional to distance
  is a steps/mm or gearing question. Use long moves to calculate steps/mm; tiny moves are
  dominated by lost motion and resolution.

Example: if a commanded 100 mm move measures 99.90 mm, the error is 0.10 mm (0.10%), not
"0.10 mm of backlash." If a 0.1 mm move measures 0.08 mm, the 0.02 mm error is 20% but may
be the same fixed lost motion seen above.

### 4.2 Reversal lost-motion check

1. Approach the test point from the positive direction and preload the indicator.
2. Zero the indicator.
3. Reverse the commanded direction by a small amount and watch for the indicator to start
   moving. The command distance before movement is the lost motion.
4. Repeat 5-10 times at the same point, then at three different screw positions.
5. Do the same in the opposite direction.

A repeatable 0.02-0.03 mm at every position is backlash/lost motion. A spread of several
micrometres, or a value that changes with load, points to a loose coupling/nut/bearing or
to drive following error, not a fixed backlash value.

### 4.3 Interpretation

| Observation | More likely |
|---|---|
| Error scales with move length and is repeatable | Steps/mm, electronic gearing or mechanical ratio |
| Fixed error that changes sign on reversal, repeatable | Backlash / lost motion |
| Same screw region, sometimes short sometimes long | Slip, missed/gained step pulses, drive fault |
| Error grows with feed or acceleration | Servo following error/tuning, step pulse/filter, torque limit |
| Error disappears after a 0.5-1 s dwell | Settling/tuning, not lost steps |
| Error only on small moves | Lost motion, command resolution, stiction/deadband |
| Z rises then falls; drive LED blinking or Alarm 17 | Drive shutdown or mechanical slip; see §6 |

If the error disappears after a dwell, grblHAL has already reported the move complete
because it only sends step pulses; it does **not** wait for the drive's MoveDone signal.
Only the drive's Ready~ signals are wired into the controller's fault OR, not HLFB/MoveDone.
That is why a settle dwell is part of the measurement.

### 4.4 Push-and-release test with the servo enabled

With the axis stationary and the drive enabled, apply a small, gentle force from one side
and release; repeat from the other side. Compare:

* the **motor encoder / QuickSet position** (does the servo return to the commanded
  position?);
* the **table / dial indicator** (does the load return to the same place?);
* how the error behaves after release (instant, slow decay, or persistent).

At the X calibration of 440 steps/mm, 0.04 mm is about 18 counts and 0.01 mm is about
4 counts. If the motor encoder returns but the table is 0.04 mm off, the drive did its
job and the lost motion is mechanical (coupling, nut, bearing or preload). If the motor
itself has a position error that takes time to decay, the servo's integrator/anti-hunt
and tune are involved. A slow final 0.01 mm is consistent with a slow settling component,
but it does not prove the 0.04 mm is tuning. Check the mechanics first, then use QuickSet's
scope on **Position Error** with a slow timebase (for example 0.5-1 s/div) during the
push-release to see whether the error returns to zero or plateaus.

A slow 1-3 count correction taking a second or two, with an otherwise stable axis, is
often stiction/compliance or anti-hunt/integrator settling rather than a drive fault. On
a compliant machine that may not justify retuning; judge by cut quality and repeatable
position, not the last encoder count on the scope.

---

## 5. QuickSet: connect, back up, then look

### 5.1 Hardware and COM port

The SSt-ADT-E card is the RS-232/breakout accessory. The vendor manual requires:

* ADT-E mated to the drive's J1, with the controller cable passing through its J3 connector;
* the ADT-E three-position **Enable switch in the centre (OFF)** while connecting;
* a straight-through DB-9 male-to-female RS-232 cable to a PC serial port or USB-serial
  adapter (Teknic's tested adapter is the Keyspan/Tripp Lite USA-19HS, but any working
  adapter with the correct driver can be tried);
* the drive powered and the PC running QuickSet.

Connect with power off, set the switch to OFF, then power up. In QuickSet choose
**File > Application Settings**, enter the COM port number, and click **Done/Apply**.
Wait for the main window to show **Online**. If it stays offline, check Device Manager
for the adapter's COM port, close and restart QuickSet, and try the next COM number. If
the drive model is not recognised, check that the installed QuickSet actually supports
that drive; the project's installer is QuickSet 6.4.1 (the executable reports 6.04.0001),
and its driver library contains E250/E300/E350 support strings. If it will not go online,
get the current package from Teknic rather than loading an old motor file.

The ADT-E switch OFF disables the power stage even though QuickSet can communicate.
Do not switch it to ON just to "see if it moves" unless the axis is clear and supported.

### 5.2 Read-only baseline in QuickSet

Do these before changing any drive parameter:

1. Save the system configuration (`.mts`) and each drive's configuration (`.mtr`).
2. Print or save the Configuration Report for each drive.
3. Read the status area: Enabled/Disabled/Shutdown, HLFB, RMS load, shutdown text.
4. Open **Inputs and Limits**. Record:
   * Input Source (should be Step+Direction Position);
   * Step Input Resolution / Input Resolution;
   * Electronic Gearing / step-input electronic gearing (SIEG);
   * Input Filter Setup;
   * Tracking Limits;
   * Reverse direction and Limit Switch Mode.
5. Open **Servo Tuning**. Record Kp, Ki, Kv, Kfv, Kfa, Kfj, Knp, Knv, Anti-Hunt and RAS.
   Leave the Motor Gains / vector torque settings locked unless Teknic tells you otherwise.
6. Open the **Scope / Performance Tuning** page. Note the current Monitor Port variable
   and range.

QuickSet 6.4.1's help describes the older Performance Tuning layout; the Eclipse manual
describes the Software Scope tabs (Scope Control, Main Gains, Motor Gains, Other Settings).
The concepts are the same.

### 5.3 Step resolution and electronic gearing — check this first

This is the servo-specific check most directly matched to "random short/long on the same
screw region, worse on small moves."

QuickSet's own help for **Step Input Resolution** says the resolution should be chosen so
the step/encoder numbers come out even. Otherwise the drive's command-position algorithm
rounds step commands up or down; over time that looks like lost steps, and some step
commands produce no motion until enough have accumulated. The Eclipse manual's
**Step Input Electronic Gearing** section makes the same point: with SIEG at N counts per
step, the axis can only be commanded to encoder counts that are multiples of N.

Check for each axis:

* Is the drive in **Step+Direction Position** mode?
* Is **Step Input Electronic Gearing (SIEG)** at its default **1:1** (one encoder count
  per step), or an integer value that was deliberately chosen?
* Is **Step Input Resolution** the motor's actual encoder resolution (the first/even
  choice in the list), or a non-even custom value?
* If someone deliberately changed SIEG to gain speed, does grblHAL's steps/mm match the
  new command resolution, and is the lost command resolution acceptable?

Record the values before changing them. A non-even step input resolution, or a SIEG value
that no longer matches the controller's steps/mm, is a strong candidate for the random
small-move errors. Correcting either changes the effective steps/mm, so recalculate the
grblHAL settings and re-check travel before running a job. Do not change the drive and
the controller settings at the same time without recording both.

The real machine was subsequently set to 1:2 electronic gearing; X/Y report about
177 steps/mm (about 0.00565 mm/step). The historical 440/367/560 values are not current.
The general rule remains: when SIEG changes, steps/mm scales by the ratio of counts per
step, and travel must be rechecked. If you change SIEG again, recalculate `$100-$102`
before moving. At 177 steps/mm, a 5000 mm/min traverse is only about 14.75 kHz, giving
much more pulse-timing margin than the earlier 36.7/30.6 kHz X/Y calibration.

Final reported calibration (2026-12-27): X and Y both sit around 177.xxx steps/mm,
within about half a step of each other, which is consistent with both axes using the
same servo and leadscrew. Z is the most accurate axis. A measured reversal lost motion
of about 0.005 mm is below the machine's repeatability and is being treated as zero.
The installed compensation is therefore `$160=0.04` (X), `$161=0.02` (Y), `$162=0`
(Z). At about 177 steps/mm the native whole-step rounding applies X as 7 steps
(~0.0395 mm) and Y as 4 steps (~0.0226 mm). Servo tuning is deferred until after the
first cuts in aluminium.

### 5.4 Step-input filter versus `$0`

The SSt-Eclipse has a programmable Step Input Filter. The manual (p.19-21) says to pick a
filter **shorter than the controller's minimum true step pulse width**; the filter is there
to reject noise pulses, not real steps. Its example uses a 5 µs filter with true 10 µs
pulses. A 5 µs filter rejects pulses of 5 µs or less.

The reported setup has filtering enabled **only on Z**, at roughly 500 ns (verify the exact
value in QuickSet). With `$0 = 5.0` µs that is far shorter than the true pulse width, so
the filter is not the cause of the X/Y behaviour. Do not change `$0` just to chase it.

There is a second half to the filter rule: the manual also says the **direction line**
must not change within the filter time of a step transition. This controller has
`$29 = 0.0` (no added pulse delay after a direction change). With a 500 ns filter that is
marginal: the direction line can change immediately before the first step pulse of a
reversal. `$29` is grblHAL's step pulse delay, applied when the direction changes. Setting
`$29=2.0` gives a 2 µs direction-to-step delay (grblHAL rounds values between 0 and 2 µs
up to 2 µs) without affecting the steady step rate. That is a cheap, safe test for Z.

If QuickSet actually shows a **5 µs** filter, the situation is different: `$0=5.0` would
put true pulses at the reject threshold. In that case, and only then, the controlled test
is `$0=10.0` (all three axes' current max step rates stay below 100 kHz, so 10 µs pulses
fit), a 5 µs filter, and `$29=10.0`. Change one setting at a time, back up first, and
restore the original if it does not help.

In all cases: do not set the filter equal to or wider than the true pulse width, and do
not widen the filter just to mask wiring noise. Use shielded twisted-pair step/dir wiring
with the control ground returned to the controller, not to chassis/earth at several
points.

### 5.5 Scope capture

Use the drive's Software Scope to see whether the motor is following the command.

1. Set **Trigger Mode** to **Single**.
2. Set **Trigger Source** to **Start of Positive Command** (then repeat with **Start of
   Negative Command**).
3. Set **Monitor Port** to **Position Error** / **Position Tracking Error** and choose a
   range that keeps the trace on screen (start around the current following-error scale;
   do not use a huge range that hides small errors).
4. Start with a timebase around 50-200 ms/div for a 5-10 mm move. Use a faster timebase
   for the first few milliseconds after command start and after the command ends.
5. From the controller, run a low-feed, moderate move with a dwell after it. Capture.
6. Repeat at a higher feed, a smaller move and a reversal. For Z, only with the axis
   mechanically supported and the travel clear.

What to look for:

* Position error rises during acceleration/constant velocity and **settles quickly** after
  the command ends.
* No sustained oscillation or growing error.
* Drive Events shows no shutdown, torque saturation or disabled interval.
* Actual/commanded torque does not stay pegged at the limit.

If position error is still large when grblHAL reports Idle, add a dwell to the measurement;
the servo is still settling. If the drive shuts down, note the exact code and read §6.
If QuickSet and the controller disagree about how far the motor was commanded to move,
look at step resolution/SIEG and the step/dir signals. If both say the motor reached the
commanded position but the indicator says otherwise, look at the coupling/nut/bearing.

---

## 6. Z drop and drive faults

The controller only sees a **combined** fault: the four Ready~ signals are ORed into ST0.
It cannot tell you which drive faulted. QuickSet and the drive's green LED can.

When a shutdown occurs, the green status LED blinks a code (90% on / 10% off for a safety
shutdown; 10% on / 90% off is a drive-failure pattern). Record the blink count immediately,
then open QuickSet's Shutdown Info. The most relevant codes from the manual (Appendix D):

| Code | Meaning | What to check |
|---:|---|---|
| 4 | Drive/motor over-temperature | Cooling, duty cycle, friction, ambient |
| 5 | Tracking error limit exceeded | Load, acceleration, tuning, binding, bus voltage, loose coupling in dual-loop mode |
| 6 | RMS torque limit exceeded | Sustained friction/binding, misalignment, motor sizing, excessive duty, tuning |
| 7 | Minimum motor-encoder timing violated | Encoder cable/shield, loose pins, noise, encoder speed |
| 9 | Illegal commutation state | Commutation/hall wiring, noise, motor |
| 17 | Coupling error limit exceeded | Mechanical coupling between motor and load encoder |
| 20 | Step-input noise problem | Step/dir wiring, burst pulsing, filter setting, direction transitions |

If the drive **did not** fault, the most likely Z explanation is mechanical: the coupling
or nut slipped, the brake did not hold, or the load is not adequately counterbalanced.
Mark the motor shaft and the screw/coupling with a paint pen, then make a small supported
move and see whether the marks move relative to each other. A servo holding position with
zero error while the carriage falls is a mechanical/brake failure, not a tuning problem.

If Z has no failsafe brake, fit one (or add a counterbalance) before returning it to
service. A servo holding torque is not a safety device, and the manual notes that a
disabled drive can let a vertical axis fall. The drive's BEMF braking only applies in
specific power-loss arrangements and is not a substitute for a proper holding brake.

### 6.1 Keeping all drives enabled — decision for this machine

grblHAL's `$37` **is** per-axis; the firmware is not all-or-nothing. The T41U5XBB
breakout board is what ties all five axis enable signals together by default. The v2.07
board manual (p.16) documents an "Individual Stepper Enables" solder-jumper change for
separating an axis, but that is a PCB rework, not a firmware setting.

**Decision (2026-12-27): keep all drives enabled and do not modify the board.** The
machine is a v2.07 board. Use one of:

```text
$1=255          # simplest: never disable any axis
$1=25
$37=7           # keep all axes enabled after the 25 ms delay
```

This keeps Z held and all servos enabled. X/Y will make holding noise at rest; that is
the servo drives being enabled, not a fault. Address it with QuickSet Anti-Hunt and
per-axis tuning. Do not set `$37=4` with `$1=25` unless Z's enable has actually been made
independent in hardware.

If the machine later needs Z de-energized for service, a brake/counterbalance or external
enable arrangement is the safer route than modifying the v2.07 board. For reference only,
the v2.07 manual's "Individual Stepper Enables" procedure is on p.16 of the
[T41U5XBB v2.07 manual](../../grblHAL-teensy-4.x/T41U5XBB%20v207.pdf).

### 6.2 Temporarily inverting the global motor-fault input for bench tests

The global motor-fault input is part of the `$14` control-input invert mask, not the
unavailable per-axis `$745` setting. Bit 8 (`SIGNALS_MOTOR_FAULT_BIT`, value 256) inverts
it:

```text
old $14 = 70
temporary test value = 70 + 256 = 326
```

After setting `$14=326`, soft-reset the controller so the input state is re-evaluated.
The test board then comes up without `Pn:F` and can be unlocked for bench motion tests.
**This disables motor-fault protection — use it only on a test board, never on the real
machine.** Restore `$14=70` and soft-reset when finished; the board returns to `ALARM:17`
with `Pn:F`.

---

## 7. Servo tuning, only if the evidence says so

Do not start by retuning a machine that previously worked. Random errors on the same
screw region are more often mechanical or electrical. Tune only after:

* the coupling/nut/bearing/brake checks are clean;
* the drive shows no shutdown or step-input fault;
* step resolution/SIEG and the input filter are checked;
* the scope shows a repeatable following-error or overshoot problem that matches the
  measured error.

The Eclipse drive has position, velocity and current/torque loops. The QuickSet terms are:

* **Kv** — velocity-loop gain. Higher gives a stiffer, faster velocity response; too high
  gives overshoot, ringing or instability.
* **Kp** — position-loop gain. Higher reduces following error; too high causes oscillation
  and can trip tracking error.
* **Ki** — integrator. Drives steady-state error toward zero; too high causes overshoot and
  wind-up-like behaviour.
* **Kfv / Kfa / Kfj** — velocity, acceleration and jerk feed-forward. They reduce tracking
  error when the command profile is smooth; too much can add noise/torque chatter.
* **Knp / Knv** — inertia-matching terms. They adjust for motor/load inertia mismatch.
* **Anti-Hunt** — reduces buzzing/hunting at rest, not following error during a move.
* **RAS** — smooths the incoming step stream into a higher-order motion profile.

The QuickSet help's older tuning procedure is the standard order:

1. **Velocity loop (Kv):** with the drive disabled and the axis centred, use the `1-Kv
   Tune` setup or a small repetitive move from the controller. Enable, run the stimulus,
   increase Kv until there is roughly 2-5% velocity overshoot and no more than a few
   cycles of ringing. Then adjust **Kfv** to minimise steady-state velocity error.
2. **Position loop (Kp):** use the `2-Kp Tune` setup or scope the real move. Increase Kp
   for roughly 5% position overshoot, with a fast settle and no sustained oscillation.
   If a tracking-error shutdown occurs, reduce Kp.
3. **Integrator (Ki):** use `3-Ki Tune` or real moves. Tune for minimum settling time /
   tracking error without excessive overshoot. The older help suggests around 20%
   overshoot as a starting point, but on a machine that already has a known-good tune,
   do not start from zero unless you have saved the old values.
4. **Feed-forward:** adjust Kfa/Kfj only with a smooth controller command and after the
   basic loops are stable. Many axes need little or no acceleration/jerk feed-forward.
5. **Anti-Hunt:** enable if the axis buzzes/hunts at rest after tuning. It should not be
   used to hide a loose coupling or a mechanical resonance.

Practical rules:

* Tune **one axis at a time**, with the real load connected, limit switches working and
  the axis centred in its travel.
* The help's gain ranges (for example Kv 2,000-500,000, Kp 1,000-20,000, Ki 40-2,000) are
  examples for older drive families/units. Do not type them in as target values; use the
  drive's actual response.
* If the axis starts to oscillate by itself, stop the stimulus, disable the drive, and
  restore the saved configuration. Do not keep increasing gain.
* Save the `.mtr` after each axis and label it by axis/drive. Verify with real controller
  moves, not just the internal step stimulus.
* **Z is special:** tune it only with the head supported and a short safe travel, or leave
  it on its existing known-good tune. If Z's tracking error is caused by gravity/load,
  reducing acceleration or adding a counterbalance may be the real fix, not more gain.

The manual's `Motor Gains`/vector torque settings are locked by default and should be
changed only by experienced users with Teknic guidance. Leave them alone.

---

## 8. Adding grblHAL backlash compensation to the build

### 8.1 What exists upstream

grblHAL has native, compile-time backlash compensation in the core. In the checkout used
by this project it is controlled by:

```c
// src/grbl/config.h
#if !defined ENABLE_BACKLASH_COMPENSATION || defined __DOXYGEN__
#define ENABLE_BACKLASH_COMPENSATION Off
#endif
```

When enabled, the core adds the `backlash` field to each axis's settings and exposes:

* `$160` — X backlash compensation, mm
* `$161` — Y backlash compensation, mm
* `$162` — Z backlash compensation, mm

The implementation is in `src/grbl/motion_control.c` and `src/grbl/stepper.c`. On a
direction reversal it inserts a separate compensation move, marks it as a backlash
motion, and does not add those steps to the controller's reported machine position. It
rounds the configured distance to a whole number of steps. The current core includes
the later feed-rate fix (upstream commit `f40d5db`, May 2025) so the compensation move
uses the current motion's feed rate rather than forcing rapid.

This is **open-loop** compensation. It is not a plugin and it does not read the servo
encoder. It only helps repeatable, direction-dependent lost motion.

### 8.2 Build option in this project

The optional backlash build applies two patches:

* [`firmware/grblhal/patches/backlash_compensation.patch`](../firmware/grblhal/patches/backlash_compensation.patch)
  changes `#define ENABLE_BACKLASH_COMPENSATION Off` to `On` in the core
  `src/grbl/config.h`.
* [`firmware/grblhal/patches/backlash_direction_fix.patch`](../firmware/grblhal/patches/backlash_direction_fix.patch)
  adds the local stop/abort direction resync fix described in §8.6.

The normal build does not apply either patch. The define belongs in `config.h`, not
`my_machine.h`: core files such as `settings.c` include `config.h` directly and never
include the driver's `my_machine.h`.

From the project root:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass `
  -File firmware\grblhal\install_arduino_library.ps1 `
  -DriverRepo C:\Projects\Workshop\iMXRT1062 `
  -EnableBacklashCompensation
```

The script prompts for the libraries folder and library name as usual. If you use a
different checkout, substitute its path. For a manual/other-OS build, apply the base
patches and both optional patches:

```sh
git apply -p1 firmware/grblhal/patches/backlash_compensation.patch
git apply -p1 firmware/grblhal/patches/backlash_direction_fix.patch
```

After the library is installed, Arduino IDE → **File → Examples → RP-2415_T41U5XBB →
grblHAL_Teensy4_Upload** → Upload as usual. The installer prints a warning when the
optional patch is included.

As of 2026-12-27 the active `RP-2415_T41U5XBB` library has been rebuilt with this option
and compile-verified, and the test board has been flashed with the direction-fix build.
The real machine's controller has not been flashed; flashing it will reset the settings
as described in §8.3.

### 8.3 Back up and restore settings — mandatory

Compiling this option in grows `settings_t` by one float per axis. The core's
`SETTINGS_VERSION` does not change, so the controller cannot migrate the old
non-volatile layout. The compiled test build's `settings` symbol grew from 420 to 432
bytes. Expect the first boot after flashing to report a settings-read failure and restore
defaults.

Before flashing:

1. Connect SenderNG and use **Back up** in its **Grbl settings** dialog (or save the full
   `$$`, `$#`, `$N`, `$I`, `$pins` output). SenderNG writes a JSON backup carrying the
   controller identity.
2. Save the current values of at least:
   * `$0-$6`, `$14`, `$22`, `$23`, `$27`, `$29`, `$37`;
   * `$100-$102`, `$110-$112`, `$120-$122`, `$130-$132`;
   * `$10`, `$11`, `$12`, `$20`, `$21`, `$30`, `$32`;
   * all network/Ethernet settings if you rely on the console.
3. After flashing, expect a reset message. Restore from the backup (or re-enter the
   values), then verify them with `$$` and `$#`.
   The settings reset also clears the work coordinate offsets; save `$#` (G54-G59.3) and
   be ready to restore them with `G10 L2` once the controller is unlocked.
4. Confirm `$160=0`, `$161=0`, `$162=0` after restore. Do not set them yet.
5. Home and run a low-speed, no-load test move before any job. Do not assume the old
   steps/mm or travel limits survived.

### 8.4 Choosing values, if and when you use it

Measure the lost motion first (§4.2). Use a value that is a whole number of controller
steps; the core rounds anyway, but choosing an exact multiple makes the applied value
unambiguous. The arithmetic is:

```text
steps       = round(measured_backlash_mm × current_steps_per_mm)
$160/$161/$162 = steps / current_steps_per_mm
```

The table below is **only an example using the historical 440/367/560 values**. Do not use
it unless those are still your current `$100-$102`:

| Axis | Example steps/mm | 0.020 mm is nearest to | 0.030 mm is nearest to |
|---|---:|---:|---:|
| X | 440 | 9 steps = 0.020455 mm | 13 steps = 0.029545 mm |
| Y | 367 | 7 steps = 0.019074 mm | 11 steps = 0.029973 mm |
| Z | 560 | 11 steps = 0.019643 mm | 17 steps = 0.030357 mm |

Example only: with X at 440 steps/mm and a measured lost motion of 0.020 mm,
`$160=0.02045` is the 9-step value. Do not copy a value from another axis; each axis's
mechanical lost motion is different.

With the machine's final X/Y gearing around **177 steps/mm**, one step is about
0.00565 mm. The same arithmetic gives:

| Measured X/Y lost motion | Nearest whole steps | Value to program |
|---:|---:|---:|
| 0.020 mm | 4 | 0.02260 mm |
| 0.025 mm | 4 | 0.02260 mm |
| 0.030 mm | 5 | 0.02825 mm |
| 0.040 mm | 7 | 0.03955 mm |

At this resolution the 0.02-0.03 mm range is only 4-5 steps, so the quantisation is
significant. Recompute for Z separately from its current `$102`.

Start with **X or Y only**, at low speed, with a dial indicator. Run a small program that
reverses direction several times and measure both the position and the indicator. If the
compensation makes the error worse, set it back to 0. Leave Z at 0 until Z is mechanically
safe and proven.

### 8.5 Limitations and known upstream issues

* It only corrects a configured, repeatable reversal lost motion. It cannot correct random
  slip, drive faults, encoder noise, tuning error, thermal growth, or a falling Z.
* It is quantised to whole steps. With these steps/mm, one step is 0.0018-0.0027 mm, so
  values in the 0.02-0.03 mm range are representable, but not every value is exact.
* It adds planner moves at reversals, which can affect very short segments and arcs. The
  core has had backlash-specific fixes in the past; validate your actual jobs, especially
  arcs and short reversals.
* Upstream issue [grblHAL/core #992](https://github.com/grblHAL/core/issues/992) —
  position drifts by one compensation offset after a stop/abort when a reversal was
  already planned — is addressed locally by `backlash_direction_fix.patch` (§8.6); the
  upstream issue itself is still open. [grblHAL/core #452](https://github.com/grblHAL/core/issues/452)
  — small position drift with imperial screws — is not addressed. Treat the feature as
  **experimental** on this machine.
* The current core's implementation is in `motion_control.c` and `stepper.c`; if upstream
  changes it, re-read the patch and re-test before assuming the old values still behave
  the same way.

### 8.6 Local fix for the stop/abort drift (#992)

In the stock core, `mc_line()` updates the planned direction state `dir_negative` as soon
as a reversal is *planned*. If a stop or reset occurs while the previous move is still
running, the queued reversal and its compensation move are discarded, but `dir_negative`
still records the direction of the dropped reversal. `mc_sync_backlash_position()` resyncs
`target_prev` to the current position, but it does not resync `dir_negative`. The next
program therefore sees a false reversal and inserts one extra compensation move.

That is why **reset alone does not fix the stock bug**. A full re-home does: homing calls
`mc_backlash_init(cycle)` at the end of the cycle, which resets `dir_negative` for the
homed axes. Reset + full re-home is therefore a valid workaround on stock firmware;
reset without re-home is not.

The local patch fixes the state at its source:

* `stepper.c` keeps a persistent `last_step_dir` value, updated in the step ISR only when
  a step pulse is actually emitted (after the homing lock mask);
* `st_get_last_dir()` exposes the last direction and a validity mask;
* `mc_sync_backlash_position()` resyncs `dir_negative` from that last actual direction for
  axes with valid history.

The installer applies this patch automatically with `-EnableBacklashCompensation`. It was
tested on the T41U5XBB test board with a deliberately large `$160=0.2` and a stop during a
moving X move with a reversal queued:

| Firmware | 0.5 mm move after stop/restart |
|---|---:|
| No compensation (`$160=0`) | ~0.533 s |
| Old backlash build | ~0.689 s (extra compensation inserted) |
| Backlash build + direction fix | ~0.543 s (no extra compensation) |

Remaining limitation: a stop *inside* a compensation move is inherently ambiguous — the
axis is partway through taking up lost motion, and the simple direction record cannot
know how much compensation remains. Re-home after any stop if the machine's position must
be trusted, especially if the stop happened during a compensation move. This patch does
not address #452. The controlled old-vs-fixed comparison above was X-axis, feed-hold +
Ctrl-X; the scenario matrix additionally tested normal end, direct Ctrl-Y, hold+Ctrl-Y and
hold+resume on X. Homing, Z and other axes were not separately tested.

### 8.7 Stop scenarios: position loss vs. the backlash-state bug

The #992 bug is specifically about a forced stop/cancel that **drops queued moves**. It is
not a normal-end or pause/resume problem.

On this machine, SenderNG's **Stop** sends grblHAL's controlled stop `0x19` (Ctrl-Y),
which returns to Idle without an alarm. The panel's first **STOP** is a feed hold; its
second **STOP** sends a soft reset (Ctrl-X) while in Hold. Both drop queued moves, so both
are in the scope of this bug; neither loses position if the axis has already stopped.

| Action | Position lost? | Queued moves dropped? | Stock #992 risk | With local fix |
|---|---|---|---|---|
| Feed hold `!`, then resume `~` | No | No | No | No |
| Feed hold, then Ctrl-Y gentle stop | No | Yes | Yes | Resynced |
| Ctrl-Y while moving | No | Yes | Yes | Resynced |
| Feed hold to Hold:0, then Ctrl-X reset | No | Yes | Yes | Resynced |
| Ctrl-X while still moving | Yes | Yes | Yes, but re-home is already mandatory | Re-home still mandatory |
| E-stop / Halt / critical alarm | Yes | Yes | Irrelevant | Re-home mandatory |
| Normal program end | No | No | No | No |
| Reset after normal program end | No | No | No | No |

The matrix was tested on the T41U5XBB test board with the fixed firmware:

* Normal program end with the last executed direction positive: next positive move took
  ~0.453 s, i.e. no extra compensation.
* Normal program end with the last executed direction negative: next positive move took
  ~0.532 s, i.e. the normal one-time compensation on a real reversal. This confirms
  compensation is still active.
* Direct Ctrl-Y stop with a reversal queued: no alarm, position preserved, next positive
  move ~0.455 s — no extra compensation.
* Feed hold to Hold:0, then Ctrl-Y: next positive move ~0.455 s — no extra compensation.
* Feed hold to Hold:0, then resume: both queued moves completed and MPos returned to its
  starting value.
* Feed hold to Hold:0, then Ctrl-X (earlier controlled test): old build ~0.689 s, fixed
  build ~0.543 s, no-compensation baseline ~0.533 s.

So a "gentle" Ctrl-Y stop does **not** lose position and does not require re-homing just
for position loss. On stock firmware it can still trigger the extra compensation because
it calls the same `sync_position()` path after dropping queued moves; the local fix
resyncs that state. A soft reset after Hold:0 is similar: position is not lost if the
axis has stopped, but queued moves are dropped and the stock bug can occur. A reset while
still moving, E-stop, or a critical alarm loses position by definition and requires
re-homing regardless.

Normal program end is safe: there is no dropped queued reversal, so the direction state
matches the last executed move. A subsequent move in the opposite direction will
legitimately compensate once; that is normal compensation, not drift.

---

## 9. Suggested order of work

1. **Make Z safe:** lower/support it, inspect brake/counterbalance, remove tooling.
2. **Keep all drives enabled:** use `$1=255` (or `$1=25` with `$37=7`). No board
   modification. Accept the servo holding noise and address it with QuickSet Anti-Hunt
   and per-axis tuning if needed.
3. **Back up** controller and QuickSet configs.
4. **Check the scale before moving:** if SIEG was changed from 9/9/8 to 1:2, verify the
   current `$100-$102` (X/Y roughly 177 steps/mm) and travel (§5.3). A wrong steps/mm can
   crash an axis.
5. **Inspect mechanics:** coupling marks/set screws, nut/flange, bearings, gibs, lubrication,
   brake. Fix anything loose before tuning.
6. **Connect QuickSet read-only:** record model/status/shutdown history, Input Source,
   Step Input Resolution, SIEG, Input Filter Setup, Tracking Limit, gains.
7. **Check Z's filter timing:** the reported Z filter is about 500 ns; `$0=5.0` is fine,
   and `$29=2.0` gives a safe direction setup delay. Verify the exact filter value.
8. **Measure:** long-move scale, reversal lost motion, dwell vs immediate reading, and the
   enabled push-release test (§4.4).
9. **Scope** a few real controller moves. If a drive fault appears, use the LED code and
   QuickSet shutdown text.
10. **Tune only if indicated**, one axis at a time, with saved configs. Z only when safe.
11. **Then, and only then**, build and test backlash compensation for X/Y. The optional
   build includes the local stop/abort direction-resync fix (§8.6). Leave Z at zero until
   its mechanical/brake issue is resolved and verified.

---

## 10. Sources

* Teknic, *SSt-Eclipse Servo Drives Installation Manual*, v1.92, October 2025:
  [`E2-3L_SERVO_DRIVER_manual.pdf`](E2-3L_SERVO_DRIVER_manual.pdf). See especially
  "Step & Direction Signaling" (p.19-21), "Using QuickSet Software" (p.28-33),
  "Using the Real-Time Software Scope" (p.34-40), "Step Input Electronic Gearing"
  (p.60-62), and Appendix D LED codes (p.74-75).
* QuickSet 6.4.1 help (`QUICKSET.chm`, installed from `tools/QS 6.4.1.zip`): tuning
  strategies, Step Input Resolution, Electronic Gearing, input filter and shutdown topics.
* [T41U5XBB v2.07 board manual](../../grblHAL-teensy-4.x/T41U5XBB%20v207.pdf), "Individual
  Stepper Enables" (p.16). The machine is a v2.07 board; the manual notes that
  independent enables are no longer available as of V2.10, and this machine is not being
  modified.
* grblHAL core source in the project's `iMXRT1062/grblHAL_Teensy4/src/grbl` checkout:
  `config.h`, `settings.h`, `settings.c`, `motion_control.c`, `stepper.c`.
* grblHAL/core issue #159, "$37 - Stepper deenergize mask don't work", where the
  T41U5XBB shared-enable jumper is identified: <https://github.com/grblHAL/core/issues/159>.
* grblHAL/core issue #992, "Position drifts by one backlash compensation offset after stop
  mid-program": <https://github.com/grblHAL/core/issues/992>.
* grblHAL/core issue #452, "Backlash Compensation cause position drift":
  <https://github.com/grblHAL/core/issues/452>.
* grblHAL/core issue #747, "BACKLASH COMPENSATION ARC BUG":
  <https://github.com/grblHAL/core/issues/747>.
