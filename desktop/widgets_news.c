/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * widgets_news.c - News headlines
 *
 * Displays stories in a floating window using the feed parsing and image
 * operations shared with News.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "widgets_news.h"
#include "browser_http.h"
#include "news.h"
#include "rss_feed.h"
#include "tiku_iconpaint.h"
#include "tiku_image.h"
#include "tiku_work.h"
#include "timezone.h"
#include "widgets_util.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <time.h>

/*---------------------------------------------------------------------------*/
/* EXTERNAL DECLARATIONS                                                     */
/*---------------------------------------------------------------------------*/

/*
 * The widget shares the source list and parsers with News. A tap on the
 * lead story or one of the following headlines opens it in the reader.
 * Settings and /surface/widgets/news control the source and refresh rate.
 *
 * While the widget is open it fetches the sources of the list that are not
 * shown and keeps a copy of each: the stories and the lead story's photo.
 * A copy is fetched in one transfer at a time, when the widget and the
 * shared HTTP client have been idle for NWG_SYNC_GAP_S, and with a refresh
 * interval set it is fetched again when it is older than the interval. A
 * step to a source with a copy shows the copy before any transfer. Closing
 * the widget frees the copies.
 */

extern uint32_t tiku_app_http_start_stream(const char *url) __attribute__((weak));
extern void     tiku_app_http_poll(uint32_t req_id, tiku_app_http_status_t *out)
    __attribute__((weak));
extern void     tiku_app_http_cancel(uint32_t req_id) __attribute__((weak));
extern int      surface_sync_app_http_busy(void) __attribute__((weak));
extern int      surface_fixture_armed(void) __attribute__((weak));
extern int      tiku_posix_open(const char *path, int flags, ...) __attribute__((weak));
extern ssize_t  tiku_posix_read(int fd, void *buf, size_t n) __attribute__((weak));
extern ssize_t  tiku_posix_write(int fd, const void *buf, size_t n) __attribute__((weak));
extern int      tiku_posix_close(int fd) __attribute__((weak));

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

#define NWG_W               352
#define NWG_OUTER_PAD       6
#define NWG_CARD_PAD        12
#define NWG_MAST_H          34
#define NWG_HERO_H          114
#define NWG_PHOTO_W         136
#define NWG_PHOTO_H         90
#define NWG_COMPACT_ROWS    3
#define NWG_LARGE_ROWS_MAX  8
#define NWG_ROW_H           54
#define NWG_ROW_H_MIN       50
#define NWG_ROW_H_MAX       66
#define NWG_ROW_MARK_W      3
#define NWG_ROW_INDENT      11
#define NWG_BASE_H          (2 * NWG_OUTER_PAD + NWG_MAST_H + NWG_HERO_H + 6)
#define NWG_H               (NWG_BASE_H + NWG_COMPACT_ROWS * NWG_ROW_H)
#define NWG_HERO_LINES_MAX  4
#define NWG_LEAD_PAD        10
#define NWG_LEAD_GAP        6
#define NWG_LEAD_TITLE_MAX  3
#define NWG_LEAD_BODY_MAX   3
#define NWG_LEAD_BODY_MIN   32u
#define NWG_ROW_LINES_MAX   2

#define NWG_POLL_US         30000
#define NWG_IDLE_POLL_US    200000
#define NWG_IMG_CACHE_MAX   4
#define NWG_RETRY_MIN_SEC   15u
#define NWG_RETRY_MAX_SEC   60u
#define NWG_PREEMPT_DELAY_S 5u
#define NWG_SYNC_GAP_S      2u
#define NWG_SYNC_RETRY_MIN_S 30u
#define NWG_SYNC_RETRY_MAX_S 900u
#define NWG_SRC_PAD         8
#define NWG_SRC_GAP         6
#define NWG_SRC_GLYPH_W     11
#define NWG_SRC_GLYPH_H     10
#define NWG_LIT_US          200000
#define NWG_WORK_PARSE_KEY  "news-w-parse"
#define NWG_WORK_IMG_KEY    "news-w-img"

static const char nwg_store_path[] = "/data/ts/news_widget";

/*---------------------------------------------------------------------------*/
/* PRIVATE TYPES                                                             */
/*---------------------------------------------------------------------------*/

typedef enum {
    NWG_XFER_NONE = 0,
    NWG_XFER_FEED,      /**< The shown source's stories */
    NWG_XFER_IMG,       /**< A photo of the shown source */
    NWG_XFER_SYNC_FEED, /**< The stories of nwg_sync_url, a source not shown */
    NWG_XFER_SYNC_IMG   /**< The lead photo of that source */
} nwg_xfer_t;

typedef enum {
    NWG_IMG_NONE = 0,
    NWG_IMG_PENDING,
    NWG_IMG_LOADING,
    NWG_IMG_DECODING,
    NWG_IMG_READY,
    NWG_IMG_FAILED
} nwg_img_state_t;

enum {
    NWG_HIT_NONE = 0,
    NWG_HIT_SOURCE,
    NWG_HIT_SIZE,
    NWG_HIT_HERO,
    NWG_HIT_ROW0 = 10
};

typedef struct {
    tiku_rect_t card;
    tiku_rect_t source_btn;
    int         source_label_w; /**< Room for the source's name in the button */
    tiku_rect_t mast_right;
    tiku_rect_t size_btn;
    tiku_rect_t size_hit;
    int         mast_sep_y;
    int         lead_text;    /**< The lead story has no photo box */
    tiku_rect_t hero_card;
    tiku_rect_t photo_box;
    int         hero_sep_y;
    int         visible_rows;
    tiku_rect_t rows[NWG_LARGE_ROWS_MAX];
} nwg_layout_t;

typedef struct {
    int      valid;
    uint32_t feed_gen;
    int      featured;
    int      font_h;
    int      lead_text;       /**< Wrapped for a lead without a photo */
    int      lead_h;          /**< Height of that lead story */
    int      hero_lines;
    char     hero_title[NWG_HERO_LINES_MAX][128];
    int      body_lines;
    char     body[NWG_LEAD_BODY_MAX][128];
    int      rows_valid;
    int      row_cap;
    int      row_count;
    int      row_idx[NWG_LARGE_ROWS_MAX];
    int      row_lines[NWG_LARGE_ROWS_MAX];
    char     row_text[NWG_LARGE_ROWS_MAX][NWG_ROW_LINES_MAX][128];
} nwg_text_cache_t;

typedef struct {
    char title[SURFACE_RSS_TITLE_MAX];
    char image_url[SURFACE_RSS_IMG_URL_MAX];
    char published[SURFACE_RSS_DATE_MAX];
    char summary[SURFACE_RSS_SUMMARY_MAX];
} nwg_item_t;

typedef struct {
    int        item_count;
    nwg_item_t items[SURFACE_RSS_ITEMS_MAX];
} nwg_feed_t;

/** @brief A source of the TikuNews list and the copy kept of it while
 *         another source is shown. */
typedef struct {
    char            url[SURFACE_RSS_LINK_MAX];
    nwg_feed_t     *feed;        /**< Its stories; NULL without a copy */
    int             featured;    /**< The lead story's index in @c feed */
    tiku_image_t    photo;       /**< The lead photo when READY */
    nwg_img_state_t photo_state; /**< NONE, PENDING, READY or FAILED */
    char            updated[16]; /**< Local time of the fetch */
    int64_t         fetched_us;  /**< Tick time of the fetch */
    int64_t         retry_us;    /**< No transfer for it before this time */
    uint32_t        retry_sec;   /**< Delay after its last failed fetch */
} nwg_source_t;

typedef struct {
    uint32_t     session_gen;
    uint32_t     feed_gen;
    int          sync;        /**< For nwg_sync_url, not the shown source */
    uint32_t     sync_gen;
    uint8_t     *raw;
    size_t       raw_len;
    uint16_t     status_code;
    char         base_url[SURFACE_RSS_LINK_MAX];
    nwg_feed_t  *out_feed;
    int          ok;
} nwg_parse_job_t;

typedef struct {
    uint32_t     session_gen;
    uint32_t     feed_gen;
    int          sync;        /**< For nwg_sync_url, not the shown source */
    uint32_t     sync_gen;
    int          item_idx;
    tiku_rgb_t   bg_rgb;
    uint8_t     *raw;
    size_t       raw_len;
    tiku_image_t photo;
    int          ok;
} nwg_img_job_t;

/*---------------------------------------------------------------------------*/
/* WIDGET STATE                                                              */
/*---------------------------------------------------------------------------*/

static tiku_workspace_t *nwg_ws;
static tiku_window_t    *nwg_win;
static int              *nwg_dirty;
static tiku_rect_t       nwg_area;
static wmore_drag_t      nwg_drag;
static int               nwg_press_hit;
static int               nwg_lit_hit;       /**< Button shown pressed after its tap */
static int64_t           nwg_lit_until;     /**< When it goes out; 0 until painted */

static int               nwg_cfg_loaded;
static char              nwg_url[SURFACE_RSS_LINK_MAX];
static char              nwg_label[32];
static uint16_t          nwg_refresh_min = 15u;
static int               nwg_large;
static int               nwg_open_news;     /**< A tapped headline opens TikuNews */
static char              nwg_src_place[24]; /**< "2/6": the source's place in the list */

static uint32_t          nwg_session_gen;
static uint32_t          nwg_feed_gen;
static int               nwg_has_feed;
static nwg_feed_t       *nwg_feed;
static int               nwg_featured;
static char              nwg_updated[16];
static int64_t           nwg_fetched_us;    /**< Tick time the shown feed arrived */
static char              nwg_status[80];
static char              nwg_error[128];

static tiku_image_t      nwg_imgs[SURFACE_RSS_ITEMS_MAX];
static nwg_img_state_t   nwg_img_state[SURFACE_RSS_ITEMS_MAX];
static int               nwg_img_loaded_count;

static nwg_xfer_t        nwg_xfer_kind;
static int               nwg_xfer_item = -1;
static uint32_t          nwg_req_id;
static surface_news_body_t nwg_body;
static int               nwg_parse_pending;
static int               nwg_decode_pending;

static nwg_source_t      nwg_sources[SURFACE_NEWS_FEEDS_MAX];
static int               nwg_source_n;
static int               nwg_source_cur = -1; /**< The shown source; -1 off the list */
static char              nwg_sync_url[SURFACE_RSS_LINK_MAX];
static uint32_t          nwg_sync_gen;
static int               nwg_sync_pending;  /**< A job for nwg_sync_url is posted */
static int64_t           nwg_last_work_us;  /**< Last tick with a transfer or a job */

static int64_t           nwg_last_poll_us;
static int64_t           nwg_next_fetch_us;
static int64_t           nwg_next_img_us;
static int64_t           nwg_last_now_us;
static uint32_t          nwg_pending_delay_s;
static uint32_t          nwg_retry_sec;

static nwg_text_cache_t  nwg_cache;

/*---------------------------------------------------------------------------*/
/* SHARED HTTP TRANSPORT AND PERSISTENCE                                     */
/*---------------------------------------------------------------------------*/

/** @brief Start the selected feed or image request. */
static uint32_t nwg_http_start(const char *url)
{
    const surface_news_http_ops_t *ops = NULL;
    void *ctx = NULL;

    surface_news_get_http_ops(&ops, &ctx);
    if (ops && ops->start_stream) return ops->start_stream(ctx, url);
    if ((uintptr_t)tiku_app_http_start_stream != 0u) {
        return tiku_app_http_start_stream(url);
    }
    return 0u;
}

/** @brief Read the status of the current HTTP operation. */
static void nwg_http_poll(uint32_t req_id, tiku_app_http_status_t *out)
{
    const surface_news_http_ops_t *ops = NULL;
    void *ctx = NULL;

    surface_news_get_http_ops(&ops, &ctx);
    if (ops && ops->poll) {
        ops->poll(ctx, req_id, out);
        return;
    }
    if ((uintptr_t)tiku_app_http_poll != 0u) {
        tiku_app_http_poll(req_id, out);
        return;
    }
    memset(out, 0, sizeof *out);
}

/** @brief Cancel a request through the active HTTP provider. */
static void nwg_http_cancel(uint32_t req_id)
{
    const surface_news_http_ops_t *ops = NULL;
    void *ctx = NULL;

    surface_news_get_http_ops(&ops, &ctx);
    if (ops && ops->cancel) {
        ops->cancel(ctx, req_id);
        return;
    }
    if ((uintptr_t)tiku_app_http_cancel != 0u) {
        tiku_app_http_cancel(req_id);
    }
}

/** @brief Mark the News widget for repainting. */
static void nwg_redraw(void)
{
    wmore_redraw(nwg_win, nwg_dirty);
}

/** @brief Format the local update time for the status line. */
static void nwg_format_now_hhmm(char *out, size_t cap)
{
    time_t now = time(NULL);

    if (!out || cap < 6u) return;
    if (now < 1700000000L) {
        out[0] = '\0';
        return;
    }
    surface_tz_format_hm((uint32_t)now, out, cap);
}

/** @brief Store the feed choice and automatic refresh settings. */
static void nwg_cfg_save(void)
{
    char buf[480];
    int n, fd;

    if ((uintptr_t)tiku_posix_open == 0u ||
        (uintptr_t)tiku_posix_write == 0u ||
        (uintptr_t)tiku_posix_close == 0u) {
        return;
    }
    n = snprintf(buf, sizeof buf,
                 "url=%s\nrefresh_min=%u\nlarge=%d\nopen_news=%d\n",
                 nwg_url, (unsigned)nwg_refresh_min, nwg_large ? 1 : 0,
                 nwg_open_news ? 1 : 0);
    if (n <= 0 || (size_t)n >= sizeof buf) return;
    fd = tiku_posix_open(nwg_store_path, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) return;
    (void)tiku_posix_write(fd, buf, (size_t)n);
    (void)tiku_posix_close(fd);
}

/** @brief Write the place of source @p idx in a list of @p n: "2/6" for
 *         the second of six, nothing for a list of one or no place. */
static void nwg_set_source_place(int idx, int n)
{
    nwg_src_place[0] = '\0';
    if (idx >= 0 && idx < n && n > 1) {
        snprintf(nwg_src_place, sizeof nwg_src_place, "%d/%d", idx + 1, n);
    }
}

/** @brief Free the copy kept of @p src. */
static void nwg_source_drop(nwg_source_t *src)
{
    free(src->feed);
    src->feed = NULL;
    tiku_image_free(&src->photo);
    src->photo_state = NWG_IMG_NONE;
    src->updated[0] = '\0';
    src->fetched_us = 0;
    src->retry_us = 0;
    src->retry_sec = 0u;
}

/**
 * @brief The first source of the list with address @p url, or NULL.
 *
 * An address the list has twice keeps one copy, at its first place.
 */
static nwg_source_t *nwg_source_find(const char *url)
{
    for (int i = 0; i < nwg_source_n; i++) {
        if (strcmp(nwg_sources[i].url, url) == 0) return &nwg_sources[i];
    }
    return NULL;
}

/** @brief Nonzero when @p url is an address of the list @p feeds. */
static int nwg_listed(const surface_news_feed_entry_t *feeds, int n,
                      const char *url)
{
    for (int i = 0; i < n; i++) {
        if (strcmp(feeds[i].url, url) == 0) return 1;
    }
    return 0;
}

/**
 * @brief Make nwg_sources the list @p feeds of @p n sources.
 *
 * A source that stays on the list keeps its copy, at its new place when
 * the place changed, and the copy of one that left the list is freed.
 *
 * @param shown  The shown source's place, or -1 for the first source with
 *               the widget's address
 */
static void nwg_sources_set(const surface_news_feed_entry_t *feeds, int n,
                            int shown)
{
    nwg_source_t moved;

    if (n > SURFACE_NEWS_FEEDS_MAX) n = SURFACE_NEWS_FEEDS_MAX;
    for (int i = 0; i < n; i++) {
        int k = i;

        while (k < SURFACE_NEWS_FEEDS_MAX &&
               strcmp(nwg_sources[k].url, feeds[i].url) != 0) {
            k++;
        }
        if (k == i) continue;
        moved = nwg_sources[i];
        if (k < SURFACE_NEWS_FEEDS_MAX) {
            nwg_sources[i] = nwg_sources[k];
            nwg_sources[k] = moved;
            continue;
        }
        /* A source new to the list. What stood in its place moves further
         * on, to a free place or to the place of a source that left the
         * list. */
        for (k = i + 1; k < SURFACE_NEWS_FEEDS_MAX; k++) {
            if (!nwg_listed(feeds, n, nwg_sources[k].url)) break;
        }
        if (k < SURFACE_NEWS_FEEDS_MAX) {
            nwg_source_drop(&nwg_sources[k]);
            nwg_sources[k] = moved;
        } else {
            nwg_source_drop(&moved);
        }
        memset(&nwg_sources[i], 0, sizeof nwg_sources[i]);
        snprintf(nwg_sources[i].url, sizeof nwg_sources[i].url, "%s",
                 feeds[i].url);
    }
    for (int k = n; k < SURFACE_NEWS_FEEDS_MAX; k++) {
        nwg_source_drop(&nwg_sources[k]);
        nwg_sources[k].url[0] = '\0';
    }
    nwg_source_n = n;

    for (int i = 0; i < n && shown < 0; i++) {
        if (strcmp(nwg_sources[i].url, nwg_url) == 0) shown = i;
    }
    nwg_source_cur = shown;
    nwg_set_source_place(shown, n);
}

/**
 * @brief Read the TikuNews source list.
 *
 * It is read when the source is set, when the widget opens and when
 * TikuNews hands over a feed. An address that is not in the list has no
 * place in it and keeps no copy.
 */
static void nwg_load_sources(void)
{
    surface_news_feed_entry_t feeds[SURFACE_NEWS_FEEDS_MAX];
    int n = surface_news_load_feeds(feeds, SURFACE_NEWS_FEEDS_MAX);

    nwg_sources_set(feeds, n, -1);
}

/** @brief Read the saved settings over the defaults. */
static void nwg_load_cfg(void)
{
    const surface_news_feed_entry_t *def;
    char buf[480];
    ssize_t got;
    int fd;

    def = surface_news_builtin_feed(0);
    if (def) {
        snprintf(nwg_url, sizeof nwg_url, "%s", def->url);
        snprintf(nwg_label, sizeof nwg_label, "%s", def->label);
    } else {
        nwg_url[0] = '\0';
        snprintf(nwg_label, sizeof nwg_label, "News");
    }
    nwg_refresh_min = 15u;
    nwg_large = 0;
    nwg_open_news = 0;

    if ((uintptr_t)tiku_posix_open == 0u ||
        (uintptr_t)tiku_posix_read == 0u ||
        (uintptr_t)tiku_posix_close == 0u) {
        return;
    }
    fd = tiku_posix_open(nwg_store_path, O_RDONLY);
    if (fd < 0) return;
    got = tiku_posix_read(fd, buf, sizeof buf - 1u);
    (void)tiku_posix_close(fd);
    if (got <= 0) return;
    buf[got] = '\0';

    char *line = buf;
    while (*line != '\0') {
        char *nl = strchr(line, '\n');
        if (nl) *nl = '\0';
        size_t len = strlen(line);
        while (len > 0u && (line[len - 1u] == '\r' || line[len - 1u] == ' ')) {
            line[--len] = '\0';
        }
        if (strncmp(line, "url=", 4u) == 0 && line[4] != '\0') {
            surface_browser_url_t parsed;
            if (surface_browser_url_parse(line + 4, &parsed) &&
                (parsed.scheme == SURFACE_BROWSER_SCHEME_HTTP ||
                 parsed.scheme == SURFACE_BROWSER_SCHEME_HTTPS)) {
                snprintf(nwg_url, sizeof nwg_url, "%s", line + 4);
                surface_news_resolve_label(nwg_url, nwg_label, sizeof nwg_label);
            }
        } else if (strncmp(line, "refresh_min=", 12u) == 0) {
            int mins = atoi(line + 12);
            if (mins == 0 || mins == 15 || mins == 30) {
                nwg_refresh_min = (uint16_t)mins;
            }
        } else if (strncmp(line, "large=", 6u) == 0) {
            nwg_large = (atoi(line + 6) != 0) ? 1 : 0;
        } else if (strncmp(line, "open_news=", 10u) == 0) {
            nwg_open_news = (atoi(line + 10) != 0) ? 1 : 0;
        }
        if (!nl) break;
        line = nl + 1;
    }
}

/** @brief Read the widget settings before their first use. */
static void nwg_ensure_cfg(void)
{
    if (nwg_cfg_loaded) return;
    nwg_cfg_loaded = 1;
    nwg_load_cfg();
}

/*---------------------------------------------------------------------------*/
/* TRANSFER, IMAGE CACHE AND WORKER-THREAD JOBS                              */
/*---------------------------------------------------------------------------*/

/** @brief Release the cached photos associated with the feed. */
static void nwg_clear_images(void)
{
    for (int i = 0; i < SURFACE_RSS_ITEMS_MAX; i++) {
        tiku_image_free(&nwg_imgs[i]);
        nwg_img_state[i] = NWG_IMG_NONE;
    }
    nwg_img_loaded_count = 0;
}

/** @brief Stop the active request and release its response buffer. */
static void nwg_cancel_xfer(void)
{
    if (nwg_req_id != 0u) {
        nwg_http_cancel(nwg_req_id);
        nwg_req_id = 0u;
    }
    if (nwg_xfer_kind == NWG_XFER_IMG && nwg_feed && nwg_xfer_item >= 0 &&
        nwg_xfer_item < nwg_feed->item_count &&
        nwg_img_state[nwg_xfer_item] == NWG_IMG_LOADING) {
        nwg_img_state[nwg_xfer_item] = NWG_IMG_PENDING;
    }
    nwg_xfer_kind = NWG_XFER_NONE;
    nwg_xfer_item = -1;
    free(nwg_body.data);
    nwg_body = (surface_news_body_t){0};
}

/** @brief Stop the transfer and the posted jobs, for the shown source and
 *         for the others. */
static void nwg_stop_work(void)
{
    nwg_cancel_xfer();
    (void)tiku_work_cancel(NWG_WORK_PARSE_KEY);
    (void)tiku_work_cancel(NWG_WORK_IMG_KEY);
    nwg_parse_pending = 0;
    nwg_decode_pending = 0;
    nwg_sync_pending = 0;
    nwg_sync_gen++;
}

/** @brief Nonzero while the shown source's stories are in transfer or
 *         being parsed. */
static int nwg_feed_busy(void)
{
    return nwg_xfer_kind == NWG_XFER_FEED || nwg_parse_pending;
}

/** @brief Update the caption after a request completes. */
static void nwg_update_idle_status(void)
{
    if (!nwg_has_feed || !nwg_feed) return;
    if (nwg_updated[0] != '\0') {
        snprintf(nwg_status, sizeof nwg_status, "%d stories \xC2\xB7 %s",
                 nwg_feed->item_count, nwg_updated);
    } else {
        snprintf(nwg_status, sizeof nwg_status, "%d stories",
                 nwg_feed->item_count);
    }
}

/**
 * @brief Free a cached photo other than the featured image if space is
 *        needed.
 */
static void nwg_evict_if_full(void)
{
    int victim = -1;

    if (!nwg_feed || nwg_img_loaded_count < NWG_IMG_CACHE_MAX) return;
    for (int i = nwg_feed->item_count - 1; i >= 0; i--) {
        if (i == nwg_featured) continue;
        if (nwg_img_state[i] == NWG_IMG_READY) {
            victim = i;
            break;
        }
    }
    if (victim >= 0) {
        tiku_image_free(&nwg_imgs[victim]);
        nwg_img_state[victim] = NWG_IMG_PENDING;
        if (nwg_img_loaded_count > 0) nwg_img_loaded_count--;
    }
}

/** @brief Record that story @p idx gets no photo and repaint the lead. */
static void nwg_photo_failed(int idx)
{
    nwg_img_state[idx] = NWG_IMG_FAILED;
    if (idx == nwg_featured) nwg_redraw();
}

/** @brief Whether the lead story has a photo or is waiting for one. */
static int nwg_lead_has_photo(void)
{
    nwg_img_state_t st;

    if (!nwg_has_feed || !nwg_feed || nwg_featured < 0 ||
        nwg_featured >= nwg_feed->item_count) {
        return 0;
    }
    st = nwg_img_state[nwg_featured];
    return st != NWG_IMG_NONE && st != NWG_IMG_FAILED;
}

/** @brief Request the lead photo if it is missing from the cache. */
static void nwg_start_featured_image_if_needed(void)
{
    uint32_t id;

    if (!nwg_has_feed || !nwg_feed || nwg_xfer_kind != NWG_XFER_NONE ||
        nwg_parse_pending || nwg_decode_pending || nwg_sync_pending ||
        surface_news_in_motion(nwg_last_now_us)) {
        return;
    }
    if (nwg_featured < 0 || nwg_featured >= nwg_feed->item_count) return;
    if (nwg_img_state[nwg_featured] != NWG_IMG_PENDING) return;
    if (nwg_feed->items[nwg_featured].image_url[0] == '\0') {
        nwg_img_state[nwg_featured] = NWG_IMG_NONE;
        return;
    }
    nwg_evict_if_full();
    id = nwg_http_start(nwg_feed->items[nwg_featured].image_url);
    if (id == 0u) {
        nwg_photo_failed(nwg_featured);
        return;
    }
    nwg_xfer_kind = NWG_XFER_IMG;
    nwg_xfer_item = nwg_featured;
    nwg_req_id = id;
    nwg_img_state[nwg_featured] = NWG_IMG_LOADING;
}

/** @brief Retain a relative delay until the first clock sample arrives. */
static void nwg_schedule_delay(uint32_t delay_sec)
{
    if (delay_sec == 0u) {
        nwg_next_fetch_us = 0;
        nwg_pending_delay_s = 0u;
        return;
    }
    if (nwg_last_now_us > 0) {
        nwg_next_fetch_us = nwg_last_now_us + (int64_t)delay_sec * 1000000LL;
        nwg_pending_delay_s = 0u;
    } else {
        nwg_next_fetch_us = 0;
        nwg_pending_delay_s = delay_sec;
    }
}

/** @brief Compute the next poll from the configured interval. */
static void nwg_schedule_next_refresh(void)
{
    if (nwg_refresh_min > 0u) {
        nwg_schedule_delay((uint32_t)nwg_refresh_min * 60u);
    } else {
        nwg_schedule_delay(0u);
    }
}

/** @brief Set the retry time after a failed request. */
static void nwg_schedule_retry(void)
{
    uint32_t delay;

    if (nwg_retry_sec == 0u) {
        delay = NWG_RETRY_MIN_SEC;
    } else {
        delay = nwg_retry_sec * 2u;
        if (delay > NWG_RETRY_MAX_SEC) delay = NWG_RETRY_MAX_SEC;
    }
    nwg_retry_sec = delay;
    if (!nwg_has_feed || nwg_refresh_min > 0u) {
        nwg_schedule_delay(delay);
    } else {
        nwg_schedule_delay(0u);
    }
}

/** @brief Copy the supplied feed into widget storage. */
static void nwg_copy_rss_feed(const surface_rss_feed_t *src, nwg_feed_t *dst)
{
    int count;

    if (!src || !dst) return;
    count = src->item_count;
    if (count > SURFACE_RSS_ITEMS_MAX) count = SURFACE_RSS_ITEMS_MAX;
    dst->item_count = count;
    for (int i = 0; i < count; i++) {
        snprintf(dst->items[i].title, sizeof dst->items[i].title, "%s",
                 src->items[i].title);
        snprintf(dst->items[i].image_url, sizeof dst->items[i].image_url, "%s",
                 src->items[i].image_url);
        snprintf(dst->items[i].published, sizeof dst->items[i].published, "%s",
                 src->items[i].published);
        snprintf(dst->items[i].summary, sizeof dst->items[i].summary, "%s",
                 src->items[i].summary);
    }
}

/** @brief The lead story of @p feed: its first story, or the first of the
 *         next four with a photo when the first has none. */
static int nwg_pick_featured(const nwg_feed_t *feed)
{
    if (feed->items[0].image_url[0] == '\0') {
        for (int i = 1; i < feed->item_count && i < 5; i++) {
            if (feed->items[i].image_url[0] != '\0') return i;
        }
    }
    return 0;
}

/** @brief Update the headlines and featured story from a parsed feed. */
static void nwg_apply_parsed_feed(nwg_feed_t *incoming)
{
    int new_featured;
    tiku_image_t kept_img;
    int kept_ready = 0;

    memset(&kept_img, 0, sizeof kept_img);
    if (!incoming || incoming->item_count <= 0) {
        free(incoming);
        return;
    }
    new_featured = nwg_pick_featured(incoming);

    /* Reuse the decoded hero photo only when the highlighted story's photo URL
     * did not change; otherwise fetch and decode the new highlighted photo. */
    if (nwg_has_feed && nwg_feed && nwg_featured >= 0 &&
        nwg_featured < nwg_feed->item_count &&
        nwg_img_state[nwg_featured] == NWG_IMG_READY &&
        nwg_imgs[nwg_featured].px != NULL &&
        incoming->items[new_featured].image_url[0] != '\0' &&
        strcmp(nwg_feed->items[nwg_featured].image_url,
               incoming->items[new_featured].image_url) == 0) {
        kept_img = nwg_imgs[nwg_featured];
        nwg_imgs[nwg_featured].px = NULL;
        kept_ready = 1;
    }

    nwg_clear_images();
    free(nwg_feed);
    nwg_feed = incoming;
    nwg_has_feed = 1;
    nwg_featured = new_featured;
    nwg_error[0] = '\0';
    nwg_retry_sec = 0u;
    nwg_next_img_us = 0;
    nwg_cache.valid = 0;
    nwg_format_now_hhmm(nwg_updated, sizeof nwg_updated);
    nwg_fetched_us = nwg_last_now_us;

    for (int i = 0; i < nwg_feed->item_count; i++) {
        nwg_img_state[i] = (nwg_feed->items[i].image_url[0] != '\0')
                               ? NWG_IMG_PENDING : NWG_IMG_NONE;
    }
    if (kept_ready) {
        nwg_imgs[nwg_featured] = kept_img;
        nwg_img_state[nwg_featured] = NWG_IMG_READY;
        nwg_img_loaded_count = 1;
    }

    nwg_update_idle_status();
    nwg_schedule_next_refresh();
    nwg_redraw();
}

/**
 * @brief Keep @p incoming as the copy of @p src, a source that is not
 *        shown.
 *
 * The copy's photo stays when the lead story's photo address is the same;
 * a different lead photo is fetched after the stories.
 */
static void nwg_source_keep(nwg_source_t *src, nwg_feed_t *incoming)
{
    int featured = nwg_pick_featured(incoming);
    const char *img = incoming->items[featured].image_url;

    if (!(src->feed && src->photo_state == NWG_IMG_READY && img[0] != '\0' &&
          strcmp(src->feed->items[src->featured].image_url, img) == 0)) {
        tiku_image_free(&src->photo);
        src->photo_state = img[0] != '\0' ? NWG_IMG_PENDING : NWG_IMG_NONE;
    }
    free(src->feed);
    src->feed = incoming;
    src->featured = featured;
    src->fetched_us = nwg_last_now_us;
    src->retry_us = 0;
    src->retry_sec = 0u;
    nwg_format_now_hhmm(src->updated, sizeof src->updated);
}

/** @brief Put off the next fetch of @p src after a failed one: by
 *         NWG_SYNC_RETRY_MIN_S, then by twice the last delay up to
 *         NWG_SYNC_RETRY_MAX_S. The copy it has stays. */
static void nwg_sync_failed(nwg_source_t *src)
{
    uint32_t delay = src->retry_sec == 0u ? NWG_SYNC_RETRY_MIN_S
                                          : src->retry_sec * 2u;

    if (delay > NWG_SYNC_RETRY_MAX_S) delay = NWG_SYNC_RETRY_MAX_S;
    src->retry_sec = delay;
    src->retry_us = nwg_last_now_us + (int64_t)delay * 1000000LL;
}

/** @brief The source nwg_sync_url names, or NULL when it left the list. */
static nwg_source_t *nwg_sync_source(void)
{
    return nwg_source_find(nwg_sync_url);
}

/** @brief Parse the downloaded feed on a worker. */
static void nwg_parse_job_run(void *ctx)
{
    nwg_parse_job_t *j = ctx;
    surface_rss_feed_t *full;

    if (!j || !j->raw || j->raw_len == 0u || tiku_work_cancelled(ctx)) return;
    full = calloc(1u, sizeof *full);
    if (!full) return;
    if (surface_rss_parse((const char *)j->raw, j->raw_len, j->base_url, full) &&
        full->item_count > 0) {
        j->out_feed = calloc(1u, sizeof *j->out_feed);
        if (j->out_feed) {
            nwg_copy_rss_feed(full, j->out_feed);
            j->ok = 1;
        }
    }
    free(full);
    free(j->raw);
    j->raw = NULL;
}

/** @brief Apply the parser result on the desktop thread. */
static void nwg_parse_job_done(void *ctx)
{
    nwg_parse_job_t *j = ctx;

    if (!j || !nwg_win || !nwg_win->open ||
        nwg_session_gen != j->session_gen) {
        return;
    }
    if (j->sync) {
        nwg_source_t *src;

        /* The stories of a source that is not shown become its copy. */
        if (j->sync_gen != nwg_sync_gen) return;
        nwg_sync_pending = 0;
        src = nwg_sync_source();
        if (!src) return;
        if (!j->ok || !j->out_feed) {
            nwg_sync_failed(src);
            return;
        }
        nwg_source_keep(src, j->out_feed);
        j->out_feed = NULL;
        return;
    }
    if (nwg_feed_gen != j->feed_gen) return;
    nwg_parse_pending = 0;
    if (!j->ok || !j->out_feed) {
        snprintf(nwg_error, sizeof nwg_error, "No readable stories (HTTP %u)",
                 (unsigned)j->status_code);
        snprintf(nwg_status, sizeof nwg_status, "No stories found");
        nwg_cache.valid = 0;
        nwg_schedule_retry();
        nwg_redraw();
        return;
    }

    {
        nwg_feed_t *incoming = j->out_feed;
        j->out_feed = NULL;
        nwg_apply_parsed_feed(incoming);
        nwg_start_featured_image_if_needed();
    }
}

/** @brief Release storage held by a feed parsing job. */
static void nwg_parse_job_free(void *ctx)
{
    nwg_parse_job_t *j = ctx;
    if (!j) return;
    free(j->raw);
    free(j->out_feed);
    free(j);
}

/** @brief Decode and scale the downloaded image on a worker. */
static void nwg_img_job_run(void *ctx)
{
    nwg_img_job_t *j = ctx;
    tiku_image_t dec;
    tiku_image_t crop;
    int cx = 0, cy = 0, cw, ch;

    if (!j || !j->raw || j->raw_len <= 32u || tiku_work_cancelled(ctx)) return;
    memset(&dec, 0, sizeof dec);
    if (tiku_image_decode_fit(j->raw, j->raw_len, NWG_PHOTO_W * 2,
                              NWG_PHOTO_H * 2, &dec) != TIKU_IMG_OK) {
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

    /* Center-crop to match NWG_PHOTO_W:NWG_PHOTO_H so photos fill edge to edge. */
    if ((int64_t)dec.w * NWG_PHOTO_H > (int64_t)dec.h * NWG_PHOTO_W) {
        ch = dec.h;
        cw = (int)(((int64_t)dec.h * NWG_PHOTO_W) / NWG_PHOTO_H);
        if (cw < 1) cw = 1;
        if (cw > dec.w) cw = dec.w;
        cx = (dec.w - cw) / 2;
    } else {
        cw = dec.w;
        ch = (int)(((int64_t)dec.w * NWG_PHOTO_H) / NWG_PHOTO_W);
        if (ch < 1) ch = 1;
        if (ch > dec.h) ch = dec.h;
        cy = (dec.h - ch) / 2;
    }

    memset(&crop, 0, sizeof crop);
    if (cx == 0 && cy == 0 && cw == dec.w && ch == dec.h) {
        if (surface_news_resample_rgb(&dec, NWG_PHOTO_W, NWG_PHOTO_H,
                                      j->bg_rgb, &j->photo)) {
            j->ok = 1;
        }
    } else {
        crop.px = malloc((size_t)cw * (size_t)ch * sizeof *crop.px);
        if (crop.px) {
            crop.w = cw;
            crop.h = ch;
            for (int y = 0; y < ch; y++) {
                memcpy(crop.px + (size_t)y * (size_t)cw,
                       dec.px + (size_t)(cy + y) * (size_t)dec.w + (size_t)cx,
                       (size_t)cw * sizeof *crop.px);
            }
            if (surface_news_resample_rgb(&crop, NWG_PHOTO_W, NWG_PHOTO_H,
                                          j->bg_rgb, &j->photo)) {
                j->ok = 1;
            }
            free(crop.px);
        }
    }
    tiku_image_free(&dec);
}

/** @brief Publish the completed photo to the widget on the desktop thread. */
static void nwg_img_job_done(void *ctx)
{
    nwg_img_job_t *j = ctx;
    int idx;

    if (!j || !nwg_win || !nwg_win->open ||
        nwg_session_gen != j->session_gen) {
        return;
    }
    if (j->sync) {
        nwg_source_t *src;

        /* The lead photo of a source that is not shown joins its copy. */
        if (j->sync_gen != nwg_sync_gen) return;
        nwg_sync_pending = 0;
        src = nwg_sync_source();
        if (!src) return;
        if (j->ok && j->photo.px != NULL) {
            tiku_image_free(&src->photo);
            src->photo = j->photo;
            j->photo.px = NULL;
            src->photo_state = NWG_IMG_READY;
        } else {
            src->photo_state = NWG_IMG_FAILED;
        }
        return;
    }
    if (nwg_feed_gen != j->feed_gen) return;
    nwg_decode_pending = 0;
    idx = j->item_idx;
    if (nwg_feed && idx >= 0 && idx < nwg_feed->item_count) {
        if (j->ok && j->photo.px != NULL) {
            tiku_image_free(&nwg_imgs[idx]);
            nwg_imgs[idx] = j->photo;
            j->photo.px = NULL;
            nwg_img_state[idx] = NWG_IMG_READY;
            nwg_img_loaded_count++;
        } else {
            nwg_img_state[idx] = NWG_IMG_FAILED;
        }
        if (idx == nwg_featured) {
            nwg_redraw();
        }
    }
    nwg_start_featured_image_if_needed();
}

/** @brief Release storage held by the photo job. */
static void nwg_img_job_free(void *ctx)
{
    nwg_img_job_t *j = ctx;
    if (!j) return;
    free(j->raw);
    tiku_image_free(&j->photo);
    free(j);
}

/** @brief Post @p job under @p key; a job the pool refuses is freed.
 *  @return 1 when it is posted, else 0 */
static int nwg_post_job(const char *key, void *job, void (*run)(void *),
                        void (*done)(void *), void (*release)(void *))
{
    tiku_work_job_t work;

    memset(&work, 0, sizeof work);
    work.run = run;
    work.done = done;
    work.free = release;
    work.ctx = job;
    snprintf(work.key, sizeof work.key, "%s", key);
    if (tiku_work_post_slow(&work) != 0) {
        release(job);
        return 0;
    }
    return 1;
}

/** @brief Queue the completed feed body for parsing. */
static void nwg_finish_feed_xfer(const tiku_app_http_status_t *hs)
{
    uint8_t *raw = nwg_body.data;
    size_t raw_len = nwg_body.len;
    nwg_parse_job_t *job;

    nwg_body = (surface_news_body_t){0};
    nwg_xfer_kind = NWG_XFER_NONE;
    nwg_req_id = 0u;

    if (hs->state == TIKU_APP_HTTP_ERROR || raw == NULL || raw_len == 0u) {
        const char *err = hs->error[0] ? hs->error : "Could not load feed";
        free(raw);
        snprintf(nwg_error, sizeof nwg_error, "%.110s", err);
        snprintf(nwg_status, sizeof nwg_status, "Error: %.60s", err);
        nwg_schedule_retry();
        nwg_redraw();
        return;
    }

    job = calloc(1u, sizeof *job);
    if (!job) {
        free(raw);
        snprintf(nwg_status, sizeof nwg_status, "Out of memory");
        nwg_redraw();
        return;
    }
    job->session_gen = nwg_session_gen;
    job->feed_gen = nwg_feed_gen;
    job->raw = raw;
    job->raw_len = raw_len;
    job->status_code = hs->status_code;
    snprintf(job->base_url, sizeof job->base_url, "%.319s",
             hs->final_url[0] ? hs->final_url : nwg_url);

    if (!nwg_post_job(NWG_WORK_PARSE_KEY, job, nwg_parse_job_run,
                      nwg_parse_job_done, nwg_parse_job_free)) {
        snprintf(nwg_status, sizeof nwg_status, "Worker busy");
        nwg_redraw();
        return;
    }
    nwg_parse_pending = 1;
    snprintf(nwg_status, sizeof nwg_status, "Parsing %s...", nwg_label);
}

/** @brief Queue the stories fetched for nwg_sync_url for parsing. A
 *         failed transfer puts the source's next fetch off. */
static void nwg_finish_sync_feed_xfer(const tiku_app_http_status_t *hs)
{
    uint8_t *raw = nwg_body.data;
    size_t raw_len = nwg_body.len;
    nwg_source_t *src = nwg_sync_source();
    nwg_parse_job_t *job = NULL;

    nwg_body = (surface_news_body_t){0};
    nwg_xfer_kind = NWG_XFER_NONE;
    nwg_req_id = 0u;

    if (src && hs->state != TIKU_APP_HTTP_ERROR && raw != NULL &&
        raw_len != 0u) {
        job = calloc(1u, sizeof *job);
    }
    if (!job) {
        free(raw);
        if (src) nwg_sync_failed(src);
        return;
    }
    job->session_gen = nwg_session_gen;
    job->sync = 1;
    job->sync_gen = nwg_sync_gen;
    job->raw = raw;
    job->raw_len = raw_len;
    job->status_code = hs->status_code;
    snprintf(job->base_url, sizeof job->base_url, "%.319s",
             hs->final_url[0] ? hs->final_url : src->url);

    if (!nwg_post_job(NWG_WORK_PARSE_KEY, job, nwg_parse_job_run,
                      nwg_parse_job_done, nwg_parse_job_free)) {
        nwg_sync_failed(src);
        return;
    }
    nwg_sync_pending = 1;
}

/** @brief Submit the completed photo for decoding. */
static void nwg_finish_img_xfer(const tiku_app_http_status_t *hs)
{
    int idx = nwg_xfer_item;
    uint8_t *raw = nwg_body.data;
    size_t raw_len = nwg_body.len;
    nwg_img_job_t *job;

    nwg_body = (surface_news_body_t){0};
    nwg_xfer_kind = NWG_XFER_NONE;
    nwg_xfer_item = -1;
    nwg_req_id = 0u;

    if (!nwg_feed || idx < 0 || idx >= nwg_feed->item_count ||
        hs->state != TIKU_APP_HTTP_DONE || hs->status_code != 200u ||
        raw == NULL || raw_len <= 32u) {
        free(raw);
        if (nwg_feed && idx >= 0 && idx < nwg_feed->item_count) {
            nwg_photo_failed(idx);
        }
        return;
    }

    job = calloc(1u, sizeof *job);
    if (!job) {
        free(raw);
        nwg_photo_failed(idx);
        return;
    }
    job->session_gen = nwg_session_gen;
    job->feed_gen = nwg_feed_gen;
    job->item_idx = idx;
    job->bg_rgb = TIKU_C_DOC;
    job->raw = raw;
    job->raw_len = raw_len;

    if (!nwg_post_job(NWG_WORK_IMG_KEY, job, nwg_img_job_run,
                      nwg_img_job_done, nwg_img_job_free)) {
        nwg_photo_failed(idx);
        return;
    }
    nwg_decode_pending = 1;
    nwg_img_state[idx] = NWG_IMG_DECODING;
}

/** @brief Submit the lead photo fetched for nwg_sync_url for decoding. A
 *         photo that did not arrive leaves the copy without one. */
static void nwg_finish_sync_img_xfer(const tiku_app_http_status_t *hs)
{
    uint8_t *raw = nwg_body.data;
    size_t raw_len = nwg_body.len;
    nwg_source_t *src = nwg_sync_source();
    nwg_img_job_t *job = NULL;

    nwg_body = (surface_news_body_t){0};
    nwg_xfer_kind = NWG_XFER_NONE;
    nwg_req_id = 0u;

    if (src && hs->state == TIKU_APP_HTTP_DONE && hs->status_code == 200u &&
        raw != NULL && raw_len > 32u) {
        job = calloc(1u, sizeof *job);
    }
    if (!job) {
        free(raw);
        if (src) src->photo_state = NWG_IMG_FAILED;
        return;
    }
    job->session_gen = nwg_session_gen;
    job->sync = 1;
    job->sync_gen = nwg_sync_gen;
    job->bg_rgb = TIKU_C_DOC;
    job->raw = raw;
    job->raw_len = raw_len;

    if (!nwg_post_job(NWG_WORK_IMG_KEY, job, nwg_img_job_run,
                      nwg_img_job_done, nwg_img_job_free)) {
        src->photo_state = NWG_IMG_FAILED;
        return;
    }
    nwg_sync_pending = 1;
}

/** @brief Begin a download from the selected source. */
static void nwg_start_feed_fetch(int keep_existing)
{
    uint32_t id;

    nwg_ensure_cfg();
    if (nwg_url[0] == '\0') return;
    nwg_stop_work();
    nwg_feed_gen++;
    if (!keep_existing) {
        nwg_has_feed = 0;
        free(nwg_feed);
        nwg_feed = NULL;
        nwg_clear_images();
        nwg_cache.valid = 0;
    }
    nwg_error[0] = '\0';
    nwg_next_fetch_us = 0;
    nwg_pending_delay_s = 0u;

    id = nwg_http_start(nwg_url);
    if (id == 0u) {
        snprintf(nwg_error, sizeof nwg_error, "Network unavailable");
        snprintf(nwg_status, sizeof nwg_status, "Network unavailable");
        nwg_schedule_retry();
        nwg_redraw();
        return;
    }
    nwg_xfer_kind = NWG_XFER_FEED;
    nwg_req_id = id;
    snprintf(nwg_status, sizeof nwg_status, "%s %s...",
             nwg_has_feed ? "Updating" : "Loading", nwg_label);
    nwg_redraw();
}

/**
 * @brief Before the widget's address changes: stop its work and keep the
 *        shown stories and lead photo as their source's copy.
 *
 * A photo still on its way is fetched again for the copy. A source that
 * is not on the list keeps no copy.
 */
static void nwg_leave_source(void)
{
    nwg_source_t *src;

    if (!nwg_win || !nwg_win->open) return;
    nwg_stop_work();
    src = nwg_source_find(nwg_url);
    if (src && nwg_has_feed && nwg_feed) {
        nwg_img_state_t st = nwg_img_state[nwg_featured];

        nwg_source_drop(src);
        src->feed = nwg_feed;
        nwg_feed = NULL;
        src->featured = nwg_featured;
        if (st == NWG_IMG_READY) {
            src->photo = nwg_imgs[nwg_featured];
            nwg_imgs[nwg_featured].px = NULL;
            src->photo_state = NWG_IMG_READY;
        } else if (st == NWG_IMG_NONE || st == NWG_IMG_FAILED) {
            src->photo_state = st;
        } else {
            src->photo_state = NWG_IMG_PENDING;
        }
        snprintf(src->updated, sizeof src->updated, "%s", nwg_updated);
        src->fetched_us = nwg_fetched_us;
    }
    nwg_feed_gen++;
    nwg_has_feed = 0;
    free(nwg_feed);
    nwg_feed = NULL;
    nwg_clear_images();
    nwg_cache.valid = 0;
}

/**
 * @brief Show the widget's source after its address changed.
 *
 * With a copy, the stories and the lead photo are on the card before any
 * transfer. The source is then fetched again in place when the copy is
 * older than the refresh interval, and with the refresh off; else its next
 * refresh is one interval after the copy's fetch. A source without a copy
 * is fetched.
 */
static void nwg_show_source(void)
{
    nwg_source_t *src = nwg_source_find(nwg_url);
    int64_t due;

    if (!src || !src->feed) {
        nwg_start_feed_fetch(0);
        return;
    }
    nwg_feed = src->feed;
    src->feed = NULL;
    nwg_has_feed = 1;
    nwg_featured = src->featured;
    for (int i = 0; i < nwg_feed->item_count; i++) {
        nwg_img_state[i] = (nwg_feed->items[i].image_url[0] != '\0')
                               ? NWG_IMG_PENDING : NWG_IMG_NONE;
    }
    if (src->photo_state == NWG_IMG_READY) {
        nwg_imgs[nwg_featured] = src->photo;
        src->photo.px = NULL;
        nwg_img_state[nwg_featured] = NWG_IMG_READY;
        nwg_img_loaded_count = 1;
    } else if (src->photo_state == NWG_IMG_FAILED) {
        nwg_img_state[nwg_featured] = NWG_IMG_FAILED;
    }
    src->photo_state = NWG_IMG_NONE;
    snprintf(nwg_updated, sizeof nwg_updated, "%s", src->updated);
    nwg_fetched_us = src->fetched_us;
    nwg_error[0] = '\0';
    nwg_retry_sec = 0u;
    nwg_next_img_us = 0;
    nwg_update_idle_status();

    due = nwg_fetched_us + (int64_t)nwg_refresh_min * 60LL * 1000000LL;
    if (nwg_refresh_min == 0u || nwg_last_now_us >= due) {
        nwg_start_feed_fetch(1);
        return;
    }
    nwg_next_fetch_us = due;
    nwg_pending_delay_s = 0u;
    nwg_start_featured_image_if_needed();
    nwg_redraw();
}

/**
 * @brief Choose the next transfer for a source that is not shown.
 *
 * A copy's lead photo comes first, then the stories of a source without a
 * copy, then of the copy fetched longest ago among those older than the
 * refresh interval; with the refresh off a copy is not fetched again.
 * Sources are taken in list order from the one after the shown source.
 *
 * @param photo  Set to 1 when the transfer is a copy's lead photo
 * @return The source's place in the list, or -1 when nothing is due
 */
static int nwg_sync_pick(int64_t now, int *photo)
{
    int64_t stale_us = (int64_t)nwg_refresh_min * 60LL * 1000000LL;
    int missing = -1;
    int oldest = -1;

    *photo = 0;
    for (int n = 0; n < nwg_source_n; n++) {
        int i = (nwg_source_cur + 1 + n) % nwg_source_n;
        const nwg_source_t *src = &nwg_sources[i];

        if (strcmp(src->url, nwg_url) == 0 ||
            nwg_source_find(src->url) != src || now < src->retry_us) {
            continue;
        }
        if (!src->feed) {
            if (missing < 0) missing = i;
        } else if (src->photo_state == NWG_IMG_PENDING) {
            *photo = 1;
            return i;
        } else if (nwg_refresh_min > 0u && now - src->fetched_us >= stale_us &&
                   (oldest < 0 ||
                    src->fetched_us < nwg_sources[oldest].fetched_us)) {
            oldest = i;
        }
    }
    return missing >= 0 ? missing : oldest;
}

/**
 * @brief Start a transfer for a source that is not shown when one is due
 *        and the widget and the shared HTTP client have been idle for
 *        NWG_SYNC_GAP_S.
 */
static void nwg_sync_step(int64_t now)
{
    nwg_source_t *src;
    const char *url;
    uint32_t id;
    int photo;
    int idx;

    if (now >= nwg_last_work_us &&
        now - nwg_last_work_us < (int64_t)NWG_SYNC_GAP_S * 1000000LL) {
        return;
    }
    idx = nwg_sync_pick(now, &photo);
    if (idx < 0) return;
    src = &nwg_sources[idx];
    url = photo ? src->feed->items[src->featured].image_url : src->url;
    id = nwg_http_start(url);
    if (id == 0u) {
        if (photo) src->photo_state = NWG_IMG_FAILED;
        else nwg_sync_failed(src);
        return;
    }
    nwg_xfer_kind = photo ? NWG_XFER_SYNC_IMG : NWG_XFER_SYNC_FEED;
    nwg_req_id = id;
    snprintf(nwg_sync_url, sizeof nwg_sync_url, "%s", src->url);
}

/** @brief Read available response chunks and handle completion. */
static void nwg_poll_xfer(void)
{
    tiku_app_http_status_t hs;
    int pending;

    if (nwg_xfer_kind == NWG_XFER_NONE || nwg_req_id == 0u) return;
    nwg_http_poll(nwg_req_id, &hs);

    /* Another app preempted the shared app HTTP slot; release and retry soon. */
    if (hs.state == TIKU_APP_HTTP_IDLE) {
        nwg_xfer_t kind = nwg_xfer_kind;
        int idx = nwg_xfer_item;
        nwg_req_id = 0u;
        nwg_cancel_xfer();
        if (kind == NWG_XFER_SYNC_FEED || kind == NWG_XFER_SYNC_IMG) {
            nwg_source_t *src = nwg_sync_source();

            if (src) {
                src->retry_us = nwg_last_now_us +
                                (int64_t)NWG_PREEMPT_DELAY_S * 1000000LL;
            }
            return;
        }
        if (kind == NWG_XFER_IMG) {
            if (nwg_feed && idx >= 0 && idx < nwg_feed->item_count) {
                nwg_img_state[idx] = NWG_IMG_PENDING;
            }
            nwg_next_img_us = nwg_last_now_us +
                              (int64_t)NWG_PREEMPT_DELAY_S * 1000000LL;
        } else {
            nwg_schedule_delay(NWG_PREEMPT_DELAY_S);
        }
        nwg_redraw();
        return;
    }

    pending = surface_news_drain(&nwg_body, nwg_req_id, hs.avail_bytes,
                                 surface_news_in_motion(nwg_last_now_us));
    if (pending < 0) {
        if (nwg_xfer_kind == NWG_XFER_FEED) {
            nwg_http_cancel(nwg_req_id);
            hs.state = TIKU_APP_HTTP_DONE;
            nwg_finish_feed_xfer(&hs);
        } else if (nwg_xfer_kind == NWG_XFER_SYNC_FEED) {
            nwg_http_cancel(nwg_req_id);
            hs.state = TIKU_APP_HTTP_DONE;
            nwg_finish_sync_feed_xfer(&hs);
        } else if (nwg_xfer_kind == NWG_XFER_SYNC_IMG) {
            nwg_source_t *src = nwg_sync_source();

            nwg_cancel_xfer();
            if (src) src->photo_state = NWG_IMG_FAILED;
        } else {
            int idx = nwg_xfer_item;
            nwg_cancel_xfer();
            if (nwg_feed && idx >= 0 && idx < nwg_feed->item_count) {
                nwg_photo_failed(idx);
            }
        }
        return;
    }

    if ((hs.state == TIKU_APP_HTTP_DONE || hs.state == TIKU_APP_HTTP_ERROR) &&
        !pending) {
        switch (nwg_xfer_kind) {
        case NWG_XFER_FEED:      nwg_finish_feed_xfer(&hs); break;
        case NWG_XFER_IMG:       nwg_finish_img_xfer(&hs); break;
        case NWG_XFER_SYNC_FEED: nwg_finish_sync_feed_xfer(&hs); break;
        default:                 nwg_finish_sync_img_xfer(&hs); break;
        }
        return;
    }

    if (nwg_xfer_kind == NWG_XFER_FEED) {
        char next_st[80];
        next_st[0] = '\0';
        if (hs.state == TIKU_APP_HTTP_DNS) {
            snprintf(next_st, sizeof next_st, "Resolving %s...", nwg_label);
        } else if (hs.state == TIKU_APP_HTTP_CONNECT) {
            snprintf(next_st, sizeof next_st, "Connecting %s...", nwg_label);
        } else if (hs.state == TIKU_APP_HTTP_TLS) {
            snprintf(next_st, sizeof next_st, "Securing %s...", nwg_label);
        } else if (hs.state == TIKU_APP_HTTP_READING) {
            unsigned kb16 = (unsigned)((nwg_body.len / 1024u) & ~15u);
            if (kb16 > 0u) {
                snprintf(next_st, sizeof next_st, "Loading %s (%u KB)...",
                         nwg_label, kb16);
            } else {
                snprintf(next_st, sizeof next_st, "Loading %s...", nwg_label);
            }
        }
        if (next_st[0] != '\0' && strcmp(nwg_status, next_st) != 0) {
            /* The card shows the same busy label throughout the transfer. */
            snprintf(nwg_status, sizeof nwg_status, "%s", next_st);
        }
    }
}

/*---------------------------------------------------------------------------*/
/* LAYOUT, TEXT CACHE AND PAINTING                                           */
/*---------------------------------------------------------------------------*/

/** @brief Place the card, the masthead and its controls. */
static void nwg_layout_frame(tiku_rect_t c, nwg_layout_t *L)
{
    int pad = NWG_CARD_PAD;
    int inner_w;
    int src_max_w;
    int src_fixed;

    memset(L, 0, sizeof *L);
    L->card = (tiku_rect_t){
        c.x + NWG_OUTER_PAD,
        c.y + NWG_OUTER_PAD,
        c.w - 2 * NWG_OUTER_PAD,
        c.h - 2 * NWG_OUTER_PAD
    };
    if (L->card.w < 200) L->card.w = 200;
    if (L->card.h < 180) L->card.h = 180;
    inner_w = L->card.w - 2 * pad;

    /* The source button: the name, the place in the list when there is
     * one, and the mark of a control that steps to the next source. */
    src_max_w = inner_w - 100;
    if (src_max_w < 84) src_max_w = 84;
    src_fixed = 2 * NWG_SRC_PAD + NWG_SRC_GAP + NWG_SRC_GLYPH_W;
    if (nwg_src_place[0] != '\0') {
        src_fixed += NWG_SRC_GAP +
                     tiku_text_width(wmore_small_font(), nwg_src_place);
    }
    L->source_label_w = tiku_text_width(tiku_font_bold(), nwg_label);
    if (L->source_label_w > src_max_w - src_fixed) {
        L->source_label_w = src_max_w - src_fixed;
    }
    L->source_btn = (tiku_rect_t){
        L->card.x + pad,
        L->card.y + 6,
        L->source_label_w + src_fixed,
        NWG_MAST_H - 12
    };
    L->size_btn = (tiku_rect_t){
        L->card.x + L->card.w - pad - 20,
        L->card.y + (NWG_MAST_H - 18) / 2,
        20,
        18
    };
    L->size_hit = (tiku_rect_t){
        L->size_btn.x - 4,
        L->card.y + 3,
        L->size_btn.w + 8,
        NWG_MAST_H - 6
    };
    L->mast_right = (tiku_rect_t){
        L->source_btn.x + L->source_btn.w + 4,
        L->card.y + 6,
        (L->size_btn.x - 8) - (L->source_btn.x + L->source_btn.w + 4),
        NWG_MAST_H - 12
    };
    L->mast_sep_y = L->card.y + NWG_MAST_H;
}

/**
 * @brief Wrap the lead story's text for the card of @p L.
 *
 * Beside a photo the title has the height of the photo. A lead story
 * without one has its title and summary across the card, and its height
 * follows the text up to NWG_HERO_H. A summary shorter than
 * NWG_LEAD_BODY_MIN bytes, such as the label of a lone link, is left out.
 */
static void nwg_ensure_lead_text(const nwg_layout_t *L)
{
    const tiku_font_t *bold = tiku_font_bold();
    const tiku_font_t *plain = tiku_font_plain();
    const tiku_font_t *sf = wmore_small_font();
    const nwg_item_t *it;
    int lead_text, date_h;

    if (!nwg_has_feed || !nwg_feed || nwg_feed->item_count <= 0) {
        nwg_cache.valid = 0;
        return;
    }
    if (nwg_featured < 0 || nwg_featured >= nwg_feed->item_count) {
        nwg_featured = 0;
    }
    lead_text = !nwg_lead_has_photo();
    if (nwg_cache.valid && nwg_cache.feed_gen == nwg_feed_gen &&
        nwg_cache.featured == nwg_featured &&
        nwg_cache.font_h == bold->height &&
        nwg_cache.lead_text == lead_text) {
        return;
    }

    memset(&nwg_cache, 0, sizeof nwg_cache);
    nwg_cache.valid = 1;
    nwg_cache.feed_gen = nwg_feed_gen;
    nwg_cache.featured = nwg_featured;
    nwg_cache.font_h = bold->height;
    nwg_cache.lead_text = lead_text;

    it = &nwg_feed->items[nwg_featured];
    date_h = it->published[0] != '\0' ? sf->height + NWG_LEAD_GAP : 0;
    if (!lead_text) {
        int tw = L->card.w - 2 * NWG_CARD_PAD - NWG_PHOTO_W - 12;
        int max_hero = (NWG_PHOTO_H - date_h + 2) / (bold->height + 2);

        if (max_hero < 2) max_hero = 2;
        if (max_hero > NWG_HERO_LINES_MAX) max_hero = NWG_HERO_LINES_MAX;
        nwg_cache.hero_lines = surface_news_wrap_lines(bold, tw, it->title,
                                                       max_hero,
                                                       nwg_cache.hero_title);
    } else {
        int tw = L->card.w - 2 * NWG_CARD_PAD;
        int text_h, room, max_body;

        nwg_cache.hero_lines = surface_news_wrap_lines(bold, tw, it->title,
                                                       NWG_LEAD_TITLE_MAX,
                                                       nwg_cache.hero_title);
        text_h = nwg_cache.hero_lines * (bold->height + 2) - 2;
        room = NWG_HERO_H - 2 * NWG_LEAD_PAD - text_h - date_h - NWG_LEAD_GAP;
        max_body = (room + 2) / (plain->height + 2);
        if (max_body > NWG_LEAD_BODY_MAX) max_body = NWG_LEAD_BODY_MAX;
        if (max_body > 0 && strlen(it->summary) >= NWG_LEAD_BODY_MIN) {
            nwg_cache.body_lines = surface_news_wrap_lines(plain, tw,
                                                           it->summary,
                                                           max_body,
                                                           nwg_cache.body);
        }
        if (nwg_cache.body_lines > 0) {
            text_h += NWG_LEAD_GAP +
                      nwg_cache.body_lines * (plain->height + 2) - 2;
        }
        nwg_cache.lead_h = 2 * NWG_LEAD_PAD + text_h + date_h;
    }
}

/**
 * @brief Place the lead story and the headline rows under the masthead.
 *
 * Under a lead story with a photo the rows are NWG_ROW_H high. Under one
 * without, they share the height its text leaves, between NWG_ROW_H_MIN and
 * NWG_ROW_H_MAX each.
 */
static void nwg_layout_stories(nwg_layout_t *L)
{
    int hero_h = NWG_HERO_H;
    int row_h = NWG_ROW_H;
    int avail, rows, y;

    L->lead_text = nwg_cache.valid && nwg_cache.lead_text;
    if (L->lead_text) hero_h = nwg_cache.lead_h;
    L->hero_card = (tiku_rect_t){
        L->card.x + 4,
        L->mast_sep_y + 2,
        L->card.w - 8,
        hero_h - 4
    };
    L->photo_box = (tiku_rect_t){
        L->card.x + NWG_CARD_PAD,
        L->mast_sep_y + (NWG_HERO_H - NWG_PHOTO_H) / 2,
        NWG_PHOTO_W,
        NWG_PHOTO_H
    };
    L->hero_sep_y = L->mast_sep_y + hero_h;

    y = L->hero_sep_y + 1;
    avail = L->card.y + L->card.h - 4 - y;
    rows = avail / (L->lead_text ? NWG_ROW_H_MIN : NWG_ROW_H);
    if (rows < 1) rows = 1;
    if (rows > NWG_LARGE_ROWS_MAX) rows = NWG_LARGE_ROWS_MAX;
    if (L->lead_text) {
        row_h = avail / rows;
        if (row_h < NWG_ROW_H_MIN) row_h = NWG_ROW_H_MIN;
        if (row_h > NWG_ROW_H_MAX) row_h = NWG_ROW_H_MAX;
    }
    L->visible_rows = rows;
    for (int i = 0; i < rows; i++) {
        L->rows[i] = (tiku_rect_t){
            L->card.x + 4,
            y + i * row_h,
            L->card.w - 8,
            row_h - 2
        };
    }
}

/** @brief Wrap the headlines of the rows placed in @p L. */
static void nwg_ensure_row_text(const nwg_layout_t *L)
{
    const tiku_font_t *plain = tiku_font_plain();
    int row_tw = L->card.w - 2 * NWG_CARD_PAD - NWG_ROW_INDENT;

    if (!nwg_cache.valid) return;
    if (nwg_cache.rows_valid && nwg_cache.row_cap == L->visible_rows) return;
    nwg_cache.rows_valid = 1;
    nwg_cache.row_cap = L->visible_rows;
    nwg_cache.row_count = 0;

    /* Keep the most recent stories in feed order up to L->visible_rows. */
    for (int i = 0;
         i < nwg_feed->item_count && nwg_cache.row_count < L->visible_rows;
         i++) {
        int r;
        if (i == nwg_featured) continue;
        r = nwg_cache.row_count;
        nwg_cache.row_idx[r] = i;
        nwg_cache.row_lines[r] = surface_news_wrap_lines(
            plain, row_tw, nwg_feed->items[i].title,
            NWG_ROW_LINES_MAX, nwg_cache.row_text[r]);
        if (nwg_cache.row_lines[r] > 0) {
            nwg_cache.row_count++;
        }
    }
}

/** @brief Lay out the card in @p c and wrap its text. */
static void nwg_compute_layout(tiku_rect_t c, nwg_layout_t *L)
{
    nwg_layout_frame(c, L);
    nwg_ensure_lead_text(L);
    nwg_layout_stories(L);
    nwg_ensure_row_text(L);
}

/** @brief Mask the corners of the lead photo with the card background. */
static void nwg_round_photo_corners(tiku_surface_t *s, tiku_rect_t box,
                                    tiku_rgb_t bg, tiku_rgb_t border)
{
    int x0 = box.x;
    int y0 = box.y;
    int x1 = box.x + box.w - 1;
    int y1 = box.y + box.h - 1;

    tiku_hline(s, x0,     y0,     3, bg);
    tiku_hline(s, x0,     y0 + 1, 1, bg);
    tiku_hline(s, x0,     y0 + 2, 1, bg);
    tiku_hline(s, x1 - 2, y0,     3, bg);
    tiku_hline(s, x1,     y0 + 1, 1, bg);
    tiku_hline(s, x1,     y0 + 2, 1, bg);
    tiku_hline(s, x0,     y1,     3, bg);
    tiku_hline(s, x0,     y1 - 1, 1, bg);
    tiku_hline(s, x0,     y1 - 2, 1, bg);
    tiku_hline(s, x1 - 2, y1,     3, bg);
    tiku_hline(s, x1,     y1 - 1, 1, bg);
    tiku_hline(s, x1,     y1 - 2, 1, bg);
    tiku_frame_round(s, box, 4, TIKU_CORNER_ALL, border);
}

/** @brief Draw the control for changing the widget height. */
static void nwg_draw_size_toggle(tiku_surface_t *s, tiku_rect_t box,
                                 int large, int pressed,
                                 tiku_rgb_t card_bg, tiku_rgb_t accent,
                                 tiku_rgb_t border, tiku_rgb_t fg)
{
    int cx = box.x + box.w / 2;
    int cy = box.y + box.h / 2;
    tiku_rgb_t bg = pressed ? accent
                            : tiku_rgb_mix(card_bg, TIKU_C_PANEL, 90u);
    tiku_rgb_t ink = pressed ? TIKU_C_SELTEXT : fg;

    tiku_fill_round(s, box, 4, TIKU_CORNER_ALL, bg);
    tiku_frame_round(s, box, 4, TIKU_CORNER_ALL,
                     pressed ? accent : border);

    if (!large) {
        /* Compact -> Large: outward diagonal expand arrows. */
        tiku_hline(s, cx + 1, cy - 4, 4, ink);
        tiku_vline(s, cx + 4, cy - 4, 4, ink);
        tiku_hline(s, cx + 2, cy - 2, 1, ink);
        tiku_hline(s, cx + 3, cy - 3, 1, ink);

        tiku_hline(s, cx - 4, cy + 4, 4, ink);
        tiku_vline(s, cx - 4, cy + 1, 4, ink);
        tiku_hline(s, cx - 2, cy + 2, 1, ink);
        tiku_hline(s, cx - 3, cy + 3, 1, ink);
    } else {
        /* Large -> Compact: inward diagonal collapse arrows. */
        tiku_hline(s, cx + 1, cy - 1, 3, ink);
        tiku_vline(s, cx + 1, cy - 3, 3, ink);
        tiku_hline(s, cx + 2, cy - 2, 1, ink);
        tiku_hline(s, cx + 3, cy - 3, 1, ink);
        tiku_hline(s, cx + 4, cy - 4, 1, ink);

        tiku_hline(s, cx - 3, cy + 1, 3, ink);
        tiku_vline(s, cx - 1, cy + 1, 3, ink);
        tiku_hline(s, cx - 2, cy + 2, 1, ink);
        tiku_hline(s, cx - 3, cy + 3, 1, ink);
        tiku_hline(s, cx - 4, cy + 4, 1, ink);
    }
}

/**
 * @brief Draw the button that steps to the next source.
 *
 * It holds the source's name, its place in the list and two arrows in a
 * loop. @p pressed draws it in the selection colour, as the desktop's
 * mode switch is drawn after a tap.
 */
static void nwg_draw_source_button(tiku_surface_t *s, const nwg_layout_t *L,
                                   int pressed, tiku_rgb_t card_bg,
                                   tiku_rgb_t accent, tiku_rgb_t name_fg,
                                   tiku_rgb_t border, tiku_rgb_t quiet)
{
    const tiku_font_t *bold = tiku_font_bold();
    const tiku_font_t *sf = wmore_small_font();
    tiku_rect_t box = L->source_btn;
    tiku_rgb_t bg = pressed ? accent
                            : tiku_rgb_mix(card_bg, TIKU_C_PANEL, 90u);
    tiku_rgb_t ink = pressed ? TIKU_C_SELTEXT : name_fg;
    tiku_rgb_t mark = pressed ? TIKU_C_SELTEXT : quiet;
    char fit[1][128];
    int x = box.x + NWG_SRC_PAD;
    int gx = box.x + box.w - NWG_SRC_PAD - NWG_SRC_GLYPH_W;
    int gy = box.y + (box.h - NWG_SRC_GLYPH_H) / 2;

    tiku_fill_round(s, box, 6, TIKU_CORNER_ALL, bg);
    tiku_frame_round(s, box, 6, TIKU_CORNER_ALL, pressed ? accent : border);

    (void)surface_news_wrap_lines(bold, L->source_label_w, nwg_label, 1, fit);
    wmore_text(s, bold, x, box.y + (box.h - bold->height) / 2, fit[0], ink);
    if (nwg_src_place[0] != '\0') {
        x += L->source_label_w + NWG_SRC_GAP;
        wmore_text(s, sf, x, box.y + (box.h - sf->height) / 2,
                   nwg_src_place, mark);
    }

    /* The upper arrow runs right from the left side, the lower one left
     * from the right side. */
    tiku_hline(s, gx, gy + 2, 10, mark);
    tiku_vline(s, gx, gy + 2, 3, mark);
    tiku_vline(s, gx + 8, gy, 5, mark);
    tiku_vline(s, gx + 9, gy + 1, 3, mark);
    tiku_hline(s, gx + 10, gy + 2, 1, mark);
    tiku_hline(s, gx + 1, gy + 7, 10, mark);
    tiku_vline(s, gx + 10, gy + 5, 3, mark);
    tiku_vline(s, gx + 2, gy + 5, 5, mark);
    tiku_vline(s, gx + 1, gy + 6, 3, mark);
    tiku_hline(s, gx, gy + 7, 1, mark);
}

/** @brief Fill the photo area while the lead photo is on its way. */
static void nwg_draw_photo_placeholder(tiku_surface_t *s, tiku_rect_t box,
                                       tiku_rgb_t card_bg, tiku_rgb_t border)
{
    tiku_rgb_t bg = tiku_rgb_mix(card_bg, TIKU_C_PANEL, 120u);
    tiku_rgb_t fg = tiku_dim(TIKU_C_TEXT, bg);

    tiku_fill_round(s, box, 4, TIKU_CORNER_ALL, bg);
    tiku_frame_round(s, box, 4, TIKU_CORNER_ALL, border);
    tiku_text_centered(s, wmore_small_font(), box, "...", fg);
}

/** @brief Draw the featured story and the following headlines. */
static void nwg_paint(tiku_window_t *w, tiku_surface_t *s, tiku_rect_t c,
                      void *ctx)
{
    const tiku_font_t *bold = tiku_font_bold();
    const tiku_font_t *plain = tiku_font_plain();
    const tiku_font_t *sf = wmore_small_font();
    tiku_rgb_t card_bg = TIKU_C_DOC;
    tiku_rgb_t border = wmore_border();
    tiku_rgb_t accent = wmore_color(TIKU_C_SELECT);
    tiku_rgb_t accent_fg = wmore_is_dark()
                               ? tiku_rgb_mix(accent, 0xffffff, 130u)
                               : accent;
    tiku_rgb_t quiet = tiku_dim(TIKU_C_TEXT, card_bg);
    tiku_rgb_t sep = wmore_is_dark()
                         ? tiku_rgb_mix(card_bg, TIKU_C_TEXT, 32u)
                         : tiku_rgb_mix(card_bg, border, 95u);
    tiku_rgb_t img_border = wmore_is_dark()
                                ? tiku_rgb_mix(card_bg, TIKU_C_TEXT, 44u)
                                : tiku_rgb_mix(card_bg, border, 110u);
    tiku_rect_t saved = s->clip;
    nwg_layout_t L;
    int busy;

    (void)w;
    (void)ctx;
    nwg_ensure_cfg();
    nwg_compute_layout(c, &L);
    busy = nwg_feed_busy();

    tiku_ui_panel(s, c);
    tiku_fill_round(s, L.card, 6, TIKU_CORNER_ALL, card_bg);
    tiku_frame_round(s, L.card, 6, TIKU_CORNER_ALL, border);

    /* The masthead: the source button at the left, the status or the
     * time of the last update and the size button at the right.  A button
     * drawn pressed for its tap is timed from this paint. */
    if (nwg_lit_hit != NWG_HIT_NONE && nwg_lit_until == 0) {
        nwg_lit_until = nwg_last_now_us + NWG_LIT_US;
    }
    {
        const char *right_text = "";

        nwg_draw_source_button(s, &L, nwg_press_hit == NWG_HIT_SOURCE ||
                                          nwg_lit_hit == NWG_HIT_SOURCE,
                               card_bg, accent, accent_fg, sep, quiet);

        if (busy) {
            right_text = nwg_has_feed ? "Updating..." : "Loading...";
        } else if (nwg_error[0] != '\0') {
            right_text = "Offline";
        } else if (nwg_updated[0] != '\0') {
            right_text = nwg_updated;
        }
        if (right_text[0] != '\0' && L.mast_right.w >= 24) {
            tiku_clip_set(s, tiku_rect_intersect(saved, L.mast_right));
            wmore_text_right(s, sf, L.mast_right, right_text, quiet);
            tiku_clip_set(s, saved);
        }
        nwg_draw_size_toggle(s, L.size_btn, nwg_large,
                             nwg_press_hit == NWG_HIT_SIZE ||
                                 nwg_lit_hit == NWG_HIT_SIZE,
                             card_bg, accent, sep, quiet);
        tiku_hline(s, L.card.x + NWG_CARD_PAD, L.mast_sep_y,
                   L.card.w - 2 * NWG_CARD_PAD, sep);
    }

    if (!nwg_has_feed || !nwg_feed || nwg_feed->item_count <= 0) {
        tiku_rect_t body = {
            L.card.x + NWG_CARD_PAD,
            L.mast_sep_y + 1,
            L.card.w - 2 * NWG_CARD_PAD,
            L.card.y + L.card.h - (L.mast_sep_y + 1)
        };
        const char *msg = nwg_error[0] != '\0'
                              ? nwg_error
                              : (busy ? "Loading headlines..."
                                      : "No stories available");
        tiku_text_centered(s, plain, body, msg, quiet);
        return;
    }

    /* The lead story: its photo with the headline and date beside it, or
     * the headline, summary and date across the card when it has none. */
    if (L.lead_text) {
        tiku_rgb_t body_fg = tiku_rgb_mix(card_bg, TIKU_C_TEXT, 190u);
        int tx = L.card.x + NWG_CARD_PAD;
        int ty = L.mast_sep_y + NWG_LEAD_PAD;
        const nwg_item_t *it = &nwg_feed->items[nwg_featured];

        if (nwg_press_hit == NWG_HIT_HERO) {
            tiku_fill_round(s, L.hero_card, 4, TIKU_CORNER_ALL,
                            tiku_rgb_mix(card_bg, accent, 24u));
        }
        for (int i = 0; i < nwg_cache.hero_lines; i++) {
            wmore_text(s, bold, tx, ty, nwg_cache.hero_title[i], TIKU_C_TEXT);
            ty += bold->height + 2;
        }
        if (nwg_cache.body_lines > 0) ty += NWG_LEAD_GAP - 2;
        for (int i = 0; i < nwg_cache.body_lines; i++) {
            wmore_text(s, plain, tx, ty, nwg_cache.body[i], body_fg);
            ty += plain->height + 2;
        }
        if (it->published[0] != '\0') {
            wmore_text(s, sf, tx, ty + NWG_LEAD_GAP - 2, it->published, quiet);
        }
    } else {
        tiku_rgb_t hero_bg = (nwg_press_hit == NWG_HIT_HERO)
                                 ? tiku_rgb_mix(card_bg, accent, 24u)
                                 : card_bg;
        int tx = L.photo_box.x + L.photo_box.w + 12;
        int ty = L.photo_box.y;
        int right_w = (L.card.x + L.card.w - NWG_CARD_PAD) - tx;
        const nwg_item_t *it = &nwg_feed->items[nwg_featured];

        if (nwg_press_hit == NWG_HIT_HERO) {
            tiku_fill_round(s, L.hero_card, 4, TIKU_CORNER_ALL, hero_bg);
        }

        if (nwg_img_state[nwg_featured] == NWG_IMG_READY &&
            nwg_imgs[nwg_featured].px != NULL) {
            const tiku_image_t *im = &nwg_imgs[nwg_featured];
            tiku_paint_rgb_image(s, im->px, im->w, im->h, L.photo_box,
                                 tiku_rect_intersect(saved, L.photo_box));
            nwg_round_photo_corners(s, L.photo_box, hero_bg, img_border);
        } else {
            nwg_draw_photo_placeholder(s, L.photo_box, hero_bg, img_border);
        }

        for (int i = 0; i < nwg_cache.hero_lines; i++) {
            wmore_text(s, bold, tx, ty, nwg_cache.hero_title[i], TIKU_C_TEXT);
            ty += bold->height + 2;
        }
        if (it->published[0] != '\0' && right_w > 16) {
            tiku_rect_t pub_clip = {
                tx, L.photo_box.y + L.photo_box.h - sf->height - 1,
                right_w, sf->height + 2
            };
            tiku_clip_set(s, tiku_rect_intersect(saved, pub_clip));
            wmore_text(s, sf, tx, L.photo_box.y + L.photo_box.h - sf->height,
                       it->published, quiet);
            tiku_clip_set(s, saved);
        }
    }

    /* The headlines beneath the lead story. Each row has an accent mark on
     * its left and the wrapped title. */
    if (nwg_cache.row_count > 0) {
        tiku_rgb_t mark = tiku_rgb_mix(card_bg, accent_fg,
                                       wmore_is_dark() ? 150u : 120u);

        tiku_hline(s, L.card.x + NWG_CARD_PAD, L.hero_sep_y,
                   L.card.w - 2 * NWG_CARD_PAD, sep);
        for (int r = 0; r < nwg_cache.row_count; r++) {
            tiku_rect_t row = L.rows[r];
            int lines = nwg_cache.row_lines[r];
            int block_h = lines * plain->height + (lines - 1) * 2;
            int tx = L.card.x + NWG_CARD_PAD + NWG_ROW_INDENT;
            int ty = row.y + (row.h - block_h) / 2;
            tiku_rect_t bar = {
                L.card.x + NWG_CARD_PAD, ty + 1, NWG_ROW_MARK_W, block_h - 2
            };

            if (r > 0) {
                tiku_hline(s, L.card.x + NWG_CARD_PAD, row.y - 1,
                           L.card.w - 2 * NWG_CARD_PAD, sep);
            }
            if (nwg_press_hit == NWG_HIT_ROW0 + r) {
                tiku_fill_round(s, row, 4, TIKU_CORNER_ALL,
                                tiku_rgb_mix(card_bg, accent, 24u));
            }
            tiku_fill_round(s, bar, 1, TIKU_CORNER_ALL, mark);
            for (int li = 0; li < lines; li++) {
                wmore_text(s, plain, tx, ty + li * (plain->height + 2),
                           nwg_cache.row_text[r][li], TIKU_C_TEXT);
            }
        }
    }
}

/*---------------------------------------------------------------------------*/
/* INPUT AND INTERACTION                                                     */
/*---------------------------------------------------------------------------*/

/** @brief Identify the control or story under the pointer. */
static int nwg_hit_test(const nwg_layout_t *L, int x, int y)
{
    if (wmore_pt_in(L->source_btn, x, y)) return NWG_HIT_SOURCE;
    if (wmore_pt_in(L->size_hit, x, y)) return NWG_HIT_SIZE;
    if (wmore_pt_in(L->hero_card, x, y)) return NWG_HIT_HERO;
    for (int r = 0; r < nwg_cache.row_count && r < L->visible_rows; r++) {
        if (wmore_pt_in(L->rows[r], x, y)) {
            return NWG_HIT_ROW0 + r;
        }
    }
    return NWG_HIT_NONE;
}

/**
 * @brief Nonzero when a tap on @p hit does something.
 *
 * The two buttons always do. A story opens in TikuNews only with that
 * setting on; without a feed the lead area asks for the feed again.
 */
static int nwg_hit_acts(int hit)
{
    if (hit == NWG_HIT_SOURCE || hit == NWG_HIT_SIZE) return 1;
    if (hit == NWG_HIT_NONE) return 0;
    if (nwg_open_news) return 1;
    return hit == NWG_HIT_HERO && !nwg_has_feed && !nwg_feed_busy();
}

/** @brief Show button @p hit pressed for NWG_LIT_US after its tap. */
static void nwg_light(int hit)
{
    nwg_lit_hit = hit;
    nwg_lit_until = 0;
    nwg_redraw();
}

/** @brief Open the selected item in the News application. */
static void nwg_launch_story(int idx)
{
    const char *title = NULL;

    nwg_ensure_cfg();
    if (nwg_has_feed && nwg_feed && idx >= 0 && idx < nwg_feed->item_count) {
        title = nwg_feed->items[idx].title;
    }
    surface_news_open_story(nwg_url, title);
    if (!tiku_trk_builtin_shell_embed_raise(surface_news_app.id)) {
        (void)tiku_trk_builtin_shell_launch("news");
    }
}

/** @brief Handle card selection, resizing and window dragging. */
static int nwg_event(tiku_window_t *w, const tiku_event_t *ev, void *ctx)
{
    tiku_rect_t c = tiku_window_content(w);
    nwg_layout_t L;
    int tapped;

    (void)ctx;
    nwg_compute_layout(c, &L);

    if (ev->type == TIKU_EVENT_POINTER_DOWN && ev->button == 1u) {
        nwg_press_hit = nwg_hit_test(&L, ev->x, ev->y);
        if (!nwg_hit_acts(nwg_press_hit)) nwg_press_hit = NWG_HIT_NONE;
        if (nwg_press_hit != NWG_HIT_NONE) nwg_redraw();
    }

    tapped = wmore_drag_step(nwg_ws, &nwg_drag, w, ev, nwg_dirty);

    if (ev->type == TIKU_EVENT_POINTER_MOVE && nwg_drag.dragging &&
        nwg_press_hit != NWG_HIT_NONE) {
        nwg_press_hit = NWG_HIT_NONE;
        nwg_redraw();
    }
    if (ev->type == TIKU_EVENT_DEACTIVATED && nwg_press_hit != NWG_HIT_NONE) {
        nwg_press_hit = NWG_HIT_NONE;
        nwg_redraw();
    }

    if (tapped) {
        int hit = nwg_hit_test(&L, ev->x, ev->y);
        int pressed = nwg_press_hit;
        nwg_press_hit = NWG_HIT_NONE;
        if (hit != NWG_HIT_NONE && hit == pressed) {
            if (hit == NWG_HIT_SOURCE) {
                surface_news_widget_cycle_source();
                nwg_light(hit);
            } else if (hit == NWG_HIT_SIZE) {
                surface_news_widget_set_large(!nwg_large);
                nwg_light(hit);
            } else if (hit == NWG_HIT_HERO) {
                if (!nwg_has_feed && !nwg_feed_busy()) {
                    nwg_start_feed_fetch(0);
                } else {
                    nwg_launch_story(nwg_featured);
                    nwg_redraw();
                }
            } else if (hit >= NWG_HIT_ROW0 &&
                       hit < NWG_HIT_ROW0 + L.visible_rows) {
                int r = hit - NWG_HIT_ROW0;
                if (r < nwg_cache.row_count) {
                    nwg_launch_story(nwg_cache.row_idx[r]);
                }
                nwg_redraw();
            } else {
                nwg_redraw();
            }
        } else if (pressed != NWG_HIT_NONE) {
            nwg_redraw();
        }
    }
    return 0;
}

/** @brief Release resources held by the News window. */
static void nwg_destroy(tiku_window_t *w, void *ctx)
{
    (void)w;
    (void)ctx;
    wmore_drag_cancel(nwg_ws, &nwg_drag, w);
    nwg_press_hit = NWG_HIT_NONE;
    nwg_lit_hit = NWG_HIT_NONE;
    nwg_feed_gen++;
    nwg_stop_work();
    nwg_clear_images();
    free(nwg_feed);
    nwg_feed = NULL;
    nwg_has_feed = 0;
    nwg_cache.valid = 0;
    for (int i = 0; i < SURFACE_NEWS_FEEDS_MAX; i++) {
        nwg_source_drop(&nwg_sources[i]);
    }
    nwg_win = NULL;
}

/** @brief Return the content height for the chosen display size. */
static int nwg_target_content_h(tiku_rect_t area)
{
    int chrome;
    int avail_h;
    int rows;

    if (!nwg_large) return NWG_H;
    chrome = tiku_window_tab_h() + 2 * TIKU_WINDOW_BORDER;
    avail_h = area.h;
    if (avail_h <= 0) {
        tiku_surface_t *ws_s = nwg_ws ? tiku_workspace_surface(nwg_ws) : NULL;
        avail_h = ws_s ? (ws_s->h - 28) : 572;
    }
    rows = (avail_h - 14 - chrome - NWG_BASE_H) / NWG_ROW_H;
    if (rows < NWG_COMPACT_ROWS + 1) rows = NWG_COMPACT_ROWS + 1;
    if (rows > NWG_LARGE_ROWS_MAX) rows = NWG_LARGE_ROWS_MAX;
    /* Never exceed the available desktop height on smaller screens. */
    while (rows > NWG_COMPACT_ROWS &&
           NWG_BASE_H + rows * NWG_ROW_H + chrome + 8 > avail_h) {
        rows--;
    }
    return NWG_BASE_H + rows * NWG_ROW_H;
}

/** @brief Fit the new window height to the visible workspace. */
static void nwg_apply_height(void)
{
    int target_ch, target_fh;
    tiku_surface_t *ws_s;

    if (!nwg_win || !nwg_win->open) return;
    target_ch = nwg_target_content_h(nwg_area);
    target_fh = target_ch + tiku_window_tab_h() + 2 * TIKU_WINDOW_BORDER;
    if (nwg_win->frame.h != target_fh) {
        tiku_rect_t old_frame = nwg_win->frame;
        int top, bot;

        tiku_trk_builtin_damage(nwg_win, old_frame);
        nwg_win->frame.h = target_fh;
        ws_s = nwg_ws ? tiku_workspace_surface(nwg_ws) : NULL;
        top = (nwg_area.h > 0) ? (nwg_area.y + 6) : 28;
        bot = (nwg_area.h > 0) ? (nwg_area.y + nwg_area.h - 6)
                               : (ws_s ? (ws_s->h - 6) : 594);
        if (nwg_win->frame.y + target_fh > bot) {
            nwg_win->frame.y = bot - target_fh;
        }
        if (nwg_win->frame.y < top) {
            nwg_win->frame.y = top;
        }
        if (nwg_ws) tiku_workspace_cache_forget(nwg_ws, nwg_win);
        (void)tiku_trk_builtin_shell_window_frame(
            (uint32_t)nwg_win->generation, nwg_win->frame);
        tiku_trk_builtin_damage(nwg_win, nwg_win->frame);
        if (nwg_dirty) *nwg_dirty = 1;
    }
    nwg_cache.valid = 0;
    nwg_redraw();
}

/*---------------------------------------------------------------------------*/
/* PUBLIC API                                                                */
/*---------------------------------------------------------------------------*/

tiku_window_t *surface_news_widget_open(tiku_workspace_t *workspace,
                                        tiku_rect_t area, int *dirty,
                                        const char *path)
{
    tiku_rect_t frame;
    int ch;

    nwg_ensure_cfg();
    nwg_area = area;
    if (path && path[0] != '\0') {
        (void)surface_news_widget_set_url(path);
    }
    if (nwg_win && nwg_win->open) {
        tiku_workspace_activate(workspace, nwg_win);
        return nwg_win;
    }

    nwg_ws = workspace;
    nwg_dirty = dirty;
    nwg_session_gen++;
    if (nwg_session_gen == 0u) nwg_session_gen++;
    nwg_press_hit = NWG_HIT_NONE;
    nwg_lit_hit = NWG_HIT_NONE;
    nwg_load_sources();

    ch = nwg_target_content_h(area);
    frame = wmore_place(area, NWG_W, ch, 5);
    if (nwg_large && area.h > 0) {
        int top = area.y + 6;
        int bot = area.y + area.h - 6;
        if (frame.y + frame.h > bot) frame.y = bot - frame.h;
        if (frame.y < top) frame.y = top;
    }
    nwg_win = wmore_open_win(workspace, "News", frame,
                             nwg_paint, nwg_event, nwg_destroy);
    if (!nwg_win) return NULL;
    if (!nwg_has_feed) {
        nwg_start_feed_fetch(0);
    } else {
        nwg_start_featured_image_if_needed();
        nwg_redraw();
    }
    return nwg_win;
}

void surface_news_widget_tick(int64_t now)
{
    int http_busy = 0;

    nwg_last_now_us = now;
    if (!nwg_win || !nwg_win->open) return;

    if (nwg_lit_hit != NWG_HIT_NONE && nwg_lit_until != 0 &&
        now >= nwg_lit_until) {
        nwg_lit_hit = NWG_HIT_NONE;
        nwg_redraw();
    }

    if (nwg_pending_delay_s > 0u && now > 0) {
        nwg_next_fetch_us = now + (int64_t)nwg_pending_delay_s * 1000000LL;
        nwg_pending_delay_s = 0u;
    }

    if (nwg_xfer_kind != NWG_XFER_NONE) {
        nwg_last_work_us = now;
        if (now - nwg_last_poll_us < NWG_POLL_US && now >= nwg_last_poll_us) {
            return;
        }
        nwg_last_poll_us = now;
        nwg_poll_xfer();
        return;
    }

    if (nwg_parse_pending || nwg_decode_pending || nwg_sync_pending ||
        surface_news_in_motion(now)) {
        nwg_last_work_us = now;
        return;
    }
    if (now - nwg_last_poll_us < NWG_IDLE_POLL_US && now >= nwg_last_poll_us) {
        return;
    }
    nwg_last_poll_us = now;

    if ((uintptr_t)surface_sync_app_http_busy != 0u) {
        http_busy = surface_sync_app_http_busy();
    }
    if (http_busy) nwg_last_work_us = now;
    /* An armed bench fixture answers app HTTP requests in place of the
     * network: no other source is fetched while one is armed. */
    if ((uintptr_t)surface_fixture_armed != 0u && surface_fixture_armed()) {
        nwg_last_work_us = now;
    }

    if (nwg_has_feed && nwg_feed && nwg_featured >= 0 &&
        nwg_featured < nwg_feed->item_count &&
        nwg_img_state[nwg_featured] == NWG_IMG_PENDING &&
        !http_busy &&
        (nwg_next_img_us == 0 || now >= nwg_next_img_us)) {
        nwg_next_img_us = 0;
        nwg_start_featured_image_if_needed();
        return;
    }

    if (nwg_next_fetch_us == 0 && nwg_refresh_min > 0u && now > 0) {
        nwg_schedule_next_refresh();
    }

    if (nwg_next_fetch_us > 0 && now >= nwg_next_fetch_us) {
        if (http_busy) {
            nwg_schedule_delay(NWG_PREEMPT_DELAY_S);
        } else {
            nwg_start_feed_fetch(nwg_has_feed);
        }
        return;
    }

    /* The shown source has nothing due: the other sources take their turn. */
    nwg_sync_step(now);
}

void surface_news_widget_status(surface_news_widget_status_t *out)
{
    if (!out) return;
    nwg_ensure_cfg();
    memset(out, 0, sizeof *out);
    out->open = (nwg_win != NULL && nwg_win->open) ? 1 : 0;
    snprintf(out->url, sizeof out->url, "%s", nwg_url);
    snprintf(out->source_label, sizeof out->source_label, "%s", nwg_label);
    out->refresh_min = nwg_refresh_min;
    out->large = nwg_large ? 1u : 0u;
    out->open_news = nwg_open_news ? 1u : 0u;
    out->item_count = (nwg_has_feed && nwg_feed) ? (uint16_t)nwg_feed->item_count : 0u;
    out->loading = (nwg_xfer_kind == NWG_XFER_FEED ||
                    nwg_xfer_kind == NWG_XFER_IMG ||
                    nwg_parse_pending || nwg_decode_pending) ? 1u : 0u;
    snprintf(out->updated, sizeof out->updated, "%s", nwg_updated);
    snprintf(out->status, sizeof out->status, "%s", nwg_status);
    if (nwg_has_feed && nwg_feed && nwg_featured >= 0 &&
        nwg_featured < nwg_feed->item_count) {
        snprintf(out->featured_title, sizeof out->featured_title, "%s",
                 nwg_feed->items[nwg_featured].title);
    }
}

int surface_news_widget_set_url(const char *url)
{
    surface_browser_url_t parsed;
    char norm[SURFACE_RSS_LINK_MAX];
    int changed;

    nwg_ensure_cfg();
    if (!url || !surface_browser_url_parse(url, &parsed) ||
        (parsed.scheme != SURFACE_BROWSER_SCHEME_HTTP &&
         parsed.scheme != SURFACE_BROWSER_SCHEME_HTTPS) ||
        !surface_browser_url_format(&parsed, norm, sizeof norm)) {
        return 0;
    }
    changed = strcmp(norm, nwg_url) != 0;
    if (changed) nwg_leave_source();
    snprintf(nwg_url, sizeof nwg_url, "%s", norm);
    surface_news_resolve_label(nwg_url, nwg_label, sizeof nwg_label);
    nwg_load_sources();
    nwg_cfg_save();
    if (nwg_win && nwg_win->open) {
        if (changed) nwg_show_source();
        else nwg_start_feed_fetch(0);
    }
    return 1;
}

int surface_news_widget_set_source_index(int idx)
{
    surface_news_feed_entry_t feeds[SURFACE_NEWS_FEEDS_MAX];
    int n = surface_news_load_feeds(feeds, SURFACE_NEWS_FEEDS_MAX);
    int changed;

    if (idx < 0 || idx >= n) return 0;
    nwg_ensure_cfg();
    changed = strcmp(feeds[idx].url, nwg_url) != 0;
    if (changed) nwg_leave_source();
    snprintf(nwg_url, sizeof nwg_url, "%s", feeds[idx].url);
    snprintf(nwg_label, sizeof nwg_label, "%s", feeds[idx].label);
    nwg_sources_set(feeds, n, idx);
    nwg_cfg_save();
    if (nwg_win && nwg_win->open) {
        if (changed) nwg_show_source();
        else nwg_start_feed_fetch(0);
    }
    return 1;
}

void surface_news_widget_cycle_source(void)
{
    surface_news_feed_entry_t feeds[SURFACE_NEWS_FEEDS_MAX];
    int n = surface_news_load_feeds(feeds, SURFACE_NEWS_FEEDS_MAX);
    int cur = -1;

    if (n <= 0) return;
    nwg_ensure_cfg();
    for (int i = 0; i < n; i++) {
        if (strcmp(feeds[i].url, nwg_url) == 0) {
            cur = i;
            break;
        }
    }
    (void)surface_news_widget_set_source_index((cur + 1) % n);
}

int surface_news_widget_set_refresh_min(int minutes)
{
    nwg_ensure_cfg();
    if (minutes != 0 && minutes != 15 && minutes != 30) return 0;
    nwg_refresh_min = (uint16_t)minutes;
    nwg_cfg_save();
    nwg_schedule_next_refresh();
    return 1;
}

void surface_news_widget_set_large(int large)
{
    int next = large ? 1 : 0;

    nwg_ensure_cfg();
    if (nwg_large == next) return;
    nwg_large = next;
    nwg_cfg_save();
    nwg_apply_height();
}

void surface_news_widget_set_open_news(int on)
{
    int next = on ? 1 : 0;

    nwg_ensure_cfg();
    if (nwg_open_news == next) return;
    nwg_open_news = next;
    nwg_cfg_save();
    if (nwg_press_hit != NWG_HIT_NONE) {
        nwg_press_hit = NWG_HIT_NONE;
        nwg_redraw();
    }
}

void surface_news_widget_reload(void)
{
    nwg_ensure_cfg();
    if (nwg_win && nwg_win->open) {
        nwg_start_feed_fetch(nwg_has_feed);
    }
}

void surface_news_widget_on_feed_updated(const char *feed_url,
                                         const surface_rss_feed_t *feed)
{
    nwg_feed_t *incoming;

    if (!nwg_win || !nwg_win->open || !feed_url || !feed ||
        feed->item_count <= 0) {
        return;
    }
    nwg_ensure_cfg();
    nwg_load_sources();
    if (strcmp(feed_url, nwg_url) != 0) return;

    incoming = calloc(1u, sizeof *incoming);
    if (!incoming) return;
    nwg_copy_rss_feed(feed, incoming);

    nwg_stop_work();
    nwg_feed_gen++;
    /* TikuNews requests the selected photo after publishing the feed.
     * The widget's next idle tick checks the shared HTTP slot. */
    nwg_apply_parsed_feed(incoming);
}

void surface_news_widget_launch_news(void)
{
    nwg_launch_story(nwg_featured);
}

void surface_news_widget_close(void)
{
    if (nwg_ws && nwg_win && nwg_win->open) {
        tiku_workspace_close(nwg_ws, nwg_win);
        nwg_win = NULL;
        if (nwg_dirty) *nwg_dirty = 1;
    }
}

void surface_news_widget_on_timezone_changed(void)
{
    if (nwg_win && nwg_win->open) {
        if (nwg_has_feed) {
            nwg_format_now_hhmm(nwg_updated, sizeof nwg_updated);
            nwg_update_idle_status();
        }
        nwg_redraw();
    }
}
