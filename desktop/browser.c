/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * browser.c - Web browser
 *
 * Displays HTML from HTTP and HTTPS responses and handles links and navigation
 * in a desktop window.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "browser.h"
#include "browser_http.h"
#include "rss_feed.h"
#include "browser_filter.h"
#include "browser_images.h"
#include "browser_styles.h"
#include "tiku_dialog.h"
#include "tiku_field.h"
#include "tiku_field_event.h"
#include "tiku_font.h"
#include "tiku_gfx.h"
#include "tiku_html_view.h"
#include "tiku_iconpaint.h"
#include "tiku_msg.h"
#include "tiku_remote.h"
#include "tiku_ui.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

#define BR_WIN_W         740
#define BR_WIN_H         440
#define BR_PAD           8
#define BR_TB_H          28
#define BR_BM_H          22
#define BR_STATUS_H      20
#define BR_SB_W          16
#define BR_POLL_US       100000
#define BR_HIST_MAX      16
#define BR_DRAG_THRESH   6
#define BR_TAP_SLOP      14

/*---------------------------------------------------------------------------*/
/* PRIVATE TYPES                                                             */
/*---------------------------------------------------------------------------*/

enum {
    BR_BTN_NONE = -1,
    BR_BTN_BACK = 0,
    BR_BTN_FWD,
    BR_BTN_RELOAD,
    BR_BTN_HOME,
    BR_BTN_GO,
    BR_BTN_BM_BASE = 10
};

typedef struct {
    const char *label;
    const char *url;
} br_bookmark_t;

static const br_bookmark_t br_bookmarks[] = {
    { "Start",    "about:home" },
    { "CERN",     "http://info.cern.ch/" },
    { "Example",  "https://example.com/" },
    { "CNN",      "https://lite.cnn.com/" },
    { "HN",       "https://news.ycombinator.com/" },
    { "Lobsters", "https://lobste.rs/" },
    { "FrogFind", "http://frogfind.com/" },
    { "68k",      "http://68k.news/" }
};

#define BR_BM_COUNT ((int)(sizeof br_bookmarks / sizeof br_bookmarks[0]))

static const char br_home_html[] =
    "<h1>TikuBrowser</h1>"
    "<p>Lightweight web browser for simple HTML and text pages over "
    "HTTP and HTTPS (TLS 1.3 and TLS 1.2). Tap any link below, or "
    "enter an address or the words of a search in the bar above.</p>"
    "<hr>"
    "<h2>Simple Websites</h2>"
    "<ul>"
    "<li><a href='http://info.cern.ch/'>The First Website (CERN)</a>"
    " - info.cern.ch (HTTP)</li>"
    "<li><a href='https://example.com/'>Example Domain</a>"
    " - example.com (HTTPS)</li>"
    "<li><a href='https://lite.cnn.com/'>CNN Lite Headlines</a>"
    " - lite.cnn.com (HTTPS)</li>"
    "<li><a href='https://news.ycombinator.com/'>Hacker News</a>"
    " - news.ycombinator.com (HTTPS)</li>"
    "<li><a href='https://lobste.rs/'>Lobsters Tech News</a>"
    " - lobste.rs (HTTPS)</li>"
    "<li><a href='http://frogfind.com/'>FrogFind Retro Search</a>"
    " - frogfind.com (HTTP)</li>"
    "<li><a href='http://68k.news/'>68k News</a>"
    " - 68k.news (HTTP)</li>"
    "</ul>"
    "<hr>"
    "<p>A page is shown without its scripts, and up to 256 KB of it "
    "after they are left out. Words in the address bar are searched "
    "with DuckDuckGo. The first 12 pictures of a page in JPEG, PNG or "
    "BMP are shown. Drag vertically to scroll, tap links to follow "
    "them, or use the scrollbar on the right.</p>";

/* Bytes of one page's document: its text, layout and tables.  The page
 * view sizes them from the source length, near ten times a source of
 * SURFACE_BROWSER_PAGE_MAX bytes. */
#define BR_PAGE_MEMORY     (4u * 1024u * 1024u)
/* A page the document memory refuses is cut to three quarters and tried
 * again, down to this length. */
#define BR_PAGE_CUT_FLOOR  16384u

_Static_assert(SURFACE_BROWSER_FILTER_STYLE_MAX == TIKU_DOC_CSS_BYTES_MAX,
               "the filter keeps the style sheets the page view reads");

typedef struct {
    char url[SURFACE_BROWSER_URL_MAX];
    int  scroll;
} br_hist_entry_t;

/* What the page view draws besides the page's own content: the ends of
 * the selection, the link with the focus and the match of a search. */
typedef struct {
    int a, b, focus_link, match, match_len;
} br_marks_t;

typedef struct {
    const tiku_app_services_t *services;
    uint32_t                   id;
    int                        w, h;
    tiku_html_view_t           view;
    tiku_field_t               url_field;
    tiku_field_input_t         url_input;
    int                        url_focus;
    int                        text_focus_sent;
    surface_browser_url_t      cur_url;
    char                       cur_url_str[SURFACE_BROWSER_URL_MAX];
    char                       status[96];
    char                       proto_badge[16];
    /* Async network fetch state */
    uint32_t                   req_id;
    int                        loading;
    int                        pending_scroll;
    int                        anim_phase;
    int64_t                    last_poll_us;
    /* Back/Forward history */
    br_hist_entry_t            hist[BR_HIST_MAX];
    int                        hist_count;
    int                        hist_pos;
    /* Pointer interaction state */
    int                        press_btn;
    int                        sb_drag;
    int                        sb_drag_off;
    int                        sb_held;
    int                        doc_down;
    int                        doc_dragged;
    int                        doc_down_x;
    int                        doc_down_y;
    int                        doc_down_scroll;
    int                        doc_down_link;
    /* Pictures of the page shown, and the surface a paint draws them on. */
    surface_browser_images_t   images;
    tiku_surface_t            *paint_surface;
    /* Style sheets the page shown links to, while they are fetched; the
     * place the page was first shown at and the place asked for; how many
     * sheets the page is laid out with. */
    surface_browser_styles_t   styles;
    int                        shown_scroll;
    int                        wanted_scroll;
    int                        sheets;
    /* The page area's pixels as last drawn, kept so that a scroll draws
     * the rows it brings in and no others: document row d is the row d
     * modulo the area's height.  Its px is NULL while there are none.
     * While page_ok it holds the rows from page_top on, drawn with
     * page_marks under page_theme and the faces of page_fonts. */
    tiku_surface_t             page;
    int                        page_ok;
    int                        page_top;
    br_marks_t                 page_marks;
    const tiku_theme_t        *page_theme;
    unsigned                   page_fonts;
    unsigned                   page_stamp;
    /* Rows drawn into the page area's pixels since the window opened. */
    unsigned long              page_rows_drawn;
    int                        chrome_due;  /* the toolbar is not as drawn */
} br_state_t;

typedef struct {
    tiku_rect_t r_back;
    tiku_rect_t r_fwd;
    tiku_rect_t r_reload;
    tiku_rect_t r_home;
    tiku_rect_t r_url;
    tiku_rect_t r_go;
    tiku_rect_t r_bm[BR_BM_COUNT];
    int         bm_vis;
    tiku_rect_t doc_well;
    tiku_rect_t doc_vp;
    tiku_rect_t doc_sb;
    tiku_rect_t status_bar;
} br_layout_t;

int tiku_trk_builtin_shell_embed_damage(const char *descriptor_id,
                                        uint32_t win_id, tiku_rect_t rect)
    __attribute__((weak));

static br_state_t *active_browser;
static char        pending_open_url[SURFACE_BROWSER_URL_MAX];

static void navigate_url(br_state_t *st, const surface_browser_url_t *u,
                         int push_history, int restore_scroll);

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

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

/** @brief Have the window drawn again, its page area from the page. */
static void request_redraw(br_state_t *st)
{
    st->page_ok = 0;
    st->chrome_due = 0;
    if (st->services && st->services->redraw && st->id) {
        st->services->redraw(st->services->ctx, st->id);
    }
}

static void compute_layout(const br_state_t *st, br_layout_t *L);

/**
 * @brief Have the window drawn again after a change of the page's place,
 *        of the link with the focus, of the scroll bar or of the status
 *        line alone.
 *
 * The page area's pixels stay as they are for the paint to scroll, and
 * the desktop is asked for the part of the window from the page well
 * down.  It is asked for the window when the toolbar has changed since
 * the window was last asked for, or when it takes no part.
 */
static void request_scroll_redraw(br_state_t *st)
{
    br_layout_t L;

    if (st->id == 0u) return;
    compute_layout(st, &L);
    if (!st->chrome_due &&
        (uintptr_t)tiku_trk_builtin_shell_embed_damage != 0u &&
        tiku_trk_builtin_shell_embed_damage(
            surface_browser_app.id, st->id,
            (tiku_rect_t){ 0, L.doc_well.y, st->w, st->h - L.doc_well.y })) {
        return;
    }
    st->chrome_due = 0;
    if (st->services && st->services->redraw) {
        st->services->redraw(st->services->ctx, st->id);
    }
}

/** @brief Have the window drawn again after a change of the toolbar: the
 *  page area's pixels stay as they are. */
static void request_chrome_redraw(br_state_t *st)
{
    st->chrome_due = 1;
    request_scroll_redraw(st);
}

static void sync_text_focus(br_state_t *st, int focused)
{
    int active = focused ? 1 : 0;

    if (st->url_focus != active) st->chrome_due = 1;
    st->url_focus = active;
    if (!active) {
        st->url_field.sel_a = st->url_field.caret;
        st->url_field.sel_b = st->url_field.caret;
    }
    if (st->text_focus_sent != active) {
        st->text_focus_sent = active;
#ifdef TIKU_MSG_TEXT_FOCUS
        (void)tiku_app_text_focus(st->services, st->id, active);
#endif
    }
}

static void set_url_field_text(br_state_t *st, const char *text)
{
    tiku_field_start(&st->url_field, text ? text : "");
    tiku_field_input_init(&st->url_input);
    st->url_field.sel_a = st->url_field.caret;
    st->url_field.sel_b = st->url_field.caret;
}

static void compute_layout(const br_state_t *st, br_layout_t *L)
{
    const tiku_font_t *plain = tiku_font_plain();
    int w = st->w > 240 ? st->w : 240;
    int h = st->h > 180 ? st->h : 180;
    int x = BR_PAD;
    int y = 6;
    int btn_w = 28;
    int go_w = tiku_ui_button_w("Go", 44);
    int rel_w = st->loading ? tiku_ui_button_w("Stop", 46) : btn_w;

    memset(L, 0, sizeof *L);

    L->r_back = (tiku_rect_t){ x, y, btn_w, BR_TB_H };
    x += btn_w + 4;
    L->r_fwd = (tiku_rect_t){ x, y, btn_w, BR_TB_H };
    x += btn_w + 4;
    L->r_reload = (tiku_rect_t){ x, y, rel_w, BR_TB_H };
    x += rel_w + 4;
    L->r_home = (tiku_rect_t){ x, y, btn_w, BR_TB_H };
    x += btn_w + 6;

    L->r_go = (tiku_rect_t){ w - BR_PAD - go_w, y, go_w, BR_TB_H };
    {
        int uw = L->r_go.x - 6 - x;
        if (uw < 60) uw = 60;
        L->r_url = (tiku_rect_t){ x, y + 1, uw, BR_TB_H - 2 };
    }

    /* Quick bookmarks bar. */
    {
        int bx = BR_PAD;
        int by = y + BR_TB_H + 5;
        int right_limit = w - BR_PAD;
        L->bm_vis = 0;
        for (int i = 0; i < BR_BM_COUNT; i++) {
            int bw = tiku_text_width(plain, br_bookmarks[i].label) + 18;
            if (bw < 44) bw = 44;
            if (bx + bw > right_limit) break;
            L->r_bm[i] = (tiku_rect_t){ bx, by, bw, BR_BM_H };
            bx += bw + 4;
            L->bm_vis = i + 1;
        }
    }

    /* Document well, inner padded viewport, and right scrollbar. */
    {
        int doc_y = y + BR_TB_H + 5 + BR_BM_H + 6;
        int doc_h = h - doc_y - BR_STATUS_H - 4;
        if (doc_h < 40) doc_h = 40;
        int well_w = w - 2 * BR_PAD - BR_SB_W;
        if (well_w < 80) well_w = 80;
        L->doc_well = (tiku_rect_t){ BR_PAD, doc_y, well_w, doc_h };
        L->doc_vp = (tiku_rect_t){
            L->doc_well.x + 10,
            L->doc_well.y + 8,
            L->doc_well.w > 20 ? L->doc_well.w - 20 : L->doc_well.w,
            L->doc_well.h > 16 ? L->doc_well.h - 16 : L->doc_well.h
        };
        L->doc_sb = (tiku_rect_t){
            L->doc_well.x + L->doc_well.w,
            L->doc_well.y,
            BR_SB_W,
            L->doc_well.h
        };
    }

    L->status_bar = (tiku_rect_t){ 0, h - BR_STATUS_H, w, BR_STATUS_H };
}

static void save_current_scroll(br_state_t *st)
{
    if (st->hist_pos >= 0 && st->hist_pos < st->hist_count) {
        st->hist[st->hist_pos].scroll = st->view.scroll;
    }
}

static void push_history(br_state_t *st, const char *url_str)
{
    if (url_str == NULL || url_str[0] == '\0') return;
    if (st->hist_pos >= 0 && st->hist_pos < st->hist_count &&
        strcmp(st->hist[st->hist_pos].url, url_str) == 0) {
        return;
    }
    save_current_scroll(st);
    if (st->hist_pos + 1 < st->hist_count) {
        st->hist_count = st->hist_pos + 1;
    }
    if (st->hist_count >= BR_HIST_MAX) {
        memmove(&st->hist[0], &st->hist[1],
                (size_t)(BR_HIST_MAX - 1) * sizeof st->hist[0]);
        st->hist_count = BR_HIST_MAX - 1;
    }
    snprintf(st->hist[st->hist_count].url,
             sizeof st->hist[0].url, "%s", url_str);
    st->hist[st->hist_count].scroll = 0;
    st->hist_pos = st->hist_count;
    st->hist_count++;
}

static void escape_html_copy(const char *src, char *dst, size_t cap)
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

/** @brief Show @p html scrolled to @p fragment or @p scroll_to; a page the
 *  document memory refuses is replaced by a notice.
 *  @return whether @p html itself is shown */
static int load_html_page(br_state_t *st, const char *html, int scroll_to,
                          const char *fragment)
{
    br_layout_t L;
    int shown;

    /* The page before this one is gone, and its pictures and its style
     * sheets with it. */
    surface_browser_images_clear(&st->images);
    surface_browser_styles_clear(&st->styles);
    st->sheets = 0;
    shown = tiku_html_view_load(&st->view, html, NULL);
    compute_layout(st, &L);
    if (!shown) {
        (void)tiku_html_view_load(
            &st->view,
            "<h2>Page Too Large</h2>"
            "<p>This page exceeded the browser document memory limit.</p>"
            "<p><a href='about:home'>Return to Start Page</a></p>",
            NULL);
    }
    tiku_html_view_resize(&st->view, L.doc_vp);
    if (fragment != NULL && fragment[0] != '\0' && st->view.doc != NULL) {
        int ay = tiku_doc_anchor_y(st->view.doc, fragment);
        if (ay >= 0) {
            tiku_html_view_scroll(&st->view, ay);
            return shown;
        }
    }
    tiku_html_view_scroll(&st->view, scroll_to > 0 ? scroll_to : 0);
    return shown;
}

static void load_error_page(br_state_t *st, const char *title,
                            const char *url_str, const char *detail)
{
    char e_title[80];
    char e_url[SURFACE_BROWSER_URL_MAX + 32u];
    char e_detail[160];
    char html[1024];

    escape_html_copy(title, e_title, sizeof e_title);
    escape_html_copy(url_str, e_url, sizeof e_url);
    escape_html_copy(detail, e_detail, sizeof e_detail);
    snprintf(html, sizeof html,
             "<h2>%s</h2>"
             "<p><strong>Address:</strong> <code>%s</code></p>"
             "<p>%s</p>"
             "<hr>"
             "<p><a href='about:home'>Open Start Page</a></p>",
             e_title, e_url, e_detail);
    load_html_page(st, html, 0, NULL);
}

static void cancel_active_fetch(br_state_t *st)
{
    if (st->req_id != 0u) {
        surface_browser_fetch_cancel(st->req_id);
        st->req_id = 0u;
    }
    st->loading = 0;
}

static void load_about_page(br_state_t *st, const surface_browser_url_t *u,
                            int push_hist, int restore_scroll)
{
    cancel_active_fetch(st);
    st->cur_url = *u;
    (void)surface_browser_url_format(u, st->cur_url_str, sizeof st->cur_url_str);
    set_url_field_text(st, st->cur_url_str);
    if (push_hist) push_history(st, st->cur_url_str);
    snprintf(st->proto_badge, sizeof st->proto_badge, "LOCAL");
    if (strcmp(u->path, "blank") == 0) {
        load_html_page(st, "<p></p>", 0, NULL);
        snprintf(st->status, sizeof st->status, "about:blank");
    } else {
        load_html_page(st, br_home_html, restore_scroll, u->fragment);
        snprintf(st->status, sizeof st->status, "Start Page");
    }
    request_redraw(st);
}

static void navigate_url(br_state_t *st, const surface_browser_url_t *u,
                         int push_hist, int restore_scroll)
{
    char fmt[SURFACE_BROWSER_URL_MAX];

    if (u == NULL || u->scheme == SURFACE_BROWSER_SCHEME_NONE) return;
    if (u->scheme == SURFACE_BROWSER_SCHEME_ABOUT) {
        load_about_page(st, u, push_hist, restore_scroll);
        return;
    }

    cancel_active_fetch(st);
    st->cur_url = *u;
    (void)surface_browser_url_format(u, fmt, sizeof fmt);
    snprintf(st->cur_url_str, sizeof st->cur_url_str, "%s", fmt);
    set_url_field_text(st, fmt);
    if (push_hist) push_history(st, fmt);

    st->pending_scroll = restore_scroll;
    snprintf(st->proto_badge, sizeof st->proto_badge, "%s",
             u->scheme == SURFACE_BROWSER_SCHEME_HTTPS ? "HTTPS" : "HTTP");

    st->req_id = surface_browser_fetch_start(u);
    if (st->req_id == 0u) {
        st->loading = 0;
        snprintf(st->status, sizeof st->status, "Network fetch unavailable");
        load_error_page(st, "Cannot Open Page", fmt,
                        "Network fetch service is not available in this build.");
    } else {
        st->loading = 1;
        st->anim_phase = 0;
        snprintf(st->status, sizeof st->status, "Resolving %s...", u->host);
    }
    request_redraw(st);
}

static void navigate_input(br_state_t *st, const char *raw)
{
    surface_browser_url_t u;
    char search[SURFACE_BROWSER_URL_MAX];

    if (raw == NULL || raw[0] == '\0') return;
    if (surface_browser_search_url(raw, search, sizeof search)) raw = search;
    if (!surface_browser_url_parse(raw, &u)) {
        snprintf(st->status, sizeof st->status, "Unsupported or invalid URL");
        load_error_page(st, "Invalid Address", raw,
                        "Only http://, https://, and about: addresses are supported.");
        request_redraw(st);
        return;
    }
    navigate_url(st, &u, 1, 0);
}

static void follow_link(br_state_t *st, const char *href)
{
    surface_browser_url_t resolved;
    char target[SURFACE_BROWSER_URL_MAX];

    if (href == NULL || href[0] == '\0') return;
    /* A search result is opened at its own address, not through the
     * search service's link to it. */
    if (surface_browser_search_target(href, target, sizeof target)) href = target;
    if (href[0] == '#') {
        if (st->view.doc != NULL) {
            int ay = tiku_doc_anchor_y(st->view.doc, href + 1);
            if (ay >= 0) {
                tiku_html_view_scroll(&st->view, ay);
                request_scroll_redraw(st);
            }
        }
        return;
    }
    if (!surface_browser_url_resolve(&st->cur_url, href, &resolved)) {
        snprintf(st->status, sizeof st->status, "Unsupported link scheme");
        request_scroll_redraw(st);
        return;
    }
    /* Same-page fragment link? Jump without re-fetching. */
    if (resolved.scheme == st->cur_url.scheme &&
        resolved.port == st->cur_url.port &&
        strcmp(resolved.host, st->cur_url.host) == 0 &&
        strcmp(resolved.path, st->cur_url.path) == 0 &&
        resolved.fragment[0] != '\0') {
        if (st->view.doc != NULL) {
            int ay = tiku_doc_anchor_y(st->view.doc, resolved.fragment);
            if (ay >= 0) {
                tiku_html_view_scroll(&st->view, ay);
                request_scroll_redraw(st);
                return;
            }
        }
    }
    navigate_url(st, &resolved, 1, 0);
}

static void on_view_link(void *ctx, const char *href)
{
    follow_link((br_state_t *)ctx, href);
}

static void go_back(br_state_t *st)
{
    surface_browser_url_t u;
    if (st->hist_pos <= 0) return;
    save_current_scroll(st);
    st->hist_pos--;
    if (surface_browser_url_parse(st->hist[st->hist_pos].url, &u)) {
        navigate_url(st, &u, 0, st->hist[st->hist_pos].scroll);
    }
}

static void go_forward(br_state_t *st)
{
    surface_browser_url_t u;
    if (st->hist_pos + 1 >= st->hist_count) return;
    save_current_scroll(st);
    st->hist_pos++;
    if (surface_browser_url_parse(st->hist[st->hist_pos].url, &u)) {
        navigate_url(st, &u, 0, st->hist[st->hist_pos].scroll);
    }
}

static void go_home(br_state_t *st)
{
    surface_browser_url_t u;
    if (surface_browser_url_parse("about:home", &u)) {
        navigate_url(st, &u, 1, 0);
    }
}

static void go_reload_or_stop(br_state_t *st)
{
    if (st->loading) {
        cancel_active_fetch(st);
        snprintf(st->status, sizeof st->status, "Stopped");
        request_redraw(st);
        return;
    }
    navigate_url(st, &st->cur_url, 0, st->view.scroll);
}

static void format_size(uint32_t bytes, char *out, size_t cap)
{
    if (bytes < 1024u) {
        snprintf(out, cap, "%u B", (unsigned)bytes);
    } else {
        uint32_t kb10 = (bytes * 10u) / 1024u;
        snprintf(out, cap, "%u.%u KB", (unsigned)(kb10 / 10u),
                 (unsigned)(kb10 % 10u));
    }
}

/** @brief List the pictures of the page shown, to be fetched. */
static void take_pictures(br_state_t *st)
{
    br_layout_t L;

    compute_layout(st, &L);
    surface_browser_images_page(&st->images, st->view.doc, &st->cur_url,
                                L.doc_vp.w - 2 * BR_PAD);
}

/**
 * @brief Lay the page shown out again with the linked sheets that arrived.
 *
 * A reader who has not moved the page is taken to the place asked for at
 * its load, by fragment or by offset; one who has stays at the offset
 * reached.  A page the document memory refuses with its sheets stays as
 * it is shown.
 */
static void restyle_page(br_state_t *st)
{
    br_layout_t L;
    int scroll = st->view.scroll;
    int moved = scroll != st->shown_scroll;

    if (tiku_html_view_load(&st->view, st->styles.page, st->styles.css)) {
        st->sheets = st->styles.kept;
        compute_layout(st, &L);
        tiku_html_view_resize(&st->view, L.doc_vp);
        if (!moved) {
            int ay = st->cur_url.fragment[0] != '\0'
                         ? tiku_doc_anchor_y(st->view.doc, st->cur_url.fragment)
                         : -1;

            scroll = ay >= 0 ? ay : st->wanted_scroll;
        }
        tiku_html_view_scroll(&st->view, scroll > 0 ? scroll : 0);
        request_redraw(st);
    }
}

static void handle_fetch_complete(br_state_t *st,
                                  const surface_browser_fetch_status_t *fs)
{
    char sz[24];
    const char *proto = fs->is_tls ? "HTTPS" : "HTTP";
    uint32_t req_id = st->req_id;
    int truncated = fs->truncated;
    int page_shown = 0;

    st->loading = 0;
    st->req_id = 0u;

    if (fs->state == SURFACE_BROWSER_FETCH_ERROR) {
        const char *err = fs->error[0] ? fs->error : "Could not load page";
        snprintf(st->status, sizeof st->status, "Error: %s", err);
        load_error_page(st, "Cannot Open Page", st->cur_url_str, err);
        surface_browser_fetch_release(req_id);
        request_redraw(st);
        return;
    }

    if (fs->final_url[0] != '\0') {
        surface_browser_url_t parsed;
        if (surface_browser_url_parse(fs->final_url, &parsed)) {
            st->cur_url = parsed;
        }
        snprintf(st->cur_url_str, sizeof st->cur_url_str, "%s", fs->final_url);
        if (!st->url_focus) {
            set_url_field_text(st, st->cur_url_str);
        }
        if (st->hist_pos >= 0 && st->hist_pos < st->hist_count) {
            snprintf(st->hist[st->hist_pos].url,
                     sizeof st->hist[0].url, "%s", st->cur_url_str);
        }
    }

    snprintf(st->proto_badge, sizeof st->proto_badge, "%s", proto);
    format_size(fs->raw_len, sz, sizeof sz);
    snprintf(st->status, sizeof st->status, "%s %u - %s%s",
             proto, (unsigned)fs->status_code, sz,
             truncated ? " (truncated)" : "");

    if (fs->body == NULL || fs->body_len == 0u) {
        char msg[80];
        snprintf(msg, sizeof msg, "Server returned HTTP %u with an empty body.",
                 (unsigned)fs->status_code);
        load_error_page(st, "Empty Response", st->cur_url_str, msg);
    } else if (surface_rss_is_feed(fs->content_type, fs->body, fs->body_len)) {
        surface_rss_feed_t *feed = malloc(sizeof *feed);
        char *rendered = malloc(32768u);
        if (feed != NULL && rendered != NULL &&
            surface_rss_parse(fs->body, fs->body_len, st->cur_url_str, feed) &&
            surface_rss_render_feed_html(feed, rendered, 32768u) > 0u) {
            snprintf(st->status, sizeof st->status, "%s RSS/Atom - %d stories",
                     proto, feed->item_count);
            load_html_page(st, rendered, st->pending_scroll, NULL);
        } else {
            load_html_page(st, fs->body, st->pending_scroll, NULL);
        }
        free(rendered);
        free(feed);
    } else if (fs->content_type[0] == '\0' ||
               ci_starts_with(fs->content_type, "text/html") ||
               ci_starts_with(fs->content_type, "application/xhtml")) {
        uint32_t len = fs->body_len;

        /* fs->body is the fetch's own page: a cut shortens it in place. */
        while (!(page_shown = load_html_page(st, fs->body, st->pending_scroll,
                                             st->cur_url.fragment)) &&
               len > BR_PAGE_CUT_FLOOR) {
            len = len / 4u * 3u;
            surface_browser_fetch_cut(req_id, len);
            truncated = 1;
        }
        if (truncated && !fs->truncated) {
            snprintf(st->status, sizeof st->status, "%s %u - %s (truncated)",
                     proto, (unsigned)fs->status_code, sz);
        }
        if (page_shown &&
            surface_browser_styles_page(&st->styles, fs->body,
                                        (uint32_t)strlen(fs->body),
                                        &st->cur_url) > 0) {
            /* The pictures wait for the layout the sheets give. */
            st->shown_scroll = st->view.scroll;
            st->wanted_scroll = st->pending_scroll;
        } else if (page_shown) {
            take_pictures(st);
        }
    } else if (ci_starts_with(fs->content_type, "text/") ||
               ci_starts_with(fs->content_type, "application/json") ||
               ci_starts_with(fs->content_type, "application/xml")) {
        size_t cap = (size_t)fs->body_len * 2u + 512u;
        if (cap > SURFACE_BROWSER_PAGE_MAX) cap = SURFACE_BROWSER_PAGE_MAX;
        char *wrapped = malloc(cap);
        if (wrapped != NULL) {
            (void)surface_browser_wrap_text(st->cur_url_str, fs->body,
                                            fs->body_len, wrapped, cap);
            load_html_page(st, wrapped, st->pending_scroll, NULL);
            free(wrapped);
        } else {
            load_html_page(st, fs->body, st->pending_scroll, NULL);
        }
    } else {
        char msg[120];
        snprintf(msg, sizeof msg,
                 "Content type '%s' (%s) cannot be displayed directly.",
                 fs->content_type, sz);
        load_error_page(st, "Unsupported Content Type", st->cur_url_str, msg);
    }
    surface_browser_fetch_release(req_id);
    st->pending_scroll = 0;
    request_redraw(st);
}

static void poll_fetch(br_state_t *st)
{
    surface_browser_fetch_status_t fs;
    char next_status[96];

    if (!st->loading || st->req_id == 0u) return;
    surface_browser_fetch_poll(st->req_id, &fs);

    if (fs.state == SURFACE_BROWSER_FETCH_DONE ||
        fs.state == SURFACE_BROWSER_FETCH_ERROR) {
        handle_fetch_complete(st, &fs);
        return;
    }

    st->anim_phase = (st->anim_phase + 1) & 15;
    if (fs.state == SURFACE_BROWSER_FETCH_DNS) {
        snprintf(next_status, sizeof next_status, "Resolving %s...",
                 st->cur_url.host);
    } else if (fs.state == SURFACE_BROWSER_FETCH_CONNECT) {
        snprintf(next_status, sizeof next_status, "Connecting to %s...",
                 st->cur_url.host);
    } else if (fs.state == SURFACE_BROWSER_FETCH_TLS) {
        snprintf(next_status, sizeof next_status, "TLS handshake with %s...",
                 st->cur_url.host);
    } else if (fs.state == SURFACE_BROWSER_FETCH_READING) {
        char got[24];

        format_size(fs.body_len, got, sizeof got);
        snprintf(next_status, sizeof next_status, "Reading %.48s... %s",
                 st->cur_url.host, got);
    } else {
        snprintf(next_status, sizeof next_status, "Loading %s...",
                 st->cur_url.host);
    }
    snprintf(st->status, sizeof st->status, "%s", next_status);
    request_scroll_redraw(st);
}

/*---------------------------------------------------------------------------*/
/* PAINTING                                                                  */
/*---------------------------------------------------------------------------*/

static void draw_nav_button(tiku_surface_t *s, tiku_rect_t r,
                            const char *icon_name, const char *fallback,
                            int enabled, int pressed)
{
    unsigned state = TIKU_S_NORMAL;
    if (!enabled) state |= TIKU_S_DISABLED;
    else if (pressed) state |= TIKU_S_PRESSED;

    tiku_ui_button(s, r, "", state);
    if (icon_name != NULL) {
        int isz = 16;
        int ix = r.x + (r.w - isz) / 2 + (pressed && enabled ? 1 : 0);
        int iy = r.y + (r.h - isz) / 2 + (pressed && enabled ? 1 : 0);
        int ok = enabled ? tiku_icon_paint(s, icon_name, ix, iy, isz)
                         : tiku_icon_paint_dim(s, icon_name, ix, iy, isz,
                                               0.6f, TIKU_C_PANEL);
        if (ok) return;
    }
    {
        const tiku_font_t *f = tiku_font_bold();
        int tw = tiku_text_width(f, fallback);
        int tx = r.x + (r.w - tw) / 2 + (pressed && enabled ? 1 : 0);
        int ty = r.y + (r.h - f->height) / 2 + f->ascent +
                 (pressed && enabled ? 1 : 0);
        tiku_text(s, f, tx, ty, fallback,
                  enabled ? TIKU_C_TEXT : tiku_ink(TIKU_INK_FAINT));
    }
}

static void get_scroll_metrics(const br_state_t *st, const br_layout_t *L,
                               int *max_sc_out, float *pos_out,
                               float *frac_out)
{
    int doc_h = st->view.doc ? tiku_doc_height(st->view.doc) : 0;
    int vp_h = L->doc_vp.h > 1 ? L->doc_vp.h : 1;
    int max_sc = doc_h > vp_h ? (doc_h - vp_h) : 0;
    float frac = (doc_h > vp_h) ? ((float)vp_h / (float)doc_h) : 1.0f;
    float pos = (max_sc > 0) ? ((float)st->view.scroll / (float)max_sc) : 0.0f;
    if (pos < 0.0f) pos = 0.0f;
    if (pos > 1.0f) pos = 1.0f;
    if (max_sc_out) *max_sc_out = max_sc;
    if (pos_out) *pos_out = pos;
    if (frac_out) *frac_out = frac;
}

/*---------------------------------------------------------------------------*/
/* THE PAGE AREA'S PIXELS                                                    */
/*---------------------------------------------------------------------------*/

static br_marks_t page_marks(const br_state_t *st)
{
    return (br_marks_t){ st->view.a, st->view.b, st->view.focus_link,
                         st->view.match, st->view.match_len };
}

/**
 * @brief Draw document rows @p d0 up to @p d1 into the page area's pixels.
 *
 * The rows are cut to those the area holds for the view's place.  Row d
 * of the document is kept at row d modulo the area's height, so the rows
 * are drawn in one run or in two.
 */
static void page_rows(br_state_t *st, int d0, int d1)
{
    tiku_surface_t *p = &st->page;
    tiku_rect_t vp = st->view.viewport;
    int top = st->view.scroll;
    int h = p->h;

    if (d0 < top) d0 = top;
    if (d1 > top + h) d1 = top + h;
    st->paint_surface = p;
    while (d0 < d1) {
        int row = d0 % h;
        int n = d1 - d0 < h - row ? d1 - d0 : h - row;

        st->view.scroll = d0;
        tiku_html_view_draw(&st->view, p, (tiku_rect_t){ 0, row, p->w, n });
        st->page_rows_drawn += (unsigned long)n;
        d0 += n;
    }
    st->paint_surface = NULL;
    st->view.scroll = top;
    tiku_html_view_resize(&st->view, vp);
}

/** @brief Draw again the rows of the page area that the words of link
 *  @p link stand on. */
static void page_link_rows(br_state_t *st, int link)
{
    const tiku_doc_t *d = st->view.doc;
    int first = 0, count = 0, y0 = 0, y1 = 0;

    if (!tiku_doc_link_pieces(d, link, &first, &count)) return;
    for (int k = first; k < first + count; k++) {
        tiku_rect_t r = tiku_doc_piece_rect(d, k);

        if (k == first || r.y < y0) y0 = r.y;
        if (k == first || r.y + r.h > y1) y1 = r.y + r.h;
    }
    if (y1 > y0) page_rows(st, y0, y1);
}

/** @brief Give up the page area's pixels. */
static void page_free(br_state_t *st)
{
    free(st->page.px);
    memset(&st->page, 0, sizeof st->page);
    st->page_ok = 0;
}

/**
 * @brief Bring the page area's pixels up to what the view shows in @p vp.
 *
 * After a scroll the rows it brings in are drawn, and after a change of
 * the link with the focus the rows of the two links; every row is drawn
 * for a page, a selection, a search match, a theme, a face or an area
 * that is no longer the one drawn.
 *
 * @return 1 when the pixels hold the page area; 0 when there is no page,
 *         no memory for the pixels, or @p s records what is drawn on it
 */
static int page_ready(br_state_t *st, const tiku_surface_t *s, tiku_rect_t vp)
{
    int scale = s->scale > 0 ? s->scale : 1;
    br_marks_t marks = page_marks(st), was = st->page_marks;
    int top, moved, whole;

    if (st->view.doc == NULL || vp.w < 1 || vp.h < 1 || s->record != NULL) {
        return 0;
    }
    if (st->page.px != NULL &&
        (st->page.w != vp.w || st->page.h != vp.h || st->page.scale != scale)) {
        page_free(st);
    }
    if (st->page.px == NULL) {
        st->page.px = malloc((size_t)vp.w * scale * (size_t)vp.h * scale *
                             sizeof *st->page.px);
        if (st->page.px == NULL) return 0;
        st->page.w = vp.w;
        st->page.h = vp.h;
        st->page.scale = scale;
        tiku_clip_reset(&st->page);
    }
    /* The layout for this width, and the place held inside the page. */
    tiku_html_view_resize(&st->view, vp);
    top = st->view.scroll;
    moved = top - st->page_top;
    whole = !st->page_ok || st->page_theme != tiku_theme() ||
            st->page_fonts != tiku_font_generation() ||
            st->page_stamp != st->view.doc->laid_font_stamp ||
            marks.a != was.a || marks.b != was.b ||
            marks.match != was.match || marks.match_len != was.match_len;
    if (whole) {
        page_rows(st, top, top + vp.h);
    } else {
        if (moved > 0) page_rows(st, st->page_top + vp.h, top + vp.h);
        if (moved < 0) page_rows(st, top, st->page_top);
        if (marks.focus_link != was.focus_link) {
            page_link_rows(st, was.focus_link);
            page_link_rows(st, marks.focus_link);
        }
    }
    st->page_ok = 1;
    st->page_top = top;
    st->page_marks = marks;
    st->page_theme = tiku_theme();
    st->page_fonts = tiku_font_generation();
    st->page_stamp = st->view.doc->laid_font_stamp;
    return 1;
}

/** @brief Copy the page area's pixels to @p vp of @p s, and leave the clip
 *  of @p s at @p dirty.  A surface drawn in part holds its drawing to the
 *  part (tiku_clip_damage()), which a clip set on it stays inside. */
static void page_show(const br_state_t *st, tiku_surface_t *s, tiku_rect_t vp,
                      tiku_rect_t dirty)
{
    tiku_surface_t part;
    int h = st->page.h;
    int first = st->page_top % h;

    tiku_clip_set(s, vp);
    if (tiku_surface_view(&part, &st->page,
                          (tiku_rect_t){ 0, first, st->page.w, h - first }) == 0) {
        tiku_blit(s, vp.x, vp.y, &part);
    }
    if (first > 0 &&
        tiku_surface_view(&part, &st->page,
                          (tiku_rect_t){ 0, 0, st->page.w, first }) == 0) {
        tiku_blit(s, vp.x, vp.y + h - first, &part);
    }
    tiku_clip_set(s, dirty);
}

/**
 * @brief Set the clip of @p s to one part of @p dirty beside @p hole.
 *
 * @p n names the part: 0 above the hole, 1 below it, 2 left of it and 3
 * right of it; the four together are @p dirty less the hole.  A part
 * with no pixels leaves an empty clip.
 */
static void clip_beside(tiku_surface_t *s, tiku_rect_t dirty, tiku_rect_t hole,
                        int n)
{
    int right = dirty.x + dirty.w, bottom = dirty.y + dirty.h;

    tiku_clip_set(s,
        n == 0 ? (tiku_rect_t){ dirty.x, dirty.y, dirty.w, hole.y - dirty.y } :
        n == 1 ? (tiku_rect_t){ dirty.x, hole.y + hole.h, dirty.w,
                                bottom - (hole.y + hole.h) } :
        n == 2 ? (tiku_rect_t){ dirty.x, hole.y, hole.x - dirty.x, hole.h } :
                 (tiku_rect_t){ hole.x + hole.w, hole.y,
                                right - (hole.x + hole.w), hole.h });
}

/** @brief Draw the toolbar, the bookmarks and the groove under them. */
static void draw_toolbar(br_state_t *st, tiku_surface_t *s,
                         const br_layout_t *L)
{
    int can_back = st->hist_pos > 0;
    int can_fwd = st->hist_pos + 1 < st->hist_count;

    /* Top navigation toolbar. */
    draw_nav_button(s, L->r_back, "nav_back", "<", can_back,
                    st->press_btn == BR_BTN_BACK);
    draw_nav_button(s, L->r_fwd, "nav_forward", ">", can_fwd,
                    st->press_btn == BR_BTN_FWD);
    if (st->loading) {
        tiku_ui_button(s, L->r_reload, "Stop",
                       st->press_btn == BR_BTN_RELOAD ? TIKU_S_PRESSED
                                                      : TIKU_S_NORMAL);
    } else {
        draw_nav_button(s, L->r_reload, "nav_reload", "R", 1,
                        st->press_btn == BR_BTN_RELOAD);
    }
    draw_nav_button(s, L->r_home, "home", "H", 1,
                    st->press_btn == BR_BTN_HOME);

    tiku_ui_textfield_field(s, L->r_url, &st->url_field, &st->url_input,
                            st->url_focus ? TIKU_S_FOCUS : TIKU_S_NORMAL);
    {
        unsigned go_st = st->url_focus ? TIKU_S_DEFAULT : TIKU_S_NORMAL;
        if (st->press_btn == BR_BTN_GO) go_st |= TIKU_S_PRESSED;
        tiku_ui_button(s, L->r_go, "Go", go_st);
    }

    /* Quick bookmarks bar. */
    for (int i = 0; i < L->bm_vis; i++) {
        unsigned bm_st = (st->press_btn == BR_BTN_BM_BASE + i)
                             ? TIKU_S_PRESSED : TIKU_S_NORMAL;
        tiku_ui_button(s, L->r_bm[i], br_bookmarks[i].label, bm_st);
    }

    /* The groove under the bookmarks. */
    {
        int sep_y = L->doc_well.y - 4;
        tiku_hline(s, BR_PAD, sep_y, s->w - 2 * BR_PAD,
                   tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_2));
        tiku_hline(s, BR_PAD, sep_y + 1, s->w - 2 * BR_PAD,
                   tiku_tint(TIKU_C_PANEL, TIKU_LIGHTEN_2));
    }
}

static void browser_paint(void *ctx, uint32_t id, tiku_surface_t *s)
{
    br_state_t *st = ctx;
    (void)id;
    br_layout_t L;
    const tiku_font_t *plain = tiku_font_plain();
    int max_sc = 0;
    float sb_pos = 0.0f, sb_frac = 1.0f;
    tiku_rect_t dirty = s->clip;
    int paged;

    st->w = s->w;
    st->h = s->h;
    compute_layout(st, &L);
    paged = page_ready(st, s, L.doc_vp);

    /* The panel, left out under the page area where its pixels are kept. */
    for (int n = 0; n < (paged ? 4 : 1); n++) {
        if (paged) clip_beside(s, dirty, L.doc_well, n);
        tiku_ui_panel(s, (tiku_rect_t){ 0, 0, s->w, s->h });
    }
    tiku_clip_set(s, dirty);

    /* The toolbar and the bookmarks, when what is drawn reaches them. */
    if (dirty.y < L.doc_well.y) draw_toolbar(st, s, &L);

    /* Sunken HTML viewport + document render. */
    if (paged) {
        for (int n = 0; n < 4; n++) {
            clip_beside(s, dirty, L.doc_vp, n);
            tiku_ui_sunken(s, L.doc_well, TIKU_C_DOC);
        }
        page_show(st, s, L.doc_vp, dirty);
    } else {
        tiku_ui_sunken(s, L.doc_well, TIKU_C_DOC);
        st->paint_surface = s;
        tiku_html_view_draw(&st->view, s, L.doc_vp);
        st->paint_surface = NULL;
    }

    /* Animated loading stripe inside top of document well while fetching. */
    if (st->loading) {
        int inner_x = L.doc_well.x + 2;
        int inner_w = L.doc_well.w - 4;
        int bar_w = inner_w / 3;
        if (bar_w < 32) bar_w = 32;
        int travel = inner_w - bar_w;
        int off = (travel > 0) ? ((st->anim_phase * travel) / 15) : 0;
        tiku_fill(s, (tiku_rect_t){ inner_x, L.doc_well.y + 2, inner_w, 3 },
                  TIKU_C_PANEL);
        tiku_fill(s, (tiku_rect_t){ inner_x + off, L.doc_well.y + 2, bar_w, 3 },
                  TIKU_C_SELECT);
    }

    /* Right-hand vertical scrollbar. */
    get_scroll_metrics(st, &L, &max_sc, &sb_pos, &sb_frac);
    tiku_ui_scrollbar_held(s, L.doc_sb, sb_pos, sb_frac, 0, st->sb_held);

    /* Bottom status bar. */
    {
        int sy = L.status_bar.y;
        int base = sy + (L.status_bar.h - plain->height) / 2 + plain->ascent;
        char right[32];
        int rw;

        tiku_hline(s, 0, sy, s->w, tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_2));
        tiku_hline(s, 0, sy + 1, s->w, tiku_tint(TIKU_C_PANEL, TIKU_LIGHTEN_2));
        if (max_sc > 0) {
            int pct = (st->view.scroll * 100 + max_sc / 2) / max_sc;
            snprintf(right, sizeof right, "%s  %d%%", st->proto_badge, pct);
        } else {
            snprintf(right, sizeof right, "%s", st->proto_badge);
        }
        rw = tiku_text_width(plain, right);
        tiku_clip_set(s, (tiku_rect_t){
            BR_PAD, sy + 2, s->w - 2 * BR_PAD - rw - 10, L.status_bar.h - 2
        });
        tiku_text(s, plain, BR_PAD, base, st->status, TIKU_C_TEXT);
        tiku_clip_reset(s);
        tiku_text(s, plain, s->w - BR_PAD - rw, base, right,
                  tiku_ink(TIKU_INK_FAINT));
    }
}

/*---------------------------------------------------------------------------*/
/* EVENTS AND LIFECYCLE                                                      */
/*---------------------------------------------------------------------------*/

static int hit_button(const br_layout_t *L, int x, int y)
{
    if (tiku_rect_contains(L->r_back, x, y)) return BR_BTN_BACK;
    if (tiku_rect_contains(L->r_fwd, x, y)) return BR_BTN_FWD;
    if (tiku_rect_contains(L->r_reload, x, y)) return BR_BTN_RELOAD;
    if (tiku_rect_contains(L->r_home, x, y)) return BR_BTN_HOME;
    if (tiku_rect_contains(L->r_go, x, y)) return BR_BTN_GO;
    for (int i = 0; i < L->bm_vis; i++) {
        if (tiku_rect_contains(L->r_bm[i], x, y)) return BR_BTN_BM_BASE + i;
    }
    return BR_BTN_NONE;
}

static void activate_button(br_state_t *st, int btn)
{
    if (btn == BR_BTN_BACK) {
        go_back(st);
    } else if (btn == BR_BTN_FWD) {
        go_forward(st);
    } else if (btn == BR_BTN_RELOAD) {
        go_reload_or_stop(st);
    } else if (btn == BR_BTN_HOME) {
        go_home(st);
    } else if (btn == BR_BTN_GO) {
        sync_text_focus(st, 0);
        navigate_input(st, st->url_field.text);
    } else if (btn >= BR_BTN_BM_BASE && btn < BR_BTN_BM_BASE + BR_BM_COUNT) {
        sync_text_focus(st, 0);
        navigate_input(st, br_bookmarks[btn - BR_BTN_BM_BASE].url);
    }
}

static int browser_event(void *state, const tiku_event_t *ev)
{
    br_state_t *st = state;
    br_layout_t L;

    if (ev->type == TIKU_EVENT_CLOSE ||
        (ev->type == TIKU_EVENT_KEY_DOWN && (ev->modifiers & TIKU_MOD_CMD) &&
         (ev->key == 'w' || ev->key == 'W' ||
          ev->key == 'q' || ev->key == 'Q'))) {
        sync_text_focus(st, 0);
        cancel_active_fetch(st);
        return 1;
    }

    if (ev->type == TIKU_EVENT_RESIZE) {
        st->w = ev->width;
        st->h = ev->height;
        compute_layout(st, &L);
        tiku_html_view_resize(&st->view, L.doc_vp);
        request_redraw(st);
        return 0;
    }

    if (ev->type == TIKU_EVENT_DEACTIVATED) {
        st->press_btn = BR_BTN_NONE;
        st->sb_drag = 0;
        st->sb_held = 0;
        st->doc_down = 0;
        st->doc_dragged = 0;
        st->doc_down_link = TIKU_DOC_NONE;
        sync_text_focus(st, 0);
        request_redraw(st);
        return 0;
    }

    compute_layout(st, &L);

    /* Global keyboard shortcuts. */
    if (ev->type == TIKU_EVENT_KEY_DOWN) {
        if ((ev->modifiers & TIKU_MOD_CMD) &&
            (ev->key == 'l' || ev->key == 'L')) {
            sync_text_focus(st, 1);
            (void)tiku_field_key(&st->url_field, TIKU_FIELD_SELECT_ALL, 0, 0);
            request_chrome_redraw(st);
            return 0;
        }
        if ((ev->modifiers & TIKU_MOD_CMD) &&
            (ev->key == 'r' || ev->key == 'R')) {
            go_reload_or_stop(st);
            return 0;
        }
        if (((ev->modifiers & TIKU_MOD_CMD) && ev->key == '[') ||
            ((ev->modifiers & TIKU_MOD_OPTION) && ev->key == TIKU_KEY_LEFT)) {
            go_back(st);
            return 0;
        }
        if (((ev->modifiers & TIKU_MOD_CMD) && ev->key == ']') ||
            ((ev->modifiers & TIKU_MOD_OPTION) && ev->key == TIKU_KEY_RIGHT)) {
            go_forward(st);
            return 0;
        }
    }

    /* Scrollbar events. */
    if (ev->type == TIKU_EVENT_POINTER_DOWN && ev->button == 1 &&
        tiku_rect_contains(L.doc_sb, ev->x, ev->y)) {
        int max_sc = 0;
        float pos = 0.0f, frac = 1.0f;
        sync_text_focus(st, 0);
        get_scroll_metrics(st, &L, &max_sc, &pos, &frac);
        if (max_sc > 0) {
            tiku_rect_t th = tiku_ui_scrollbar_thumb(L.doc_sb, pos, frac, 0);
            int step = tiku_measure_height(TIKU_MEASURE_PLAIN) * 2;
            if (ev->y < L.doc_sb.y + L.doc_sb.w) {
                tiku_html_view_scroll(&st->view, st->view.scroll - step);
                st->sb_held = -1;
            } else if (ev->y >= L.doc_sb.y + L.doc_sb.h - L.doc_sb.w) {
                tiku_html_view_scroll(&st->view, st->view.scroll + step);
                st->sb_held = 1;
            } else if (tiku_rect_contains(th, ev->x, ev->y)) {
                st->sb_drag = 1;
                st->sb_drag_off = ev->y - th.y;
            } else if (ev->y < th.y) {
                tiku_html_view_scroll(&st->view, st->view.scroll - L.doc_vp.h);
            } else {
                tiku_html_view_scroll(&st->view, st->view.scroll + L.doc_vp.h);
            }
            request_scroll_redraw(st);
        }
        return 0;
    }
    if (ev->type == TIKU_EVENT_POINTER_MOVE && st->sb_drag) {
        int max_sc = 0;
        float pos = 0.0f, frac = 1.0f;
        get_scroll_metrics(st, &L, &max_sc, &pos, &frac);
        tiku_rect_t th = tiku_ui_scrollbar_thumb(L.doc_sb, 0.0f, frac, 0);
        int track = L.doc_sb.h - 2 * L.doc_sb.w;
        int span = track - th.h;
        if (max_sc > 0 && span > 0) {
            int rel = (ev->y - st->sb_drag_off) - (L.doc_sb.y + L.doc_sb.w);
            if (rel < 0) rel = 0;
            if (rel > span) rel = span;
            tiku_html_view_scroll(&st->view, (rel * max_sc + span / 2) / span);
            request_scroll_redraw(st);
        }
        return 0;
    }
    if (ev->type == TIKU_EVENT_POINTER_UP && (st->sb_drag || st->sb_held)) {
        st->sb_drag = 0;
        st->sb_held = 0;
        request_scroll_redraw(st);
        return 0;
    }

    /* Address bar click, drag-selection and editing. */
    if (st->url_input.dragging &&
        (ev->type == TIKU_EVENT_POINTER_MOVE ||
         (ev->type == TIKU_EVENT_POINTER_UP && ev->button == 1))) {
        (void)tiku_field_event(&st->url_field, &st->url_input,
                               ev, L.r_url, 1);
        request_chrome_redraw(st);
        return 0;
    }
    if (ev->type == TIKU_EVENT_POINTER_DOWN && ev->button == 1 &&
        tiku_rect_contains(L.r_url, ev->x, ev->y)) {
        int was_focused = st->url_focus;
        sync_text_focus(st, 1);
        if (!was_focused) {
            (void)tiku_field_key(&st->url_field, TIKU_FIELD_SELECT_ALL, 0, 0);
        } else {
            (void)tiku_field_event(&st->url_field, &st->url_input,
                                   ev, L.r_url, 1);
        }
        request_chrome_redraw(st);
        return 0;
    }
    if (st->url_focus &&
        (ev->type == TIKU_EVENT_KEY_DOWN || ev->type == TIKU_EVENT_TEXT_INPUT)) {
        tiku_field_result_t r = tiku_field_event(&st->url_field, &st->url_input,
                                                 ev, L.r_url, 1);
        if (r == TIKU_FIELD_HANDLED) {
            request_chrome_redraw(st);
            return 0;
        }
        if (r == TIKU_FIELD_COMMITTED) {
            sync_text_focus(st, 0);
            navigate_input(st, st->url_field.text);
            return 0;
        }
        if (r == TIKU_FIELD_CANCELLED) {
            set_url_field_text(st, st->cur_url_str);
            sync_text_focus(st, 0);
            request_chrome_redraw(st);
            return 0;
        }
    }

    /* Toolbar and bookmark buttons. */
    if (ev->type == TIKU_EVENT_POINTER_DOWN && ev->button == 1) {
        int btn = hit_button(&L, ev->x, ev->y);
        if (btn != BR_BTN_NONE) {
            if (btn != BR_BTN_GO) sync_text_focus(st, 0);
            st->press_btn = btn;
            request_chrome_redraw(st);
            return 0;
        }
    }
    if (st->press_btn != BR_BTN_NONE &&
        ev->type == TIKU_EVENT_POINTER_UP && ev->button == 1) {
        int btn = st->press_btn;
        int over = hit_button(&L, ev->x, ev->y);
        st->press_btn = BR_BTN_NONE;
        if (over == btn) {
            activate_button(st, btn);
        }
        request_redraw(st);
        return 0;
    }

    /* Wheel scroll over document well or scrollbar. */
    if (ev->type == TIKU_EVENT_WHEEL &&
        (tiku_rect_contains(L.doc_well, ev->x, ev->y) ||
         tiku_rect_contains(L.doc_sb, ev->x, ev->y))) {
        int step = tiku_measure_height(TIKU_MEASURE_PLAIN) * 3;
        tiku_html_view_scroll(&st->view, st->view.scroll - ev->dy * step);
        request_scroll_redraw(st);
        return 0;
    }

    /* Touch drag-to-scroll and link tap inside the document viewport. */
    if (ev->type == TIKU_EVENT_POINTER_DOWN && ev->button == 1 &&
        tiku_rect_contains(L.doc_well, ev->x, ev->y)) {
        sync_text_focus(st, 0);
        st->doc_down = 1;
        st->doc_dragged = 0;
        st->doc_down_x = ev->x;
        st->doc_down_y = ev->y;
        st->doc_down_scroll = st->view.scroll;
        st->doc_down_link = TIKU_DOC_NONE;
        if (st->view.doc != NULL && tiku_rect_contains(L.doc_vp, ev->x, ev->y)) {
            int dx = ev->x - L.doc_vp.x;
            int dy = ev->y - L.doc_vp.y + st->view.scroll;
            st->doc_down_link = tiku_doc_hit(st->view.doc, dx, dy).link;
            st->view.focus_link = st->doc_down_link;
        }
        request_scroll_redraw(st);
        return 0;
    }
    if (ev->type == TIKU_EVENT_POINTER_MOVE && st->doc_down) {
        int dx = ev->x - st->doc_down_x;
        int dy = ev->y - st->doc_down_y;
        if (!st->doc_dragged &&
            (dx >= BR_DRAG_THRESH || dx <= -BR_DRAG_THRESH ||
             dy >= BR_DRAG_THRESH || dy <= -BR_DRAG_THRESH)) {
            st->doc_dragged = 1;
            st->view.focus_link = TIKU_DOC_NONE;
        }
        if (st->doc_dragged) {
            tiku_html_view_scroll(&st->view, st->doc_down_scroll - dy);
            request_scroll_redraw(st);
        }
        return 0;
    }
    if (ev->type == TIKU_EVENT_POINTER_UP && st->doc_down) {
        int dragged = st->doc_dragged;
        int down_link = st->doc_down_link;
        int dx = ev->x - st->doc_down_x;
        int dy = ev->y - st->doc_down_y;
        if (dx < 0) dx = -dx;
        if (dy < 0) dy = -dy;
        st->doc_down = 0;
        st->doc_dragged = 0;
        st->doc_down_link = TIKU_DOC_NONE;
        st->view.focus_link = TIKU_DOC_NONE;
        if (!dragged && down_link != TIKU_DOC_NONE && st->view.doc != NULL &&
            dx <= BR_TAP_SLOP && dy <= BR_TAP_SLOP) {
            const char *href = tiku_doc_link_href(st->view.doc, down_link);
            if (href != NULL && href[0] != '\0') {
                follow_link(st, href);
                return 0;
            }
        }
        request_scroll_redraw(st);
        return 0;
    }

    /* Dismiss URL bar focus when tapping dead chrome. */
    if (ev->type == TIKU_EVENT_POINTER_DOWN && ev->button == 1 && st->url_focus) {
        sync_text_focus(st, 0);
        request_chrome_redraw(st);
        return 0;
    }

    /* Keyboard navigation inside the HTML view when address bar is unfocused. */
    if (!st->url_focus && ev->type == TIKU_EVENT_KEY_DOWN) {
        if (tiku_html_view_event(&st->view, ev)) {
            request_scroll_redraw(st);
            return 0;
        }
    }

    return 0;
}

/** @brief Size of a picture of the page, for the page view. */
static int picture_size(void *ctx, const char *src, int *w, int *h)
{
    br_state_t *st = ctx;

    return surface_browser_images_size(&st->images, src, w, h);
}

/** @brief Draw a picture of the page on the surface being painted. */
static void draw_picture(void *ctx, const char *src, tiku_rect_t where)
{
    br_state_t *st = ctx;

    surface_browser_images_draw(&st->images, st->paint_surface, src, where);
}

static void browser_tick(void *state, int64_t now_us)
{
    br_state_t *st = state;
    /* A picture decoded since the last tick is still to be laid out,
     * also when no other picture waits. */
    if (!st->loading && !surface_browser_styles_busy(&st->styles) &&
        !surface_browser_images_busy(&st->images) && !st->images.changed) {
        return;
    }
    if (now_us - st->last_poll_us < BR_POLL_US && now_us >= st->last_poll_us) {
        return;
    }
    st->last_poll_us = now_us;
    if (st->loading) {
        poll_fetch(st);
    } else if (surface_browser_styles_busy(&st->styles)) {
        int styled = surface_browser_styles_tick(&st->styles);

        if (styled) restyle_page(st);
        if (!surface_browser_styles_busy(&st->styles)) {
            surface_browser_styles_clear(&st->styles);
            take_pictures(st);
        }
    } else if (surface_browser_images_tick(&st->images)) {
        br_layout_t L;

        /* A picture has its size now: the page is laid out with it, and
         * stays at the place being read. */
        compute_layout(st, &L);
        if (st->view.doc != NULL) st->view.doc->laid_width = TIKU_DOC_NONE;
        tiku_html_view_resize(&st->view, L.doc_vp);
        request_redraw(st);
    }
}

static int browser_start(void **state, const tiku_app_services_t *services)
{
    br_state_t *st = calloc(1u, sizeof *st);
    tiku_html_options_t opts;
    surface_browser_url_t home;

    if (st == NULL) return -1;
    st->services = services;
    st->w = BR_WIN_W;
    st->h = BR_WIN_H;
    st->hist_pos = -1;
    st->press_btn = BR_BTN_NONE;
    st->doc_down_link = TIKU_DOC_NONE;

    memset(&opts, 0, sizeof opts);
    opts.source_bytes = SURFACE_BROWSER_PAGE_MAX;
    opts.memory_bytes = BR_PAGE_MEMORY;
    tiku_html_view_init(&st->view, &opts);
    st->view.paint.cut = "Page truncated to fit browser memory.";
    st->view.link = on_view_link;
    st->view.link_ctx = st;
    st->images.current = -1;
    tiku_html_view_resources(&st->view, picture_size, draw_picture, st);

    tiku_field_start(&st->url_field, "about:home");
    tiku_field_input_init(&st->url_input);

    if (services && services->open_drawn && services->redraw) {
        st->id = services->open_drawn(services->ctx, "TikuBrowser",
                                      st->w, st->h, browser_paint, st);
    } else if (services && services->open) {
        st->id = services->open(services->ctx, "TikuBrowser", st->w, st->h);
    }
    if (!st->id) {
        tiku_html_view_free(&st->view);
        free(st);
        return -1;
    }
    if (services && services->sizeable) {
        services->sizeable(services->ctx, st->id);
    }

    active_browser = st;
    if (pending_open_url[0] != '\0') {
        char init_url[SURFACE_BROWSER_URL_MAX];
        snprintf(init_url, sizeof init_url, "%s", pending_open_url);
        pending_open_url[0] = '\0';
        navigate_input(st, init_url);
    } else if (surface_browser_url_parse("about:home", &home)) {
        load_about_page(st, &home, 1, 0);
    }
    *state = st;
    return 0;
}

static void browser_stop(void *state)
{
    br_state_t *st = state;
    if (st == NULL) return;
    if (active_browser == st) active_browser = NULL;
    sync_text_focus(st, 0);
    cancel_active_fetch(st);
    surface_browser_images_clear(&st->images);
    surface_browser_styles_clear(&st->styles);
    tiku_html_view_free(&st->view);
    page_free(st);
    free(st);
}

void surface_browser_open_url(const char *url)
{
    if (url == NULL || url[0] == '\0') return;
    if (active_browser != NULL) {
        if (active_browser->services && active_browser->services->raise_window &&
            active_browser->id) {
            (void)active_browser->services->raise_window(
                active_browser->services->ctx, active_browser->id);
        }
        navigate_input(active_browser, url);
        return;
    }
    snprintf(pending_open_url, sizeof pending_open_url, "%s", url);
}

int surface_browser_is_loading(void)
{
    return (active_browser != NULL &&
            (active_browser->loading ||
             surface_browser_styles_busy(&active_browser->styles) ||
             surface_browser_images_busy(&active_browser->images))) ? 1 : 0;
}

int surface_browser_page(surface_browser_page_t *out)
{
    const br_state_t *st = active_browser;

    if (out == NULL || st == NULL) return 0;
    out->loading = st->loading;
    out->pictures = surface_browser_images_ready(&st->images);
    out->sheets = st->sheets;
    out->address = st->cur_url_str;
    out->status = st->status;
    out->text = st->view.text ? st->view.text : "";
    out->text_len = st->view.text ? st->view.length : 0;
    out->links = st->view.doc ? tiku_doc_link_count(st->view.doc) : 0;
    out->place = st->view.scroll;
    out->rows_drawn = st->page_rows_drawn;
    return 1;
}

const tiku_app_descriptor_t surface_browser_app = {
    .id    = "org.tikuos.browser",
    .name  = "TikuBrowser",
    .start = browser_start,
    .stop  = browser_stop,
    .event = browser_event,
    .tick  = browser_tick
};
