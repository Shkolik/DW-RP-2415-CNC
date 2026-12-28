/*
 * ui_firmware -- DW RP-2415 CNC UI coprocessor (RP2040-Zero).
 *
 * Target : Waveshare RP2040-Zero  (rp2040:rp2040:waveshare_rp2040_zero)
 * Specs  : docs/interface.md (wire protocol, keycodes) and docs/ui-pages.md.
 *
 * Links
 *   I2C1 slave  SDA GP14 / SCL GP15, addr 0x42  <- status frames from Teensy
 *   UART0 TX    GP28 115200 8N1                 -> keycodes + panel commands to Teensy
 *   UART0 RX    GP29 115200 8N1                 <- reply lines from the display plugin
 *                                                  (Teensy pin 1 TX; J2.1 <-> J6.2 jumper)
 *   USB  CDC    Serial                          -> debug log ONLY
 *
 * This file is loop() plumbing plus the key -> action policy.  The work is in:
 *   lcd_hd44780.*  4-bit HD44780 driver, 4x20 shadow buffer, incremental flush
 *   keypad_scan.*  1 kHz matrix scan, 5 ms debounce, stuck-key watchdog
 *   status_link.*  I2C1 slave frame receiver, CRC, counters, OFFLINE timeout
 *   ui_pages.*     screens (STATUS, MPos, OPTIONS/Jobs/Diagnostics), file
 *                  browser, confirm/job screen, cancel prompt, panel link
 *   keycodes.h     key ids, key names and the interface.md 3.1 byte alphabet
 *
 * Timing: display 4 Hz, keys acted on within one 1 ms scan, LCD writes chunked
 * to two cells per loop pass (~0.4 ms) so the I2C receive path is never starved.
 */

#include <Arduino.h>

#include "keycodes.h"
#include "keypad_scan.h"
#include "lcd_hd44780.h"
#include "status_link.h"
#include "ui_pages.h"

#define LCD_FLUSH_CELLS_PER_PASS 2u
#define UI_DEBUG 1

static uint32_t g_last_render_ms;
static KeyId    g_last_key = KEY_COUNT;   // KEY_COUNT = no key since boot
static bool     g_key_consumed[KEY_COUNT]; // last press was consumed by the UI

// ---------------------------------------------------------------------------
static void render_now(uint32_t now_ms)
{
  ui_pages_render(status_link_data(), g_last_key, now_ms);
  g_last_render_ms = now_ms;
}

#if UI_DEBUG
static void debug_key(const KeyEvent &ev)
{
  Serial.print(ev.kind == KEY_EV_PRESS ? "press   "
               : ev.kind == KEY_EV_RELEASE ? "release " : "STUCK   ");
  Serial.print(key_name(ev.key));
  Serial.print("  r");
  Serial.print(ev.row);
  Serial.print(" c");
  Serial.print(ev.col);
  Serial.println();
}
#endif

// ---------------------------------------------------------------------------
void setup()
{
  Serial.begin(115200);       // USB CDC, debug only -- never the keycode link
  keycode_uart_begin();       // GP28, 115200: the only bytes the Teensy sees

  lcd_begin();
  keypad_begin();
  status_link_begin();
  ui_pages_begin();

  render_now(millis());
  lcd_force_full_flush();     // paint everything once

#if UI_DEBUG
  Serial.println("ui_firmware: 20x4 UI coprocessor up");
#endif
}

void loop()
{
  const uint32_t now = millis();

  // Status frames: must be polled often; it also runs the 500 ms timeout.
  status_link_poll();

  // Back from OFFLINE: force a full redraw (interface.md 2.5).
  if (status_link_take_online_edge()) {
    lcd_force_full_flush();
    render_now(now);
  }

  // Reply lines from the display plugin (UART0 RX, GP29).
  if (ui_pages_link_poll()) {
    render_now(now);
  }

  // Keypad: 1 kHz scan, debounced edges.
  keypad_task(now);

  KeyEvent ev;
  while (keypad_pop_event(ev)) {
#if UI_DEBUG
    debug_key(ev);
#endif
    if (ev.kind == KEY_EV_STUCK) {
      // Stuck key (> 30 s): cancel any jog once, the scanner ignores the key
      // until it is released (interface.md 3.3).
      keycode_write_raw(KEYCODE_JOG_CANCEL);
    } else if (ev.kind == KEY_EV_PRESS) {
      g_last_key = ev.key;
      const bool consumed = ui_pages_handle_key(ev.key, status_link_data(), now);
      g_key_consumed[ev.key] = consumed;
      if (!consumed) {
        keycode_send_press(ev.key);    // one byte, jog press or command
      }
      render_now(now);                 // reflect any UI change immediately
    } else {
      if (!g_key_consumed[ev.key])
        keycode_send_release(ev.key);  // 0x18 for jog keys, nothing otherwise
      g_key_consumed[ev.key] = false;
    }
  }

  // 4 Hz repaint of the shadow buffer.
  if ((uint32_t)(now - g_last_render_ms) >= UI_REFRESH_MS) {
    render_now(now);
  }

  // Push at most two changed cells to the panel per pass.
  (void)lcd_flush_step(LCD_FLUSH_CELLS_PER_PASS);
}
