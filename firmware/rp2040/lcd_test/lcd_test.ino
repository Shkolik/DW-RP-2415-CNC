/*
 * lcd_test -- bare-metal HD44780 4-bit bring-up proof for the DW RP-2415 UI panel.
 *
 * Target : Waveshare RP2040-Zero  (rp2040:rp2040:waveshare_rp2040_zero)
 * Panel  : Hantronix HDM20416L-1-L30S, 20x4, HD44780 / KS0066U compatible
 * Wiring : RS=GP0  E=GP1  D4=GP2  D5=GP3  D6=GP4  D7=GP5, R/W tied to GND
 *
 * No LiquidCrystal: the 4-bit protocol is implemented here. R/W is grounded, so
 * there is no busy-flag read -- every write is followed by a fixed delay longer
 * than the controller's worst-case instruction time (37 us typ., 40 us used).
 *
 * What this sketch proves:
 *   1. the 4-bit init sequence reached the panel (a panel still stuck in 8-bit
 *      mode shows two garbled rows instead of readable text),
 *   2. every one of the 20 columns and each of the 4 rows can be addressed and
 *      lit -- see the ruler / block patterns below,
 *   3. the panel keeps updating: a walking '*' plus a hex cycle counter at ~1 Hz.
 *
 * Pins GP0..GP5 are contiguous, so the whole LCD bus is one masked GPIO write.
 *
 * NOTE: the frame is built into a shadow buffer and streamed to the panel in
 * small chunks from loop(), so no pass ever blocks for more than ~1 ms.
 */

#include <Arduino.h>

// ---------------------------------------------------------------------------
// Pin map (fixed)
// ---------------------------------------------------------------------------
#define LCD_PIN_RS 0
#define LCD_PIN_E  1
#define LCD_PIN_D4 2
#define LCD_PIN_D5 3
#define LCD_PIN_D6 4
#define LCD_PIN_D7 5

#define LCD_COLS 20
#define LCD_ROWS 4

// GP0..GP5 = RS, E, D4..D7 -> one contiguous 6-bit field in the GPIO output reg
#define LCD_PORT_MASK 0x3Fu
#define LCD_BIT_RS    0x01u
#define LCD_BIT_E     0x02u

// HD44780 DDRAM base address of each display line on a 20x4 panel
static const uint8_t LINE_BASE[LCD_ROWS] = {0x00, 0x40, 0x14, 0x54};

// ---------------------------------------------------------------------------
// Low level 4-bit bus
// ---------------------------------------------------------------------------
static inline void lcd_port_write(uint8_t value)
{
  gpio_put_masked(LCD_PORT_MASK, (uint32_t)value);
}

// Clock one nibble out.  wait_us is the post-enable settle time: 0 for the
// three 8-bit->4-bit reset nibbles, 40 us (>= the 37 us instruction time) for
// every nibble of a real command/data byte.
static void lcd_nibble(uint8_t nibble, bool rs, uint16_t wait_us)
{
  const uint8_t v = (uint8_t)((rs ? LCD_BIT_RS : 0u) | ((nibble & 0x0Fu) << 2));

  lcd_port_write(v);                        // RS + data, E low
  delayMicroseconds(1);                     // address/data setup
  lcd_port_write((uint8_t)(v | LCD_BIT_E)); // E high
  delayMicroseconds(1);                     // >= 450 ns enable pulse
  lcd_port_write(v);                        // E low: controller latches
  if (wait_us) delayMicroseconds(wait_us);
}

static void lcd_write_byte(uint8_t value, bool rs)
{
  lcd_nibble((uint8_t)(value >> 4), rs, 40);
  lcd_nibble((uint8_t)(value & 0x0Fu), rs, 40);
}

static void lcd_command(uint8_t cmd) { lcd_write_byte(cmd, false); }

static void lcd_set_cursor(uint8_t row, uint8_t col)
{
  if (row >= LCD_ROWS) row = LCD_ROWS - 1;
  if (col >= LCD_COLS) col = LCD_COLS - 1;
  lcd_command((uint8_t)(0x80u | (uint8_t)(LINE_BASE[row] + col)));
}

// ---------------------------------------------------------------------------
// Initialisation: 8-bit -> 4-bit handshake, then normal 4-bit configuration.
// All waits are delay based (R/W grounded).
// ---------------------------------------------------------------------------
static void lcd_init()
{
  for (uint8_t pin = LCD_PIN_RS; pin <= LCD_PIN_D7; pin++) {
    gpio_init(pin);
    gpio_set_dir(pin, GPIO_OUT);
    gpio_put(pin, 0);
  }
  lcd_port_write(0);

  delay(50);                       // > 40 ms after Vcc rises
  lcd_nibble(0x03, false, 0);      // 8-bit attempt 1
  delay(5);                        // > 4.1 ms
  lcd_nibble(0x03, false, 0);      // 8-bit attempt 2
  delayMicroseconds(200);          // > 100 us
  lcd_nibble(0x03, false, 0);      // 8-bit attempt 3
  delayMicroseconds(200);
  lcd_nibble(0x02, false, 0);      // switch the interface to 4 bit
  delayMicroseconds(200);

  lcd_command(0x28);               // function set: 4 bit, 2 lines, 5x8 font
  lcd_command(0x08);               // display off, cursor off, blink off
  lcd_command(0x01);               // clear display
  delay(2);                        // clear needs 1.52 ms
  lcd_command(0x06);               // entry mode: increment, no shift
  lcd_command(0x0C);               // display on, cursor off, blink off
}

// Write up to LCD_COLS characters, no padding.
static void lcd_write_str(uint8_t row, uint8_t col, const char *text)
{
  lcd_set_cursor(row, col);
  while (*text && col < LCD_COLS) {
    lcd_write_byte((uint8_t)*text++, true);
    col++;
  }
}

// ---------------------------------------------------------------------------
// Self-test frames
// ---------------------------------------------------------------------------
static char g_fb[LCD_ROWS][LCD_COLS];
static uint8_t g_frame;        // which pattern
static uint32_t g_tick;        // cycles since boot, drives the counter/marker
static uint32_t g_last_frame_ms;
static bool g_painting;
static uint8_t g_paint_row;
static uint8_t g_paint_col;

static void fb_fill(uint8_t row, const char *text)
{
  for (uint8_t c = 0; c < LCD_COLS; c++) {
    char ch = text[c];
    g_fb[row][c] = ch ? ch : ' ';
  }
}

static void fb_build(uint8_t frame)
{
  static const char *const ROW0[3] = {
    "Hello HDM20416L 20x4",   // 20 chars: greeting + panel part number
    "HDM20416L 20x4 TEST",    // 19 chars, space padded
    "Hello 20x4 LCD TEST"     // 19 chars, space padded
  };
  static const char *const ROW1[3] = {
    "01234567890123456789",   // column ruler: every column shows its index
    "ABCDEFGHIJKLMNOPQRST",   // second full-width pattern
    "0123456789ABCDEFGHIJ"
  };
  static const char *const ROW2[3] = {
    "####################",   // solid block: all 20 columns on one row
    "====================",
    "********************"
  };

  fb_fill(0, ROW0[frame % 3]);
  fb_fill(1, ROW1[frame % 3]);
  fb_fill(2, ROW2[frame % 3]);

  // Row 3: dotted guide + walking marker (cols 0..15) + hex cycle counter.
  for (uint8_t c = 0; c < LCD_COLS; c++) g_fb[3][c] = '.';
  g_fb[3][(g_tick % 16u)] = '*';

  char cnt[8];
  snprintf(cnt, sizeof cnt, "%03lu", (unsigned long)(g_tick % 1000u));
  for (uint8_t i = 0; i < 3; i++) g_fb[3][16 + i] = cnt[i];
}

// Stream the shadow frame to the panel a few cells at a time.
static void paint_step(uint8_t max_cells)
{
  if (!g_painting) return;

  uint8_t written = 0;
  while (written < max_cells) {
    if (g_paint_col == 0) lcd_set_cursor(g_paint_row, 0);
    lcd_write_byte((uint8_t)g_fb[g_paint_row][g_paint_col], true);
    written++;
    if (++g_paint_col >= LCD_COLS) {
      g_paint_col = 0;
      if (++g_paint_row >= LCD_ROWS) {
        g_painting = false;
        return;
      }
    }
  }
}

// ---------------------------------------------------------------------------
void setup()
{
  Serial.begin(115200);   // USB CDC: debug only, never the keycode link
  lcd_init();

  g_frame = 0;
  g_tick = 0;
  fb_build(g_frame);
  g_paint_row = 0;
  g_paint_col = 0;
  g_painting = true;
  paint_step(80);         // setup() may block: paint the first frame outright
  g_last_frame_ms = millis();
  Serial.println("lcd_test: HD44780 4-bit, 20x4 panel");
}

void loop()
{
  const uint32_t now = millis();

  if (!g_painting && (uint32_t)(now - g_last_frame_ms) >= 800u) {
    g_last_frame_ms = now;
    g_frame = (uint8_t)((g_frame + 1u) % 3u);
    g_tick++;
    fb_build(g_frame);
    g_paint_row = 0;
    g_paint_col = 0;
    g_painting = true;
    Serial.print("frame ");
    Serial.print(g_frame);
    Serial.print(" tick ");
    Serial.println((unsigned long)g_tick);
  }

  paint_step(8);          // <= 8 cells per pass (~0.7 ms)
}
