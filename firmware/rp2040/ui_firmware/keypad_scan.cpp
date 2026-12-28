/*
 * keypad_scan.cpp -- see keypad_scan.h.
 */

#include "keypad_scan.h"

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
//      col 3 = GP13 (J5 pin 5).  col_index = gpio - 10.
//      This matches the net names in the schematic (KP_COL0 = GP10 ... KP_COL3 =
//      GP13), so the PCB, the netlist and this table all agree.
//
//  THE ONE THING LEFT TO CONFIRM ON THE BENCH is which physical key column is
//  "column 0".  The FPC numbering (COL1..COL4 on pins 8..5) says COL1 is pin 8 /
//  GP10, and that is what we assume; the panel's internal routing was not
//  buzzed key-by-key.  Run keypad_test and press the TOP-LEFT key: it must
//  report  ENTER r0 c0.  If it reports c3, the panel numbers its columns the
//  other way round -- then flip COL_PINS to { 13, 12, 11, 10 } (and the same
//  array in keypad_test.ino) and nothing else changes.
// ===========================================================================
static const uint8_t ROW_PINS[KP_ROWS] = {
  KP_ROW0_PIN, KP_ROW1_PIN, KP_ROW2_PIN, KP_ROW3_PIN        // GP6, GP7, GP8, GP9
};
static const uint8_t COL_PINS[KP_COLS] = {
  KP_COL0_PIN, KP_COL1_PIN, KP_COL2_PIN, KP_COL3_PIN        // GP10, GP11, GP12, GP13
};

// ===========================================================================
//  KEY MAP -- confirmed from the panel legend photograph, row-major from the
//  top-left.  Identical to rp2040/keypad_test/keypad_test.ino; the two tables
//  must stay in sync.
//
//      row 0: ENTER        ESC          START         F1
//      row 1: SCROLL_UP    UP           STOP          F2
//      row 2: LEFT         HOME         RIGHT         ZUP
//      row 3: SCROLL_DOWN  DOWN         SET_ORIGIN  ZDN
//
//  Only orientation is left to confirm on the bench: that ROW1 is the physical
//  top row and COL1 the physical left column (keypad_test prints raw row/col,
//  so pressing the top-left key must report r0 c0).
//
//  "UP/DOWN" jog Y, "ZUP/ZDN" jog Z -- see interface.md 3.1.
// ===========================================================================
static const KeyId KEY_MAP[KP_ROWS][KP_COLS] = {
  /* row 0 */ { KEY_ENTER,      KEY_ESC,  KEY_START,        KEY_F1  },
  /* row 1 */ { KEY_SCROLL_UP,  KEY_UP,   KEY_STOP,         KEY_F2  },
  /* row 2 */ { KEY_LEFT,       KEY_HOME, KEY_RIGHT,        KEY_ZUP },
  /* row 3 */ { KEY_SCROLL_DOWN, KEY_DOWN, KEY_SET_ORIGIN, KEY_ZDN }
};

#define KP_EVENT_QUEUE_LEN 16u

static KeyEvent g_queue[KP_EVENT_QUEUE_LEN];
static uint8_t  g_q_head;         // next event to pop
static uint8_t  g_q_count;

static bool     g_raw_last[KP_KEY_COUNT];
static bool     g_stable[KP_KEY_COUNT];
static bool     g_stuck[KP_KEY_COUNT];       // stuck already reported for this press
static uint32_t g_raw_change_ms[KP_KEY_COUNT];
static uint32_t g_press_ms[KP_KEY_COUNT];
static uint32_t g_last_scan_ms;
static uint16_t g_raw_mask;
static bool     g_scan_done;

// ---------------------------------------------------------------------------
static void queue_push(KeyId key, uint8_t kind, uint8_t row, uint8_t col)
{
  if (g_q_count >= KP_EVENT_QUEUE_LEN) return;   // cannot happen at 1 kHz with
                                                 // loop() draining every pass
  const uint8_t tail = (uint8_t)((g_q_head + g_q_count) % KP_EVENT_QUEUE_LEN);
  g_queue[tail].key = key;
  g_queue[tail].kind = kind;
  g_queue[tail].row = row;
  g_queue[tail].col = col;
  g_q_count++;
}

bool keypad_pop_event(KeyEvent &out)
{
  if (g_q_count == 0) return false;
  out = g_queue[g_q_head];
  g_q_head = (uint8_t)((g_q_head + 1u) % KP_EVENT_QUEUE_LEN);
  g_q_count--;
  return true;
}

// Drive one row low, read the four columns, then hand the row back to high-Z
// before touching the next one (two pressed keys can then never bridge two
// driven rows).
//
// A closed key measures ~60 ohm and the matrix is passive with NO diodes, so
// pressing three corners of a rectangle makes the fourth corner read closed as
// well.  A row that shows more than one closed column is therefore rejected
// entirely: no key is reported and no keycode is sent, instead of guessing
// which of the two keys was meant.
static uint16_t scan_matrix()
{
  uint16_t effective = 0;

  g_raw_mask = 0;

  for (uint8_t r = 0; r < KP_ROWS; r++) {
    pinMode(ROW_PINS[r], OUTPUT);
    digitalWrite(ROW_PINS[r], LOW);
    delayMicroseconds(20);                // let the column pull-ups settle

    uint8_t cols = 0;
    uint8_t closed = 0;
    for (uint8_t c = 0; c < KP_COLS; c++) {
      if (digitalRead(COL_PINS[c]) == LOW) {
        cols = (uint8_t)(cols | (1u << c));
        closed++;
      }
    }

    pinMode(ROW_PINS[r], INPUT);          // restore: row idle, high-Z
    digitalWrite(ROW_PINS[r], LOW);       // no pull-up on an idle row

    const uint16_t bits = (uint16_t)((uint16_t)cols << (r * KP_COLS));
    g_raw_mask = (uint16_t)(g_raw_mask | bits);

    if (closed <= 1u) {
      effective = (uint16_t)(effective | bits);   // exactly 0 or 1 key on this row
    }
    // else: > 1 column closed on one row -> electrical ghosting, row rejected.
  }
  return effective;
}

// ---------------------------------------------------------------------------
void keypad_begin()
{
  for (uint8_t r = 0; r < KP_ROWS; r++) {
    pinMode(ROW_PINS[r], INPUT);          // idle, high-Z
    digitalWrite(ROW_PINS[r], LOW);
  }
  for (uint8_t c = 0; c < KP_COLS; c++) {
    pinMode(COL_PINS[c], INPUT_PULLUP);   // internal pull-ups only: ~60 ohm keys
  }

  for (uint8_t i = 0; i < KP_KEY_COUNT; i++) {
    g_raw_last[i] = false;
    g_stable[i] = false;
    g_stuck[i] = false;
    g_raw_change_ms[i] = millis();
    g_press_ms[i] = 0;
  }

  g_q_head = 0;
  g_q_count = 0;
  g_raw_mask = 0;
  g_scan_done = false;
  g_last_scan_ms = millis() - KP_SCAN_PERIOD_MS;  // scan on the first pass
}

void keypad_task(uint32_t now_ms)
{
  if ((uint32_t)(now_ms - g_last_scan_ms) < KP_SCAN_PERIOD_MS) return;
  g_last_scan_ms = now_ms;

  const uint16_t mask = scan_matrix();    // ghost-rejected: debounce sees this
  g_scan_done = true;

  for (uint8_t i = 0; i < KP_KEY_COUNT; i++) {
    const bool raw = ((mask >> i) & 1u) != 0;

    if (raw != g_raw_last[i]) {
      g_raw_last[i] = raw;
      g_raw_change_ms[i] = now_ms;          // candidate edge: restart the timer
    } else if (g_stable[i] != raw &&
               (uint32_t)(now_ms - g_raw_change_ms[i]) >= KP_DEBOUNCE_MS) {
      const uint8_t r = (uint8_t)(i / KP_COLS);
      const uint8_t c = (uint8_t)(i % KP_COLS);
      g_stable[i] = raw;                    // stable for >= 5 ms: accept it

      if (raw) {
        g_press_ms[i] = now_ms;
        g_stuck[i] = false;
        queue_push(KEY_MAP[r][c], KEY_EV_PRESS, r, c);
      } else if (g_stuck[i]) {
        g_stuck[i] = false;                 // release after a stuck key: swallow it
      } else {
        queue_push(KEY_MAP[r][c], KEY_EV_RELEASE, r, c);
      }
    }

    // Stuck-key watchdog: one event per press, then the key is ignored.
    if (g_stable[i] && !g_stuck[i] &&
        (uint32_t)(now_ms - g_press_ms[i]) >= KP_STUCK_MS) {
      g_stuck[i] = true;
      queue_push(KEY_MAP[i / KP_COLS][i % KP_COLS], KEY_EV_STUCK,
                 (uint8_t)(i / KP_COLS), (uint8_t)(i % KP_COLS));
    }
  }
}

uint16_t keypad_raw_matrix()
{
  (void)scan_matrix();                    // refreshes g_raw_mask
  g_scan_done = true;
  return g_raw_mask;
}

bool keypad_raw_cell(uint8_t row, uint8_t col)
{
  if (row >= KP_ROWS || col >= KP_COLS) return false;
  if (!g_scan_done) (void)keypad_raw_matrix();
  return ((g_raw_mask >> (row * KP_COLS + col)) & 1u) != 0;
}
