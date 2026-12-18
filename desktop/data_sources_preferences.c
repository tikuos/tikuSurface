/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * data_sources_preferences.c - Data source preferences
 *
 * Configures the update policy, locations, stock symbols and refresh interval
 * for Weather, Stocks and Dengue through /surface/sync.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "data_sources_preferences.h"
#include "data_sources.h"
#include "tiku_dialog.h"
#include "tiku_field.h"
#include "tiku_field_event.h"
#include "tiku_font.h"
#include "tiku_gfx.h"
#include "tiku_iconpaint.h"
#include "tiku_msg.h"
#include "tiku_posix.h"
#include "tiku_remote.h"
#include "tiku_ui.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

#define DS_WIN_W      560
#if SURFACE_EXTERNAL_WIDGETS
#define DS_FEED_N     2
#define DS_WIN_H      340
#else
#define DS_FEED_N     3
#define DS_WIN_H      452
#endif
#define DS_PAD        8
#define DS_POLL_US    300000

/*---------------------------------------------------------------------------*/
/* PRIVATE TYPES                                                             */
/*---------------------------------------------------------------------------*/

enum {
    DS_FIELD_NONE   = -1,
    DS_FIELD_LOC    = 0,
    DS_FIELD_SYM    = 1,
#if !SURFACE_EXTERNAL_WIDGETS
    DS_FIELD_POSTAL = 2,
#endif
    DS_FIELD_COUNT  = DS_FEED_N
};

enum {
    DS_SEG_NONE     = -1,
    DS_SEG_GLOBAL   = 0,
    DS_SEG_INTERVAL = 1,
    DS_SEG_WMODE    = 2,
    DS_SEG_SMODE    = 3,
#if !SURFACE_EXTERNAL_WIDGETS
    DS_SEG_DMODE    = 4,
    DS_SEG_COUNT    = 5
#else
    DS_SEG_COUNT    = 4
#endif
};

enum {
    CTL_GLOBAL_BASE   = 10, /**< +0..2 */
    CTL_INTERVAL_BASE = 20, /**< +0..4 */
    CTL_WMODE_BASE    = 30, /**< +0..3 */
    CTL_SMODE_BASE    = 40, /**< +0..3 */
    CTL_DMODE_BASE    = 60, /**< +0..3 */
    CTL_LOC_SAVE      = 50,
    CTL_W_REFRESH     = 51,
    CTL_SYM_SAVE      = 52,
    CTL_S_REFRESH     = 53,
    CTL_POSTAL_SAVE   = 54,
    CTL_D_REFRESH     = 55
};

typedef struct {
    char     global_mode[16];
    uint32_t interval_sec;
    uint32_t config_rev;
    struct {
        char     mode[16];
        char     effective[16];
        char     target[SURFACE_SYNC_SYM_MAX];
        char     state[16];
        char     last_source[16];
        uint32_t seq;
        uint32_t last_success;
        uint32_t age_sec;
        char     last_error[SURFACE_SYNC_ERR_MAX];
    } feed[3];
} ds_snap_t;

typedef struct {
    const tiku_app_services_t *services;
    uint32_t                   id;
    int                        w, h;
    tiku_dialog_t              dialog;
    ds_snap_t                  snap;
    int                        snap_valid;
    int64_t                    last_poll_us;
    char                       notice[80];
    tiku_field_t               fields[DS_FIELD_COUNT];
    tiku_field_input_t         finputs[DS_FIELD_COUNT];
    int                        focus_field;
    int                        text_focus_sent;
    int                        fields_seeded;
    int                        press_seg;
    int                        press_idx;
} ds_prefs_t;

typedef struct {
    tiku_rect_t header;
    tiku_rect_t seg[DS_SEG_COUNT];
    tiku_rect_t box[3];
    tiku_rect_t r_refresh[3];
    tiku_rect_t r_save[3];
    tiku_rect_t field_rect[DS_FIELD_COUNT];
    tiku_rect_t footer;
} ds_layout_t;

/*---------------------------------------------------------------------------*/
/* PRIVATE FUNCTIONS                                                         */
/*---------------------------------------------------------------------------*/

static void trim_ws(char *s)
{
    size_t n = strlen(s);
    while (n > 0u && (s[n - 1u] == '\n' || s[n - 1u] == '\r' ||
                      s[n - 1u] == ' ' || s[n - 1u] == '\t')) {
        s[--n] = '\0';
    }
}

static int vfs_read_str(const char *path, char *out, size_t cap)
{
    int fd;
    size_t total = 0u;
    if (out == NULL || cap == 0u) return -1;
    out[0] = '\0';
    fd = tiku_posix_open(path, O_RDONLY);
    if (fd < 0) return -1;
    while (total + 1u < cap) {
        ssize_t r = tiku_posix_read(fd, out + total, cap - 1u - total);
        if (r <= 0) break;
        total += (size_t)r;
    }
    (void)tiku_posix_close(fd);
    out[total] = '\0';
    trim_ws(out);
    return (int)total;
}

static uint32_t vfs_read_u32(const char *path)
{
    char buf[24];
    if (vfs_read_str(path, buf, sizeof buf) <= 0) return 0u;
    return (uint32_t)strtoul(buf, NULL, 10);
}

static int vfs_write_str(const char *path, const char *val)
{
    int fd;
    ssize_t w;
    size_t len;

    if (path == NULL || val == NULL) return -1;
    len = strlen(val);
    fd = tiku_posix_open(path, O_WRONLY);
    if (fd < 0) return -1;
    w = tiku_posix_write(fd, val, len);
    (void)tiku_posix_close(fd);
    return (w == (ssize_t)len) ? 0 : -1;
}

static void sync_text_focus(ds_prefs_t *st, int field)
{
    int active = (field != DS_FIELD_NONE);
    st->focus_field = field;
    if (st->text_focus_sent != active) {
        st->text_focus_sent = active;
#ifdef TIKU_MSG_TEXT_FOCUS
        (void)tiku_app_text_focus(st->services, st->id, active);
#endif
    }
}

static void request_redraw(ds_prefs_t *st)
{
    if (st->services && st->services->redraw && st->id) {
        st->services->redraw(st->services->ctx, st->id);
    }
}

static void refresh_snapshot(ds_prefs_t *st)
{
    ds_snap_t next;
    static const char *const feeds[3] = { "weather", "stocks", "dengue" };
    static const char *const targets[3] = { "location", "symbols", "postal" };

    memset(&next, 0, sizeof next);
    if (vfs_read_str("/surface/sync/mode", next.global_mode,
                     sizeof next.global_mode) <= 0) {
        snprintf(next.global_mode, sizeof next.global_mode, "manual");
    }
    next.interval_sec = vfs_read_u32("/surface/sync/interval");
    next.config_rev = vfs_read_u32("/surface/sync/config_rev");

    for (int i = 0; i < DS_FEED_N; i++) {
        char p[64];
        snprintf(p, sizeof p, "/surface/sync/%s/mode", feeds[i]);
        (void)vfs_read_str(p, next.feed[i].mode, sizeof next.feed[i].mode);
        snprintf(p, sizeof p, "/surface/sync/%s/effective_mode", feeds[i]);
        (void)vfs_read_str(p, next.feed[i].effective, sizeof next.feed[i].effective);
        snprintf(p, sizeof p, "/surface/sync/%s/%s", feeds[i], targets[i]);
        (void)vfs_read_str(p, next.feed[i].target, sizeof next.feed[i].target);
        snprintf(p, sizeof p, "/surface/sync/%s/state", feeds[i]);
        (void)vfs_read_str(p, next.feed[i].state, sizeof next.feed[i].state);
        snprintf(p, sizeof p, "/surface/sync/%s/last_source", feeds[i]);
        (void)vfs_read_str(p, next.feed[i].last_source, sizeof next.feed[i].last_source);
        snprintf(p, sizeof p, "/surface/sync/%s/seq", feeds[i]);
        next.feed[i].seq = vfs_read_u32(p);
        snprintf(p, sizeof p, "/surface/sync/%s/last_success", feeds[i]);
        next.feed[i].last_success = vfs_read_u32(p);
        snprintf(p, sizeof p, "/surface/sync/%s/age_sec", feeds[i]);
        next.feed[i].age_sec = vfs_read_u32(p);
        snprintf(p, sizeof p, "/surface/sync/%s/last_error", feeds[i]);
        (void)vfs_read_str(p, next.feed[i].last_error, sizeof next.feed[i].last_error);
    }

    if (!st->fields_seeded) {
        for (int i = 0; i < DS_FIELD_COUNT; i++) {
            tiku_field_start(&st->fields[i], next.feed[i].target);
            tiku_field_input_init(&st->finputs[i]);
        }
        st->fields_seeded = 1;
    }

    st->snap = next;
    st->snap_valid = 1;
}

static void compute_layout(ds_prefs_t *st, ds_layout_t *L)
{
    static const int ref_ids[3]  = { CTL_W_REFRESH, CTL_S_REFRESH, CTL_D_REFRESH };
    static const int save_ids[3] = { CTL_LOC_SAVE, CTL_SYM_SAVE, CTL_POSTAL_SAVE };
    static const int seg_ids[3]  = { DS_SEG_WMODE, DS_SEG_SMODE,
#if !SURFACE_EXTERNAL_WIDGETS
                                     DS_SEG_DMODE
#else
                                     DS_SEG_SMODE
#endif
    };
    int x = DS_PAD;
    int bw = st->w - 2 * DS_PAD;
    int y = DS_PAD;

    memset(L, 0, sizeof *L);
    tiku_dialog_begin(&st->dialog, TIKU_DIALOG_NONE, TIKU_DIALOG_NONE);

    L->header = (tiku_rect_t){ x, y, bw, 28 };
    y += 32;

    L->seg[DS_SEG_GLOBAL] = (tiku_rect_t){ x + 124, y, 276, 22 };
    y += 26;

    L->seg[DS_SEG_INTERVAL] = (tiku_rect_t){ x + 124, y, 304, 22 };
    y += 28;

    for (int i = 0; i < DS_FEED_N; i++) {
        L->box[i] = (tiku_rect_t){ x, y, bw, 106 };
        L->seg[seg_ids[i]] = (tiku_rect_t){ x + 8, y + 23, 322, 23 };
        L->r_refresh[i] = (tiku_rect_t){ x + bw - 92, y + 23, 84, 23 };
        tiku_dialog_add(&st->dialog, ref_ids[i], L->r_refresh[i],
                        TIKU_DIALOG_BUTTON,
                        strcmp(st->snap.feed[i].effective, "internet") == 0);
        L->field_rect[i] = (tiku_rect_t){ x + 82, y + 52, bw - 160, 24 };
        L->r_save[i] = (tiku_rect_t){ x + bw - 70, y + 52, 62, 24 };
        tiku_dialog_add(&st->dialog, save_ids[i], L->r_save[i],
                        TIKU_DIALOG_BUTTON, 1);
        y += 112;
    }

    L->footer = (tiku_rect_t){ x, y, bw, 20 };
    tiku_dialog_end(&st->dialog);
}

static const tiku_dialog_control_t *find_ctl(const tiku_dialog_t *d, int id)
{
    for (int i = 0; i < d->count; i++) {
        if (d->control[i].id == id) return &d->control[i];
    }
    return NULL;
}

static void draw_btn(tiku_surface_t *s, const tiku_dialog_t *d, int id,
                     const char *label, int active_highlight)
{
    const tiku_dialog_control_t *c = find_ctl(d, id);
    if (c == NULL || c->rect.w <= 0) return;
    unsigned flags = tiku_ui_dialog_flags(d, id, c->enabled) |
                     (active_highlight ? TIKU_S_ON : 0u);
    tiku_ui_button(s, c->rect, label, flags);
}

static void draw_field(tiku_surface_t *s, const ds_prefs_t *st,
                       tiku_rect_t r, int fid)
{
    unsigned flags = (st->focus_field == fid) ? TIKU_S_FOCUS : 0u;
    if (tiku_rect_empty(r)) return;
    tiku_ui_textfield_field(s, r, &st->fields[fid], &st->finputs[fid], flags);
}

static int index_of_str(const char *const *keys, int count, const char *val)
{
    for (int i = 0; i < count; i++) {
        if (strcmp(keys[i], val) == 0) return i;
    }
    return -1;
}

static void ds_paint(void *app, uint32_t id, tiku_surface_t *s)
{
    ds_prefs_t *st = app;
    ds_layout_t L;
    const tiku_font_t *font = tiku_font_plain();
    const tiku_font_t *bold = tiku_font_bold();
    static const char *const g_labels[3]  = { "Internet", "Agent", "Manual" };
    static const char *const g_keys[3]    = { "internet", "agent", "manual" };
    static const char *const iv_labels[5] = { "Off", "5m", "15m", "30m", "1h" };
    static const uint32_t iv_vals[5]      = { 0u, 300u, 900u, 1800u, 3600u };
    static const char *const fm_labels[4] = { "Inherit", "Internet", "Agent", "Manual" };
    static const char *const fm_keys[4]   = { "inherit", "internet", "agent", "manual" };
    char line[128];
    int iv_active = -1;

    (void)id;
    st->w = s->w;
    st->h = s->h;
    compute_layout(st, &L);
    tiku_ui_panel(s, (tiku_rect_t){ 0, 0, s->w, s->h });

    (void)tiku_icon_paint(s, "folder_prefs", L.header.x, L.header.y, 28);
    tiku_text(s, bold, L.header.x + 36,
              L.header.y + (L.header.h - bold->height) / 2 + bold->ascent,
              "Data Sources", TIKU_C_TEXT);

    tiku_text(s, font, DS_PAD, L.seg[DS_SEG_GLOBAL].y + 16, "Global source:", TIKU_C_TEXT);
    tiku_ui_segmented(s, L.seg[DS_SEG_GLOBAL], g_labels, 3,
                      index_of_str(g_keys, 3, st->snap.global_mode),
                      st->press_seg == DS_SEG_GLOBAL ? st->press_idx : -1,
                      TIKU_S_NORMAL);

    for (int i = 0; i < 5; i++) {
        if (st->snap.interval_sec == iv_vals[i]) { iv_active = i; break; }
    }
    tiku_text(s, font, DS_PAD, L.seg[DS_SEG_INTERVAL].y + 16, "Auto refresh:", TIKU_C_TEXT);
    tiku_ui_segmented(s, L.seg[DS_SEG_INTERVAL], iv_labels, 5, iv_active,
                      st->press_seg == DS_SEG_INTERVAL ? st->press_idx : -1,
                      TIKU_S_NORMAL);

    /* Feed sections (Weather, Stocks, Dengue SG). */
    {
        static const char *const titles[3]  = { "Weather", "Stocks", "Dengue (SG)" };
        static const char *const flabels[3] = { "Location:", "Symbols:", "SG Postal:" };
        static const int seg_ids[3]  = { DS_SEG_WMODE, DS_SEG_SMODE,
#if !SURFACE_EXTERNAL_WIDGETS
                                         DS_SEG_DMODE
#else
                                         DS_SEG_SMODE
#endif
        };
        static const int ref_ids[3]  = { CTL_W_REFRESH, CTL_S_REFRESH, CTL_D_REFRESH };
        static const int save_ids[3] = { CTL_LOC_SAVE, CTL_SYM_SAVE, CTL_POSTAL_SAVE };

        for (int i = 0; i < DS_FEED_N; i++) {
            tiku_rect_t bx = L.box[i];
            tiku_ui_card(s, bx, 5, TIKU_C_PANEL);
            snprintf(line, sizeof line, "%s (effective: %s)",
                     titles[i], st->snap.feed[i].effective);
            tiku_text(s, bold, bx.x + 8, bx.y + 16, line, TIKU_C_TEXT);
            if (st->snap.feed[i].last_error[0] != '\0') {
                snprintf(line, sizeof line, "Err: %s", st->snap.feed[i].last_error);
                int ew = tiku_text_width(font, line);
                int ex = bx.x + bx.w - 8 - ew;
                if (ex < bx.x + 240) ex = bx.x + 240;
                tiku_text(s, font, ex, bx.y + 16, line, TIKU_C_DANGER);
            }
            tiku_ui_segmented(s, L.seg[seg_ids[i]], fm_labels, 4,
                              index_of_str(fm_keys, 4, st->snap.feed[i].mode),
                              st->press_seg == seg_ids[i] ? st->press_idx : -1,
                              TIKU_S_NORMAL);
            draw_btn(s, &st->dialog, ref_ids[i], "Refresh", 0);
            tiku_text(s, font, bx.x + 8, L.field_rect[i].y + 16,
                      flabels[i], TIKU_C_TEXT);
            draw_field(s, st, L.field_rect[i], i);
            draw_btn(s, &st->dialog, save_ids[i], "Save", 0);
            snprintf(line, sizeof line, "State: %s  Source: %s  Seq: %u  Age: %us",
                     st->snap.feed[i].state, st->snap.feed[i].last_source,
                     (unsigned)st->snap.feed[i].seq,
                     (unsigned)st->snap.feed[i].age_sec);
            tiku_text(s, font, bx.x + 8, bx.y + 94, line, TIKU_C_TEXT);
        }
    }

    tiku_text(s, font, L.footer.x, L.footer.y + 13,
              st->notice[0] ? st->notice
              : "Clock and World Clock read the system RTC independently.",
              TIKU_C_TEXT);
}

static void handle_activation(ds_prefs_t *st, int id)
{
    static const char *const g_keys[3]  = { "internet", "agent", "manual" };
    static const char *const iv_keys[5] = { "0", "300", "900", "1800", "3600" };
    static const char *const fm_keys[4] = { "inherit", "internet", "agent", "manual" };

    st->notice[0] = '\0';
    if (id >= CTL_GLOBAL_BASE && id < CTL_GLOBAL_BASE + 3) {
        (void)vfs_write_str("/surface/sync/mode", g_keys[id - CTL_GLOBAL_BASE]);
    } else if (id >= CTL_INTERVAL_BASE && id < CTL_INTERVAL_BASE + 5) {
        (void)vfs_write_str("/surface/sync/interval", iv_keys[id - CTL_INTERVAL_BASE]);
    } else if (id >= CTL_WMODE_BASE && id < CTL_WMODE_BASE + 4) {
        (void)vfs_write_str("/surface/sync/weather/mode", fm_keys[id - CTL_WMODE_BASE]);
    } else if (id >= CTL_SMODE_BASE && id < CTL_SMODE_BASE + 4) {
        (void)vfs_write_str("/surface/sync/stocks/mode", fm_keys[id - CTL_SMODE_BASE]);
    } else if (id >= CTL_DMODE_BASE && id < CTL_DMODE_BASE + 4) {
        (void)vfs_write_str("/surface/sync/dengue/mode", fm_keys[id - CTL_DMODE_BASE]);
    } else if (id == CTL_LOC_SAVE) {
        int rc = vfs_write_str("/surface/sync/weather/location",
                               st->fields[DS_FIELD_LOC].text);
        snprintf(st->notice, sizeof st->notice,
                 rc == 0 ? "Weather location saved." : "Invalid weather location.");
    } else if (id == CTL_SYM_SAVE) {
        int rc = vfs_write_str("/surface/sync/stocks/symbols",
                               st->fields[DS_FIELD_SYM].text);
        snprintf(st->notice, sizeof st->notice,
                 rc == 0 ? "Stock symbols saved." : "Invalid stock symbols.");
#if !SURFACE_EXTERNAL_WIDGETS
    } else if (id == CTL_POSTAL_SAVE) {
        int rc = vfs_write_str("/surface/sync/dengue/postal",
                               st->fields[DS_FIELD_POSTAL].text);
        snprintf(st->notice, sizeof st->notice,
                 rc == 0 ? "Singapore postal saved." : "Enter a 6-digit SG postal code.");
#endif
    } else if (id == CTL_W_REFRESH) {
        int rc = vfs_write_str("/surface/sync/refresh", "weather");
        snprintf(st->notice, sizeof st->notice,
                 rc == 0 ? "Weather refresh queued." : "Switch Weather to Internet.");
    } else if (id == CTL_S_REFRESH) {
        int rc = vfs_write_str("/surface/sync/refresh", "stocks");
        snprintf(st->notice, sizeof st->notice,
                 rc == 0 ? "Stocks refresh queued." : "Switch Stocks to Internet.");
    } else if (id == CTL_D_REFRESH) {
        int rc = vfs_write_str("/surface/sync/refresh", "dengue");
        snprintf(st->notice, sizeof st->notice,
                 rc == 0 ? "Dengue refresh queued." : "Switch Dengue to Internet.");
    }
    refresh_snapshot(st);
}

static int ds_event(void *state, const tiku_event_t *ev)
{
    ds_prefs_t *st = state;
    ds_layout_t L;
    int dirty = 0;

    if (ev->type == TIKU_EVENT_CLOSE ||
        (ev->type == TIKU_EVENT_KEY_DOWN && (ev->modifiers & TIKU_MOD_CMD) &&
         (ev->key == 'w' || ev->key == 'q'))) {
        sync_text_focus(st, DS_FIELD_NONE);
        return 1;
    }
    if (ev->type == TIKU_EVENT_RESIZE) {
        st->w = ev->width;
        st->h = ev->height;
        request_redraw(st);
        return 0;
    }
    if (ev->type == TIKU_EVENT_DEACTIVATED) {
        st->press_seg = DS_SEG_NONE;
        st->press_idx = -1;
        sync_text_focus(st, DS_FIELD_NONE);
        request_redraw(st);
        return 0;
    }

    compute_layout(st, &L);

    {
        static const int seg_counts[DS_SEG_COUNT] = {
            3, 5, 4, 4
#if !SURFACE_EXTERNAL_WIDGETS
            , 4
#endif
        };
        static const int seg_bases[DS_SEG_COUNT] = {
            CTL_GLOBAL_BASE, CTL_INTERVAL_BASE,
            CTL_WMODE_BASE, CTL_SMODE_BASE
#if !SURFACE_EXTERNAL_WIDGETS
            , CTL_DMODE_BASE
#endif
        };
        if (ev->type == TIKU_EVENT_POINTER_DOWN && ev->button == 1) {
            for (int g = 0; g < DS_SEG_COUNT; g++) {
                int idx = tiku_ui_segmented_hit(L.seg[g], seg_counts[g],
                                                ev->x, ev->y);
                if (idx >= 0) {
                    sync_text_focus(st, DS_FIELD_NONE);
                    st->press_seg = g;
                    st->press_idx = idx;
                    request_redraw(st);
                    return 0;
                }
            }
        }
        if (st->press_seg != DS_SEG_NONE &&
            ev->type == TIKU_EVENT_POINTER_UP && ev->button == 1) {
            int g = st->press_seg;
            int idx = tiku_ui_segmented_hit(L.seg[g], seg_counts[g],
                                            ev->x, ev->y);
            int want = st->press_idx;
            st->press_seg = DS_SEG_NONE;
            st->press_idx = -1;
            if (idx == want && idx >= 0) {
                handle_activation(st, seg_bases[g] + idx);
            }
            request_redraw(st);
            return 0;
        }
    }

    if (ev->type == TIKU_EVENT_POINTER_DOWN && ev->button == 1) {
        for (int f = 0; f < DS_FIELD_COUNT; f++) {
            if (tiku_rect_contains(L.field_rect[f], ev->x, ev->y)) {
                sync_text_focus(st, f);
                (void)tiku_field_event(&st->fields[f], &st->finputs[f],
                                       ev, L.field_rect[f], 1);
                request_redraw(st);
                return 0;
            }
        }
    }

    if (st->focus_field != DS_FIELD_NONE &&
        (ev->type == TIKU_EVENT_KEY_DOWN || ev->type == TIKU_EVENT_TEXT_INPUT)) {
        int f = st->focus_field;
        tiku_field_result_t r = tiku_field_event(&st->fields[f], &st->finputs[f],
                                                 ev, L.field_rect[f], 1);
        if (r == TIKU_FIELD_HANDLED) {
            request_redraw(st);
            return 0;
        }
        if (r == TIKU_FIELD_COMMITTED) {
            static const int save_ids[DS_FIELD_COUNT] = {
                CTL_LOC_SAVE, CTL_SYM_SAVE
#if !SURFACE_EXTERNAL_WIDGETS
                , CTL_POSTAL_SAVE
#endif
            };
            handle_activation(st, save_ids[f]);
            request_redraw(st);
            return 0;
        }
        if (r == TIKU_FIELD_CANCELLED) {
            sync_text_focus(st, DS_FIELD_NONE);
            request_redraw(st);
            return 0;
        }
    }

    {
        tiku_dialog_result_t res = tiku_dialog_event(&st->dialog, ev);
        if (res.taken) dirty = 1;
        if (res.activated != TIKU_DIALOG_NONE) {
            if (ev->type == TIKU_EVENT_POINTER_UP) {
                sync_text_focus(st, DS_FIELD_NONE);
            }
            handle_activation(st, res.activated);
            dirty = 1;
        }
    }

    if (dirty) request_redraw(st);
    return 0;
}

static void ds_tick(void *state, int64_t now_us)
{
    ds_prefs_t *st = state;
    if (now_us - st->last_poll_us < DS_POLL_US && now_us >= st->last_poll_us) {
        return;
    }
    st->last_poll_us = now_us;
    ds_snap_t before = st->snap;
    refresh_snapshot(st);
    if (memcmp(&before, &st->snap, sizeof before) != 0) {
        request_redraw(st);
    }
}

static int ds_start(void **state, const tiku_app_services_t *services)
{
    ds_prefs_t *st = calloc(1u, sizeof *st);
    if (st == NULL) return -1;

    st->services = services;
    st->w = DS_WIN_W;
    st->h = DS_WIN_H;
    st->focus_field = DS_FIELD_NONE;
    st->press_seg = DS_SEG_NONE;
    st->press_idx = -1;
    tiku_dialog_init(&st->dialog);
    for (int f = 0; f < DS_FIELD_COUNT; f++) {
        tiku_field_start(&st->fields[f], "");
        tiku_field_input_init(&st->finputs[f]);
    }
    refresh_snapshot(st);

    if (services && services->open_drawn && services->redraw) {
        st->id = services->open_drawn(services->ctx, "Data Sources",
                                      st->w, st->h, ds_paint, st);
    } else if (services && services->open) {
        st->id = services->open(services->ctx, "Data Sources", st->w, st->h);
    }
    if (!st->id) {
        free(st);
        return -1;
    }
    if (services->sizeable) services->sizeable(services->ctx, st->id);
    request_redraw(st);
    *state = st;
    return 0;
}

static void ds_stop(void *state)
{
    ds_prefs_t *st = state;
    if (st == NULL) return;
    sync_text_focus(st, DS_FIELD_NONE);
    free(st);
}

/*---------------------------------------------------------------------------*/
/* APPLICATION DESCRIPTOR                                                    */
/*---------------------------------------------------------------------------*/

const tiku_app_descriptor_t surface_data_sources_prefs_app = {
    .id    = "org.tikuos.data-sources-prefs",
    .name  = "Data Sources",
    .start = ds_start,
    .stop  = ds_stop,
    .event = ds_event,
    .tick  = ds_tick
};
