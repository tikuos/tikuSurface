/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * news.c - TikuNews RSS/Atom two-pane news reader with progressive image
 *          decoding and one-tap handoff to TikuBrowser.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "news.h"
#include "browser.h"
#include "browser_http.h"
#include "rss_feed.h"
#include "tiku_field.h"
#include "tiku_field_event.h"
#include "tiku_font.h"
#include "tiku_gfx.h"
#include "tiku_html_view.h"
#include "tiku_iconpaint.h"
#include "tiku_image.h"
#include "tiku_msg.h"
#include "tiku_remote.h"
#include "tiku_ui.h"
#include <ctype.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>

/* Weak platform hooks so desktop tests link without the full kernel or shell. */
uint32_t tiku_app_http_start_stream(const char *url) __attribute__((weak));
void     tiku_app_http_poll(uint32_t req_id, tiku_app_http_status_t *out)
    __attribute__((weak));
size_t   tiku_app_http_read(uint32_t req_id, void *buf, size_t cap)
    __attribute__((weak));
void     tiku_app_http_cancel(uint32_t req_id) __attribute__((weak));
int      tiku_trk_builtin_shell_embed_raise(const char *app_id)
    __attribute__((weak));
int      tiku_trk_builtin_shell_launch(const char *id) __attribute__((weak));
int      tiku_posix_open(const char *path, int flags, ...) __attribute__((weak));
ssize_t  tiku_posix_read(int fd, void *buf, size_t n) __attribute__((weak));
ssize_t  tiku_posix_write(int fd, const void *buf, size_t n) __attribute__((weak));
int      tiku_posix_close(int fd) __attribute__((weak));

#define NEWS_WIN_W           820
#define NEWS_WIN_H           470
#define NEWS_PAD             8
#define NEWS_TB_H            28
#define NEWS_ADD_H           28
#define NEWS_FOOTER_H        30
#define NEWS_STATUS_H        20
#define NEWS_SB_W            16
#define NEWS_CARD_H          74
#define NEWS_THUMB_W         74
#define NEWS_THUMB_H         56
#define NEWS_POLL_US         60000
#define NEWS_DRAG_THRESH     6
#define NEWS_TAP_SLOP        14

#define NEWS_FEED_BYTES_MAX  (256u * 1024u)
#define NEWS_IMG_BYTES_MAX   (256u * 1024u)
#define NEWS_IMG_FIT_W       360
#define NEWS_IMG_FIT_H       210
#define NEWS_IMG_CACHE_MAX   12
#define NEWS_CUSTOM_MAX      6
#define NEWS_BUILTIN_COUNT   6
#define NEWS_FEEDS_MAX       (NEWS_BUILTIN_COUNT + NEWS_CUSTOM_MAX)
#define NEWS_READER_HTML_CAP 8192u

typedef struct {
    char label[24];
    char url[SURFACE_RSS_LINK_MAX];
    int  custom;
} news_feed_entry_t;

static const news_feed_entry_t news_builtin_feeds[NEWS_BUILTIN_COUNT] = {
    { "CNA SG",    "https://www.channelnewsasia.com/api/v1/rss-outbound-feed?_format=xml&category=10416", 0 },
    { "CNA Asia",  "https://www.channelnewsasia.com/api/v1/rss-outbound-feed?_format=xml&category=6511",  0 },
    { "BBC World", "https://feeds.bbci.co.uk/news/world/rss.xml",                                         0 },
    { "BBC Tech",  "https://feeds.bbci.co.uk/news/technology/rss.xml",                                    0 },
    { "Guardian",  "https://www.theguardian.com/world/rss",                                               0 },
    { "HN",        "https://news.ycombinator.com/rss",                                                    0 }
};

static const char news_store_path[] = "/data/ts/news_feeds";

typedef enum {
    XFER_NONE = 0,
    XFER_FEED,
    XFER_IMAGE
} news_xfer_kind_t;

typedef enum {
    IMG_NONE = 0,
    IMG_PENDING,
    IMG_LOADING,
    IMG_READY,
    IMG_FAILED
} news_img_state_t;

enum {
    NBTN_NONE = -1,
    NBTN_ADD_TOGGLE = 0,
    NBTN_RELOAD,
    NBTN_ADD_OK,
    NBTN_DEL_FEED,
    NBTN_PREV,
    NBTN_NEXT,
    NBTN_BROWSER,
    NBTN_FEED_BASE = 20
};

typedef struct {
    const tiku_app_services_t *services;
    uint32_t                   id;
    int                        w, h;

    /* Feed list (built-in + custom persisted under /data/ts/news_feeds). */
    news_feed_entry_t          feeds[NEWS_FEEDS_MAX];
    int                        feed_count;
    int                        active_feed;

    /* Parsed active feed and per-item decoded photo cache. */
    surface_rss_feed_t         feed;
    int                        has_feed;
    int                        selected;
    news_img_state_t           img_state[SURFACE_RSS_ITEMS_MAX];
    tiku_image_t               images[SURFACE_RSS_ITEMS_MAX];
    int                        img_loaded_count;

    /* Streaming HTTP transfer state (XML feed or single image). */
    news_xfer_kind_t           xfer_kind;
    uint32_t                   req_id;
    int                        xfer_item;
    uint8_t                   *xfer_buf;
    size_t                     xfer_len;
    size_t                     xfer_cap;
    int                        xfer_is_tls;
    int64_t                    last_poll_us;
    char                       status[112];
    char                       proto_badge[16];

    /* Add-feed URL drawer state. */
    int                        add_open;
    int                        add_focus;
    int                        text_focus_sent;
    tiku_field_t               add_field;
    tiku_field_input_t         add_input;

    /* Left story list scroll & touch-drag state. */
    int                        list_scroll;
    int                        list_down;
    int                        list_dragged;
    int                        list_down_y;
    int                        list_down_scroll;
    int                        list_down_idx;
    int                        list_sb_drag;
    int                        list_sb_off;

    /* Right HTML reader view & touch-drag state. */
    tiku_html_view_t           view;
    tiku_surface_t            *paint_s;
    tiku_rect_t                paint_clip;
    int                        doc_down;
    int                        doc_dragged;
    int                        doc_down_x;
    int                        doc_down_y;
    int                        doc_down_scroll;
    int                        doc_down_link;
    int                        doc_sb_drag;
    int                        doc_sb_off;

    /* Chrome button press tracking. */
    int                        press_btn;
} news_state_t;

typedef struct {
    tiku_rect_t r_feed[NEWS_FEEDS_MAX];
    int         feed_vis;
    tiku_rect_t r_add_btn;
    tiku_rect_t r_del_btn;
    tiku_rect_t r_reload;
    tiku_rect_t r_add_bar;
    tiku_rect_t r_add_field;
    tiku_rect_t r_add_ok;
    tiku_rect_t list_well;
    tiku_rect_t list_vp;
    tiku_rect_t list_sb;
    tiku_rect_t reader_well;
    tiku_rect_t reader_vp;
    tiku_rect_t reader_sb;
    tiku_rect_t reader_foot;
    tiku_rect_t r_prev;
    tiku_rect_t r_next;
    tiku_rect_t r_browser;
    tiku_rect_t status_bar;
} news_layout_t;

static news_state_t            *active_news;
static char                     pending_feed_url[SURFACE_RSS_LINK_MAX];
static const surface_news_http_ops_t *custom_http_ops;
static void                    *custom_http_ctx;
static void                   (*custom_open_url_cb)(void *ctx, const char *url);
static void                    *custom_open_url_ctx;

/*---------------------------------------------------------------------------*/
/* HTTP TRANSPORT ABSTRACTION                                                */
/*---------------------------------------------------------------------------*/

void surface_news_set_http_ops(const surface_news_http_ops_t *ops, void *ctx)
{
    custom_http_ops = ops;
    custom_http_ctx = ctx;
}

void surface_news_set_open_url_cb(void (*fn)(void *ctx, const char *url),
                                  void *ctx)
{
    custom_open_url_cb = fn;
    custom_open_url_ctx = ctx;
}

static uint32_t news_http_start(const char *url)
{
    if (custom_http_ops && custom_http_ops->start_stream) {
        return custom_http_ops->start_stream(custom_http_ctx, url);
    }
    if ((uintptr_t)tiku_app_http_start_stream != 0u) {
        return tiku_app_http_start_stream(url);
    }
    return 0u;
}

static void news_http_poll(uint32_t req_id, tiku_app_http_status_t *out)
{
    if (custom_http_ops && custom_http_ops->poll) {
        custom_http_ops->poll(custom_http_ctx, req_id, out);
        return;
    }
    if ((uintptr_t)tiku_app_http_poll != 0u) {
        tiku_app_http_poll(req_id, out);
        return;
    }
    memset(out, 0, sizeof *out);
}

static size_t news_http_read(uint32_t req_id, void *buf, size_t cap)
{
    if (custom_http_ops && custom_http_ops->read) {
        return custom_http_ops->read(custom_http_ctx, req_id, buf, cap);
    }
    if ((uintptr_t)tiku_app_http_read != 0u) {
        return tiku_app_http_read(req_id, buf, cap);
    }
    return 0u;
}

static void news_http_cancel(uint32_t req_id)
{
    if (custom_http_ops && custom_http_ops->cancel) {
        custom_http_ops->cancel(custom_http_ctx, req_id);
        return;
    }
    if ((uintptr_t)tiku_app_http_cancel != 0u) {
        tiku_app_http_cancel(req_id);
    }
}

/*---------------------------------------------------------------------------*/
/* UTILITIES & PERSISTENCE                                                   */
/*---------------------------------------------------------------------------*/

static int pt_in(tiku_rect_t r, int x, int y)
{
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

static tiku_rect_t clip_isect(tiku_rect_t a, tiku_rect_t b)
{
    int x0 = a.x > b.x ? a.x : b.x;
    int y0 = a.y > b.y ? a.y : b.y;
    int x1 = (a.x + a.w) < (b.x + b.w) ? (a.x + a.w) : (b.x + b.w);
    int y1 = (a.y + a.h) < (b.y + b.h) ? (a.y + a.h) : (b.y + b.h);
    if (x1 <= x0 || y1 <= y0) return (tiku_rect_t){ x0, y0, 0, 0 };
    return (tiku_rect_t){ x0, y0, x1 - x0, y1 - y0 };
}

static void request_redraw(news_state_t *st)
{
    if (st->services && st->services->redraw && st->id) {
        st->services->redraw(st->services->ctx, st->id);
    }
}

static void sync_text_focus(news_state_t *st, int focused)
{
    int active = focused ? 1 : 0;
    st->add_focus = active;
    if (!active) {
        st->add_field.sel_a = st->add_field.caret;
        st->add_field.sel_b = st->add_field.caret;
    }
    if (st->text_focus_sent != active) {
        st->text_focus_sent = active;
#ifdef TIKU_MSG_TEXT_FOCUS
        (void)tiku_app_text_focus(st->services, st->id, active);
#endif
    }
}

static void open_url_in_browser(const char *url)
{
    if (!url || url[0] == '\0') return;
    if (custom_open_url_cb) {
        custom_open_url_cb(custom_open_url_ctx, url);
        return;
    }
    surface_browser_open_url(url);
    if ((uintptr_t)tiku_trk_builtin_shell_embed_raise != 0u &&
        tiku_trk_builtin_shell_embed_raise(surface_browser_app.id)) {
        return;
    }
    if ((uintptr_t)tiku_trk_builtin_shell_launch != 0u) {
        (void)tiku_trk_builtin_shell_launch("browser");
    }
}

static void derive_feed_label(const char *url, char *out, size_t cap)
{
    surface_browser_url_t u;
    const char *h;
    size_t i = 0u;

    if (!out || cap < 2u) return;
    if (surface_browser_url_parse(url, &u) && u.host[0] != '\0') {
        h = u.host;
        if (strncmp(h, "www.", 4u) == 0) h += 4;
        else if (strncmp(h, "feeds.", 6u) == 0) h += 6;
        else if (strncmp(h, "rss.", 4u) == 0) h += 4;
        while (*h != '\0' && *h != '.' && i + 1u < cap && i < 12u) {
            out[i] = (i == 0u) ? (char)toupper((unsigned char)*h) : *h;
            i++;
            h++;
        }
        if (i > 0u) {
            out[i] = '\0';
            return;
        }
    }
    snprintf(out, cap, "Feed");
}

static void news_feeds_init(news_state_t *st)
{
    char buf[1536];
    ssize_t got;
    int fd;

    st->feed_count = NEWS_BUILTIN_COUNT;
    for (int i = 0; i < NEWS_BUILTIN_COUNT; i++) {
        st->feeds[i] = news_builtin_feeds[i];
    }
    if ((uintptr_t)tiku_posix_open == 0u ||
        (uintptr_t)tiku_posix_read == 0u ||
        (uintptr_t)tiku_posix_close == 0u) {
        return;
    }
    fd = tiku_posix_open(news_store_path, O_RDONLY);
    if (fd < 0) return;
    got = tiku_posix_read(fd, buf, sizeof buf - 1u);
    (void)tiku_posix_close(fd);
    if (got <= 0) return;
    buf[got] = '\0';

    char *line = buf;
    while (*line != '\0' && st->feed_count < NEWS_FEEDS_MAX) {
        char *nl = strchr(line, '\n');
        char *tab;
        if (nl) *nl = '\0';
        tab = strchr(line, '\t');
        if (tab && tab > line && tab[1] != '\0') {
            *tab = '\0';
            surface_browser_url_t u;
            if (surface_browser_url_parse(tab + 1, &u) &&
                (u.scheme == SURFACE_BROWSER_SCHEME_HTTP ||
                 u.scheme == SURFACE_BROWSER_SCHEME_HTTPS)) {
                news_feed_entry_t *e = &st->feeds[st->feed_count++];
                snprintf(e->label, sizeof e->label, "%.23s", line);
                snprintf(e->url, sizeof e->url, "%.319s", tab + 1);
                e->custom = 1;
            }
        }
        if (!nl) break;
        line = nl + 1;
    }
}

static void news_feeds_save(const news_state_t *st)
{
    char buf[1536];
    size_t pos = 0u;
    int fd;

    if ((uintptr_t)tiku_posix_open == 0u ||
        (uintptr_t)tiku_posix_write == 0u ||
        (uintptr_t)tiku_posix_close == 0u) {
        return;
    }
    for (int i = 0; i < st->feed_count; i++) {
        if (!st->feeds[i].custom) continue;
        int w = snprintf(buf + pos, sizeof buf - pos, "%s\t%s\n",
                         st->feeds[i].label, st->feeds[i].url);
        if (w <= 0 || pos + (size_t)w >= sizeof buf) break;
        pos += (size_t)w;
    }
    fd = tiku_posix_open(news_store_path, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) return;
    if (pos > 0u) (void)tiku_posix_write(fd, buf, pos);
    (void)tiku_posix_close(fd);
}

/*---------------------------------------------------------------------------*/
/* LAYOUT & IMAGE CALLBACKS                                                  */
/*---------------------------------------------------------------------------*/

static void compute_layout(const news_state_t *st, news_layout_t *L)
{
    const tiku_font_t *plain = tiku_font_plain();
    int w = st->w > 440 ? st->w : 440;
    int h = st->h > 260 ? st->h : 260;
    int y = 6;
    int rel_w = (st->xfer_kind == XFER_FEED)
                    ? tiku_ui_button_w("Stop", 50)
                    : tiku_ui_button_w("Reload", 58);
    int add_w = 28;
    int del_w = (st->active_feed >= 0 && st->active_feed < st->feed_count &&
                 st->feeds[st->active_feed].custom) ? 38 : 0;
    int right_x = w - NEWS_PAD;

    memset(L, 0, sizeof *L);

    L->r_reload = (tiku_rect_t){ right_x - rel_w, y, rel_w, NEWS_TB_H };
    right_x = L->r_reload.x - 4;
    if (del_w > 0) {
        L->r_del_btn = (tiku_rect_t){ right_x - del_w, y, del_w, NEWS_TB_H };
        right_x = L->r_del_btn.x - 4;
    }
    L->r_add_btn = (tiku_rect_t){ right_x - add_w, y, add_w, NEWS_TB_H };
    right_x = L->r_add_btn.x - 6;

    /* Feed selector buttons along top-left bar. */
    {
        int bx = NEWS_PAD;
        L->feed_vis = 0;
        for (int i = 0; i < st->feed_count; i++) {
            int bw = tiku_text_width(plain, st->feeds[i].label) + 18;
            if (bw < 42) bw = 42;
            if (bx + bw > right_x) break;
            L->r_feed[i] = (tiku_rect_t){ bx, y, bw, NEWS_TB_H };
            bx += bw + 4;
            L->feed_vis = i + 1;
        }
    }

    y += NEWS_TB_H + 5;
    if (st->add_open) {
        int ok_w = tiku_ui_button_w("Add Feed", 72);
        L->r_add_bar = (tiku_rect_t){ NEWS_PAD, y, w - 2 * NEWS_PAD, NEWS_ADD_H };
        L->r_add_ok = (tiku_rect_t){ w - NEWS_PAD - ok_w, y, ok_w, NEWS_ADD_H };
        L->r_add_field = (tiku_rect_t){
            NEWS_PAD, y + 1, L->r_add_ok.x - 6 - NEWS_PAD, NEWS_ADD_H - 2
        };
        y += NEWS_ADD_H + 5;
    }

    /* Two-pane body: scrollable story cards on left, reader pane on right. */
    {
        int body_h = h - y - NEWS_STATUS_H - 4;
        int left_w = (w * 38) / 100;
        int right_pane_x, right_pane_w, reader_h;

        if (body_h < 80) body_h = 80;
        if (left_w < 230) left_w = 230;
        if (left_w > 330) left_w = 330;
        if (left_w > w - 220) left_w = w / 2;

        L->list_well = (tiku_rect_t){ NEWS_PAD, y, left_w - NEWS_SB_W, body_h };
        L->list_vp = (tiku_rect_t){
            L->list_well.x + 2, L->list_well.y + 2,
            L->list_well.w - 4, L->list_well.h - 4
        };
        L->list_sb = (tiku_rect_t){
            L->list_well.x + L->list_well.w, y, NEWS_SB_W, body_h
        };

        right_pane_x = L->list_sb.x + L->list_sb.w + 8;
        right_pane_w = w - NEWS_PAD - right_pane_x;
        if (right_pane_w < 140) right_pane_w = 140;
        reader_h = body_h - NEWS_FOOTER_H - 4;
        if (reader_h < 60) reader_h = 60;

        L->reader_well = (tiku_rect_t){
            right_pane_x, y, right_pane_w - NEWS_SB_W, reader_h
        };
        L->reader_vp = (tiku_rect_t){
            L->reader_well.x + 10, L->reader_well.y + 8,
            L->reader_well.w > 20 ? L->reader_well.w - 20 : L->reader_well.w,
            L->reader_well.h > 16 ? L->reader_well.h - 16 : L->reader_well.h
        };
        L->reader_sb = (tiku_rect_t){
            L->reader_well.x + L->reader_well.w, y, NEWS_SB_W, reader_h
        };

        L->reader_foot = (tiku_rect_t){
            right_pane_x, y + reader_h + 4, right_pane_w, NEWS_FOOTER_H
        };
        {
            int br_w = tiku_ui_button_w("Open in TikuBrowser", 138);
            int nav_w = 28;
            int fy = L->reader_foot.y + 2;
            int fh = NEWS_FOOTER_H - 4;
            L->r_browser = (tiku_rect_t){
                L->reader_foot.x + L->reader_foot.w - br_w, fy, br_w, fh
            };
            L->r_next = (tiku_rect_t){ L->r_browser.x - 4 - nav_w, fy, nav_w, fh };
            L->r_prev = (tiku_rect_t){ L->r_next.x - 3 - nav_w, fy, nav_w, fh };
        }
    }

    L->status_bar = (tiku_rect_t){ 0, h - NEWS_STATUS_H, w, NEWS_STATUS_H };
}

static int list_total_h(const news_state_t *st)
{
    return st->feed.item_count * NEWS_CARD_H;
}

static int list_clamp_scroll(news_state_t *st, const news_layout_t *L)
{
    int max_s = list_total_h(st) - L->list_vp.h;
    if (max_s < 0) max_s = 0;
    if (st->list_scroll < 0) st->list_scroll = 0;
    if (st->list_scroll > max_s) st->list_scroll = max_s;
    return max_s;
}

static void list_ensure_visible(news_state_t *st)
{
    news_layout_t L;
    int top, bot;
    compute_layout(st, &L);
    if (st->selected < 0 || st->selected >= st->feed.item_count) return;
    top = st->selected * NEWS_CARD_H;
    bot = top + NEWS_CARD_H;
    if (top < st->list_scroll) st->list_scroll = top;
    else if (bot > st->list_scroll + L.list_vp.h) {
        st->list_scroll = bot - L.list_vp.h;
    }
    (void)list_clamp_scroll(st, &L);
}

/** @brief Supply hero photo dimensions to tiku_html_view layout. */
static int news_img_size(void *ctx, const char *src, int *w, int *h)
{
    news_state_t *st = ctx;
    news_layout_t L;
    int max_w, max_h;

    if (!st || !src || strcmp(src, "news-hero") != 0) return 0;
    if (st->selected < 0 || st->selected >= st->feed.item_count) return 0;
    if (st->img_state[st->selected] != IMG_READY ||
        st->images[st->selected].px == NULL) {
        return 0;
    }
    compute_layout(st, &L);
    max_w = L.reader_vp.w - 4;
    if (max_w > NEWS_IMG_FIT_W) max_w = NEWS_IMG_FIT_W;
    if (max_w < 80) max_w = 80;
    max_h = NEWS_IMG_FIT_H;
    tiku_image_fit_size(st->images[st->selected].w, st->images[st->selected].h,
                        max_w, max_h, w, h);
    return 1;
}

/** @brief Paint the hero photo inside the reader tiku_html_view. */
static void news_img_draw(void *ctx, const char *src, tiku_rect_t where)
{
    news_state_t *st = ctx;
    tiku_rect_t clip;

    if (!st || !st->paint_s || !src || strcmp(src, "news-hero") != 0) return;
    if (st->selected < 0 || st->selected >= st->feed.item_count) return;
    if (st->img_state[st->selected] != IMG_READY ||
        st->images[st->selected].px == NULL) {
        return;
    }
    clip = clip_isect(st->paint_clip, st->paint_s->clip);
    if (clip.w <= 0 || clip.h <= 0) return;
    tiku_paint_image(st->paint_s, &st->images[st->selected], where, clip);
    tiku_frame(st->paint_s, where, tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_2));
}

/*---------------------------------------------------------------------------*/
/* READER & TRANSFER ENGINE                                                  */
/*---------------------------------------------------------------------------*/

static void clear_images(news_state_t *st)
{
    for (int i = 0; i < SURFACE_RSS_ITEMS_MAX; i++) {
        tiku_image_free(&st->images[i]);
        st->img_state[i] = IMG_NONE;
    }
    st->img_loaded_count = 0;
}

static void cancel_xfer(news_state_t *st)
{
    if (st->req_id != 0u) {
        news_http_cancel(st->req_id);
        st->req_id = 0u;
    }
    if (st->xfer_kind == XFER_IMAGE && st->xfer_item >= 0 &&
        st->xfer_item < st->feed.item_count &&
        st->img_state[st->xfer_item] == IMG_LOADING) {
        st->img_state[st->xfer_item] = IMG_PENDING;
    }
    st->xfer_kind = XFER_NONE;
    st->xfer_item = -1;
    free(st->xfer_buf);
    st->xfer_buf = NULL;
    st->xfer_len = 0u;
    st->xfer_cap = 0u;
}

static void load_reader_html(news_state_t *st, const char *html, int scroll_pos)
{
    news_layout_t L;
    compute_layout(st, &L);
    tiku_html_view_resources(&st->view, news_img_size, news_img_draw, st);
    (void)tiku_html_view_load(&st->view, html ? html : "", NULL);
    tiku_html_view_resize(&st->view, L.reader_vp);
    tiku_html_view_scroll(&st->view, scroll_pos);
}

static void load_selected_story(news_state_t *st, int preserve_scroll)
{
    char *html;
    int has_img = 0;
    int scroll = preserve_scroll ? st->view.scroll : 0;

    if (!st->has_feed || st->feed.item_count <= 0 ||
        st->selected < 0 || st->selected >= st->feed.item_count) {
        load_reader_html(st,
                         "<h2>TikuNews</h2>"
                         "<p>Select a feed above to read the latest RSS and "
                         "Atom headlines with images.</p>", 0);
        return;
    }
    has_img = (st->img_state[st->selected] == IMG_READY &&
               st->images[st->selected].px != NULL);
    html = malloc(NEWS_READER_HTML_CAP);
    if (!html) return;
    (void)surface_rss_render_item_html(&st->feed, st->selected, has_img,
                                       html, NEWS_READER_HTML_CAP);
    load_reader_html(st, html, scroll);
    free(html);
}

static void update_idle_status(news_state_t *st)
{
    const char *title = (st->has_feed && st->feed.title[0])
                            ? st->feed.title
                            : (st->active_feed < st->feed_count
                                   ? st->feeds[st->active_feed].label
                                   : "TikuNews");
    if (!st->has_feed) return;
    if (st->img_loaded_count > 0) {
        snprintf(st->status, sizeof st->status,
                 "%.48s - %d stories, %d photos",
                 title, st->feed.item_count, st->img_loaded_count);
    } else {
        snprintf(st->status, sizeof st->status,
                 "%.64s - %d stories", title, st->feed.item_count);
    }
}

static int pick_next_image_item(const news_state_t *st)
{
    int first_vis;

    if (!st->has_feed || st->img_loaded_count >= NEWS_IMG_CACHE_MAX) return -1;
    /* Priority 1: currently selected story's hero image. */
    if (st->selected >= 0 && st->selected < st->feed.item_count &&
        st->img_state[st->selected] == IMG_PENDING) {
        return st->selected;
    }
    /* Priority 2: stories currently scrolled into view. */
    first_vis = st->list_scroll / NEWS_CARD_H;
    if (first_vis < 0) first_vis = 0;
    for (int i = first_vis; i < st->feed.item_count; i++) {
        if (st->img_state[i] == IMG_PENDING) return i;
    }
    for (int i = 0; i < first_vis && i < st->feed.item_count; i++) {
        if (st->img_state[i] == IMG_PENDING) return i;
    }
    return -1;
}

static void start_next_image_if_idle(news_state_t *st)
{
    int idx;
    uint32_t id;

    if (st->xfer_kind != XFER_NONE) return;
    idx = pick_next_image_item(st);
    if (idx < 0) {
        update_idle_status(st);
        return;
    }
    id = news_http_start(st->feed.items[idx].image_url);
    if (id == 0u) {
        st->img_state[idx] = IMG_FAILED;
        update_idle_status(st);
        return;
    }
    st->xfer_kind = XFER_IMAGE;
    st->xfer_item = idx;
    st->req_id = id;
    st->xfer_len = 0u;
    st->xfer_cap = 0u;
    st->img_state[idx] = IMG_LOADING;
    snprintf(st->status, sizeof st->status, "Loading photo %d/%d...",
             st->img_loaded_count + 1, st->feed.item_count);
}

static void start_feed_fetch(news_state_t *st, int feed_idx)
{
    uint32_t id;
    const char *url;

    if (feed_idx < 0 || feed_idx >= st->feed_count) return;
    cancel_xfer(st);
    clear_images(st);
    st->active_feed = feed_idx;
    st->has_feed = 0;
    st->selected = 0;
    st->list_scroll = 0;
    memset(&st->feed, 0, sizeof st->feed);
    url = st->feeds[feed_idx].url;
    snprintf(st->proto_badge, sizeof st->proto_badge, "%s",
             strncmp(url, "https://", 8u) == 0 ? "HTTPS" : "HTTP");

    id = news_http_start(url);
    if (id == 0u) {
        snprintf(st->status, sizeof st->status, "Network fetch unavailable");
        load_reader_html(st,
                         "<h2>Cannot Load Feed</h2>"
                         "<p>Network fetch service is not available.</p>", 0);
        request_redraw(st);
        return;
    }
    st->xfer_kind = XFER_FEED;
    st->req_id = id;
    st->xfer_item = -1;
    snprintf(st->status, sizeof st->status, "Fetching %s...",
             st->feeds[feed_idx].label);
    {
        char msg[448];
        snprintf(msg, sizeof msg,
                 "<h2>Loading %.24s...</h2><p><i>%.255s</i></p>",
                 st->feeds[feed_idx].label, url);
        load_reader_html(st, msg, 0);
    }
    request_redraw(st);
}

static int xfer_append(news_state_t *st, const uint8_t *src, size_t n,
                       size_t max_bytes)
{
    size_t need;
    if (n == 0u) return 1;
    if (st->xfer_len + n > max_bytes) return 0;
    need = st->xfer_len + n + 1u;
    if (need > st->xfer_cap) {
        size_t next_cap = st->xfer_cap ? st->xfer_cap * 2u : 16384u;
        while (next_cap < need) next_cap *= 2u;
        if (next_cap > max_bytes + 1u) next_cap = max_bytes + 1u;
        uint8_t *nb = realloc(st->xfer_buf, next_cap);
        if (!nb) return 0;
        st->xfer_buf = nb;
        st->xfer_cap = next_cap;
    }
    memcpy(st->xfer_buf + st->xfer_len, src, n);
    st->xfer_len += n;
    st->xfer_buf[st->xfer_len] = '\0';
    return 1;
}

static void finish_feed_xfer(news_state_t *st, const tiku_app_http_status_t *hs)
{
    const char *base_url = (hs->final_url[0] != '\0')
                               ? hs->final_url
                               : st->feeds[st->active_feed].url;
    uint8_t *raw = st->xfer_buf;
    size_t raw_len = st->xfer_len;

    st->xfer_buf = NULL;
    st->xfer_len = 0u;
    st->xfer_cap = 0u;
    st->xfer_kind = XFER_NONE;
    st->req_id = 0u;

    if (hs->state == TIKU_APP_HTTP_ERROR || raw == NULL || raw_len == 0u) {
        const char *err = hs->error[0] ? hs->error : "Could not download feed";
        char html[448];
        snprintf(st->status, sizeof st->status, "Error: %.80s", err);
        snprintf(html, sizeof html,
                 "<h2>Feed Error</h2><p>%.80s</p><p><i>%.220s</i></p>",
                 err, base_url);
        load_reader_html(st, html, 0);
        free(raw);
        request_redraw(st);
        return;
    }

    if (!surface_rss_parse((const char *)raw, raw_len, base_url, &st->feed) ||
        st->feed.item_count == 0) {
        char html[448];
        snprintf(st->status, sizeof st->status, "No RSS or Atom stories found");
        snprintf(html, sizeof html,
                 "<h2>Not an RSS/Atom Feed</h2>"
                 "<p>HTTP %u returned %u bytes with no readable stories.</p>"
                 "<p><i>%.220s</i></p>",
                 (unsigned)hs->status_code, (unsigned)raw_len, base_url);
        load_reader_html(st, html, 0);
        free(raw);
        request_redraw(st);
        return;
    }
    free(raw);

    st->has_feed = 1;
    st->selected = 0;
    st->list_scroll = 0;
    snprintf(st->proto_badge, sizeof st->proto_badge, "%s",
             hs->is_tls ? "HTTPS" : "HTTP");
    for (int i = 0; i < st->feed.item_count; i++) {
        st->img_state[i] = (st->feed.items[i].image_url[0] != '\0')
                               ? IMG_PENDING : IMG_NONE;
    }
    load_selected_story(st, 0);
    update_idle_status(st);
    start_next_image_if_idle(st);
    request_redraw(st);
}

static void finish_image_xfer(news_state_t *st, const tiku_app_http_status_t *hs)
{
    int idx = st->xfer_item;
    uint8_t *raw = st->xfer_buf;
    size_t raw_len = st->xfer_len;

    st->xfer_buf = NULL;
    st->xfer_len = 0u;
    st->xfer_cap = 0u;
    st->xfer_kind = XFER_NONE;
    st->xfer_item = -1;
    st->req_id = 0u;

    if (idx >= 0 && idx < st->feed.item_count) {
        if (hs->state == TIKU_APP_HTTP_DONE && hs->status_code == 200u &&
            raw != NULL && raw_len > 32u) {
            tiku_image_t dec;
            memset(&dec, 0, sizeof dec);
            if (tiku_image_decode_fit(raw, raw_len, NEWS_IMG_FIT_W,
                                      NEWS_IMG_FIT_H, &dec) == TIKU_IMG_OK) {
                if (dec.w > 16 && dec.h > 16) {
                    tiku_image_free(&st->images[idx]);
                    st->images[idx] = dec;
                    st->img_state[idx] = IMG_READY;
                    st->img_loaded_count++;
                    if (idx == st->selected) {
                        load_selected_story(st, 1);
                    }
                } else {
                    tiku_image_free(&dec);
                    st->img_state[idx] = IMG_FAILED;
                }
            } else {
                st->img_state[idx] = IMG_FAILED;
            }
        } else {
            st->img_state[idx] = IMG_FAILED;
        }
    }
    free(raw);
    start_next_image_if_idle(st);
    request_redraw(st);
}

static void poll_xfer(news_state_t *st)
{
    tiku_app_http_status_t hs;
    uint8_t chunk[4096];
    size_t max_bytes;
    int overflow = 0;

    if (st->xfer_kind == XFER_NONE || st->req_id == 0u) return;
    max_bytes = (st->xfer_kind == XFER_FEED) ? NEWS_FEED_BYTES_MAX
                                             : NEWS_IMG_BYTES_MAX;
    news_http_poll(st->req_id, &hs);

    for (;;) {
        size_t got = news_http_read(st->req_id, chunk, sizeof chunk);
        if (got == 0u) break;
        if (!xfer_append(st, chunk, got, max_bytes)) {
            overflow = 1;
            break;
        }
    }

    if (overflow) {
        if (st->xfer_kind == XFER_FEED) {
            /* Parse what already streamed in for huge feeds. */
            news_http_cancel(st->req_id);
            hs.state = TIKU_APP_HTTP_DONE;
            finish_feed_xfer(st, &hs);
        } else {
            int idx = st->xfer_item;
            cancel_xfer(st);
            if (idx >= 0 && idx < st->feed.item_count) {
                st->img_state[idx] = IMG_FAILED;
            }
            start_next_image_if_idle(st);
            request_redraw(st);
        }
        return;
    }

    if (hs.state == TIKU_APP_HTTP_DONE || hs.state == TIKU_APP_HTTP_ERROR) {
        if (st->xfer_kind == XFER_FEED) finish_feed_xfer(st, &hs);
        else finish_image_xfer(st, &hs);
        return;
    }

    if (st->xfer_kind == XFER_FEED) {
        const char *lbl = (st->active_feed >= 0 && st->active_feed < st->feed_count)
                              ? st->feeds[st->active_feed].label : "feed";
        if (hs.state == TIKU_APP_HTTP_DNS) {
            snprintf(st->status, sizeof st->status, "Resolving %s...", lbl);
        } else if (hs.state == TIKU_APP_HTTP_CONNECT) {
            snprintf(st->status, sizeof st->status, "Connecting %s...", lbl);
        } else if (hs.state == TIKU_APP_HTTP_TLS) {
            snprintf(st->status, sizeof st->status, "TLS handshake %s...", lbl);
        } else if (hs.state == TIKU_APP_HTTP_READING) {
            snprintf(st->status, sizeof st->status, "Downloading %s (%u KB)...",
                     lbl, (unsigned)(st->xfer_len / 1024u));
        }
        request_redraw(st);
    }
}

static void select_story(news_state_t *st, int idx)
{
    if (!st->has_feed || idx < 0 || idx >= st->feed.item_count) return;
    if (st->selected == idx) return;
    st->selected = idx;
    list_ensure_visible(st);
    load_selected_story(st, 0);
    /* Prioritize the newly selected story's photo if not loaded yet. */
    if (st->img_state[idx] == IMG_PENDING) {
        if (st->xfer_kind == XFER_IMAGE && st->xfer_item != idx) {
            cancel_xfer(st);
        }
        start_next_image_if_idle(st);
    }
    request_redraw(st);
}

static void commit_add_feed(news_state_t *st)
{
    surface_browser_url_t u;
    char norm[SURFACE_RSS_LINK_MAX];
    char lbl[24];
    int idx;

    if (!surface_browser_url_parse(st->add_field.text, &u) ||
        (u.scheme != SURFACE_BROWSER_SCHEME_HTTP &&
         u.scheme != SURFACE_BROWSER_SCHEME_HTTPS)) {
        snprintf(st->status, sizeof st->status,
                 "Enter an http:// or https:// RSS/Atom URL");
        request_redraw(st);
        return;
    }
    if (!surface_browser_url_format(&u, norm, sizeof norm)) return;

    /* Reuse existing entry if URL is already present. */
    for (int i = 0; i < st->feed_count; i++) {
        if (strcmp(st->feeds[i].url, norm) == 0) {
            st->add_open = 0;
            sync_text_focus(st, 0);
            start_feed_fetch(st, i);
            return;
        }
    }
    if (st->feed_count >= NEWS_FEEDS_MAX) {
        snprintf(st->status, sizeof st->status,
                 "Feed list full (delete a custom feed first)");
        request_redraw(st);
        return;
    }
    derive_feed_label(norm, lbl, sizeof lbl);
    idx = st->feed_count++;
    snprintf(st->feeds[idx].label, sizeof st->feeds[idx].label, "%s", lbl);
    snprintf(st->feeds[idx].url, sizeof st->feeds[idx].url, "%s", norm);
    st->feeds[idx].custom = 1;
    news_feeds_save(st);
    st->add_open = 0;
    sync_text_focus(st, 0);
    start_feed_fetch(st, idx);
}

static void delete_active_custom_feed(news_state_t *st)
{
    int idx = st->active_feed;
    if (idx < NEWS_BUILTIN_COUNT || idx >= st->feed_count ||
        !st->feeds[idx].custom) {
        return;
    }
    for (int i = idx; i + 1 < st->feed_count; i++) {
        st->feeds[i] = st->feeds[i + 1];
    }
    st->feed_count--;
    news_feeds_save(st);
    start_feed_fetch(st, idx > 0 ? idx - 1 : 0);
}

/*---------------------------------------------------------------------------*/
/* PAINTING                                                                  */
/*---------------------------------------------------------------------------*/

/** @brief Draw at most 2 wrapped lines of @p text inside (@p x, @p y, @p max_w). */
static void draw_wrapped_2lines(tiku_surface_t *s, const tiku_font_t *f,
                                int x, int y, int max_w,
                                const char *text, tiku_rgb_t col)
{
    char line1[96], line2[96];
    const char *p = text;
    size_t len1 = 0u, last_sp = 0u;

    if (!text || !text[0] || max_w < 16) return;

    /* Fill first line at word boundary. */
    while (*p != '\0' && len1 + 1u < sizeof line1) {
        line1[len1] = *p;
        line1[len1 + 1u] = '\0';
        if (tiku_text_width(f, line1) > max_w) {
            if (last_sp > 0u) {
                len1 = last_sp;
                p = text + last_sp;
                while (*p == ' ') p++;
            }
            break;
        }
        if (*p == ' ') last_sp = len1;
        len1++;
        p++;
    }
    while (len1 > 0u && line1[len1 - 1u] == ' ') len1--;
    line1[len1] = '\0';
    tiku_text(s, f, x, y + f->ascent, line1, col);

    if (*p == '\0') return;
    while (*p == ' ') p++;
    if (*p == '\0') return;

    /* Fill second line with trailing ellipsis when truncated. */
    size_t len2 = 0u;
    int cut = 0;
    while (*p != '\0' && len2 + 4u < sizeof line2) {
        line2[len2] = *p;
        line2[len2 + 1u] = '\0';
        if (tiku_text_width(f, line2) > max_w) {
            cut = 1;
            break;
        }
        len2++;
        p++;
    }
    if (*p != '\0') cut = 1;
    if (cut) {
        while (len2 > 0u) {
            line2[len2] = '.'; line2[len2 + 1u] = '.';
            line2[len2 + 2u] = '.'; line2[len2 + 3u] = '\0';
            if (tiku_text_width(f, line2) <= max_w) break;
            len2--;
        }
    } else {
        line2[len2] = '\0';
    }
    tiku_text(s, f, x, y + f->height + 1 + f->ascent, line2, col);
}

static void draw_thumb_placeholder(tiku_surface_t *s, tiku_rect_t box,
                                   int loading, tiku_rgb_t border)
{
    tiku_rgb_t bg = tiku_rgb_mix(TIKU_C_DOC, TIKU_C_PANEL, 140u);
    tiku_rgb_t fg = tiku_dim(TIKU_C_TEXT, bg);
    tiku_fill(s, box, bg);
    tiku_frame(s, box, border);
    if (loading) {
        tiku_text_centered(s, tiku_font_small(), box, "...", fg);
    } else {
        /* Subtle stylized newspaper lines glyph. */
        int lx = box.x + 12;
        int ly = box.y + 14;
        int lw = box.w - 24;
        tiku_fill(s, (tiku_rect_t){ lx, ly, lw, 6 }, tiku_rgb_mix(bg, fg, 100u));
        tiku_hline(s, lx, ly + 12, lw, fg);
        tiku_hline(s, lx, ly + 18, lw - 8, fg);
        tiku_hline(s, lx, ly + 24, lw - 4, fg);
    }
}

static void paint_story_list(const news_state_t *st, tiku_surface_t *s,
                             const news_layout_t *L)
{
    const tiku_font_t *bold = tiku_font_bold();
    const tiku_font_t *sf = tiku_font_small();
    tiku_rgb_t border = tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_2);
    tiku_rgb_t sep = tiku_rgb_mix(TIKU_C_DOC, border, 110u);
    tiku_rgb_t quiet = tiku_dim(TIKU_C_TEXT, TIKU_C_DOC);
    tiku_rgb_t sel_bg = tiku_rgb_mix(TIKU_C_DOC, TIKU_C_SELECT, 44u);
    tiku_rect_t saved = s->clip;

    tiku_ui_sunken(s, L->list_well, TIKU_C_DOC);
    tiku_clip_set(s, clip_isect(saved, L->list_vp));

    if (!st->has_feed || st->feed.item_count == 0) {
        const char *msg = (st->xfer_kind == XFER_FEED)
                              ? "Loading headlines..."
                              : "No stories";
        tiku_text_centered(s, tiku_font_plain(), L->list_vp, msg, quiet);
        tiku_clip_set(s, saved);
        return;
    }

    for (int i = 0; i < st->feed.item_count; i++) {
        int cy = L->list_vp.y + i * NEWS_CARD_H - st->list_scroll;
        if (cy + NEWS_CARD_H <= L->list_vp.y) continue;
        if (cy >= L->list_vp.y + L->list_vp.h) break;

        tiku_rect_t card = { L->list_vp.x, cy, L->list_vp.w, NEWS_CARD_H };
        int is_sel = (i == st->selected);
        int has_thumb = (st->feed.items[i].image_url[0] != '\0');
        int tx = card.x + 8;

        if (is_sel) {
            tiku_fill(s, card, sel_bg);
            tiku_fill(s, (tiku_rect_t){ card.x, card.y + 2, 3, card.h - 4 },
                      TIKU_C_SELECT);
        }

        if (has_thumb) {
            tiku_rect_t tb = { card.x + 8, card.y + 9,
                               NEWS_THUMB_W, NEWS_THUMB_H };
            if (st->img_state[i] == IMG_READY && st->images[i].px != NULL) {
                int fw = tb.w, fh = tb.h;
                tiku_image_fit_size(st->images[i].w, st->images[i].h,
                                    tb.w, tb.h, &fw, &fh);
                tiku_rect_t dst = {
                    tb.x + (tb.w - fw) / 2, tb.y + (tb.h - fh) / 2, fw, fh
                };
                tiku_fill(s, tb, tiku_rgb_mix(TIKU_C_DOC, TIKU_C_PANEL, 120u));
                tiku_paint_image(s, &st->images[i], dst,
                                 clip_isect(s->clip, tb));
                tiku_frame(s, tb, border);
            } else {
                draw_thumb_placeholder(s, tb,
                                       st->img_state[i] == IMG_LOADING ||
                                       st->img_state[i] == IMG_PENDING,
                                       border);
            }
            tx = tb.x + tb.w + 8;
        }

        {
            int tw = card.x + card.w - 8 - tx;
            draw_wrapped_2lines(s, bold, tx, card.y + 8, tw,
                                st->feed.items[i].title, TIKU_C_TEXT);
            if (st->feed.items[i].published[0] != '\0') {
                tiku_text(s, sf, tx, card.y + card.h - 10,
                          st->feed.items[i].published, quiet);
            } else if (st->feed.items[i].author[0] != '\0') {
                tiku_text(s, sf, tx, card.y + card.h - 10,
                          st->feed.items[i].author, quiet);
            }
        }
        tiku_hline(s, card.x + 6, card.y + card.h - 1, card.w - 12, sep);
    }

    tiku_clip_set(s, saved);
}

static void news_paint(void *state, uint32_t id, tiku_surface_t *s)
{
    news_state_t *st = state;
    news_layout_t L;
    tiku_rect_t full;
    tiku_rgb_t border = tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_2);
    tiku_rgb_t quiet = tiku_dim(TIKU_C_TEXT, TIKU_C_PANEL);
    const tiku_font_t *sf = tiku_font_small();
    int total_list, max_list, doc_h, doc_max;

    (void)id;
    st->w = s->w;
    st->h = s->h;
    full = (tiku_rect_t){ 0, 0, s->w, s->h };
    compute_layout(st, &L);
    tiku_html_view_resize(&st->view, L.reader_vp);
    max_list = list_clamp_scroll(st, &L);

    tiku_ui_panel(s, full);

    /* Top feed selector bar. */
    for (int i = 0; i < L.feed_vis; i++) {
        uint32_t fl = (i == st->active_feed ? TIKU_S_DEFAULT : TIKU_S_NORMAL) |
                      (st->press_btn == NBTN_FEED_BASE + i ? TIKU_S_PRESSED : 0u);
        tiku_ui_button(s, L.r_feed[i], st->feeds[i].label, fl);
    }
    tiku_ui_button(s, L.r_add_btn, "+",
                   (st->add_open ? TIKU_S_DEFAULT : TIKU_S_NORMAL) |
                   (st->press_btn == NBTN_ADD_TOGGLE ? TIKU_S_PRESSED : 0u));
    if (L.r_del_btn.w > 0) {
        tiku_ui_button(s, L.r_del_btn, "Del",
                       st->press_btn == NBTN_DEL_FEED ? TIKU_S_PRESSED
                                                      : TIKU_S_NORMAL);
    }
    tiku_ui_button(s, L.r_reload,
                   st->xfer_kind == XFER_FEED ? "Stop" : "Reload",
                   st->press_btn == NBTN_RELOAD ? TIKU_S_PRESSED
                                                : TIKU_S_NORMAL);

    /* Optional Add Feed drawer. */
    if (st->add_open) {
        tiku_ui_textfield_field(s, L.r_add_field, &st->add_field, &st->add_input,
                                st->add_focus ? TIKU_S_FOCUS : TIKU_S_NORMAL);
        tiku_ui_button(s, L.r_add_ok, "Add Feed",
                       (st->add_focus ? TIKU_S_DEFAULT : TIKU_S_NORMAL) |
                       (st->press_btn == NBTN_ADD_OK ? TIKU_S_PRESSED : 0u));
    }

    /* Left story list and scrollbar. */
    paint_story_list(st, s, &L);
    total_list = list_total_h(st);
    {
        unsigned pos = (max_list > 0)
                           ? (unsigned)((st->list_scroll * 1000) / max_list)
                           : 0u;
        unsigned frac = (total_list > L.list_vp.h && total_list > 0)
                            ? (unsigned)((L.list_vp.h * 1000) / total_list)
                            : 1000u;
        tiku_ui_scrollbar(s, L.list_sb, pos, frac, 0);
    }

    /* Right HTML reader view and scrollbar. */
    tiku_ui_sunken(s, L.reader_well, TIKU_C_DOC);
    st->paint_s = s;
    st->paint_clip = L.reader_vp;
    tiku_html_view_draw(&st->view, s, L.reader_vp);
    st->paint_s = NULL;

    doc_h = (st->view.doc != NULL) ? st->view.doc->height : 0;
    doc_max = doc_h > L.reader_vp.h ? (doc_h - L.reader_vp.h) : 0;
    {
        unsigned pos = (doc_max > 0)
                           ? (unsigned)((st->view.scroll * 1000) / doc_max)
                           : 0u;
        unsigned frac = (doc_h > L.reader_vp.h && doc_h > 0)
                            ? (unsigned)((L.reader_vp.h * 1000) / doc_h)
                            : 1000u;
        tiku_ui_scrollbar(s, L.reader_sb, pos, frac, 0);
    }

    /* Reader footer with story counter, Prev/Next, and Open in TikuBrowser. */
    {
        char foot[48] = "";
        int can_prev = (st->has_feed && st->selected > 0);
        int can_next = (st->has_feed && st->selected + 1 < st->feed.item_count);
        int can_open = (st->has_feed && st->selected >= 0 &&
                        st->selected < st->feed.item_count &&
                        st->feed.items[st->selected].link[0] != '\0');
        if (st->has_feed && st->feed.item_count > 0) {
            snprintf(foot, sizeof foot, "Story %d of %d",
                     st->selected + 1, st->feed.item_count);
        }
        tiku_text(s, sf, L.reader_foot.x + 2,
                  L.reader_foot.y + (L.reader_foot.h - sf->height) / 2 + sf->ascent,
                  foot, quiet);
        tiku_ui_button(s, L.r_prev, "<",
                       (!can_prev ? TIKU_S_DISABLED : TIKU_S_NORMAL) |
                       (st->press_btn == NBTN_PREV ? TIKU_S_PRESSED : 0u));
        tiku_ui_button(s, L.r_next, ">",
                       (!can_next ? TIKU_S_DISABLED : TIKU_S_NORMAL) |
                       (st->press_btn == NBTN_NEXT ? TIKU_S_PRESSED : 0u));
        tiku_ui_button(s, L.r_browser, "Open in TikuBrowser",
                       (!can_open ? TIKU_S_DISABLED : TIKU_S_NORMAL) |
                       (st->press_btn == NBTN_BROWSER ? TIKU_S_PRESSED : 0u));
    }

    /* Bottom status bar. */
    tiku_hline(s, 0, L.status_bar.y, s->w, border);
    tiku_text(s, sf, NEWS_PAD,
              L.status_bar.y + (L.status_bar.h - sf->height) / 2 + sf->ascent,
              st->status, quiet);
    if (st->proto_badge[0] != '\0') {
        int bw = tiku_text_width(sf, st->proto_badge);
        tiku_text(s, sf, s->w - NEWS_PAD - bw,
                  L.status_bar.y + (L.status_bar.h - sf->height) / 2 + sf->ascent,
                  st->proto_badge, quiet);
    }
}

/*---------------------------------------------------------------------------*/
/* INPUT & LIFECYCLE                                                         */
/*---------------------------------------------------------------------------*/

static int hit_chrome_btn(const news_layout_t *L, int x, int y)
{
    for (int i = 0; i < L->feed_vis; i++) {
        if (pt_in(L->r_feed[i], x, y)) return NBTN_FEED_BASE + i;
    }
    if (pt_in(L->r_add_btn, x, y)) return NBTN_ADD_TOGGLE;
    if (L->r_del_btn.w > 0 && pt_in(L->r_del_btn, x, y)) return NBTN_DEL_FEED;
    if (pt_in(L->r_reload, x, y)) return NBTN_RELOAD;
    if (L->r_add_ok.w > 0 && pt_in(L->r_add_ok, x, y)) return NBTN_ADD_OK;
    if (pt_in(L->r_prev, x, y)) return NBTN_PREV;
    if (pt_in(L->r_next, x, y)) return NBTN_NEXT;
    if (pt_in(L->r_browser, x, y)) return NBTN_BROWSER;
    return NBTN_NONE;
}

static void run_chrome_btn(news_state_t *st, int btn)
{
    if (btn >= NBTN_FEED_BASE && btn < NBTN_FEED_BASE + st->feed_count) {
        start_feed_fetch(st, btn - NBTN_FEED_BASE);
        return;
    }
    if (btn == NBTN_ADD_TOGGLE) {
        st->add_open = !st->add_open;
        if (st->add_open) {
            tiku_field_start(&st->add_field, "https://");
            tiku_field_input_init(&st->add_input);
            sync_text_focus(st, 1);
        } else {
            sync_text_focus(st, 0);
        }
        request_redraw(st);
    } else if (btn == NBTN_ADD_OK) {
        commit_add_feed(st);
    } else if (btn == NBTN_DEL_FEED) {
        delete_active_custom_feed(st);
    } else if (btn == NBTN_RELOAD) {
        if (st->xfer_kind == XFER_FEED) {
            cancel_xfer(st);
            snprintf(st->status, sizeof st->status, "Stopped");
            request_redraw(st);
        } else {
            start_feed_fetch(st, st->active_feed);
        }
    } else if (btn == NBTN_PREV) {
        if (st->selected > 0) select_story(st, st->selected - 1);
    } else if (btn == NBTN_NEXT) {
        if (st->has_feed && st->selected + 1 < st->feed.item_count) {
            select_story(st, st->selected + 1);
        }
    } else if (btn == NBTN_BROWSER) {
        if (st->has_feed && st->selected >= 0 &&
            st->selected < st->feed.item_count &&
            st->feed.items[st->selected].link[0] != '\0') {
            open_url_in_browser(st->feed.items[st->selected].link);
        }
    }
}

static int news_event(void *state, const tiku_event_t *ev)
{
    news_state_t *st = state;
    news_layout_t L;

    if (ev->type == TIKU_EVENT_CLOSE) return 1;
    if (ev->type == TIKU_EVENT_RESIZE) {
        if (ev->x > 0 && ev->y > 0) {
            st->w = ev->x;
            st->h = ev->y;
        }
        request_redraw(st);
        return 0;
    }

    compute_layout(st, &L);

    /* Add-feed text field input (matches browser.c address bar handling). */
    if (st->add_open && st->add_focus &&
        (ev->type == TIKU_EVENT_KEY_DOWN || ev->type == TIKU_EVENT_TEXT_INPUT)) {
        if (ev->type == TIKU_EVENT_KEY_DOWN && ev->key == TIKU_KEY_RETURN) {
            commit_add_feed(st);
            return 0;
        }
        if (ev->type == TIKU_EVENT_KEY_DOWN && ev->key == TIKU_KEY_ESCAPE) {
            st->add_open = 0;
            sync_text_focus(st, 0);
            request_redraw(st);
            return 0;
        }
        if (tiku_field_event(&st->add_field, &st->add_input,
                             ev, L.r_add_field, 1) == TIKU_FIELD_HANDLED) {
            request_redraw(st);
            return 0;
        }
    }

    if (st->add_open && ev->type == TIKU_EVENT_POINTER_DOWN && ev->button == 1 &&
        pt_in(L.r_add_field, ev->x, ev->y)) {
        sync_text_focus(st, 1);
        request_redraw(st);
        return 0;
    }

    /* Chrome buttons. */
    if (ev->type == TIKU_EVENT_POINTER_DOWN && ev->button == 1) {
        int b = hit_chrome_btn(&L, ev->x, ev->y);
        if (b != NBTN_NONE) {
            if (b != NBTN_ADD_OK) sync_text_focus(st, 0);
            st->press_btn = b;
            request_redraw(st);
            return 0;
        }
    }
    if (ev->type == TIKU_EVENT_POINTER_UP && st->press_btn != NBTN_NONE) {
        int b = st->press_btn;
        st->press_btn = NBTN_NONE;
        if (hit_chrome_btn(&L, ev->x, ev->y) == b) {
            run_chrome_btn(st, b);
        } else {
            request_redraw(st);
        }
        return 0;
    }

    /* Scrollbar dragging: left list. */
    if (ev->type == TIKU_EVENT_POINTER_DOWN && ev->button == 1 &&
        pt_in(L.list_sb, ev->x, ev->y)) {
        int max_s = list_clamp_scroll(st, &L);
        if (max_s > 0 && L.list_sb.h > 36) {
            int track = L.list_sb.h - 36;
            int rel = ev->y - (L.list_sb.y + 18);
            if (rel < 0) rel = 0;
            if (rel > track) rel = track;
            st->list_scroll = (rel * max_s) / track;
            st->list_sb_drag = 1;
            request_redraw(st);
        }
        return 0;
    }
    if (ev->type == TIKU_EVENT_POINTER_MOVE && st->list_sb_drag) {
        int max_s = list_clamp_scroll(st, &L);
        if (max_s > 0 && L.list_sb.h > 36) {
            int track = L.list_sb.h - 36;
            int rel = ev->y - (L.list_sb.y + 18);
            if (rel < 0) rel = 0;
            if (rel > track) rel = track;
            st->list_scroll = (rel * max_s) / track;
            request_redraw(st);
        }
        return 0;
    }
    if (ev->type == TIKU_EVENT_POINTER_UP && st->list_sb_drag) {
        st->list_sb_drag = 0;
        return 0;
    }

    /* Scrollbar dragging: right reader. */
    if (ev->type == TIKU_EVENT_POINTER_DOWN && ev->button == 1 &&
        pt_in(L.reader_sb, ev->x, ev->y)) {
        int doc_h = st->view.doc ? st->view.doc->height : 0;
        int doc_max = doc_h > L.reader_vp.h ? (doc_h - L.reader_vp.h) : 0;
        if (doc_max > 0 && L.reader_sb.h > 36) {
            int track = L.reader_sb.h - 36;
            int rel = ev->y - (L.reader_sb.y + 18);
            if (rel < 0) rel = 0;
            if (rel > track) rel = track;
            tiku_html_view_scroll(&st->view, (rel * doc_max) / track);
            st->doc_sb_drag = 1;
            request_redraw(st);
        }
        return 0;
    }
    if (ev->type == TIKU_EVENT_POINTER_MOVE && st->doc_sb_drag) {
        int doc_h = st->view.doc ? st->view.doc->height : 0;
        int doc_max = doc_h > L.reader_vp.h ? (doc_h - L.reader_vp.h) : 0;
        if (doc_max > 0 && L.reader_sb.h > 36) {
            int track = L.reader_sb.h - 36;
            int rel = ev->y - (L.reader_sb.y + 18);
            if (rel < 0) rel = 0;
            if (rel > track) rel = track;
            tiku_html_view_scroll(&st->view, (rel * doc_max) / track);
            request_redraw(st);
        }
        return 0;
    }
    if (ev->type == TIKU_EVENT_POINTER_UP && st->doc_sb_drag) {
        st->doc_sb_drag = 0;
        return 0;
    }

    /* Mouse wheel over either pane. */
    if (ev->type == TIKU_EVENT_WHEEL) {
        if (pt_in(L.list_well, ev->x, ev->y)) {
            st->list_scroll -= ev->dy * 36;
            (void)list_clamp_scroll(st, &L);
            request_redraw(st);
            return 0;
        }
        if (pt_in(L.reader_well, ev->x, ev->y)) {
            tiku_html_view_scroll(&st->view, st->view.scroll - ev->dy * 36);
            request_redraw(st);
            return 0;
        }
    }

    /* Left story list touch drag and tap selection. */
    if (ev->type == TIKU_EVENT_POINTER_DOWN && ev->button == 1 &&
        pt_in(L.list_vp, ev->x, ev->y)) {
        sync_text_focus(st, 0);
        st->list_down = 1;
        st->list_dragged = 0;
        st->list_down_y = ev->y;
        st->list_down_scroll = st->list_scroll;
        st->list_down_idx = (ev->y - L.list_vp.y + st->list_scroll) / NEWS_CARD_H;
        return 0;
    }
    if (ev->type == TIKU_EVENT_POINTER_MOVE && st->list_down) {
        int dy = ev->y - st->list_down_y;
        if (dy < -NEWS_DRAG_THRESH || dy > NEWS_DRAG_THRESH) {
            st->list_dragged = 1;
        }
        if (st->list_dragged) {
            st->list_scroll = st->list_down_scroll - dy;
            (void)list_clamp_scroll(st, &L);
            request_redraw(st);
        }
        return 0;
    }
    if (ev->type == TIKU_EVENT_POINTER_UP && st->list_down) {
        int dragged = st->list_dragged;
        int idx = st->list_down_idx;
        int dy = ev->y - st->list_down_y;
        if (dy < 0) dy = -dy;
        st->list_down = 0;
        st->list_dragged = 0;
        if (!dragged && dy <= NEWS_TAP_SLOP && idx >= 0 &&
            idx < st->feed.item_count) {
            select_story(st, idx);
        }
        return 0;
    }

    /* Right reader pane touch drag and link tap. */
    if (ev->type == TIKU_EVENT_POINTER_DOWN && ev->button == 1 &&
        pt_in(L.reader_vp, ev->x, ev->y)) {
        sync_text_focus(st, 0);
        st->doc_down = 1;
        st->doc_dragged = 0;
        st->doc_down_x = ev->x;
        st->doc_down_y = ev->y;
        st->doc_down_scroll = st->view.scroll;
        st->doc_down_link = TIKU_DOC_NONE;
        if (st->view.doc != NULL) {
            int lx = ev->x - L.reader_vp.x;
            int ly = ev->y - L.reader_vp.y + st->view.scroll;
            st->doc_down_link = tiku_doc_hit(st->view.doc, lx, ly).link;
        }
        return 0;
    }
    if (ev->type == TIKU_EVENT_POINTER_MOVE && st->doc_down) {
        int dy = ev->y - st->doc_down_y;
        if (dy < -NEWS_DRAG_THRESH || dy > NEWS_DRAG_THRESH) {
            st->doc_dragged = 1;
        }
        if (st->doc_dragged) {
            tiku_html_view_scroll(&st->view, st->doc_down_scroll - dy);
            request_redraw(st);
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
        if (!dragged && down_link != TIKU_DOC_NONE && st->view.doc != NULL &&
            dx <= NEWS_TAP_SLOP && dy <= NEWS_TAP_SLOP) {
            const char *href = tiku_doc_link_href(st->view.doc, down_link);
            if (href && href[0] != '\0') {
                open_url_in_browser(href);
            }
        }
        return 0;
    }

    /* Keyboard story navigation when add-feed box is not focused. */
    if (!st->add_focus && ev->type == TIKU_EVENT_KEY_DOWN) {
        if (ev->key == TIKU_KEY_DOWN && st->selected + 1 < st->feed.item_count) {
            select_story(st, st->selected + 1);
            return 0;
        }
        if (ev->key == TIKU_KEY_UP && st->selected > 0) {
            select_story(st, st->selected - 1);
            return 0;
        }
        if (ev->key == TIKU_KEY_RETURN && st->has_feed &&
            st->selected >= 0 && st->selected < st->feed.item_count) {
            open_url_in_browser(st->feed.items[st->selected].link);
            return 0;
        }
        if (tiku_html_view_event(&st->view, ev)) {
            request_redraw(st);
            return 0;
        }
    }

    if (ev->type == TIKU_EVENT_POINTER_DOWN && ev->button == 1 && st->add_focus) {
        sync_text_focus(st, 0);
        request_redraw(st);
    }
    return 0;
}

static void news_tick(void *state, int64_t now_us)
{
    news_state_t *st = state;
    if (st->xfer_kind == XFER_NONE) return;
    if (now_us - st->last_poll_us < NEWS_POLL_US && now_us >= st->last_poll_us) {
        return;
    }
    st->last_poll_us = now_us;
    poll_xfer(st);
}

static void on_reader_link(void *ctx, const char *href)
{
    (void)ctx;
    open_url_in_browser(href);
}

static int news_start(void **state, const tiku_app_services_t *services)
{
    news_state_t *st = calloc(1u, sizeof *st);
    tiku_html_options_t opts;

    if (!st) return -1;
    st->services = services;
    st->w = NEWS_WIN_W;
    st->h = NEWS_WIN_H;
    st->press_btn = NBTN_NONE;
    st->xfer_item = -1;
    st->doc_down_link = TIKU_DOC_NONE;

    news_feeds_init(st);

    memset(&opts, 0, sizeof opts);
    opts.source_bytes = 32u * 1024u;
    opts.memory_bytes = 512u * 1024u;
    tiku_html_view_init(&st->view, &opts);
    st->view.link = on_reader_link;
    st->view.link_ctx = st;
    tiku_html_view_resources(&st->view, news_img_size, news_img_draw, st);

    tiku_field_start(&st->add_field, "https://");
    tiku_field_input_init(&st->add_input);

    if (services && services->open_drawn && services->redraw) {
        st->id = services->open_drawn(services->ctx, "TikuNews",
                                      st->w, st->h, news_paint, st);
    } else if (services && services->open) {
        st->id = services->open(services->ctx, "TikuNews", st->w, st->h);
    }
    if (!st->id) {
        tiku_html_view_free(&st->view);
        free(st);
        return -1;
    }
    if (services && services->sizeable) {
        services->sizeable(services->ctx, st->id);
    }

    active_news = st;
    if (pending_feed_url[0] != '\0') {
        tiku_field_start(&st->add_field, pending_feed_url);
        pending_feed_url[0] = '\0';
        commit_add_feed(st);
    } else {
        start_feed_fetch(st, 0);
    }
    *state = st;
    return 0;
}

static void news_stop(void *state)
{
    news_state_t *st = state;
    if (!st) return;
    if (active_news == st) active_news = NULL;
    sync_text_focus(st, 0);
    cancel_xfer(st);
    clear_images(st);
    tiku_html_view_free(&st->view);
    free(st);
}

void surface_news_open_feed(const char *url)
{
    if (!url || url[0] == '\0') return;
    if (active_news != NULL) {
        if (active_news->services && active_news->services->raise_window &&
            active_news->id) {
            (void)active_news->services->raise_window(
                active_news->services->ctx, active_news->id);
        }
        tiku_field_start(&active_news->add_field, url);
        commit_add_feed(active_news);
        return;
    }
    snprintf(pending_feed_url, sizeof pending_feed_url, "%s", url);
}

int surface_news_is_loading(void)
{
    return (active_news != NULL && active_news->xfer_kind != XFER_NONE) ? 1 : 0;
}

const tiku_app_descriptor_t surface_news_app = {
    .id    = "org.tikuos.news",
    .name  = "TikuNews",
    .start = news_start,
    .stop  = news_stop,
    .event = news_event,
    .tick  = news_tick
};
