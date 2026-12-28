/*

  plugin_t41_display_wire.cpp - C++ shim for the Wire2 (LPI2C4) status link.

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

  WHY THIS FILE EXISTS

  plugin_t41_display.c is C, like every other grblHAL plugin, but Teensyduino's
  Wire2 is a C++ object. The three calls that actually move the frame therefore
  have to be in a C++ translation unit. This file holds those three calls and
  nothing else: the frame layout, CRC, payload and 50 ms cadence all stay in the
  C plugin. The grblHAL iMXRT1062 driver uses the same pattern for SPI
  (src/t4_spi.cpp wraps the SPI object for C callers).

  Wire2 is LPI2C4 (libraries/Wire/WireIMXRT.cpp, i2c4_hardware). Its transmit
  buffer is BUFFER_LENGTH + 1 bytes with byte 0 reserved for the address
  (WireIMXRT.h:174, beginTransmission() at WireIMXRT.h:80-84), so a 48-byte frame
  plus the address byte is one transaction and is never split. The static_assert
  below makes that a compile-time requirement rather than a comment.

*/

#include "driver.h"

#if DISPLAY_ENABLE == 250

#include <Arduino.h>
#include <Wire.h>

#include "plugin_t41_display.h"

// One transaction must be able to hold the address byte plus the whole frame.
// On this core BUFFER_LENGTH is 136 (WireIMXRT.h:35), so 48 bytes is far inside
// the limit - this guard fails the build if a future core shrinks the buffer,
// because a split transaction would break the framing rule in interface.md 1.1.
static_assert(T41_DISPLAY_FRAME_SIZE <= BUFFER_LENGTH,
              "frame does not fit in one Wire2 transaction - the one-frame-one-transaction rule would break");

#ifdef __cplusplus
extern "C" {
#endif

void t41_display_i2c_begin (void)
{
    Wire2.setSDA(T41_DISPLAY_SDA_PIN);      // pin 25, JP5 pin 4, net "SDA"
    Wire2.setSCL(T41_DISPLAY_SCL_PIN);      // pin 24, JP5 pin 5, net "SCL"
    Wire2.begin();                          // resets LPI2C4 and muxes the pins
    Wire2.setClock(T41_DISPLAY_I2C_HZ);     // begin() leaves it at 100 kHz, so this must come after
}

uint8_t t41_display_i2c_send (const uint8_t *data, size_t len)
{
    Wire2.beginTransmission(T41_DISPLAY_I2C_ADDR);  // stores address << 1 in txBuffer[0]

    if(Wire2.write(data, len) != len) {
        // Cannot happen for a 48-byte frame (see static_assert). Report it as a
        // bus error rather than let a truncated frame look like a good one.
        return 4;
    }

    // 0 = ACKed, non-zero = no link (codes in plugin_t41_display.h).
    return Wire2.endTransmission();                 // sends STOP, then returns
}

#ifdef __cplusplus
}
#endif

#endif // DISPLAY_ENABLE == 250

// end of plugin_t41_display_wire.cpp
