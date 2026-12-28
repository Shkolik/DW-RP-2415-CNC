/*
 * status_link.h -- I2C1 slave receiver for the Teensy status frames.
 *
 * Link (docs/interface.md section 1.1 / 2):
 *   SDA = GP14, SCL = GP15, 7-bit slave address 0x42, 400 kHz Fast mode
 *   (the master sets the clock; this end only has to keep up).  The RP2040 is
 *   the slave: the Teensy writes, the RP2040 never transmits, so there is no
 *   onRequest handler and no read path at all.
 *
 *   Wiring: RP2040 GP14 -> JP5 pin 4 ("SDA" net, Teensy pin 25),
 *           RP2040 GP15 -> JP5 pin 5 ("SCL" net, Teensy pin 24),
 *           GND         -> JP5 pin 6.
 *   Note the board nets SDA on pin 25 and SCL on pin 24, i.e. the opposite of
 *   the naive "pin 24 is SDA" assumption -- see rp2040/README.md.
 *
 * Framing: one I2C transaction == one frame.  The master writes the 48 bytes in
 * a single START..STOP with no register/offset byte, so byte 0 of the transfer
 * is the frame's sync.  A transaction that is not exactly 48 bytes long
 * (master reset mid-frame, glitch) is discarded whole and counted as bad: it
 * can never be spliced onto the next transaction.
 *
 * Frame (48 bytes, little endian, protocol version 2):
 *   0 sync 0xA5 | 1 version 0x02 | 2 seq | 3..26 payload (WORK position) |
 *   27..42 machine position block MPos X,Y,Z,A (i32 each) | 43 rsvd |
 *   44..45 CRC-16/CCITT-FALSE over bytes 0..43 | 46..47 rsvd
 *
 * A frame is accepted only when sync, version and CRC are all correct; on any
 * failure it is dropped silently and the previous payload is kept.  If no valid
 * frame arrives for 500 ms the decoded state becomes 11 (OFFLINE) locally.
 */

#ifndef STATUS_LINK_H
#define STATUS_LINK_H

#include <Arduino.h>

// Fixed pin map (I2C1: SDA is the even pin, SCL the odd one -- GP14/GP15)
#define SDA_PIN 14
#define SCL_PIN 15

// 7-bit slave address, clear of 0x50 (EEPROM), 0x49 (grblHAL keypad) and
// 0x3C/0x3D (OLED); docs/interface.md 1.1.
#define STATUS_I2C_ADDR 0x42

#define STATUS_FRAME_LEN        48u
#define STATUS_FRAME_SYNC       0xA5u
#define STATUS_PROTOCOL_VERSION 2u
#define STATUS_LINK_TIMEOUT_MS  500u

// State codes (docs/interface.md 2.3) -- our own numbering, not grblHAL's.
enum : uint8_t {
  ST_IDLE = 0,
  ST_ALARM,
  ST_CHECK,
  ST_HOMING,
  ST_JOG,
  ST_RUN,
  ST_HOLD,
  ST_DOOR,
  ST_SLEEP,
  ST_ESTOP,
  ST_TOOL,
  ST_OFFLINE = 11
};

// flags_b jog fields (docs/interface.md 2.2)
#define STATUS_FLAGSB_JOG_MODE(b)   (((b) >> 2) & 0x03u)  // 0 fast, 1 slow, 2 step
#define STATUS_FLAGSB_JOG_MOD(b)    (((b) >> 6) & 0x03u)  // modifier index: 0 x1, 1 x0.1, 2 x0.01

// Decoded frame payload plus the link-health counters the DIAG page needs.
struct StatusData {
  // payload (interface.md 2.2)
  uint8_t  state;
  uint8_t  alarm;
  uint8_t  flags_a;   // bit0..3 X/Y/Z/A limit, bit4 motor fault, bit5 probe,
                      // bit6 flood, bit7 mist
  uint8_t  flags_b;   // bit0 hard limits, bit1 soft limits, bit2..3 jog mode,
                      // bit4 homed, bit5 MPG, bit6..7 jog modifier index
  // payload x/y/z/a: WORK position (WPos, mm x 1000) -- STATUS page
  int32_t  x;
  int32_t  y;
  int32_t  z;
  int32_t  a;
  // machine position block: MPos X/Y/Z/A (mm x 1000) -- MPos page
  int32_t  mx;
  int32_t  my;
  int32_t  mz;
  int32_t  ma;
  uint16_t feed;      // mm/min
  uint16_t spindle;   // RPM, 0 = stopped
  uint8_t  wcs;       // active work coordinate system id: 0=G54 ... 8=G59.3 (0xFF = unknown)

  // link health
  bool     link_up;      // a valid frame arrived within STATUS_LINK_TIMEOUT_MS
  bool     bad_version;  // sync + CRC good but version != 1
  uint8_t  version;      // last version byte seen on a structurally valid frame
  uint8_t  last_seq;     // last accepted sequence number
  uint32_t ok_count;     // structurally valid frames (sync + CRC)
  uint32_t bad_count;    // sync / CRC / short / long transactions
  uint32_t gap_count;    // sequence discontinuities
};

void status_link_begin();

// Poll the receiver: must be called often (every loop() pass).  Takes the
// transaction published by the onReceive interrupt handler, validates and
// decodes it, and runs the 500 ms OFFLINE timeout.
void status_link_poll();

const StatusData &status_link_data();

// True exactly once after the link comes back from OFFLINE, so the caller can
// force a full screen redraw (interface.md 2.5).
bool status_link_take_online_edge();

#endif  // STATUS_LINK_H
