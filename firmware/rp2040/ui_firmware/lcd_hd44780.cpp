/*
 * lcd_hd44780.cpp -- see lcd_hd44780.h.
 *
 * GP0..GP5 are contiguous, so the whole 4-bit bus (RS, E, D4..D7) is one masked
 * GPIO write instead of six digitalWrite() calls.
 */

#include "lcd_hd44780.h"

#include <string.h>

// GP0..GP5 = RS, E, D4..D7
#define LCD_PORT_MASK 0x3Fu
#define LCD_BIT_RS    0x01u
#define LCD_BIT_E     0x02u

// HD44780 DDRAM base address of each display line on a 20x4 panel.
static const uint8_t LINE_BASE[LCD_ROWS] = { 0x00, 0x40, 0x14, 0x54 };

#define LCD_NO_ADDR 0xFFu

static char    g_shadow[LCD_ROWS][LCD_COLS];  // what the firmware wants shown
static char    g_panel[LCD_ROWS][LCD_COLS];   // what the panel is believed to show
static bool    g_known[LCD_ROWS][LCD_COLS];   // g_panel entry is valid
static uint8_t g_cursor_addr = LCD_NO_ADDR;   // DDRAM address the panel is at
static uint8_t g_scan_row;                    // flush_step() resume position
static uint8_t g_scan_col;

// ---------------------------------------------------------------------------
// Low level 4-bit bus
// ---------------------------------------------------------------------------
static inline void lcd_port_write(uint8_t value)
{
  gpio_put_masked(LCD_PORT_MASK, (uint32_t)value);
}

// Clock one nibble out.  wait_us is 0 for the three 8-bit->4-bit reset nibbles
// and 40 for every nibble of a real command/data byte.
static void lcd_nibble(uint8_t nibble, bool rs, uint16_t wait_us)
{
  const uint8_t v = (uint8_t)((rs ? LCD_BIT_RS : 0u) | ((nibble & 0x0Fu) << 2));

  lcd_port_write(v);                         // RS + data, E low
  delayMicroseconds(1);                      // address/data setup
  lcd_port_write((uint8_t)(v | LCD_BIT_E));  // E high
  delayMicroseconds(1);                      // >= 450 ns enable pulse
  lcd_port_write(v);                         // E low: controller latches
  if (wait_us) delayMicroseconds(wait_us);
}

static void lcd_write_byte(uint8_t value, bool rs)
{
  lcd_nibble((uint8_t)(value >> 4), rs, 40);
  lcd_nibble((uint8_t)(value & 0x0Fu), rs, 40);
}

static void lcd_command(uint8_t cmd)
{
  lcd_write_byte(cmd, false);
}

static uint8_t lcd_addr(uint8_t row, uint8_t col)
{
  return (uint8_t)(LINE_BASE[row & 0x03u] + (col % LCD_COLS));
}

// ---------------------------------------------------------------------------
// Shadow buffer accessors
// ---------------------------------------------------------------------------
void lcd_blank_shadow()
{
  memset(g_shadow, ' ', sizeof g_shadow);
}

void lcd_put(uint8_t row, uint8_t col, char c)
{
  if (row < LCD_ROWS && col < LCD_COLS) g_shadow[row][col] = c;
}

void lcd_puts(uint8_t row, uint8_t col, const char *text)
{
  if (row >= LCD_ROWS || col >= LCD_COLS || text == nullptr) return;
  while (*text != '\0' && col < LCD_COLS) {
    g_shadow[row][col] = *text++;
    col++;
  }
}

void lcd_puts_pad(uint8_t row, uint8_t col, uint8_t width, const char *text)
{
  if (row >= LCD_ROWS || text == nullptr) return;
  bool ended = false;
  for (uint8_t i = 0; i < width && (uint8_t)(col + i) < LCD_COLS; i++) {
    if (!ended && text[i] == '\0') ended = true;   // latch: after the NUL always space
    g_shadow[row][col + i] = ended ? ' ' : text[i];
  }
}

// ---------------------------------------------------------------------------
// Panel access
// ---------------------------------------------------------------------------
static void lcd_write_cell(uint8_t row, uint8_t col, char c)
{
  const uint8_t addr = lcd_addr(row, col);

  if (g_cursor_addr != addr) {
    lcd_command((uint8_t)(0x80u | addr));
    g_cursor_addr = addr;
  }
  lcd_write_byte((uint8_t)c, true);

  // DDRAM auto-increments, but column 19 of any line wraps to a different line
  // address on a 20x4 panel, so the cursor model is invalidated there.
  g_cursor_addr = (col + 1u < LCD_COLS) ? (uint8_t)(addr + 1u) : LCD_NO_ADDR;
}

void lcd_begin()
{
  for (uint8_t pin = LCD_PIN_RS; pin <= LCD_PIN_D7; pin++) {
    gpio_init(pin);
    gpio_set_dir(pin, GPIO_OUT);
    gpio_put(pin, 0);
  }
  lcd_port_write(0);

  delay(50);                        // > 40 ms after Vcc rises
  lcd_nibble(0x03, false, 0);       // 8-bit attempt 1
  delay(5);                         // > 4.1 ms
  lcd_nibble(0x03, false, 0);       // 8-bit attempt 2
  delayMicroseconds(200);           // > 100 us
  lcd_nibble(0x03, false, 0);       // 8-bit attempt 3
  delayMicroseconds(200);
  lcd_nibble(0x02, false, 0);       // switch the interface to 4 bit
  delayMicroseconds(200);

  lcd_command(0x28);                // function set: 4 bit, 2 lines, 5x8 font
  lcd_command(0x08);                // display off, cursor off, blink off
  lcd_command(0x01);                // clear display
  delay(2);                         // clear takes 1.52 ms
  lcd_command(0x06);                // entry mode: increment, no shift
  lcd_command(0x0C);                // display on, cursor off, blink off

  memset(g_shadow, ' ', sizeof g_shadow);
  memset(g_panel, ' ', sizeof g_panel);
  memset(g_known, 0, sizeof g_known);
  g_cursor_addr = 0x00;             // 0x01 left the address counter at 0
  g_scan_row = 0;
  g_scan_col = 0;
}

void lcd_clear_panel()
{
  lcd_command(0x01);
  delay(2);

  memset(g_shadow, ' ', sizeof g_shadow);
  memset(g_panel, ' ', sizeof g_panel);
  memset(g_known, 0xFF, sizeof g_known);  // panel is blank, and we know it
  g_cursor_addr = 0x00;
  g_scan_row = 0;
  g_scan_col = 0;
}

bool lcd_flush_step(uint8_t max_cells)
{
  uint8_t written = 0;

  for (uint16_t scanned = 0; scanned < (uint16_t)(LCD_ROWS * LCD_COLS); scanned++) {
    const uint8_t r = g_scan_row;
    const uint8_t c = g_scan_col;

    if (!g_known[r][c] || g_panel[r][c] != g_shadow[r][c]) {
      if (written >= max_cells) return false;  // more work next loop pass
      lcd_write_cell(r, c, g_shadow[r][c]);
      g_panel[r][c] = g_shadow[r][c];
      g_known[r][c] = true;
      written++;
    }

    if (++g_scan_col >= LCD_COLS) {
      g_scan_col = 0;
      if (++g_scan_row >= LCD_ROWS) g_scan_row = 0;
    }
  }
  return true;
}

void lcd_force_full_flush()
{
  memset(g_known, 0, sizeof g_known);
  g_cursor_addr = LCD_NO_ADDR;
}

uint8_t lcd_dirty_count()
{
  uint8_t n = 0;
  for (uint8_t r = 0; r < LCD_ROWS; r++) {
    for (uint8_t c = 0; c < LCD_COLS; c++) {
      if (!g_known[r][c] || g_panel[r][c] != g_shadow[r][c]) n++;
    }
  }
  return n;
}
