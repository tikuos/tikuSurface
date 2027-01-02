/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * diagnostics.c - Runtime diagnostics
 *
 * Serializes diagnostic requests with observations of the running desktop.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "boot.h"
#include "runtime.h"
#if SURFACE_PACKAGES
#include "packages_vfs.h"
#endif
#if SURFACE_FIXTURE_SOURCE
#include "fixture_source.h"
#endif
#if SURFACE_NATIVE_DESKTOP
#include "../../desktop/local_programs.h"
#include "../../desktop/timezone.h"
#include "../../desktop/ui_vfs.h"
#if SURFACE_NET_PREFS
#include "../../desktop/data_sources.h"
#include "wifi_store.h"
#include <interfaces/wireless/tiku_wireless.h>
#include <kernel/cpu/tiku_common.h>
#include <kernel/timers/tiku_clock.h>
#include <kernel/cpu/tiku_rtc.h>
#include <kernel/fs/tiku_tfs.h>
#include <kernel/vfs/tree/tiku_vfs_tree_data.h>
#include <services/net/tiku_net_mgr.h>
#include TIKU_VFS_TRNG_HEADER
#if TIKU_MCP_ENABLE
#include <services/tinymcp/tiku_mcp.h>
#endif
#endif
#include <kernel/process/tiku_process.h>
extern struct tiku_process terminal_process;
extern struct tiku_process draw_program_process;
extern struct tiku_process gui_demo_process;
#endif
#if defined(SURFACE_BUILD_RECORD) && SURFACE_BUILD_SDK
#include "app_exports.h"
#endif
#include <kernel/vfs/tiku_vfs.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(SURFACE_BUILD_RECORD) && SURFACE_BUILD_ASSETS
/* The SHA-256 of assets.bin, written into the boot image after linking. */
extern const uint8_t __payload_digest[32];
#endif

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

#ifdef SURFACE_BUILD_RECORD
#if SURFACE_BUILD_SDK || SURFACE_BUILD_ASSETS
/** @brief Write the 32 bytes at @p bytes to @p out as 64 lowercase hex digits
 *         and a terminating NUL. */
static void build_hex(char out[65], const uint8_t *bytes)
{
    static const char digits[] = "0123456789abcdef";

    for (unsigned i = 0; i < 32u; ++i) {
        out[2 * i] = digits[bytes[i] >> 4];
        out[2 * i + 1] = digits[bytes[i] & 15u];
    }
    out[64] = 0;
}
#endif

/** @brief /surface/build: the record tools/build_identity.py made from the
 *         build's inputs, then the SDK fingerprint the module loader accepts
 *         and the SHA-256 of assets.bin; each of the two reads "none" in an
 *         image that holds none. */
static int build_read(char *buffer, size_t capacity)
{
    char sdk[65] = "none";
    char assets[65] = "none";

#if SURFACE_BUILD_SDK
    build_hex(sdk, tiku_surface_app_exports.fingerprint);
#endif
#if SURFACE_BUILD_ASSETS
    build_hex(assets, __payload_digest);
#endif
    return snprintf(buffer, capacity, SURFACE_BUILD_RECORD " sdk_abi=%s assets=%s\n",
                    sdk, assets);
}
#endif

/** @brief Copy current counters without dispatching or completing runtime work. */
static int status_read(char *buffer, size_t capacity)
{
    if (!surface_os_in_owner()) return TIKU_VFS_EACCES;
    surface_runtime_stats_t s;
    surface_runtime_stats(&s);
    return snprintf(buffer, capacity,
        "running=%lu stopping=%lu turns=%lu frames=%lu allocations=%lu "
        "live_bytes=%lu peak_bytes=%lu last_us=%lu max_us=%lu "
        "overruns=%lu failures=%lu app=%lu media_unavailable=%lu\n",
        (unsigned long)s.running, (unsigned long)s.stopping,
        (unsigned long)s.turns, (unsigned long)s.frames,
        (unsigned long)s.allocations, (unsigned long)s.live_bytes,
        (unsigned long)s.peak_bytes, (unsigned long)s.last_dispatch_us,
        (unsigned long)s.max_dispatch_us, (unsigned long)s.overruns,
        (unsigned long)s.allocation_failures, (unsigned long)s.foreground,
        (unsigned long)s.media_unavailable);
}

/** @brief Read currently unreserved PSRAM bytes from the firmware tier. */
static int free_read(char *buffer, size_t capacity)
{
    uint32_t bytes;
    if (!surface_os_in_owner()) return TIKU_VFS_EACCES;
    if (!surface_os_free_bytes(&bytes)) return TIKU_VFS_EIO;
    return snprintf(buffer, capacity, "%lu\n", (unsigned long)bytes);
}

/** @brief Report the selected display and completed handoffs without advancing it. */
static int display_read(char *buffer, size_t capacity)
{
    if (!surface_os_in_owner()) return TIKU_VFS_EACCES;
    surface_runtime_stats_t s;
    surface_runtime_stats(&s);
    return snprintf(buffer, capacity, "enabled=%lu completed=%lu errors=%lu\n",
        (unsigned long)SURFACE_LCD_ENABLE, (unsigned long)s.completed, (unsigned long)s.display_errors);
}

/** @brief Copy completed frame timing and identity without advancing rendering. */
static int timing_read(char *buffer, size_t capacity)
{
    surface_frame_stats_t s;
    if (!surface_os_in_owner()) return TIKU_VFS_EACCES;
    if (!surface_runtime_frame_stats(&s)) return TIKU_VFS_EIO;
    return snprintf(buffer, capacity,
        "frame_us=%lu max_frame_us=%lu frame_app=%lu frame_count=%lu pending=%lu "
        "request_us=%lu max_request_us=%lu requested=%lu presented_request=%lu\n",
        (unsigned long)s.frame_us, (unsigned long)s.max_frame_us,
        (unsigned long)s.foreground, (unsigned long)s.completed, (unsigned long)s.pending,
        (unsigned long)s.request_us, (unsigned long)s.max_request_us,
        (unsigned long)s.requested, (unsigned long)s.presented_request);
}

/** @brief Accept a decimal suffix up to limit, with no sign, spaces or trailing data. */
static int number(const char *text, size_t length, unsigned limit, unsigned *value)
{
    unsigned result = 0;
    if (!length) return 0;
    for (size_t i = 0; i < length; ++i) {
        if (text[i] < '0' || text[i] > '9') return 0;
        unsigned digit = (unsigned)(text[i] - '0');
        if (digit > limit || result > (limit - digit) / 10u) return 0;
        result = result * 10u + digit;
    }
    *value = result;
    return 1;
}

/** @brief Copy raw contact observations without polling the touch controller. */
static int input_read(char *buffer, size_t capacity)
{
    surface_input_stats_t s;
    if (!surface_os_in_owner()) return TIKU_VFS_EACCES;
    if (!surface_runtime_input_stats(&s)) return TIKU_VFS_EIO;
    return snprintf(buffer, capacity, "reports=%lu errors=%lu contacts=%lu id=%lu x=%lu y=%lu"
        " downs=%lu ups=%lu quick=%lu gap_ms=%lu\n",
        (unsigned long)s.reports, (unsigned long)s.errors, (unsigned long)s.contacts,
        (unsigned long)s.id, (unsigned long)s.x, (unsigned long)s.y,
        (unsigned long)s.downs, (unsigned long)s.ups, (unsigned long)s.quick,
        (unsigned long)s.gap_ms);
}
/** @brief Copy the touch path's last pointer events without polling the controller. */
static int touchlog_read(char *buffer, size_t capacity)
{
    if (!surface_os_in_owner()) return TIKU_VFS_EACCES;
    return surface_runtime_touch_log(buffer, capacity);
}
/** @brief Copy active calibration and its persistence state without storage I/O. */
static int calibration_read(char *buffer, size_t capacity)
{
    surface_touch_map_t m; unsigned state;
    if (!surface_os_in_owner()) return TIKU_VFS_EACCES;
    if (!surface_runtime_calibration(&m, &state)) return TIKU_VFS_EIO;
    return snprintf(buffer, capacity, "state=%u x_min=%u x_max=%u y_min=%u y_max=%u swap=%u invert_x=%u invert_y=%u\n",
        state, (unsigned)m.x_min, (unsigned)m.x_max, (unsigned)m.y_min, (unsigned)m.y_max,
        (unsigned)m.swap, (unsigned)m.invert_x, (unsigned)m.invert_y);
}
/** @brief Queue exactly seven comma-separated calibration fields for explicit persistence. */
static int calibration_write(const char *text, size_t length)
{
    if (!surface_os_in_owner()) return TIKU_VFS_EACCES;
    if (!text || !length || length > 29) return TIKU_VFS_EINVAL;
    unsigned values[7], at = 0;
    for (unsigned i = 0; i < 7; ++i) {
        unsigned start = at;
        while (at < length && text[at] != ',') ++at;
        if (!number(text + start, at - start, i < 4 ? 65535 : 1, &values[i])) return TIKU_VFS_EINVAL;
        if (i < 6) { if (at == length) return TIKU_VFS_EINVAL; ++at; }
        else if (at != length) return TIKU_VFS_EINVAL;
    }
    if (values[0] >= values[1] || values[2] >= values[3]) return TIKU_VFS_EINVAL;
    surface_touch_map_t m = {(uint16_t)values[0], (uint16_t)values[1], (uint16_t)values[2],
        (uint16_t)values[3], (uint8_t)values[4], (uint8_t)values[5], (uint8_t)values[6]};
    return surface_runtime_calibrate(&m) ? TIKU_VFS_OK : TIKU_VFS_EIO;
}

/** @brief Dispatch an exact command in the kernel owner; stop completion is deferred. */
static int control_write(const char *text, size_t length)
{
    unsigned value;
    if (!surface_os_in_owner()) return TIKU_VFS_EACCES;
    if (!text || !length) return TIKU_VFS_EINVAL;
#if SURFACE_FIXTURE_SOURCE
    /* fixture=arm:<package>, fixture=release:<tag> or fixture=off; the source
     * bounds the package ID and the tag, so an ID of 63 bytes fits. */
    if (length > 8 && !memcmp(text, "fixture=", 8))
        return surface_fixture_control(text + 8, length - 8);
#endif
    if (length > 64) return TIKU_VFS_EINVAL;
    if (length == 5 && !memcmp(text, "start", 5))
        return tiku_application_start() ? TIKU_VFS_OK : TIKU_VFS_EIO;
    if (length == 4 && !memcmp(text, "stop", 4)) {
        tiku_application_stop();
        return TIKU_VFS_OK;
    }
    if (length > 7 && !memcmp(text, "launch=", 7)) {
        if (number(text + 7, length - 7, 3, &value))
            return surface_runtime_launch(value) ? TIKU_VFS_OK : TIKU_VFS_EIO;
#if SURFACE_NATIVE_DESKTOP
        return surface_ui_write_launch(text + 7, length - 7) == SURFACE_UI_OK
                   ? TIKU_VFS_OK
                   : TIKU_VFS_EINVAL;
#else
        return TIKU_VFS_EINVAL;
#endif
    }
#if SURFACE_NATIVE_DESKTOP
    if (length > 5 && !memcmp(text, "exit=", 5)) {
        struct tiku_process *process = NULL;
        if (length == 13 && !memcmp(text + 5, "terminal", 8)) process = &terminal_process;
#if !defined(TIKU_BOARD_EK_RA8P1) && !defined(TIKU_P4X_PSRAM_BOOT)
        if (length == 10 && !memcmp(text + 5, "basic", 5)) process = &draw_program_process;
        if (length == 9 && !memcmp(text + 5, "demo", 4)) process = &gui_demo_process;
#endif
        if (!process || !tiku_process_is_running(process)) return TIKU_VFS_EINVAL;
        tiku_process_exit(process);
        return TIKU_VFS_OK;
    }
    if (length > 5 && !memcmp(text, "line=", 5)) {
        char keys[60];
        memcpy(keys, text + 5, length - 5);
        keys[length - 5] = '\r';
        return surface_runtime_keys(keys, length - 4) ? TIKU_VFS_OK : TIKU_VFS_EIO;
    }
    if (length > 5 && !memcmp(text, "type=", 5))
        return surface_runtime_keys(text + 5, length - 5) ? TIKU_VFS_OK : TIKU_VFS_EIO;
    if (length == 10 && !memcmp(text, "key=return", 10))
        return surface_runtime_keys("\r", 1) ? TIKU_VFS_OK : TIKU_VFS_EIO;
    if (length == 13 && !memcmp(text, "key=interrupt", 13))
        return surface_runtime_keys("\003", 1) ? TIKU_VFS_OK : TIKU_VFS_EIO;
    if (length == 9 && !memcmp(text, "reconnect", 9)) {
        surface_program_reconnect();
        return TIKU_VFS_OK;
    }
#if !defined(TIKU_BOARD_EK_RA8P1) && !defined(TIKU_P4X_PSRAM_BOOT)
    if (length == 12 && !memcmp(text, "basic-window", 12))
        return surface_basic_window_start() == 0 ? TIKU_VFS_OK : TIKU_VFS_EIO;
    if (length == 11 && !memcmp(text, "basic-close", 11)) {
        surface_basic_window_stop();
        return TIKU_VFS_OK;
    }
#endif
    if (length == 7 && !memcmp(text, "capture", 7))
        return surface_runtime_capture() ? TIKU_VFS_OK : TIKU_VFS_EIO;
    if (length > 5 && !memcmp(text, "hash=", 5))
        return surface_runtime_hash(text + 5, length - 5) ? TIKU_VFS_OK : TIKU_VFS_EIO;
    if (length == 6 && !memcmp(text, "report", 6))
        return surface_runtime_report() ? TIKU_VFS_OK : TIKU_VFS_EIO;
    if (length == 6 && !memcmp(text, "stacks", 6))
        return surface_runtime_stacks() ? TIKU_VFS_OK : TIKU_VFS_EIO;
    if (length == 7 && !memcmp(text, "samples", 7))
        return surface_runtime_samples() ? TIKU_VFS_OK : TIKU_VFS_EIO;
    if (length == 4 && !memcmp(text, "heap", 4))
        return surface_runtime_heap_report() ? TIKU_VFS_OK : TIKU_VFS_EIO;
    /* finger=X,Y and lift: a finger placed and lifted through the touch path. */
    if (length == 4 && !memcmp(text, "lift", 4))
        return surface_runtime_inject('l', 0, 0) ? TIKU_VFS_OK : TIKU_VFS_EINVAL;
    /* down=X,Y move=X,Y up=X,Y tap=X,Y dtap=X,Y: pointer events as touch
     * posts them; dtap is two taps at once. */
    {
        const char *eq = memchr(text, '=', length), *comma;
        unsigned x, y;

        if (eq != NULL && (comma = memchr(eq, ',', length - (size_t)(eq - text))) != NULL &&
            number(eq + 1, (size_t)(comma - eq - 1), 65535u, &x) &&
            number(comma + 1, length - (size_t)(comma + 1 - text), 65535u, &y)) {
            size_t key = (size_t)(eq - text);

            if ((key == 4 && !memcmp(text, "down", 4)) || (key == 4 && !memcmp(text, "move", 4)) ||
                (key == 2 && !memcmp(text, "up", 2)) || (key == 3 && !memcmp(text, "tap", 3)))
                return surface_runtime_inject(text[0], x, y) ? TIKU_VFS_OK : TIKU_VFS_EINVAL;
            if (key == 4 && !memcmp(text, "dtap", 4))
                return surface_runtime_inject('D', x, y) ? TIKU_VFS_OK : TIKU_VFS_EINVAL;
            /* target=X,Y: the touch mark alone, as a point to aim a finger at. */
            if (key == 6 && !memcmp(text, "target", 6))
                return surface_runtime_inject('k', x, y) ? TIKU_VFS_OK : TIKU_VFS_EINVAL;
            if (key == 6 && !memcmp(text, "finger", 6))
                return surface_runtime_inject('f', x, y) ? TIKU_VFS_OK : TIKU_VFS_EINVAL;
        }
    }
    /* drag=X0,Y0,X1,Y1: down, eight moves along the line, up. */
    if (length > 5 && !memcmp(text, "drag=", 5)) {
        unsigned v[4];
        size_t at = 5;

        for (unsigned k = 0; k < 4; k++) {
            size_t end = at;

            while (end < length && text[end] != ',') end++;
            if (!number(text + at, end - at, 65535u, &v[k])) return TIKU_VFS_EINVAL;
            at = end + 1;
        }
        return surface_runtime_drag(v[0], v[1], v[2], v[3]) ? TIKU_VFS_OK : TIKU_VFS_EINVAL;
    }
    /* replay=X0,Y0,X1,Y1,STEPS,PERIOD_MS: moves along the line, one a period.
     * pinch=X,Y,FROM,TO,STEPS,PERIOD_MS: two fingers whose distance changes. */
    if ((length > 7 && !memcmp(text, "replay=", 7)) || (length > 6 && !memcmp(text, "pinch=", 6))) {
        int pinch = text[0] == 'p';
        unsigned v[6];
        size_t at = pinch ? 6 : 7;
        int started;

        for (unsigned k = 0; k < 6; k++) {
            size_t end = at;

            while (end < length && text[end] != ',') end++;
            if ((k < 5) != (end < length) || !number(text + at, end - at, 65535u, &v[k]))
                return TIKU_VFS_EINVAL;
            at = end + 1;
        }
        started = pinch ? surface_runtime_pinch(v[0], v[1], v[2], v[3], v[4], v[5])
                        : surface_runtime_replay(v[0], v[1], v[2], v[3], v[4], v[5]);
        return started > 0 ? TIKU_VFS_OK : started < 0 ? TIKU_VFS_EBUSY : TIKU_VFS_EINVAL;
    }
    /* trace=arm and trace=off: record replayed moves for /surface/trace, or stop. */
    if (length == 9 && !memcmp(text, "trace=arm", 9))
        return surface_runtime_trace(1) ? TIKU_VFS_OK : TIKU_VFS_EBUSY;
    if (length == 9 && !memcmp(text, "trace=off", 9))
        return surface_runtime_trace(0) ? TIKU_VFS_OK : TIKU_VFS_EIO;
    /* capture=hold, capture=row:N and capture=off: hold the front buffer for
     * /surface/capture, choose the row its next page starts at, or release. */
    if (length == 12 && !memcmp(text, "capture=hold", 12))
        return surface_runtime_capture_hold(1) ? TIKU_VFS_OK : TIKU_VFS_EBUSY;
    if (length == 11 && !memcmp(text, "capture=off", 11))
        return surface_runtime_capture_hold(0) ? TIKU_VFS_OK : TIKU_VFS_EIO;
    if (length > 12 && !memcmp(text, "capture=row:", 12)) {
        unsigned row;

        if (!number(text + 12, length - 12, 65535u, &row)) return TIKU_VFS_EINVAL;
        return surface_runtime_capture_seek(row) ? TIKU_VFS_OK : TIKU_VFS_EINVAL;
    }
#endif
    if (length > 5 && !memcmp(text, "fail=", 5) &&
        number(text + 5, length - 5, 32, &value)) {
        surface_runtime_fail_at(value);
        return TIKU_VFS_OK;
    }
    return TIKU_VFS_EINVAL;
}

static const tiku_vfs_desc_t desc_str =
    TIKU_VFS_DESC(TIKU_VFS_T_STR, TIKU_VFS_U_NONE, TIKU_VFS_FRESH_CACHED,
                  TIKU_VFS_E_FREE);
static const tiku_vfs_desc_t desc_bytes =
    TIKU_VFS_DESC(TIKU_VFS_T_U32, TIKU_VFS_U_BYTES, TIKU_VFS_FRESH_CACHED,
                  TIKU_VFS_E_FREE);

#if SURFACE_NATIVE_DESKTOP
static const tiku_vfs_desc_t desc_count =
    TIKU_VFS_DESC(TIKU_VFS_T_U32, TIKU_VFS_U_COUNT, TIKU_VFS_FRESH_CACHED,
                  TIKU_VFS_E_FREE);
static const tiku_vfs_desc_t desc_id =
    TIKU_VFS_DESC(TIKU_VFS_T_U32, TIKU_VFS_U_NONE, TIKU_VFS_FRESH_CACHED,
                  TIKU_VFS_E_FREE);
static const tiku_vfs_desc_t desc_bool =
    TIKU_VFS_DESC(TIKU_VFS_T_BOOL, TIKU_VFS_U_BOOL, TIKU_VFS_FRESH_CACHED,
                  TIKU_VFS_E_FREE);
static const tiku_vfs_desc_t desc_temp_c =
    TIKU_VFS_DESC_R(TIKU_VFS_T_I32, TIKU_VFS_U_CELSIUS, TIKU_VFS_FRESH_CACHED,
                    TIKU_VFS_E_FREE, -60, 60);
static const tiku_vfs_desc_t desc_pct =
    TIKU_VFS_DESC_R(TIKU_VFS_T_U32, TIKU_VFS_U_PERCENT, TIKU_VFS_FRESH_CACHED,
                    TIKU_VFS_E_FREE, 0, 100);
static const tiku_vfs_desc_t desc_wind =
    TIKU_VFS_DESC_R(TIKU_VFS_T_U32, TIKU_VFS_U_NONE, TIKU_VFS_FRESH_CACHED,
                    TIKU_VFS_E_FREE, 0, 300);

/** @brief Map a desktop UI VFS status code onto its kernel VFS status. */
static int map_ui_rc(int rc)
{
    if (rc >= 0) return rc;
    switch (rc) {
    case SURFACE_UI_ENOENT: return TIKU_VFS_ENOENT;
    case SURFACE_UI_EACCES: return TIKU_VFS_EACCES;
    case SURFACE_UI_EINVAL: return TIKU_VFS_EINVAL;
    case SURFACE_UI_EBUSY:  return TIKU_VFS_EBUSY;
    default:                return TIKU_VFS_EIO;
    }
}

/** @brief Owner-checked wrapper for desktop UI VFS read handlers. */
static int ui_read(int (*fn)(char *, size_t), char *buf, size_t cap)
{
    if (!surface_os_in_owner()) return TIKU_VFS_EACCES;
    return map_ui_rc(fn(buf, cap));
}

/** @brief Owner-checked wrapper for a desktop UI VFS read from an offset. */
static int ui_read_at(int (*fn)(uint32_t, char *, size_t, uint32_t *),
                      uint32_t offset, char *buf, size_t max, uint32_t *total)
{
    if (!surface_os_in_owner()) return TIKU_VFS_EACCES;
    return map_ui_rc(fn(offset, buf, max, total));
}

/** @brief Owner-checked wrapper for desktop UI VFS write handlers. */
static int ui_write(int (*fn)(const char *, size_t), const char *buf, size_t len)
{
    if (!surface_os_in_owner()) return TIKU_VFS_EACCES;
    return map_ui_rc(fn(buf, len));
}

static uint8_t tz_vfs_ready;

#if SURFACE_NET_PREFS
static int tz_persist_save_cb(const char *id, size_t len)
{
    tiku_tfs_t *fs = tiku_vfs_tree_data_store();
    return (fs != NULL &&
            tiku_tfs_write(fs, "tikusurface-tz-v1", id, len) == TFS_OK) ? 0 : -1;
}

static int tz_persist_load_cb(char *out, size_t cap)
{
    tiku_tfs_t *fs = tiku_vfs_tree_data_store();
    size_t got = 0u;
    if (fs == NULL || cap < 2u ||
        tiku_tfs_read(fs, "tikusurface-tz-v1", out, cap - 1u, &got) != TFS_OK) {
        return -1;
    }
    out[got] = '\0';
    return 0;
}
#endif

static void tz_vfs_notify_cb(void)
{
    const tiku_vfs_node_t *n = tiku_vfs_resolve("/surface/settings/timezone");
    if (n != NULL) tiku_vfs_notify(n);
}

void surface_tz_vfs_ensure_init(void)
{
    if (tz_vfs_ready && surface_tz_is_inited()) return;
    static const surface_tz_hooks_t hooks = {
#if SURFACE_NET_PREFS
        .persist_save = tz_persist_save_cb,
        .persist_load = tz_persist_load_cb,
#endif
        .notify_vfs   = tz_vfs_notify_cb
    };
    surface_tz_init(&hooks);
    tz_vfs_ready = 1u;
}

static int tz_vfs_read(char *buf, size_t cap)
{
    if (!surface_os_in_owner()) return TIKU_VFS_EACCES;
    surface_tz_vfs_ensure_init();
    return snprintf(buf, cap, "%s\n", surface_tz_current()->id);
}

static int tz_vfs_write(const char *buf, size_t len)
{
    char tmp[48];
    if (!surface_os_in_owner()) return TIKU_VFS_EACCES;
    surface_tz_vfs_ensure_init();
    if (buf == NULL || len == 0u || len >= sizeof tmp) return TIKU_VFS_EINVAL;
    memcpy(tmp, buf, len);
    tmp[len] = '\0';
    return surface_tz_set(tmp) == 0 ? TIKU_VFS_OK : TIKU_VFS_EINVAL;
}

static const tiku_vfs_node_t settings_children[] = {
    {.name = "timezone", .type = TIKU_VFS_FILE, .read = tz_vfs_read,
     .write = tz_vfs_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS}
};

#if SURFACE_NET_PREFS
static uint8_t sync_ready;
static uint8_t sync_prod_override; /* 0 = auto, else surface_sync_source_t */

static void sync_vfs_notify_cb(const char *path)
{
    const tiku_vfs_node_t *n = tiku_vfs_resolve(path);
    if (n != NULL) {
        tiku_vfs_notify(n);
    }
}

static uint32_t sync_now_epoch_cb(void)
{
#if defined(TIKU_P4X_RTC_ENABLE) && TIKU_P4X_RTC_ENABLE
    return tiku_rtc_get_seconds();
#elif defined(TIKU_BOARD_EK_RA8P1)
    return tiku_rtc_get_seconds();
#else
    return 0u;
#endif
}

static uint32_t sync_now_mono_cb(void)
{
    return (uint32_t)tiku_clock_seconds();
}

static int sync_persist_save_cb(const uint8_t *buf, size_t len)
{
    tiku_tfs_t *fs = tiku_vfs_tree_data_store();
    return (fs != NULL &&
            tiku_tfs_write(fs, "tikusurface-sync-v1", buf, len) == TFS_OK) ? 0 : -1;
}

static int sync_persist_load_cb(uint8_t *buf, size_t cap, size_t *out_len)
{
    tiku_tfs_t *fs = tiku_vfs_tree_data_store();
    size_t got = 0u;
    if (fs == NULL ||
        tiku_tfs_read(fs, "tikusurface-sync-v1", buf, cap, &got) != TFS_OK) {
        return -1;
    }
    if (out_len != NULL) *out_len = got;
    return 0;
}

static int sync_apply_weather_cb(const surface_weather_snapshot_t *snap)
{
    char num[16];
    uint8_t prev = sync_prod_override;
    int rc = 0;

    sync_prod_override = SURFACE_SYNC_SRC_INTERNET;
    if (snap->city[0] && surface_ui_write_weather_city(snap->city, strlen(snap->city)) < 0) rc = -1;
    snprintf(num, sizeof num, "%d", snap->temp_c);
    if (rc == 0 && surface_ui_write_weather_temp(num, strlen(num)) < 0) rc = -1;
    snprintf(num, sizeof num, "%d", snap->feels_c);
    if (rc == 0 && surface_ui_write_weather_feels(num, strlen(num)) < 0) rc = -1;
    snprintf(num, sizeof num, "%d", snap->high_c);
    if (rc == 0 && surface_ui_write_weather_high(num, strlen(num)) < 0) rc = -1;
    snprintf(num, sizeof num, "%d", snap->low_c);
    if (rc == 0 && surface_ui_write_weather_low(num, strlen(num)) < 0) rc = -1;
    if (rc == 0 && snap->condition[0] &&
        surface_ui_write_weather_condition(snap->condition, strlen(snap->condition)) < 0) rc = -1;
    snprintf(num, sizeof num, "%d", snap->humidity);
    if (rc == 0 && surface_ui_write_weather_humidity(num, strlen(num)) < 0) rc = -1;
    snprintf(num, sizeof num, "%d", snap->wind_kmh);
    if (rc == 0 && surface_ui_write_weather_wind(num, strlen(num)) < 0) rc = -1;
    if (rc == 0 && snap->updated[0] &&
        surface_ui_write_weather_updated(snap->updated, strlen(snap->updated)) < 0) rc = -1;
    if (rc == 0 && snap->forecast[0] &&
        surface_ui_write_weather_forecast(snap->forecast, strlen(snap->forecast)) < 0) rc = -1;
    if (rc == 0 && snap->hourly[0] &&
        surface_ui_write_weather_hourly(snap->hourly, strlen(snap->hourly)) < 0) rc = -1;
    sync_prod_override = prev;
    return rc;
}

static int sync_apply_stocks_cb(const surface_stocks_snapshot_t *snap)
{
    uint8_t prev = sync_prod_override;
    int rc = 0;

    sync_prod_override = SURFACE_SYNC_SRC_INTERNET;
    if (snap->title[0] &&
        surface_ui_write_stocks_title(snap->title, strlen(snap->title)) < 0) rc = -1;
    if (rc == 0 && snap->status[0] &&
        surface_ui_write_stocks_status(snap->status, strlen(snap->status)) < 0) rc = -1;
    if (rc == 0 && snap->indices[0] &&
        surface_ui_write_stocks_indices(snap->indices, strlen(snap->indices)) < 0) rc = -1;
    if (rc == 0 && snap->watchlist[0] &&
        surface_ui_write_stocks_watchlist(snap->watchlist, strlen(snap->watchlist)) < 0) rc = -1;
    sync_prod_override = prev;
    return rc;
}

#if !SURFACE_EXTERNAL_WIDGETS
static int sync_apply_dengue_cb(const surface_dengue_snapshot_t *snap)
{
    uint8_t prev = sync_prod_override;
    int rc;

    sync_prod_override = SURFACE_SYNC_SRC_INTERNET;
    rc = (surface_ui_apply_dengue_snapshot(snap) == SURFACE_UI_OK) ? 0 : -1;
    sync_prod_override = prev;
    return rc;
}
#endif

static void sync_ensure_init(void)
{
    if (sync_ready) return;
    static const surface_sync_hooks_t hooks = {
        .notify_vfs    = sync_vfs_notify_cb,
        .apply_weather = sync_apply_weather_cb,
        .apply_stocks  = sync_apply_stocks_cb,
#if !SURFACE_EXTERNAL_WIDGETS
        .apply_dengue  = sync_apply_dengue_cb,
#endif
        .persist_save  = sync_persist_save_cb,
        .persist_load  = sync_persist_load_cb,
        .now_epoch     = sync_now_epoch_cb,
        .now_mono_s    = sync_now_mono_cb
    };
    surface_sync_init(&hooks);
    sync_ready = 1u;
}

static uint8_t wifi_store_ready;

static int wifi_store_save_cb(const uint8_t *buf, size_t len)
{
    tiku_tfs_t *fs = tiku_vfs_tree_data_store();
    return (fs != NULL &&
            tiku_tfs_write(fs, "tikusurface-wifi-v1", buf, len) == TFS_OK) ? 0 : -1;
}

static int wifi_store_load_cb(uint8_t *buf, size_t cap, size_t *out_len)
{
    tiku_tfs_t *fs = tiku_vfs_tree_data_store();
    size_t got = 0u;
    if (fs == NULL ||
        tiku_tfs_read(fs, "tikusurface-wifi-v1", buf, cap, &got) != TFS_OK) {
        return -1;
    }
    if (out_len != NULL) *out_len = got;
    return 0;
}

static int wifi_store_dev_id_cb(uint8_t *out, size_t len)
{
    static const char tag[] = "TSW1-P4X";
    uint8_t uid[8];
    uint8_t n;

    memset(out, 0, len);
    memset(uid, 0, sizeof uid);
    n = tiku_common_unique_id(uid, (uint8_t)sizeof uid);
    if (n > len) n = (uint8_t)len;
    memcpy(out, uid, n);
    if (len > n) {
        size_t rem = len - n;
        size_t tlen = sizeof tag - 1u;
        if (rem > tlen) rem = tlen;
        memcpy(out + n, tag, rem);
    }
    return 0;
}

static int wifi_store_rand_cb(uint8_t *out, size_t len)
{
    if (tiku_trng_arch_read_bytes(out, len) == TIKU_TRNG_OK) return 0;
    uint32_t t = (uint32_t)tiku_clock_time();
    for (size_t i = 0u; i < len; i++) {
        out[i] = (uint8_t)((t >> ((i & 3u) * 8u)) ^ (i * 0x5du));
    }
    return 0;
}

static void wifi_store_ensure_init(void)
{
    if (wifi_store_ready) return;
    static const surface_wifi_store_hooks_t hooks = {
        .persist_save = wifi_store_save_cb,
        .persist_load = wifi_store_load_cb,
        .device_id    = wifi_store_dev_id_cb,
        .random_bytes = wifi_store_rand_cb
    };
    surface_wifi_store_init(&hooks);
    wifi_store_ready = 1u;
}

static uint8_t wifi_store_auth_to_drv(uint8_t auth)
{
    if (auth == SURFACE_WIFI_AUTH_OPEN) return TIKU_WIRELESS_AUTH_OPEN;
    if (auth == SURFACE_WIFI_AUTH_WPA3) return TIKU_WIRELESS_AUTH_WPA3_SAE;
    return TIKU_WIRELESS_AUTH_WPA2_PSK;
}

static int net_saved_wifi_read(char *buf, size_t cap)
{
    if (!surface_os_in_owner()) return TIKU_VFS_EACCES;
    wifi_store_ensure_init();
    return surface_wifi_store_list(buf, cap);
}

static int net_stage_wifi_write(const char *buf, size_t len)
{
    char tmp[128];
    char *t1, *t2;
    uint8_t auth = SURFACE_WIFI_AUTH_WPA2;
    int rc;

    if (!surface_os_in_owner()) return TIKU_VFS_EACCES;
    wifi_store_ensure_init();
    if (buf == NULL || len == 0u || len >= sizeof tmp) return TIKU_VFS_EINVAL;
    memcpy(tmp, buf, len);
    tmp[len] = '\0';
    while (len > 0u && (tmp[len - 1u] == '\n' || tmp[len - 1u] == '\r')) {
        tmp[--len] = '\0';
    }
    if (len == 0u || strcmp(tmp, "clear") == 0) {
        surface_wifi_store_clear_staged();
        return TIKU_VFS_OK;
    }
    t1 = strchr(tmp, '\t');
    t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
    if (t1 == NULL || t2 == NULL) {
        surface_wifi_store_wipe(tmp, sizeof tmp);
        return TIKU_VFS_EINVAL;
    }
    *t1 = '\0';
    *t2 = '\0';
    rc = (surface_wifi_auth_parse(t1 + 1, &auth) == 0 &&
          surface_wifi_store_stage(tmp, auth, t2 + 1) == 0)
             ? TIKU_VFS_OK : TIKU_VFS_EINVAL;
    surface_wifi_store_wipe(tmp, sizeof tmp);
    return rc;
}

static int net_forget_wifi_write(const char *buf, size_t len)
{
    char ssid[SURFACE_WIFI_SSID_MAX + 1u];

    if (!surface_os_in_owner()) return TIKU_VFS_EACCES;
    wifi_store_ensure_init();
    if (buf == NULL || len == 0u) return TIKU_VFS_EINVAL;
    while (len > 0u && (buf[len - 1u] == '\n' || buf[len - 1u] == '\r')) len--;
    if (len == 0u || len >= sizeof ssid) return TIKU_VFS_EINVAL;
    memcpy(ssid, buf, len);
    ssid[len] = '\0';
    return surface_wifi_store_forget(ssid) == 0 ? TIKU_VFS_OK : TIKU_VFS_EIO;
}

static int net_connect_saved_write(const char *buf, size_t len)
{
    char ssid[SURFACE_WIFI_SSID_MAX + 1u];
    surface_wifi_profile_t prof;
    int rc;

    if (!surface_os_in_owner()) return TIKU_VFS_EACCES;
    wifi_store_ensure_init();
    if (buf == NULL || len == 0u) return TIKU_VFS_EINVAL;
    while (len > 0u && (buf[len - 1u] == '\n' || buf[len - 1u] == '\r')) len--;
    if (len == 0u || len >= sizeof ssid) return TIKU_VFS_EINVAL;
    memcpy(ssid, buf, len);
    ssid[len] = '\0';
    if (surface_wifi_store_lookup(ssid, &prof) != 0) {
        return TIKU_VFS_ENOENT;
    }
    /* Promote to MRU once connected; wipe stack copy immediately after connect. */
    (void)surface_wifi_store_stage(prof.ssid, prof.auth, prof.psk);
    rc = tiku_net_mgr_wifi_connect(prof.ssid, prof.psk,
                                   wifi_store_auth_to_drv(prof.auth));
    surface_wifi_store_wipe(&prof, sizeof prof);
    if (rc != TIKU_VFS_OK) {
        surface_wifi_store_clear_staged();
    }
    return rc;
}

static const tiku_vfs_node_t surface_net_children[] = {
    {.name = "saved_wifi", .type = TIKU_VFS_FILE, .read = net_saved_wifi_read,
     .desc = &desc_str},
    {.name = "stage_wifi", .type = TIKU_VFS_FILE, .write = net_stage_wifi_write,
     .desc = &desc_str, .req_cap = (tiku_vfs_cap_t)(TIKU_VFS_CAP_NET | TIKU_VFS_CAP_FS)},
    {.name = "forget_wifi", .type = TIKU_VFS_FILE, .write = net_forget_wifi_write,
     .desc = &desc_str, .req_cap = (tiku_vfs_cap_t)(TIKU_VFS_CAP_NET | TIKU_VFS_CAP_FS)},
    {.name = "connect_saved", .type = TIKU_VFS_FILE, .write = net_connect_saved_write,
     .desc = &desc_str, .req_cap = (tiku_vfs_cap_t)(TIKU_VFS_CAP_NET | TIKU_VFS_CAP_FS)}
};

void surface_sync_vfs_ensure_init(void)
{
    surface_tz_vfs_ensure_init();
    wifi_store_ensure_init();
    sync_ensure_init();
}

static surface_sync_source_t current_write_producer(void)
{
    if (sync_prod_override != 0u) {
        return (surface_sync_source_t)sync_prod_override;
    }
#if TIKU_MCP_ENABLE
    {
        const char *actor = tiku_mcp_actor();
        if (actor != NULL && strcmp(actor, "board") != 0) {
            return SURFACE_SYNC_SRC_AGENT;
        }
    }
#endif
    return SURFACE_SYNC_SRC_MANUAL;
}

/** @brief Producer-gated wrapper for Weather and Stocks data writes. */
static int ui_feed_write(surface_sync_feed_t feed,
                         int (*fn)(const char *, size_t),
                         const char *buf, size_t len)
{
    surface_sync_source_t prod;
    int rc;

    if (!surface_os_in_owner()) return TIKU_VFS_EACCES;
    sync_ensure_init();
    prod = current_write_producer();
    if (!surface_sync_allow_producer(feed, prod)) {
        return TIKU_VFS_EACCES;
    }
    rc = map_ui_rc(fn(buf, len));
    if (rc >= 0 && prod != SURFACE_SYNC_SRC_INTERNET) {
        surface_sync_note_direct_write(feed, prod);
    }
    return rc;
}

static int sync_mode_read(char *b, size_t c)
{
    surface_sync_config_t cfg;
    if (!surface_os_in_owner()) return TIKU_VFS_EACCES;
    sync_ensure_init();
    surface_sync_get_config(&cfg);
    return snprintf(b, c, "%s\n", surface_sync_source_name(cfg.global_mode));
}

static int sync_mode_write(const char *b, size_t l)
{
    uint8_t m = 0u;
    if (!surface_os_in_owner()) return TIKU_VFS_EACCES;
    sync_ensure_init();
    if (surface_sync_parse_global_mode(b, l, &m) != SURFACE_SYNC_OK) return TIKU_VFS_EINVAL;
    return surface_sync_set_global_mode(m) == SURFACE_SYNC_OK ? TIKU_VFS_OK : TIKU_VFS_EINVAL;
}

static int sync_interval_read(char *b, size_t c)
{
    surface_sync_config_t cfg;
    if (!surface_os_in_owner()) return TIKU_VFS_EACCES;
    sync_ensure_init();
    surface_sync_get_config(&cfg);
    return snprintf(b, c, "%lu\n", (unsigned long)cfg.interval_sec);
}

static int sync_interval_write(const char *b, size_t l)
{
    unsigned v = 0u;
    size_t n = l;
    while (n > 0u && (b[n - 1u] == '\n' || b[n - 1u] == '\r' || b[n - 1u] == ' ')) n--;
    if (!surface_os_in_owner()) return TIKU_VFS_EACCES;
    sync_ensure_init();
    if (!number(b, n, SURFACE_SYNC_INTERVAL_MAX, &v)) return TIKU_VFS_EINVAL;
    return surface_sync_set_interval((uint32_t)v) == SURFACE_SYNC_OK ? TIKU_VFS_OK : TIKU_VFS_EINVAL;
}

static int sync_rev_read(char *b, size_t c)
{
    if (!surface_os_in_owner()) return TIKU_VFS_EACCES;
    sync_ensure_init();
    return snprintf(b, c, "%lu\n", (unsigned long)surface_sync_config_rev());
}

static int sync_refresh_write(const char *b, size_t l)
{
    size_t n = l;
    while (n > 0u && (b[n - 1u] == '\n' || b[n - 1u] == '\r' || b[n - 1u] == ' ')) n--;
    if (!surface_os_in_owner()) return TIKU_VFS_EACCES;
    sync_ensure_init();
    if (n == 7u && memcmp(b, "weather", 7u) == 0) {
        int rc = surface_sync_request_refresh(SURFACE_SYNC_FEED_WEATHER);
        return rc == SURFACE_SYNC_OK ? TIKU_VFS_OK :
               rc == SURFACE_SYNC_EBUSY ? TIKU_VFS_EBUSY : TIKU_VFS_EACCES;
    }
    if (n == 6u && memcmp(b, "stocks", 6u) == 0) {
        int rc = surface_sync_request_refresh(SURFACE_SYNC_FEED_STOCKS);
        return rc == SURFACE_SYNC_OK ? TIKU_VFS_OK :
               rc == SURFACE_SYNC_EBUSY ? TIKU_VFS_EBUSY : TIKU_VFS_EACCES;
    }
#if !SURFACE_EXTERNAL_WIDGETS
    if (n == 6u && memcmp(b, "dengue", 6u) == 0) {
        int rc = surface_sync_request_refresh(SURFACE_SYNC_FEED_DENGUE);
        return rc == SURFACE_SYNC_OK ? TIKU_VFS_OK :
               rc == SURFACE_SYNC_EBUSY ? TIKU_VFS_EBUSY : TIKU_VFS_EACCES;
    }
#endif
    if (n == 3u && memcmp(b, "all", 3u) == 0) {
        int r1 = surface_sync_request_refresh(SURFACE_SYNC_FEED_WEATHER);
        int r2 = surface_sync_request_refresh(SURFACE_SYNC_FEED_STOCKS);
#if SURFACE_NET_PREFS
        (void)surface_ui_write_news_reload("1", 1u);
#endif
#if !SURFACE_EXTERNAL_WIDGETS
        int r3 = surface_sync_request_refresh(SURFACE_SYNC_FEED_DENGUE);
        return (r1 == SURFACE_SYNC_OK || r2 == SURFACE_SYNC_OK ||
                r3 == SURFACE_SYNC_OK) ? TIKU_VFS_OK : TIKU_VFS_EACCES;
#else
        return (r1 == SURFACE_SYNC_OK || r2 == SURFACE_SYNC_OK)
                   ? TIKU_VFS_OK : TIKU_VFS_EACCES;
#endif
    }
    return TIKU_VFS_EINVAL;
}

static int sync_feed_mode_read(surface_sync_feed_t f, char *b, size_t c)
{
    surface_sync_feed_status_t st;
    if (!surface_os_in_owner()) return TIKU_VFS_EACCES;
    sync_ensure_init();
    surface_sync_get_feed_status(f, &st);
    return snprintf(b, c, "%s\n", surface_sync_feed_mode_name(st.mode));
}

static int sync_feed_mode_write(surface_sync_feed_t f, const char *b, size_t l)
{
    uint8_t m = 0u;
    if (!surface_os_in_owner()) return TIKU_VFS_EACCES;
    sync_ensure_init();
    if (surface_sync_parse_feed_mode(b, l, &m) != SURFACE_SYNC_OK) return TIKU_VFS_EINVAL;
    return surface_sync_set_feed_mode(f, m) == SURFACE_SYNC_OK ? TIKU_VFS_OK : TIKU_VFS_EINVAL;
}

static int sync_feed_eff_read(surface_sync_feed_t f, char *b, size_t c)
{
    if (!surface_os_in_owner()) return TIKU_VFS_EACCES;
    sync_ensure_init();
    return snprintf(b, c, "%s\n", surface_sync_source_name(surface_sync_effective_mode(f)));
}

static int sync_feed_seq_read(surface_sync_feed_t f, char *b, size_t c)
{
    surface_sync_feed_status_t st;
    if (!surface_os_in_owner()) return TIKU_VFS_EACCES;
    sync_ensure_init();
    surface_sync_get_feed_status(f, &st);
    return snprintf(b, c, "%lu\n", (unsigned long)st.seq);
}

static int sync_feed_state_read(surface_sync_feed_t f, char *b, size_t c)
{
    surface_sync_feed_status_t st;
    if (!surface_os_in_owner()) return TIKU_VFS_EACCES;
    sync_ensure_init();
    surface_sync_get_feed_status(f, &st);
    return snprintf(b, c, "%s\n", surface_sync_state_name(st.state));
}

static int sync_feed_src_read(surface_sync_feed_t f, char *b, size_t c)
{
    surface_sync_feed_status_t st;
    if (!surface_os_in_owner()) return TIKU_VFS_EACCES;
    sync_ensure_init();
    surface_sync_get_feed_status(f, &st);
    return snprintf(b, c, "%s\n", surface_sync_source_name(st.last_source));
}

static int sync_feed_succ_read(surface_sync_feed_t f, char *b, size_t c)
{
    surface_sync_feed_status_t st;
    if (!surface_os_in_owner()) return TIKU_VFS_EACCES;
    sync_ensure_init();
    surface_sync_get_feed_status(f, &st);
    return snprintf(b, c, "%lu\n", (unsigned long)st.last_success_epoch);
}

static int sync_feed_age_read(surface_sync_feed_t f, char *b, size_t c)
{
    if (!surface_os_in_owner()) return TIKU_VFS_EACCES;
    sync_ensure_init();
    return snprintf(b, c, "%lu\n",
                    (unsigned long)surface_sync_feed_age_sec(f, sync_now_mono_cb()));
}

static int sync_feed_err_read(surface_sync_feed_t f, char *b, size_t c)
{
    surface_sync_feed_status_t st;
    if (!surface_os_in_owner()) return TIKU_VFS_EACCES;
    sync_ensure_init();
    surface_sync_get_feed_status(f, &st);
    return snprintf(b, c, "%s\n", st.last_error);
}

static int sync_w_mode_read(char *b, size_t c) { return sync_feed_mode_read(SURFACE_SYNC_FEED_WEATHER, b, c); }
static int sync_w_mode_write(const char *b, size_t l) { return sync_feed_mode_write(SURFACE_SYNC_FEED_WEATHER, b, l); }
static int sync_w_eff_read(char *b, size_t c) { return sync_feed_eff_read(SURFACE_SYNC_FEED_WEATHER, b, c); }
static int sync_w_loc_read(char *b, size_t c) {
    surface_sync_config_t cfg;
    if (!surface_os_in_owner()) return TIKU_VFS_EACCES;
    sync_ensure_init();
    surface_sync_get_config(&cfg);
    return snprintf(b, c, "%s\n", cfg.weather_location);
}
static int sync_w_loc_write(const char *b, size_t l) {
    if (!surface_os_in_owner()) return TIKU_VFS_EACCES;
    sync_ensure_init();
    return surface_sync_set_weather_location(b, l) == SURFACE_SYNC_OK ? TIKU_VFS_OK : TIKU_VFS_EINVAL;
}
static int sync_w_seq_read(char *b, size_t c) { return sync_feed_seq_read(SURFACE_SYNC_FEED_WEATHER, b, c); }
static int sync_w_st_read(char *b, size_t c) { return sync_feed_state_read(SURFACE_SYNC_FEED_WEATHER, b, c); }
static int sync_w_src_read(char *b, size_t c) { return sync_feed_src_read(SURFACE_SYNC_FEED_WEATHER, b, c); }
static int sync_w_succ_read(char *b, size_t c) { return sync_feed_succ_read(SURFACE_SYNC_FEED_WEATHER, b, c); }
static int sync_w_age_read(char *b, size_t c) { return sync_feed_age_read(SURFACE_SYNC_FEED_WEATHER, b, c); }
static int sync_w_err_read(char *b, size_t c) { return sync_feed_err_read(SURFACE_SYNC_FEED_WEATHER, b, c); }

static int sync_s_mode_read(char *b, size_t c) { return sync_feed_mode_read(SURFACE_SYNC_FEED_STOCKS, b, c); }
static int sync_s_mode_write(const char *b, size_t l) { return sync_feed_mode_write(SURFACE_SYNC_FEED_STOCKS, b, l); }
static int sync_s_eff_read(char *b, size_t c) { return sync_feed_eff_read(SURFACE_SYNC_FEED_STOCKS, b, c); }
static int sync_s_sym_read(char *b, size_t c) {
    surface_sync_config_t cfg;
    if (!surface_os_in_owner()) return TIKU_VFS_EACCES;
    sync_ensure_init();
    surface_sync_get_config(&cfg);
    return snprintf(b, c, "%s\n", cfg.stocks_symbols);
}
static int sync_s_sym_write(const char *b, size_t l) {
    if (!surface_os_in_owner()) return TIKU_VFS_EACCES;
    sync_ensure_init();
    return surface_sync_set_stocks_symbols(b, l) == SURFACE_SYNC_OK ? TIKU_VFS_OK : TIKU_VFS_EINVAL;
}
static int sync_s_seq_read(char *b, size_t c) { return sync_feed_seq_read(SURFACE_SYNC_FEED_STOCKS, b, c); }
static int sync_s_st_read(char *b, size_t c) { return sync_feed_state_read(SURFACE_SYNC_FEED_STOCKS, b, c); }
static int sync_s_src_read(char *b, size_t c) { return sync_feed_src_read(SURFACE_SYNC_FEED_STOCKS, b, c); }
static int sync_s_succ_read(char *b, size_t c) { return sync_feed_succ_read(SURFACE_SYNC_FEED_STOCKS, b, c); }
static int sync_s_age_read(char *b, size_t c) { return sync_feed_age_read(SURFACE_SYNC_FEED_STOCKS, b, c); }
static int sync_s_err_read(char *b, size_t c) { return sync_feed_err_read(SURFACE_SYNC_FEED_STOCKS, b, c); }

#if !SURFACE_EXTERNAL_WIDGETS
static int sync_d_mode_read(char *b, size_t c) { return sync_feed_mode_read(SURFACE_SYNC_FEED_DENGUE, b, c); }
static int sync_d_mode_write(const char *b, size_t l) { return sync_feed_mode_write(SURFACE_SYNC_FEED_DENGUE, b, l); }
static int sync_d_eff_read(char *b, size_t c) { return sync_feed_eff_read(SURFACE_SYNC_FEED_DENGUE, b, c); }
static int sync_d_postal_read(char *b, size_t c) {
    surface_sync_config_t cfg;
    if (!surface_os_in_owner()) return TIKU_VFS_EACCES;
    sync_ensure_init();
    surface_sync_get_config(&cfg);
    return snprintf(b, c, "%s\n", cfg.dengue_postal);
}
static int sync_d_postal_write(const char *b, size_t l) {
    if (!surface_os_in_owner()) return TIKU_VFS_EACCES;
    sync_ensure_init();
    if (surface_sync_set_dengue_postal(b, l) != SURFACE_SYNC_OK) {
        return TIKU_VFS_EINVAL;
    }
    (void)surface_ui_write_dengue_postal(b, l);
    return TIKU_VFS_OK;
}
static int sync_d_seq_read(char *b, size_t c) { return sync_feed_seq_read(SURFACE_SYNC_FEED_DENGUE, b, c); }
static int sync_d_st_read(char *b, size_t c) { return sync_feed_state_read(SURFACE_SYNC_FEED_DENGUE, b, c); }
static int sync_d_src_read(char *b, size_t c) { return sync_feed_src_read(SURFACE_SYNC_FEED_DENGUE, b, c); }
static int sync_d_succ_read(char *b, size_t c) { return sync_feed_succ_read(SURFACE_SYNC_FEED_DENGUE, b, c); }
static int sync_d_age_read(char *b, size_t c) { return sync_feed_age_read(SURFACE_SYNC_FEED_DENGUE, b, c); }
static int sync_d_err_read(char *b, size_t c) { return sync_feed_err_read(SURFACE_SYNC_FEED_DENGUE, b, c); }
#endif

#define UI_WEATHER_DATA_WRITE(fn, b, l) ui_feed_write(SURFACE_SYNC_FEED_WEATHER, (fn), (b), (l))
#define UI_STOCKS_DATA_WRITE(fn, b, l)  ui_feed_write(SURFACE_SYNC_FEED_STOCKS,  (fn), (b), (l))
#define UI_DENGUE_DATA_WRITE(fn, b, l)  ui_feed_write(SURFACE_SYNC_FEED_DENGUE,  (fn), (b), (l))
#else
#define UI_WEATHER_DATA_WRITE(fn, b, l) ui_write((fn), (b), (l))
#define UI_STOCKS_DATA_WRITE(fn, b, l)  ui_write((fn), (b), (l))
#define UI_DENGUE_DATA_WRITE(fn, b, l)  ui_write((fn), (b), (l))
#endif

static int theme_read(char *b, size_t c) { return ui_read(surface_ui_read_theme, b, c); }
static int theme_write(const char *b, size_t l) { return ui_write(surface_ui_write_theme, b, l); }
static int widget_mode_read(char *b, size_t c) { return ui_read(surface_ui_read_widget_mode, b, c); }
static int widget_mode_write(const char *b, size_t l) { return ui_write(surface_ui_write_widget_mode, b, l); }
static int widgets_snap_write(const char *b, size_t l) { return ui_write(surface_ui_write_widgets_snap, b, l); }
static int widgets_autosnap_read(char *b, size_t c) { return ui_read(surface_ui_read_widgets_auto_snap, b, c); }
static int widgets_autosnap_write(const char *b, size_t l) { return ui_write(surface_ui_write_widgets_auto_snap, b, l); }
static int widgets_drop_read(char *b, size_t c) { return ui_read(surface_ui_read_widgets_snap_on_release, b, c); }
static int widgets_drop_write(const char *b, size_t l) { return ui_write(surface_ui_write_widgets_snap_on_release, b, l); }
static int widgets_enter_read(char *b, size_t c) { return ui_read(surface_ui_read_widgets_snap_on_enter, b, c); }
static int widgets_enter_write(const char *b, size_t l) { return ui_write(surface_ui_write_widgets_snap_on_enter, b, l); }
static int widgets_desk_read(char *b, size_t c) { return ui_read(surface_ui_read_widgets_on_desktop, b, c); }
static int widgets_desk_write(const char *b, size_t l) { return ui_write(surface_ui_write_widgets_on_desktop, b, l); }
static int widgets_screen_read(char *b, size_t c) { return ui_read(surface_ui_read_widgets_screen, b, c); }
static int widgets_screen_write(const char *b, size_t l) { return ui_write(surface_ui_write_widgets_screen, b, l); }
static int wallpaper_read(char *b, size_t c) { return ui_read(surface_ui_read_wallpaper, b, c); }
static int wallpaper_write(const char *b, size_t l) { return ui_write(surface_ui_write_wallpaper, b, l); }
static int wallpapers_read(char *b, size_t c) { return ui_read(surface_ui_read_wallpapers, b, c); }
/** @brief Keep the last completed press sample stable across later redraws. */
static int input_timing_read(char *buffer, size_t capacity)
{
    surface_frame_stats_t s;

    if (!surface_os_in_owner()) return TIKU_VFS_EACCES;
    if (!surface_runtime_frame_stats(&s)) return TIKU_VFS_EIO;
    return snprintf(buffer, capacity,
        "input_frame=%lu input_us=%lu present_us=%lu pixels=%lu queue_us=%lu submit_us=%lu\n",
        (unsigned long)s.input_frame, (unsigned long)s.input_us,
        (unsigned long)s.input_present_us, (unsigned long)s.input_pixels,
        (unsigned long)s.input_queue_us, (unsigned long)s.input_submit_us);
}
/** @brief Copy the record of replayed moves. */
static int trace_read(char *buffer, size_t capacity)
{
    if (!surface_os_in_owner()) return TIKU_VFS_EACCES;
    return surface_runtime_trace_read(buffer, capacity);
}
/** @brief Copy the next page of rows of a held capture. */
static int capture_read(char *buffer, size_t capacity)
{
    if (!surface_os_in_owner()) return TIKU_VFS_EACCES;
    return surface_runtime_capture_read(buffer, capacity);
}

static int screen_read(char *b, size_t c) { return ui_read(surface_ui_read_screen, b, c); }
static int memory_read(char *b, size_t c) { return ui_read(surface_ui_read_memory, b, c); }
static int touch_mag_read(char *b, size_t c) { return ui_read(surface_ui_read_touch_magnifier, b, c); }
static int touch_mag_write(const char *b, size_t l) { return ui_write(surface_ui_write_touch_magnifier, b, l); }
static int keyboard_read(char *b, size_t c) { return ui_read(surface_ui_read_keyboard, b, c); }
static int clipboard_read(char *b, size_t c) { return ui_read(surface_ui_read_clipboard, b, c); }
static int clipboard_write(const char *b, size_t l) { return ui_write(surface_ui_write_clipboard, b, l); }
static int notify_write(const char *b, size_t l) { return ui_write(surface_ui_write_notify, b, l); }
static int launch_read(char *b, size_t c) { return ui_read(surface_ui_read_launch, b, c); }
static int launch_read_at(uint32_t o, char *b, size_t m, uint32_t *t)
{
    return ui_read_at(surface_ui_read_launch_at, o, b, m, t);
}
/* The launch list is longer than one POSIX read; a reader pages through it. */
static const tiku_vfs_desc_t desc_launch =
    TIKU_VFS_DESC_STREAM(TIKU_VFS_T_STR, TIKU_VFS_U_NONE, TIKU_VFS_FRESH_CACHED,
                         TIKU_VFS_E_FREE, launch_read_at);
static int launch_write(const char *b, size_t l) { return ui_write(surface_ui_write_launch, b, l); }
static int open_write(const char *b, size_t l) { return ui_write(surface_ui_write_open, b, l); }
static int screenshot_write(const char *b, size_t l) { return ui_write(surface_ui_write_screenshot, b, l); }
static int deskbar_edge_read(char *b, size_t c) { return ui_read(surface_ui_read_deskbar_edge, b, c); }
static int deskbar_edge_write(const char *b, size_t l) { return ui_write(surface_ui_write_deskbar_edge, b, l); }
static int deskbar_frame_read(char *b, size_t c) { return ui_read(surface_ui_read_deskbar_frame, b, c); }
static int deskbar_clock_read(char *b, size_t c) { return ui_read(surface_ui_read_deskbar_clock, b, c); }
static int deskbar_clock_write(const char *b, size_t l) { return ui_write(surface_ui_write_deskbar_clock, b, l); }
static int deskbar_tray_read(char *b, size_t c) { return ui_read(surface_ui_read_deskbar_tray, b, c); }
static int deskbar_tray_write(const char *b, size_t l) { return ui_write(surface_ui_write_deskbar_tray, b, l); }
static int font_size_read(char *b, size_t c) { return ui_read(surface_ui_read_font_size, b, c); }
static int font_size_write(const char *b, size_t l) { return ui_write(surface_ui_write_font_size, b, l); }
static int font_family_read(char *b, size_t c) { return ui_read(surface_ui_read_font_family, b, c); }
static int font_family_write(const char *b, size_t l) { return ui_write(surface_ui_write_font_family, b, l); }
static int mouse_speed_read(char *b, size_t c) { return ui_read(surface_ui_read_mouse_speed, b, c); }
static int mouse_speed_write(const char *b, size_t l) { return ui_write(surface_ui_write_mouse_speed, b, l); }
static int mouse_cursor_read(char *b, size_t c) { return ui_read(surface_ui_read_mouse_cursor_size, b, c); }
static int mouse_cursor_write(const char *b, size_t l) { return ui_write(surface_ui_write_mouse_cursor_size, b, l); }
static int pref_menubar_read(char *b, size_t c) { return ui_read(surface_ui_read_pref_menubar, b, c); }
static int pref_menubar_write(const char *b, size_t l) { return ui_write(surface_ui_write_pref_menubar, b, l); }
static int pref_motion_read(char *b, size_t c) { return ui_read(surface_ui_read_pref_motion, b, c); }
static int pref_motion_write(const char *b, size_t l) { return ui_write(surface_ui_write_pref_motion, b, l); }
static int pref_icon_read(char *b, size_t c) { return ui_read(surface_ui_read_pref_icon_size, b, c); }
static int pref_icon_write(const char *b, size_t l) { return ui_write(surface_ui_write_pref_icon_size, b, l); }
static int win_count_read(char *b, size_t c) { return ui_read(surface_ui_read_windows_count, b, c); }
static int win_focused_read(char *b, size_t c) { return ui_read(surface_ui_read_windows_focused, b, c); }
static int win_focused_write(const char *b, size_t l) { return ui_write(surface_ui_write_windows_focused, b, l); }
static int win_list_read(char *b, size_t c) { return ui_read(surface_ui_read_windows_list, b, c); }
static int win_list_read_at(uint32_t o, char *b, size_t m, uint32_t *t)
{
    return ui_read_at(surface_ui_read_windows_list_at, o, b, m, t);
}
/* The window list can be longer than one POSIX read; a reader pages through it. */
static const tiku_vfs_desc_t desc_win_list =
    TIKU_VFS_DESC_STREAM(TIKU_VFS_T_STR, TIKU_VFS_U_NONE, TIKU_VFS_FRESH_CACHED,
                         TIKU_VFS_E_FREE, win_list_read_at);
static int clock_open_read(char *b, size_t c) { return ui_read(surface_ui_read_clock_open, b, c); }
static int clock_open_write(const char *b, size_t l) { return ui_write(surface_ui_write_clock_open, b, l); }
static int clock_mode_read(char *b, size_t c) { return ui_read(surface_ui_read_clock_mode, b, c); }
static int clock_mode_write(const char *b, size_t l) { return ui_write(surface_ui_write_clock_mode, b, l); }
static int clock_sec_read(char *b, size_t c) { return ui_read(surface_ui_read_clock_seconds, b, c); }
static int clock_sec_write(const char *b, size_t l) { return ui_write(surface_ui_write_clock_seconds, b, l); }
static int cal_open_read(char *b, size_t c) { return ui_read(surface_ui_read_cal_open, b, c); }
static int cal_open_write(const char *b, size_t l) { return ui_write(surface_ui_write_cal_open, b, l); }
static int cal_date_read(char *b, size_t c) { return ui_read(surface_ui_read_cal_date, b, c); }
static int cal_date_write(const char *b, size_t l) { return ui_write(surface_ui_write_cal_date, b, l); }
static int notes_open_read(char *b, size_t c) { return ui_read(surface_ui_read_notes_open, b, c); }
static int notes_open_write(const char *b, size_t l) { return ui_write(surface_ui_write_notes_open, b, l); }
static int notes_count_read(char *b, size_t c) { return ui_read(surface_ui_read_notes_count, b, c); }
static int notes_new_write(const char *b, size_t l) { return ui_write(surface_ui_write_notes_new, b, l); }
#if !SURFACE_EXTERNAL_WIDGETS
static int slide_open_read(char *b, size_t c) { return ui_read(surface_ui_read_slide_open, b, c); }
static int slide_open_write(const char *b, size_t l) { return ui_write(surface_ui_write_slide_open, b, l); }
static int slide_playing_read(char *b, size_t c) { return ui_read(surface_ui_read_slide_playing, b, c); }
static int slide_playing_write(const char *b, size_t l) { return ui_write(surface_ui_write_slide_playing, b, l); }
static int slide_count_read(char *b, size_t c) { return ui_read(surface_ui_read_slide_count, b, c); }
static int slide_cur_read(char *b, size_t c) { return ui_read(surface_ui_read_slide_current, b, c); }
static int slide_cur_write(const char *b, size_t l) { return ui_write(surface_ui_write_slide_current, b, l); }
#endif
static int weather_open_read(char *b, size_t c) { return ui_read(surface_ui_read_weather_open, b, c); }
static int weather_open_write(const char *b, size_t l) { return ui_write(surface_ui_write_weather_open, b, l); }
static int weather_city_read(char *b, size_t c) { return ui_read(surface_ui_read_weather_city, b, c); }
static int weather_city_write(const char *b, size_t l) { return UI_WEATHER_DATA_WRITE(surface_ui_write_weather_city, b, l); }
static int weather_temp_read(char *b, size_t c) { return ui_read(surface_ui_read_weather_temp, b, c); }
static int weather_temp_write(const char *b, size_t l) { return UI_WEATHER_DATA_WRITE(surface_ui_write_weather_temp, b, l); }
static int weather_feels_read(char *b, size_t c) { return ui_read(surface_ui_read_weather_feels, b, c); }
static int weather_feels_write(const char *b, size_t l) { return UI_WEATHER_DATA_WRITE(surface_ui_write_weather_feels, b, l); }
static int weather_high_read(char *b, size_t c) { return ui_read(surface_ui_read_weather_high, b, c); }
static int weather_high_write(const char *b, size_t l) { return UI_WEATHER_DATA_WRITE(surface_ui_write_weather_high, b, l); }
static int weather_low_read(char *b, size_t c) { return ui_read(surface_ui_read_weather_low, b, c); }
static int weather_low_write(const char *b, size_t l) { return UI_WEATHER_DATA_WRITE(surface_ui_write_weather_low, b, l); }
static int weather_cond_read(char *b, size_t c) { return ui_read(surface_ui_read_weather_condition, b, c); }
static int weather_cond_write(const char *b, size_t l) { return UI_WEATHER_DATA_WRITE(surface_ui_write_weather_condition, b, l); }
static int weather_hum_read(char *b, size_t c) { return ui_read(surface_ui_read_weather_humidity, b, c); }
static int weather_hum_write(const char *b, size_t l) { return UI_WEATHER_DATA_WRITE(surface_ui_write_weather_humidity, b, l); }
static int weather_wind_read(char *b, size_t c) { return ui_read(surface_ui_read_weather_wind, b, c); }
static int weather_wind_write(const char *b, size_t l) { return UI_WEATHER_DATA_WRITE(surface_ui_write_weather_wind, b, l); }
static int weather_unit_read(char *b, size_t c) { return ui_read(surface_ui_read_weather_unit, b, c); }
static int weather_unit_write(const char *b, size_t l) { return ui_write(surface_ui_write_weather_unit, b, l); }
static int weather_upd_read(char *b, size_t c) { return ui_read(surface_ui_read_weather_updated, b, c); }
static int weather_upd_write(const char *b, size_t l) { return UI_WEATHER_DATA_WRITE(surface_ui_write_weather_updated, b, l); }
static int weather_fc_read(char *b, size_t c) { return ui_read(surface_ui_read_weather_forecast, b, c); }
static int weather_fc_write(const char *b, size_t l) { return UI_WEATHER_DATA_WRITE(surface_ui_write_weather_forecast, b, l); }
static int weather_hopen_read(char *b, size_t c) { return ui_read(surface_ui_read_weather_hourly_open, b, c); }
static int weather_hopen_write(const char *b, size_t l) { return ui_write(surface_ui_write_weather_hourly_open, b, l); }
static int weather_hr_read(char *b, size_t c) { return ui_read(surface_ui_read_weather_hourly, b, c); }
static int weather_hr_write(const char *b, size_t l) { return UI_WEATHER_DATA_WRITE(surface_ui_write_weather_hourly, b, l); }
static int weather_sum_read(char *b, size_t c) { return ui_read(surface_ui_read_weather_summary, b, c); }
static int stocks_open_read(char *b, size_t c) { return ui_read(surface_ui_read_stocks_open, b, c); }
static int stocks_open_write(const char *b, size_t l) { return ui_write(surface_ui_write_stocks_open, b, l); }
static int stocks_title_read(char *b, size_t c) { return ui_read(surface_ui_read_stocks_title, b, c); }
static int stocks_title_write(const char *b, size_t l) { return UI_STOCKS_DATA_WRITE(surface_ui_write_stocks_title, b, l); }
static int stocks_status_read(char *b, size_t c) { return ui_read(surface_ui_read_stocks_status, b, c); }
static int stocks_status_write(const char *b, size_t l) { return UI_STOCKS_DATA_WRITE(surface_ui_write_stocks_status, b, l); }
static int stocks_mode_read(char *b, size_t c) { return ui_read(surface_ui_read_stocks_mode, b, c); }
static int stocks_mode_write(const char *b, size_t l) { return ui_write(surface_ui_write_stocks_mode, b, l); }
static int stocks_exp_read(char *b, size_t c) { return ui_read(surface_ui_read_stocks_expanded, b, c); }
static int stocks_exp_write(const char *b, size_t l) { return ui_write(surface_ui_write_stocks_expanded, b, l); }
static int stocks_idx_read(char *b, size_t c) { return ui_read(surface_ui_read_stocks_indices, b, c); }
static int stocks_idx_write(const char *b, size_t l) { return UI_STOCKS_DATA_WRITE(surface_ui_write_stocks_indices, b, l); }
static int stocks_watch_read(char *b, size_t c) { return ui_read(surface_ui_read_stocks_watchlist, b, c); }
static int stocks_watch_write(const char *b, size_t l) { return UI_STOCKS_DATA_WRITE(surface_ui_write_stocks_watchlist, b, l); }
static int stocks_quote_write(const char *b, size_t l) { return UI_STOCKS_DATA_WRITE(surface_ui_write_stocks_quote, b, l); }
static int stocks_sum_read(char *b, size_t c) { return ui_read(surface_ui_read_stocks_summary, b, c); }
#if !SURFACE_EXTERNAL_WIDGETS
static int pomo_open_read(char *b, size_t c) { return ui_read(surface_ui_read_pomodoro_open, b, c); }
static int pomo_open_write(const char *b, size_t l) { return ui_write(surface_ui_write_pomodoro_open, b, l); }
static int pomo_mode_read(char *b, size_t c) { return ui_read(surface_ui_read_pomodoro_mode, b, c); }
static int pomo_mode_write(const char *b, size_t l) { return ui_write(surface_ui_write_pomodoro_mode, b, l); }
static int pomo_state_read(char *b, size_t c) { return ui_read(surface_ui_read_pomodoro_state, b, c); }
static int pomo_state_write(const char *b, size_t l) { return ui_write(surface_ui_write_pomodoro_state, b, l); }
static int pomo_rem_read(char *b, size_t c) { return ui_read(surface_ui_read_pomodoro_remaining, b, c); }
static int pomo_rem_write(const char *b, size_t l) { return ui_write(surface_ui_write_pomodoro_remaining, b, l); }
static int pomo_done_read(char *b, size_t c) { return ui_read(surface_ui_read_pomodoro_completed, b, c); }
static int pomo_done_write(const char *b, size_t l) { return ui_write(surface_ui_write_pomodoro_completed, b, l); }
static int pomo_sum_read(char *b, size_t c) { return ui_read(surface_ui_read_pomodoro_summary, b, c); }
static int wclk_open_read(char *b, size_t c) { return ui_read(surface_ui_read_worldclock_open, b, c); }
static int wclk_open_write(const char *b, size_t l) { return ui_write(surface_ui_write_worldclock_open, b, l); }
static int wclk_fmt_read(char *b, size_t c) { return ui_read(surface_ui_read_worldclock_format, b, c); }
static int wclk_fmt_write(const char *b, size_t l) { return ui_write(surface_ui_write_worldclock_format, b, l); }
static int wclk_cities_read(char *b, size_t c) { return ui_read(surface_ui_read_worldclock_cities, b, c); }
static int wclk_cities_write(const char *b, size_t l) { return ui_write(surface_ui_write_worldclock_cities, b, l); }
static int wclk_sum_read(char *b, size_t c) { return ui_read(surface_ui_read_worldclock_summary, b, c); }
static int tmr_open_read(char *b, size_t c) { return ui_read(surface_ui_read_timer_open, b, c); }
static int tmr_open_write(const char *b, size_t l) { return ui_write(surface_ui_write_timer_open, b, l); }
static int tmr_slots_read(char *b, size_t c) { return ui_read(surface_ui_read_timer_slots, b, c); }
static int tmr_set_write(const char *b, size_t l) { return ui_write(surface_ui_write_timer_set, b, l); }
static int tmr_act_write(const char *b, size_t l) { return ui_write(surface_ui_write_timer_action, b, l); }
static int tmr_sum_read(char *b, size_t c) { return ui_read(surface_ui_read_timer_summary, b, c); }
static int sw_open_read(char *b, size_t c) { return ui_read(surface_ui_read_stopwatch_open, b, c); }
static int sw_open_write(const char *b, size_t l) { return ui_write(surface_ui_write_stopwatch_open, b, l); }
static int sw_state_read(char *b, size_t c) { return ui_read(surface_ui_read_stopwatch_state, b, c); }
static int sw_state_write(const char *b, size_t l) { return ui_write(surface_ui_write_stopwatch_state, b, l); }
static int sw_elap_read(char *b, size_t c) { return ui_read(surface_ui_read_stopwatch_elapsed, b, c); }
static int sw_laps_read(char *b, size_t c) { return ui_read(surface_ui_read_stopwatch_laps, b, c); }
static int sw_sum_read(char *b, size_t c) { return ui_read(surface_ui_read_stopwatch_summary, b, c); }
static int todo_open_read(char *b, size_t c) { return ui_read(surface_ui_read_todo_open, b, c); }
static int todo_open_write(const char *b, size_t l) { return ui_write(surface_ui_write_todo_open, b, l); }
static int todo_items_read(char *b, size_t c) { return ui_read(surface_ui_read_todo_items, b, c); }
static int todo_items_write(const char *b, size_t l) { return ui_write(surface_ui_write_todo_items, b, l); }
static int todo_add_write(const char *b, size_t l) { return ui_write(surface_ui_write_todo_add, b, l); }
static int todo_tog_write(const char *b, size_t l) { return ui_write(surface_ui_write_todo_toggle, b, l); }
static int todo_clr_write(const char *b, size_t l) { return ui_write(surface_ui_write_todo_clear_done, b, l); }
static int todo_sum_read(char *b, size_t c) { return ui_read(surface_ui_read_todo_summary, b, c); }
static int cnt_open_read(char *b, size_t c) { return ui_read(surface_ui_read_counter_open, b, c); }
static int cnt_open_write(const char *b, size_t l) { return ui_write(surface_ui_write_counter_open, b, l); }
static int cnt_act_read(char *b, size_t c) { return ui_read(surface_ui_read_counter_active, b, c); }
static int cnt_act_write(const char *b, size_t l) { return ui_write(surface_ui_write_counter_active, b, l); }
static int cnt_val_read(char *b, size_t c) { return ui_read(surface_ui_read_counter_value, b, c); }
static int cnt_val_write(const char *b, size_t l) { return ui_write(surface_ui_write_counter_value, b, l); }
static int cnt_goal_read(char *b, size_t c) { return ui_read(surface_ui_read_counter_goal, b, c); }
static int cnt_goal_write(const char *b, size_t l) { return ui_write(surface_ui_write_counter_goal, b, l); }
static int cnt_slots_read(char *b, size_t c) { return ui_read(surface_ui_read_counter_slots, b, c); }
static int cnt_slots_write(const char *b, size_t l) { return ui_write(surface_ui_write_counter_slots, b, l); }
static int cnt_sum_read(char *b, size_t c) { return ui_read(surface_ui_read_counter_summary, b, c); }
static int sk_open_read(char *b, size_t c) { return ui_read(surface_ui_read_sketch_open, b, c); }
static int sk_open_write(const char *b, size_t l) { return ui_write(surface_ui_write_sketch_open, b, l); }
static int sk_col_read(char *b, size_t c) { return ui_read(surface_ui_read_sketch_color, b, c); }
static int sk_col_write(const char *b, size_t l) { return ui_write(surface_ui_write_sketch_color, b, l); }
static int sk_br_read(char *b, size_t c) { return ui_read(surface_ui_read_sketch_brush, b, c); }
static int sk_br_write(const char *b, size_t l) { return ui_write(surface_ui_write_sketch_brush, b, l); }
static int sk_str_read(char *b, size_t c) { return ui_read(surface_ui_read_sketch_strokes, b, c); }
static int sk_clr_write(const char *b, size_t l) { return ui_write(surface_ui_write_sketch_clear, b, l); }
static int med_open_read(char *b, size_t c) { return ui_read(surface_ui_read_media_open, b, c); }
static int med_open_write(const char *b, size_t l) { return ui_write(surface_ui_write_media_open, b, l); }
static int med_title_read(char *b, size_t c) { return ui_read(surface_ui_read_media_title, b, c); }
static int med_title_write(const char *b, size_t l) { return ui_write(surface_ui_write_media_title, b, l); }
static int med_art_read(char *b, size_t c) { return ui_read(surface_ui_read_media_artist, b, c); }
static int med_art_write(const char *b, size_t l) { return ui_write(surface_ui_write_media_artist, b, l); }
static int med_st_read(char *b, size_t c) { return ui_read(surface_ui_read_media_state, b, c); }
static int med_st_write(const char *b, size_t l) { return ui_write(surface_ui_write_media_state, b, l); }
static int med_prog_read(char *b, size_t c) { return ui_read(surface_ui_read_media_progress, b, c); }
static int med_prog_write(const char *b, size_t l) { return ui_write(surface_ui_write_media_progress, b, l); }
static int med_vol_read(char *b, size_t c) { return ui_read(surface_ui_read_media_volume, b, c); }
static int med_vol_write(const char *b, size_t l) { return ui_write(surface_ui_write_media_volume, b, l); }
static int med_cmd_read(char *b, size_t c) { return ui_read(surface_ui_read_media_command, b, c); }
static int med_cmd_write(const char *b, size_t l) { return ui_write(surface_ui_write_media_command, b, l); }
static int med_sum_read(char *b, size_t c) { return ui_read(surface_ui_read_media_summary, b, c); }
static int home_open_read(char *b, size_t c) { return ui_read(surface_ui_read_smarthome_open, b, c); }
static int home_open_write(const char *b, size_t l) { return ui_write(surface_ui_write_smarthome_open, b, l); }
static int home_room_read(char *b, size_t c) { return ui_read(surface_ui_read_smarthome_room, b, c); }
static int home_room_write(const char *b, size_t l) { return ui_write(surface_ui_write_smarthome_room, b, l); }
static int home_clim_read(char *b, size_t c) { return ui_read(surface_ui_read_smarthome_climate, b, c); }
static int home_clim_write(const char *b, size_t l) { return ui_write(surface_ui_write_smarthome_climate, b, l); }
static int home_dev_read(char *b, size_t c) { return ui_read(surface_ui_read_smarthome_devices, b, c); }
static int home_dev_write(const char *b, size_t l) { return ui_write(surface_ui_write_smarthome_devices, b, l); }
static int home_tog_write(const char *b, size_t l) { return ui_write(surface_ui_write_smarthome_toggle, b, l); }
static int home_sum_read(char *b, size_t c) { return ui_read(surface_ui_read_smarthome_summary, b, c); }
static int tele_open_read(char *b, size_t c) { return ui_read(surface_ui_read_telemetry_open, b, c); }
static int tele_open_write(const char *b, size_t l) { return ui_write(surface_ui_write_telemetry_open, b, l); }
static int tele_ch_read(char *b, size_t c) { return ui_read(surface_ui_read_telemetry_channel, b, c); }
static int tele_ch_write(const char *b, size_t l) { return ui_write(surface_ui_write_telemetry_channel, b, l); }
static int tele_lbl_read(char *b, size_t c) { return ui_read(surface_ui_read_telemetry_label, b, c); }
static int tele_lbl_write(const char *b, size_t l) { return ui_write(surface_ui_write_telemetry_label, b, l); }
static int tele_unit_read(char *b, size_t c) { return ui_read(surface_ui_read_telemetry_unit, b, c); }
static int tele_unit_write(const char *b, size_t l) { return ui_write(surface_ui_write_telemetry_unit, b, l); }
static int tele_val_read(char *b, size_t c) { return ui_read(surface_ui_read_telemetry_value, b, c); }
static int tele_push_write(const char *b, size_t l) { return ui_write(surface_ui_write_telemetry_push, b, l); }
static int tele_clr_write(const char *b, size_t l) { return ui_write(surface_ui_write_telemetry_clear, b, l); }
static int tele_sum_read(char *b, size_t c) { return ui_read(surface_ui_read_telemetry_summary, b, c); }
static int dengue_open_read(char *b, size_t c) { return ui_read(surface_ui_read_dengue_open, b, c); }
static int dengue_open_write(const char *b, size_t l) { return ui_write(surface_ui_write_dengue_open, b, l); }
static int dengue_postal_read(char *b, size_t c) { return ui_read(surface_ui_read_dengue_postal, b, c); }
static int dengue_postal_write(const char *b, size_t l) { return ui_write(surface_ui_write_dengue_postal, b, l); }
static int dengue_area_read(char *b, size_t c) { return ui_read(surface_ui_read_dengue_area, b, c); }
static int dengue_near_name_read(char *b, size_t c) { return ui_read(surface_ui_read_dengue_nearest_name, b, c); }
static int dengue_near_dist_read(char *b, size_t c) { return ui_read(surface_ui_read_dengue_nearest_dist_m, b, c); }
static int dengue_near_cases_read(char *b, size_t c) { return ui_read(surface_ui_read_dengue_nearest_cases, b, c); }
static int dengue_active_read(char *b, size_t c) { return ui_read(surface_ui_read_dengue_active_clusters, b, c); }
static int dengue_red_read(char *b, size_t c) { return ui_read(surface_ui_read_dengue_red_clusters, b, c); }
static int dengue_now_read(char *b, size_t c) { return ui_read(surface_ui_read_dengue_cases_now, b, c); }
static int dengue_now_write(const char *b, size_t l) { return UI_DENGUE_DATA_WRITE(surface_ui_write_dengue_cases_now, b, l); }
static int dengue_prev_read(char *b, size_t c) { return ui_read(surface_ui_read_dengue_cases_prev_week, b, c); }
static int dengue_prev_write(const char *b, size_t l) { return UI_DENGUE_DATA_WRITE(surface_ui_write_dengue_cases_prev_week, b, l); }
static int dengue_year_read(char *b, size_t c) { return ui_read(surface_ui_read_dengue_cases_year, b, c); }
static int dengue_year_write(const char *b, size_t l) { return UI_DENGUE_DATA_WRITE(surface_ui_write_dengue_cases_year, b, l); }
static int dengue_upd_read(char *b, size_t c) { return ui_read(surface_ui_read_dengue_updated, b, c); }
static int dengue_upd_write(const char *b, size_t l) { return UI_DENGUE_DATA_WRITE(surface_ui_write_dengue_updated, b, l); }
static int dengue_clusters_write(const char *b, size_t l) { return UI_DENGUE_DATA_WRITE(surface_ui_write_dengue_clusters, b, l); }
static int dengue_sum_read(char *b, size_t c) { return ui_read(surface_ui_read_dengue_summary, b, c); }
#endif
#if SURFACE_NET_PREFS
static int web_open_read(char *b, size_t c) { return ui_read(surface_ui_read_web_open, b, c); }
static int web_open_write(const char *b, size_t l) { return ui_write(surface_ui_write_web_open, b, l); }
static int web_url_read(char *b, size_t c) { return ui_read(surface_ui_read_web_url, b, c); }
static int web_url_write(const char *b, size_t l) { return ui_write(surface_ui_write_web_url, b, l); }
static int web_refresh_read(char *b, size_t c) { return ui_read(surface_ui_read_web_refresh_min, b, c); }
static int web_refresh_write(const char *b, size_t l) { return ui_write(surface_ui_write_web_refresh_min, b, l); }
static int web_reload_write(const char *b, size_t l) { return ui_write(surface_ui_write_web_reload, b, l); }
static int web_launch_write(const char *b, size_t l) { return ui_write(surface_ui_write_web_launch, b, l); }
static int web_status_read(char *b, size_t c) { return ui_read(surface_ui_read_web_status, b, c); }
static int web_sum_read(char *b, size_t c) { return ui_read(surface_ui_read_web_summary, b, c); }
static int news_open_read(char *b, size_t c) { return ui_read(surface_ui_read_news_open, b, c); }
static int news_open_write(const char *b, size_t l) { return ui_write(surface_ui_write_news_open, b, l); }
static int news_url_read(char *b, size_t c) { return ui_read(surface_ui_read_news_url, b, c); }
static int news_url_write(const char *b, size_t l) { return ui_write(surface_ui_write_news_url, b, l); }
static int news_src_read(char *b, size_t c) { return ui_read(surface_ui_read_news_source, b, c); }
static int news_src_write(const char *b, size_t l) { return ui_write(surface_ui_write_news_source, b, l); }
static int news_refresh_read(char *b, size_t c) { return ui_read(surface_ui_read_news_refresh_min, b, c); }
static int news_refresh_write(const char *b, size_t l) { return ui_write(surface_ui_write_news_refresh_min, b, l); }
static int news_large_read(char *b, size_t c) { return ui_read(surface_ui_read_news_large, b, c); }
static int news_large_write(const char *b, size_t l) { return ui_write(surface_ui_write_news_large, b, l); }
static int news_open_news_read(char *b, size_t c) { return ui_read(surface_ui_read_news_open_news, b, c); }
static int news_open_news_write(const char *b, size_t l) { return ui_write(surface_ui_write_news_open_news, b, l); }
static int news_reload_write(const char *b, size_t l) { return ui_write(surface_ui_write_news_reload, b, l); }
static int news_launch_write(const char *b, size_t l) { return ui_write(surface_ui_write_news_launch, b, l); }
static int news_status_read(char *b, size_t c) { return ui_read(surface_ui_read_news_status, b, c); }
static int news_state_read(char *b, size_t c) { return ui_read(surface_ui_read_news_state, b, c); }
static int weather_radar_read(char *b, size_t c) { return ui_read(surface_ui_read_weather_radar, b, c); }
#endif
#if SURFACE_RADIO
static int radio_open_read(char *b, size_t c) { return ui_read(surface_ui_read_radio_open, b, c); }
static int radio_open_write(const char *b, size_t l) { return ui_write(surface_ui_write_radio_open, b, l); }
static int radio_playing_read(char *b, size_t c) { return ui_read(surface_ui_read_radio_playing, b, c); }
static int radio_playing_write(const char *b, size_t l) { return ui_write(surface_ui_write_radio_playing, b, l); }
static int radio_station_read(char *b, size_t c) { return ui_read(surface_ui_read_radio_station, b, c); }
static int radio_station_write(const char *b, size_t l) { return ui_write(surface_ui_write_radio_station, b, l); }
static int radio_volume_read(char *b, size_t c) { return ui_read(surface_ui_read_radio_volume, b, c); }
static int radio_volume_write(const char *b, size_t l) { return ui_write(surface_ui_write_radio_volume, b, l); }
static int radio_title_read(char *b, size_t c) { return ui_read(surface_ui_read_radio_title, b, c); }
static int radio_status_read(char *b, size_t c) { return ui_read(surface_ui_read_radio_status, b, c); }
static int radio_countries_read(char *b, size_t c) { return ui_read(surface_ui_read_radio_countries, b, c); }
static int radio_countries_write(const char *b, size_t l) { return ui_write(surface_ui_write_radio_countries, b, l); }
#endif

static void win_dyn_list_dir(const char *prefix, tiku_vfs_dyn_list_cb cb, void *ctx)
{
    if (!surface_os_in_owner()) return;
    surface_ui_windows_list_dir(prefix, cb, ctx);
}

static int win_dyn_is_dir(const char *name)
{
    if (!surface_os_in_owner()) return TIKU_VFS_EACCES;
    return map_ui_rc(surface_ui_windows_is_dir(name));
}

static int win_dyn_read(const char *name, char *buf, size_t max)
{
    if (!surface_os_in_owner()) return TIKU_VFS_EACCES;
    return map_ui_rc(surface_ui_windows_read(name, buf, max));
}

static int win_dyn_write(const char *name, const char *buf, size_t len)
{
    if (!surface_os_in_owner()) return TIKU_VFS_EACCES;
    return map_ui_rc(surface_ui_windows_write(name, buf, len));
}

static const tiku_vfs_dynops_t windows_dyn = {
    .read = win_dyn_read,
    .write = win_dyn_write,
    .list_dir = win_dyn_list_dir,
    .is_dir = win_dyn_is_dir
};

static const tiku_vfs_node_t deskbar_children[] = {
    {.name = "edge", .type = TIKU_VFS_FILE, .read = deskbar_edge_read,
     .write = deskbar_edge_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "frame", .type = TIKU_VFS_FILE, .read = deskbar_frame_read,
     .desc = &desc_str},
    {.name = "clock", .type = TIKU_VFS_FILE, .read = deskbar_clock_read,
     .write = deskbar_clock_write, .desc = &desc_bool, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "tray", .type = TIKU_VFS_FILE, .read = deskbar_tray_read,
     .write = deskbar_tray_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS}
};

static const tiku_vfs_node_t font_children[] = {
    {.name = "size", .type = TIKU_VFS_FILE, .read = font_size_read,
     .write = font_size_write, .desc = &desc_id, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "family", .type = TIKU_VFS_FILE, .read = font_family_read,
     .write = font_family_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS}
};

static const tiku_vfs_node_t mouse_children[] = {
    {.name = "speed", .type = TIKU_VFS_FILE, .read = mouse_speed_read,
     .write = mouse_speed_write, .desc = &desc_id, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "cursor_size", .type = TIKU_VFS_FILE, .read = mouse_cursor_read,
     .write = mouse_cursor_write, .desc = &desc_id, .req_cap = TIKU_VFS_CAP_SYS}
};

static const tiku_vfs_node_t prefs_children[] = {
    {.name = "global_menubar", .type = TIKU_VFS_FILE, .read = pref_menubar_read,
     .write = pref_menubar_write, .desc = &desc_bool, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "reduce_motion", .type = TIKU_VFS_FILE, .read = pref_motion_read,
     .write = pref_motion_write, .desc = &desc_bool, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "icon_size", .type = TIKU_VFS_FILE, .read = pref_icon_read,
     .write = pref_icon_write, .desc = &desc_id, .req_cap = TIKU_VFS_CAP_SYS}
};

static const tiku_vfs_node_t windows_children[] = {
    {.name = "count", .type = TIKU_VFS_FILE, .read = win_count_read,
     .desc = &desc_count},
    {.name = "focused", .type = TIKU_VFS_FILE, .read = win_focused_read,
     .write = win_focused_write, .desc = &desc_id, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "list", .type = TIKU_VFS_FILE, .read = win_list_read,
     .desc = &desc_win_list}
};

static const tiku_vfs_node_t clock_children[] = {
    {.name = "open", .type = TIKU_VFS_FILE, .read = clock_open_read,
     .write = clock_open_write, .desc = &desc_bool, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "mode", .type = TIKU_VFS_FILE, .read = clock_mode_read,
     .write = clock_mode_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "seconds", .type = TIKU_VFS_FILE, .read = clock_sec_read,
     .write = clock_sec_write, .desc = &desc_bool, .req_cap = TIKU_VFS_CAP_SYS}
};

static const tiku_vfs_node_t cal_children[] = {
    {.name = "open", .type = TIKU_VFS_FILE, .read = cal_open_read,
     .write = cal_open_write, .desc = &desc_bool, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "date", .type = TIKU_VFS_FILE, .read = cal_date_read,
     .write = cal_date_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS}
};

static const tiku_vfs_node_t notes_children[] = {
    {.name = "open", .type = TIKU_VFS_FILE, .read = notes_open_read,
     .write = notes_open_write, .desc = &desc_bool, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "count", .type = TIKU_VFS_FILE, .read = notes_count_read,
     .desc = &desc_count},
    {.name = "new", .type = TIKU_VFS_FILE, .write = notes_new_write,
     .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS}
};

#if !SURFACE_EXTERNAL_WIDGETS
static const tiku_vfs_node_t slideshow_children[] = {
    {.name = "open", .type = TIKU_VFS_FILE, .read = slide_open_read,
     .write = slide_open_write, .desc = &desc_bool, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "playing", .type = TIKU_VFS_FILE, .read = slide_playing_read,
     .write = slide_playing_write, .desc = &desc_bool, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "count", .type = TIKU_VFS_FILE, .read = slide_count_read,
     .desc = &desc_count},
    {.name = "slide", .type = TIKU_VFS_FILE, .read = slide_cur_read,
     .write = slide_cur_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS}
};
#endif

static const tiku_vfs_node_t weather_children[] = {
    {.name = "open", .type = TIKU_VFS_FILE, .read = weather_open_read,
     .write = weather_open_write, .desc = &desc_bool, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "city", .type = TIKU_VFS_FILE, .read = weather_city_read,
     .write = weather_city_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "temp", .type = TIKU_VFS_FILE, .read = weather_temp_read,
     .write = weather_temp_write, .desc = &desc_temp_c, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "feels", .type = TIKU_VFS_FILE, .read = weather_feels_read,
     .write = weather_feels_write, .desc = &desc_temp_c, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "high", .type = TIKU_VFS_FILE, .read = weather_high_read,
     .write = weather_high_write, .desc = &desc_temp_c, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "low", .type = TIKU_VFS_FILE, .read = weather_low_read,
     .write = weather_low_write, .desc = &desc_temp_c, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "condition", .type = TIKU_VFS_FILE, .read = weather_cond_read,
     .write = weather_cond_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "humidity", .type = TIKU_VFS_FILE, .read = weather_hum_read,
     .write = weather_hum_write, .desc = &desc_pct, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "wind", .type = TIKU_VFS_FILE, .read = weather_wind_read,
     .write = weather_wind_write, .desc = &desc_wind, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "unit", .type = TIKU_VFS_FILE, .read = weather_unit_read,
     .write = weather_unit_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "updated", .type = TIKU_VFS_FILE, .read = weather_upd_read,
     .write = weather_upd_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "forecast", .type = TIKU_VFS_FILE, .read = weather_fc_read,
     .write = weather_fc_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "hourly_open", .type = TIKU_VFS_FILE, .read = weather_hopen_read,
     .write = weather_hopen_write, .desc = &desc_bool, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "hourly", .type = TIKU_VFS_FILE, .read = weather_hr_read,
     .write = weather_hr_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "summary", .type = TIKU_VFS_FILE, .read = weather_sum_read,
     .desc = &desc_str}
#if SURFACE_NET_PREFS
    , {.name = "radar", .type = TIKU_VFS_FILE, .read = weather_radar_read, .desc = &desc_str}
#endif
};

static const tiku_vfs_node_t stocks_children[] = {
    {.name = "open", .type = TIKU_VFS_FILE, .read = stocks_open_read,
     .write = stocks_open_write, .desc = &desc_bool, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "title", .type = TIKU_VFS_FILE, .read = stocks_title_read,
     .write = stocks_title_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "status", .type = TIKU_VFS_FILE, .read = stocks_status_read,
     .write = stocks_status_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "mode", .type = TIKU_VFS_FILE, .read = stocks_mode_read,
     .write = stocks_mode_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "expanded", .type = TIKU_VFS_FILE, .read = stocks_exp_read,
     .write = stocks_exp_write, .desc = &desc_bool, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "indices", .type = TIKU_VFS_FILE, .read = stocks_idx_read,
     .write = stocks_idx_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "watchlist", .type = TIKU_VFS_FILE, .read = stocks_watch_read,
     .write = stocks_watch_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "quote", .type = TIKU_VFS_FILE, .write = stocks_quote_write,
     .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "summary", .type = TIKU_VFS_FILE, .read = stocks_sum_read,
     .desc = &desc_str}
};

#if !SURFACE_EXTERNAL_WIDGETS
static const tiku_vfs_node_t pomodoro_children[] = {
    {.name = "open", .type = TIKU_VFS_FILE, .read = pomo_open_read,
     .write = pomo_open_write, .desc = &desc_bool, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "mode", .type = TIKU_VFS_FILE, .read = pomo_mode_read,
     .write = pomo_mode_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "state", .type = TIKU_VFS_FILE, .read = pomo_state_read,
     .write = pomo_state_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "remaining", .type = TIKU_VFS_FILE, .read = pomo_rem_read,
     .write = pomo_rem_write, .desc = &desc_id, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "completed", .type = TIKU_VFS_FILE, .read = pomo_done_read,
     .write = pomo_done_write, .desc = &desc_id, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "summary", .type = TIKU_VFS_FILE, .read = pomo_sum_read,
     .desc = &desc_str}
};

static const tiku_vfs_node_t worldclock_children[] = {
    {.name = "open", .type = TIKU_VFS_FILE, .read = wclk_open_read,
     .write = wclk_open_write, .desc = &desc_bool, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "format", .type = TIKU_VFS_FILE, .read = wclk_fmt_read,
     .write = wclk_fmt_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "cities", .type = TIKU_VFS_FILE, .read = wclk_cities_read,
     .write = wclk_cities_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "summary", .type = TIKU_VFS_FILE, .read = wclk_sum_read,
     .desc = &desc_str}
};

static const tiku_vfs_node_t timer_children[] = {
    {.name = "open", .type = TIKU_VFS_FILE, .read = tmr_open_read,
     .write = tmr_open_write, .desc = &desc_bool, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "slots", .type = TIKU_VFS_FILE, .read = tmr_slots_read,
     .desc = &desc_str},
    {.name = "set", .type = TIKU_VFS_FILE, .write = tmr_set_write,
     .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "action", .type = TIKU_VFS_FILE, .write = tmr_act_write,
     .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "summary", .type = TIKU_VFS_FILE, .read = tmr_sum_read,
     .desc = &desc_str}
};

static const tiku_vfs_node_t stopwatch_children[] = {
    {.name = "open", .type = TIKU_VFS_FILE, .read = sw_open_read,
     .write = sw_open_write, .desc = &desc_bool, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "state", .type = TIKU_VFS_FILE, .read = sw_state_read,
     .write = sw_state_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "elapsed_ms", .type = TIKU_VFS_FILE, .read = sw_elap_read,
     .desc = &desc_id},
    {.name = "laps", .type = TIKU_VFS_FILE, .read = sw_laps_read,
     .desc = &desc_str},
    {.name = "summary", .type = TIKU_VFS_FILE, .read = sw_sum_read,
     .desc = &desc_str}
};

static const tiku_vfs_node_t todo_children[] = {
    {.name = "open", .type = TIKU_VFS_FILE, .read = todo_open_read,
     .write = todo_open_write, .desc = &desc_bool, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "items", .type = TIKU_VFS_FILE, .read = todo_items_read,
     .write = todo_items_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "add", .type = TIKU_VFS_FILE, .write = todo_add_write,
     .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "toggle", .type = TIKU_VFS_FILE, .write = todo_tog_write,
     .desc = &desc_id, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "clear_done", .type = TIKU_VFS_FILE, .write = todo_clr_write,
     .desc = &desc_bool, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "summary", .type = TIKU_VFS_FILE, .read = todo_sum_read,
     .desc = &desc_str}
};

static const tiku_vfs_node_t counter_children[] = {
    {.name = "open", .type = TIKU_VFS_FILE, .read = cnt_open_read,
     .write = cnt_open_write, .desc = &desc_bool, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "active", .type = TIKU_VFS_FILE, .read = cnt_act_read,
     .write = cnt_act_write, .desc = &desc_id, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "value", .type = TIKU_VFS_FILE, .read = cnt_val_read,
     .write = cnt_val_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "goal", .type = TIKU_VFS_FILE, .read = cnt_goal_read,
     .write = cnt_goal_write, .desc = &desc_id, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "slots", .type = TIKU_VFS_FILE, .read = cnt_slots_read,
     .write = cnt_slots_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "summary", .type = TIKU_VFS_FILE, .read = cnt_sum_read,
     .desc = &desc_str}
};

static const tiku_vfs_node_t sketch_children[] = {
    {.name = "open", .type = TIKU_VFS_FILE, .read = sk_open_read,
     .write = sk_open_write, .desc = &desc_bool, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "color", .type = TIKU_VFS_FILE, .read = sk_col_read,
     .write = sk_col_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "brush", .type = TIKU_VFS_FILE, .read = sk_br_read,
     .write = sk_br_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "strokes", .type = TIKU_VFS_FILE, .read = sk_str_read,
     .desc = &desc_id},
    {.name = "clear", .type = TIKU_VFS_FILE, .write = sk_clr_write,
     .desc = &desc_bool, .req_cap = TIKU_VFS_CAP_SYS}
};

static const tiku_vfs_node_t media_children[] = {
    {.name = "open", .type = TIKU_VFS_FILE, .read = med_open_read,
     .write = med_open_write, .desc = &desc_bool, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "title", .type = TIKU_VFS_FILE, .read = med_title_read,
     .write = med_title_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "artist", .type = TIKU_VFS_FILE, .read = med_art_read,
     .write = med_art_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "state", .type = TIKU_VFS_FILE, .read = med_st_read,
     .write = med_st_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "progress", .type = TIKU_VFS_FILE, .read = med_prog_read,
     .write = med_prog_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "volume", .type = TIKU_VFS_FILE, .read = med_vol_read,
     .write = med_vol_write, .desc = &desc_pct, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "command", .type = TIKU_VFS_FILE, .read = med_cmd_read,
     .write = med_cmd_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "summary", .type = TIKU_VFS_FILE, .read = med_sum_read,
     .desc = &desc_str}
};

static const tiku_vfs_node_t smarthome_children[] = {
    {.name = "open", .type = TIKU_VFS_FILE, .read = home_open_read,
     .write = home_open_write, .desc = &desc_bool, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "room", .type = TIKU_VFS_FILE, .read = home_room_read,
     .write = home_room_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "climate", .type = TIKU_VFS_FILE, .read = home_clim_read,
     .write = home_clim_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "devices", .type = TIKU_VFS_FILE, .read = home_dev_read,
     .write = home_dev_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "toggle", .type = TIKU_VFS_FILE, .write = home_tog_write,
     .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "summary", .type = TIKU_VFS_FILE, .read = home_sum_read,
     .desc = &desc_str}
};

static const tiku_vfs_node_t telemetry_children[] = {
    {.name = "open", .type = TIKU_VFS_FILE, .read = tele_open_read,
     .write = tele_open_write, .desc = &desc_bool, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "channel", .type = TIKU_VFS_FILE, .read = tele_ch_read,
     .write = tele_ch_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "label", .type = TIKU_VFS_FILE, .read = tele_lbl_read,
     .write = tele_lbl_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "unit", .type = TIKU_VFS_FILE, .read = tele_unit_read,
     .write = tele_unit_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "value", .type = TIKU_VFS_FILE, .read = tele_val_read,
     .desc = &desc_str},
    {.name = "push", .type = TIKU_VFS_FILE, .write = tele_push_write,
     .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "clear", .type = TIKU_VFS_FILE, .write = tele_clr_write,
     .desc = &desc_bool, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "summary", .type = TIKU_VFS_FILE, .read = tele_sum_read,
     .desc = &desc_str}
};

static const tiku_vfs_node_t dengue_children[] = {
    {.name = "open", .type = TIKU_VFS_FILE, .read = dengue_open_read,
     .write = dengue_open_write, .desc = &desc_bool, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "postal", .type = TIKU_VFS_FILE, .read = dengue_postal_read,
     .write = dengue_postal_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "area", .type = TIKU_VFS_FILE, .read = dengue_area_read,
     .desc = &desc_str},
    {.name = "nearest_name", .type = TIKU_VFS_FILE, .read = dengue_near_name_read,
     .desc = &desc_str},
    {.name = "nearest_dist_m", .type = TIKU_VFS_FILE, .read = dengue_near_dist_read,
     .desc = &desc_id},
    {.name = "nearest_cases", .type = TIKU_VFS_FILE, .read = dengue_near_cases_read,
     .desc = &desc_count},
    {.name = "active_clusters", .type = TIKU_VFS_FILE, .read = dengue_active_read,
     .desc = &desc_count},
    {.name = "red_clusters", .type = TIKU_VFS_FILE, .read = dengue_red_read,
     .desc = &desc_count},
    {.name = "cases_now", .type = TIKU_VFS_FILE, .read = dengue_now_read,
     .write = dengue_now_write, .desc = &desc_count, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "cases_prev_week", .type = TIKU_VFS_FILE, .read = dengue_prev_read,
     .write = dengue_prev_write, .desc = &desc_count, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "cases_year", .type = TIKU_VFS_FILE, .read = dengue_year_read,
     .write = dengue_year_write, .desc = &desc_count, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "updated", .type = TIKU_VFS_FILE, .read = dengue_upd_read,
     .write = dengue_upd_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "clusters", .type = TIKU_VFS_FILE, .write = dengue_clusters_write,
     .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "summary", .type = TIKU_VFS_FILE, .read = dengue_sum_read,
     .desc = &desc_str}
};
#endif

#if SURFACE_NET_PREFS
static const tiku_vfs_node_t web_children[] = {
    {.name = "open", .type = TIKU_VFS_FILE, .read = web_open_read,
     .write = web_open_write, .desc = &desc_bool, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "url", .type = TIKU_VFS_FILE, .read = web_url_read,
     .write = web_url_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "refresh_min", .type = TIKU_VFS_FILE, .read = web_refresh_read,
     .write = web_refresh_write, .desc = &desc_count, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "reload", .type = TIKU_VFS_FILE, .write = web_reload_write,
     .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "launch", .type = TIKU_VFS_FILE, .write = web_launch_write,
     .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "status", .type = TIKU_VFS_FILE, .read = web_status_read,
     .desc = &desc_str},
    {.name = "summary", .type = TIKU_VFS_FILE, .read = web_sum_read,
     .desc = &desc_str}
};

static const tiku_vfs_node_t news_children[] = {
    {.name = "open", .type = TIKU_VFS_FILE, .read = news_open_read,
     .write = news_open_write, .desc = &desc_bool, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "url", .type = TIKU_VFS_FILE, .read = news_url_read,
     .write = news_url_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "source", .type = TIKU_VFS_FILE, .read = news_src_read,
     .write = news_src_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "refresh_min", .type = TIKU_VFS_FILE, .read = news_refresh_read,
     .write = news_refresh_write, .desc = &desc_count, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "large", .type = TIKU_VFS_FILE, .read = news_large_read,
     .write = news_large_write, .desc = &desc_bool, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "open_news", .type = TIKU_VFS_FILE, .read = news_open_news_read,
     .write = news_open_news_write, .desc = &desc_bool, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "reload", .type = TIKU_VFS_FILE, .write = news_reload_write,
     .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "launch", .type = TIKU_VFS_FILE, .write = news_launch_write,
     .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "status", .type = TIKU_VFS_FILE, .read = news_status_read,
     .desc = &desc_str}
};

/* The News reader, apart from the News widget. */
static const tiku_vfs_node_t reader_children[] = {
    {.name = "state", .type = TIKU_VFS_FILE, .read = news_state_read, .desc = &desc_str}
};
#endif

#if SURFACE_RADIO
static const tiku_vfs_node_t radio_children[] = {
    {.name = "open", .type = TIKU_VFS_FILE, .read = radio_open_read,
     .write = radio_open_write, .desc = &desc_bool, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "playing", .type = TIKU_VFS_FILE, .read = radio_playing_read,
     .write = radio_playing_write, .desc = &desc_bool, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "station", .type = TIKU_VFS_FILE, .read = radio_station_read,
     .write = radio_station_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "volume", .type = TIKU_VFS_FILE, .read = radio_volume_read,
     .write = radio_volume_write, .desc = &desc_pct, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "title", .type = TIKU_VFS_FILE, .read = radio_title_read, .desc = &desc_str},
    {.name = "status", .type = TIKU_VFS_FILE, .read = radio_status_read, .desc = &desc_str},
    {.name = "countries", .type = TIKU_VFS_FILE, .read = radio_countries_read,
     .write = radio_countries_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS}
};
#endif

static const tiku_vfs_node_t widgets_children[] = {
    {.name = "snap", .type = TIKU_VFS_FILE, .write = widgets_snap_write,
     .desc = &desc_bool, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "snap_on_release", .type = TIKU_VFS_FILE, .read = widgets_drop_read,
     .write = widgets_drop_write, .desc = &desc_bool,
     .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "auto_snap", .type = TIKU_VFS_FILE, .read = widgets_autosnap_read,
     .write = widgets_autosnap_write, .desc = &desc_bool,
     .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "snap_on_enter", .type = TIKU_VFS_FILE, .read = widgets_enter_read,
     .write = widgets_enter_write, .desc = &desc_bool,
     .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "on_desktop", .type = TIKU_VFS_FILE, .read = widgets_desk_read,
     .write = widgets_desk_write, .desc = &desc_bool,
     .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "screen", .type = TIKU_VFS_FILE, .read = widgets_screen_read,
     .write = widgets_screen_write, .desc = &desc_id,
     .req_cap = TIKU_VFS_CAP_SYS},
#if SURFACE_NET_PREFS
    {.name = "web", .type = TIKU_VFS_DIR,
     .children = web_children,
     .child_count = sizeof web_children / sizeof web_children[0]},
    {.name = "news", .type = TIKU_VFS_DIR,
     .children = news_children,
     .child_count = sizeof news_children / sizeof news_children[0]},
#endif
#if SURFACE_RADIO
    {.name = "radio", .type = TIKU_VFS_DIR,
     .children = radio_children,
     .child_count = sizeof radio_children / sizeof radio_children[0]},
#endif
    {.name = "clock", .type = TIKU_VFS_DIR,
     .children = clock_children,
     .child_count = sizeof clock_children / sizeof clock_children[0]},
    {.name = "calendar", .type = TIKU_VFS_DIR,
     .children = cal_children,
     .child_count = sizeof cal_children / sizeof cal_children[0]},
    {.name = "notes", .type = TIKU_VFS_DIR,
     .children = notes_children,
     .child_count = sizeof notes_children / sizeof notes_children[0]},
    {.name = "weather", .type = TIKU_VFS_DIR,
     .children = weather_children,
     .child_count = sizeof weather_children / sizeof weather_children[0]},
    {.name = "stocks", .type = TIKU_VFS_DIR,
     .children = stocks_children,
     .child_count = sizeof stocks_children / sizeof stocks_children[0]}
#if !SURFACE_EXTERNAL_WIDGETS
    , {.name = "slideshow", .type = TIKU_VFS_DIR,
     .children = slideshow_children,
     .child_count = sizeof slideshow_children / sizeof slideshow_children[0]},
    {.name = "dengue", .type = TIKU_VFS_DIR,
     .children = dengue_children,
     .child_count = sizeof dengue_children / sizeof dengue_children[0]},
    {.name = "pomodoro", .type = TIKU_VFS_DIR,
     .children = pomodoro_children,
     .child_count = sizeof pomodoro_children / sizeof pomodoro_children[0]},
    {.name = "worldclock", .type = TIKU_VFS_DIR,
     .children = worldclock_children,
     .child_count = sizeof worldclock_children / sizeof worldclock_children[0]},
    {.name = "timer", .type = TIKU_VFS_DIR,
     .children = timer_children,
     .child_count = sizeof timer_children / sizeof timer_children[0]},
    {.name = "stopwatch", .type = TIKU_VFS_DIR,
     .children = stopwatch_children,
     .child_count = sizeof stopwatch_children / sizeof stopwatch_children[0]},
    {.name = "todo", .type = TIKU_VFS_DIR,
     .children = todo_children,
     .child_count = sizeof todo_children / sizeof todo_children[0]},
    {.name = "counter", .type = TIKU_VFS_DIR,
     .children = counter_children,
     .child_count = sizeof counter_children / sizeof counter_children[0]},
    {.name = "sketch", .type = TIKU_VFS_DIR,
     .children = sketch_children,
     .child_count = sizeof sketch_children / sizeof sketch_children[0]},
    {.name = "media", .type = TIKU_VFS_DIR,
     .children = media_children,
     .child_count = sizeof media_children / sizeof media_children[0]},
    {.name = "smarthome", .type = TIKU_VFS_DIR,
     .children = smarthome_children,
     .child_count = sizeof smarthome_children / sizeof smarthome_children[0]},
    {.name = "telemetry", .type = TIKU_VFS_DIR,
     .children = telemetry_children,
     .child_count = sizeof telemetry_children / sizeof telemetry_children[0]}
#endif
};

#if SURFACE_NET_PREFS
static const tiku_vfs_node_t sync_weather_children[] = {
    {.name = "mode", .type = TIKU_VFS_FILE, .read = sync_w_mode_read,
     .write = sync_w_mode_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "effective_mode", .type = TIKU_VFS_FILE, .read = sync_w_eff_read,
     .desc = &desc_str},
    {.name = "location", .type = TIKU_VFS_FILE, .read = sync_w_loc_read,
     .write = sync_w_loc_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "seq", .type = TIKU_VFS_FILE, .read = sync_w_seq_read,
     .desc = &desc_id},
    {.name = "state", .type = TIKU_VFS_FILE, .read = sync_w_st_read,
     .desc = &desc_str},
    {.name = "last_source", .type = TIKU_VFS_FILE, .read = sync_w_src_read,
     .desc = &desc_str},
    {.name = "last_success", .type = TIKU_VFS_FILE, .read = sync_w_succ_read,
     .desc = &desc_id},
    {.name = "age_sec", .type = TIKU_VFS_FILE, .read = sync_w_age_read,
     .desc = &desc_id},
    {.name = "last_error", .type = TIKU_VFS_FILE, .read = sync_w_err_read,
     .desc = &desc_str}
};

static const tiku_vfs_node_t sync_stocks_children[] = {
    {.name = "mode", .type = TIKU_VFS_FILE, .read = sync_s_mode_read,
     .write = sync_s_mode_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "effective_mode", .type = TIKU_VFS_FILE, .read = sync_s_eff_read,
     .desc = &desc_str},
    {.name = "symbols", .type = TIKU_VFS_FILE, .read = sync_s_sym_read,
     .write = sync_s_sym_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "seq", .type = TIKU_VFS_FILE, .read = sync_s_seq_read,
     .desc = &desc_id},
    {.name = "state", .type = TIKU_VFS_FILE, .read = sync_s_st_read,
     .desc = &desc_str},
    {.name = "last_source", .type = TIKU_VFS_FILE, .read = sync_s_src_read,
     .desc = &desc_str},
    {.name = "last_success", .type = TIKU_VFS_FILE, .read = sync_s_succ_read,
     .desc = &desc_id},
    {.name = "age_sec", .type = TIKU_VFS_FILE, .read = sync_s_age_read,
     .desc = &desc_id},
    {.name = "last_error", .type = TIKU_VFS_FILE, .read = sync_s_err_read,
     .desc = &desc_str}
};

#if !SURFACE_EXTERNAL_WIDGETS
static const tiku_vfs_node_t sync_dengue_children[] = {
    {.name = "mode", .type = TIKU_VFS_FILE, .read = sync_d_mode_read,
     .write = sync_d_mode_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "effective_mode", .type = TIKU_VFS_FILE, .read = sync_d_eff_read,
     .desc = &desc_str},
    {.name = "postal", .type = TIKU_VFS_FILE, .read = sync_d_postal_read,
     .write = sync_d_postal_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "seq", .type = TIKU_VFS_FILE, .read = sync_d_seq_read,
     .desc = &desc_id},
    {.name = "state", .type = TIKU_VFS_FILE, .read = sync_d_st_read,
     .desc = &desc_str},
    {.name = "last_source", .type = TIKU_VFS_FILE, .read = sync_d_src_read,
     .desc = &desc_str},
    {.name = "last_success", .type = TIKU_VFS_FILE, .read = sync_d_succ_read,
     .desc = &desc_id},
    {.name = "age_sec", .type = TIKU_VFS_FILE, .read = sync_d_age_read,
     .desc = &desc_id},
    {.name = "last_error", .type = TIKU_VFS_FILE, .read = sync_d_err_read,
     .desc = &desc_str}
};
#endif

static const tiku_vfs_node_t sync_children[] = {
    {.name = "mode", .type = TIKU_VFS_FILE, .read = sync_mode_read,
     .write = sync_mode_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "interval", .type = TIKU_VFS_FILE, .read = sync_interval_read,
     .write = sync_interval_write, .desc = &desc_id, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "config_rev", .type = TIKU_VFS_FILE, .read = sync_rev_read,
     .desc = &desc_id},
    {.name = "refresh", .type = TIKU_VFS_FILE, .write = sync_refresh_write,
     .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "weather", .type = TIKU_VFS_DIR,
     .children = sync_weather_children,
     .child_count = sizeof sync_weather_children / sizeof sync_weather_children[0]},
    {.name = "stocks", .type = TIKU_VFS_DIR,
     .children = sync_stocks_children,
     .child_count = sizeof sync_stocks_children / sizeof sync_stocks_children[0]}
#if !SURFACE_EXTERNAL_WIDGETS
    , {.name = "dengue", .type = TIKU_VFS_DIR,
     .children = sync_dengue_children,
     .child_count = sizeof sync_dengue_children / sizeof sync_dengue_children[0]}
#endif
};
#endif
#endif

static const tiku_vfs_node_t children[] = {
    {.name = "status", .type = TIKU_VFS_FILE, .read = status_read, .desc = &desc_str},
#ifdef SURFACE_BUILD_RECORD
    {.name = "build", .type = TIKU_VFS_FILE, .read = build_read, .desc = &desc_str},
#endif
    {.name = "psram_free", .type = TIKU_VFS_FILE, .read = free_read, .desc = &desc_bytes},
    {.name = "touch", .type = TIKU_VFS_FILE, .read = input_read, .desc = &desc_str},
    {.name = "touchlog", .type = TIKU_VFS_FILE, .read = touchlog_read, .desc = &desc_str},
    {.name = "calibration", .type = TIKU_VFS_FILE, .read = calibration_read,
     .write = calibration_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "display", .type = TIKU_VFS_FILE, .read = display_read, .desc = &desc_str},
    {.name = "timing", .type = TIKU_VFS_FILE, .read = timing_read, .desc = &desc_str},
#if SURFACE_NATIVE_DESKTOP
    {.name = "input_timing", .type = TIKU_VFS_FILE, .read = input_timing_read, .desc = &desc_str},
    {.name = "trace", .type = TIKU_VFS_FILE, .read = trace_read, .desc = &desc_str},
    {.name = "capture", .type = TIKU_VFS_FILE, .read = capture_read, .desc = &desc_str},
    {.name = "screen", .type = TIKU_VFS_FILE, .read = screen_read, .desc = &desc_str},
    {.name = "memory", .type = TIKU_VFS_FILE, .read = memory_read, .desc = &desc_str},
    {.name = "touch_magnifier", .type = TIKU_VFS_FILE, .read = touch_mag_read,
     .write = touch_mag_write, .desc = &desc_bool, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "keyboard", .type = TIKU_VFS_FILE, .read = keyboard_read, .desc = &desc_bool},
    {.name = "theme", .type = TIKU_VFS_FILE, .read = theme_read,
     .write = theme_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "widget_mode", .type = TIKU_VFS_FILE, .read = widget_mode_read,
     .write = widget_mode_write, .desc = &desc_bool, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "wallpaper", .type = TIKU_VFS_FILE, .read = wallpaper_read,
     .write = wallpaper_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "wallpapers", .type = TIKU_VFS_FILE, .read = wallpapers_read, .desc = &desc_str},
    {.name = "clipboard", .type = TIKU_VFS_FILE, .read = clipboard_read,
     .write = clipboard_write, .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "notify", .type = TIKU_VFS_FILE, .write = notify_write,
     .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "launch", .type = TIKU_VFS_FILE, .read = launch_read,
     .write = launch_write, .desc = &desc_launch, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "open", .type = TIKU_VFS_FILE, .write = open_write,
     .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "screenshot", .type = TIKU_VFS_FILE, .write = screenshot_write,
     .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "deskbar", .type = TIKU_VFS_DIR,
     .children = deskbar_children,
     .child_count = sizeof deskbar_children / sizeof deskbar_children[0]},
    {.name = "font", .type = TIKU_VFS_DIR,
     .children = font_children,
     .child_count = sizeof font_children / sizeof font_children[0]},
    {.name = "mouse", .type = TIKU_VFS_DIR,
     .children = mouse_children,
     .child_count = sizeof mouse_children / sizeof mouse_children[0]},
    {.name = "prefs", .type = TIKU_VFS_DIR,
     .children = prefs_children,
     .child_count = sizeof prefs_children / sizeof prefs_children[0]},
    {.name = "settings", .type = TIKU_VFS_DIR,
     .children = settings_children,
     .child_count = sizeof settings_children / sizeof settings_children[0]},
    {.name = "windows", .type = TIKU_VFS_DIR,
     .children = windows_children,
     .child_count = sizeof windows_children / sizeof windows_children[0],
     .dyn = &windows_dyn},
    {.name = "widgets", .type = TIKU_VFS_DIR,
     .children = widgets_children,
     .child_count = sizeof widgets_children / sizeof widgets_children[0]},
#if SURFACE_NET_PREFS
    {.name = "net", .type = TIKU_VFS_DIR,
     .children = surface_net_children,
     .child_count = sizeof surface_net_children / sizeof surface_net_children[0]},
    {.name = "sync", .type = TIKU_VFS_DIR,
     .children = sync_children,
     .child_count = sizeof sync_children / sizeof sync_children[0]},
    {.name = "news", .type = TIKU_VFS_DIR,
     .children = reader_children,
     .child_count = sizeof reader_children / sizeof reader_children[0]},
#endif
#if !defined(TIKU_BOARD_EK_RA8P1) && !defined(TIKU_P4X_PSRAM_BOOT)
    {.name = "queues", .type = TIKU_VFS_FILE, .read = surface_program_queue_status, .desc = &desc_str},
    {.name = "program", .type = TIKU_VFS_FILE, .read = surface_basic_window_status, .desc = &desc_str},
#endif
#endif
#if SURFACE_FIXTURE_SOURCE
    {.name = "fixture", .type = TIKU_VFS_FILE, .read = surface_fixture_read, .desc = &desc_str},
#endif
#if SURFACE_PACKAGES
    {.name = "packages", .type = TIKU_VFS_FILE, .read = surface_packages_read, .desc = &desc_str},
    {.name = "package_store", .type = TIKU_VFS_FILE, .read = surface_package_store_read,
     .desc = &desc_str},
#endif
    {.name = "control", .type = TIKU_VFS_FILE, .write = control_write,
     .desc = &desc_str, .req_cap = TIKU_VFS_CAP_SYS}
};
static const tiku_vfs_node_t root = {
    .name = "surface", .type = TIKU_VFS_DIR,
    .children = children, .child_count = sizeof children / sizeof children[0]
};

const struct tiku_vfs_node *tiku_application_vfs_get(void)
{ return &root; }
