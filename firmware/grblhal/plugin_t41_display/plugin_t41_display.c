/*

  plugin_t41_display.c - plugin for sending machine status to a RP2040 based
  UI coprocessor over a hardware I2C link (Teensy Wire2 / LPI2C4 as master).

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

  NOTE: this plugin is enabled with DISPLAY_ENABLE == 250. 250 is a local/custom
  display id, it is not registered with grblHAL. The ids claimed by the grblHAL
  distribution are DISPLAY_I2C_INTERFACE (9), DISPLAY_I2C_LEDS (17) and
  DISPLAY_I2C_OLED_1 (33), all declared in grbl/plugins.h - do not select any of
  those here or the OLED plugin (or the core I2C display code) will be built too.

  250 also has bit 0 (DISPLAY_I2C) clear, which matters: grbl/driver_opts.h
  forces I2C_ENABLE on when (DISPLAY_ENABLE & DISPLAY_I2C) is non-zero, and that
  would hand pins 24 and 25 to grblHAL's I2C driver - the two pins this plugin
  uses for the Wire2 status link.

*/

#include "driver.h"
#include "grbl/hal.h"
#include "grbl/task.h"
#include "grbl/system.h"
#include "grbl/plugins.h"
#include "grbl/state_machine.h"
#include "grbl/machine_limits.h"
#include "grbl/gcode.h"             // gc_get_offset()
#include "grbl/settings.h"          // settings.fs_options
#include "grbl/stream.h"            // stream_is_file()
#include "grbl/vfs.h"               // vfs_opendir/vfs_readdir/vfs_closedir
#include "sdcard/fs_stream.h"       // stream_file()
#include "sdcard/sdcard.h"          // sdcard_getfs() (mount on demand)
#include <ctype.h>

#include <math.h>
#include <stdio.h>
#include <string.h>

#if DISPLAY_ENABLE == 250

#include "plugin_t41_display.h"

// The 'O' (set origin / zero axes) keycode is claimed through a keypad plugin hook, so the
// keypad plugin has to be compiled in. KEYPAD_ENABLE 2 is the serial stream mode
// used by the RP2040 keycode link (docs/interface.md 1.2).
#if KEYPAD_ENABLE > 0 && KEYPAD_ENABLE <= 2
#include "keypad/keypad.h"
#define T41_DISPLAY_KEYPAD 1
#else
#define T41_DISPLAY_KEYPAD 0
#endif

// --------------------------------------------------------
// Configuration checks
// --------------------------------------------------------

// JP5 is the board's I2C header and is used as a private I2C bus. Its two pins
// (24/25) must not be claimed by grblHAL's I2C driver.
#if (DISPLAY_ENABLE & DISPLAY_I2C)
#error "plugin_t41_display: DISPLAY_ENABLE must not have DISPLAY_I2C (bit 0) set!"
#endif

// The link now *is* the I2C bus, but it is driven straight through Wire2 instead
// of through grblHAL's I2C driver - because the driver would claim the same two
// pins (T41U5XBB_map.h: I2C_PORT 4, I2C_SCL4 24, I2C_SDA4 25) and touch the same
// LPI2C4 peripheral.
#if defined(I2C_ENABLE) && I2C_ENABLE
#error "plugin_t41_display: I2C_ENABLE must be 0 - grblHAL's I2C driver would claim LPI2C4 pins 24/25, the Wire2 status link!"
#endif

// I2C_STROBE_ENABLE is part of the same driver: grbl/driver_opts.h forces
// I2C_ENABLE on when it is set, so it would take pins 24/25 too. The plugin
// itself no longer touches pin 41 at all (the old SPI chip select).
#if defined(I2C_STROBE_ENABLE) && I2C_STROBE_ENABLE
#error "plugin_t41_display: I2C_STROBE_ENABLE must be 0 - it forces I2C_ENABLE on, and that driver would claim pins 24/25, the Wire2 status link!"
#endif

// --------------------------------------------------------
// Types and Constants
// --------------------------------------------------------

// Define plugin version
#define PLUGIN_T41_DISPLAY_VERSION "1.4.3"

// Frame period in ms: 20 Hz as required by docs/interface.md 2.5.
#define SEND_INTERVAL_MS 50

// Delay before the very first frame. Short, so the UI has data as soon as it is
// up, but after the driver init chain has completed.
#define FIRST_FRAME_DELAY_MS 20

// --------------------------------------------------------
// Global variables
// --------------------------------------------------------

static on_report_options_ptr on_report_options;
static on_state_change_ptr on_state_change;

#if T41_DISPLAY_KEYPAD
static on_keypress_preview_ptr on_keypress_preview;
static on_jogmode_changed_ptr on_jogmode_changed;
static on_jogdata_changed_ptr on_jogdata_changed;
static uint8_t jog_mode = JogMode_Fast; // cached, the keypad plugin owns the real value
static uint8_t jog_modifier_index;      // cached index into the keypad modifier table: 0 = x1, 1 = x0.1, 2 = x0.01

// Claimed by the 'O' key ("SET ORIGIN" on the panel): zero all axes in the
// currently active work coordinate system, the same thing a sender's "Zero
// all axes" does.  G10 L20 P0 sets the offset of the active coordinate system
// so the current machine position reads X0 Y0 Z0.  P0 = the active system
// (grbl/gcode.c: "Index P0 as the active coordinate system").  Unlike the old
// G90 G0 X0 Y0 Z0 this never moves the machine.  A mutable array as
// grbl.enqueue_gcode() takes a char *, the string is copied into the core
// command buffer by protocol_enqueue_gcode().
static char set_origin[] = "G10 L20 P0 X0 Y0 Z0";
#endif

static uint8_t state_code;              // OUR state code, see plugin_t41_display.h
static uint8_t seq;                     // frame sequence number
static uint8_t frame[T41_DISPLAY_FRAME_SIZE];
static uint32_t link_errors;            // frames the RP2040 did not ACK

// --------------------------------------------------------
// Function Prototypes
// --------------------------------------------------------

// Interface functions
static void report_options (bool newopt);
static void onStateChanged (sys_state_t state);
static void send_frame_task (void *data);

#if T41_DISPLAY_KEYPAD
static bool keypress_preview (const char c, uint_fast16_t state);
static void jogmode_changed (jogmode_t mode);
static void jogdata_changed (jogdata_t *data);
#endif

// I2C and frame helpers
static uint16_t crc16_ccitt_false (const uint8_t *data, size_t len);
static void put_u16 (uint8_t *p, uint16_t value);
static void put_u32 (uint8_t *p, uint32_t value);
static uint16_t clamp_u16 (float value);
static int32_t mm_to_um (float value);
static uint8_t state_to_code (sys_state_t state);
static void i2c_send_frame (const uint8_t *data, size_t len);
static void build_frame (void);

// --------------------------------------------------------
// Helpers
// --------------------------------------------------------

// CRC-16/CCITT-FALSE: poly 0x1021, init 0xFFFF, no reflection, no final XOR.
// The core ccitt_crc16() in grbl/crc.c uses init 0, so it is NOT compatible.
static uint16_t crc16_ccitt_false (const uint8_t *data, size_t len)
{
    uint16_t crc = 0xFFFF;

    while(len--) {
        crc ^= (uint16_t)(*data++) << 8;
        for(uint8_t i = 0; i < 8; i++)
            crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
    }

    return crc;
}

static void put_u16 (uint8_t *p, uint16_t value)
{
    p[0] = (uint8_t)(value & 0xFF);
    p[1] = (uint8_t)(value >> 8);
}

static void put_u32 (uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)(value & 0xFF);
    p[1] = (uint8_t)((value >> 8) & 0xFF);
    p[2] = (uint8_t)((value >> 16) & 0xFF);
    p[3] = (uint8_t)((value >> 24) & 0xFF);
}

// Clamp to an u16 for the wire format. Also maps negative values and NaN to 0.
static uint16_t clamp_u16 (float value)
{
    if(!(value > 0.0f)) // catches NaN as well
        return 0;

    return value >= 65535.0f ? 65535 : (uint16_t)lroundf(value);
}

// Machine position in mm -> int32 in units of 0.001 mm.
static int32_t mm_to_um (float value)
{
    return (int32_t)lroundf(value * 1000.0f);
}

// grblHAL sys_state_t bit mask -> our own state code (docs/interface.md 2.3).
// The core keeps exactly one state bit set at a time, ESTOP and ALARM are tested
// first as they override everything else.
static uint8_t state_to_code (sys_state_t state)
{
    if(state & STATE_ESTOP)
        return T41_DISPLAY_STATE_ESTOP;
    if(state & STATE_ALARM)
        return T41_DISPLAY_STATE_ALARM;
    if(state & STATE_CHECK_MODE)
        return T41_DISPLAY_STATE_CHECK_MODE;
    if(state & STATE_HOMING)
        return T41_DISPLAY_STATE_HOMING;
    if(state & STATE_JOG)
        return T41_DISPLAY_STATE_JOG;
    if(state & STATE_CYCLE)
        return T41_DISPLAY_STATE_RUN;
    if(state & STATE_HOLD)
        return T41_DISPLAY_STATE_HOLD;
    if(state & STATE_SAFETY_DOOR)
        return T41_DISPLAY_STATE_SAFETY_DOOR;
    if(state & STATE_SLEEP)
        return T41_DISPLAY_STATE_SLEEP;
    if(state & STATE_TOOL_CHANGE)
        return T41_DISPLAY_STATE_TOOL_CHANGE;

    return T41_DISPLAY_STATE_IDLE;
}

// --------------------------------------------------------
// I2C transport
// --------------------------------------------------------

// One frame is exactly one transaction (docs/interface.md 1.1):
//
//   START, 0x84 (0x42 << 1 | W), 32 bytes, STOP
//
// There is no register/offset byte - byte 0 of the transfer is the frame's sync
// field. The three Wire2 calls live in plugin_t41_display_wire.cpp because Wire2
// is a C++ object; this file stays C like every other grblHAL plugin. That shim
// holds no protocol logic.
//
// Timing: 33 bytes on the wire (address + 32 data) is 264 clocked bits, so with
// start/stop and the ACK slots a frame is ~0.75 ms of bus time at 400 kHz
// (docs/interface.md 1.1). Wire2::endTransmission() polls the LPI2C status until
// the transaction finishes, so the task is blocked for about that long - it never
// disables interrupts, and the polling loop yields. It is bounded by the core's
// own timeouts (16 ms waiting for an idle bus, ~15 ms of SCL stretching, 50 ms for
// the transfer itself), so a dead slave cannot hang the foreground task.
//
// Wire2::write() would silently truncate at BUFFER_LENGTH, which would split the
// frame across two transactions - that is why the shim has a compile-time check
// that the frame fits.
//
// A non-zero endTransmission() means the RP2040 did not ACK (absent, held in
// reset, not yet initialised). That is "no link": count it and carry on. No
// retry, no blocking wait for the slave - the next frame is 50 ms away
// (docs/interface.md 2.5).
static void i2c_send_frame (const uint8_t *data, size_t len)
{
    if(t41_display_i2c_send(data, len) != T41_DISPLAY_I2C_ACK)
        link_errors++;
}

// Frames sent since display_init() that got no ACK. Declared in the header so a
// debugger/watch window can read it without changing the $I report hook.
uint32_t t41_display_link_errors (void)
{
    return link_errors;
}

// --------------------------------------------------------
// Frame assembly
// --------------------------------------------------------

// Build one status frame from the real grblHAL state. Called from the foreground
// task only, so no interrupt safety concerns - but it must not block either.
static void build_frame (void)
{
    uint8_t *payload = &frame[T41_DISPLAY_OFS_PAYLOAD];
    uint8_t flags_a = 0, flags_b = 0;
    float mpos[N_AXIS], wpos[N_AXIS];

    frame[T41_DISPLAY_OFS_SYNC] = T41_DISPLAY_FRAME_SYNC;
    frame[T41_DISPLAY_OFS_VERSION] = T41_DISPLAY_PROTOCOL_VERSION;
    frame[T41_DISPLAY_OFS_SEQ] = seq++;

    // Positions in mm, converted to 0.001 mm units on the wire.
    //   mpos = machine coordinates (what grblHAL calls MPos)
    //   wpos = work coordinates: MPos minus the active work offset (the same
    //          subtraction the core makes for WPos status reports:
    //          gc_get_offset(idx, true) = G5x + G92 + tool length offset)
    system_convert_array_steps_to_mpos(mpos, sys.position);
    {
        uint_fast8_t idx;
        for(idx = 0; idx < N_AXIS; idx++)
            wpos[idx] = mpos[idx] - gc_get_offset(idx, true);
    }

    // flags_a: limit switches, motor fault, probe, coolant
    if(hal.limits.get_state) {
        uint8_t limits = limit_signals_merge(hal.limits.get_state()).mask & AXES_BITMASK;
        flags_a |= limits & 0x0F; // bit0 X, bit1 Y, bit2 Z, bit3 A
    }

    // The only fault information available on this machine is the global
    // MOTOR_FAULT input (ST0), which the core turns into alarm 17.
    if(hal.control.get_state && hal.control.get_state().motor_fault)
        flags_a |= T41_DISPLAY_FLAGSA_MOTOR_FAULT;

    if(hal.probe.get_state && hal.probe.get_state().triggered)
        flags_a |= T41_DISPLAY_FLAGSA_PROBE;

    if(hal.coolant.get_state) {
        coolant_state_t coolant = hal.coolant.get_state();
        if(coolant.flood)
            flags_a |= T41_DISPLAY_FLAGSA_FLOOD;
        if(coolant.mist)
            flags_a |= T41_DISPLAY_FLAGSA_MIST;
    }

    // flags_b: limits mode, jog mode, homed, MPG mode
    if(settings.limits.flags.hard_enabled)
        flags_b |= T41_DISPLAY_FLAGSB_HARD_LIMITS;

    if(settings.limits.soft_enabled.mask & AXES_BITMASK)
        flags_b |= T41_DISPLAY_FLAGSB_SOFT_LIMITS;

#if T41_DISPLAY_KEYPAD
    flags_b |= T41_DISPLAY_FLAGSB_JOG_MODE(jog_mode);
    flags_b |= T41_DISPLAY_FLAGSB_JOG_MODIFIER(jog_modifier_index);
#endif

    // Homed when all axes that have homing enabled are homed (same test as the
    // core I2C display plugin uses).
    {
        axes_signals_t homing = { .mask = sys.homing.mask ? sys.homing.mask : AXES_BITMASK };
        if((homing.mask & sys.homed.mask) == homing.mask)
            flags_b |= T41_DISPLAY_FLAGSB_HOMED;
    }

    if(sys.mpg_mode)
        flags_b |= T41_DISPLAY_FLAGSB_MPG_MODE;

    // Spindle RPM: programmed speed including the spindle override, 0 when the
    // spindle is off. Only available while the spindle is enabled (param != NULL).
    uint16_t spindle_rpm = 0;
    spindle_ptrs_t *spindle = spindle_get(-1);

    if(spindle && spindle->get_state && spindle->param && spindle->get_state(spindle).on)
        spindle_rpm = clamp_u16(spindle->param->rpm_overridden);

    // Payload
    payload[T41_DISPLAY_PL_STATE] = state_code;
    payload[T41_DISPLAY_PL_ALARM] = (uint8_t)sys.alarm; // 0 outside ALARM/ESTOP, 17 = motor fault
    payload[T41_DISPLAY_PL_FLAGS_A] = flags_a;
    payload[T41_DISPLAY_PL_FLAGS_B] = flags_b;

    // Payload X/Y/Z/A: WORK position (shown on the STATUS page).
    put_u32(&payload[T41_DISPLAY_PL_X], (uint32_t)mm_to_um(wpos[X_AXIS]));
    put_u32(&payload[T41_DISPLAY_PL_Y], (uint32_t)mm_to_um(wpos[Y_AXIS]));
    put_u32(&payload[T41_DISPLAY_PL_Z], (uint32_t)mm_to_um(wpos[Z_AXIS]));
#if N_AXIS > 3
    put_u32(&payload[T41_DISPLAY_PL_A], (uint32_t)mm_to_um(wpos[3]));
#else
    put_u32(&payload[T41_DISPLAY_PL_A], 0); // the wire format always carries four axes
#endif

    // Programmed feed rate in mm/min (gc_state.feed_rate is always mm/min, the
    // parser converts imperial F values on the way in).
    put_u16(&payload[T41_DISPLAY_PL_FEED], clamp_u16(gc_state.feed_rate));
    put_u16(&payload[T41_DISPLAY_PL_SPINDLE], spindle_rpm);

    // Machine position block (protocol v2): MPos X/Y/Z/A, shown on the MPos page.
    put_u32(&frame[T41_DISPLAY_OFS_MPOS_X], (uint32_t)mm_to_um(mpos[X_AXIS]));
    put_u32(&frame[T41_DISPLAY_OFS_MPOS_Y], (uint32_t)mm_to_um(mpos[Y_AXIS]));
    put_u32(&frame[T41_DISPLAY_OFS_MPOS_Z], (uint32_t)mm_to_um(mpos[Z_AXIS]));
#if N_AXIS > 3
    put_u32(&frame[T41_DISPLAY_OFS_MPOS_A], (uint32_t)mm_to_um(mpos[3]));
#else
    put_u32(&frame[T41_DISPLAY_OFS_MPOS_A], 0);
#endif

    // Active work coordinate system: 0 = G54 ... 8 = G59.3.  This byte was
    // reserved (0) in the first v2 release; receivers that ignore it are unaffected.
    frame[T41_DISPLAY_OFS_WCS] = (uint8_t)gc_state.modal.g5x_offset.id;
    put_u16(&frame[T41_DISPLAY_OFS_CRC], crc16_ccitt_false(frame, T41_DISPLAY_OFS_CRC));
    put_u16(&frame[T41_DISPLAY_OFS_RESERVED2], 0x0000);
}

// --------------------------------------------------------
// Report and State Change Handlers
// --------------------------------------------------------

static void report_options (bool newopt)
{
    if(on_report_options)
        on_report_options(newopt);

    if(newopt) {
        hal.stream.write(",DISPLAY");
    } else {
        char buffer[50];
        snprintf(buffer, sizeof(buffer), "%s - (I2C status link)", PLUGIN_T41_DISPLAY_VERSION);
        report_plugin("T41 Display", buffer);
    }
}

static void onStateChanged (sys_state_t state)
{
    if(on_state_change)
        on_state_change(state);

    state_code = state_to_code(state);
}

// --------------------------------------------------------
// Keypad hooks
// --------------------------------------------------------

#if T41_DISPLAY_KEYPAD

// --------------------------------------------------------
// Panel command link (file browser) - keypad UART, 115200
//
// Requests arrive as packets on the keypad stream (the RP2040's keycode UART):
//     0x02 cmd len payload[len] chk       chk = XOR over cmd, len, payload
// Replies are text lines written on the same UART's TX pin (Teensy pin 1,
// LPUART6 TX), which reaches the panel's UART0 RX through the
// J2.1 <-> J6.2 (GP29) jumper.  The grblHAL serial driver already enabled the
// LPUART6 transmitter for the claimed keypad stream, so the reply path writes
// the data register directly - no reconfiguration and no second claim.
//
// Commands (panel -> plugin):
//   PING  (1)                          -> [PONG]
//   LIST  (2) start_lo start_hi path.. -> [E:<flags>|<size>|<name>] ...
//                                         [END:<total>|<hier>]
//   RUN   (3) path..                   -> [RUN_OK] | [RUN_ERR:<status>]
//   CANCEL(4)                          -> [CANCEL_OK]  (+ soft reset)
//   STAT  (5)                          -> [STAT:<mounted>|<hier>|<streaming>]
//   WCS   (6) id (0=G54 ... 8=G59.3)   -> [WCS_OK] | [WCS_ERR]  (enqueue G5x)
// Unsolicited: [JOB_END] when a streamed file stops (finished, aborted, reset).
// Entry flags: bit0 = directory, bit1 = file not runnable (name too long etc.).
// --------------------------------------------------------

#define PANEL_CMD_PING        1
#define PANEL_CMD_LIST        2
#define PANEL_CMD_RUN         3
#define PANEL_CMD_CANCEL      4
#define PANEL_CMD_STAT        5
#define PANEL_CMD_WCS         6

#define PANEL_PKT_START       0x02
#define PANEL_PKT_TIMEOUT_MS  120
#define PANEL_LIST_PAGE       3
#define PANEL_PATH_MAX        128
#define PANEL_LIST_EXT_MAX    5

static uint8_t  panel_req_buf[140];
static uint8_t  panel_req_state;      // 0 = idle, else collecting a packet
static uint8_t  panel_req_cmd;
static uint8_t  panel_req_len;
static uint8_t  panel_req_idx;
static uint8_t  panel_req_chk;
static uint32_t panel_req_ms;
static bool     panel_was_streaming;

// --- reply transmit: LPUART6 TX (Teensy pin 1, JP13 pin 1) -----------------
static void panel_tx_char (uint8_t c)
{
    while(!(LPUART6_STAT & LPUART_STAT_TDRE))
        ;
    LPUART6_DATA = c;
}

static void panel_tx_str (const char *s)
{
    while(*s)
        panel_tx_char((uint8_t)*s++);
}

static void panel_reply_line (const char *s)
{
    panel_tx_str(s);
    panel_tx_str("\r\n");
}

// --- file filter (same list fs_stream.c uses for $F; keep in sync) ---------
static const char *const panel_filetypes[] = {
    "nc", "ncc", "ngc", "cnc", "gcode", "txt", "text", "tap", "macro", ""
};

static bool panel_ext_allowed (const char *name)
{
    const char *ft = strrchr(name, '.');
    if(ft == NULL)
        return false;
    ft++;
    if(strlen(ft) > PANEL_LIST_EXT_MAX)
        return false;
    char lower[PANEL_LIST_EXT_MAX + 1];
    uint8_t i = 0;
    while(ft[i] && i < PANEL_LIST_EXT_MAX) {
        lower[i] = (char)tolower((unsigned char)ft[i]);
        i++;
    }
    lower[i] = '\0';
    for(i = 0; panel_filetypes[i][0]; i++)
        if(!strcmp(lower, panel_filetypes[i]))
            return true;
    return false;
}

// Same rule as fs_stream.c filename_valid(): max 40 chars, no protocol chars.
static bool panel_name_usable (const char *name)
{
    return strlen(name) <= 40u && strpbrk(name, "?~!") == NULL;
}

// --- directory listing ------------------------------------------------------
typedef struct {
    uint16_t total;
    uint16_t start;
    uint8_t  emitted;
    uint8_t  max;
} panel_list_t;

static void panel_list_add (panel_list_t *ctx, uint8_t flags, uint32_t size, const char *name)
{
    const uint16_t idx = ctx->total++;
    if(idx < ctx->start || ctx->emitted >= ctx->max)
        return;
    char line[300];
    snprintf(line, sizeof line, "[E:%u|%lu|%s]", (unsigned)flags, (unsigned long)size, name);
    panel_reply_line(line);
    ctx->emitted++;
}

// Flat mode: recursive scan (same depth-10 idea as fs_stream's scan_dir);
// entries are reported with their full path because there are no directories
// in the UI list to build a path from.
static void panel_scan_flat (panel_list_t *ctx, char *path, uint_fast8_t depth)
{
    vfs_dir_t *dir = vfs_opendir(path);
    if(dir == NULL)
        return;

    const size_t base = strlen(path);
    const bool trailing_slash = base > 0u && path[base - 1u] == '/';
    vfs_dirent_t *de;

    while((de = vfs_readdir(dir)) != NULL && de->name[0] != '\0') {
        if(de->st_mode.hidden)
            continue;
        const size_t namelen = strlen(de->name);
        const size_t need = base + (trailing_slash ? 0u : 1u) + namelen + 1u;
        if(need > PANEL_PATH_MAX)
            continue;
        size_t p = base;
        if(!trailing_slash)
            path[p++] = '/';
        memcpy(&path[p], de->name, namelen + 1u);
        if(de->st_mode.directory) {
            if(depth > 0u)
                panel_scan_flat(ctx, path, (uint_fast8_t)(depth - 1u));
        } else if(panel_ext_allowed(de->name)) {
            panel_list_add(ctx, panel_name_usable(de->name) ? 0u : 2u,
                           (uint32_t)de->size, path);
        }
        path[base] = '\0';
    }
    vfs_closedir(dir);
}

// Make sure the SD file system is mounted, mounting on demand.
//
// sdcard_getfs() calls sdcard_mount() when nothing is mounted and returns the
// FATFS pointer (NULL on failure).  We must NOT use vfs_opendir("/") as a
// mounted test: the VFS keeps a hidden fs_null root mount that happily hands
// out an (empty) directory while no card is mounted (that gave END:0 before).
// Nor the "$FM" system command: system_execute_line() writes its "ok"/error
// reply to the active output stream (at boot that is the USB CDC stream).
//
// grblHAL does not automount by default (DEFAULT_FS_SD_AUTOMOUNT Off; this
// controller's $650 = 4 = hierarchical_listing only, sd_mount_on_boot = 0).
// A sender normally sends $FM when it connects; the panel does the equivalent
// here, the first time it needs the file system (LIST / RUN / STAT).
static bool panel_fs_ready (void)
{
    if(sdcard_getfs() == NULL)
        return false;

    vfs_dir_t *dir = vfs_opendir("/");
    if(dir) {
        vfs_closedir(dir);
        return true;
    }
    return false;
}

static void panel_cmd_list (const uint8_t *data, uint8_t len)
{
    if(len < 2u) {
        panel_reply_line("[ERR:1]");
        return;
    }
    const uint16_t start = (uint16_t)data[0] | ((uint16_t)data[1] << 8);
    char path[PANEL_PATH_MAX];
    if((size_t)(len - 2u) >= sizeof path) {
        panel_reply_line("[ERR:2]");
        return;
    }
    memcpy(path, &data[2], (size_t)(len - 2u));
    path[len - 2u] = '\0';
    if(path[0] == '\0')
        strcpy(path, "/");

    if(!panel_fs_ready()) {
        panel_reply_line("[ERR:4]");        // SD card not mounted and mount failed
        return;
    }

    panel_list_t ctx = { .total = 0, .start = start, .emitted = 0, .max = PANEL_LIST_PAGE };
    const bool hier = settings.fs_options.hierarchical_listing ? true : false;

    if(hier) {
        if(strcmp(path, "/") != 0)
            panel_list_add(&ctx, 1u, 0u, "..");
        vfs_dir_t *dir = vfs_opendir(path);
        if(dir) {
            vfs_dirent_t *de;
            while((de = vfs_readdir(dir)) != NULL && de->name[0] != '\0') {
                if(de->st_mode.hidden)
                    continue;
                if(de->st_mode.directory)
                    panel_list_add(&ctx, 1u, 0u, de->name);
                else if(panel_ext_allowed(de->name))
                    panel_list_add(&ctx, panel_name_usable(de->name) ? 0u : 2u,
                                   (uint32_t)de->size, de->name);
            }
            vfs_closedir(dir);
        }
    } else {
        char work[PANEL_PATH_MAX];
        strncpy(work, path, sizeof work - 1u);
        work[sizeof work - 1u] = '\0';
        panel_scan_flat(&ctx, work, 10u);
    }

    char tail[48];
    snprintf(tail, sizeof tail, "[END:%u|%u]", (unsigned)ctx.total, hier ? 1u : 0u);
    panel_reply_line(tail);
}

static void panel_cmd_run (const uint8_t *data, uint8_t len)
{
    char path[PANEL_PATH_MAX];
    if(len == 0u || (size_t)len >= sizeof path) {
        panel_reply_line("[RUN_ERR:1]");
        return;
    }
    memcpy(path, data, len);
    path[len] = '\0';

    if(!panel_fs_ready()) {
        panel_reply_line("[RUN_ERR:4]");
        return;
    }

#if FS_ENABLE
    const status_code_t st = stream_file(state_get(), path);
    if(st == Status_OK)
        panel_reply_line("[RUN_OK]");
    else {
        char line[32];
        snprintf(line, sizeof line, "[RUN_ERR:%u]", (unsigned)st);
        panel_reply_line(line);
    }
#else
    panel_reply_line("[RUN_ERR:99]");
#endif
}

static void panel_cmd_cancel (void)
{
    panel_reply_line("[CANCEL_OK]");
    grbl.enqueue_realtime_command(CMD_RESET);
}

static void panel_cmd_stat (void)
{
    const unsigned mounted = panel_fs_ready() ? 1u : 0u;
    char line[48];
    snprintf(line, sizeof line, "[STAT:%u|%u|%u]", mounted,
             settings.fs_options.hierarchical_listing ? 1u : 0u,
             stream_is_file() ? 1u : 0u);
    panel_reply_line(line);
}

// ACTIONS -> Select WCS: enqueue the G5x selection g-code (no motion).
// [WCS_ERR] if the id is not a work coordinate system or the core refused the
// line (protocol_enqueue_gcode(): one line pending / state not idle, jog, alarm
// or tool change).  The panel then simply shows the old active WCS.
static void panel_cmd_wcs (const uint8_t *data, uint8_t len)
{
    if(len != 1u || data[0] >= (uint8_t)N_WorkCoordinateSystems) {
        panel_reply_line("[WCS_ERR]");
        return;
    }
    if(grbl.enqueue_gcode(gc_coord_system_to_str((coord_system_id_t)data[0])))
        panel_reply_line("[WCS_OK]");
    else
        panel_reply_line("[WCS_ERR]");
}

static void panel_dispatch (uint8_t cmd, const uint8_t *data, uint8_t len)
{
    switch(cmd) {
        case PANEL_CMD_PING:   panel_reply_line("[PONG]"); break;
        case PANEL_CMD_LIST:   panel_cmd_list(data, len); break;
        case PANEL_CMD_RUN:    panel_cmd_run(data, len); break;
        case PANEL_CMD_CANCEL: panel_cmd_cancel(); break;
        case PANEL_CMD_STAT:   panel_cmd_stat(); break;
        case PANEL_CMD_WCS:    panel_cmd_wcs(data, len); break;
        default:               panel_reply_line("[ERR:0]"); break;
    }
}

// Feed one byte from the keypad stream.  Returns true when the byte belongs
// to a command packet (the byte is then swallowed, never a keycode).
//
// A packet is ASCII-hex encoded on the wire because the keypad plugin never
// forwards a 0x00 byte to the preview hook (keycode 0 means "no key"):
//
//     0x02 HEX(cmd) HEX(len) HEX(payload[len]) HEX(chk)
//
// Each logical byte is two uppercase hex digits, so every byte between the
// marker and the end of the packet is printable ASCII (never 0x00).
static uint8_t panel_hex_hi;
static bool    panel_hex_lo;          // true when the next hex digit is the low nibble

static bool panel_link_feed (uint8_t c)
{
    const uint32_t now = millis();

    if(panel_req_state != 0u && (uint32_t)(now - panel_req_ms) > PANEL_PKT_TIMEOUT_MS) {
        panel_req_state = 0u;         // drop a stalled partial packet
        panel_hex_lo = false;
    }

    if(panel_req_state == 0u) {
        if(c != PANEL_PKT_START)
            return false;
        panel_req_state = 1u;         // next two hex digits = cmd
        panel_req_ms = now;
        panel_hex_lo = false;
        return true;
    }

    uint8_t v;
    if(c >= '0' && c <= '9')
        v = (uint8_t)(c - '0');
    else if(c >= 'A' && c <= 'F')
        v = (uint8_t)(c - 'A' + 10);
    else if(c >= 'a' && c <= 'f')
        v = (uint8_t)(c - 'a' + 10);
    else {
        panel_req_state = 0u;         // not hex: abort, let the keypad see the byte
        panel_hex_lo = false;
        return false;
    }

    panel_req_ms = now;

    if(!panel_hex_lo) {
        panel_hex_hi = v;
        panel_hex_lo = true;
        return true;
    }
    panel_hex_lo = false;

    const uint8_t b = (uint8_t)((panel_hex_hi << 4) | v);

    switch(panel_req_state) {
        case 1u:
            panel_req_cmd = b;
            panel_req_chk = b;
            panel_req_state = 2u;
            break;
        case 2u:
            panel_req_len = b;
            panel_req_chk ^= b;
            panel_req_idx = 0u;
            if(b >= sizeof panel_req_buf) {
                panel_req_state = 0u;
                break;
            }
            panel_req_state = (b == 0u) ? 4u : 3u;
            break;
        case 3u:
            panel_req_buf[panel_req_idx++] = b;
            panel_req_chk ^= b;
            if(panel_req_idx >= panel_req_len)
                panel_req_state = 4u;
            break;
        case 4u:
            panel_req_state = 0u;
            if(b == panel_req_chk)
                panel_dispatch(panel_req_cmd, panel_req_buf, panel_req_len);
            else
                panel_reply_line("[ERR:3]");
            break;
        default:
            panel_req_state = 0u;
            break;
    }
    return true;
}

// Called by the keypad plugin before it runs its own switch. Returning true makes
// it ignore the keycode. 'O' is "set origin" (docs/interface.md 3.1); every
// other key is left to the keypad plugin (and to any plugin that hooked the
// handler before this one).
static bool keypress_preview (const char c, uint_fast16_t state)
{
    // Panel command packets share the keypad UART; they must never reach the
    // keypad switch (the payload can contain letters that are jog keycodes).
    if(panel_link_feed((uint8_t)c))
        return true;

    if(on_keypress_preview && on_keypress_preview(c, state))
        return true;

    if(c == 'O') {
        // protocol_enqueue_gcode() only accepts a new line when there is no line
        // pending and the state is idle/jog/alarm/tool change, the result is
        // dropped on purpose - there is nothing useful to report back to a panel.
        grbl.enqueue_gcode(set_origin);
        return true;
    }

    return false;
}

// Track the jog mode (fast/slow/step) for flags_b, the keypad plugin owns it.
static void jogmode_changed (jogmode_t mode)
{
    if(on_jogmode_changed)
        on_jogmode_changed(mode);

    jog_mode = (uint8_t)mode & 0x03;
}

// Track the jog distance modifier for flags_b bits 6..7. The keypad plugin
// calls this with its current jogdata for both 'h' (mode) and 'm' (modifier),
// so the cached mode is refreshed here as well.
static void jogdata_changed (jogdata_t *data)
{
    if(on_jogdata_changed)
        on_jogdata_changed(data);

    if(data) {
        jog_modifier_index = (uint8_t)data->modifier_index & 0x03;
        jog_mode = (uint8_t)data->mode & 0x03;
    }
}

#endif // T41_DISPLAY_KEYPAD

// --------------------------------------------------------
// Foreground task
// --------------------------------------------------------

// Runs every 50 ms from the grblHAL foreground task queue. It is rescheduled
// before the frame is built and sent so the frame period does not drift by the
// ~0.75 ms it takes to clock a frame out. Nothing here touches the stepper or the
// real time code - the Wire2 transaction is the only hardware access.
static void send_frame_task (void *data)
{
    (void)data; // nothing to carry between runs, the frame is rebuilt from scratch

    task_add_delayed(send_frame_task, NULL, SEND_INTERVAL_MS);

    build_frame();
    i2c_send_frame(frame, sizeof(frame));

#if T41_DISPLAY_KEYPAD && FS_ENABLE
    // Tell the panel when a streamed file has stopped (finished, aborted by
    // reset or error): the job screen then returns to the main screen.
    {
        const bool streaming = stream_is_file() != 0;
        if(panel_was_streaming && !streaming)
            panel_reply_line("[JOB_END]");
        panel_was_streaming = streaming;
    }
#endif
}

// --------------------------------------------------------
// Initialization
// --------------------------------------------------------

/**
 * Initialize the I2C status link plugin
 */
void display_init (void)
{
    // Bring LPI2C4 up as the I2C master: SDA 25, SCL 24 (JP5 pins 4/5), 400 kHz,
    // address 0x42. Wire2 keeps the bus idle (both lines released high) between
    // transactions, so there is nothing to pre-charge here.
    t41_display_i2c_begin();

    // Initialize frame data: state_get() is used once here so the first frame is
    // correct, after that the on_state_change hook keeps the code up to date.
    state_code = state_to_code(state_get());
    seq = 0;
    link_errors = 0;
    memset(frame, 0, sizeof(frame));

    // Hook report options
    on_report_options = grbl.on_report_options;
    grbl.on_report_options = report_options;

    // Hook state changes
    on_state_change = grbl.on_state_change;
    grbl.on_state_change = onStateChanged;

#if T41_DISPLAY_KEYPAD
    // Chain, do not overwrite, the keypad plugin hooks.
    on_keypress_preview = keypad.on_keypress_preview;
    keypad.on_keypress_preview = keypress_preview;

    on_jogmode_changed = keypad.on_jogmode_changed;
    keypad.on_jogmode_changed = jogmode_changed;

    on_jogdata_changed = keypad.on_jogdata_changed;
    keypad.on_jogdata_changed = jogdata_changed;
#endif

    // Start the send task. The first frame goes out shortly after init.
    task_add_delayed(send_frame_task, NULL, FIRST_FRAME_DELAY_MS);
}

/**
 * Release the plugin, restoring the hooks it installed.
 */
void display_release (void)
{
    task_delete(send_frame_task, NULL);

    if(grbl.on_report_options == report_options)
        grbl.on_report_options = on_report_options;

    if(grbl.on_state_change == onStateChanged)
        grbl.on_state_change = on_state_change;

#if T41_DISPLAY_KEYPAD
    if(keypad.on_keypress_preview == keypress_preview)
        keypad.on_keypress_preview = on_keypress_preview;

    if(keypad.on_jogmode_changed == jogmode_changed)
        keypad.on_jogmode_changed = on_jogmode_changed;

    if(keypad.on_jogdata_changed == jogdata_changed)
        keypad.on_jogdata_changed = on_jogdata_changed;
#endif

    // No bus teardown: the last endTransmission() already put a STOP on the bus
    // and released SDA/SCL, and TwoWire::end() is a no-op on the iMXRT core.
    // Releasing the peripheral would only make the pins float for no gain.
}

#endif //DISPLAY_ENABLE == 250
