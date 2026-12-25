/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * widgets_web.c - Web Page widget
 *
 * Displays a page in an HTML view. Settings and /surface/widgets/web control
 * the URL and refresh interval saved in /data/ts/web.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "widgets_web.h"
#include "browser.h"
#include "timezone.h"
#include "tiku_html_view.h"
#include "widgets_util.h"
#include <ctype.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <time.h>

/*---------------------------------------------------------------------------*/
/* EXTERNAL DECLARATIONS                                                     */
/*---------------------------------------------------------------------------*/

extern int tiku_posix_open(const char *path, int flags) __attribute__((weak));
extern ssize_t tiku_posix_read(int fd, void *buf, size_t n) __attribute__((weak));
extern ssize_t tiku_posix_write(int fd, const void *buf, size_t n) __attribute__((weak));
extern int tiku_posix_close(int fd) __attribute__((weak));

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

#define WEB_W            360
#define WEB_H            300
#define WEB_PAD          8
#define WEB_HDR_H        32
#define WEB_FTR_H        18
#define WEB_SB_W         14
#define WEB_POLL_US      120000
#define WEB_RETRY_US     3000000
#define WEB_DRAG_THRESH  6
#define WEB_TAP_SLOP     14
/* Bytes of a fetched page the widget's view takes. */
#define WEB_PAGE_BYTES   65536u

static const char web_store_path[] = "/data/ts/web";
static const char web_default_url[] = "https://example.com/";

static tiku_workspace_t      *web_ws;
static tiku_window_t         *web_win;
static int                   *web_dirty;
static wmore_drag_t           web_drag;

static tiku_html_view_t       web_view;
static int                    web_view_init;
static int                    web_loaded_cfg;

static surface_browser_url_t  web_cfg_url;
static char                   web_cfg_url_str[SURFACE_BROWSER_URL_MAX];
static surface_browser_url_t  web_cur_url;
static char                   web_cur_url_str[SURFACE_BROWSER_URL_MAX];
static uint16_t               web_refresh_min;
static uint16_t               web_status_code;
static uint8_t                web_is_tls;
static char                   web_updated[16];
static char                   web_status_msg[80];

static uint32_t               web_req_id;
static int                    web_loading;
static int                    web_has_page;
static int                    web_anim_phase;
static int64_t                web_last_poll_us;
static int64_t                web_next_fetch_us;
static int64_t                web_last_now_us;

/* Viewport touch-scroll & scrollbar state */
static int                    web_sb_drag;
static int                    web_sb_drag_off;
static int                    web_sb_held;
static int                    web_doc_down;
static int                    web_doc_dragged;
static int                    web_doc_down_x;
static int                    web_doc_down_y;
static int                    web_doc_down_scroll;
static int                    web_doc_down_link = TIKU_DOC_NONE;

/*---------------------------------------------------------------------------*/
/* PRIVATE TYPES                                                             */
/*---------------------------------------------------------------------------*/

typedef struct {
    tiku_rect_t header;
    tiku_rect_t open_btn;
    tiku_rect_t reload_btn;
    tiku_rect_t doc_well;
    tiku_rect_t doc_vp;
    tiku_rect_t doc_sb;
    tiku_rect_t footer;
} web_layout_t;

static void web_start_fetch(const surface_browser_url_t *u);

/*---------------------------------------------------------------------------*/
/* PRIVATE FUNCTIONS                                                         */
/*---------------------------------------------------------------------------*/

/** @brief Match a URL prefix without regard to letter case. */
static int ci_starts_with(const char *s, const char *prefix)
{
    while (*prefix != '\0') {
        if (tolower((unsigned char)*s) != tolower((unsigned char)*prefix)) {
            return 0;
        }
        s++;
        prefix++;
    }
    return 1;
}

/** @brief Shorten a label to fit the available width. */
static void web_fit_text(const tiku_font_t *font, const char *src, int max_w,
                         char *out, size_t cap)
{
    size_t len;

    if (out == NULL || cap == 0u) return;
    if (src == NULL || max_w <= 0) {
        out[0] = '\0';
        return;
    }
    snprintf(out, cap, "%s", src);
    if (tiku_text_width(font, out) <= max_w) return;
    len = strlen(out);
    while (len > 0u) {
        len--;
        if (len + 4u < cap) {
            memcpy(out + len, "...", 4u);
            if (tiku_text_width(font, out) <= max_w) return;
        }
    }
    out[0] = '\0';
}

/** @brief Escape plain text for insertion in the HTML view. */
static void web_escape_html(const char *src, char *dst, size_t cap)
{
    size_t pos = 0u;
    if (cap == 0u) return;
    if (src == NULL) {
        dst[0] = '\0';
        return;
    }
    for (size_t i = 0u; src[i] != '\0' && pos + 6u < cap; i++) {
        char c = src[i];
        if (c == '&') {
            memcpy(dst + pos, "&amp;", 5u);
            pos += 5u;
        } else if (c == '<') {
            memcpy(dst + pos, "&lt;", 4u);
            pos += 4u;
        } else if (c == '>') {
            memcpy(dst + pos, "&gt;", 4u);
            pos += 4u;
        } else {
            dst[pos++] = c;
        }
    }
    dst[pos] = '\0';
}

/** @brief Compute the page viewport and the control rectangles. */
static web_layout_t web_layout(tiku_rect_t r)
{
    web_layout_t l;
    int open_w = tiku_ui_button_w("Open", 46);
    int rel_w = tiku_ui_button_w(web_loading ? "Stop" : "Reload", 52);
    int btn_y = r.y + WEB_PAD + 3;
    int btn_h = 24;
    int doc_y = r.y + WEB_PAD + WEB_HDR_H + 4;
    int doc_h = r.h - (WEB_PAD + WEB_HDR_H + 4) - WEB_FTR_H - 6;
    int well_w = r.w - 2 * WEB_PAD - WEB_SB_W;

    if (doc_h < 40) doc_h = 40;
    if (well_w < 80) well_w = 80;

    memset(&l, 0, sizeof l);
    l.header = (tiku_rect_t){ r.x + WEB_PAD, r.y + WEB_PAD,
                              r.w - 2 * WEB_PAD, WEB_HDR_H };
    l.open_btn = (tiku_rect_t){ r.x + r.w - WEB_PAD - open_w, btn_y,
                                open_w, btn_h };
    l.reload_btn = (tiku_rect_t){ l.open_btn.x - 4 - rel_w, btn_y,
                                  rel_w, btn_h };
    l.doc_well = (tiku_rect_t){ r.x + WEB_PAD, doc_y, well_w, doc_h };
    l.doc_vp = (tiku_rect_t){
        l.doc_well.x + 8,
        l.doc_well.y + 6,
        l.doc_well.w > 16 ? l.doc_well.w - 16 : l.doc_well.w,
        l.doc_well.h > 12 ? l.doc_well.h - 12 : l.doc_well.h
    };
    l.doc_sb = (tiku_rect_t){
        l.doc_well.x + l.doc_well.w,
        l.doc_well.y,
        WEB_SB_W,
        l.doc_well.h
    };
    l.footer = (tiku_rect_t){ r.x + WEB_PAD, r.y + r.h - WEB_FTR_H - 2,
                              r.w - 2 * WEB_PAD, WEB_FTR_H };
    return l;
}

/** @brief Test whether a page control is held down. */
static unsigned web_btn_pressed(tiku_rect_t r)
{
    return (web_drag.down && !web_drag.dragging &&
            wmore_pt_in(r, web_drag.start_x, web_drag.start_y))
               ? TIKU_S_PRESSED : 0u;
}

/** @brief Mark the Web Page window for repainting. */
static void web_redraw(void)
{
    if (web_win && web_win->open) {
        tiku_trk_builtin_damage(web_win, web_win->frame);
    }
}

/** @brief Prepare the HTML view before loading a page. */
static void web_ensure_view(void)
{
    tiku_html_options_t opts;
    if (web_view_init) return;
    memset(&opts, 0, sizeof opts);
    opts.source_bytes = WEB_PAGE_BYTES;
    opts.memory_bytes = 1024u * 1024u;
    tiku_html_view_init(&web_view, &opts);
    web_view.paint.cut = "Page truncated to fit widget.";
    web_view_init = 1;
}

/** @brief Pass the page source to the widget's HTML view. */
static void web_load_html(const char *html, const char *fragment)
{
    web_ensure_view();
    if (!tiku_html_view_load(&web_view, html, NULL)) {
        (void)tiku_html_view_load(
            &web_view,
            "<h3>Page Too Large</h3>"
            "<p>Tap Open to view this website in TikuBrowser.</p>",
            NULL);
    }
    if (web_win && web_win->open) {
        web_layout_t l = web_layout(tiku_window_content(web_win));
        tiku_html_view_resize(&web_view, l.doc_vp);
    }
    if (fragment != NULL && fragment[0] != '\0' && web_view.doc != NULL) {
        int ay = tiku_doc_anchor_y(web_view.doc, fragment);
        if (ay >= 0) {
            tiku_html_view_scroll(&web_view, ay);
            return;
        }
    }
    tiku_html_view_scroll(&web_view, 0);
}

/** @brief Build a local page that displays a status message. */
static void web_load_message_html(const char *title, const char *detail)
{
    char et[64], eu[SURFACE_BROWSER_URL_MAX + 32u], ed[160], html[768];
    web_escape_html(title, et, sizeof et);
    web_escape_html(web_cur_url_str, eu, sizeof eu);
    web_escape_html(detail, ed, sizeof ed);
    snprintf(html, sizeof html,
             "<h3>%s</h3>"
             "<p><code>%s</code></p>"
             "<p>%s</p>",
             et, eu, ed);
    web_load_html(html, NULL);
}

/** @brief Store the URL and refresh interval. */
static void web_save_cfg(void)
{
    char buf[SURFACE_BROWSER_URL_MAX + 48u];
    int n, fd;

    if ((uintptr_t)tiku_posix_open == 0u ||
        (uintptr_t)tiku_posix_write == 0u ||
        (uintptr_t)tiku_posix_close == 0u) {
        return;
    }
    n = snprintf(buf, sizeof buf, "url=%s\nrefresh_min=%u\n",
                 web_cfg_url_str, (unsigned)web_refresh_min);
    if (n <= 0 || (size_t)n >= sizeof buf) return;
    fd = tiku_posix_open(web_store_path, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) return;
    (void)tiku_posix_write(fd, buf, (size_t)n);
    (void)tiku_posix_close(fd);
}

/** @brief Load the page settings on first use. */
static void web_ensure_cfg(void)
{
    char buf[SURFACE_BROWSER_URL_MAX + 64u];
    ssize_t got;
    int fd;

    if (web_loaded_cfg) return;
    web_loaded_cfg = 1;

    (void)surface_browser_url_parse(web_default_url, &web_cfg_url);
    (void)surface_browser_url_format(&web_cfg_url, web_cfg_url_str,
                                     sizeof web_cfg_url_str);
    web_cur_url = web_cfg_url;
    snprintf(web_cur_url_str, sizeof web_cur_url_str, "%s", web_cfg_url_str);
    web_refresh_min = 0u;
    snprintf(web_status_msg, sizeof web_status_msg, "Ready");

    if ((uintptr_t)tiku_posix_open == 0u ||
        (uintptr_t)tiku_posix_read == 0u ||
        (uintptr_t)tiku_posix_close == 0u) {
        return;
    }
    fd = tiku_posix_open(web_store_path, O_RDONLY);
    if (fd < 0) return;
    got = tiku_posix_read(fd, buf, sizeof buf - 1u);
    (void)tiku_posix_close(fd);
    if (got <= 0) return;
    buf[got] = '\0';

    char *line = buf;
    while (*line) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = '\0';
        char *eq = strchr(line, '=');
        if (eq && eq > line) {
            *eq = '\0';
            char *val = eq + 1;
            size_t vlen = strlen(val);
            if (vlen > 0u && val[vlen - 1u] == '\r') val[--vlen] = '\0';
            if (strcmp(line, "url") == 0) {
                surface_browser_url_t parsed;
                if (surface_browser_url_parse(val, &parsed)) {
                    web_cfg_url = parsed;
                    (void)surface_browser_url_format(&web_cfg_url,
                                                     web_cfg_url_str,
                                                     sizeof web_cfg_url_str);
                    web_cur_url = web_cfg_url;
                    snprintf(web_cur_url_str, sizeof web_cur_url_str,
                             "%s", web_cfg_url_str);
                }
            } else if (strcmp(line, "refresh_min") == 0) {
                int m = atoi(val);
                if (m == 0 || m == 5 || m == 15) {
                    web_refresh_min = (uint16_t)m;
                }
            }
        }
        if (!nl) break;
        line = nl + 1;
    }
}

/** @brief Cancel the pending request and release the response. */
static void web_cancel_fetch(void)
{
    if (web_req_id != 0u) {
        surface_browser_fetch_cancel(web_req_id);
        web_req_id = 0u;
    }
    web_loading = 0;
}

/** @brief Set the deadline for the next automatic update. */
static void web_schedule_next_refresh(int64_t now_us)
{
    if (web_refresh_min > 0u) {
        web_next_fetch_us = now_us + (int64_t)web_refresh_min * 60LL * 1000000LL;
    } else {
        web_next_fetch_us = 0;
    }
}

/** @brief Record the time shown for the most recent update. */
static void web_stamp_updated(void)
{
    char hm[8];
    time_t now_s = time(NULL);
    hm[0] = '\0';
    if (now_s > 100000) {
        surface_tz_format_hm((uint32_t)now_s, hm, sizeof hm);
    }
    if (hm[0] != '\0') {
        snprintf(web_updated, sizeof web_updated, "Upd %s", hm);
    } else {
        snprintf(web_updated, sizeof web_updated, "Loaded");
    }
}

/** @brief Start loading the configured URL. */
static void web_start_fetch(const surface_browser_url_t *u)
{
    if (u == NULL || u->scheme == SURFACE_BROWSER_SCHEME_NONE) return;
    web_cancel_fetch();
    web_cur_url = *u;
    (void)surface_browser_url_format(u, web_cur_url_str,
                                     sizeof web_cur_url_str);

    if (u->scheme == SURFACE_BROWSER_SCHEME_ABOUT) {
        web_has_page = 1;
        web_is_tls = 0u;
        web_status_code = 200u;
        snprintf(web_updated, sizeof web_updated, "Local");
        snprintf(web_status_msg, sizeof web_status_msg, "%.79s", web_cur_url_str);
        web_load_message_html("Web Page Widget",
                              "Configure any HTTP or HTTPS URL in Settings > Widgets, "
                              "or tap Open to browse in TikuBrowser.");
        web_redraw();
        return;
    }

    if (surface_browser_is_loading()) {
        snprintf(web_status_msg, sizeof web_status_msg, "Waiting for browser...");
        web_next_fetch_us = web_last_now_us + WEB_RETRY_US;
        web_redraw();
        return;
    }

    web_is_tls = (u->scheme == SURFACE_BROWSER_SCHEME_HTTPS) ? 1u : 0u;
    web_req_id = surface_browser_fetch_start(u);
    if (web_req_id == 0u) {
        web_loading = 0;
        snprintf(web_status_msg, sizeof web_status_msg, "Network unavailable");
        if (!web_has_page) {
            web_load_message_html("Cannot Load Page",
                                  "Network fetch service is unavailable.");
        }
    } else {
        web_loading = 1;
        web_anim_phase = 0;
        snprintf(web_status_msg, sizeof web_status_msg, "Loading %s...", u->host);
        if (!web_has_page) {
            web_load_message_html("Loading...", "Connecting to website...");
        }
    }
    web_redraw();
}

/** @brief Complete the pending download and update the view. */
static void web_finish_fetch(const surface_browser_fetch_status_t *fs,
                             int64_t now_us)
{
    char sz[24];
    const char *proto = fs->is_tls ? "HTTPS" : "HTTP";

    web_loading = 0;
    web_req_id = 0u;
    web_schedule_next_refresh(now_us);

    if (fs->state == SURFACE_BROWSER_FETCH_ERROR) {
        const char *err = fs->error[0] ? fs->error : "Fetch failed";
        snprintf(web_status_msg, sizeof web_status_msg, "Error: %.72s", err);
        web_load_message_html("Cannot Load Page", err);
        web_redraw();
        return;
    }

    if (fs->final_url[0] != '\0') {
        surface_browser_url_t parsed;
        if (surface_browser_url_parse(fs->final_url, &parsed)) {
            web_cur_url = parsed;
        }
        snprintf(web_cur_url_str, sizeof web_cur_url_str, "%s", fs->final_url);
    }

    web_status_code = fs->status_code;
    web_is_tls = fs->is_tls;
    web_has_page = 1;
    web_stamp_updated();

    if (fs->body_len < 1024u) {
        snprintf(sz, sizeof sz, "%u B", (unsigned)fs->body_len);
    } else {
        uint32_t kb10 = (fs->body_len * 10u) / 1024u;
        snprintf(sz, sizeof sz, "%u.%u KB", (unsigned)(kb10 / 10u),
                 (unsigned)(kb10 % 10u));
    }
    snprintf(web_status_msg, sizeof web_status_msg, "%s %u - %s%s",
             proto, (unsigned)fs->status_code, sz,
             fs->truncated ? " (cut)" : "");

    if (fs->body == NULL || fs->body_len == 0u) {
        web_load_message_html("Empty Response", "Server returned no content.");
    } else if (fs->content_type[0] == '\0' ||
               ci_starts_with(fs->content_type, "text/html") ||
               ci_starts_with(fs->content_type, "application/xhtml")) {
        web_load_html(fs->body, web_cur_url.fragment);
    } else if (ci_starts_with(fs->content_type, "text/") ||
               ci_starts_with(fs->content_type, "application/json") ||
               ci_starts_with(fs->content_type, "application/xml")) {
        size_t cap = (size_t)fs->body_len * 2u + 512u;
        if (cap > 65536u) cap = 65536u;
        char *wrapped = malloc(cap);
        if (wrapped != NULL) {
            (void)surface_browser_wrap_text(web_cur_url.host, fs->body,
                                            fs->body_len, wrapped, cap);
            web_load_html(wrapped, NULL);
            free(wrapped);
        } else {
            web_load_html(fs->body, NULL);
        }
    } else {
        web_load_message_html("Unsupported Type",
                              "Tap Open to inspect in TikuBrowser.");
    }
    web_redraw();
}

/** @brief Compute the scroll range from the page and viewport heights. */
static void web_scroll_metrics(web_layout_t l, int *max_sc_out,
                               float *pos_out, float *frac_out)
{
    int doc_h = (web_view_init && web_view.doc) ? tiku_doc_height(web_view.doc) : 0;
    int vp_h = l.doc_vp.h > 1 ? l.doc_vp.h : 1;
    int max_sc = doc_h > vp_h ? (doc_h - vp_h) : 0;
    float frac = (doc_h > vp_h) ? ((float)vp_h / (float)doc_h) : 1.0f;
    float pos = (max_sc > 0) ? ((float)web_view.scroll / (float)max_sc) : 0.0f;
    if (pos < 0.0f) pos = 0.0f;
    if (pos > 1.0f) pos = 1.0f;
    if (max_sc_out) *max_sc_out = max_sc;
    if (pos_out) *pos_out = pos;
    if (frac_out) *frac_out = frac;
}

/** @brief Paint the controls and the visible portion of the web page. */
static void web_paint(tiku_window_t *w, tiku_surface_t *s,
                      tiku_rect_t r, void *ctx)
{
    web_layout_t l = web_layout(r);
    const tiku_font_t *bold = tiku_font_bold();
    const tiku_font_t *sf = wmore_small_font();
    tiku_rgb_t quiet = tiku_ink(TIKU_INK_FAINT);
    tiku_rect_t saved = s->clip;
    char title_fit[64], sub_fit[64], status_fit[80], right_s[24];
    const char *raw_title;
    int max_sc = 0;
    float sb_pos = 0.0f, sb_frac = 1.0f;
    int title_max_w;

    (void)w;
    (void)ctx;

    wmore_paint_bg(s, r);

    /* Header: page title / host + subtle updated/host line + Reload & Open. */
    title_max_w = l.reload_btn.x - l.header.x - 8;
    if (title_max_w < 40) title_max_w = 40;
    raw_title = (web_view_init && web_view.doc && tiku_doc_title(web_view.doc))
                    ? tiku_doc_title(web_view.doc)
                    : (web_cur_url.host[0] ? web_cur_url.host : "Web Page");
    web_fit_text(bold, raw_title, title_max_w, title_fit, sizeof title_fit);
    wmore_text(s, bold, l.header.x, l.header.y, title_fit, TIKU_C_TEXT);

    if (web_updated[0] != '\0' && web_cur_url.host[0] != '\0') {
        char combined[96];
        snprintf(combined, sizeof combined, "%s - %s",
                 web_cur_url.host, web_updated);
        web_fit_text(sf, combined, title_max_w, sub_fit, sizeof sub_fit);
    } else {
        web_fit_text(sf, web_cur_url_str, title_max_w, sub_fit, sizeof sub_fit);
    }
    wmore_text(s, sf, l.header.x, l.header.y + bold->height + 1, sub_fit, quiet);

    tiku_ui_button(s, l.reload_btn, web_loading ? "Stop" : "Reload",
                   web_btn_pressed(l.reload_btn));
    tiku_ui_button(s, l.open_btn, "Open",
                   TIKU_S_DEFAULT | web_btn_pressed(l.open_btn));

    /* Sunken HTML viewport. */
    tiku_ui_sunken(s, l.doc_well, TIKU_C_DOC);
    if (web_view_init) {
        tiku_html_view_draw(&web_view, s, l.doc_vp);
        tiku_clip_set(s, saved);
    }

    /* Subtle loading bar inside top edge of sunken well. */
    if (web_loading) {
        int ix = l.doc_well.x + 2;
        int iw = l.doc_well.w - 4;
        int bw = iw / 3;
        if (bw < 24) bw = 24;
        int travel = iw - bw;
        int off = (travel > 0) ? ((web_anim_phase * travel) / 15) : 0;
        tiku_fill(s, (tiku_rect_t){ ix, l.doc_well.y + 2, iw, 3 }, TIKU_C_PANEL);
        tiku_fill(s, (tiku_rect_t){ ix + off, l.doc_well.y + 2, bw, 3 },
                  TIKU_C_SELECT);
    }

    /* Right-hand scrollbar. */
    web_scroll_metrics(l, &max_sc, &sb_pos, &sb_frac);
    tiku_ui_scrollbar_held(s, l.doc_sb, sb_pos, sb_frac, 0, web_sb_held);

    /* Footer status line. */
    if (web_refresh_min > 0u) {
        snprintf(right_s, sizeof right_s, "Auto %um", (unsigned)web_refresh_min);
    } else if (max_sc > 0) {
        int pct = (web_view.scroll * 100 + max_sc / 2) / max_sc;
        snprintf(right_s, sizeof right_s, "%d%%", pct);
    } else {
        snprintf(right_s, sizeof right_s, "Manual");
    }
    {
        int rw = tiku_text_width(sf, right_s);
        int sw = l.footer.w - rw - 8;
        if (sw < 40) sw = 40;
        web_fit_text(sf, web_status_msg, sw, status_fit, sizeof status_fit);
        wmore_text(s, sf, l.footer.x, l.footer.y + 2, status_fit, quiet);
        wmore_text_right(s, sf, l.footer, right_s, quiet);
    }
}

/** @brief Dispatch window gestures and page interactions. */
static int web_event(tiku_window_t *w, const tiku_event_t *ev, void *ctx)
{
    tiku_rect_t r = tiku_window_content(w);
    web_layout_t l = web_layout(r);
    int had_press = (web_btn_pressed(l.reload_btn) != 0u) ||
                    (web_btn_pressed(l.open_btn) != 0u);

    (void)ctx;

    if (ev->type == TIKU_EVENT_DEACTIVATED) {
        web_sb_drag = 0;
        web_sb_held = 0;
        web_doc_down = 0;
        web_doc_dragged = 0;
        web_doc_down_link = TIKU_DOC_NONE;
        if (web_view_init) web_view.focus_link = TIKU_DOC_NONE;
        wmore_drag_cancel(web_ws, &web_drag, w);
        web_redraw();
        return 0;
    }

    /* Wheel scroll over document well or scrollbar. */
    if (ev->type == TIKU_EVENT_WHEEL && web_view_init &&
        (wmore_pt_in(l.doc_well, ev->x, ev->y) ||
         wmore_pt_in(l.doc_sb, ev->x, ev->y))) {
        int step = tiku_measure_height(TIKU_MEASURE_PLAIN) * 3;
        tiku_html_view_scroll(&web_view, web_view.scroll - ev->dy * step);
        web_redraw();
        return 0;
    }

    /* Scrollbar interaction. */
    if (ev->type == TIKU_EVENT_POINTER_DOWN && ev->button == 1u &&
        wmore_pt_in(l.doc_sb, ev->x, ev->y)) {
        int max_sc = 0;
        float pos = 0.0f, frac = 1.0f;
        web_scroll_metrics(l, &max_sc, &pos, &frac);
        if (max_sc > 0) {
            tiku_rect_t th = tiku_ui_scrollbar_thumb(l.doc_sb, pos, frac, 0);
            int step = tiku_measure_height(TIKU_MEASURE_PLAIN) * 2;
            if (ev->y < l.doc_sb.y + l.doc_sb.w) {
                tiku_html_view_scroll(&web_view, web_view.scroll - step);
                web_sb_held = -1;
            } else if (ev->y >= l.doc_sb.y + l.doc_sb.h - l.doc_sb.w) {
                tiku_html_view_scroll(&web_view, web_view.scroll + step);
                web_sb_held = 1;
            } else if (wmore_pt_in(th, ev->x, ev->y)) {
                web_sb_drag = 1;
                web_sb_drag_off = ev->y - th.y;
            } else if (ev->y < th.y) {
                tiku_html_view_scroll(&web_view, web_view.scroll - l.doc_vp.h);
            } else {
                tiku_html_view_scroll(&web_view, web_view.scroll + l.doc_vp.h);
            }
            web_redraw();
        }
        return 0;
    }
    if (ev->type == TIKU_EVENT_POINTER_MOVE && web_sb_drag) {
        int max_sc = 0;
        float pos = 0.0f, frac = 1.0f;
        web_scroll_metrics(l, &max_sc, &pos, &frac);
        tiku_rect_t th = tiku_ui_scrollbar_thumb(l.doc_sb, 0.0f, frac, 0);
        int track = l.doc_sb.h - 2 * l.doc_sb.w;
        int span = track - th.h;
        if (max_sc > 0 && span > 0) {
            int rel = (ev->y - web_sb_drag_off) - (l.doc_sb.y + l.doc_sb.w);
            if (rel < 0) rel = 0;
            if (rel > span) rel = span;
            tiku_html_view_scroll(&web_view, (rel * max_sc + span / 2) / span);
            web_redraw();
        }
        return 0;
    }
    if (ev->type == TIKU_EVENT_POINTER_UP && (web_sb_drag || web_sb_held)) {
        web_sb_drag = 0;
        web_sb_held = 0;
        web_redraw();
        return 0;
    }

    /* Touch scroll and link follow inside the sunken HTML document viewport. */
    if (ev->type == TIKU_EVENT_POINTER_DOWN && ev->button == 1u &&
        wmore_pt_in(l.doc_well, ev->x, ev->y)) {
        web_doc_down = 1;
        web_doc_dragged = 0;
        web_doc_down_x = ev->x;
        web_doc_down_y = ev->y;
        web_doc_down_scroll = web_view_init ? web_view.scroll : 0;
        web_doc_down_link = TIKU_DOC_NONE;
        if (web_view_init && web_view.doc != NULL &&
            wmore_pt_in(l.doc_vp, ev->x, ev->y)) {
            int dx = ev->x - l.doc_vp.x;
            int dy = ev->y - l.doc_vp.y + web_view.scroll;
            web_doc_down_link = tiku_doc_hit(web_view.doc, dx, dy).link;
            web_view.focus_link = web_doc_down_link;
        }
        web_redraw();
        return 0;
    }
    if (ev->type == TIKU_EVENT_POINTER_MOVE && web_doc_down) {
        int dx = ev->x - web_doc_down_x;
        int dy = ev->y - web_doc_down_y;
        if (!web_doc_dragged &&
            (dx >= WEB_DRAG_THRESH || dx <= -WEB_DRAG_THRESH ||
             dy >= WEB_DRAG_THRESH || dy <= -WEB_DRAG_THRESH)) {
            web_doc_dragged = 1;
            if (web_view_init) web_view.focus_link = TIKU_DOC_NONE;
        }
        if (web_doc_dragged && web_view_init) {
            tiku_html_view_scroll(&web_view, web_doc_down_scroll - dy);
            web_redraw();
        }
        return 0;
    }
    if (ev->type == TIKU_EVENT_POINTER_UP && web_doc_down) {
        int dragged = web_doc_dragged;
        int down_link = web_doc_down_link;
        int dx = abs(ev->x - web_doc_down_x);
        int dy = abs(ev->y - web_doc_down_y);
        web_doc_down = 0;
        web_doc_dragged = 0;
        web_doc_down_link = TIKU_DOC_NONE;
        if (web_view_init) web_view.focus_link = TIKU_DOC_NONE;
        if (!dragged && down_link != TIKU_DOC_NONE &&
            web_view_init && web_view.doc != NULL &&
            dx <= WEB_TAP_SLOP && dy <= WEB_TAP_SLOP) {
            const char *href = tiku_doc_link_href(web_view.doc, down_link);
            if (href != NULL && href[0] != '\0') {
                if (href[0] == '#') {
                    int ay = tiku_doc_anchor_y(web_view.doc, href + 1);
                    if (ay >= 0) tiku_html_view_scroll(&web_view, ay);
                } else {
                    surface_browser_url_t next;
                    if (surface_browser_url_resolve(&web_cur_url, href, &next)) {
                        web_start_fetch(&next);
                        return 0;
                    }
                }
            }
        }
        web_redraw();
        return 0;
    }

    /* Header/footer widget drag + Reload / Open buttons. */
    if (!wmore_drag_step(web_ws, &web_drag, w, ev, web_dirty)) {
        int now_press = (web_btn_pressed(l.reload_btn) != 0u) ||
                        (web_btn_pressed(l.open_btn) != 0u);
        if (had_press != now_press) web_redraw();
        return 0;
    }

    if (wmore_pt_in(l.reload_btn, web_drag.start_x, web_drag.start_y) &&
        wmore_pt_in(l.reload_btn, ev->x, ev->y)) {
        if (web_loading) {
            web_cancel_fetch();
            snprintf(web_status_msg, sizeof web_status_msg, "Stopped");
            web_redraw();
        } else {
            web_start_fetch(&web_cfg_url);
        }
        return 0;
    }
    if (wmore_pt_in(l.open_btn, web_drag.start_x, web_drag.start_y) &&
        wmore_pt_in(l.open_btn, ev->x, ev->y)) {
        surface_web_widget_launch_browser();
        web_redraw();
        return 0;
    }
    if (had_press) web_redraw();
    return 0;
}

/** @brief Release the page view and cancel outstanding work. */
static void web_destroy(tiku_window_t *w, void *ctx)
{
    (void)ctx;
    wmore_drag_cancel(web_ws, &web_drag, w);
    web_cancel_fetch();
    if (web_view_init) {
        tiku_html_view_free(&web_view);
        web_view_init = 0;
    }
    web_has_page = 0;
    web_win = NULL;
}

/*---------------------------------------------------------------------------*/
/* PUBLIC FUNCTIONS                                                          */
/*---------------------------------------------------------------------------*/

tiku_window_t *surface_web_widget_open(tiku_workspace_t *workspace,
                                       tiku_rect_t area, int *dirty,
                                       const char *path)
{
    web_ws = workspace;
    web_dirty = dirty;
    web_ensure_cfg();
    if (path != NULL && path[0] != '\0') {
        (void)surface_web_widget_set_url(path);
    }
    if (!web_win || !web_win->open) {
        int x = area.x + area.w - WEB_W - 36;
        int y = area.y + 44;
        tiku_rect_t frame;

        if (x < area.x + 8) x = area.x + 8;
        if (y + WEB_H > area.y + area.h - 8) y = area.y + 12;
        frame = (tiku_rect_t){ x, y, WEB_W, WEB_H };
        web_win = wmore_open_win(workspace, "Web Page", frame,
                                 web_paint, web_event, web_destroy);
        if (!web_win) return NULL;
        web_ensure_view();
        web_start_fetch(&web_cfg_url);
    }
    tiku_workspace_activate(workspace, web_win);
    if (dirty) *dirty = 1;
    return web_win;
}

void surface_web_widget_tick(int64_t now)
{
    web_last_now_us = now;
    if (!web_win || !web_win->open) return;

    if (web_loading && web_req_id != 0u) {
        if (now - web_last_poll_us < WEB_POLL_US && now >= web_last_poll_us) {
            return;
        }
        web_last_poll_us = now;
        surface_browser_fetch_status_t fs;
        surface_browser_fetch_poll(web_req_id, &fs);
        if (fs.state == SURFACE_BROWSER_FETCH_DONE ||
            fs.state == SURFACE_BROWSER_FETCH_ERROR) {
            uint32_t id = web_req_id;

            /* The widget shows the start of a page longer than its view
             * takes. */
            if (fs.state == SURFACE_BROWSER_FETCH_DONE &&
                fs.body_len > WEB_PAGE_BYTES) {
                surface_browser_fetch_cut(id, WEB_PAGE_BYTES);
                fs.body_len = WEB_PAGE_BYTES;
                fs.truncated = 1u;
            }
            web_finish_fetch(&fs, now);
            surface_browser_fetch_release(id);
            return;
        }
        if (fs.state == SURFACE_BROWSER_FETCH_IDLE) {
            /* Superseded by TikuBrowser; retry once idle. */
            web_loading = 0;
            web_req_id = 0u;
            web_next_fetch_us = now + WEB_RETRY_US;
            snprintf(web_status_msg, sizeof web_status_msg, "Queued refresh...");
            web_redraw();
            return;
        }
        web_anim_phase = (web_anim_phase + 1) & 15;
        web_redraw();
        return;
    }

    if (web_next_fetch_us > 0 && now >= web_next_fetch_us) {
        web_next_fetch_us = 0;
        web_start_fetch(&web_cfg_url);
    }
}

void surface_web_widget_status(surface_web_widget_status_t *out)
{
    if (out == NULL) return;
    web_ensure_cfg();
    memset(out, 0, sizeof *out);
    out->open = (web_win != NULL && web_win->open) ? 1 : 0;
    snprintf(out->url, sizeof out->url, "%s", web_cfg_url_str);
    out->refresh_min = web_refresh_min;
    out->status_code = web_status_code;
    out->loading = (uint8_t)(web_loading ? 1u : 0u);
    snprintf(out->updated, sizeof out->updated, "%s", web_updated);
    snprintf(out->status, sizeof out->status, "%s", web_status_msg);
    snprintf(out->summary, sizeof out->summary, "%.104s (%.79s)",
             web_cfg_url_str, web_status_msg);
}

int surface_web_widget_set_url(const char *url)
{
    surface_browser_url_t parsed;
    char fmt[SURFACE_BROWSER_URL_MAX];

    web_ensure_cfg();
    if (url == NULL || !surface_browser_url_parse(url, &parsed)) return 0;
    if (!surface_browser_url_format(&parsed, fmt, sizeof fmt)) return 0;
    web_cfg_url = parsed;
    snprintf(web_cfg_url_str, sizeof web_cfg_url_str, "%s", fmt);
    web_cur_url = parsed;
    snprintf(web_cur_url_str, sizeof web_cur_url_str, "%s", fmt);
    web_save_cfg();
    if (web_win && web_win->open) {
        web_has_page = 0;
        web_start_fetch(&web_cfg_url);
    }
    return 1;
}

int surface_web_widget_set_refresh_min(int minutes)
{
    web_ensure_cfg();
    if (minutes != 0 && minutes != 5 && minutes != 15) return 0;
    web_refresh_min = (uint16_t)minutes;
    web_save_cfg();
    if (web_win && web_win->open) {
        web_schedule_next_refresh(web_last_now_us);
        web_redraw();
    }
    return 1;
}

void surface_web_widget_reload(void)
{
    web_ensure_cfg();
    if (web_win && web_win->open) {
        web_start_fetch(&web_cfg_url);
    }
}

void surface_web_widget_launch_browser(void)
{
    web_ensure_cfg();
    surface_browser_open_url(web_cur_url_str[0] ? web_cur_url_str
                                                : web_cfg_url_str);
    if (!tiku_trk_builtin_shell_embed_raise(surface_browser_app.id)) {
        (void)tiku_trk_builtin_shell_launch("browser");
    }
}

void surface_web_widget_close(void)
{
    if (web_ws && web_win && web_win->open) {
        tiku_workspace_close(web_ws, web_win);
        web_win = NULL;
        if (web_dirty) *web_dirty = 1;
    }
}

void surface_web_widget_on_timezone_changed(void)
{
    if (web_win && web_win->open) {
        web_redraw();
    }
}
