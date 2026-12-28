/*
 * lcd_hd44780.h -- bare-metal 4-bit HD44780 driver with a 4x20 shadow buffer.
 *
 * Panel : Hantronix HDM20416L-1-L30S (HD44780 / KS0066U), 20 columns x 4 rows.
 * Wiring: RS=GP0  E=GP1  D4=GP2  D5=GP3  D6=GP4  D7=GP5, R/W tied to GND.
 *
 * There is no busy-flag read (R/W is grounded), so every byte is followed by a
 * fixed 40 us delay -- longer than the controller's 37 us worst-case instruction
 * time.  A full 80-cell repaint therefore costs ~7 ms; it is spread over many
 * loop() passes by lcd_flush_step(), never done in one blocking burst.
 *
 * Usage: draw into the shadow buffer (lcd_blank_shadow / lcd_put / lcd_puts),
 * then call lcd_flush_step() repeatedly from loop().  Only cells whose shadow
 * character differs from what the panel already shows are written.
 */

#ifndef LCD_HD44780_H
#define LCD_HD44780_H

#include <Arduino.h>

// Fixed pin map
#define LCD_PIN_RS 0
#define LCD_PIN_E  1
#define LCD_PIN_D4 2
#define LCD_PIN_D5 3
#define LCD_PIN_D6 4
#define LCD_PIN_D7 5

enum : uint8_t {
  LCD_COLS = 20,
  LCD_ROWS = 4
};

// Initialise the panel (blocking, setup() only): 8-bit -> 4-bit handshake,
// function set, display off/clear/on.  Leaves the panel blank, shadow and
// panel model both cleared, ready for the first render.
void lcd_begin();

// Hardware clear (0x01, ~2 ms) plus a matching shadow/panel model reset.
void lcd_clear_panel();

// Shadow buffer only -------------------------------------------------------
void lcd_blank_shadow();                                   // fill with spaces
void lcd_put(uint8_t row, uint8_t col, char c);            // one cell
void lcd_puts(uint8_t row, uint8_t col, const char *text); // NUL terminated, clipped
void lcd_puts_pad(uint8_t row, uint8_t col, uint8_t width, const char *text);

// Panel side ---------------------------------------------------------------
// Write up to max_cells changed cells.  Returns true when the panel matches the
// shadow buffer, false when more work is pending (call again next loop pass).
bool lcd_flush_step(uint8_t max_cells);

// Forget what the panel is showing: the next flush writes every cell.
void lcd_force_full_flush();

// Number of cells that differ from the panel (diagnostics only).
uint8_t lcd_dirty_count();

#endif  // LCD_HD44780_H
