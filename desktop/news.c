/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * news.c - News feed and article views
 *
 * Parses RSS and Atom feeds and decodes photos on workers. The two panes
 * retain layout information between paints.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "news.h"
#include "ui_vfs.h"
#if defined(TIKU_SURFACE_TIKUOS) && TIKU_SURFACE_TIKUOS
#include "bridge.h"
#endif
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
#include "tiku_work.h"
#include <ctype.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>

/*---------------------------------------------------------------------------*/
/* EXTERNAL DECLARATIONS                                                     */
/*---------------------------------------------------------------------------*/

/* The host tests supply the platform calls they exercise. */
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
int      tiku_trk_builtin_shell_embed_damage(const char *descriptor_id,
                                             uint32_t win_id,
                                             tiku_rect_t rect) __attribute__((weak));
void     surface_news_widget_on_feed_updated(const char *feed_url,
                                             const surface_rss_feed_t *feed)
    __attribute__((weak));

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

#define NEWS_WIN_W              820
#define NEWS_WIN_H              476
#define NEWS_PAD                8
#define NEWS_ADD_H              30
#define NEWS_STATUS_H           20
#define NEWS_SB_W               16
#define NEWS_CARD_H             76
#define NEWS_THUMB_W            84
#define NEWS_THUMB_H            50
#define NEWS_ART_TOP            18
#define NEWS_POLL_US            30000
#define NEWS_IDLE_POLL_US       120000
#define NEWS_IMG_PACE_US        250000
#define NEWS_INTERACT_QUIET_US  500000
#define NEWS_DRAG_THRESH        6
#define NEWS_TAP_SLOP           14

#define NEWS_BODY_MAX           (256u * 1024u)
#define NEWS_IMG_FIT_W          440
#define NEWS_IMG_FIT_H          225
#define NEWS_IMG_CACHE_MAX      12
#define NEWS_CUSTOM_MAX         SURFACE_NEWS_CUSTOM_MAX
#define NEWS_BUILTIN_COUNT      SURFACE_NEWS_BUILTIN_COUNT
#define NEWS_FEEDS_MAX          SURFACE_NEWS_FEEDS_MAX
#define NEWS_ART_QUOTES_MAX     32
#define NEWS_WORK_PARSE_KEY     "news-parse"
#define NEWS_WORK_IMG_KEY       "news-img"

/*---------------------------------------------------------------------------*/
/* PRIVATE TYPES                                                             */
/*---------------------------------------------------------------------------*/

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

typedef surface_news_feed_entry_t news_feed_entry_t;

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
    IMG_DECODING,
    IMG_READY,
    IMG_FAILED
} news_img_state_t;

typedef enum {
    ART_FONT_SMALL = 0,
    ART_FONT_BODY,
    ART_FONT_SUBHEAD,
    ART_FONT_HEADLINE
} news_art_font_t;

typedef enum {
    ART_COL_TEXT = 0,
    ART_COL_QUIET
} news_art_col_t;

typedef struct {
    int16_t  x_off;
    int16_t  y;
    int16_t  line_h;
    uint8_t  font_id;
    uint8_t  col_id;
    uint8_t  has_bullet;
    char     text[192];
} news_art_line_t;

typedef struct {
    int16_t  y;
    int16_t  h;
} news_art_quote_bar_t;

typedef struct {
    int                  valid;
    uint32_t             feed_gen;   /**< Feed revision for this data */
    int                  item_idx;
    int                  vp_w;       /**< Width in pixels at the last layout */
    int                  has_feed;
    int                  is_loading;
    news_img_state_t     img_state;
    int                  font_h;
    uint32_t             err_hash;
    int                  col_x_off;
    int                  col_w;
    int                  total_h;
    int                  has_story;
    int                  pill_w;
    int                  pill_h;
    char                 pill_text[32];
    int                  meta_inline;
    int                  meta_x_off;
    int                  meta_y;
    char                 meta_text[112];
    int                  rule_y;
    int                  hero_kind;   /**< 0=none, 1=image, 2=loading placeholder */
    int                  hero_x_off;
    int                  hero_y;
    int                  hero_w;
    int                  hero_h;
    news_art_line_t     *lines;
    int                  line_count;
    int                  line_cap;   /**< Allocated slots in lines */
    news_art_quote_bar_t quote_bars[NEWS_ART_QUOTES_MAX];
    int                  quote_bar_count;
} news_art_cache_t;

typedef struct {
    int      valid;
    uint32_t feed_gen;   /**< Feed revision for this data */
    int      vp_w;       /**< Width in pixels at the last layout */
    int      font_h;
    char     l1[SURFACE_RSS_ITEMS_MAX][96];
    char     l2[SURFACE_RSS_ITEMS_MAX][96];
} news_list_cache_t;

typedef struct {
    const tiku_app_services_t *services;
    uint32_t                   id;
    uint32_t                   session_gen;   /**< Reader session identifier */
    uint32_t                   feed_gen;   /**< Feed revision for this data */
    int                        w, h;

    /* Feed list (built-in + user-added sources saved in /data/ts/news_feeds). */
    news_feed_entry_t          feeds[NEWS_FEEDS_MAX];
    int                        feed_count;
    int                        active_feed;

    /* Active feed stories and per-item pre-scaled opaque RGB photo cache. */
    surface_rss_feed_t        *feed;
    int                        selected;
    news_img_state_t           img_state[SURFACE_RSS_ITEMS_MAX];
    tiku_image_t               images[SURFACE_RSS_ITEMS_MAX];
    tiku_image_t               thumbs[SURFACE_RSS_ITEMS_MAX];
    int                        img_loaded_count;
    char                       error_msg[128];

    /* Streaming HTTP transfer and worker-thread job state. */
    news_xfer_kind_t           xfer_kind;
    uint32_t                   req_id;
    int                        xfer_item;   /**< Story index for an image transfer */
    surface_news_body_t        body;
    int                        parse_pending;
    int                        decode_pending;
    int64_t                    last_now_us;
    int64_t                    last_poll_us;
    int64_t                    next_img_allowed_us;
    int64_t                    interact_until_us;   /**< Deadline for limiting work during a gesture */
    int                        interact_dirty;   /**< Redraw pending after user interaction */
    char                       status[112];

    /* Wrapped headlines and article lines retained across scroll events. */
    news_list_cache_t          list_cache;
    news_art_cache_t           art;

    /* Source entry field opened from the menu. */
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
    int                        list_down_scroll;   /**< List offset at the start of a drag */
    int                        list_down_idx;
    int                        list_sb_drag;

    /* Article scroll position and drag origin. */
    int                        doc_scroll;
    int                        doc_total_h;
    int                        doc_down;
    int                        doc_dragged;
    int                        doc_down_y;
    int                        doc_down_scroll;   /**< Article offset at the start of a drag */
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

typedef struct {
    news_state_t       *owner;
    uint32_t            session_gen;   /**< Reader session identifier */
    uint32_t            feed_gen;   /**< Feed revision for this data */
    uint8_t            *raw;
    size_t              raw_len;
    uint16_t            status_code;
    char                base_url[SURFACE_RSS_LINK_MAX];
    surface_rss_feed_t *out_feed;
    int                 ok;
} news_parse_job_t;

typedef struct {
    news_state_t *owner;
    uint32_t      session_gen;   /**< Reader session identifier */
    uint32_t      feed_gen;      /**< Feed revision for this data */
    int           item_idx;
    int           hero_max_w;
    int           hero_max_h;
    tiku_rgb_t    bg_rgb;
    uint8_t      *raw;
    size_t        raw_len;
    tiku_image_t  hero;
    tiku_image_t  thumb;
    int           ok;
} news_img_job_t;

static news_state_t                  *active_news;
static uint32_t                       next_session_gen;
static char                           pending_feed_url[SURFACE_RSS_LINK_MAX];
static char                           pending_story_title[SURFACE_RSS_TITLE_MAX];
static const surface_news_http_ops_t *custom_http_ops;
static void                          *custom_http_ctx;

/*---------------------------------------------------------------------------*/
/* HTTP REQUESTS                                                             */
/*---------------------------------------------------------------------------*/

void surface_news_set_http_ops(const surface_news_http_ops_t *ops, void *ctx)
{
    custom_http_ops = ops;
    custom_http_ctx = ctx;
}

void surface_news_get_http_ops(const surface_news_http_ops_t **ops_out,
                               void **ctx_out)
{
    if (ops_out) *ops_out = custom_http_ops;
    if (ctx_out) *ctx_out = custom_http_ctx;
}

/** @brief Start a streamed download and return its request identifier. */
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

/** @brief Obtain the current status and available body size of a request. */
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

/** @brief Drain at most cap bytes from the response body. */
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

/** @brief Release the active request through the selected HTTP service. */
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
/* FONTS, TEXT, GEOMETRY AND STORAGE                                         */
/*---------------------------------------------------------------------------*/

/** @brief Select the face for the article headline. */
static const tiku_font_t *news_headline_font(void)
{
    const tiku_font_t *f = tiku_font_styled(tiku_font_at(18), TIKU_FONT_BOLD);
    return f ? f : tiku_font_bold();
}

/** @brief Choose the face for section headings in the article. */
static const tiku_font_t *news_subhead_font(void)
{
    const tiku_font_t *f = tiku_font_styled(tiku_font_at(14), TIKU_FONT_BOLD);
    return f ? f : tiku_font_bold();
}

/** @brief Choose the face for article paragraphs. */
static const tiku_font_t *news_body_font(void)
{
    const tiku_font_t *f = tiku_font_at(14);
    return f ? f : tiku_font_plain();
}

/** @brief Resolve a cached font identifier when painting a line. */
static const tiku_font_t *art_font_for(uint8_t id)
{
    switch ((news_art_font_t)id) {
    case ART_FONT_SMALL:    return tiku_font_small();
    case ART_FONT_SUBHEAD:  return news_subhead_font();
    case ART_FONT_HEADLINE: return news_headline_font();
    default:                return news_body_font();
    }
}

/** @brief Decode one UTF-8 code point and advance @p text past it. */
static unsigned news_utf8_next(const char **text)
{
    const unsigned char *p = (const unsigned char *)*text;
    unsigned cp = *p;
    int extra;

    if (cp < 0x80u) {
        extra = 0;
    } else if ((cp & 0xE0u) == 0xC0u) {
        cp &= 0x1Fu; extra = 1;
    } else if ((cp & 0xF0u) == 0xE0u) {
        cp &= 0x0Fu; extra = 2;
    } else if ((cp & 0xF8u) == 0xF0u) {
        cp &= 0x07u; extra = 3;
    } else {
        extra = 0;
    }
    while (extra-- > 0 && (p[1] & 0xC0u) == 0x80u) {
        cp = (cp << 6) | (unsigned)(*++p & 0x3Fu);
    }
    *text = (const char *)(p + 1);
    return cp;
}

/** @brief Hash a string for the layout cache with FNV-1a. */
static uint32_t str_fnv1a(const char *s)
{
    uint32_t h = 2166136261u;
    if (!s) return h;
    while (*s != '\0') {
        h = (h ^ (unsigned char)*s++) * 16777619u;
    }
    return h;
}

/** @brief Test a pointer position against a layout rectangle. */
static int pt_in(tiku_rect_t r, int x, int y)
{
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

/** @brief Return the common part of two clipping rectangles. */
static tiku_rect_t clip_isect(tiku_rect_t a, tiku_rect_t b)
{
    int x0 = a.x > b.x ? a.x : b.x;
    int y0 = a.y > b.y ? a.y : b.y;
    int x1 = (a.x + a.w) < (b.x + b.w) ? (a.x + a.w) : (b.x + b.w);
    int y1 = (a.y + a.h) < (b.y + b.h) ? (a.y + a.h) : (b.y + b.h);
    if (x1 <= x0 || y1 <= y0) return (tiku_rect_t){ x0, y0, 0, 0 };
    return (tiku_rect_t){ x0, y0, x1 - x0, y1 - y0 };
}

/** @brief Test whether two rectangles share any pixels. */
static int rects_overlap(tiku_rect_t a, tiku_rect_t b)
{
    return a.w > 0 && a.h > 0 && b.w > 0 && b.h > 0 &&
           a.x < b.x + b.w && b.x < a.x + a.w &&
           a.y < b.y + b.h && b.y < a.y + a.h;
}

/** @brief Check whether one rectangle encloses the other. */
static int rect_contains_rect(tiku_rect_t outer, tiku_rect_t inner)
{
    return inner.w > 0 && inner.h > 0 &&
           inner.x >= outer.x && inner.y >= outer.y &&
           inner.x + inner.w <= outer.x + outer.w &&
           inner.y + inner.h <= outer.y + outer.h;
}

/** @brief Request a repaint of the reader window. */
static void request_redraw(news_state_t *st)
{
    if (st->services && st->services->redraw && st->id) {
        st->services->redraw(st->services->ctx, st->id);
    }
}

/** @brief Invalidate a window region, falling back to a full repaint. */
static void request_redraw_rect(news_state_t *st, tiku_rect_t r)
{
    if (r.w <= 0 || r.h <= 0) return;
    if ((uintptr_t)tiku_trk_builtin_shell_embed_damage != 0u && st->id) {
        if (tiku_trk_builtin_shell_embed_damage(surface_news_app.id,
                                                st->id, r)) {
            return;
        }
    }
    request_redraw(st);
}

/** @brief Limit the redraw request to the feed list. */
static void redraw_list_pane(news_state_t *st, const news_layout_t *L)
{
    tiku_rect_t r = {
        L->list_well.x, L->list_well.y,
        (L->list_sb.x + L->list_sb.w) - L->list_well.x, L->list_well.h
    };
    request_redraw_rect(st, r);
}

/** @brief Limit the redraw request to the article pane. */
static void redraw_reader_pane(news_state_t *st, const news_layout_t *L)
{
    tiku_rect_t r = {
        L->reader_well.x, L->reader_well.y,
        (L->reader_sb.x + L->reader_sb.w) - L->reader_well.x, L->reader_well.h
    };
    request_redraw_rect(st, r);
}

static void compute_layout(const news_state_t *st, news_layout_t *L);

/** @brief Request a repaint of the transfer status. */
static void redraw_status_bar(news_state_t *st)
{
    news_layout_t L;
    compute_layout(st, &L);
    request_redraw_rect(st, L.status_bar);
}

/** @brief Cover the two panes and status strip inside the opaque client.
 *  The title, drawer and upper margin stay outside the repaint. */
static void redraw_story(news_state_t *st)
{
    news_layout_t layout;
    compute_layout(st, &layout);
    request_redraw_rect(st, (tiku_rect_t){0, layout.list_well.y, st->w,
                                         st->h - layout.list_well.y});
}

/** @brief Invalidate the visible part of one headline card. */
static void redraw_story_card(news_state_t *st, int idx)
{
    news_layout_t L;
    int cy;
    tiku_rect_t r;

    compute_layout(st, &L);
    cy = L.list_vp.y + idx * NEWS_CARD_H - st->list_scroll;
    r = clip_isect(L.list_vp,
                   (tiku_rect_t){ L.list_vp.x, cy, L.list_vp.w, NEWS_CARD_H });
    if (r.w > 0 && r.h > 0) {
        request_redraw_rect(st, r);
    }
}

/** @brief Extend the period of reduced background work after input. */
static void note_interaction(news_state_t *st)
{
    st->interact_dirty = 1;
    if (st->last_now_us > 0) {
        st->interact_until_us = st->last_now_us + NEWS_INTERACT_QUIET_US;
    }
}

/** @brief Check both panes for a content or scrollbar drag. */
static int user_is_dragging(const news_state_t *st)
{
    return st->list_down || st->doc_down || st->list_sb_drag || st->doc_sb_drag;
}

/** @brief Notify the host when the source field gains or loses focus. */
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

/** @brief Derive a source name from the supplied feed URL. */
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

int surface_news_builtin_count(void)
{
    return NEWS_BUILTIN_COUNT;
}

const surface_news_feed_entry_t *surface_news_builtin_feed(int idx)
{
    if (idx < 0 || idx >= NEWS_BUILTIN_COUNT) return NULL;
    return &news_builtin_feeds[idx];
}

int surface_news_load_feeds(surface_news_feed_entry_t *out, int max_feeds)
{
    char buf[1536];
    ssize_t got;
    int fd, count = 0;

    if (!out || max_feeds <= 0) return 0;
    for (int i = 0; i < NEWS_BUILTIN_COUNT && count < max_feeds; i++) {
        out[count++] = news_builtin_feeds[i];
    }
    if ((uintptr_t)tiku_posix_open == 0u ||
        (uintptr_t)tiku_posix_read == 0u ||
        (uintptr_t)tiku_posix_close == 0u) {
        return count;
    }
    fd = tiku_posix_open(news_store_path, O_RDONLY);
    if (fd < 0) return count;
    got = tiku_posix_read(fd, buf, sizeof buf - 1u);
    (void)tiku_posix_close(fd);
    if (got <= 0) return count;
    buf[got] = '\0';

    char *line = buf;
    while (*line != '\0' && count < max_feeds) {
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
                surface_news_feed_entry_t *e = &out[count++];
                snprintf(e->label, sizeof e->label, "%.27s", line);
                snprintf(e->url, sizeof e->url, "%.319s", tab + 1);
                e->custom = 1;
            }
        }
        if (!nl) break;
        line = nl + 1;
    }
    return count;
}

void surface_news_resolve_label(const char *url, char *out, size_t cap)
{
    surface_news_feed_entry_t feeds[NEWS_FEEDS_MAX];
    int n;

    if (!out || cap < 2u) return;
    if (!url || url[0] == '\0') {
        snprintf(out, cap, "News");
        return;
    }
    n = surface_news_load_feeds(feeds, NEWS_FEEDS_MAX);
    for (int i = 0; i < n; i++) {
        if (strcmp(feeds[i].url, url) == 0) {
            snprintf(out, cap, "%s", feeds[i].label);
            return;
        }
    }
    derive_feed_label(url, out, cap);
}

/** @brief Combine the built-in sources with the saved user feeds. */
static void news_feeds_init(news_state_t *st)
{
    st->feed_count = surface_news_load_feeds(st->feeds, NEWS_FEEDS_MAX);
}

/** @brief Persist changes to the source list. */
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
/* NEWS AND SOURCES MENUS                                                    */
/*---------------------------------------------------------------------------*/

/** @brief Append a source menu command within the item limit. */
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

/** @brief Insert a separator between groups of source commands. */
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
    int feed_busy;

    if (!st->services || !st->services->menus || !st->id) return;
    set = calloc(1u, sizeof *set);
    if (!set) return;

    can_remove = (st->active_feed >= NEWS_BUILTIN_COUNT &&
                  st->active_feed < st->feed_count &&
                  st->feeds[st->active_feed].custom);
    feed_busy = (st->xfer_kind == XFER_FEED || st->parse_pending);

    set->nmenu = 2;

    /* Menu 0: News actions. */
    m0 = &set->menu[0];
    snprintf(m0->title, sizeof m0->title, "News");
    menu_add_item(m0, feed_busy ? "Stop Loading" : "Refresh",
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
/* LAYOUT AND SCROLL HELPERS                                                 */
/*---------------------------------------------------------------------------*/

/** @brief Place the feed list, article, scrollbars and source controls. */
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

/** @brief A pending or failed fetch has no selectable rows. */
static int story_count(const news_state_t *st)
{
    return st->feed ? st->feed->item_count : 0;
}

/** @brief Return the pixel height of the complete list of stories. */
static int list_total_h(const news_state_t *st)
{
    return story_count(st) * NEWS_CARD_H;
}

/** @brief Restrict the list offset to the scrollable range. */
static int list_clamp_scroll(news_state_t *st, const news_layout_t *L)
{
    int max_s = list_total_h(st) - L->list_vp.h;
    if (max_s < 0) max_s = 0;
    if (st->list_scroll < 0) st->list_scroll = 0;
    if (st->list_scroll > max_s) st->list_scroll = max_s;
    return max_s;
}

static void ensure_art_cache(news_state_t *st, tiku_rect_t vp);

/** @brief Limit the article offset to the part of the page that can scroll. */
static int doc_clamp_scroll(news_state_t *st, const news_layout_t *L)
{
    int max_s;
    if (!st->art.valid) {
        ensure_art_cache(st, L->reader_vp);
        st->doc_total_h = st->art.total_h;
    }
    max_s = st->doc_total_h - L->reader_vp.h;
    if (max_s < 0) max_s = 0;
    if (st->doc_scroll < 0) st->doc_scroll = 0;
    if (st->doc_scroll > max_s) st->doc_scroll = max_s;
    return max_s;
}

/** @brief Find the story indices covered by the list viewport. */
static void list_visible_range(const news_state_t *st, const news_layout_t *L,
                               int *first_out, int *last_out)
{
    int first = st->list_scroll / NEWS_CARD_H;
    int last = (st->list_scroll + L->list_vp.h - 1) / NEWS_CARD_H;
    if (first < 0) first = 0;
    if (last >= story_count(st)) last = story_count(st) - 1;
    *first_out = first;
    *last_out = last;
}

/** @brief Check whether a card intersects the current list viewport. */
static int story_is_visible(const news_state_t *st, int idx)
{
    news_layout_t L;
    int first, last;
    if (idx < 0 || idx >= story_count(st)) return 0;
    compute_layout(st, &L);
    list_visible_range(st, &L, &first, &last);
    return (idx >= first && idx <= last) ? 1 : 0;
}

/** @brief Adjust the list offset to expose the selected story. */
static void list_ensure_visible(news_state_t *st)
{
    news_layout_t L;
    int top, bot;
    compute_layout(st, &L);
    if (st->selected < 0 || st->selected >= story_count(st)) return;
    top = st->selected * NEWS_CARD_H;
    bot = top + NEWS_CARD_H;
    if (top < st->list_scroll) st->list_scroll = top;
    else if (bot > st->list_scroll + L.list_vp.h) {
        st->list_scroll = bot - L.list_vp.h;
    }
    (void)list_clamp_scroll(st, &L);
}

/*---------------------------------------------------------------------------*/
/* IMAGE RESAMPLING                                                          */
/*---------------------------------------------------------------------------*/

/** @brief Composite one 0xAARRGGBB source pixel over @p bg into 0x00RRGGBB. */
static uint32_t argb_over_bg(uint32_t px, tiku_rgb_t bg)
{
    unsigned a = px >> 24;
    unsigned r, g, b, br, bgc, bb, ia;
    if (a == 255u) return px & 0x00ffffffu;
    if (a == 0u) return bg & 0x00ffffffu;
    r = (px >> 16) & 0xffu;
    g = (px >> 8) & 0xffu;
    b = px & 0xffu;
    br = (bg >> 16) & 0xffu;
    bgc = (bg >> 8) & 0xffu;
    bb = bg & 0xffu;
    ia = 255u - a;
    return (((r * a + br * ia + 127u) / 255u) << 16) |
           (((g * a + bgc * ia + 127u) / 255u) << 8) |
           ((b * a + bb * ia + 127u) / 255u);
}

/**
 * @brief Scale @p src to (@p dw, @p dh) opaque 0x00RRGGBB on a worker thread.
 *
 * Uses area box averaging when downscaling (for crisp thumbnails) and bilinear
 * filtering when upscaling (for smooth editorial hero photos).
 */
static int resample_to_rgb(const tiku_image_t *src, int dw, int dh,
                           tiku_rgb_t bg, tiku_image_t *out)
{
    uint32_t *dst;

    if (!src || !src->px || src->w <= 0 || src->h <= 0 || dw <= 0 || dh <= 0) {
        return 0;
    }
    dst = malloc((size_t)dw * (size_t)dh * sizeof *dst);
    if (!dst) return 0;

    if (dw <= src->w && dh <= src->h) {
        /* Area box average for crisp downscaled thumbnails. */
        for (int y = 0; y < dh; y++) {
            int sy0 = (int)(((int64_t)y * src->h) / dh);
            int sy1 = (int)(((int64_t)(y + 1) * src->h) / dh);
            if (sy1 <= sy0) sy1 = sy0 + 1;
            if (sy1 > src->h) sy1 = src->h;
            for (int x = 0; x < dw; x++) {
                int sx0 = (int)(((int64_t)x * src->w) / dw);
                int sx1 = (int)(((int64_t)(x + 1) * src->w) / dw);
                uint32_t sr = 0u, sg = 0u, sb = 0u, cnt = 0u;
                if (sx1 <= sx0) sx1 = sx0 + 1;
                if (sx1 > src->w) sx1 = src->w;
                for (int sy = sy0; sy < sy1; sy++) {
                    const uint32_t *row = src->px + (size_t)sy * (size_t)src->w;
                    for (int sx = sx0; sx < sx1; sx++) {
                        uint32_t c = argb_over_bg(row[sx], bg);
                        sr += (c >> 16) & 0xffu;
                        sg += (c >> 8) & 0xffu;
                        sb += c & 0xffu;
                        cnt++;
                    }
                }
                dst[(size_t)y * (size_t)dw + (size_t)x] =
                    ((sr / cnt) << 16) | ((sg / cnt) << 8) | (sb / cnt);
            }
        }
    } else {
        /* Fixed-point bilinear upscale for clean hero images. */
        for (int y = 0; y < dh; y++) {
            uint32_t fy = (dh > 1)
                              ? (uint32_t)(((int64_t)y * (src->h - 1) * 256) / (dh - 1))
                              : 0u;
            int sy0 = (int)(fy >> 8);
            int sy1 = (sy0 + 1 < src->h) ? sy0 + 1 : sy0;
            uint32_t wy = fy & 255u;
            uint32_t iwy = 256u - wy;
            const uint32_t *r0 = src->px + (size_t)sy0 * (size_t)src->w;
            const uint32_t *r1 = src->px + (size_t)sy1 * (size_t)src->w;
            for (int x = 0; x < dw; x++) {
                uint32_t fx = (dw > 1)
                                  ? (uint32_t)(((int64_t)x * (src->w - 1) * 256) / (dw - 1))
                                  : 0u;
                int sx0 = (int)(fx >> 8);
                int sx1 = (sx0 + 1 < src->w) ? sx0 + 1 : sx0;
                uint32_t wx = fx & 255u;
                uint32_t iwx = 256u - wx;
                uint32_t c00 = argb_over_bg(r0[sx0], bg);
                uint32_t c10 = argb_over_bg(r0[sx1], bg);
                uint32_t c01 = argb_over_bg(r1[sx0], bg);
                uint32_t c11 = argb_over_bg(r1[sx1], bg);
                uint32_t w00 = iwx * iwy;
                uint32_t w10 = wx * iwy;
                uint32_t w01 = iwx * wy;
                uint32_t w11 = wx * wy;
                uint32_t rr = ((((c00 >> 16) & 0xffu) * w00 +
                                ((c10 >> 16) & 0xffu) * w10 +
                                ((c01 >> 16) & 0xffu) * w01 +
                                ((c11 >> 16) & 0xffu) * w11) >> 16);
                uint32_t gg = ((((c00 >> 8) & 0xffu) * w00 +
                                ((c10 >> 8) & 0xffu) * w10 +
                                ((c01 >> 8) & 0xffu) * w01 +
                                ((c11 >> 8) & 0xffu) * w11) >> 16);
                uint32_t bb = (((c00 & 0xffu) * w00 +
                                (c10 & 0xffu) * w10 +
                                (c01 & 0xffu) * w01 +
                                (c11 & 0xffu) * w11) >> 16);
                dst[(size_t)y * (size_t)dw + (size_t)x] =
                    (rr << 16) | (gg << 8) | bb;
            }
        }
    }

    out->px = dst;
    out->w = dw;
    out->h = dh;
    return 1;
}

int surface_news_resample_rgb(const tiku_image_t *src, int dw, int dh,
                              tiku_rgb_t bg, tiku_image_t *out)
{
    return resample_to_rgb(src, dw, dh, bg, out);
}

/*---------------------------------------------------------------------------*/
/* DOWNLOADS AND WORKER JOBS                                                 */
/*---------------------------------------------------------------------------*/

/** @brief Release cached photos and reset the per-story image states. */
static void clear_images(news_state_t *st)
{
    for (int i = 0; i < SURFACE_RSS_ITEMS_MAX; i++) {
        tiku_image_free(&st->images[i]);
        tiku_image_free(&st->thumbs[i]);
        st->img_state[i] = IMG_NONE;
    }
    st->img_loaded_count = 0;
}

/** @brief Cancel the request and discard its accumulated response data. */
static void cancel_xfer(news_state_t *st)
{
    if (st->req_id != 0u) {
        news_http_cancel(st->req_id);
        st->req_id = 0u;
    }
    if (st->xfer_kind == XFER_IMAGE && st->xfer_item >= 0 &&
        st->xfer_item < story_count(st) &&
        st->img_state[st->xfer_item] == IMG_LOADING) {
        st->img_state[st->xfer_item] = IMG_PENDING;
    }
    st->xfer_kind = XFER_NONE;
    st->xfer_item = -1;
    free(st->body.data);
    st->body = (surface_news_body_t){0};
}

/** @brief Describe the current feed when no transfer is active. */
static void update_idle_status(news_state_t *st)
{
    const char *title = (st->active_feed >= 0 && st->active_feed < st->feed_count)
                            ? st->feeds[st->active_feed].label
                            : "TikuNews";
    if (!st->feed) return;
    if (st->img_loaded_count > 0) {
        snprintf(st->status, sizeof st->status,
                 "%.44s \xC2\xB7 %d stories \xC2\xB7 %d photos",
                 title, story_count(st), st->img_loaded_count);
    } else {
        snprintf(st->status, sizeof st->status,
                 "%.56s \xC2\xB7 %d stories", title, story_count(st));
    }
}

/** @brief Evict the farthest off-screen cached image when the cache is full. */
static int evict_farthest_image(news_state_t *st, const news_layout_t *L)
{
    int first, last, mid, best = -1, best_dist = -1;

    list_visible_range(st, L, &first, &last);
    mid = (first + last) / 2;
    for (int i = 0; i < story_count(st); i++) {
        int dist;
        if (st->img_state[i] != IMG_READY || i == st->selected) continue;
        if (i >= first && i <= last) continue;
        dist = i > mid ? (i - mid) : (mid - i);
        if (dist > best_dist) {
            best_dist = dist;
            best = i;
        }
    }
    if (best < 0) return 0;
    tiku_image_free(&st->images[best]);
    tiku_image_free(&st->thumbs[best]);
    st->img_state[best] = IMG_PENDING;
    if (st->img_loaded_count > 0) st->img_loaded_count--;
    return 1;
}

/**
 * @brief Pick the next image to fetch: selected story first, otherwise only
 *        cards currently visible in the story list viewport.
 */
static int pick_next_image_item(news_state_t *st, int allow_background)
{
    news_layout_t L;
    int first, last;

    if (!st->feed) return -1;
    compute_layout(st, &L);

    /* Priority 1: selected story hero photo (always fetched promptly). */
    if (st->selected >= 0 && st->selected < story_count(st) &&
        st->img_state[st->selected] == IMG_PENDING) {
        if (st->img_loaded_count < NEWS_IMG_CACHE_MAX ||
            evict_farthest_image(st, &L)) {
            return st->selected;
        }
        return -1;
    }
    if (!allow_background) return -1;

    /* Priority 2: thumbnails currently visible in the left list viewport. */
    list_visible_range(st, &L, &first, &last);
    for (int i = first; i <= last; i++) {
        if (st->img_state[i] == IMG_PENDING) {
            if (st->img_loaded_count < NEWS_IMG_CACHE_MAX ||
                evict_farthest_image(st, &L)) {
                return i;
            }
            return -1;
        }
    }
    return -1;
}

/** @brief Choose a story photo when the transfer slot is available. */
static void start_next_image_if_idle(news_state_t *st, int allow_background)
{
    int idx;
    uint32_t id;

    if (st->xfer_kind != XFER_NONE || st->parse_pending || st->decode_pending) {
        return;
    }
    idx = pick_next_image_item(st, allow_background);
    if (idx < 0) {
        return;
    }
    id = news_http_start(st->feed->items[idx].image_url);
    if (id == 0u) {
        st->img_state[idx] = IMG_FAILED;
        if (idx == st->selected) st->art.valid = 0;
        update_idle_status(st);
        return;
    }
    st->xfer_kind = XFER_IMAGE;
    st->xfer_item = idx;
    st->req_id = id;
    st->img_state[idx] = IMG_LOADING;
    snprintf(st->status, sizeof st->status, "Loading photo %d of %d...",
             st->img_loaded_count + 1, story_count(st));
}

/** @brief Begin a request for the active feed and reset download state. */
static void start_feed_fetch(news_state_t *st, int feed_idx)
{
    uint32_t id;
    const char *url;

    if (feed_idx < 0 || feed_idx >= st->feed_count) return;
    cancel_xfer(st);
    (void)tiku_work_cancel(NEWS_WORK_PARSE_KEY);
    (void)tiku_work_cancel(NEWS_WORK_IMG_KEY);
    st->parse_pending = 0;
    st->decode_pending = 0;
    st->feed_gen++;
    clear_images(st);
    st->active_feed = feed_idx;
    free(st->feed);
    st->feed = NULL;
    st->selected = 0;
    st->list_scroll = 0;
    st->doc_scroll = 0;
    st->doc_total_h = 0;
    st->list_cache.valid = 0;
    st->art.valid = 0;
    st->error_msg[0] = '\0';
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

int surface_news_in_motion(int64_t now_us)
{
#if defined(TIKU_SURFACE_TIKUOS) && TIKU_SURFACE_TIKUOS
    if (surface_host_motion_recent((uint64_t)now_us)) return 1;
#else
    (void)now_us;
#endif
    return active_news && user_is_dragging(active_news);
}

int surface_news_drain(surface_news_body_t *body, uint32_t req_id,
                       size_t available, int moving)
{
    size_t budget = moving ? 4096u : 32768u;
    size_t take = available < budget ? available : budget;

    if (!available) return 0;
    if (body->len >= NEWS_BODY_MAX) return -1;
    if (take > NEWS_BODY_MAX - body->len) take = NEWS_BODY_MAX - body->len;
    if (body->len + take > body->cap) {
        size_t cap = body->cap ? body->cap : 16384u;
        while (cap < body->len + take) cap *= 2u;
        uint8_t *data = realloc(body->data, cap + 1u);
        if (!data) return -1;
        body->data = data;
        body->cap = cap;
    }

    /* Limit calls as well as bytes when the provider returns short reads. */
    for (int reads = 0; take && reads < 8; reads++) {
        size_t got = news_http_read(req_id, body->data + body->len, take);
        if (!got) break;
        body->len += got;
        available -= got;
        take -= got;
    }
    body->data[body->len] = 0;
    if (available && body->len == NEWS_BODY_MAX) return -1;
    return available != 0;
}

/*---------------------------------------------------------------------------*/
/* RSS AND ATOM PARSING                                                      */
/*---------------------------------------------------------------------------*/

/** @brief Parse RSS/Atom XML on a worker thread (touches only @p ctx). */
static void parse_job_run(void *ctx)
{
    news_parse_job_t *j = ctx;

    if (!j || !j->raw || j->raw_len == 0u || tiku_work_cancelled(ctx)) {
        return;
    }
    j->out_feed = calloc(1u, sizeof *j->out_feed);
    if (j->out_feed != NULL) {
        if (surface_rss_parse((const char *)j->raw, j->raw_len,
                              j->base_url, j->out_feed) &&
            j->out_feed->item_count > 0) {
            j->ok = 1;
        }
    }
    free(j->raw);
    j->raw = NULL;
}

/** @brief Apply parsed feed on the desktop loop thread. */
static void parse_job_done(void *ctx)
{
    news_parse_job_t *j = ctx;
    news_state_t *st = j ? j->owner : NULL;

    if (!st || active_news != st ||
        st->session_gen != j->session_gen ||
        st->feed_gen != j->feed_gen) {
        return;
    }
    st->parse_pending = 0;

    if (!j->ok || !j->out_feed) {
        snprintf(st->error_msg, sizeof st->error_msg,
                 "No readable RSS or Atom stories found (HTTP %u, %u bytes).",
                 (unsigned)j->status_code, (unsigned)j->raw_len);
        snprintf(st->status, sizeof st->status, "No RSS/Atom stories found");
        st->art.valid = 0;
        publish_menus(st);
        request_redraw(st);
        return;
    }

    st->feed = j->out_feed;
    j->out_feed = NULL;
    st->selected = 0;
    st->list_scroll = 0;
    st->doc_scroll = 0;
    st->list_cache.valid = 0;
    st->art.valid = 0;
    st->error_msg[0] = '\0';
    for (int i = 0; i < story_count(st); i++) {
        st->img_state[i] = (st->feed->items[i].image_url[0] != '\0')
                               ? IMG_PENDING : IMG_NONE;
    }
    if (pending_story_title[0] != '\0') {
        for (int i = 0; i < story_count(st); i++) {
            if (strcmp(st->feed->items[i].title, pending_story_title) == 0) {
                st->selected = i;
                list_ensure_visible(st);
                break;
            }
        }
        pending_story_title[0] = '\0';
    }
    update_idle_status(st);
    if ((uintptr_t)surface_news_widget_on_feed_updated != 0u &&
        st->active_feed >= 0 && st->active_feed < st->feed_count) {
        surface_news_widget_on_feed_updated(st->feeds[st->active_feed].url,
                                            st->feed);
    }
    start_next_image_if_idle(st, !surface_news_in_motion(st->last_now_us));
    publish_menus(st);
    request_redraw(st);
}

/** @brief Release the buffers owned by a feed parsing job. */
static void parse_job_free(void *ctx)
{
    news_parse_job_t *j = ctx;
    if (!j) return;
    free(j->raw);
    free(j->out_feed);
    free(j);
}

/** @brief Pass the completed response to a feed parsing job. */
static void finish_feed_xfer(news_state_t *st, const tiku_app_http_status_t *hs)
{
    const char *base_url = (hs->final_url[0] != '\0')
                               ? hs->final_url
                               : st->feeds[st->active_feed].url;
    uint8_t *raw = st->body.data;
    size_t raw_len = st->body.len;
    news_parse_job_t *job;
    tiku_work_job_t work;

    st->body = (surface_news_body_t){0};
    st->xfer_kind = XFER_NONE;
    st->req_id = 0u;

    if (hs->state == TIKU_APP_HTTP_ERROR || raw == NULL || raw_len == 0u) {
        const char *err = hs->error[0] ? hs->error : "Could not download feed";
        snprintf(st->error_msg, sizeof st->error_msg, "%.120s", err);
        snprintf(st->status, sizeof st->status, "Error: %.80s", err);
        st->art.valid = 0;
        free(raw);
        publish_menus(st);
        request_redraw(st);
        return;
    }

    job = calloc(1u, sizeof *job);
    if (!job) {
        free(raw);
        snprintf(st->error_msg, sizeof st->error_msg,
                 "Out of memory while parsing feed.");
        snprintf(st->status, sizeof st->status, "Out of memory");
        st->art.valid = 0;
        publish_menus(st);
        request_redraw(st);
        return;
    }
    job->owner = st;
    job->session_gen = st->session_gen;
    job->feed_gen = st->feed_gen;
    job->raw = raw;
    job->raw_len = raw_len;
    job->status_code = hs->status_code;
    snprintf(job->base_url, sizeof job->base_url, "%.319s", base_url);

    memset(&work, 0, sizeof work);
    work.run = parse_job_run;
    work.done = parse_job_done;
    work.free = parse_job_free;
    work.ctx = job;
    snprintf(work.key, sizeof work.key, "%s", NEWS_WORK_PARSE_KEY);

    if (tiku_work_post_slow(&work) != 0) {
        parse_job_free(job);
        snprintf(st->error_msg, sizeof st->error_msg,
                 "Background worker queue busy; try refreshing.");
        snprintf(st->status, sizeof st->status, "Worker busy");
        st->art.valid = 0;
        publish_menus(st);
        request_redraw(st);
        return;
    }

    st->parse_pending = 1;
    snprintf(st->status, sizeof st->status, "Parsing %.48s...",
             st->feeds[st->active_feed].label);
    redraw_status_bar(st);
}

/*---------------------------------------------------------------------------*/
/* PHOTO DECODING AND SCALING                                                */
/*---------------------------------------------------------------------------*/

/** @brief Decode and pre-scale hero + thumbnail bitmaps on a worker thread. */
static void img_job_run(void *ctx)
{
    news_img_job_t *j = ctx;
    tiku_image_t dec;
    int tw, th, hw, hh, target_w;

    if (!j || !j->raw || j->raw_len <= 32u || tiku_work_cancelled(ctx)) {
        return;
    }
    memset(&dec, 0, sizeof dec);
    if (tiku_image_decode_fit(j->raw, j->raw_len, j->hero_max_w,
                              j->hero_max_h, &dec) != TIKU_IMG_OK) {
        free(j->raw);
        j->raw = NULL;
        return;
    }
    free(j->raw);
    j->raw = NULL;

    if (dec.w <= 16 || dec.h <= 16 || tiku_work_cancelled(ctx)) {
        tiku_image_free(&dec);
        return;
    }

    /* Pre-scale crisp 1:1 opaque RGB thumbnail for fast story-list blits. */
    tiku_image_fit_size(dec.w, dec.h, NEWS_THUMB_W, NEWS_THUMB_H, &tw, &th);
    if (!resample_to_rgb(&dec, tw, th, j->bg_rgb, &j->thumb)) {
        tiku_image_free(&dec);
        return;
    }

    /* Pre-scale editorial hero photo (gentle upscale up to 2x) to opaque RGB. */
    target_w = dec.w * 2;
    if (target_w > j->hero_max_w) target_w = j->hero_max_w;
    if (target_w < dec.w) target_w = dec.w;
    tiku_image_fit_size(dec.w, dec.h, target_w, j->hero_max_h, &hw, &hh);

    if (hw == dec.w && hh == dec.h) {
        size_t n = (size_t)dec.w * (size_t)dec.h;
        for (size_t i = 0u; i < n; i++) {
            dec.px[i] = argb_over_bg(dec.px[i], j->bg_rgb);
        }
        j->hero = dec;
        j->ok = 1;
    } else if (resample_to_rgb(&dec, hw, hh, j->bg_rgb, &j->hero)) {
        tiku_image_free(&dec);
        j->ok = 1;
    } else {
        tiku_image_free(&dec);
        tiku_image_free(&j->thumb);
    }
}

/** @brief Install decoded photo on the desktop loop thread and redraw if visible. */
static void img_job_done(void *ctx)
{
    news_img_job_t *j = ctx;
    news_state_t *st = j ? j->owner : NULL;
    int idx, is_selected = 0, is_visible = 0;

    if (!st || active_news != st ||
        st->session_gen != j->session_gen ||
        st->feed_gen != j->feed_gen) {
        return;
    }
    st->decode_pending = 0;
    idx = j->item_idx;

    if (idx >= 0 && idx < story_count(st)) {
        if (j->ok && j->hero.px != NULL && j->thumb.px != NULL) {
            tiku_image_free(&st->images[idx]);
            tiku_image_free(&st->thumbs[idx]);
            st->images[idx] = j->hero;
            st->thumbs[idx] = j->thumb;
            j->hero.px = NULL;
            j->thumb.px = NULL;
            st->img_state[idx] = IMG_READY;
            st->img_loaded_count++;
        } else {
            st->img_state[idx] = IMG_FAILED;
        }
        if (idx == st->selected) {
            st->art.valid = 0;
            is_selected = 1;
        } else if (story_is_visible(st, idx)) {
            is_visible = 1;
        }
    }

    if (st->last_now_us > 0) {
        st->next_img_allowed_us = st->last_now_us + NEWS_IMG_PACE_US;
    }

    /* Start the selected story's photo immediately if user switched mid-decode. */
    if (st->selected >= 0 && st->selected < story_count(st) &&
        st->img_state[st->selected] == IMG_PENDING) {
        start_next_image_if_idle(st, 0);
    } else {
        update_idle_status(st);
    }

    if (is_selected) {
        redraw_story(st);
    } else if (is_visible) {
        redraw_story_card(st, idx);
        redraw_status_bar(st);
    }
}

/** @brief Release storage retained by an image decoding job. */
static void img_job_free(void *ctx)
{
    news_img_job_t *j = ctx;
    if (!j) return;
    free(j->raw);
    tiku_image_free(&j->hero);
    tiku_image_free(&j->thumb);
    free(j);
}

/** @brief Pass the downloaded photo to a decoding job. */
static void finish_image_xfer(news_state_t *st, const tiku_app_http_status_t *hs)
{
    int idx = st->xfer_item;
    uint8_t *raw = st->body.data;
    size_t raw_len = st->body.len;
    news_layout_t L;
    int col_w, hero_w;

    st->body = (surface_news_body_t){0};
    st->xfer_kind = XFER_NONE;
    st->xfer_item = -1;
    st->req_id = 0u;

    if (idx < 0 || idx >= story_count(st) ||
        hs->state != TIKU_APP_HTTP_DONE || hs->status_code != 200u ||
        raw == NULL || raw_len <= 32u) {
        free(raw);
        if (idx >= 0 && idx < story_count(st)) {
            st->img_state[idx] = IMG_FAILED;
            if (idx == st->selected) st->art.valid = 0;
        }
        if (st->last_now_us > 0) {
            st->next_img_allowed_us = st->last_now_us + NEWS_IMG_PACE_US;
        }
        update_idle_status(st);
        if (idx == st->selected) {
            redraw_story(st);
        } else if (story_is_visible(st, idx)) {
            redraw_story_card(st, idx);
            redraw_status_bar(st);
        }
        return;
    }

    compute_layout(st, &L);
    col_w = L.reader_vp.w - 44;
    if (col_w < 100) col_w = L.reader_vp.w > 20 ? L.reader_vp.w - 20 : 100;
    hero_w = col_w > NEWS_IMG_FIT_W ? NEWS_IMG_FIT_W : col_w;

    news_img_job_t *job = calloc(1u, sizeof *job);
    if (!job) {
        free(raw);
        st->img_state[idx] = IMG_FAILED;
        if (idx == st->selected) st->art.valid = 0;
        update_idle_status(st);
        return;
    }
    job->owner = st;
    job->session_gen = st->session_gen;
    job->feed_gen = st->feed_gen;
    job->item_idx = idx;
    job->hero_max_w = hero_w;
    job->hero_max_h = NEWS_IMG_FIT_H;
    job->bg_rgb = TIKU_C_DOC;
    job->raw = raw;
    job->raw_len = raw_len;

    tiku_work_job_t work;
    memset(&work, 0, sizeof work);
    work.run = img_job_run;
    work.done = img_job_done;
    work.free = img_job_free;
    work.ctx = job;
    snprintf(work.key, sizeof work.key, "%s", NEWS_WORK_IMG_KEY);

    if (tiku_work_post_slow(&work) != 0) {
        img_job_free(job);
        st->img_state[idx] = IMG_FAILED;
        if (idx == st->selected) st->art.valid = 0;
        update_idle_status(st);
        return;
    }
    st->decode_pending = 1;
    st->img_state[idx] = IMG_DECODING;
}

/** @brief Advance the current response within the input budget for this tick. */
static void poll_xfer(news_state_t *st)
{
    tiku_app_http_status_t hs;
    int pending;

    if (st->xfer_kind == XFER_NONE || st->req_id == 0u) return;
    news_http_poll(st->req_id, &hs);
    pending = surface_news_drain(&st->body, st->req_id, hs.avail_bytes,
                                 surface_news_in_motion(st->last_now_us));
    if (pending < 0) {
        if (st->xfer_kind == XFER_FEED) {
            news_http_cancel(st->req_id);
            hs.state = TIKU_APP_HTTP_DONE;
            finish_feed_xfer(st, &hs);
        } else {
            int idx = st->xfer_item;
            cancel_xfer(st);
            if (idx >= 0 && idx < story_count(st)) {
                st->img_state[idx] = IMG_FAILED;
                if (idx == st->selected) st->art.valid = 0;
            }
            if (st->last_now_us > 0) {
                st->next_img_allowed_us = st->last_now_us + NEWS_IMG_PACE_US;
            }
            update_idle_status(st);
            if (idx == st->selected) {
                redraw_story(st);
            } else if (story_is_visible(st, idx)) {
                redraw_story_card(st, idx);
                redraw_status_bar(st);
            }
        }
        return;
    }

    /* Finish only after ring is fully drained. */
    if ((hs.state == TIKU_APP_HTTP_DONE || hs.state == TIKU_APP_HTTP_ERROR) &&
        !pending) {
        if (st->xfer_kind == XFER_FEED) finish_feed_xfer(st, &hs);
        else finish_image_xfer(st, &hs);
        return;
    }

    if (st->xfer_kind == XFER_FEED) {
        const char *lbl = (st->active_feed >= 0 && st->active_feed < st->feed_count)
                              ? st->feeds[st->active_feed].label : "feed";
        char next_status[112];
        next_status[0] = '\0';
        if (hs.state == TIKU_APP_HTTP_DNS) {
            snprintf(next_status, sizeof next_status, "Resolving %.48s...", lbl);
        } else if (hs.state == TIKU_APP_HTTP_CONNECT) {
            snprintf(next_status, sizeof next_status, "Connecting %.48s...", lbl);
        } else if (hs.state == TIKU_APP_HTTP_TLS) {
            snprintf(next_status, sizeof next_status, "Securing %.48s...", lbl);
        } else if (hs.state == TIKU_APP_HTTP_READING) {
            unsigned kb16 = (unsigned)((st->body.len / 1024u) & ~15u);
            if (kb16 > 0u) {
                snprintf(next_status, sizeof next_status,
                         "Downloading %.40s (%u KB)...", lbl, kb16);
            } else {
                snprintf(next_status, sizeof next_status,
                         "Downloading %.48s...", lbl);
            }
        }
        /* Redraw only when status text actually changes (prevents 16 Hz storms). */
        if (next_status[0] != '\0' && strcmp(st->status, next_status) != 0) {
            snprintf(st->status, sizeof st->status, "%s", next_status);
            redraw_status_bar(st);
        }
    }
}

/** @brief Show the selected story and reset the article scroll position. */
static void select_story(news_state_t *st, int idx)
{
    if (!st->feed || idx < 0 || idx >= story_count(st)) return;
    if (st->selected == idx) return;
    st->selected = idx;
    st->doc_scroll = 0;
    st->art.valid = 0;
    list_ensure_visible(st);
    if (st->img_state[idx] == IMG_PENDING) {
        if (st->xfer_kind == XFER_IMAGE && st->xfer_item != idx) {
            cancel_xfer(st);
        }
        start_next_image_if_idle(st, 0);
    }
    redraw_story(st);
}

/** @brief Prepare the URL field for a new feed. */
static void open_add_drawer(news_state_t *st)
{
    st->add_open = 1;
    tiku_field_start(&st->add_field, "https://");
    tiku_field_input_init(&st->add_input);
    sync_text_focus(st, 1);
    request_redraw(st);
}

/** @brief Dismiss the source field and update keyboard focus. */
static void close_add_drawer(news_state_t *st)
{
    st->add_open = 0;
    sync_text_focus(st, 0);
    request_redraw(st);
}

/** @brief Validate the supplied URL before adding it to the source list. */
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

/** @brief Remove a saved source and select a remaining feed. */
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
/* ARTICLE LAYOUT AND PAINTING                                               */
/*---------------------------------------------------------------------------*/

/** @brief Append one positioned line to the article layout cache. */
static int art_push_line(news_art_cache_t *c, int x_off, int y, int line_h,
                         news_art_font_t font_id, news_art_col_t col_id,
                         int has_bullet, const char *text, size_t len)
{
    news_art_line_t *ln;
    if (c->line_count >= c->line_cap) {
        int next_cap = c->line_cap ? c->line_cap * 2 : 64;
        if (next_cap > 512) return 0;
        news_art_line_t *nl = realloc(c->lines, (size_t)next_cap * sizeof *nl);
        if (!nl) return 0;
        c->lines = nl;
        c->line_cap = next_cap;
    }
    ln = &c->lines[c->line_count++];
    ln->x_off = (int16_t)x_off;
    ln->y = (int16_t)y;
    ln->line_h = (int16_t)line_h;
    ln->font_id = (uint8_t)font_id;
    ln->col_id = (uint8_t)col_id;
    ln->has_bullet = (uint8_t)(has_bullet ? 1u : 0u);
    if (len >= sizeof ln->text) len = sizeof ln->text - 1u;
    memcpy(ln->text, text, len);
    ln->text[len] = '\0';
    return 1;
}

/** @brief O(N) word-wrap @p text into @p c using tiku_text_advance(); return height. */
static int wrap_text_cached(news_art_cache_t *c, news_art_font_t font_id,
                            news_art_col_t col_id, int x_off, int y, int max_w,
                            int extra_lead, int first_bullet, const char *text)
{
    const tiku_font_t *f = art_font_for((uint8_t)font_id);
    const char *p = text;
    int line_h = f->height + extra_lead;
    int cur_y = y;
    int line_idx = 0;

    if (!text || !text[0] || max_w < 24) return 0;

    while (*p != '\0') {
        char line[192];
        size_t len = 0u;
        size_t last_sp = 0u;
        int cur_w = 0;
        const char *start;

        while (*p == ' ' || *p == '\t') p++;
        start = p;
        if (*p == '\0') break;

        while (*p != '\0' && *p != '\n') {
            const char *next = p;
            unsigned cp = news_utf8_next(&next);
            size_t clen = (size_t)(next - p);
            int adv = tiku_text_advance(f, cp);

            if (len + clen >= sizeof line) break;
            if (cur_w + adv > max_w) {
                if (last_sp > 0u) {
                    len = last_sp;
                    p = start + last_sp;
                } else if (len == 0u) {
                    memcpy(line, p, clen);
                    len = clen;
                    p = next;
                }
                break;
            }
            if (cp == ' ') last_sp = len;
            memcpy(line + len, p, clen);
            len += clen;
            cur_w += adv;
            p = next;
        }
        while (len > 0u && line[len - 1u] == ' ') len--;
        if (*p == '\n') p++;

        (void)art_push_line(c, x_off, cur_y, line_h, font_id, col_id,
                            (first_bullet && line_idx == 0), line, len);
        cur_y += line_h;
        line_idx++;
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

/** @brief Wrap the pending block into lines at the current article width. */
static int flush_article_block_cached(news_art_cache_t *c, art_block_kind_t kind,
                                      const char *raw, size_t raw_len,
                                      int y, int col_w)
{
    char text[1024];
    int h;

    decode_body_entities(raw, raw_len, text, sizeof text);
    if (text[0] == '\0') return y;

    if (kind == BLK_HEADING) {
        y += 6;
        h = wrap_text_cached(c, ART_FONT_SUBHEAD, ART_COL_TEXT,
                             0, y, col_w, 4, 0, text);
        return y + h + 8;
    }
    if (kind == BLK_QUOTE) {
        int qw = col_w > 24 ? col_w - 20 : col_w;
        h = wrap_text_cached(c, ART_FONT_BODY, ART_COL_QUIET,
                             16, y + 2, qw, 5, 0, text);
        if (h > 2 && c->quote_bar_count < NEWS_ART_QUOTES_MAX) {
            c->quote_bars[c->quote_bar_count].y = (int16_t)(y + 2);
            c->quote_bars[c->quote_bar_count].h = (int16_t)(h - 2);
            c->quote_bar_count++;
        }
        return y + h + 12;
    }
    if (kind == BLK_BULLET) {
        int bw = col_w > 24 ? col_w - 18 : col_w;
        h = wrap_text_cached(c, ART_FONT_BODY, ART_COL_TEXT,
                             16, y, bw, 5, 1, text);
        return y + h + 8;
    }
    h = wrap_text_cached(c, ART_FONT_BODY, ART_COL_TEXT,
                         0, y, col_w, 5, 0, text);
    return y + h + 12;
}

/** @brief Compare an HTML tag name without regard to letter case. */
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

/** @brief Build or reuse cached editorial layout for the active story. */
static void ensure_art_cache(news_state_t *st, tiku_rect_t vp)
{
    news_art_cache_t *c = &st->art;
    int is_loading = (st->xfer_kind == XFER_FEED || st->parse_pending) ? 1 : 0;
    news_img_state_t cur_img = (st->feed && st->selected >= 0 &&
                                st->selected < story_count(st))
                                   ? st->img_state[st->selected]
                                   : IMG_NONE;
    int font_h = news_body_font()->height;
    uint32_t err_h = str_fnv1a(st->error_msg);
    int previous_height = c->total_h;
    int anchor_body = c->feed_gen == st->feed_gen && c->item_idx == st->selected &&
                      c->vp_w == vp.w && c->font_h == font_h && c->hero_kind == 2 &&
                      st->doc_scroll >= NEWS_ART_TOP + c->hero_y + c->hero_h &&
                      (cur_img == IMG_READY || cur_img == IMG_FAILED);

    if (c->valid &&
        c->feed_gen == st->feed_gen &&
        c->item_idx == st->selected &&
        c->vp_w == vp.w &&
        c->has_feed == (st->feed != NULL) &&
        c->is_loading == is_loading &&
        c->img_state == cur_img &&
        c->font_h == font_h &&
        c->err_hash == err_h) {
        return;
    }

    const tiku_font_t *sf = tiku_font_small();
    int pad_x = 22;
    int col_w = vp.w - 2 * pad_x;
    int y = 0;

    if (col_w < 100) { pad_x = 10; col_w = vp.w > 20 ? vp.w - 20 : 100; }

    c->valid = 1;
    c->feed_gen = st->feed_gen;
    c->item_idx = st->selected;
    c->vp_w = vp.w;
    c->has_feed = st->feed != NULL;
    c->is_loading = is_loading;
    c->img_state = cur_img;
    c->font_h = font_h;
    c->err_hash = err_h;
    c->col_x_off = pad_x;
    c->col_w = col_w;
    c->line_count = 0;
    c->quote_bar_count = 0;
    c->has_story = 0;
    c->hero_kind = 0;
    c->meta_inline = 0;
    c->meta_text[0] = '\0';
    c->pill_text[0] = '\0';

    if (!st->feed ||
        st->selected < 0 || st->selected >= story_count(st)) {
        const char *hdr = st->error_msg[0]
                              ? "Unable to Load Source"
                              : (is_loading ? "Loading Stories..." : "TikuNews");
        const char *msg = st->error_msg[0]
                              ? st->error_msg
                              : "Use the Sources menu above to switch news feeds "
                                "or add a third-party RSS/Atom source.";
        y += wrap_text_cached(c, ART_FONT_HEADLINE, ART_COL_TEXT,
                              0, y, col_w, 4, 0, hdr) + 10;
        y += wrap_text_cached(c, ART_FONT_BODY, ART_COL_QUIET,
                              0, y, col_w, 5, 0, msg);
        c->total_h = y + 36;
        return;
    }

    const surface_rss_item_t *it = &st->feed->items[st->selected];
    const char *src_name = (st->active_feed >= 0 && st->active_feed < st->feed_count)
                               ? st->feeds[st->active_feed].label
                               : (st->feed->title[0] ? st->feed->title : "News");

    c->has_story = 1;

    /* 1. Editorial kicker pill + date/author byline. */
    snprintf(c->pill_text, sizeof c->pill_text, "%.31s", src_name);
    c->pill_w = tiku_text_width(sf, c->pill_text) + 16;
    c->pill_h = sf->height + 6;
    if (it->published[0] && it->author[0]) {
        snprintf(c->meta_text, sizeof c->meta_text, "%s  \xC2\xB7  %s",
                 it->published, it->author);
    } else if (it->published[0]) {
        snprintf(c->meta_text, sizeof c->meta_text, "%s", it->published);
    } else if (it->author[0]) {
        snprintf(c->meta_text, sizeof c->meta_text, "%s", it->author);
    }
    if (c->meta_text[0] != '\0') {
        int mx_off = c->pill_w + 10;
        int mw = col_w - mx_off;
        if (mw >= tiku_text_width(sf, c->meta_text)) {
            c->meta_inline = 1;
            c->meta_x_off = mx_off;
            c->meta_y = (c->pill_h - sf->height) / 2 + sf->ascent;
            y += c->pill_h + 10;
        } else {
            y += c->pill_h + 6;
            y += wrap_text_cached(c, ART_FONT_SMALL, ART_COL_QUIET,
                                  0, y, col_w, 2, 0, c->meta_text) + 8;
        }
    } else {
        y += c->pill_h + 10;
    }

    /* 2. 18px Bold Editorial Headline. */
    y += wrap_text_cached(c, ART_FONT_HEADLINE, ART_COL_TEXT,
                          0, y, col_w, 5, 0, it->title);
    y += 10;

    /* 3. Editorial accent rule. */
    c->rule_y = y;
    y += 14;

    /* 4. Hero photo (1:1 pre-scaled) or loading placeholder. */
    if (cur_img == IMG_READY && st->images[st->selected].px != NULL) {
        const tiku_image_t *im = &st->images[st->selected];
        int max_w = col_w > NEWS_IMG_FIT_W ? NEWS_IMG_FIT_W : col_w;
        int dw = im->w, dh = im->h;
        if (dw > max_w || dh > NEWS_IMG_FIT_H) {
            tiku_image_fit_size(im->w, im->h, max_w, NEWS_IMG_FIT_H, &dw, &dh);
        }
        c->hero_kind = 1;
        c->hero_w = dw;
        c->hero_h = dh;
        c->hero_x_off = (col_w - dw) / 2;
        c->hero_y = y;
        y += dh + 4 + 16;
    } else if (cur_img == IMG_LOADING || cur_img == IMG_PENDING ||
               cur_img == IMG_DECODING) {
        c->hero_kind = 2;
        c->hero_x_off = 0;
        c->hero_y = y;
        c->hero_w = col_w;
        c->hero_h = 132;
        y += 132 + 16;
    }

    /* 5. Editorial body blocks parsed from body_html (or summary). */
    {
        const char *src = it->body_html[0] ? it->body_html : it->summary;
        if (!src || !src[0]) {
            y += wrap_text_cached(c, ART_FONT_BODY, ART_COL_QUIET,
                                  0, y, col_w, 5, 0,
                                  "No article text provided in this feed.");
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
                            y = flush_article_block_cached(c, cur_kind, acc,
                                                           acc_len, y, col_w);
                            acc_len = 0u;
                        }
                        cur_kind = in_quote ? BLK_QUOTE : BLK_PARA;
                    } else if (tag_eq_ci(ts, tlen, "h2") ||
                               tag_eq_ci(ts, tlen, "h3") ||
                               tag_eq_ci(ts, tlen, "h4")) {
                        if (acc_len > 0u) {
                            y = flush_article_block_cached(c, cur_kind, acc,
                                                           acc_len, y, col_w);
                            acc_len = 0u;
                        }
                        cur_kind = closing ? (in_quote ? BLK_QUOTE : BLK_PARA)
                                           : BLK_HEADING;
                    } else if (tag_eq_ci(ts, tlen, "blockquote")) {
                        if (acc_len > 0u) {
                            y = flush_article_block_cached(c, cur_kind, acc,
                                                           acc_len, y, col_w);
                            acc_len = 0u;
                        }
                        in_quote = !closing;
                        cur_kind = in_quote ? BLK_QUOTE : BLK_PARA;
                    } else if (tag_eq_ci(ts, tlen, "li")) {
                        if (acc_len > 0u) {
                            y = flush_article_block_cached(c, cur_kind, acc,
                                                           acc_len, y, col_w);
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
                y = flush_article_block_cached(c, cur_kind, acc,
                                               acc_len, y, col_w);
            }
        }
    }

    c->total_h = y + 36;
    /* When the placeholder is above the viewport, its replacement shifts
     * the body and the origin of a continuing drag by the same distance. */
    if (anchor_body) {
        int delta = c->total_h - previous_height;
        st->doc_scroll += delta;
        if (st->doc_down) st->doc_down_scroll += delta;
    }
}

/** @brief Paint the well and photo surround outside the opaque image.
 *  A scrolling photo can cover most of the damaged rows. */
static void paint_reader_base(tiku_surface_t *s, const news_layout_t *layout,
                              tiku_rect_t photo)
{
    tiku_rect_t saved = s->clip;
    tiku_rect_t area = clip_isect(saved, layout->reader_well);
    tiku_rect_t visible = clip_isect(clip_isect(area, layout->reader_vp), photo);
    tiku_rect_t frame = tiku_inset(photo, -2);
    tiku_rect_t bands[4] = {area};
    int count = 1;

    if (!s->record && visible.w > 0) {
        int right = visible.x + visible.w, bottom = visible.y + visible.h;
        bands[0] = (tiku_rect_t){area.x, area.y, area.w, visible.y - area.y};
        bands[1] = (tiku_rect_t){area.x, bottom, area.w, area.y + area.h - bottom};
        bands[2] = (tiku_rect_t){area.x, visible.y, visible.x - area.x, visible.h};
        bands[3] = (tiku_rect_t){right, visible.y, area.x + area.w - right, visible.h};
        count = 4;
    }
    for (int i = 0; i < count; ++i) {
        tiku_rect_t band = bands[i];
        if (band.w <= 0 || band.h <= 0) continue;
        tiku_clip_set(s, band);
        if (rect_contains_rect(layout->reader_vp, band)) {
            tiku_fill(s, band, TIKU_C_DOC);
        } else {
            tiku_ui_sunken(s, layout->reader_well, TIKU_C_DOC);
        }
        if (photo.w > 0 && rects_overlap(band, frame)) {
            tiku_clip_set(s, clip_isect(band, layout->reader_vp));
            tiku_fill_round(s, frame, 4, TIKU_CORNER_ALL,
                            tiku_rgb_mix(TIKU_C_DOC, TIKU_C_PANEL, 120u));
        }
    }
    tiku_clip_set(s, saved);
}

/** @brief Paint only the visible slice of the cached editorial article. */
static void paint_article_cached(const news_state_t *st, tiku_surface_t *s,
                                 const news_layout_t *layout)
{
    const news_art_cache_t *c = &st->art;
    tiku_rect_t vp = layout->reader_vp;
    const tiku_font_t *sf = tiku_font_small();
    tiku_rgb_t border = tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_2);
    tiku_rgb_t quiet = tiku_dim(TIKU_C_TEXT, TIKU_C_DOC);
    tiku_rgb_t subtle_rule = tiku_rgb_mix(TIKU_C_DOC, border, 110u);
    int col_x = vp.x + c->col_x_off;
    int y0 = vp.y + NEWS_ART_TOP - st->doc_scroll;
    tiku_rect_t photo = {0};
    if (c->hero_kind == 1 && st->selected >= 0 &&
        st->selected < story_count(st) && st->images[st->selected].px) {
        photo = (tiku_rect_t){col_x + c->hero_x_off, y0 + c->hero_y + 2,
                              c->hero_w, c->hero_h};
    }
    paint_reader_base(s, layout, photo);
    tiku_clip_set(s, clip_isect(s->clip, vp));
    int clip_top = s->clip.y;
    int clip_bot = s->clip.y + s->clip.h;

    if (c->has_story) {
        /* 1. Kicker pill + optional inline metadata. */
        if (y0 + c->pill_h >= clip_top && y0 <= clip_bot) {
            tiku_rgb_t pill_bg = tiku_rgb_mix(TIKU_C_DOC, TIKU_C_SELECT, 44u);
            tiku_rgb_t pill_fg = tiku_theme_is_dark()
                                     ? tiku_rgb_mix(TIKU_C_SELECT, 0xffffff, 130u)
                                     : TIKU_C_SELECT;
            tiku_rect_t pill = { col_x, y0, c->pill_w, c->pill_h };
            tiku_fill_round(s, pill, 4, TIKU_CORNER_ALL, pill_bg);
            tiku_text_centered(s, sf, pill, c->pill_text, pill_fg);
            if (c->meta_inline) {
                tiku_text(s, sf, col_x + c->meta_x_off, y0 + c->meta_y,
                          c->meta_text, quiet);
            }
        }

        /* 2. Editorial accent rule. */
        {
            int ry = y0 + c->rule_y;
            if (ry + 4 >= clip_top && ry - 2 <= clip_bot) {
                tiku_hline(s, col_x, ry + 1, c->col_w, subtle_rule);
                tiku_fill(s, (tiku_rect_t){ col_x, ry, 44, 2 }, TIKU_C_SELECT);
            }
        }

        /* 3. Hero photo (1:1 opaque RGB memcpy blit) or loading card. */
        if (photo.w > 0) {
            const tiku_image_t *im = &st->images[st->selected];
            tiku_rect_t frame = tiku_inset(photo, -2);
            if (frame.y + frame.h >= clip_top && frame.y <= clip_bot) {
                tiku_paint_rgb_image(s, im->px, im->w, im->h, photo,
                                     clip_isect(s->clip, photo));
                tiku_frame(s, frame, border);
            }
        } else if (c->hero_kind == 2) {
            tiku_rect_t ph = { col_x + c->hero_x_off, y0 + c->hero_y,
                               c->hero_w, c->hero_h };
            if (ph.y + ph.h >= clip_top && ph.y <= clip_bot) {
                tiku_rgb_t bg = tiku_rgb_mix(TIKU_C_DOC, TIKU_C_PANEL, 110u);
                tiku_fill_round(s, ph, 5, TIKU_CORNER_ALL, bg);
                tiku_frame_round(s, ph, 5, TIKU_CORNER_ALL, subtle_rule);
                tiku_text_centered(s, sf, ph, "Loading photo...", quiet);
            }
        }
    }

    /* 4. Blockquote accent bars. */
    for (int i = 0; i < c->quote_bar_count; i++) {
        int qy = y0 + c->quote_bars[i].y;
        int qh = c->quote_bars[i].h;
        if (qy + qh < clip_top) continue;
        if (qy > clip_bot) break;
        tiku_fill(s, (tiku_rect_t){ col_x + 4, qy, 3, qh }, TIKU_C_SELECT);
    }

    /* 5. Visible cached text lines (sorted by y for early exit). */
    for (int i = 0; i < c->line_count; i++) {
        const news_art_line_t *ln = &c->lines[i];
        int ly = y0 + ln->y;
        if (ly + ln->line_h < clip_top) continue;
        if (ly > clip_bot) break;
        const tiku_font_t *f = art_font_for(ln->font_id);
        tiku_rgb_t col = (ln->col_id == ART_COL_QUIET) ? quiet : TIKU_C_TEXT;
        if (ln->has_bullet) {
            tiku_fill_circle(s, col_x + 7, ly + f->ascent - 4, 2, TIKU_C_SELECT);
        }
        tiku_text(s, f, col_x + ln->x_off, ly + f->ascent, ln->text, col);
    }
}

/*---------------------------------------------------------------------------*/
/* STORY LIST AND WINDOW PAINTING                                            */
/*---------------------------------------------------------------------------*/

/** @brief O(N) wrap @p text into at most two lines using tiku_text_advance(). */
int surface_news_wrap_lines(const tiku_font_t *f, int max_w,
                            const char *text, int max_lines,
                            char out[][128])
{
    const char *p = text;
    int line = 0;

    if (!f || !out || max_lines <= 0) return 0;
    for (int i = 0; i < max_lines; i++) out[i][0] = '\0';
    if (!text || !text[0] || max_w < 16) return 0;

    while (*p != '\0' && line < max_lines) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (*p == '\0') break;

        int is_last = (line == max_lines - 1);
        if (!is_last) {
            const char *seg_start = p;
            size_t len = 0u, last_sp = 0u;
            int cur_w = 0;
            while (*p != '\0' && *p != '\r' && *p != '\n') {
                const char *next = p;
                unsigned cp = news_utf8_next(&next);
                size_t clen = (size_t)(next - p);
                int adv = tiku_text_advance(f, cp);

                if (len + clen >= 127u) break;
                if (cur_w + adv > max_w) {
                    if (last_sp > 0u) {
                        len = last_sp;
                        p = seg_start + last_sp;
                        while (*p == ' ') p++;
                    } else if (len == 0u) {
                        memcpy(out[line], p, clen);
                        len = clen;
                        p = next;
                    }
                    break;
                }
                if (cp == ' ') last_sp = len;
                memcpy(out[line] + len, p, clen);
                len += clen;
                cur_w += adv;
                p = next;
            }
            while (len > 0u && out[line][len - 1u] == ' ') len--;
            out[line][len] = '\0';
            if (len > 0u) line++;
        } else {
            size_t len = 0u;
            int cur_w = 0, cut = 0;
            int dots_w = tiku_text_width(f, "...");
            while (*p != '\0' && *p != '\r' && *p != '\n') {
                const char *next = p;
                unsigned cp = news_utf8_next(&next);
                size_t clen = (size_t)(next - p);
                int adv = tiku_text_advance(f, cp);

                if (len + clen + 3u >= 127u || cur_w + adv > max_w) {
                    cut = 1;
                    break;
                }
                memcpy(out[line] + len, p, clen);
                len += clen;
                cur_w += adv;
                p = next;
            }
            if (*p != '\0') cut = 1;
            if (cut) {
                while (len > 0u && cur_w + dots_w > max_w) {
                    while (len > 0u &&
                           (((unsigned char)out[line][len - 1u] & 0xC0u) == 0x80u)) {
                        len--;
                    }
                    if (len > 0u) {
                        const char *ch = out[line] + len - 1u;
                        cur_w -= tiku_text_advance(f, news_utf8_next(&ch));
                        len--;
                    }
                }
                while (len > 0u && out[line][len - 1u] == ' ') len--;
                out[line][len] = '.';
                out[line][len + 1u] = '.';
                out[line][len + 2u] = '.';
                out[line][len + 3u] = '\0';
            } else {
                while (len > 0u && out[line][len - 1u] == ' ') len--;
                out[line][len] = '\0';
            }
            if (out[line][0] != '\0') line++;
            break;
        }
    }
    return line;
}

/** @brief Fit a headline to the two lines available on a story card. */
static void wrap_2lines_fast(const tiku_font_t *f, int max_w, const char *text,
                             char out1[96], char out2[96])
{
    const char *p = text;
    size_t len1 = 0u, last_sp = 0u;
    int cur_w = 0;

    out1[0] = '\0';
    out2[0] = '\0';
    if (!text || !text[0] || max_w < 16) return;

    while (*p != '\0') {
        const char *next = p;
        unsigned cp = news_utf8_next(&next);
        size_t clen = (size_t)(next - p);
        int adv = tiku_text_advance(f, cp);

        if (len1 + clen >= 95u) break;
        if (cur_w + adv > max_w) {
            if (last_sp > 0u) {
                len1 = last_sp;
                p = text + last_sp;
                while (*p == ' ') p++;
            } else if (len1 == 0u) {
                memcpy(out1, p, clen);
                len1 = clen;
                p = next;
            }
            break;
        }
        if (cp == ' ') last_sp = len1;
        memcpy(out1 + len1, p, clen);
        len1 += clen;
        cur_w += adv;
        p = next;
    }
    while (len1 > 0u && out1[len1 - 1u] == ' ') len1--;
    out1[len1] = '\0';

    while (*p == ' ') p++;
    if (*p == '\0') return;

    {
        size_t len2 = 0u;
        int w2 = 0, cut = 0;
        int dots_w = tiku_text_width(f, "...");
        while (*p != '\0') {
            const char *next = p;
            unsigned cp = news_utf8_next(&next);
            size_t clen = (size_t)(next - p);
            int adv = tiku_text_advance(f, cp);

            if (len2 + clen + 3u >= 95u || w2 + adv > max_w) {
                cut = 1;
                break;
            }
            memcpy(out2 + len2, p, clen);
            len2 += clen;
            w2 += adv;
            p = next;
        }
        if (*p != '\0') cut = 1;
        if (cut) {
            /* Trim back until "..." fits within max_w (UTF-8 safe). */
            while (len2 > 0u && w2 + dots_w > max_w) {
                while (len2 > 0u && (((unsigned char)out2[len2 - 1u] & 0xC0u) == 0x80u)) {
                    len2--;
                }
                if (len2 > 0u) {
                    const char *ch = out2 + len2 - 1u;
                    w2 -= tiku_text_advance(f, news_utf8_next(&ch));
                    len2--;
                }
            }
            out2[len2] = '.';
            out2[len2 + 1u] = '.';
            out2[len2 + 2u] = '.';
            out2[len2 + 3u] = '\0';
        } else {
            out2[len2] = '\0';
        }
    }
}

/** @brief Rebuild headline lines when the feed or text geometry changes. */
static void ensure_list_cache(news_state_t *st, const news_layout_t *L)
{
    const tiku_font_t *bold = tiku_font_bold();
    news_list_cache_t *lc = &st->list_cache;

    if (!st->feed) return;
    if (lc->valid && lc->feed_gen == st->feed_gen &&
        lc->vp_w == L->list_vp.w && lc->font_h == bold->height) {
        return;
    }
    lc->valid = 1;
    lc->feed_gen = st->feed_gen;
    lc->vp_w = L->list_vp.w;
    lc->font_h = bold->height;
    for (int i = 0; i < story_count(st); i++) {
        int has_thumb = (st->feed->items[i].image_url[0] != '\0');
        int tx_off = has_thumb ? (9 + NEWS_THUMB_W + 9) : 10;
        int tw = L->list_vp.w - 10 - tx_off;
        wrap_2lines_fast(bold, tw, st->feed->items[i].title, lc->l1[i], lc->l2[i]);
    }
}

/** @brief Draw a thumbnail slot while its photo is unavailable. */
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

/** @brief Draw the visible cards using the cached headline lines. */
static void paint_story_list(news_state_t *st, tiku_surface_t *s,
                             const news_layout_t *L)
{
    const tiku_font_t *bold = tiku_font_bold();
    const tiku_font_t *sf = tiku_font_small();
    tiku_rgb_t border = tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_2);
    tiku_rgb_t sep = tiku_rgb_mix(TIKU_C_DOC, border, 100u);
    tiku_rgb_t quiet = tiku_dim(TIKU_C_TEXT, TIKU_C_DOC);
    tiku_rgb_t sel_bg = tiku_rgb_mix(TIKU_C_DOC, TIKU_C_SELECT, 40u);
    tiku_rgb_t thumb_bg = tiku_rgb_mix(TIKU_C_DOC, TIKU_C_PANEL, 120u);
    tiku_rect_t saved = s->clip;
    int first, last;

    if (rect_contains_rect(L->list_vp, saved)) {
        tiku_fill(s, saved, TIKU_C_DOC);
    } else {
        tiku_ui_sunken(s, L->list_well, TIKU_C_DOC);
    }
    tiku_clip_set(s, clip_isect(saved, L->list_vp));

    if (!st->feed) {
        const char *msg = (st->xfer_kind == XFER_FEED || st->parse_pending)
                              ? "Loading headlines..."
                              : "No stories";
        tiku_text_centered(s, tiku_font_plain(), L->list_vp, msg, quiet);
        tiku_clip_set(s, saved);
        return;
    }

    ensure_list_cache(st, L);
    list_visible_range(st, L, &first, &last);

    for (int i = first; i <= last; i++) {
        int cy = L->list_vp.y + i * NEWS_CARD_H - st->list_scroll;
        tiku_rect_t card = { L->list_vp.x, cy, L->list_vp.w, NEWS_CARD_H };
        int is_sel = (i == st->selected);
        int has_thumb = (st->feed->items[i].image_url[0] != '\0');
        int tx = card.x + 10;

        if (!rects_overlap(card, s->clip)) continue;

        if (is_sel) {
            tiku_fill(s, card, sel_bg);
            tiku_fill(s, (tiku_rect_t){ card.x, card.y + 3, 3, card.h - 6 },
                      TIKU_C_SELECT);
        }

        if (has_thumb) {
            tiku_rect_t tb = { card.x + 9, card.y + 13,
                               NEWS_THUMB_W, NEWS_THUMB_H };
            if (st->img_state[i] == IMG_READY && st->thumbs[i].px != NULL) {
                const tiku_image_t *th = &st->thumbs[i];
                tiku_rect_t dst = {
                    tb.x + (tb.w - th->w) / 2, tb.y + (tb.h - th->h) / 2,
                    th->w, th->h
                };
                if (th->w < tb.w || th->h < tb.h) {
                    tiku_fill(s, tb, thumb_bg);
                }
                tiku_paint_rgb_image(s, th->px, th->w, th->h, dst,
                                     clip_isect(s->clip, tb));
                tiku_frame(s, tb, border);
            } else {
                int loading = (st->img_state[i] == IMG_LOADING ||
                               st->img_state[i] == IMG_DECODING ||
                               st->img_state[i] == IMG_PENDING);
                draw_thumb_placeholder(s, tb, loading, border);
            }
            tx = tb.x + tb.w + 9;
        }

        if (st->list_cache.l1[i][0] != '\0') {
            tiku_text(s, bold, tx, card.y + 10 + bold->ascent,
                      st->list_cache.l1[i], TIKU_C_TEXT);
        }
        if (st->list_cache.l2[i][0] != '\0') {
            tiku_text(s, bold, tx, card.y + 10 + bold->height + 2 + bold->ascent,
                      st->list_cache.l2[i], TIKU_C_TEXT);
        }
        if (st->feed->items[i].published[0] != '\0') {
            tiku_text(s, sf, tx, card.y + card.h - 11,
                      st->feed->items[i].published, quiet);
        } else if (st->feed->items[i].author[0] != '\0') {
            tiku_text(s, sf, tx, card.y + card.h - 11,
                      st->feed->items[i].author, quiet);
        }
        tiku_hline(s, card.x + 8, card.y + card.h - 1, card.w - 16, sep);
    }

    tiku_clip_set(s, saved);
}

/** @brief Paint the feed, the selected article and the active controls. */
static void news_paint(void *state, uint32_t id, tiku_surface_t *s)
{
    news_state_t *st = state;
    news_layout_t L;
    tiku_rect_t full, saved, list_area, reader_area;
    tiku_rgb_t border = tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_2);
    tiku_rgb_t quiet = tiku_dim(TIKU_C_TEXT, TIKU_C_PANEL);
    const tiku_font_t *sf = tiku_font_small();
    int total_list, max_list, doc_max;

    (void)id;
    st->w = s->w;
    st->h = s->h;
    full = (tiku_rect_t){ 0, 0, s->w, s->h };
    saved = s->clip;
    compute_layout(st, &L);
    max_list = list_clamp_scroll(st, &L);

    list_area = (tiku_rect_t){
        L.list_well.x, L.list_well.y,
        (L.list_sb.x + L.list_sb.w) - L.list_well.x, L.list_well.h
    };
    reader_area = (tiku_rect_t){
        L.reader_well.x, L.reader_well.y,
        (L.reader_sb.x + L.reader_sb.w) - L.reader_well.x, L.reader_well.h
    };

    if (!rect_contains_rect(list_area, saved) &&
        !rect_contains_rect(reader_area, saved)) {
        tiku_ui_panel(s, full);
    }

    /* Optional Add Third-Party Source drawer (shown only when opened from menu). */
    if (st->add_open && rects_overlap(saved, L.r_add_bar)) {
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
    if (rects_overlap(saved, L.list_well)) {
        paint_story_list(st, s, &L);
    }
    if (rects_overlap(saved, L.list_sb)) {
        total_list = list_total_h(st);
        float pos = (max_list > 0)
                        ? (float)st->list_scroll / (float)max_list
                        : 0.0f;
        float frac = (total_list > L.list_vp.h && total_list > 0)
                         ? (float)L.list_vp.h / (float)total_list
                         : 1.0f;
        tiku_ui_scrollbar(s, L.list_sb, pos, frac, 0);
    }

    /* Right editorial article pane: reuse cached layout and paint visible slice. */
    if (rects_overlap(saved, L.reader_well) || rects_overlap(saved, L.reader_sb)) {
        ensure_art_cache(st, L.reader_vp);
        st->doc_total_h = st->art.total_h;
        doc_max = doc_clamp_scroll(st, &L);

        if (rects_overlap(saved, L.reader_well)) {
            paint_article_cached(st, s, &L);
            tiku_clip_set(s, saved);
        }
        if (rects_overlap(saved, L.reader_sb)) {
            float pos = (doc_max > 0)
                            ? (float)st->doc_scroll / (float)doc_max
                            : 0.0f;
            float frac = (st->doc_total_h > L.reader_vp.h && st->doc_total_h > 0)
                             ? (float)L.reader_vp.h / (float)st->doc_total_h
                             : 1.0f;
            tiku_ui_scrollbar(s, L.reader_sb, pos, frac, 0);
        }
    }

    /* Subtle bottom status strip. */
    if (rects_overlap(saved, L.status_bar)) {
        tiku_hline(s, 0, L.status_bar.y, s->w, border);
        tiku_text(s, sf, NEWS_PAD,
                  L.status_bar.y + (L.status_bar.h - sf->height) / 2 + sf->ascent,
                  st->status, quiet);
        if (st->feed) {
            char right_s[32];
            int rw;
            snprintf(right_s, sizeof right_s, "Story %d of %d",
                     st->selected + 1, story_count(st));
            rw = tiku_text_width(sf, right_s);
            tiku_text(s, sf, s->w - NEWS_PAD - rw,
                      L.status_bar.y + (L.status_bar.h - sf->height) / 2 + sf->ascent,
                      right_s, quiet);
        }
    }
}

/*---------------------------------------------------------------------------*/
/* MENU COMMANDS, INPUT AND LIFECYCLE                                        */
/*---------------------------------------------------------------------------*/

/** @brief Dispatch a command from the News or Sources menu. */
static int news_pick(void *state, uint32_t window, int command)
{
    news_state_t *st = state;

    (void)window;
    if (command == CMD_CLOSE) return 1;
    if (command == CMD_REFRESH) {
        if (st->xfer_kind == XFER_FEED || st->parse_pending) {
            cancel_xfer(st);
            (void)tiku_work_cancel(NEWS_WORK_PARSE_KEY);
            st->parse_pending = 0;
            st->feed_gen++;
            snprintf(st->status, sizeof st->status, "Stopped");
            st->art.valid = 0;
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

/** @brief Identify the source entry button at the pointer position. */
static int hit_drawer_btn(const news_layout_t *L, int x, int y)
{
    if (L->r_add_ok.w > 0 && pt_in(L->r_add_ok, x, y)) return NBTN_ADD_OK;
    if (L->r_add_cancel.w > 0 && pt_in(L->r_add_cancel, x, y)) {
        return NBTN_ADD_CANCEL;
    }
    return NBTN_NONE;
}

/** @brief Route keyboard and pointer input to the field or active pane. */
static int news_event(void *state, const tiku_event_t *ev)
{
    news_state_t *st = state;
    news_layout_t L;

    /* Cmd-W is the key the desktop sends for a close request. */
    if (ev->type == TIKU_EVENT_CLOSE ||
        (ev->type == TIKU_EVENT_KEY_DOWN && (ev->modifiers & TIKU_MOD_CMD) &&
         (ev->key == 'w' || ev->key == 'q'))) return 1;
    if (ev->type == TIKU_EVENT_RESIZE) {
        if (ev->x > 0 && ev->y > 0) {
            st->w = ev->x;
            st->h = ev->y;
        }
        request_redraw(st);
        return 0;
    }

    if (ev->type == TIKU_EVENT_POINTER_DOWN ||
        ev->type == TIKU_EVENT_WHEEL ||
        ev->type == TIKU_EVENT_KEY_DOWN) {
        note_interaction(st);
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
            int prev = st->list_scroll;
            int track = L.list_sb.h - 36;
            int rel = ev->y - (L.list_sb.y + 18);
            if (rel < 0) rel = 0;
            if (rel > track) rel = track;
            st->list_scroll = (rel * max_s) / track;
            st->list_sb_drag = 1;
            if (st->list_scroll != prev) redraw_list_pane(st, &L);
        }
        return 0;
    }
    if (ev->type == TIKU_EVENT_POINTER_MOVE && st->list_sb_drag) {
        int max_s = list_clamp_scroll(st, &L);
        note_interaction(st);
        if (max_s > 0 && L.list_sb.h > 36) {
            int prev = st->list_scroll;
            int track = L.list_sb.h - 36;
            int rel = ev->y - (L.list_sb.y + 18);
            if (rel < 0) rel = 0;
            if (rel > track) rel = track;
            st->list_scroll = (rel * max_s) / track;
            if (st->list_scroll != prev) redraw_list_pane(st, &L);
        }
        return 0;
    }
    if (ev->type == TIKU_EVENT_POINTER_UP && st->list_sb_drag) {
        st->list_sb_drag = 0;
        note_interaction(st);
        return 0;
    }

    /* Right article scrollbar drag. */
    if (ev->type == TIKU_EVENT_POINTER_DOWN && ev->button == 1 &&
        pt_in(L.reader_sb, ev->x, ev->y)) {
        int max_s = doc_clamp_scroll(st, &L);
        if (max_s > 0 && L.reader_sb.h > 36) {
            int prev = st->doc_scroll;
            int track = L.reader_sb.h - 36;
            int rel = ev->y - (L.reader_sb.y + 18);
            if (rel < 0) rel = 0;
            if (rel > track) rel = track;
            st->doc_scroll = (rel * max_s) / track;
            st->doc_sb_drag = 1;
            if (st->doc_scroll != prev) redraw_reader_pane(st, &L);
        }
        return 0;
    }
    if (ev->type == TIKU_EVENT_POINTER_MOVE && st->doc_sb_drag) {
        int max_s = doc_clamp_scroll(st, &L);
        note_interaction(st);
        if (max_s > 0 && L.reader_sb.h > 36) {
            int prev = st->doc_scroll;
            int track = L.reader_sb.h - 36;
            int rel = ev->y - (L.reader_sb.y + 18);
            if (rel < 0) rel = 0;
            if (rel > track) rel = track;
            st->doc_scroll = (rel * max_s) / track;
            if (st->doc_scroll != prev) redraw_reader_pane(st, &L);
        }
        return 0;
    }
    if (ev->type == TIKU_EVENT_POINTER_UP && st->doc_sb_drag) {
        st->doc_sb_drag = 0;
        note_interaction(st);
        return 0;
    }

    /* Wheel scroll over either pane. */
    if (ev->type == TIKU_EVENT_WHEEL) {
        if (pt_in(L.list_well, ev->x, ev->y)) {
            int prev = st->list_scroll;
            st->list_scroll -= ev->dy * 36;
            (void)list_clamp_scroll(st, &L);
            if (st->list_scroll != prev) redraw_list_pane(st, &L);
            return 0;
        }
        if (pt_in(L.reader_well, ev->x, ev->y)) {
            int prev = st->doc_scroll;
            st->doc_scroll -= ev->dy * 36;
            (void)doc_clamp_scroll(st, &L);
            if (st->doc_scroll != prev) redraw_reader_pane(st, &L);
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
        note_interaction(st);
        if (dy < -NEWS_DRAG_THRESH || dy > NEWS_DRAG_THRESH) {
            st->list_dragged = 1;
        }
        if (st->list_dragged) {
            int prev = st->list_scroll;
            st->list_scroll = st->list_down_scroll - dy;
            (void)list_clamp_scroll(st, &L);
            if (st->list_scroll != prev) redraw_list_pane(st, &L);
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
        note_interaction(st);
        if (!dragged && dy <= NEWS_TAP_SLOP && idx >= 0 &&
            idx < story_count(st)) {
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
        note_interaction(st);
        if (dy < -NEWS_DRAG_THRESH || dy > NEWS_DRAG_THRESH) {
            st->doc_dragged = 1;
        }
        if (st->doc_dragged) {
            int prev = st->doc_scroll;
            st->doc_scroll = st->doc_down_scroll - dy;
            (void)doc_clamp_scroll(st, &L);
            if (st->doc_scroll != prev) redraw_reader_pane(st, &L);
        }
        return 0;
    }
    if (ev->type == TIKU_EVENT_POINTER_UP && st->doc_down) {
        st->doc_down = 0;
        st->doc_dragged = 0;
        note_interaction(st);
        return 0;
    }

    /* Keyboard story and article navigation. */
    if (!st->add_focus && ev->type == TIKU_EVENT_KEY_DOWN) {
        if (ev->key == TIKU_KEY_DOWN && st->selected + 1 < story_count(st)) {
            select_story(st, st->selected + 1);
            return 0;
        }
        if (ev->key == TIKU_KEY_UP && st->selected > 0) {
            select_story(st, st->selected - 1);
            return 0;
        }
        if (ev->key == TIKU_KEY_PAGE_DOWN) {
            int prev = st->doc_scroll;
            st->doc_scroll += L.reader_vp.h - 40;
            (void)doc_clamp_scroll(st, &L);
            if (st->doc_scroll != prev) redraw_reader_pane(st, &L);
            return 0;
        }
        if (ev->key == TIKU_KEY_PAGE_UP) {
            int prev = st->doc_scroll;
            st->doc_scroll -= L.reader_vp.h - 40;
            (void)doc_clamp_scroll(st, &L);
            if (st->doc_scroll != prev) redraw_reader_pane(st, &L);
            return 0;
        }
    }

    if (ev->type == TIKU_EVENT_POINTER_DOWN && ev->button == 1 && st->add_focus) {
        sync_text_focus(st, 0);
        request_redraw(st);
    }
    return 0;
}

/** @brief Service pending redraws, response data and image requests. */
static void news_tick(void *state, int64_t now_us)
{
    news_state_t *st = state;

    st->last_now_us = now_us;
    if (st->interact_dirty) {
        st->interact_dirty = 0;
        st->interact_until_us = now_us + NEWS_INTERACT_QUIET_US;
    }

    if (st->xfer_kind != XFER_NONE) {
        if (now_us - st->last_poll_us < NEWS_POLL_US && now_us >= st->last_poll_us) {
            return;
        }
        st->last_poll_us = now_us;
        poll_xfer(st);
        return;
    }

    if (!st->feed || st->parse_pending || st->decode_pending) return;
    if (now_us - st->last_poll_us < NEWS_IDLE_POLL_US && now_us >= st->last_poll_us) {
        return;
    }
    st->last_poll_us = now_us;

    /* Selected story loads without waiting for the background pacing window. */
    if (st->selected >= 0 && st->selected < story_count(st) &&
        st->img_state[st->selected] == IMG_PENDING) {
        start_next_image_if_idle(st, 0);
        return;
    }

    /* Defer background thumbnails while scrolling/dragging or pacing CPU1. */
    if (surface_news_in_motion(now_us)) return;
    if (now_us < st->interact_until_us || now_us < st->next_img_allowed_us) {
        return;
    }
    start_next_image_if_idle(st, 1);
}

/** @brief Set up a reader session and open its window. */
static int news_start(void **state, const tiku_app_services_t *services)
{
    news_state_t *st = calloc(1u, sizeof *st);

    if (!st) return -1;
    st->services = services;
    st->session_gen = ++next_session_gen;
    if (st->session_gen == 0u) st->session_gen = ++next_session_gen;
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

/** @brief Retire the session and release its downloads and layout caches. */
static void news_stop(void *state)
{
    news_state_t *st = state;
    if (!st) return;
    st->feed_gen++;
    if (active_news == st) active_news = NULL;
    sync_text_focus(st, 0);
    cancel_xfer(st);
    (void)tiku_work_cancel(NEWS_WORK_PARSE_KEY);
    (void)tiku_work_cancel(NEWS_WORK_IMG_KEY);
    clear_images(st);
    free(st->feed);
    free(st->art.lines);
    free(st);
}

void surface_news_open_feed(const char *url)
{
    surface_news_open_story(url, NULL);
}

void surface_news_open_story(const char *feed_url, const char *story_title)
{
    if (story_title && story_title[0] != '\0') {
        snprintf(pending_story_title, sizeof pending_story_title, "%s",
                 story_title);
    } else {
        pending_story_title[0] = '\0';
    }
    if (!feed_url || feed_url[0] == '\0') return;
    if (active_news != NULL) {
        if (active_news->services && active_news->services->raise_window &&
            active_news->id) {
            (void)active_news->services->raise_window(
                active_news->services->ctx, active_news->id);
        }
        if (active_news->feed && active_news->active_feed >= 0 &&
            active_news->active_feed < active_news->feed_count &&
            strcmp(active_news->feeds[active_news->active_feed].url,
                   feed_url) == 0) {
            if (pending_story_title[0] != '\0') {
                for (int i = 0; i < story_count(active_news); i++) {
                    if (strcmp(active_news->feed->items[i].title,
                               pending_story_title) == 0) {
                        select_story(active_news, i);
                        break;
                    }
                }
                pending_story_title[0] = '\0';
            }
            return;
        }
        tiku_field_start(&active_news->add_field, feed_url);
        commit_add_feed(active_news);
        return;
    }
    snprintf(pending_feed_url, sizeof pending_feed_url, "%s", feed_url);
}

int surface_news_is_loading(void)
{
    return (active_news != NULL &&
            (active_news->xfer_kind != XFER_NONE ||
             active_news->parse_pending ||
             active_news->decode_pending)) ? 1 : 0;
}

void surface_news_reading(surface_news_reading_t *out)
{
    static const uint8_t photo[] = {
        [IMG_NONE] = SURFACE_NEWS_PHOTO_IDLE, [IMG_PENDING] = SURFACE_NEWS_PHOTO_LOADING,
        [IMG_LOADING] = SURFACE_NEWS_PHOTO_LOADING, [IMG_DECODING] = SURFACE_NEWS_PHOTO_LOADING,
        [IMG_READY] = SURFACE_NEWS_PHOTO_READY, [IMG_FAILED] = SURFACE_NEWS_PHOTO_ERROR
    };
    const news_state_t *st = active_news;
    const news_art_cache_t *c;

    *out = (surface_news_reading_t){ .article = -1, .anchor_line = -1 };
    if (!st || st->selected < 0 || st->selected >= story_count(st)) return;
    c = &st->art;
    out->article = st->selected;
    out->scroll_y = st->doc_scroll;
    out->photo_state = photo[st->img_state[st->selected]];
    /* The layout is the cached one, which a paint or doc_clamp_scroll() builds;
     * a story not yet laid out has none. */
    if (!c->valid || c->feed_gen != st->feed_gen || c->item_idx != st->selected) return;
    out->photo_h = c->hero_kind == 1 ? c->hero_h : 0;
    for (int i = 0; i < c->line_count; i++) {
        int top = NEWS_ART_TOP + c->lines[i].y - st->doc_scroll;

        if (top + c->lines[i].line_h > 0) {
            out->anchor_line = i;
            out->anchor_y = top;
            break;
        }
    }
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
