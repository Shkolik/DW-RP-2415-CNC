/*
 * ui_pages.cpp -- see ui_pages.h.
 *
 * Column layouts, 20 columns wide (0..19).  The layouts follow
 * docs/ui-pages.md as closely as the 20-column budget allows; the few places
 * where the documented art is wider than 20 characters are noted per page.
 *
 * Numbers are never truncated from the left: when a value does not fit, the
 * number of fraction digits is reduced until it does (spec: "truncate the
 * fractional digits, never the integer digits").
 *
 * Screens (docs/file-browser.md):
 *   STATUS [0]   WPos, flags, spindle + jog state / job filename
 *   MPos   [1]   machine position
 *   OPTIONS[2]   menu: Jobs, Diagnostics, Actions
 *     ACTIONS    reset / unlock / select work coordinate system / toggle mist / toggle flood
 *       WCS      G54 .. G59.3 picker
 *     JOBS       SD card browser
 *     CONFIRM    START JOB? screen
 *   DIAG         link counters (was page 2)
 * While a job is streamed the panel is locked to the job screen (the STATUS
 * screen with the file name); in HOLD, ESC opens the cancel prompt.
 * The job/server side lives in the plugin (plugin_t41_display.c, panel link).
 */

#include "ui_pages.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lcd_hd44780.h"

#define BANNER_LEN 21u

// --- panel link (UART to/from the display plugin) ---------------------------
#define LINK_PKT_START   0x02u
#define LINK_CMD_PING    1u
#define LINK_CMD_LIST    2u
#define LINK_CMD_RUN     3u
#define LINK_CMD_CANCEL  4u
#define LINK_CMD_STAT    5u
#define LINK_CMD_WCS     6u    // payload: one byte WCS id (0 = G54 ... 8 = G59.3)

#define UI_LIST_ROWS     3u
#define UI_NAME_LEN      128u
#define UI_PATH_LEN      128u
#define UI_LINE_LEN      240u



// If the plugin does not answer a request within this time the UI gives up
// (e.g. the controller is in ALARM, where the keypad drops the request bytes).
#define UI_REPLY_TIMEOUT_MS 1500u

// --- screens -----------------------------------------------------------------
enum : uint8_t {
  SCR_STATUS = 0,
  SCR_MPOS,
  SCR_OPTIONS,
  SCR_DIAG,
  SCR_JOBS,
  SCR_CONFIRM,
  SCR_ACTIONS,
  SCR_WCS
};

typedef struct {
  char     name[UI_NAME_LEN];
  uint32_t size;
  uint8_t  flags;          // bit0 dir, bit1 file not runnable
} ui_entry_t;

static uint8_t  g_screen;
static uint8_t  g_page;            // top-level page for the [n] indicator
static bool     g_imperial;        // display-only unit toggle (wire stays mm)
static char     g_banner[BANNER_LEN];
static bool     g_banner_active;
static uint32_t g_banner_ms;
static uint8_t  g_alarm_code;      // last non-zero alarm code seen

static uint8_t  g_opt_sel;         // OPTIONS menu selection (0 Actions, 1 Jobs, 2 Diagnostics)
static uint8_t  g_act_sel;         // ACTIONS menu selection (see ACT_* below)
static uint8_t  g_wcs_sel;         // Select WCS list selection: id 0 = G54 ... 8 = G59.3

// file browser
static char     g_dir[UI_PATH_LEN];          // current directory, absolute
static ui_entry_t g_entries[UI_LIST_ROWS];   // current window
static uint8_t  g_entry_n;                   // valid entries in the window
static uint16_t g_total;                     // entries in the directory
static uint16_t g_sel;                       // selected global index
static uint16_t g_win;                       // first index of the window
static uint8_t  g_recv_n;                    // entries received for a request
static bool     g_list_loading;
static bool     g_hier;

// confirm / job
static char     g_file_name[UI_NAME_LEN];    // display name of selected file
static char     g_job_path[UI_PATH_LEN];     // path sent to RUN
static uint32_t g_file_size;
static bool     g_job_active;                // a streamed job is on screen
static bool     g_prompt_active;             // "Cancel job?" prompt is shown
static uint8_t  g_run_err;                   // last RUN error code (0 = none)
static bool     g_run_wait;                  // RUN request in flight
static uint32_t g_req_ms;                    // when the last LIST request was sent
static uint32_t g_run_ms;                    // when the RUN request was sent
static uint8_t  g_list_err;                  // 0 ok, 1 timeout, else the [ERR:n] code

// reply line assembly
static char     g_rx_line[UI_LINE_LEN];
static uint16_t g_rx_len;

static const int32_t POW10[6] = { 1, 10, 100, 1000, 10000, 100000 };

#define UI_WCS_COUNT 9u
static const char *const WCS_NAMES[UI_WCS_COUNT] = {
  "G54", "G55", "G56", "G57", "G58", "G59", "G59.1", "G59.2", "G59.3"
};

// Top index of a `rows`-high window that keeps `sel` visible in a list of
// `count` entries.  Used by the OPTIONS / ACTIONS menus (2 rows) and the WCS
// picker (3 rows); the alarm banner owns row 3, hence the 2-row menus.
static uint8_t list_top(uint8_t sel, uint8_t count, uint8_t rows)
{
  if (count <= rows || sel < (uint8_t)(rows - 1u)) return 0u;
  if ((uint16_t)sel + rows > count) return (uint8_t)(count - rows);
  return (uint8_t)(sel - (rows - 1u));
}

enum : uint8_t {
  ACT_RESET = 0,
  ACT_UNLOCK,
  ACT_WCS,
  ACT_MIST,
  ACT_FLOOD,
  ACT_COUNT
};

// ---------------------------------------------------------------------------
// Local state names (docs/interface.md 2.3)
// ---------------------------------------------------------------------------
static const char *state_text(uint8_t state)
{
  switch (state) {
    case ST_IDLE:    return "IDLE";
    case ST_ALARM:   return "ALARM";
    case ST_CHECK:   return "CHECK";
    case ST_HOMING:  return "HOME";
    case ST_JOG:     return "JOG";
    case ST_RUN:     return "RUN";
    case ST_HOLD:    return "HOLD";
    case ST_DOOR:    return "DOOR";
    case ST_SLEEP:   return "SLEEP";
    case ST_ESTOP:   return "ESTOP";
    case ST_TOOL:    return "TOOL";
    case ST_OFFLINE: return "OFFLINE";
    default:         return "?";
  }
}

static const char *alarm_text(uint8_t code)
{
  switch (code) {
    case 1:  return "HARD LIMIT";
    case 2:  return "SOFT LIMIT";
    case 3:  return "ABORT CYCLE";
    case 4:  return "PROBE FAIL";
    case 5:  return "HOME FAIL";
    case 6:  return "HOME FAIL";
    case 7:  return "HOME FAIL";
    case 8:  return "HOME FAIL";
    case 9:  return "HOME FAIL";
    case 10: return "SPINDLE";
    case 17: return "MOTOR FAULT";
    default: return "FAULT";
  }
}

// ---------------------------------------------------------------------------
// Number / text formatting
// ---------------------------------------------------------------------------
static void format_position(char *out, size_t out_size, int32_t um,
                            bool imperial, uint8_t decimals)
{
  if (decimals > 5u) decimals = 5u;

  const int64_t den = imperial ? 25400 : 1000;   // 1 inch = 25400 um
  const int64_t num = (int64_t)um * (int64_t)POW10[decimals];
  const int64_t scaled = (num >= 0) ? ((num + den / 2) / den)
                                    : ((num - den / 2) / den);

  const bool     negative = scaled < 0;
  const uint64_t magnitude = (uint64_t)(negative ? -scaled : scaled);
  const uint64_t divisor = (uint64_t)POW10[decimals];
  const uint64_t whole = magnitude / divisor;
  const uint32_t fraction = (uint32_t)(magnitude % divisor);

  if (decimals == 0u) {
    snprintf(out, out_size, "%s%llu", negative ? "-" : "",
             (unsigned long long)whole);
  } else {
    snprintf(out, out_size, "%s%llu.%0*lu", negative ? "-" : "",
             (unsigned long long)whole, (int)decimals, (unsigned long)fraction);
  }
}

// Right-align text so that its last character lands on end_col.
static void put_right(uint8_t row, uint8_t end_col, const char *text)
{
  const uint8_t len = (uint8_t)strlen(text);
  if (len > (uint8_t)(end_col + 1u)) {
    lcd_puts(row, 0, text);          // defensive: keep the leading digits
    return;
  }
  lcd_puts(row, (uint8_t)(end_col + 1u - len), text);
}

// Axis letter + the widest value that fits field_w, right-aligned in the field.
static void put_axis_value(uint8_t row, uint8_t field_col, uint8_t field_w,
                           int32_t um, uint8_t max_decimals)
{
  char buf[24];

  for (int d = (int)max_decimals; d >= 0; d--) {
    format_position(buf, sizeof buf, um, g_imperial, (uint8_t)d);
    if (strlen(buf) <= field_w || d == 0) break;
  }
  put_right(row, (uint8_t)(field_col + field_w - 1u), buf);
}

// Programmed feed rate: mm/min on the wire, mm/m or in/m on screen (blank when 0).
static void format_feed(char *out, size_t out_size, uint16_t feed_mm_min)
{
  if (g_imperial) {
    const uint32_t in_per_min = ((uint32_t)feed_mm_min * 10u + 127u) / 254u;
    snprintf(out, out_size, "%luin/m", (unsigned long)in_per_min);
  } else {
    snprintf(out, out_size, "%lumm/m", (unsigned long)feed_mm_min);
  }
}

static void format_uptime(char *out, size_t out_size, uint32_t now_ms)
{
  const uint32_t seconds = now_ms / 1000u;
  if (seconds < 1000u) {
    snprintf(out, out_size, "%lu.%lus", (unsigned long)seconds,
             (unsigned long)((now_ms / 100u) % 10u));
  } else {
    snprintf(out, out_size, "%lus", (unsigned long)seconds);
  }
}

static void format_size(char *out, size_t out_size, uint32_t bytes)
{
  const uint64_t b = (uint64_t)bytes;
  if (b < 1024u) {
    snprintf(out, out_size, "%luB", (unsigned long)b);
  } else if (b < 1024u * 1024u) {
    const unsigned long t = (unsigned long)((b * 10u + 512u) / 1024u);
    snprintf(out, out_size, "%lu.%luK", t / 10u, t % 10u);
  } else {
    const unsigned long t = (unsigned long)((b * 10u + 524288u) / 1048576u);
    snprintf(out, out_size, "%lu.%luM", t / 10u, t % 10u);
  }
}

static void put_page_indicator(uint8_t col)
{
  char buf[16];
  snprintf(buf, sizeof buf, "[%u]", (unsigned)g_page);
  lcd_puts(0, col, buf);
}

// ---------------------------------------------------------------------------
// Alarm / fault banner (docs/ui-pages.md section 5)
// ---------------------------------------------------------------------------
static void build_banner(const StatusData &status)
{
  const uint8_t code = (status.alarm != 0u) ? status.alarm : g_alarm_code;

  if (status.state == ST_ESTOP) {
    snprintf(g_banner, sizeof g_banner, "EMERGENCY STOP");
  } else if (code == 17u) {
    snprintf(g_banner, sizeof g_banner, "ALARM 17 MOTOR FAULT");   // exactly 20
  } else if (code != 0u) {
    snprintf(g_banner, sizeof g_banner, "ALARM %u %s",
             (unsigned)code, alarm_text(code));
  } else {
    snprintf(g_banner, sizeof g_banner, "ALARM");
  }
}

static void banner_update(const StatusData &status, uint32_t now_ms)
{
  const bool alarm_now =
      status.link_up && (status.state == ST_ALARM || status.state == ST_ESTOP);

  if (status.alarm != 0u) g_alarm_code = status.alarm;

  if (alarm_now) {
    build_banner(status);
    g_banner_active = true;
    g_banner_ms = now_ms;            // latch: keep 5 s past the last alarm
  } else if (g_banner_active &&
             (uint32_t)(now_ms - g_banner_ms) >= UI_BANNER_HOLD_MS) {
    g_banner_active = false;
  }
}

// ---------------------------------------------------------------------------
// Page 0 -- STATUS (job screen while a file is streamed)
//
//   row 0      <state> ... status flags right-aligned to col 15 ... [0] at 17..19
//   row 1      X<value in 8 cols> <Y><value in 8 cols>
//   row 2      Z<value in 8 cols> <feed right-aligned to col 19>
//   row 3      S<spindle> <JOG fast/slow/step> <modifier x1/x.1/x.01>
//              or, while a job is active:  S<spindle> <filename>
//              or, while the cancel prompt is shown (HOLD only): rows 2-3
//              "Cancel job?" / "Enter=yes  Esc=no"
// ---------------------------------------------------------------------------
static void render_status(const StatusData &status)
{
  char buf[24];
  const uint8_t max_dec = g_imperial ? 4u : 3u;

  if (status.bad_version) {
    lcd_puts(0, 0, "BAD VERSION");
    put_page_indicator(17);
  } else if (!status.link_up) {
    lcd_puts(0, 0, "!OFFLINE");       // '!' marker: last values are stale
    put_page_indicator(17);
  } else {
    lcd_puts(0, 0, state_text(status.state));
    put_page_indicator(17);            // page number stays in the top-right corner

    // Row 0, right-aligned ending at column 15 (column 16 stays blank before
    // the page indicator at 17..19): the status flags.
    //   X Y Z  per-axis limit switch active (only axes this machine has)
    //   P probe triggered, H homed, F flood on, M mist on
    //   S servo (motor) fault - the MOTOR_FAULT / alarm 17 input
    char flags[12];
    uint8_t n = 0;
    if (status.flags_a & 0x01u) flags[n++] = 'X';
    if (status.flags_a & 0x02u) flags[n++] = 'Y';
    if (status.flags_a & 0x04u) flags[n++] = 'Z';
#if UI_AXIS_COUNT >= 4
    if (status.flags_a & 0x08u) flags[n++] = 'A';
#endif
    if (status.flags_a & 0x20u) flags[n++] = 'P';   // probe
    if (status.flags_b & 0x10u) flags[n++] = 'H';   // homed
    if (status.flags_a & 0x40u) flags[n++] = 'F';   // flood
    if (status.flags_a & 0x80u) flags[n++] = 'M';   // mist
    if (status.flags_a & 0x10u) flags[n++] = 'S';   // servo (motor) fault
    flags[n] = '\0';
    if (n != 0u)
      lcd_puts(0, (uint8_t)(16u - n), flags);
  }

  if (!status.bad_version) {
    lcd_put(1, 0, 'X');
    put_axis_value(1, 1, 8, status.x, max_dec);
    lcd_put(1, 10, 'Y');
    put_axis_value(1, 12, 8, status.y, max_dec);

    lcd_put(2, 0, 'Z');
    put_axis_value(2, 1, 8, status.z, max_dec);
#if UI_AXIS_COUNT >= 4
    lcd_put(2, 10, 'A');
    put_axis_value(2, 12, 8, status.a, max_dec);
#else
    if (status.link_up && status.feed != 0u) {
      format_feed(buf, sizeof buf, status.feed);
      put_right(2, 19, buf);
    }
#endif
  }

  if (!g_banner_active && !status.bad_version) {
    static const char *const JOG_MODE_TXT[4] = { "FAST", "SLOW", "STEP", "?" };
    // Compact modifier labels: x.1 / x.01 drop the leading zero so the jog
    // state fits beside a 6-character spindle field.
    static const char *const JOG_MOD_TXT[4]  = { "x1", "x.1", "x.01", "x?" };

    snprintf(buf, sizeof buf, "S%u", (unsigned)status.spindle);
    lcd_puts(3, 0, buf);

    if (g_job_active) {
      if (g_prompt_active) {
        // cancel prompt replaces rows 2 and 3 (job screen keeps row 0/1)
        lcd_puts_pad(2, 0, LCD_COLS, "Cancel job?");
        lcd_puts_pad(3, 0, LCD_COLS, "Enter=yes  Esc=no");
      } else {
        // file name in place of the jog text: "S<spindle> <filename>"
        const uint8_t used = (uint8_t)strlen(buf);
        if (used + 1u < LCD_COLS) {
          uint8_t avail = (uint8_t)(LCD_COLS - 1u - used);
          char nm[UI_NAME_LEN];
          size_t nl = strlen(g_file_name);
          if (nl > avail) nl = avail;
          memcpy(nm, g_file_name, nl);
          nm[nl] = '\0';
          lcd_put(3, used, ' ');
          lcd_puts(3, (uint8_t)(used + 1u), nm);
        }
      }
    } else {
      // Row 3: spindle RPM at the left, then the jog state right-aligned:
      // flags_b bits 2..3 = mode, bits 6..7 = modifier index.
      const uint8_t room = (uint8_t)(LCD_COLS - 1u - strlen(buf));
      const char *mode = JOG_MODE_TXT[STATUS_FLAGSB_JOG_MODE(status.flags_b)];
      const char *mod  = JOG_MOD_TXT[STATUS_FLAGSB_JOG_MOD(status.flags_b)];
      char jog[24];
      snprintf(jog, sizeof jog, "JOG %s %s", mode, mod);
      if (strlen(jog) > room)
        snprintf(jog, sizeof jog, "%s %s", mode, mod);
      if (strlen(jog) <= room)
        lcd_puts(3, (uint8_t)(LCD_COLS - strlen(jog)), jog);
    }
  }
}

// ---------------------------------------------------------------------------
// Page 1 -- "MPos" (machine position)
// ---------------------------------------------------------------------------
static void render_detail(const StatusData &status)
{
  const uint8_t max_dec = g_imperial ? 5u : 4u;

  lcd_puts(0, 0, "MPos");
  lcd_puts(0, 14, g_imperial ? "in" : "mm");
  put_page_indicator(17);

  lcd_put(1, 0, 'X');
  put_axis_value(1, 1, 18, status.mx, max_dec);
  lcd_put(2, 0, 'Y');
  put_axis_value(2, 1, 18, status.my, max_dec);
  lcd_put(3, 0, 'Z');
  put_axis_value(3, 1, 18, status.mz, max_dec);
}

// ---------------------------------------------------------------------------
// OPTIONS menu (page 2)
// ---------------------------------------------------------------------------
static void render_options(void)
{
  lcd_puts(0, 0, "OPTIONS");
  put_page_indicator(17);

  static const char *const ITEMS[] = { "Actions", "Jobs", "Diagnostics" };
  const uint8_t top = list_top(g_opt_sel, 3u, 2u);
  for (uint8_t i = 0; i < 2u; i++) {
    const uint8_t idx = (uint8_t)(top + i);
    lcd_put((uint8_t)(1u + i), 0, (idx == g_opt_sel) ? '>' : ' ');
    lcd_puts((uint8_t)(1u + i), 1, ITEMS[idx]);
  }
}

// ---------------------------------------------------------------------------
// ACTIONS (under OPTIONS) -- Reset, Unlock, Select WCS, Toggle mist, Toggle flood
// ---------------------------------------------------------------------------
static void render_actions(const StatusData &status)
{
  lcd_puts(0, 0, "ACTIONS");
  put_page_indicator(17);

  static const char *const ITEMS[ACT_COUNT] = {
    "Reset", "Unlock", "Select WCS", "Toggle mist", "Toggle flood"
  };
  const uint8_t top = list_top(g_act_sel, ACT_COUNT, 2u);
  for (uint8_t i = 0; i < 2u; i++) {
    const uint8_t idx = (uint8_t)(top + i);
    const uint8_t row = (uint8_t)(1u + i);
    lcd_put(row, 0, (idx == g_act_sel) ? '>' : ' ');
    lcd_puts(row, 1, ITEMS[idx]);
    if (idx == ACT_MIST)
      put_right(row, 19, (status.flags_a & 0x80u) ? "ON" : "OFF");
    else if (idx == ACT_FLOOD)
      put_right(row, 19, (status.flags_a & 0x40u) ? "ON" : "OFF");
  }
}

// ---------------------------------------------------------------------------
// Select WCS (under ACTIONS) -- G54 .. G59.3
// ---------------------------------------------------------------------------
static void render_wcs(const StatusData &status)
{
  char buf[24];

  if (status.wcs < UI_WCS_COUNT)
    snprintf(buf, sizeof buf, "SELECT WCS %s", WCS_NAMES[status.wcs]);
  else
    snprintf(buf, sizeof buf, "SELECT WCS");
  lcd_puts(0, 0, buf);
  put_page_indicator(17);

  const uint8_t top = list_top(g_wcs_sel, UI_WCS_COUNT, 3u);
  for (uint8_t i = 0; i < 3u; i++) {
    const uint8_t idx = (uint8_t)(top + i);
    if (idx >= UI_WCS_COUNT) break;
    lcd_put((uint8_t)(1u + i), 0, (idx == g_wcs_sel) ? '>' : ' ');
    lcd_put((uint8_t)(1u + i), 1, (idx == status.wcs) ? '*' : ' ');
    lcd_puts((uint8_t)(1u + i), 2, WCS_NAMES[idx]);
  }
}

// ---------------------------------------------------------------------------
// Diagnostics (old DIAG page, now reached through OPTIONS)
// ---------------------------------------------------------------------------
static void render_diag(const StatusData &status, KeyId last_key, uint32_t now_ms)
{
  char buf[24];

  const unsigned long ok_ct  = (status.ok_count  > 9999999ul) ? 9999999ul : (unsigned long)status.ok_count;
  const unsigned long bad_ct = (status.bad_count > 99999ul)   ? 99999ul   : (unsigned long)status.bad_count;
  const unsigned long gap_ct = (status.gap_count > 99999ul)   ? 99999ul   : (unsigned long)status.gap_count;

  lcd_puts(0, 0, "DIAG");
  if (status.ok_count != 0u) {
    snprintf(buf, sizeof buf, "v%u", (unsigned)status.version);
  } else {
    snprintf(buf, sizeof buf, "v-");
  }
  lcd_puts(0, 11, buf);
  put_page_indicator(17);

  lcd_puts(1, 0, "OK");
  snprintf(buf, sizeof buf, "%lu", ok_ct);
  put_right(1, 9, buf);
  lcd_puts(1, 11, "BAD");
  snprintf(buf, sizeof buf, "%lu", bad_ct);
  put_right(1, 19, buf);

  lcd_puts(2, 0, "SEQ");
  snprintf(buf, sizeof buf, "%u", (unsigned)status.last_seq);
  put_right(2, 9, buf);
  lcd_puts(2, 11, "GAP");
  snprintf(buf, sizeof buf, "%lu", gap_ct);
  put_right(2, 19, buf);

  lcd_puts(3, 0, "KEY");
  lcd_puts(3, 4, (last_key < KEY_COUNT) ? key_name_diag(last_key) : "--");
  format_uptime(buf, sizeof buf, now_ms);
  put_right(3, 19, buf);
}

// ---------------------------------------------------------------------------
// JOBS -- file browser
// ---------------------------------------------------------------------------
static void render_jobs(void)
{
  char buf[40];

  snprintf(buf, sizeof buf, "JOBS %s", g_dir);
  if (strlen(buf) > 16u) {
    const size_t dl = strlen(g_dir);
    const char *tail = g_dir + ((dl > 9u) ? (dl - 9u) : 0u);
    snprintf(buf, sizeof buf, "JOBS ..%s", tail);
  }
  lcd_puts_pad(0, 0, 16u, buf);
  put_page_indicator(17);

  if (g_list_loading) {
    lcd_puts(1, 0, "Loading...");
    return;
  }
  if (g_total == 0u) {
    if (g_list_err == 1u)       lcd_puts(1, 0, "No reply");
    else if (g_list_err == 4u)  lcd_puts(1, 0, "No SD card");
    else if (g_list_err != 0u)  lcd_puts(1, 0, "SD error");
    else                        lcd_puts(1, 0, "(no files)");
    return;
  }

  for (uint8_t i = 0; i < g_entry_n && i < UI_LIST_ROWS; i++) {
    const uint8_t row = (uint8_t)(1u + i);
    const ui_entry_t *e = &g_entries[i];
    const bool sel = ((uint16_t)(g_win + i) == g_sel);

    lcd_put(row, 0, sel ? '>' : ' ');

    if (e->flags & 1u) {
      // directory: name + '/'
      char nm[UI_NAME_LEN + 2u];
      snprintf(nm, sizeof nm, "%s/", e->name);
      lcd_puts(row, 1, nm);
    } else {
      char sz[12];
      format_size(sz, sizeof sz, e->size);
      const uint8_t sl = (uint8_t)strlen(sz);
      lcd_puts(row, (uint8_t)(LCD_COLS - sl), sz);
      // name clipped to the room left before the size (one blank separator)
      uint8_t avail = 0u;
      if ((uint8_t)(LCD_COLS) > (uint8_t)(sl + 2u))
        avail = (uint8_t)(LCD_COLS - sl - 2u);
      char nm[UI_NAME_LEN + 1u];
      size_t nl = strlen(e->name);
      if (nl > avail) nl = avail;
      memcpy(nm, e->name, nl);
      nm[nl] = '\0';
      lcd_puts(row, 1, nm);
    }
  }
}

// ---------------------------------------------------------------------------
// START JOB? confirmation screen
// ---------------------------------------------------------------------------
static void render_confirm(void)
{
  char buf[40];

  lcd_puts(0, 5, "START JOB?");      // centred in the 20-column row
  put_page_indicator(17);

  // file name: clip to the row
  {
    char nm[UI_NAME_LEN + 1u];
    size_t nl = strlen(g_file_name);
    if (nl > LCD_COLS) nl = LCD_COLS;
    memcpy(nm, g_file_name, nl);
    nm[nl] = '\0';
    lcd_puts(1, 0, nm);
  }

  if (g_run_err != 0u)
    snprintf(buf, sizeof buf, "Cannot start: %u", (unsigned)g_run_err);
  else if (g_run_wait)
    snprintf(buf, sizeof buf, "Starting...");
  else {
    char sz[12];
    format_size(sz, sizeof sz, g_file_size);
    snprintf(buf, sizeof buf, "Size %s", sz);
  }
  lcd_puts(2, 0, buf);

  lcd_puts(3, 0, "START=run ESC=back");
}

// ---------------------------------------------------------------------------
// Panel link: reply parsing and requests
// ---------------------------------------------------------------------------
static void link_hex_byte(uint8_t *buf, uint16_t *n, uint8_t b)
{
  static const char HEXD[] = "0123456789ABCDEF";
  buf[(*n)++] = (uint8_t)HEXD[b >> 4];
  buf[(*n)++] = (uint8_t)HEXD[b & 0x0Fu];
}

// Request packet on the keypad UART:
//   0x02 HEX(cmd) HEX(len) HEX(payload[len]) HEX(chk)
// The logical bytes (cmd, len, payload, XOR checksum) are sent as uppercase
// ASCII hex because the keypad plugin never forwards a 0x00 byte to the
// preview hook (keycode 0 = "no key"), so raw binary with zero bytes would
// stall the packet.  Every byte on the wire is therefore printable ASCII.
static void link_send(uint8_t cmd, const uint8_t *payload, uint16_t plen)
{
  uint8_t buf[2u * (UI_PATH_LEN + 8u)];
  if (plen > (uint16_t)(UI_PATH_LEN + 2u)) return;

  uint16_t n = 0;
  buf[n++] = LINK_PKT_START;

  uint8_t chk = (uint8_t)(cmd ^ (uint8_t)plen);
  link_hex_byte(buf, &n, cmd);
  link_hex_byte(buf, &n, (uint8_t)plen);
  for (uint16_t i = 0; i < plen; i++) {
    link_hex_byte(buf, &n, payload[i]);
    chk ^= payload[i];
  }
  link_hex_byte(buf, &n, chk);

  Serial1.write(buf, n);       // one contiguous write: packet never interleaves
}

static void list_request(uint16_t start)
{
  uint8_t payload[UI_PATH_LEN + 2u];
  size_t dl = strlen(g_dir);
  if (dl > (UI_PATH_LEN - 1u)) dl = UI_PATH_LEN - 1u;

  payload[0] = (uint8_t)(start & 0xFFu);
  payload[1] = (uint8_t)((start >> 8) & 0xFFu);
  memcpy(&payload[2], g_dir, dl);

  g_win = start;
  g_list_loading = true;
  g_list_err = 0;
  g_req_ms = millis();
  g_recv_n = 0;
  g_entry_n = 0;
  link_send(LINK_CMD_LIST, payload, (uint16_t)(2u + dl));
}

static void run_request(void)
{
  size_t n = strlen(g_job_path);
  if (n == 0u || n >= UI_PATH_LEN) return;
  g_run_err = 0;
  g_run_wait = true;
  g_run_ms = millis();
  link_send(LINK_CMD_RUN, (const uint8_t *)g_job_path, (uint16_t)n);
}

static void cancel_request(void)
{
  link_send(LINK_CMD_CANCEL, NULL, 0);
  g_prompt_active = false;
}

// ACTIONS -> Reset.  In ALARM/ESTOP only the keypad's realtime whitelist reaches
// the controller (command packets are filtered out there), so use the same raw
// 0x18 as STOP does.  Otherwise the plugin's CANCEL request is the soft reset:
// it replies [CANCEL_OK] (which returns the UI to STATUS) and enqueues CMD_RESET.
static void action_reset(const StatusData &status)
{
  if (status.state == ST_ALARM || status.state == ST_ESTOP) {
    keycode_write_raw(KEYCODE_JOG_CANCEL);
    g_screen = SCR_STATUS;
    g_page = 0;
  } else {
    cancel_request();
  }
}

// Parse one reply line.  Returns true when the display should be repainted.
static bool handle_line(char *line)
{
  if (g_list_loading) {
    if (strncmp(line, "[E:", 3) == 0) {
      char *p1 = strchr(line + 3, '|');
      char *p2 = p1 ? strchr(p1 + 1, '|') : NULL;
      if (p2 == NULL) return false;
      *p1 = '\0';
      *p2 = '\0';
      if (g_recv_n < UI_LIST_ROWS) {
        ui_entry_t *e = &g_entries[g_recv_n];
        e->flags = (uint8_t)(strtoul(line + 3, NULL, 10) & 0xFFu);
        e->size = (uint32_t)strtoul(p1 + 1, NULL, 10);
        size_t nl = strlen(p2 + 1);
        if (nl > 0u && p2[1 + nl - 1u] == ']') nl--;
        if (nl >= UI_NAME_LEN) nl = UI_NAME_LEN - 1u;
        memcpy(e->name, p2 + 1, nl);
        e->name[nl] = '\0';
        g_recv_n++;
      }
      return false;
    }
    if (strncmp(line, "[END:", 5) == 0) {
      char *bar = strchr(line + 5, '|');
      if (bar != NULL) {
        *bar = '\0';
        g_hier = (strtoul(bar + 1, NULL, 10) != 0u);
      }
      g_total = (uint16_t)strtoul(line + 5, NULL, 10);
      g_entry_n = g_recv_n;
      g_list_loading = false;
      g_list_err = 0u;
      if (g_total == 0u) g_sel = 0;
      else if (g_sel >= g_total) g_sel = (uint16_t)(g_total - 1u);
      return true;
    }
    if (strncmp(line, "[ERR:", 5) == 0) {
      g_list_loading = false;
      g_total = 0;
      g_entry_n = 0;
      g_list_err = (uint8_t)strtoul(line + 5, NULL, 10);
      if (g_list_err == 0u) g_list_err = 2u;
      return true;
    }
  }

  if (strcmp(line, "[RUN_OK]") == 0) {
    g_job_active = true;
    g_prompt_active = false;
    g_run_wait = false;
    g_run_err = 0;
    g_screen = SCR_STATUS;
    g_page = 0;
    return true;
  }
  if (strncmp(line, "[RUN_ERR:", 9) == 0) {
    g_run_wait = false;
    g_run_err = (uint8_t)(strtoul(line + 9, NULL, 10) & 0xFFu);
    if (g_run_err == 0u) g_run_err = 255u;
    return true;
  }
  if (strcmp(line, "[CANCEL_OK]") == 0) {
    g_job_active = false;
    g_prompt_active = false;
    g_run_wait = false;
    g_screen = SCR_STATUS;
    g_page = 0;
    return true;
  }
  if (strcmp(line, "[JOB_END]") == 0) {
    g_job_active = false;
    g_prompt_active = false;
    g_run_wait = false;
    g_screen = SCR_STATUS;
    g_page = 0;
    return true;
  }
  return false;
}

bool ui_pages_link_poll(void)
{
  bool changed = false;



  while (Serial1.available() > 0) {
    const int c = Serial1.read();
    if (c < 0) break;
    if (c == '\r') continue;
    if (c == '\n') {
      g_rx_line[g_rx_len] = '\0';
      if (handle_line(g_rx_line)) changed = true;
      g_rx_len = 0;
    } else if (g_rx_len < (UI_LINE_LEN - 1u)) {
      g_rx_line[g_rx_len++] = (char)c;
    } else {
      g_rx_len = 0;              // overflow: drop this line
    }
  }
  return changed;
}

// ---------------------------------------------------------------------------
// Path helpers and Jobs navigation
// ---------------------------------------------------------------------------
static void path_parent(char *path)
{
  size_t n = strlen(path);
  if (n <= 1u) return;
  if (path[n - 1u] == '/') n--;
  char *slash = strrchr(path, '/');
  if (slash == NULL || slash == path) path[1] = '\0';
  else *slash = '\0';
}

// dir + "/name" (or absolute name as is); result truncated to outsz-1.
static void path_join(char *out, size_t outsz, const char *dir, const char *name)
{
  if (name[0] == '/') {
    snprintf(out, outsz, "%s", name);
  } else if (strcmp(dir, "/") == 0) {
    snprintf(out, outsz, "/%s", name);
  } else {
    snprintf(out, outsz, "%s/%s", dir, name);
  }
}

static void jobs_move(int delta)
{
  if (g_total == 0u || g_list_loading) return;

  uint16_t sel = g_sel;
  if (delta > 0)
    sel = (uint16_t)((sel + 1u) % g_total);
  else
    sel = (sel == 0u) ? (uint16_t)(g_total - 1u) : (uint16_t)(sel - 1u);

  g_sel = sel;
  const uint16_t want = (uint16_t)((sel / UI_LIST_ROWS) * UI_LIST_ROWS);
  if (want != g_win)
    list_request(want);
}

static void jobs_enter(void)
{
  if (g_total == 0u || g_list_loading || g_sel < g_win) return;
  const uint16_t local = (uint16_t)(g_sel - g_win);
  if (local >= g_entry_n) return;

  const ui_entry_t *e = &g_entries[local];

  if (e->flags & 1u) {                       // directory
    if (strcmp(e->name, "..") == 0) {
      path_parent(g_dir);
    } else {
      char np[UI_PATH_LEN];
      path_join(np, sizeof np, g_dir, e->name);
      if (strlen(np) >= UI_PATH_LEN) return;
      strcpy(g_dir, np);
    }
    g_sel = 0;
    list_request(0);
    return;
  }

  if (e->flags & 2u) return;                 // not runnable

  strncpy(g_file_name, e->name, sizeof g_file_name - 1u);
  g_file_name[sizeof g_file_name - 1u] = '\0';
  if (e->name[0] == '/')
    snprintf(g_job_path, sizeof g_job_path, "%s", e->name);
  else
    path_join(g_job_path, sizeof g_job_path, g_dir, e->name);
  g_file_size = e->size;
  g_run_err = 0;
  g_run_wait = false;
  g_screen = SCR_CONFIRM;
  g_page = 2;
}

static void enter_jobs(void)
{
  strcpy(g_dir, "/");
  g_sel = 0;
  g_win = 0;
  g_total = 0;
  g_entry_n = 0;
  g_run_err = 0;
  g_screen = SCR_JOBS;
  g_page = 2;
  list_request(0);
}

// ---------------------------------------------------------------------------
// Key handling.  Returns true when the UI consumed the key (it must not be
// sent to the controller as a keycode).
// ---------------------------------------------------------------------------
static bool alt_key(KeyId key, const StatusData &status)
{
  switch (g_screen) {
    case SCR_OPTIONS:
      if (key == KEY_SCROLL_UP || key == KEY_SCROLL_DOWN) {
        if (key == KEY_SCROLL_UP)
          g_opt_sel = (uint8_t)((g_opt_sel + 2u) % 3u);
        else
          g_opt_sel = (uint8_t)((g_opt_sel + 1u) % 3u);
        return true;
      }
      if (key == KEY_ENTER) {
        if (g_opt_sel == 0u) { g_act_sel = 0u; g_screen = SCR_ACTIONS; g_page = 2; }
        else if (g_opt_sel == 1u) enter_jobs();
        else { g_screen = SCR_DIAG; g_page = 2; }
        return true;
      }
      if (key == KEY_ESC) { g_screen = SCR_STATUS; g_page = 0; }
      return true;

    case SCR_ACTIONS:
      if (key == KEY_SCROLL_UP || key == KEY_SCROLL_DOWN) {
        if (key == KEY_SCROLL_UP)
          g_act_sel = (uint8_t)((g_act_sel + ACT_COUNT - 1u) % ACT_COUNT);
        else
          g_act_sel = (uint8_t)((g_act_sel + 1u) % ACT_COUNT);
        return true;
      }
      if (key == KEY_ENTER) {
        if (g_act_sel == ACT_RESET) action_reset(status);
        else if (g_act_sel == ACT_UNLOCK) {
          keycode_write_raw((uint8_t)'X');   // keypad.c: case 'X' -> $X
          g_screen = SCR_STATUS;             // Unlock returns to the main screen
          g_page = 0;
        }
        else if (g_act_sel == ACT_WCS) {
          g_wcs_sel = (status.wcs < UI_WCS_COUNT) ? status.wcs : 0u;
          g_screen = SCR_WCS;
          g_page = 2;
        }
        else if (g_act_sel == ACT_MIST)
          keycode_write_raw((uint8_t)'M');   // keypad.c: case 'M' -> coolant mist toggle
        else if (g_act_sel == ACT_FLOOD)
          keycode_write_raw((uint8_t)'C');   // keypad.c: case 'C' -> coolant flood toggle
        return true;
      }
      if (key == KEY_ESC) { g_screen = SCR_OPTIONS; g_page = 2; }
      return true;

    case SCR_WCS:
      if (key == KEY_SCROLL_UP)
        g_wcs_sel = (g_wcs_sel == 0u) ? (uint8_t)(UI_WCS_COUNT - 1u) : (uint8_t)(g_wcs_sel - 1u);
      else if (key == KEY_SCROLL_DOWN)
        g_wcs_sel = (uint8_t)((g_wcs_sel + 1u) % UI_WCS_COUNT);
      else if (key == KEY_ENTER)
        link_send(LINK_CMD_WCS, &g_wcs_sel, 1u);
      else if (key == KEY_ESC) { g_screen = SCR_ACTIONS; g_page = 2; }
      return true;

    case SCR_DIAG:
      if (key == KEY_ESC) { g_screen = SCR_OPTIONS; g_page = 2; }
      return true;

    case SCR_JOBS:
      if (g_list_loading) {
        if (key == KEY_ESC) { g_list_loading = false; g_screen = SCR_OPTIONS; g_page = 2; }
        return true;
      }
      if (key == KEY_SCROLL_UP)   { jobs_move(-1); return true; }
      if (key == KEY_SCROLL_DOWN) { jobs_move(+1); return true; }
      if (key == KEY_ENTER)       { jobs_enter(); return true; }
      if (key == KEY_ESC) {
        if (strcmp(g_dir, "/") == 0) { g_screen = SCR_OPTIONS; g_page = 2; }
        else { path_parent(g_dir); g_sel = 0; list_request(0); }
      }
      return true;

    case SCR_CONFIRM:
      if (key == KEY_ESC) { g_screen = SCR_JOBS; g_page = 2; return true; }
      if (key == KEY_START && !g_run_wait) { run_request(); return true; }
      return true;

    default:
      return true;
  }
}

static bool job_key(KeyId key, const StatusData &status)
{
  if (g_prompt_active) {
    if (key == KEY_ENTER || key == KEY_STOP) { cancel_request(); return true; }
    if (key == KEY_ESC)   { g_prompt_active = false; return true; }
    if (key == KEY_START) return false;      // resume (prompt closes on state change)
    return true;                             // other keys ignored while asking
  }

  switch (key) {
    case KEY_ESC:
      // ESC asks first: in HOLD it opens the cancel prompt, otherwise ignored.
      if (status.state == ST_HOLD) { g_prompt_active = true; return true; }
      return true;
    case KEY_STOP:
      // STOP is explicit: in RUN it is passed on as the feed hold; once the
      // controller is in HOLD a second STOP cancels the job directly (the
      // CANCEL request -> plugin soft reset), no prompt.
      if (status.state == ST_HOLD) { cancel_request(); return true; }
      return false;
    case KEY_ENTER:
    case KEY_SCROLL_UP:
    case KEY_SCROLL_DOWN:
    case KEY_LEFT:
    case KEY_RIGHT:
    case KEY_UP:
    case KEY_DOWN:
    case KEY_ZUP:
    case KEY_ZDN:
      return true;                 // ignored while a job is active
    default:
      return false;                // START, STOP, HOME, F1, F2, SET_ORIGIN...
  }
}

bool ui_pages_handle_key(KeyId key, const StatusData &status, uint32_t now_ms)
{
  (void)now_ms;

  // ALARM / ESTOP: the keypad plugin filters out everything but a few
  // realtime bytes before our code (and the normal keycodes) can see it.
  // CMD_RESET (0x18) is on that whitelist, so STOP acts as the soft reset
  // here - the same reset a sender's Ctrl-X performs.  Outside ALARM/ESTOP
  // 0x18 would be taken as jog-cancel instead, hence only in these states.
  if ((status.state == ST_ALARM || status.state == ST_ESTOP) && key == KEY_STOP) {
    keycode_write_raw(KEYCODE_JOG_CANCEL);   // 0x18 = CMD_RESET
    return true;
  }

  if (g_job_active)
    return job_key(key, status);

  if (g_screen == SCR_STATUS || g_screen == SCR_MPOS) {
    if (key == KEY_SCROLL_DOWN) {
      if (g_screen == SCR_STATUS) { g_screen = SCR_MPOS; g_page = 1; return true; }
      g_screen = SCR_OPTIONS; g_page = 2; g_opt_sel = 0; return true;
    }
    if (key == KEY_SCROLL_UP) {
      if (g_screen == SCR_MPOS) { g_screen = SCR_STATUS; g_page = 0; return true; }
      g_screen = SCR_OPTIONS; g_page = 2; g_opt_sel = 0; return true;
    }
    if (key == KEY_ESC) {
      if (g_screen == SCR_MPOS) { g_screen = SCR_STATUS; g_page = 0; }
      else g_banner_active = false;
      return true;
    }
    if (key == KEY_ENTER) {
      if (g_screen == SCR_MPOS) g_imperial = !g_imperial;
      return true;
    }
    return false;                  // jog keys, START, STOP, HOME, F1/F2, O...
  }

  return alt_key(key, status);
}

// ---------------------------------------------------------------------------
void ui_pages_begin()
{
  g_screen = SCR_STATUS;
  g_page = 0;
  g_imperial = false;
  g_banner[0] = '\0';
  g_banner_active = false;
  g_banner_ms = 0;
  g_alarm_code = 0;

  g_opt_sel = 0;
  g_act_sel = 0;
  g_wcs_sel = 0;
  g_dir[0] = '/';
  g_dir[1] = '\0';
  g_entry_n = 0;
  g_total = 0;
  g_sel = 0;
  g_win = 0;
  g_recv_n = 0;
  g_list_loading = false;
  g_hier = false;

  g_file_name[0] = '\0';
  g_job_path[0] = '\0';
  g_file_size = 0;
  g_job_active = false;
  g_prompt_active = false;
  g_run_err = 0;
  g_run_wait = false;
  g_req_ms = 0;
  g_run_ms = 0;
  g_list_err = 0;

  g_rx_len = 0;
}

void ui_pages_render(const StatusData &status, KeyId last_key, uint32_t now_ms)
{
  banner_update(status, now_ms);

  // request timeouts (no reply from the plugin)
  if (g_list_loading && (uint32_t)(now_ms - g_req_ms) > UI_REPLY_TIMEOUT_MS) {
    g_list_loading = false;
    g_list_err = 1u;
    g_total = 0;
    g_entry_n = 0;
  }
  if (g_run_wait && (uint32_t)(now_ms - g_run_ms) > UI_REPLY_TIMEOUT_MS) {
    g_run_wait = false;
    g_run_err = 254;
  }

  // the cancel prompt exists only while the controller is in HOLD
  if (g_prompt_active && status.state != ST_HOLD)
    g_prompt_active = false;

  lcd_blank_shadow();
  switch (g_screen) {
    case SCR_MPOS:    render_detail(status); break;
    case SCR_OPTIONS: render_options(); break;
    case SCR_DIAG:    render_diag(status, last_key, now_ms); break;
    case SCR_JOBS:    render_jobs(); break;
    case SCR_CONFIRM: render_confirm(); break;
    case SCR_ACTIONS: render_actions(status); break;
    case SCR_WCS:     render_wcs(status); break;
    default:          render_status(status); break;
  }

  if (g_banner_active) {
    lcd_puts_pad(3, 0, LCD_COLS, g_banner);
  }
}

uint8_t ui_pages_current()
{
  return g_page;
}
