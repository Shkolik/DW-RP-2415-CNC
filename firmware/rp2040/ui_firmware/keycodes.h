/*
 * keycodes.h -- panel key ids, display names and the UART keycode alphabet.
 *
 * The bytes sent to the Teensy are defined by docs/interface.md section 3.1 and
 * must never be invented here.  ENTER / ESC / SCROLL up / SCROLL down are local
 * to the RP2040 and are deliberately *not* translatable to a byte.
 *
 * Link: UART0 TX on GP28, 115200 8N1.  Keycodes are one byte per key
 * transition; panel command packets (file browser) are framed with 0x02.
 * The return path (Teensy TX -> UART0 RX on GP29, J2.1 <-> J6.2 jumper)
 * carries the reply lines of the display plugin's panel link.
 */

#ifndef KEYCODES_H
#define KEYCODES_H

#include <Arduino.h>

// ---------------------------------------------------------------------------
// Keycode link (RP2040 -> Teensy)
// ---------------------------------------------------------------------------
#define KEYCODE_UART_TX_PIN 28
#define KEYCODE_UART_RX_PIN 29   // GP29 = UART0 RX; Teensy TX via J2.1<->J6.2
#define KEYCODE_UART_BAUD   115200
#define KEYCODE_JOG_CANCEL  0x18   // CAN: "key released -> cancel jog" (interface.md 3.1)

// ---------------------------------------------------------------------------
// Panel keys.  The order matches the panel legend order (docs/ui-pages.md s.6)
// and is only used for tables -- the row/column mapping lives in keypad_scan.cpp.
// ---------------------------------------------------------------------------
enum KeyId : uint8_t {
  KEY_ENTER = 0,
  KEY_ESC,
  KEY_START,
  KEY_F1,
  KEY_SCROLL_UP,
  KEY_UP,          // jog Y+
  KEY_STOP,
  KEY_F2,
  KEY_LEFT,        // jog X-
  KEY_HOME,
  KEY_RIGHT,       // jog X+
  KEY_ZUP,         // jog Z+
  KEY_SCROLL_DOWN,
  KEY_DOWN,        // jog Y-
  KEY_SET_ORIGIN,
  KEY_ZDN,         // jog Z-
  KEY_COUNT
};

// Long names: used by the serial debug log and by keypad_test.
inline const char *key_name(KeyId k)
{
  static const char *const NAMES[KEY_COUNT] = {
    "ENTER", "ESC", "START", "F1", "SCROLL_UP", "UP", "STOP", "F2",
    "LEFT", "HOME", "RIGHT", "ZUP", "SCROLL_DOWN", "DOWN", "SET_ORIGIN", "ZDN"
  };
  return (k < KEY_COUNT) ? NAMES[k] : "--";
}

// Short names for the 7-column KEY field on the DIAG page.
inline const char *key_name_diag(KeyId k)
{
  static const char *const NAMES[KEY_COUNT] = {
    "ENTER", "ESC", "START", "F1", "SCR_UP", "UP", "STOP", "F2",
    "LEFT", "HOME", "RIGHT", "ZUP", "SCR_DN", "DOWN", "SET_ORG", "ZDN"
  };
  return (k < KEY_COUNT) ? NAMES[k] : "--";
}

// Keys that stay inside the RP2040 (interface.md 3.2): never sent anywhere.
inline bool key_is_local(KeyId k)
{
  switch (k) {
    case KEY_ENTER:
    case KEY_ESC:
    case KEY_SCROLL_UP:
    case KEY_SCROLL_DOWN:
      return true;
    default:
      return false;
  }
}

// Keys that are held: byte on press, 0x18 on release (interface.md 3.1).
inline bool key_is_jog(KeyId k)
{
  switch (k) {
    case KEY_LEFT:
    case KEY_RIGHT:
    case KEY_UP:
    case KEY_DOWN:
    case KEY_ZUP:
    case KEY_ZDN:
      return true;
    default:
      return false;
  }
}

// The single byte for a press, or 0 when the key has no byte at all.
inline uint8_t key_press_byte(KeyId k)
{
  switch (k) {
    case KEY_START:         return 0x7E;  // '~' cycle start / resume
    case KEY_STOP:          return 0x21;  // '!' feed hold
    case KEY_HOME:          return 0x48;  // 'H' homing cycle
    case KEY_SET_ORIGIN:  return 0x4F;  // 'O' plugin: G10 L20 P0 X0 Y0 Z0 (set origin)
    case KEY_F1:            return 0x68;  // 'h' cycle jog mode
    case KEY_F2:            return 0x6D;  // 'm' cycle jog distance modifier
    case KEY_LEFT:          return 0x4C;  // 'L' jog X-
    case KEY_RIGHT:         return 0x52;  // 'R' jog X+
    case KEY_UP:            return 0x46;  // 'F' jog Y+
    case KEY_DOWN:          return 0x42;  // 'B' jog Y-
    case KEY_ZUP:           return 0x55;  // 'U' jog Z+
    case KEY_ZDN:           return 0x44;  // 'D' jog Z-
    default:                return 0x00;  // local keys: never sent
  }
}

// ---------------------------------------------------------------------------
// Link helpers.  Called from setup() only.
// ---------------------------------------------------------------------------
inline void keycode_uart_begin()
{
  // GP28 = UART0 TX, GP29 = UART0 RX (both valid UART0 alternates).
  Serial1.setTX(KEYCODE_UART_TX_PIN);
  Serial1.setRX(KEYCODE_UART_RX_PIN);
  Serial1.begin(KEYCODE_UART_BAUD);
}

inline void keycode_write_raw(uint8_t byte)
{
  Serial1.write(byte);
}

// Press: exactly one byte, and only for keys that have one.
inline void keycode_send_press(KeyId k)
{
  const uint8_t b = key_press_byte(k);
  if (b != 0x00) Serial1.write(b);
}

// Release: jog keys must cancel the jog, everything else sends nothing.
inline void keycode_send_release(KeyId k)
{
  if (key_is_jog(k)) Serial1.write((uint8_t)KEYCODE_JOG_CANCEL);
}

#endif  // KEYCODES_H
