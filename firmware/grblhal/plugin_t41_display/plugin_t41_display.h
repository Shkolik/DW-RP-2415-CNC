/*

  plugin_t41_display.h - pin mapping, frame layout and state codes for the
  hardware I2C status link to the RP2040 UI coprocessor.

  Part of grblHAL

  grblHAL is free software: you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation, either version 3 of the License, or
  (at your option) any later version.

  grblHAL is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
  GNU General Public License for more details.

  You should have received a copy of the GNU General Public License
  along with grblHAL. If not, see <http://www.gnu.org/licenses/>.

  Everything in this file is normative data copied from docs/interface.md.
  Change it there first.

*/

#ifndef _PLUGIN_T41_DISPLAY_H_
#define _PLUGIN_T41_DISPLAY_H_

#include <stddef.h>
#include <stdint.h>

// --------------------------------------------------------
// Physical link - hardware I2C on the Teensy's LPI2C4, i.e. the Wire2 object
// --------------------------------------------------------
//
// JP5 on the T41U5XBB is the board's I2C header and is used here as what it is,
// an I2C bus:
//
//   JP5 pin 4, net "SDA" -> Teensy pin 25 (LPI2C4 SDA) -> RP2040 GP14
//   JP5 pin 5, net "SCL" -> Teensy pin 24 (LPI2C4 SCL) -> RP2040 GP15
//   JP5 pin 6            -> GND
//
// !!! TRAP: the net names are NOT in pin order. SDA is pin 25 and SCL is pin 24,
// the opposite of the naive "pin 24 comes first" assumption. The Teensy core's
// own LPI2C4 table agrees (libraries/Wire/WireIMXRT.cpp, i2c4_hardware:
// sda_pins = {25}, scl_pins = {24}). Do not "fix" the numbers.
//
// 25 and 24 are Wire2's defaults, so setSDA()/setSCL() are in practice
// assertions rather than changes - they are called explicitly anyway so the pin
// choice cannot drift silently with a core update.
//
// Both pins are only free while I2C_ENABLE and I2C_STROBE_ENABLE are 0 (see the
// #error checks in plugin_t41_display.c). Pin 41 (JP5 pin 3, net "KPSTR") is not
// used by this plugin at all any more.
#define T41_DISPLAY_SDA_PIN     25
#define T41_DISPLAY_SCL_PIN     24
#define T41_DISPLAY_I2C_ADDR    0x42    // 7-bit slave address
#define T41_DISPLAY_I2C_HZ      400000  // 400 kHz Fast mode

// --------------------------------------------------------
// Status frame - docs/interface.md section 2.1
// --------------------------------------------------------

#define T41_DISPLAY_FRAME_SIZE      48
#define T41_DISPLAY_FRAME_SYNC      0xA5
#define T41_DISPLAY_PROTOCOL_VERSION 2
#define T41_DISPLAY_PAYLOAD_SIZE    24

// Frame offsets.
#define T41_DISPLAY_OFS_SYNC        0   // always T41_DISPLAY_FRAME_SYNC
#define T41_DISPLAY_OFS_VERSION     1   // T41_DISPLAY_PROTOCOL_VERSION
#define T41_DISPLAY_OFS_SEQ         2   // 0-255, increments every frame, wraps
#define T41_DISPLAY_OFS_PAYLOAD     3   // 24 bytes, see below
#define T41_DISPLAY_OFS_MPOS_X      27  // i32, 0.001 mm machine position (MPos) X
#define T41_DISPLAY_OFS_MPOS_Y      31  // i32, MPos Y
#define T41_DISPLAY_OFS_MPOS_Z      35  // i32, MPos Z
#define T41_DISPLAY_OFS_MPOS_A      39  // i32, MPos A (0 on a 3-axis machine)
#define T41_DISPLAY_OFS_WCS         43  // u8 active work coordinate system: 0=G54 ... 8=G59.3
#define T41_DISPLAY_OFS_CRC         44  // CRC-16/CCITT-FALSE over bytes 0..43, little endian
#define T41_DISPLAY_OFS_RESERVED2   46  // 0x00, 0x00

// Payload offsets, relative to T41_DISPLAY_OFS_PAYLOAD.
#define T41_DISPLAY_PL_STATE        0   // u8
#define T41_DISPLAY_PL_ALARM        1   // u8
#define T41_DISPLAY_PL_FLAGS_A      2   // u8
#define T41_DISPLAY_PL_FLAGS_B      3   // u8
#define T41_DISPLAY_PL_X            4   // i32, 0.001 mm WORK position (WPos)
#define T41_DISPLAY_PL_Y            8   // i32, WPos
#define T41_DISPLAY_PL_Z            12  // i32, WPos
#define T41_DISPLAY_PL_A            16  // i32, WPos A (0 on a 3-axis machine)
#define T41_DISPLAY_PL_FEED         20  // u16, mm/min
#define T41_DISPLAY_PL_SPINDLE      22  // u16, RPM

// flags_a
#define T41_DISPLAY_FLAGSA_X_LIMIT      (1 << 0)
#define T41_DISPLAY_FLAGSA_Y_LIMIT      (1 << 1)
#define T41_DISPLAY_FLAGSA_Z_LIMIT      (1 << 2)
#define T41_DISPLAY_FLAGSA_A_LIMIT      (1 << 3)
#define T41_DISPLAY_FLAGSA_MOTOR_FAULT  (1 << 4)
#define T41_DISPLAY_FLAGSA_PROBE        (1 << 5)
#define T41_DISPLAY_FLAGSA_FLOOD        (1 << 6)
#define T41_DISPLAY_FLAGSA_MIST         (1 << 7)

// flags_b
#define T41_DISPLAY_FLAGSB_HARD_LIMITS  (1 << 0)
#define T41_DISPLAY_FLAGSB_SOFT_LIMITS  (1 << 1)
#define T41_DISPLAY_FLAGSB_JOG_MODE(m)  (((m) & 0x03) << 2) // 0 = fast, 1 = slow, 2 = step
#define T41_DISPLAY_FLAGSB_HOMED        (1 << 4)
#define T41_DISPLAY_FLAGSB_MPG_MODE     (1 << 5)
#define T41_DISPLAY_FLAGSB_JOG_MODIFIER(i) (((i) & 0x03) << 6) // keypad modifier table index: 0 = x1, 1 = x0.1, 2 = x0.01

// --------------------------------------------------------
// Our state codes - docs/interface.md section 2.3
//
// These are NOT grblHAL's sys_state_t values, they are the codes the RP2040
// UI displays. Never put a sys_state_t bit mask on the wire.
// --------------------------------------------------------

#define T41_DISPLAY_STATE_IDLE          0
#define T41_DISPLAY_STATE_ALARM         1
#define T41_DISPLAY_STATE_CHECK_MODE    2
#define T41_DISPLAY_STATE_HOMING        3
#define T41_DISPLAY_STATE_JOG           4
#define T41_DISPLAY_STATE_RUN           5
#define T41_DISPLAY_STATE_HOLD          6
#define T41_DISPLAY_STATE_SAFETY_DOOR   7
#define T41_DISPLAY_STATE_SLEEP         8
#define T41_DISPLAY_STATE_ESTOP         9
#define T41_DISPLAY_STATE_TOOL_CHANGE   10
#define T41_DISPLAY_STATE_OFFLINE       11 // sent by the RP2040 only, never by this plugin

// --------------------------------------------------------
// Transport - implemented in plugin_t41_display_wire.cpp
//
// Wire2 is a C++ object, so the transaction calls cannot be made from the C
// plugin. The shim behind these two functions holds the Wire2 calls and nothing
// else - the frame format, CRC and timing stay in plugin_t41_display.c.
// --------------------------------------------------------

// Wire2.endTransmission() return values, Teensy core 1.62.0,
// libraries/Wire/WireIMXRT.cpp:95-153:
//
//   0  ACK - address and all bytes went out, STOP issued
//   2  NACK - address or data, the core does not distinguish the two
//   4  no address byte in the buffer, lost bus arbitration, bus-idle timeout
//      (16 ms), SCL-stretch timeout, or the 50 ms generic timeout
//   5  LPI2C FIFO error
//
// 1 and 3 (Arduino's "data too long" / "NACK on data") are never returned by the
// iMXRT implementation. Any non-zero value means "no link", interface.md 2.5.
#define T41_DISPLAY_I2C_ACK     0

#ifdef __cplusplus
extern "C" {
#endif

// Bring up LPI2C4 as master: SDA 25, SCL 24, 400 kHz, address 0x42.
void t41_display_i2c_begin (void);

// Send one complete frame as exactly one transaction. Returns endTransmission().
uint8_t t41_display_i2c_send (const uint8_t *data, size_t len);

// --------------------------------------------------------
// Entry points (called from grbl/plugins_init.h)
// --------------------------------------------------------

// Initialize the plugin. Exported as display_init() to match the grblHAL
// display plugin convention used by plugins_init.h.
void display_init (void);

// Release the I2C link and give the grblHAL/keypad hooks back to whoever held
// them before display_init() was called. Not needed in normal operation, the
// plugin lives as long as the firmware does.
void display_release (void);

// Diagnostic: frames sent since display_init() that the RP2040 did not ACK.
// Not reported anywhere - read it from a debugger or watch window if the link
// needs investigating.
uint32_t t41_display_link_errors (void);

#ifdef __cplusplus
}
#endif

#endif // _PLUGIN_T41_DISPLAY_H_
