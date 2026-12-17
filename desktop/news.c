/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * news.c - TikuNews two-pane RSS/Atom magazine reader with top-bar source
 *          menus, progressive JPEG/PNG photo decoding, and editorial layout.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "news.h"
#include "browser_http.h"
#include "rss_feed.h"
#include "tiku_field.h"
#include "tiku_field_event.h"
#include "tiku_font.h"
#include "tiku_gfx.h"
#include "tiku_iconpaint.h"
#include "tiku_image.h"
#include "tiku_menu.h"
#include "tiku_msg.h"
#include "tiku_remote.h"
#include "tiku_ui.h"
#include <ctype.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>

/* Weak platform hooks so host tests link without the full kernel or shell. */
uint32_t tiku_app_http_start_stream(const char *url) __attribute__((weak));
void     tiku_app_http_poll(uint32_t req_id, tiku_app_http_status_t *out)
    __attribute__((weak));
size_t   tiku_app_http_read(uint32_t req_id, void *buf, size_t cap)
    __attribute__((weak));
void     tiku_app_http_cancel(uint32_t req_id) __attribute__((weak));
int      tiku_posix_open(const char *path, int flags, ...) __attribute__((weak));
ssize_t  tiku_posix_read(int fd, void *buf, size_t n) __attribute__((weak));
ssize_t  tiku_posix_write(int fd, const void *buf, size_t n) __attribute__((weak));
int      tiku_posix_close(int fd) __attribute__((weak));

#define NEWS_WIN_W           820
#define NEWS_WIN_H           476
#define NEWS_PAD             8
#define NEWS_ADD_H           30
#define NEWS_STATUS_H        20
#define NEWS_SB_W            16
#define NEWS_CARD_H          76
#define NEWS_THUMB_W         84
#define NEWS_THUMB_H         50
#define NEWS_POLL_US         60000
#define NEWS_DRAG_THRESH     6
#define NEWS_TAP_SLOP        14

#define NEWS_FEED_BYTES_MAX  (256u * 1024u)
#define NEWS_IMG_BYTES_MAX   (256u * 1024u)
#define NEWS_IMG_FIT_W       440
#define NEWS_IMG_FIT_H       240
#define NEWS_IMG_CACHE_MAX   12
#define NEWS_CUSTOM_MAX      6
#define NEWS_BUILTIN_COUNT   6
#define NEWS_FEEDS_MAX       (NEWS_BUILTIN_COUNT + NEWS_CUSTOM_MAX)

enum {
    CMD_REFRESH = 1,
    CMD_ADD_SOURCE,
    CMD_REMOVE_SOURCE,
    CMD_CLOSE,
    CMD_FEED_BASE = 100
};

enum {
    NBTN_NONE = -1,
    NBTN_ADD_OK = 0,
    NBTN_ADD_CANCEL
};

typedef struct {
    char label[28];
    char url[SURFACE_RSS_LINK_MAX];
    int  custom;
} news_feed_entry_t;

static const news_feed_entry_t news_builtin_feeds[NEWS_BUILTIN_COUNT] = {
    { "CNA Singapore",  "https://www.channelnewsasia.com/api/v1/rss-outbound-feed?_format=xml&category=10416", 0 },
    { "CNA Asia",       "https://www.channelnewsasia.com/api/v1/rss-outbound-feed?_format=xml&category=6511",  0 },
    { "BBC World",      "https://feeds.bbci.co.uk/news/world/rss.xml",                                         0 },
    { "BBC Technology", "https://feeds.bbci.co.uk/news/technology/rss.xml",                                    0 },
    { "The Guardian",   "https://www.theguardian.com/world/rss",                                               0 },
    { "Hacker News",    "https://news.ycombinator.com/rss",                                                    0 }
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

typedef struct {
    const tiku_app_services_t *services;
    uint32_t                   id;
    int                        w, h;

    /* Feed list (built-in + user-added sources saved in /data/ts/news_feeds). */
    news_feed_entry_t          feeds[NEWS_FEEDS_MAX];
    int                        feed_count;
    int                        active_feed;

    /* Active feed stories and per-item decoded photo cache. */
    surface_rss_feed_t         feed;
    int                        has_feed;
    int                        selected;
    news_img_state_t           img_state[SURFACE_RSS_ITEMS_MAX];
    tiku_image_t               images[SURFACE_RSS_ITEMS_MAX];
    int                        img_loaded_count;
    char                       error_msg[128];

    /* Streaming HTTP transfer state (feed XML or background photo). */
    news_xfer_kind_t           xfer_kind;
    uint32_t                   req_id;
    int                        xfer_item;
    uint8_t                   *xfer_buf;
    size_t                     xfer_len;
    size_t                     xfer_cap;
    int64_t                    last_poll_us;
    char                       status[112];

    /* Optional top Add Third-Party Source drawer (opened from top menu). */
    int                        add_open;
    int                        add_focus;
    int                        text_focus_sent;
    tiku_field_t               add_field;
    tiku_field_input_t         add_input;
    int                        press_btn;

    /* Left story list scroll and touch-drag state. */
    int                        list_scroll;
    int                        list_down;
    int                        list_dragged;
    int                        list_down_y;
    int                        list_down_scroll;
    int                        list_down_idx;
    int                        list_sb_drag;

    /* Right editorial article scroll and touch-drag state. */
    int                        doc_scroll;
    int                        doc_total_h;
    int                        doc_down;
    int                        doc_dragged;
    int                        doc_down_y;
    int                        doc_down_scroll;
    int                        doc_sb_drag;
} news_state_t;

typedef struct {
    tiku_rect_t r_add_bar;
    tiku_rect_t r_add_field;
    tiku_rect_t r_add_ok;
    tiku_rect_t r_add_cancel;
    tiku_rect_t list_well;
    tiku_rect_t list_vp;
    tiku_rect_t list_sb;
    tiku_rect_t reader_well;
    tiku_rect_t reader_vp;
    tiku_rect_t reader_sb;
    tiku_rect_t status_bar;
} news_layout_t;

static news_state_t                  *active_news;
static char                           pending_feed_url[SURFACE_RSS_LINK_MAX];
static const surface_news_http_ops_t *custom_http_ops;
static void                          *custom_http_ctx;

/*---------------------------------------------------------------------------*/
/* HTTP TRANSPORT ABSTRACTION                                                */
/*---------------------------------------------------------------------------*/

void surface_news_set_http_ops(const surface_news_http_ops_t *ops, void *ctx)
{
    custom_http_ops = ops;
    custom_http_ctx = ctx;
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
/* FONTS, GEOMETRY & PERSISTENCE                                             */
/*---------------------------------------------------------------------------*/

static const tiku_font_t *news_headline_font(void)
{
    const tiku_font_t *f = tiku_font_styled(tiku_font_at(18), TIKU_FONT_BOLD);
    return f ? f : tiku_font_bold();
}

static const tiku_font_t *news_subhead_font(void)
{
    const tiku_font_t *f = tiku_font_styled(tiku_font_at(14), TIKU_FONT_BOLD);
    return f ? f : tiku_font_bold();
}

static const tiku_font_t *news_body_font(void)
{
    const tiku_font_t *f = tiku_font_at(14);
    return f ? f : tiku_font_plain();
}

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
        while (*h != '\0' && *h != '.' && i + 1u < cap && i < 18u) {
            out[i] = (i == 0u) ? (char)toupper((unsigned char)*h) : *h;
            i++;
            h++;
        }
        if (i > 0u) {
            out[i] = '\0';
            return;
        }
    }
    snprintf(out, cap, "Custom Feed");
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
                snprintf(e->label, sizeof e->label, "%.27s", line);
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
/* TOP MENU BAR PUBLICATION (News & Sources dropdowns)                       */
/*---------------------------------------------------------------------------*/

static void menu_add_item(tiku_menu_list_t *m, const char *label, int cmd,
                          char sc, unsigned mods, int enabled, int marked)
{
    tiku_menu_entry_t *e;
    if (!m || m->nitem >= TIKU_MENUSET_ITEMS) return;
    e = &m->item[m->nitem++];
    memset(e, 0, sizeof *e);
    snprintf(e->label, sizeof e->label, "%s", label ? label : "");
    e->command = cmd;
    e->sc = sc;
    e->mods = mods;
    e->enabled = enabled ? 1u : 0u;
    e->marked = marked ? 1u : 0u;
}

static void menu_add_sep(tiku_menu_list_t *m)
{
    tiku_menu_entry_t *e;
    if (!m || m->nitem >= TIKU_MENUSET_ITEMS) return;
    e = &m->item[m->nitem++];
    memset(e, 0, sizeof *e);
    e->separator = 1u;
}

/** @brief Publish News and Sources dropdown menus to the top global menu bar. */
static void publish_menus(news_state_t *st)
{
    tiku_menuset_t *set;
    tiku_menu_list_t *m0, *m1;
    int has_custom = 0;
    int can_remove;

    if (!st->services || !st->services->menus || !st->id) return;
    set = calloc(1u, sizeof *set);
    if (!set) return;

    can_remove = (st->active_feed >= NEWS_BUILTIN_COUNT &&
                  st->active_feed < st->feed_count &&
                  st->feeds[st->active_feed].custom);

    set->nmenu = 2;

    /* Menu 0: News actions. */
    m0 = &set->menu[0];
    snprintf(m0->title, sizeof m0->title, "News");
    menu_add_item(m0, st->xfer_kind == XFER_FEED ? "Stop Loading" : "Refresh",
                  CMD_REFRESH, 'R', TIKU_MENU_MOD_CMD, 1, 0);
    menu_add_sep(m0);
    menu_add_item(m0, "Add Custom Source...",
                  CMD_ADD_SOURCE, 'N', TIKU_MENU_MOD_CMD, 1, 0);
    menu_add_item(m0, "Remove Active Source",
                  CMD_REMOVE_SOURCE, 0, 0u, can_remove, 0);
    menu_add_sep(m0);
    menu_add_item(m0, "Close", CMD_CLOSE, 'W', TIKU_MENU_MOD_CMD, 1, 0);

    /* Menu 1: Sources dropdown with built-in and custom third-party feeds. */
    m1 = &set->menu[1];
    snprintf(m1->title, sizeof m1->title, "Sources");
    for (int i = 0; i < st->feed_count; i++) {
        if (st->feeds[i].custom && !has_custom) {
            menu_add_sep(m1);
            has_custom = 1;
        }
        menu_add_item(m1, st->feeds[i].label, CMD_FEED_BASE + i,
                      0, 0u, 1, (i == st->active_feed));
    }
    menu_add_sep(m1);
    menu_add_item(m1, "Add Third-Party Source...",
                  CMD_ADD_SOURCE, 0, 0u, 1, 0);

    (void)st->services->menus(st->services->ctx, st->id, set);
    free(set);
}

/*---------------------------------------------------------------------------*/
/* LAYOUT & SCROLL HELPERS                                                   */
/*---------------------------------------------------------------------------*/

static void compute_layout(const news_state_t *st, news_layout_t *L)
{
    int w = st->w > 440 ? st->w : 440;
    int h = st->h > 260 ? st->h : 260;
    int y = NEWS_PAD;

    memset(L, 0, sizeof *L);

    if (st->add_open) {
        int cancel_w = tiku_ui_button_w("Cancel", 62);
        int ok_w = tiku_ui_button_w("Add", 52);
        int lbl_w = tiku_text_width(tiku_font_bold(), "Source URL:") + 10;
        L->r_add_bar = (tiku_rect_t){ NEWS_PAD, y, w - 2 * NEWS_PAD, NEWS_ADD_H };
        L->r_add_cancel = (tiku_rect_t){
            w - NEWS_PAD - cancel_w, y + 1, cancel_w, NEWS_ADD_H - 2
        };
        L->r_add_ok = (tiku_rect_t){
            L->r_add_cancel.x - 4 - ok_w, y + 1, ok_w, NEWS_ADD_H - 2
        };
        L->r_add_field = (tiku_rect_t){
            NEWS_PAD + lbl_w, y + 2,
            L->r_add_ok.x - 6 - (NEWS_PAD + lbl_w), NEWS_ADD_H - 4
        };
        y += NEWS_ADD_H + 6;
    }

    {
        int body_h = h - y - NEWS_STATUS_H - 4;
        int left_w = (w * 37) / 100;
        int right_x, right_w;

        if (body_h < 80) body_h = 80;
        if (left_w < 230) left_w = 230;
        if (left_w > 320) left_w = 320;
        if (left_w > w - 240) left_w = w / 2;

        L->list_well = (tiku_rect_t){ NEWS_PAD, y, left_w - NEWS_SB_W, body_h };
        L->list_vp = (tiku_rect_t){
            L->list_well.x + 2, L->list_well.y + 2,
            L->list_well.w - 4, L->list_well.h - 4
        };
        L->list_sb = (tiku_rect_t){
            L->list_well.x + L->list_well.w, y, NEWS_SB_W, body_h
        };

        right_x = L->list_sb.x + L->list_sb.w + 8;
        right_w = w - NEWS_PAD - right_x;
        if (right_w < 160) right_w = 160;

        L->reader_well = (tiku_rect_t){
            right_x, y, right_w - NEWS_SB_W, body_h
        };
        L->reader_vp = (tiku_rect_t){
            L->reader_well.x + 2, L->reader_well.y + 2,
            L->reader_well.w - 4, L->reader_well.h - 4
        };
        L->reader_sb = (tiku_rect_t){
            L->reader_well.x + L->reader_well.w, y, NEWS_SB_W, body_h
        };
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

static int doc_clamp_scroll(news_state_t *st, const news_layout_t *L)
{
    int max_s = st->doc_total_h - L->reader_vp.h;
    if (max_s < 0) max_s = 0;
    if (st->doc_scroll < 0) st->doc_scroll = 0;
    if (st->doc_scroll > max_s) st->doc_scroll = max_s;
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

/*---------------------------------------------------------------------------*/
/* TRANSFER ENGINE (STREAMING RSS/ATOM + PROGRESSIVE PHOTOS)                 */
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

static void update_idle_status(news_state_t *st)
{
    const char *title = (st->active_feed >= 0 && st->active_feed < st->feed_count)
                            ? st->feeds[st->active_feed].label
                            : "TikuNews";
    if (!st->has_feed) return;
    if (st->img_loaded_count > 0) {
        snprintf(st->status, sizeof st->status,
                 "%.44s \xC2\xB7 %d stories \xC2\xB7 %d photos",
                 title, st->feed.item_count, st->img_loaded_count);
    } else {
        snprintf(st->status, sizeof st->status,
                 "%.56s \xC2\xB7 %d stories", title, st->feed.item_count);
    }
}

static int pick_next_image_item(const news_state_t *st)
{
    int first_vis;

    if (!st->has_feed || st->img_loaded_count >= NEWS_IMG_CACHE_MAX) return -1;
    if (st->selected >= 0 && st->selected < st->feed.item_count &&
        st->img_state[st->selected] == IMG_PENDING) {
        return st->selected;
    }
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
    snprintf(st->status, sizeof st->status, "Loading photo %d of %d...",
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
    st->doc_scroll = 0;
    st->doc_total_h = 0;
    st->error_msg[0] = '\0';
    memset(&st->feed, 0, sizeof st->feed);
    url = st->feeds[feed_idx].url;

    id = news_http_start(url);
    if (id == 0u) {
        snprintf(st->error_msg, sizeof st->error_msg,
                 "Network fetch is not available. Connect to Wi-Fi in Network Settings.");
        snprintf(st->status, sizeof st->status, "Network unavailable");
        publish_menus(st);
        request_redraw(st);
        return;
    }
    st->xfer_kind = XFER_FEED;
    st->req_id = id;
    st->xfer_item = -1;
    snprintf(st->status, sizeof st->status, "Fetching %.48s...",
             st->feeds[feed_idx].label);
    publish_menus(st);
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
        snprintf(st->error_msg, sizeof st->error_msg, "%.120s", err);
        snprintf(st->status, sizeof st->status, "Error: %.80s", err);
        free(raw);
        publish_menus(st);
        request_redraw(st);
        return;
    }

    if (!surface_rss_parse((const char *)raw, raw_len, base_url, &st->feed) ||
        st->feed.item_count == 0) {
        snprintf(st->error_msg, sizeof st->error_msg,
                 "No readable RSS or Atom stories found (HTTP %u, %u bytes).",
                 (unsigned)hs->status_code, (unsigned)raw_len);
        snprintf(st->status, sizeof st->status, "No RSS/Atom stories found");
        free(raw);
        publish_menus(st);
        request_redraw(st);
        return;
    }
    free(raw);

    st->has_feed = 1;
    st->selected = 0;
    st->list_scroll = 0;
    st->doc_scroll = 0;
    st->error_msg[0] = '\0';
    for (int i = 0; i < st->feed.item_count; i++) {
        st->img_state[i] = (st->feed.items[i].image_url[0] != '\0')
                               ? IMG_PENDING : IMG_NONE;
    }
    update_idle_status(st);
    start_next_image_if_idle(st);
    publish_menus(st);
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
            snprintf(st->status, sizeof st->status, "Resolving %.48s...", lbl);
        } else if (hs.state == TIKU_APP_HTTP_CONNECT) {
            snprintf(st->status, sizeof st->status, "Connecting %.48s...", lbl);
        } else if (hs.state == TIKU_APP_HTTP_TLS) {
            snprintf(st->status, sizeof st->status, "Securing %.48s...", lbl);
        } else if (hs.state == TIKU_APP_HTTP_READING) {
            snprintf(st->status, sizeof st->status, "Downloading %.40s (%u KB)...",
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
    st->doc_scroll = 0;
    list_ensure_visible(st);
    if (st->img_state[idx] == IMG_PENDING) {
        if (st->xfer_kind == XFER_IMAGE && st->xfer_item != idx) {
            cancel_xfer(st);
        }
        start_next_image_if_idle(st);
    }
    request_redraw(st);
}

static void open_add_drawer(news_state_t *st)
{
    st->add_open = 1;
    tiku_field_start(&st->add_field, "https://");
    tiku_field_input_init(&st->add_input);
    sync_text_focus(st, 1);
    request_redraw(st);
}

static void close_add_drawer(news_state_t *st)
{
    st->add_open = 0;
    sync_text_focus(st, 0);
    request_redraw(st);
}

static void commit_add_feed(news_state_t *st)
{
    surface_browser_url_t u;
    char norm[SURFACE_RSS_LINK_MAX];
    char lbl[28];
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
                 "Custom source limit reached (remove one from News menu)");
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
/* EDITORIAL ARTICLE TYPOGRAPHY & PHOTO LAYOUT                               */
/*---------------------------------------------------------------------------*/

/** @brief Word-wrap and optionally paint @p text at (@p x, @p y); return height. */
static int flow_wrapped_text(tiku_surface_t *s, const tiku_font_t *f,
                             int x, int y, int max_w, int extra_lead,
                             const char *text, tiku_rgb_t col)
{
    const char *p = text;
    int line_h = f->height + extra_lead;
    int cur_y = y;

    if (!text || !text[0] || max_w < 24) return 0;

    while (*p != '\0') {
        char line[192];
        size_t len = 0u;
        size_t last_sp = 0u;
        const char *start = p;

        while (*p == ' ' || *p == '\t') p++;
        start = p;
        if (*p == '\0') break;

        while (*p != '\0' && *p != '\n' && len + 1u < sizeof line) {
            line[len] = *p;
            line[len + 1u] = '\0';
            if (tiku_text_width(f, line) > max_w) {
                if (last_sp > 0u) {
                    len = last_sp;
                    p = start + last_sp;
                } else if (len == 0u) {
                    len = 1u;
                    p++;
                }
                break;
            }
            if (*p == ' ') last_sp = len;
            len++;
            p++;
        }
        while (len > 0u && line[len - 1u] == ' ') len--;
        line[len] = '\0';
        if (*p == '\n') p++;

        if (s != NULL && cur_y + line_h >= s->clip.y &&
            cur_y <= s->clip.y + s->clip.h) {
            tiku_text(s, f, x, cur_y + f->ascent, line, col);
        }
        cur_y += line_h;
    }
    return cur_y - y;
}

typedef enum {
    BLK_PARA = 0,
    BLK_HEADING,
    BLK_QUOTE,
    BLK_BULLET
} art_block_kind_t;

/** @brief Decode basic residual HTML entities in a body block text buffer. */
static void decode_body_entities(const char *src, size_t len,
                                 char *out, size_t cap)
{
    size_t pos = 0u;
    int prev_ws = 1;

    for (size_t i = 0u; i < len && pos + 1u < cap; ) {
        if (src[i] == '&') {
            const char *semi = memchr(src + i + 1u, ';',
                                      (len - i - 1u < 10u) ? (len - i - 1u) : 10u);
            if (semi != NULL) {
                size_t elen = (size_t)(semi - (src + i + 1u));
                const char *rep = NULL;
                if (elen == 3u && strncasecmp(src + i + 1u, "amp", 3u) == 0) rep = "&";
                else if (elen == 2u && strncasecmp(src + i + 1u, "lt", 2u) == 0) rep = "<";
                else if (elen == 2u && strncasecmp(src + i + 1u, "gt", 2u) == 0) rep = ">";
                else if (elen == 4u && strncasecmp(src + i + 1u, "quot", 4u) == 0) rep = "\"";
                else if (elen == 4u && strncasecmp(src + i + 1u, "apos", 4u) == 0) rep = "'";
                else if (elen == 3u && strncasecmp(src + i + 1u, "#39", 3u) == 0) rep = "'";
                else if (elen == 4u && strncasecmp(src + i + 1u, "nbsp", 4u) == 0) rep = " ";
                else if (elen == 5u && (strncasecmp(src + i + 1u, "mdash", 5u) == 0 ||
                                        strncasecmp(src + i + 1u, "ndash", 5u) == 0)) rep = "-";
                else if (elen == 5u && (strncasecmp(src + i + 1u, "lsquo", 5u) == 0 ||
                                        strncasecmp(src + i + 1u, "rsquo", 5u) == 0)) rep = "'";
                else if (elen == 5u && (strncasecmp(src + i + 1u, "ldquo", 5u) == 0 ||
                                        strncasecmp(src + i + 1u, "rdquo", 5u) == 0)) rep = "\"";
                else if (elen == 6u && strncasecmp(src + i + 1u, "hellip", 6u) == 0) rep = "...";
                if (rep != NULL) {
                    for (const char *r = rep; *r && pos + 1u < cap; r++) {
                        if (*r == ' ') {
                            if (!prev_ws) { out[pos++] = ' '; prev_ws = 1; }
                        } else {
                            out[pos++] = *r;
                            prev_ws = 0;
                        }
                    }
                    i = (size_t)(semi - src) + 1u;
                    continue;
                }
            }
        }
        {
            unsigned char c = (unsigned char)src[i++];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                if (!prev_ws) { out[pos++] = ' '; prev_ws = 1; }
            } else if (c >= 0x20u) {
                out[pos++] = (char)c;
                prev_ws = 0;
            }
        }
    }
    while (pos > 0u && out[pos - 1u] == ' ') pos--;
    out[pos] = '\0';
}

static int flush_article_block(tiku_surface_t *s, art_block_kind_t kind,
                               const char *raw, size_t raw_len,
                               int x, int y, int col_w, tiku_rgb_t quiet)
{
    char text[1024];
    int h;

    decode_body_entities(raw, raw_len, text, sizeof text);
    if (text[0] == '\0') return y;

    if (kind == BLK_HEADING) {
        const tiku_font_t *hf = news_subhead_font();
        y += 6;
        h = flow_wrapped_text(s, hf, x, y, col_w, 4, text, TIKU_C_TEXT);
        return y + h + 8;
    }
    if (kind == BLK_QUOTE) {
        const tiku_font_t *bf = news_body_font();
        int qx = x + 16;
        int qw = col_w > 24 ? col_w - 20 : col_w;
        h = flow_wrapped_text(s, bf, qx, y + 2, qw, 5, text, quiet);
        if (s != NULL && h > 0) {
            tiku_fill(s, (tiku_rect_t){ x + 4, y + 2, 3, h - 2 }, TIKU_C_SELECT);
        }
        return y + h + 12;
    }
    if (kind == BLK_BULLET) {
        const tiku_font_t *bf = news_body_font();
        int bx = x + 16;
        int bw = col_w > 24 ? col_w - 18 : col_w;
        if (s != NULL && y + bf->height >= s->clip.y &&
            y <= s->clip.y + s->clip.h) {
            tiku_fill_circle(s, x + 7, y + bf->ascent - 4, 2, TIKU_C_SELECT);
        }
        h = flow_wrapped_text(s, bf, bx, y, bw, 5, text, TIKU_C_TEXT);
        return y + h + 8;
    }
    /* Standard editorial paragraph. */
    h = flow_wrapped_text(s, news_body_font(), x, y, col_w, 5, text, TIKU_C_TEXT);
    return y + h + 12;
}

static int tag_eq_ci(const char *s, size_t n, const char *lit)
{
    size_t i = 0u;
    while (i < n && lit[i] != '\0') {
        if (tolower((unsigned char)s[i]) != tolower((unsigned char)lit[i])) {
            return 0;
        }
        i++;
    }
    return (i == n && lit[i] == '\0') ? 1 : 0;
}

/** @brief Layout and optionally paint the full editorial article; return total height. */
static int layout_article(const news_state_t *st, tiku_surface_t *s,
                          tiku_rect_t vp, int scroll_y)
{
    const tiku_font_t *sf = tiku_font_small();
    const tiku_font_t *bold = tiku_font_bold();
    const tiku_font_t *hf = news_headline_font();
    tiku_rgb_t border = tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_2);
    tiku_rgb_t quiet = tiku_dim(TIKU_C_TEXT, TIKU_C_DOC);
    tiku_rgb_t subtle_rule = tiku_rgb_mix(TIKU_C_DOC, border, 110u);
    int pad_x = 22;
    int col_x = vp.x + pad_x;
    int col_w = vp.w - 2 * pad_x;
    int y0 = vp.y + 18 - scroll_y;
    int y = y0;

    if (col_w < 100) { col_x = vp.x + 10; col_w = vp.w - 20; }

    /* Loading or error state. */
    if (!st->has_feed || st->feed.item_count == 0 ||
        st->selected < 0 || st->selected >= st->feed.item_count) {
        const char *hdr = st->error_msg[0]
                              ? "Unable to Load Source"
                              : (st->xfer_kind == XFER_FEED ? "Loading Stories..."
                                                            : "TikuNews");
        const char *msg = st->error_msg[0]
                              ? st->error_msg
                              : "Use the Sources menu above to switch news feeds "
                                "or add a third-party RSS/Atom source.";
        y += flow_wrapped_text(s, hf, col_x, y, col_w, 4, hdr, TIKU_C_TEXT) + 10;
        y += flow_wrapped_text(s, news_body_font(), col_x, y, col_w, 5, msg, quiet);
        return (y - y0) + 32;
    }

    const surface_rss_item_t *it = &st->feed.items[st->selected];
    const char *src_name = (st->active_feed >= 0 && st->active_feed < st->feed_count)
                               ? st->feeds[st->active_feed].label
                               : (st->feed.title[0] ? st->feed.title : "News");

    /* 1. Editorial kicker pill (source name) + published date / author byline. */
    {
        int pill_w = tiku_text_width(sf, src_name) + 16;
        int pill_h = sf->height + 6;
        tiku_rgb_t pill_bg = tiku_rgb_mix(TIKU_C_DOC, TIKU_C_SELECT, 44u);
        int dark = tiku_theme_is_dark();
        tiku_rgb_t pill_fg = dark ? tiku_rgb_mix(TIKU_C_SELECT, 0xffffff, 130u)
                                  : TIKU_C_SELECT;
        char meta[112] = "";

        if (s != NULL) {
            tiku_rect_t pill = { col_x, y, pill_w, pill_h };
            tiku_fill_round(s, pill, 4, TIKU_CORNER_ALL, pill_bg);
            tiku_text_centered(s, sf, pill, src_name, pill_fg);
        }
        if (it->published[0] && it->author[0]) {
            snprintf(meta, sizeof meta, "%s  \xC2\xB7  %s",
                     it->published, it->author);
        } else if (it->published[0]) {
            snprintf(meta, sizeof meta, "%s", it->published);
        } else if (it->author[0]) {
            snprintf(meta, sizeof meta, "%s", it->author);
        }
        if (meta[0] != '\0') {
            int mx = col_x + pill_w + 10;
            int mw = col_x + col_w - mx;
            if (mw >= tiku_text_width(sf, meta)) {
                if (s != NULL) {
                    tiku_text(s, sf, mx, y + (pill_h - sf->height) / 2 + sf->ascent,
                              meta, quiet);
                }
                y += pill_h + 10;
            } else {
                y += pill_h + 6;
                y += flow_wrapped_text(s, sf, col_x, y, col_w, 2, meta, quiet) + 8;
            }
        } else {
            y += pill_h + 10;
        }
    }

    /* 2. Large 18px Bold Editorial Headline. */
    y += flow_wrapped_text(s, hf, col_x, y, col_w, 5, it->title, TIKU_C_TEXT);
    y += 10;

    /* 3. Editorial accent rule. */
    if (s != NULL && y >= s->clip.y - 4 && y <= s->clip.y + s->clip.h + 4) {
        tiku_hline(s, col_x, y + 1, col_w, subtle_rule);
        tiku_fill(s, (tiku_rect_t){ col_x, y, 44, 2 }, TIKU_C_SELECT);
    }
    y += 14;

    /* 4. Full-width centered hero photo (or clean loading card). */
    if (st->img_state[st->selected] == IMG_READY &&
        st->images[st->selected].px != NULL) {
        const tiku_image_t *im = &st->images[st->selected];
        int max_w = col_w > NEWS_IMG_FIT_W ? NEWS_IMG_FIT_W : col_w;
        int max_h = 225;
        int dw, dh;
        /* Allow gentle upscale (up to 2x) so compact 240px news thumbnails fill
         * the editorial column cleanly without turning into postage stamps. */
        int target_w = im->w * 2;
        if (target_w > max_w) target_w = max_w;
        if (target_w < im->w) target_w = im->w;
        tiku_image_fit_size(im->w, im->h, target_w, max_h, &dw, &dh);
        int px = col_x + (col_w - dw) / 2;
        tiku_rect_t frame = { px - 2, y, dw + 4, dh + 4 };
        tiku_rect_t dst = { px, y + 2, dw, dh };
        if (s != NULL && frame.y + frame.h >= s->clip.y &&
            frame.y <= s->clip.y + s->clip.h) {
            tiku_fill_round(s, frame, 4, TIKU_CORNER_ALL,
                            tiku_rgb_mix(TIKU_C_DOC, TIKU_C_PANEL, 120u));
            tiku_paint_image(s, im, dst, clip_isect(s->clip, dst));
            tiku_frame(s, frame, border);
        }
        y += frame.h + 16;
    } else if (st->img_state[st->selected] == IMG_LOADING ||
               st->img_state[st->selected] == IMG_PENDING) {
        tiku_rect_t ph = { col_x, y, col_w, 132 };
        if (s != NULL && ph.y + ph.h >= s->clip.y &&
            ph.y <= s->clip.y + s->clip.h) {
            tiku_rgb_t bg = tiku_rgb_mix(TIKU_C_DOC, TIKU_C_PANEL, 110u);
            tiku_fill_round(s, ph, 5, TIKU_CORNER_ALL, bg);
            tiku_frame_round(s, ph, 5, TIKU_CORNER_ALL, subtle_rule);
            tiku_text_centered(s, sf, ph, "Loading photo...", quiet);
        }
        y += ph.h + 16;
    }

    /* 5. Clean editorial body paragraphs parsed from body_html (or summary). */
    {
        const char *src = it->body_html[0] ? it->body_html : it->summary;
        if (!src || !src[0]) {
            y += flow_wrapped_text(s, news_body_font(), col_x, y, col_w, 5,
                                   "No article text provided in this feed.",
                                   quiet);
        } else {
            const char *p = src;
            char acc[1024];
            size_t acc_len = 0u;
            art_block_kind_t cur_kind = BLK_PARA;
            int in_quote = 0;

            while (*p != '\0') {
                if (*p == '<') {
                    const char *gt = strchr(p + 1, '>');
                    const char *ts = p + 1;
                    const char *te;
                    int closing = 0;
                    size_t tlen;

                    if (!gt) break;
                    while (ts < gt && isspace((unsigned char)*ts)) ts++;
                    if (ts < gt && *ts == '/') { closing = 1; ts++; }
                    te = ts;
                    while (te < gt && !isspace((unsigned char)*te) && *te != '/') te++;
                    tlen = (size_t)(te - ts);

                    if (tag_eq_ci(ts, tlen, "p") || tag_eq_ci(ts, tlen, "br") ||
                        tag_eq_ci(ts, tlen, "div") || tag_eq_ci(ts, tlen, "hr")) {
                        if (acc_len > 0u) {
                            y = flush_article_block(s, cur_kind, acc, acc_len,
                                                    col_x, y, col_w, quiet);
                            acc_len = 0u;
                        }
                        cur_kind = in_quote ? BLK_QUOTE : BLK_PARA;
                    } else if (tag_eq_ci(ts, tlen, "h2") ||
                               tag_eq_ci(ts, tlen, "h3") ||
                               tag_eq_ci(ts, tlen, "h4")) {
                        if (acc_len > 0u) {
                            y = flush_article_block(s, cur_kind, acc, acc_len,
                                                    col_x, y, col_w, quiet);
                            acc_len = 0u;
                        }
                        cur_kind = closing ? (in_quote ? BLK_QUOTE : BLK_PARA)
                                           : BLK_HEADING;
                    } else if (tag_eq_ci(ts, tlen, "blockquote")) {
                        if (acc_len > 0u) {
                            y = flush_article_block(s, cur_kind, acc, acc_len,
                                                    col_x, y, col_w, quiet);
                            acc_len = 0u;
                        }
                        in_quote = !closing;
                        cur_kind = in_quote ? BLK_QUOTE : BLK_PARA;
                    } else if (tag_eq_ci(ts, tlen, "li")) {
                        if (acc_len > 0u) {
                            y = flush_article_block(s, cur_kind, acc, acc_len,
                                                    col_x, y, col_w, quiet);
                            acc_len = 0u;
                        }
                        cur_kind = closing ? (in_quote ? BLK_QUOTE : BLK_PARA)
                                           : BLK_BULLET;
                    }
                    p = gt + 1;
                    continue;
                }
                if (acc_len + 1u < sizeof acc) {
                    acc[acc_len++] = *p;
                }
                p++;
            }
            if (acc_len > 0u) {
                y = flush_article_block(s, cur_kind, acc, acc_len,
                                        col_x, y, col_w, quiet);
            }
        }
    }

    (void)bold;
    return (y - y0) + 28;
}

/*---------------------------------------------------------------------------*/
/* LEFT STORY LIST & WINDOW PAINTING                                         */
/*---------------------------------------------------------------------------*/

static void draw_wrapped_2lines(tiku_surface_t *s, const tiku_font_t *f,
                                int x, int y, int max_w,
                                const char *text, tiku_rgb_t col)
{
    char line1[96], line2[96];
    const char *p = text;
    size_t len1 = 0u, last_sp = 0u;

    if (!text || !text[0] || max_w < 16) return;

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
    tiku_text(s, f, x, y + f->height + 2 + f->ascent, line2, col);
}

static void draw_thumb_placeholder(tiku_surface_t *s, tiku_rect_t box,
                                   int loading, tiku_rgb_t border)
{
    tiku_rgb_t bg = tiku_rgb_mix(TIKU_C_DOC, TIKU_C_PANEL, 130u);
    tiku_rgb_t fg = tiku_dim(TIKU_C_TEXT, bg);
    tiku_fill(s, box, bg);
    tiku_frame(s, box, border);
    if (loading) {
        tiku_text_centered(s, tiku_font_small(), box, "...", fg);
    } else {
        int lx = box.x + 12;
        int ly = box.y + 14;
        int lw = box.w - 24;
        tiku_fill(s, (tiku_rect_t){ lx, ly, lw, 6 }, tiku_rgb_mix(bg, fg, 100u));
        tiku_hline(s, lx, ly + 13, lw, fg);
        tiku_hline(s, lx, ly + 19, lw - 8, fg);
        tiku_hline(s, lx, ly + 25, lw - 4, fg);
    }
}

static void paint_story_list(const news_state_t *st, tiku_surface_t *s,
                             const news_layout_t *L)
{
    const tiku_font_t *bold = tiku_font_bold();
    const tiku_font_t *sf = tiku_font_small();
    tiku_rgb_t border = tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_2);
    tiku_rgb_t sep = tiku_rgb_mix(TIKU_C_DOC, border, 100u);
    tiku_rgb_t quiet = tiku_dim(TIKU_C_TEXT, TIKU_C_DOC);
    tiku_rgb_t sel_bg = tiku_rgb_mix(TIKU_C_DOC, TIKU_C_SELECT, 40u);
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
        int tx = card.x + 10;

        if (is_sel) {
            tiku_fill(s, card, sel_bg);
            tiku_fill(s, (tiku_rect_t){ card.x, card.y + 3, 3, card.h - 6 },
                      TIKU_C_SELECT);
        }

        if (has_thumb) {
            tiku_rect_t tb = { card.x + 9, card.y + 13,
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
            tx = tb.x + tb.w + 9;
        }

        {
            int tw = card.x + card.w - 10 - tx;
            draw_wrapped_2lines(s, bold, tx, card.y + 10, tw,
                                st->feed.items[i].title, TIKU_C_TEXT);
            if (st->feed.items[i].published[0] != '\0') {
                tiku_text(s, sf, tx, card.y + card.h - 11,
                          st->feed.items[i].published, quiet);
            } else if (st->feed.items[i].author[0] != '\0') {
                tiku_text(s, sf, tx, card.y + card.h - 11,
                          st->feed.items[i].author, quiet);
            }
        }
        tiku_hline(s, card.x + 8, card.y + card.h - 1, card.w - 16, sep);
    }

    tiku_clip_set(s, saved);
}

static void news_paint(void *state, uint32_t id, tiku_surface_t *s)
{
    news_state_t *st = state;
    news_layout_t L;
    tiku_rect_t full, saved;
    tiku_rgb_t border = tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_2);
    tiku_rgb_t quiet = tiku_dim(TIKU_C_TEXT, TIKU_C_PANEL);
    const tiku_font_t *sf = tiku_font_small();
    int total_list, max_list, doc_max;

    (void)id;
    st->w = s->w;
    st->h = s->h;
    full = (tiku_rect_t){ 0, 0, s->w, s->h };
    compute_layout(st, &L);
    max_list = list_clamp_scroll(st, &L);

    tiku_ui_panel(s, full);

    /* Optional Add Third-Party Source drawer (shown only when opened from menu). */
    if (st->add_open) {
        const tiku_font_t *bf = tiku_font_bold();
        tiku_text(s, bf, L.r_add_bar.x + 2,
                  L.r_add_bar.y + (L.r_add_bar.h - bf->height) / 2 + bf->ascent,
                  "Source URL:", TIKU_C_TEXT);
        tiku_ui_textfield_field(s, L.r_add_field, &st->add_field, &st->add_input,
                                st->add_focus ? TIKU_S_FOCUS : TIKU_S_NORMAL);
        tiku_ui_button(s, L.r_add_ok, "Add",
                       (st->add_focus ? TIKU_S_DEFAULT : TIKU_S_NORMAL) |
                       (st->press_btn == NBTN_ADD_OK ? TIKU_S_PRESSED : 0u));
        tiku_ui_button(s, L.r_add_cancel, "Cancel",
                       st->press_btn == NBTN_ADD_CANCEL ? TIKU_S_PRESSED
                                                        : TIKU_S_NORMAL);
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

    /* Right editorial article pane: measure once, clamp scroll, then paint. */
    st->doc_total_h = layout_article(st, NULL, L.reader_vp, 0);
    doc_max = doc_clamp_scroll(st, &L);

    tiku_ui_sunken(s, L.reader_well, TIKU_C_DOC);
    saved = s->clip;
    tiku_clip_set(s, clip_isect(saved, L.reader_vp));
    (void)layout_article(st, s, L.reader_vp, st->doc_scroll);
    tiku_clip_set(s, saved);

    {
        unsigned pos = (doc_max > 0)
                           ? (unsigned)((st->doc_scroll * 1000) / doc_max)
                           : 0u;
        unsigned frac = (st->doc_total_h > L.reader_vp.h && st->doc_total_h > 0)
                            ? (unsigned)((L.reader_vp.h * 1000) / st->doc_total_h)
                            : 1000u;
        tiku_ui_scrollbar(s, L.reader_sb, pos, frac, 0);
    }

    /* Subtle bottom status strip. */
    tiku_hline(s, 0, L.status_bar.y, s->w, border);
    tiku_text(s, sf, NEWS_PAD,
              L.status_bar.y + (L.status_bar.h - sf->height) / 2 + sf->ascent,
              st->status, quiet);
    if (st->has_feed && st->feed.item_count > 0) {
        char right_s[32];
        int rw;
        snprintf(right_s, sizeof right_s, "Story %d of %d",
                 st->selected + 1, st->feed.item_count);
        rw = tiku_text_width(sf, right_s);
        tiku_text(s, sf, s->w - NEWS_PAD - rw,
                  L.status_bar.y + (L.status_bar.h - sf->height) / 2 + sf->ascent,
                  right_s, quiet);
    }
}

/*---------------------------------------------------------------------------*/
/* MENU COMMANDS, INPUT & LIFECYCLE                                          */
/*---------------------------------------------------------------------------*/

static int news_pick(void *state, uint32_t window, int command)
{
    news_state_t *st = state;

    (void)window;
    if (command == CMD_CLOSE) return 1;
    if (command == CMD_REFRESH) {
        if (st->xfer_kind == XFER_FEED) {
            cancel_xfer(st);
            snprintf(st->status, sizeof st->status, "Stopped");
            publish_menus(st);
            request_redraw(st);
        } else {
            start_feed_fetch(st, st->active_feed);
        }
        return 0;
    }
    if (command == CMD_ADD_SOURCE) {
        open_add_drawer(st);
        return 0;
    }
    if (command == CMD_REMOVE_SOURCE) {
        delete_active_custom_feed(st);
        return 0;
    }
    if (command >= CMD_FEED_BASE && command < CMD_FEED_BASE + st->feed_count) {
        start_feed_fetch(st, command - CMD_FEED_BASE);
        return 0;
    }
    return 0;
}

static int hit_drawer_btn(const news_layout_t *L, int x, int y)
{
    if (L->r_add_ok.w > 0 && pt_in(L->r_add_ok, x, y)) return NBTN_ADD_OK;
    if (L->r_add_cancel.w > 0 && pt_in(L->r_add_cancel, x, y)) {
        return NBTN_ADD_CANCEL;
    }
    return NBTN_NONE;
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

    /* Add-source drawer text field & buttons. */
    if (st->add_open && st->add_focus &&
        (ev->type == TIKU_EVENT_KEY_DOWN || ev->type == TIKU_EVENT_TEXT_INPUT)) {
        if (ev->type == TIKU_EVENT_KEY_DOWN && ev->key == TIKU_KEY_RETURN) {
            commit_add_feed(st);
            return 0;
        }
        if (ev->type == TIKU_EVENT_KEY_DOWN && ev->key == TIKU_KEY_ESCAPE) {
            close_add_drawer(st);
            return 0;
        }
        if (tiku_field_event(&st->add_field, &st->add_input,
                             ev, L.r_add_field, 1) == TIKU_FIELD_HANDLED) {
            request_redraw(st);
            return 0;
        }
    }

    if (st->add_open && ev->type == TIKU_EVENT_POINTER_DOWN && ev->button == 1) {
        int b = hit_drawer_btn(&L, ev->x, ev->y);
        if (b != NBTN_NONE) {
            st->press_btn = b;
            request_redraw(st);
            return 0;
        }
        if (pt_in(L.r_add_field, ev->x, ev->y)) {
            sync_text_focus(st, 1);
            request_redraw(st);
            return 0;
        }
    }
    if (ev->type == TIKU_EVENT_POINTER_UP && st->press_btn != NBTN_NONE) {
        int b = st->press_btn;
        st->press_btn = NBTN_NONE;
        if (st->add_open && hit_drawer_btn(&L, ev->x, ev->y) == b) {
            if (b == NBTN_ADD_OK) commit_add_feed(st);
            else if (b == NBTN_ADD_CANCEL) close_add_drawer(st);
        } else {
            request_redraw(st);
        }
        return 0;
    }

    /* Left list scrollbar drag. */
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

    /* Right article scrollbar drag. */
    if (ev->type == TIKU_EVENT_POINTER_DOWN && ev->button == 1 &&
        pt_in(L.reader_sb, ev->x, ev->y)) {
        int max_s = doc_clamp_scroll(st, &L);
        if (max_s > 0 && L.reader_sb.h > 36) {
            int track = L.reader_sb.h - 36;
            int rel = ev->y - (L.reader_sb.y + 18);
            if (rel < 0) rel = 0;
            if (rel > track) rel = track;
            st->doc_scroll = (rel * max_s) / track;
            st->doc_sb_drag = 1;
            request_redraw(st);
        }
        return 0;
    }
    if (ev->type == TIKU_EVENT_POINTER_MOVE && st->doc_sb_drag) {
        int max_s = doc_clamp_scroll(st, &L);
        if (max_s > 0 && L.reader_sb.h > 36) {
            int track = L.reader_sb.h - 36;
            int rel = ev->y - (L.reader_sb.y + 18);
            if (rel < 0) rel = 0;
            if (rel > track) rel = track;
            st->doc_scroll = (rel * max_s) / track;
            request_redraw(st);
        }
        return 0;
    }
    if (ev->type == TIKU_EVENT_POINTER_UP && st->doc_sb_drag) {
        st->doc_sb_drag = 0;
        return 0;
    }

    /* Wheel scroll over either pane. */
    if (ev->type == TIKU_EVENT_WHEEL) {
        if (pt_in(L.list_well, ev->x, ev->y)) {
            st->list_scroll -= ev->dy * 36;
            (void)list_clamp_scroll(st, &L);
            request_redraw(st);
            return 0;
        }
        if (pt_in(L.reader_well, ev->x, ev->y)) {
            st->doc_scroll -= ev->dy * 36;
            (void)doc_clamp_scroll(st, &L);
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

    /* Right article pane touch drag scrolling. */
    if (ev->type == TIKU_EVENT_POINTER_DOWN && ev->button == 1 &&
        pt_in(L.reader_vp, ev->x, ev->y)) {
        sync_text_focus(st, 0);
        st->doc_down = 1;
        st->doc_dragged = 0;
        st->doc_down_y = ev->y;
        st->doc_down_scroll = st->doc_scroll;
        return 0;
    }
    if (ev->type == TIKU_EVENT_POINTER_MOVE && st->doc_down) {
        int dy = ev->y - st->doc_down_y;
        if (dy < -NEWS_DRAG_THRESH || dy > NEWS_DRAG_THRESH) {
            st->doc_dragged = 1;
        }
        if (st->doc_dragged) {
            st->doc_scroll = st->doc_down_scroll - dy;
            (void)doc_clamp_scroll(st, &L);
            request_redraw(st);
        }
        return 0;
    }
    if (ev->type == TIKU_EVENT_POINTER_UP && st->doc_down) {
        st->doc_down = 0;
        st->doc_dragged = 0;
        return 0;
    }

    /* Keyboard story and article navigation. */
    if (!st->add_focus && ev->type == TIKU_EVENT_KEY_DOWN) {
        if (ev->key == TIKU_KEY_DOWN && st->selected + 1 < st->feed.item_count) {
            select_story(st, st->selected + 1);
            return 0;
        }
        if (ev->key == TIKU_KEY_UP && st->selected > 0) {
            select_story(st, st->selected - 1);
            return 0;
        }
        if (ev->key == TIKU_KEY_PAGE_DOWN) {
            st->doc_scroll += L.reader_vp.h - 40;
            (void)doc_clamp_scroll(st, &L);
            request_redraw(st);
            return 0;
        }
        if (ev->key == TIKU_KEY_PAGE_UP) {
            st->doc_scroll -= L.reader_vp.h - 40;
            (void)doc_clamp_scroll(st, &L);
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

static int news_start(void **state, const tiku_app_services_t *services)
{
    news_state_t *st = calloc(1u, sizeof *st);

    if (!st) return -1;
    st->services = services;
    st->w = NEWS_WIN_W;
    st->h = NEWS_WIN_H;
    st->press_btn = NBTN_NONE;
    st->xfer_item = -1;

    news_feeds_init(st);
    tiku_field_start(&st->add_field, "https://");
    tiku_field_input_init(&st->add_input);

    if (services && services->open_drawn && services->redraw) {
        st->id = services->open_drawn(services->ctx, "TikuNews",
                                      st->w, st->h, news_paint, st);
    } else if (services && services->open) {
        st->id = services->open(services->ctx, "TikuNews", st->w, st->h);
    }
    if (!st->id) {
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
    .pick  = news_pick,
    .tick  = news_tick
};
