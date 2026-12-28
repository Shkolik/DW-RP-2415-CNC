/*
 * keypad_test -- 8-GPIO key matrix bring-up for the DW RP-2415 UI panel.
 *
 * Target : Waveshare RP2040-Zero  (rp2040:rp2040:waveshare_rp2040_zero)
 * Wiring : rows GP6,GP7,GP8,GP9 (driven low one at a time)
 *          cols GP13,GP12,GP11,GP10 (inputs with internal pull-ups)
 *
 * A key reads as pressed when its column is low while its row is driven low.
 *
 * This sketch prints, at 115200 on the *USB* serial port (debug only -- this is
 * NOT the keycode link to the Teensy):
 *   - PRESS / RELEASE events, debounced (>= 5 ms stable on both edges),
 *     with the key NAME and the raw row/col that produced it,
 *   - a periodic "raw matrix mirror" so a stuck / shorted / open line is
 *     immediately obvious (a shorted row shows XXXX on that row, a shorted
 *     column shows X in all four rows),
 *   - a boot legend of the key map.
 *
 * Serial commands (single characters):  m = toggle the mirror,  r = print it once
 *
 * The debounce only reports edges -- no auto-repeat, no key-down stream.
 */

#include <Arduino.h>

// ===========================================================================
//  PHYSICAL WIRING -> LOGICAL ROW / COLUMN MAPPING
//
//  Connector J5 (8-pin FPC), confirmed by continuity, left to right:
//      pin1 ROW1   pin2 ROW2   pin3 ROW3   pin4 ROW4
//      pin5 COL4   pin6 COL3   pin7 COL2   pin8 COL1
//
//  The daughter board wires the header straight through in pin order:
//      pin1 -> GP6    pin2 -> GP7    pin3 -> GP8    pin4 -> GP9
//      pin5 -> GP13   pin6 -> GP12   pin7 -> GP11   pin8 -> GP10
//
//  ==> rows are natural:  logical row 0 = GP6 ... row 3 = GP9
//  ==> columns are natural too: logical col 0 = GP10 (J5 pin 8) ...
//      col 3 = GP13 (J5 pin 5), i.e. col_index = gpio - 10.  This matches the
//      schematic net names (KP_COL0 = GP10 ... KP_COL3 = GP13).
//
//  THE ONE THING LEFT TO CONFIRM ON THE BENCH is which physical key column is
//  "column 0".  The FPC numbering (COL1..COL4 on pins 8..5) says COL1 is pin 8 /
//  GP10, and that is what we assume; the panel's internal routing was not
//  buzzed key-by-key.  Press the TOP-LEFT key: it must report  ENTER r0 c0.
//  If it reports c3, the panel's columns arrive mirrored -- set
//  KP_MIRROR_COLUMNS to 1 just below (same switch as ui_firmware/keypad_scan.h,
//  and the PCB must match whatever you choose).
// ===========================================================================
#ifndef KP_MIRROR_COLUMNS
#define KP_MIRROR_COLUMNS 1   /* 1 = leftmost key column is on GP13 instead of GP10 */
#endif

static const uint8_t ROW_PINS[4] = {  6,  7,  8,  9 };  // row 0..3 = GP6..GP9
#if KP_MIRROR_COLUMNS
static const uint8_t COL_PINS[4] = { 13, 12, 11, 10 };  // col 0..3 = GP13..GP10
#else
static const uint8_t COL_PINS[4] = { 10, 11, 12, 13 };  // col 0..3 = GP10..GP13
#endif

// ===========================================================================
//  KEY MAP -- confirmed from the panel legend photograph, row-major from the
//  top-left.  Identical to rp2040/ui_firmware/keypad_scan.cpp; the two tables
//  must stay in sync.
//
//      row 0: ENTER        ESC          START         F1
//      row 1: SCROLL_UP    UP           STOP          F2
//      row 2: LEFT         HOME         RIGHT         ZUP
//      row 3: SCROLL_DOWN  DOWN         SET_ORIGIN  ZDN
//
//  Only orientation is left to confirm on the bench: that ROW1 is the physical
//  top row and COL1 the physical left column.  Press the top-left key -- this
//  sketch must print "ENTER r0 c0"; if it prints r3/c3 the FPC is fitted the
//  other way round.  (No other mapping work is outstanding.)
//
//  "UP/DOWN" jog Y, "ZUP/ZDN" jog Z -- see interface.md 3.1.
// ===========================================================================
static const char *const KEY_NAME[4][4] = {
  /* row 0 */ { "ENTER",       "ESC",  "START",         "F1"  },
  /* row 1 */ { "SCROLL_UP",   "UP",   "STOP",          "F2"  },
  /* row 2 */ { "LEFT",        "HOME", "RIGHT",         "ZUP" },
  /* row 3 */ { "SCROLL_DOWN", "DOWN", "SET_ORIGIN",  "ZDN" }
};

#define NUM_ROWS 4
#define NUM_COLS 4
#define NUM_KEYS (NUM_ROWS * NUM_COLS)

#define SCAN_INTERVAL_MS 1u    // 1 kHz scan
#define DEBOUNCE_MS      5u    // >= 5 ms stable before an edge is accepted
#define MIRROR_PERIOD_MS 1000u // raw mirror refresh

// ---------------------------------------------------------------------------
// Scan result
//
// `raw`       is the electrical matrix: every cell that measures closed.
// `effective` is what the debounce is allowed to see: a row showing more than
//             one closed column is rejected entirely.
// `ghost_rows` marks the rejected rows (bit r = row r).
//
// A closed key measures ~60 ohm and the matrix is passive with NO diodes, so
// pressing three corners of a rectangle makes the fourth corner read closed
// too.  Rather than guess which key was meant, such a row reports no key at
// all: the panel simply does nothing until the ambiguity is released.
// ---------------------------------------------------------------------------
struct ScanResult {
  uint16_t raw;
  uint16_t effective;
  uint8_t  ghost_rows;
};

static ScanResult scan_matrix()
{
  ScanResult res;
  res.raw = 0;
  res.effective = 0;
  res.ghost_rows = 0;

  for (uint8_t r = 0; r < NUM_ROWS; r++) {
    pinMode(ROW_PINS[r], OUTPUT);
    digitalWrite(ROW_PINS[r], LOW);
    delayMicroseconds(20);              // let the column pull-ups settle

    uint8_t cols = 0;
    uint8_t closed = 0;
    for (uint8_t c = 0; c < NUM_COLS; c++) {
      if (digitalRead(COL_PINS[c]) == LOW) {
        cols = (uint8_t)(cols | (1u << c));
        closed++;
      }
    }

    pinMode(ROW_PINS[r], INPUT);        // restore: row idle, high-Z
    digitalWrite(ROW_PINS[r], LOW);     // no pull-up on an idle row

    const uint16_t bits = (uint16_t)((uint16_t)cols << (r * NUM_COLS));
    res.raw = (uint16_t)(res.raw | bits);

    if (closed > 1u) {
      res.ghost_rows = (uint8_t)(res.ghost_rows | (1u << r));  // ambiguous row
    } else {
      res.effective = (uint16_t)(res.effective | bits);
    }
  }
  return res;
}

// ---------------------------------------------------------------------------
// State
// ---------------------------------------------------------------------------
static bool       g_raw_last[NUM_KEYS];
static bool       g_stable[NUM_KEYS];
static uint32_t   g_raw_change_ms[NUM_KEYS];
static uint32_t   g_last_scan_ms;
static uint32_t   g_last_mirror_ms;
static bool       g_mirror = true;     // mirror mode defaults on for bring-up
static ScanResult g_last_scan;

// ---------------------------------------------------------------------------
// Reporting
// ---------------------------------------------------------------------------
static void print_event(uint8_t key_index, bool pressed)
{
  const uint8_t r = (uint8_t)(key_index / NUM_COLS);
  const uint8_t c = (uint8_t)(key_index % NUM_COLS);

  Serial.print(pressed ? F("PRESS   ") : F("RELEASE "));
  Serial.print(KEY_NAME[r][c]);
  Serial.print(F("  r"));
  Serial.print(r);
  Serial.print(F(" c"));
  Serial.print(c);
  Serial.print(F("  (GP"));
  Serial.print(ROW_PINS[r]);
  Serial.print(F("/GP"));
  Serial.print(COL_PINS[c]);
  Serial.println(F(")"));
}

// 4 x 4 ASCII mirror of the raw (undebounced) matrix plus the four names of
// each row, so a stuck/shorted line and the mapping can be read off directly.
static void print_mirror(const ScanResult &res)
{
  Serial.print(F("--- raw matrix mirror  "));
  Serial.print(millis());
  Serial.println(F(" ms   (X = cell closed) ---"));

  for (uint8_t r = 0; r < NUM_ROWS; r++) {
    Serial.print(F("r"));
    Serial.print(r);
    Serial.print(F(" ["));
    for (uint8_t c = 0; c < NUM_COLS; c++) {
      Serial.print(((res.raw >> (r * NUM_COLS + c)) & 1u) ? 'X' : '.');
      if (c + 1 < NUM_COLS) Serial.print(' ');
    }
    Serial.print(F("]  "));
    Serial.print(KEY_NAME[r][0]);
    Serial.print(' ');
    Serial.print(KEY_NAME[r][1]);
    Serial.print(' ');
    Serial.print(KEY_NAME[r][2]);
    Serial.print(' ');
    Serial.print(KEY_NAME[r][3]);
    if (res.ghost_rows & (1u << r)) Serial.print(F("   <-- >1 column: ghosting, row ignored"));
    Serial.println();
  }
}

static void print_legend()
{
  Serial.println();
  Serial.println(F("keypad_test: 4x4 matrix"));
  Serial.println(F("  rows: logical r0..r3 = GP6,GP7,GP8,GP9"));
  Serial.println(F("  cols: logical c0..c3 = GP10,GP11,GP12,GP13  (flip if the top-left key reports c3)"));
  Serial.println(F("key map (confirmed from the panel legend):"));
  for (uint8_t r = 0; r < NUM_ROWS; r++) {
    Serial.print(F("  r"));
    Serial.print(r);
    Serial.print(F(": "));
    for (uint8_t c = 0; c < NUM_COLS; c++) {
      Serial.print(KEY_NAME[r][c]);
      if (c + 1 < NUM_COLS) Serial.print(F(", "));
    }
    Serial.println();
  }
  Serial.println(F("check: press top-left, expect ENTER r0 c0"));
  Serial.println(F("press 'm' to toggle the raw mirror, 'r' to dump it once"));
  Serial.println();
}

static void mirror_toggle_note()
{
  Serial.print(F("mirror mode "));
  Serial.println(g_mirror ? F("ON") : F("OFF"));
}

// ---------------------------------------------------------------------------
void setup()
{
  Serial.begin(115200);

  for (uint8_t r = 0; r < NUM_ROWS; r++) {
    pinMode(ROW_PINS[r], INPUT);       // all rows idle (high-Z) at power-up
    digitalWrite(ROW_PINS[r], LOW);
  }
  for (uint8_t c = 0; c < NUM_COLS; c++) {
    pinMode(COL_PINS[c], INPUT_PULLUP);  // internal pull-ups only: ~60 ohm keys
  }

  for (uint8_t i = 0; i < NUM_KEYS; i++) {
    g_raw_last[i] = false;
    g_stable[i] = false;
    g_raw_change_ms[i] = millis();
  }
  g_last_scan.raw = 0;
  g_last_scan.effective = 0;
  g_last_scan.ghost_rows = 0;

  // Let the USB CDC port come up before the first burst of text.
  const uint32_t start = millis();
  while (!Serial && (uint32_t)(millis() - start) < 1500u) {
    delay(10);
  }

  print_legend();
  g_last_scan_ms = millis();
  g_last_mirror_ms = millis();
}

void loop()
{
  const uint32_t now = millis();

  // ---- serial commands (USB only, never the keycode link) ----
  while (Serial.available() > 0) {
    const int ch = Serial.read();
    if (ch == 'm' || ch == 'M') {
      g_mirror = !g_mirror;
      mirror_toggle_note();
    } else if (ch == 'r' || ch == 'R') {
      print_mirror(scan_matrix());
    }
  }

  // ---- 1 kHz matrix scan ----
  if ((uint32_t)(now - g_last_scan_ms) >= SCAN_INTERVAL_MS) {
    g_last_scan_ms = now;
    g_last_scan = scan_matrix();

    for (uint8_t i = 0; i < NUM_KEYS; i++) {
      const bool raw = ((g_last_scan.effective >> i) & 1u) != 0;

      if (raw != g_raw_last[i]) {
        g_raw_last[i] = raw;
        g_raw_change_ms[i] = now;        // candidate edge: restart the timer
      } else if (g_stable[i] != raw &&
                 (uint32_t)(now - g_raw_change_ms[i]) >= DEBOUNCE_MS) {
        g_stable[i] = raw;               // stable for 5 ms: accept the edge
        print_event(i, raw);
      }
    }
  }

  // ---- periodic raw mirror ----
  if (g_mirror && (uint32_t)(now - g_last_mirror_ms) >= MIRROR_PERIOD_MS) {
    g_last_mirror_ms = now;
    print_mirror(g_last_scan);
  }
}
