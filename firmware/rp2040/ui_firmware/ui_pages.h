/*
 * ui_pages.h -- the UI screens, rendered into the LCD shadow buffer.
 *
 * Top-level screens (page indicator in the top-right corner):
 *   0 STATUS  WORK position (WPos): state + flags, X/Y then Z + feed, and on
 *             row 3 the spindle + jog state (or, while a file job is
 *             streamed, the spindle + the job's file name)
 *   1 MPos    MACHINE position (MPos) X/Y/Z, most decimals that fit,
 *             ENTER toggles mm <-> inch
 *   2 OPTIONS menu: Jobs (SD card browser) and Diagnostics (the old DIAG page)
 *
 * Sub-screens of OPTIONS (keep the [2] indicator): Diagnostics, Jobs, the
 * START JOB? confirmation screen.  While a job runs the UI is locked to the
 * job screen: SCROLL and jog keys are ignored; only in HOLD does ESC open the
 * "Cancel job?" prompt (Enter = cancel, ESC = dismiss).
 *
 * The alarm / fault banner replaces row 3 on every screen while state is ALARM
 * or ESTOP, and latches for 5 s after the condition clears.
 */

#ifndef UI_PAGES_H
#define UI_PAGES_H

#include <Arduino.h>

#include "keycodes.h"
#include "status_link.h"

#define UI_PAGE_COUNT       3u
#define UI_REFRESH_MS       250u   // 4 Hz
#define UI_BANNER_HOLD_MS   5000u  // banner latch after the alarm clears

// Axes exposed by the controller.  This machine is 3-axis (X, Y, Z): the A
// position and the A limit bit of the fixed 4-axis wire payload are ignored.
#define UI_AXIS_COUNT       3u

// Reset to the main screen, millimetres, no banner, no job.
void ui_pages_begin();

// Render the current screen into the LCD shadow buffer.  Called at 4 Hz and
// immediately after any key that changes what is displayed.
void ui_pages_render(const StatusData &status, KeyId last_key, uint32_t now_ms);

// Apply a key press.  Returns true when the UI consumed the key (it must not
// be sent to the controller as a keycode); false for keys that act on the
// controller (jog, START/STOP, HOME, F1/F2, SET ORIGIN ...).
bool ui_pages_handle_key(KeyId key, const StatusData &status, uint32_t now_ms);

// Poll reply lines arriving from the display plugin on UART0 RX (GP29).
// Returns true when something changed that needs an immediate repaint.
bool ui_pages_link_poll();

uint8_t ui_pages_current();

#endif  // UI_PAGES_H
