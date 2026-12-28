/*
 * keypad_scan.h -- 4x4 key matrix scanner, 1 kHz, with 5 ms debounce.
 *
 * Wiring (J5 8-pin FPC, confirmed by continuity):
 *   rows GP6,GP7,GP8,GP9   logical row 0..3   (driven low one at a time)
 *   cols GP13,GP12,GP11,GP10  logical col 0..3 (inputs with internal pull-ups)
 *   -- the FPC labels run COL4..COL1 opposite to the GPIO order; see the table below
 *      relative to the GPIO numbering.  See keypad_scan.cpp; that table is the
 *      single place the reversal is expressed.
 *
 * A key reads as pressed when its column is low while its row is driven low.
 * The scanner only reports edges (press / release) -- never a key-down stream.
 *
 * The matrix is passive with no diodes (~60 ohm closed key), so three corners
 * of a rectangle ghost the fourth.  A row with more than one closed column is
 * rejected wholesale: no key event and no keycode for that row.
 *
 * Stuck keys: a key held for more than 30 s raises one KEY_EV_STUCK event and is
 * then ignored until it is released (no release event).  The application turns
 * that event into a single 0x18 jog-cancel (interface.md 3.1 / 3.3).
 */

#ifndef KEYPAD_SCAN_H
#define KEYPAD_SCAN_H

#include <Arduino.h>

#include "keycodes.h"

#define KP_ROW0_PIN 6
#define KP_ROW1_PIN 7
#define KP_ROW2_PIN 8
#define KP_ROW3_PIN 9

// ---------------------------------------------------------------------------
//  COLUMN ORDER -- the one thing that must agree with the PCB.
//
//  The FPC tail is ROW1..ROW4 then COL4..COL1.  On the bench, pressing the
//  top-left key (ENTER) was read on GP13, so the leftmost key column physically
//  lands on GP13 and the daughter board is wired to match: J5 pin 8 (FPC
//  "COL1") -> GP13, pin 5 (FPC "COL4") -> GP10.
//
//  Symptom of a mismatch: the TOP-LEFT key lights the RIGHTMOST column, i.e.
//  r0 [. . . X] instead of r0 [X . . .].
//
//  If you change this, the PCB must change with it.
// ---------------------------------------------------------------------------
#ifndef KP_MIRROR_COLUMNS
#define KP_MIRROR_COLUMNS 1
#endif

#if KP_MIRROR_COLUMNS
#define KP_COL0_PIN 13   // logical column 0 (leftmost key) = GP13
#define KP_COL1_PIN 12
#define KP_COL2_PIN 11
#define KP_COL3_PIN 10
#else
#define KP_COL0_PIN 10   // logical column 0 (leftmost key) = GP10
#define KP_COL1_PIN 11
#define KP_COL2_PIN 12
#define KP_COL3_PIN 13
#endif

enum : uint8_t {
  KP_ROWS = 4,
  KP_COLS = 4,
  KP_KEY_COUNT = KP_ROWS * KP_COLS
};

#define KP_SCAN_PERIOD_MS 1u      // 1 kHz
#define KP_DEBOUNCE_MS    5u      // >= 5 ms stable on both edges
#define KP_STUCK_MS       30000u  // > 30 s held -> jog cancel

enum : uint8_t {
  KEY_EV_PRESS = 1,
  KEY_EV_RELEASE = 2,
  KEY_EV_STUCK = 3
};

struct KeyEvent {
  KeyId   key;
  uint8_t kind;
  uint8_t row;
  uint8_t col;
};

// Configure the matrix pins.  Call once from setup().
void keypad_begin();

// Scan if at least 1 ms has elapsed.  Cheap to call every loop() pass.
void keypad_task(uint32_t now_ms);

// Pop one queued event.  Returns false when the queue is empty.
bool keypad_pop_event(KeyEvent &out);

// Raw (undebounced) matrix snapshot, bit (row * 4 + col) set = cell closed.
uint16_t keypad_raw_matrix();

// Raw state of a single cell, sampled now (for debug / DIAG).
bool keypad_raw_cell(uint8_t row, uint8_t col);

#endif  // KEYPAD_SCAN_H
