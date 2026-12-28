/*
 * status_link.cpp -- see status_link.h.
 *
 * Receive path (I2C, not SPI):
 *   - Wire1 is I2C1, put in SLAVE mode with 7-bit address 0x42 on GP14 (SDA)
 *     and GP15 (SCL).  The Teensy is the master; this end never transmits, so
 *     there is no onRequest handler and no clock-stretch deadlock on a read.
 *   - Wire1.onReceive() is called from the I2C1 interrupt handler, once per
 *     transaction: on STOP (normal case) and on a repeated START.  It is passed
 *     the number of bytes of the transaction that just ended.  The handler pops
 *     exactly that many bytes out of Wire's RAM buffer into a small staging
 *     buffer and publishes the transaction with a sequence counter.  That is
 *     all: no CRC, no decode, no LCD, no bus access, no blocking.  Everything
 *     else happens in status_link_poll() in main-loop context.
 *   - poll() takes the published transaction, checks the length, then validates
 *     sync + CRC and decodes.  A transaction is the unit of framing: anything
 *     that is not exactly 48 bytes is discarded whole and counted as bad, so a
 *     frame that dies half way can never shift or splice onto the next one --
 *     every transaction starts a fresh buffer.
 *
 * No transmit path: the RP2040 never drives SDA.
 */

#include "status_link.h"

#include <Wire.h>
#include <hardware/sync.h>
#include <string.h>

// ---------------------------------------------------------------------------
// Interrupt-context -> main-loop handoff
//
// g_isr_seq is the publish marker: it is incremented last, after the bytes and
// the length are in place, and poll() disables interrupts while it copies the
// pair out, so a transaction that arrives mid-copy is either taken whole or
// left for the next pass -- never half of one and half of another.
// ---------------------------------------------------------------------------
static volatile uint8_t  g_isr_buf[STATUS_FRAME_LEN];
static volatile uint8_t  g_isr_stored;   // bytes copied into g_isr_buf (<= 48)
static volatile uint8_t  g_isr_len;      // transaction length Wire reported
static volatile uint32_t g_isr_seq;      // completed transactions

static StatusData g_data;
static uint8_t    g_frame[STATUS_FRAME_LEN];

static uint32_t g_seen_seq;       // last transaction consumed by poll()
static uint32_t g_last_ok_ms;
static bool     g_online_edge;
static bool     g_seq_seen;

// ---------------------------------------------------------------------------
// CRC-16/CCITT-FALSE -- identical to the reference in interface.md 2.4.
// poly 0x1021, init 0xFFFF, no reflection, no final XOR.
// Check value: crc16_ccitt_false("123456789", 9) == 0x29B1
// ---------------------------------------------------------------------------
static uint16_t crc16_ccitt_false(const uint8_t *data, size_t len)
{
  uint16_t crc = 0xFFFF;
  while (len--) {
    crc ^= (uint16_t)(*data++) << 8;
    for (uint8_t i = 0; i < 8; i++) {
      crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
    }
  }
  return crc;
}

// Little-endian payload helpers (explicit, no aliasing or endian assumptions).
static int32_t rd_i32(const uint8_t *p)
{
  const uint32_t v = (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
                     ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
  return (int32_t)v;
}

static uint16_t rd_u16(const uint8_t *p)
{
  return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

// ---------------------------------------------------------------------------
// onReceive: interrupt context.  Short, non-blocking, no peripheral access
// beyond Wire's own RAM buffer.
// ---------------------------------------------------------------------------
static void status_link_on_receive(int len)
{
  if (len < 0) {
    len = 0;
  }

  // Read exactly the bytes of this transaction.  Only the first 48 are kept;
  // a longer transaction is counted as bad by poll() rather than being
  // truncated into something that might pass the CRC check.
  uint8_t stored = 0;
  for (int i = 0; i < len; i++) {
    const int b = Wire1.read();
    if (b < 0) {
      break;                       // defensive: Wire had nothing left
    }
    if (stored < (uint8_t)STATUS_FRAME_LEN) {
      g_isr_buf[stored++] = (uint8_t)b;
    }
  }

  g_isr_stored = stored;
  g_isr_len    = (uint8_t)((len > 255) ? 255 : len);
  g_isr_seq++;                     // publish
}

// ---------------------------------------------------------------------------
// Frame validation (main-loop context)
// ---------------------------------------------------------------------------
static void finish_frame(const uint8_t *f)
{
  const uint16_t crc_rx = (uint16_t)((uint16_t)f[44] | ((uint16_t)f[45] << 8));
  const uint16_t crc_calc = crc16_ccitt_false(f, 44);

  if (f[0] != STATUS_FRAME_SYNC || crc_rx != crc_calc) {
    g_data.bad_count++;            // drop silently, previous payload is kept
    return;
  }

  g_data.version = f[1];
  g_data.ok_count++;
  g_last_ok_ms = millis();

  if (!g_data.link_up) {
    g_data.link_up = true;
    g_online_edge = true;
  }

  if (f[1] != STATUS_PROTOCOL_VERSION) {
    // Structurally intact but a different protocol: keep the link up so the
    // failure is visibly "wrong version", not "dead link" (interface.md 4).
    g_data.bad_version = true;
    return;
  }
  g_data.bad_version = false;

  const uint8_t seq = f[2];
  if (g_seq_seen && seq != (uint8_t)(g_data.last_seq + 1u)) {
    g_data.gap_count++;
  }
  g_data.last_seq = seq;
  g_seq_seen = true;

  const uint8_t *p = &f[3];        // payload starts at offset 3
  // Payload x/y/z/a are WORK position (WPos): grblHAL reports WPos by
  // subtracting the work offset from the machine position; the Teensy did
  // that subtraction.  The MPos block follows the payload at offset 27.
  g_data.state    = p[0];
  g_data.alarm    = p[1];
  g_data.flags_a  = p[2];
  g_data.flags_b  = p[3];
  g_data.x        = rd_i32(&p[4]);
  g_data.y        = rd_i32(&p[8]);
  g_data.z        = rd_i32(&p[12]);
  g_data.a        = rd_i32(&p[16]);
  g_data.feed     = rd_u16(&p[20]);
  g_data.spindle  = rd_u16(&p[22]);
  g_data.wcs      = (f[43] <= 8u) ? f[43] : 0xFFu;   // active work coordinate system (was the reserved byte)

  // Machine position block (protocol v2): MPos X/Y/Z/A, 0.001 mm.
  g_data.mx       = rd_i32(&f[27]);
  g_data.my       = rd_i32(&f[31]);
  g_data.mz       = rd_i32(&f[35]);
  g_data.ma       = rd_i32(&f[39]);
}

// ---------------------------------------------------------------------------
void status_link_begin()
{
  memset(&g_data, 0, sizeof g_data);
  g_data.state = ST_OFFLINE;
  g_data.wcs = 0xFFu;
  g_data.link_up = false;
  g_data.bad_version = false;
  g_data.version = STATUS_PROTOCOL_VERSION;
  g_last_ok_ms = millis();
  g_online_edge = false;
  g_seq_seen = false;

  g_isr_stored = 0;
  g_isr_len = 0;
  g_isr_seq = 0;
  g_seen_seq = 0;

  // Pins must be selected before begin(): Wire1's variant defaults are the
  // (now spare) GP26/GP27, and setSDA()/setSCL() only take effect while the
  // interface is stopped.  Both pins are valid I2C1 alternate functions.
  Wire1.setSDA(SDA_PIN);
  Wire1.setSCL(SCL_PIN);
  Wire1.begin(STATUS_I2C_ADDR);    // slave mode: address, one argument only
  Wire1.onReceive(status_link_on_receive);

  // Wire keeps its receive bytes in a 256-byte buffer and hands onReceive the
  // transaction length, so a transaction longer than 48 bytes is still
  // detected as bad rather than being silently truncated to 48.
}

void status_link_poll()
{
  uint8_t len = 0;
  uint8_t stored = 0;
  bool    have;

  const uint32_t save = save_and_disable_interrupts();
  have = (g_isr_seq != g_seen_seq);
  if (have) {
    len = g_isr_len;
    stored = g_isr_stored;
    if (stored == (uint8_t)STATUS_FRAME_LEN) {
      memcpy(g_frame, (const void *)g_isr_buf, STATUS_FRAME_LEN);
    }
    g_seen_seq = g_isr_seq;
  }
  restore_interrupts(save);

  if (have) {
    if (len != (uint8_t)STATUS_FRAME_LEN || stored != (uint8_t)STATUS_FRAME_LEN) {
      // Short or over-long transaction: discard the whole thing so it can
      // never be spliced onto the next frame.
      g_data.bad_count++;
    } else {
      finish_frame(g_frame);
    }
  }

  const uint32_t now_ms = millis();
  if (g_data.link_up && (uint32_t)(now_ms - g_last_ok_ms) > STATUS_LINK_TIMEOUT_MS) {
    g_data.link_up = false;
    g_data.state = ST_OFFLINE;
  }
}

const StatusData &status_link_data()
{
  return g_data;
}

bool status_link_take_online_edge()
{
  const bool edge = g_online_edge;
  g_online_edge = false;
  return edge;
}
