/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * widgets_news.c - floating News desktop widget derived from TikuNews.
 *
 * Shares TikuNews's RSS/Atom source catalog, parser (rss_feed.c), worker-thread
 * photo resampler, fast text wrapper, and deep-link story launcher.  Presents
 * one prominent featured story with a pre-scaled 1:1 photo and four compact
 * headlines beneath it, with configurable source and auto-refresh in
 * Settings -> Widgets or /surface/widgets/news.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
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

extern uint32_t tiku_app_http_start_stream(const char *url) __attribute__((weak));
extern void     tiku_app_http_poll(uint32_t req_id, tiku_app_http_status_t *out)
    __attribute__((weak));
extern size_t   tiku_app_http_read(uint32_t req_id, void *buf, size_t cap)
    __attribute__((weak));
extern void     tiku_app_http_cancel(uint32_t req_id) __attribute__((weak));
extern int      tiku_posix_open(const char *path, int flags, ...) __attribute__((weak));
extern ssize_t  tiku_posix_read(int fd, void *buf, size_t n) __attribute__((weak));
extern ssize_t  tiku_posix_write(int fd, const void *buf, size_t n) __attribute__((weak));
extern int      tiku_posix_close(int fd) __attribute__((weak));

#define NWG_W               360
#define NWG_H               324
#define NWG_PAD             8
#define NWG_HDR_H           26
#define NWG_HERO_H          136
#define NWG_PHOTO_W         144
#define NWG_PHOTO_H         90
#define NWG_SUBHDR_H        18
#define NWG_HEADLINE_ROWS   4
#define NWG_ROW_H           24
#define NWG_FTR_H           20

#define NWG_POLL_US         30000
#define NWG_IDLE_POLL_US    200000
#define NWG_FEED_BYTES_MAX  (256u * 1024u)
#define NWG_IMG_BYTES_MAX   (256u * 1024u)
#define NWG_IMG_CACHE_MAX   6
#define NWG_WORK_PARSE_KEY  "news-w-parse"
#define NWG_WORK_IMG_KEY    "news-w-img"

static const char nwg_store_path[] = "/data/ts/news_widget";

typedef enum {
    NWG_XFER_NONE = 0,
    NWG_XFER_FEED,
    NWG_XFER_IMG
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
    NWG_HIT_SYNC,
    NWG_HIT_OPEN,
    NWG_HIT_HERO,
    NWG_HIT_PREV,
    NWG_HIT_NEXT,
    NWG_HIT_ROW0,
    NWG_HIT_ROW1,
    NWG_HIT_ROW2,
    NWG_HIT_ROW3
};

typedef struct {
    tiku_rect_t source_btn;
    tiku_rect_t sync_btn;
    tiku_rect_t open_btn;
    tiku_rect_t hero_card;
    tiku_rect_t photo_box;
    tiku_rect_t prev_btn;
    tiku_rect_t next_btn;
    tiku_rect_t subhdr;
    tiku_rect_t rows[NWG_HEADLINE_ROWS];
    tiku_rect_t footer;
} nwg_layout_t;

typedef struct {
    int   valid;
    uint32_t feed_gen;
    int   featured;
    int   font_h;
    int   hero_lines;
    char  hero_title[3][128];
    char  hero_summary[1][128];
    int   row_count;
    int   row_idx[NWG_HEADLINE_ROWS];
    char  row_text[NWG_HEADLINE_ROWS][128];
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

typedef struct {
    uint32_t     session_gen;
    uint32_t     feed_gen;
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
static wmore_drag_t      nwg_drag;
static int               nwg_press_hit;

static int               nwg_cfg_loaded;
static char              nwg_url[SURFACE_RSS_LINK_MAX];
static char              nwg_label[32];
static uint16_t          nwg_refresh_min = 15u;

static uint32_t          nwg_session_gen;
static uint32_t          nwg_feed_gen;
static int               nwg_has_feed;
static nwg_feed_t       *nwg_feed;
static int               nwg_featured;
static char              nwg_updated[16];
static char              nwg_status[80];
static char              nwg_error[128];

static tiku_image_t      nwg_imgs[SURFACE_RSS_ITEMS_MAX];
static nwg_img_state_t   nwg_img_state[SURFACE_RSS_ITEMS_MAX];
static int               nwg_img_loaded_count;

static nwg_xfer_t        nwg_xfer_kind;
static int               nwg_xfer_item = -1;
static uint32_t          nwg_req_id;
static uint8_t          *nwg_xfer_buf;
static size_t            nwg_xfer_len;
static size_t            nwg_xfer_cap;
static int               nwg_parse_pending;
static int               nwg_decode_pending;

static int64_t           nwg_last_poll_us;
static int64_t           nwg_next_fetch_us;
static int64_t           nwg_last_now_us;

static nwg_text_cache_t  nwg_cache;

/*---------------------------------------------------------------------------*/
/* SHARED HTTP TRANSPORT & PERSISTENCE                                       */
/*---------------------------------------------------------------------------*/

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

static size_t nwg_http_read(uint32_t req_id, void *buf, size_t cap)
{
    const surface_news_http_ops_t *ops = NULL;
    void *ctx = NULL;

    surface_news_get_http_ops(&ops, &ctx);
    if (ops && ops->read) return ops->read(ctx, req_id, buf, cap);
    if ((uintptr_t)tiku_app_http_read != 0u) {
        return tiku_app_http_read(req_id, buf, cap);
    }
    return 0u;
}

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

static void nwg_redraw(void)
{
    wmore_redraw(nwg_win, nwg_dirty);
}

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

static void nwg_cfg_save(void)
{
    char buf[448];
    int n, fd;

    if ((uintptr_t)tiku_posix_open == 0u ||
        (uintptr_t)tiku_posix_write == 0u ||
        (uintptr_t)tiku_posix_close == 0u) {
        return;
    }
    n = snprintf(buf, sizeof buf, "url=%s\nrefresh_min=%u\n",
                 nwg_url, (unsigned)nwg_refresh_min);
    if (n <= 0 || (size_t)n >= sizeof buf) return;
    fd = tiku_posix_open(nwg_store_path, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) return;
    (void)tiku_posix_write(fd, buf, (size_t)n);
    (void)tiku_posix_close(fd);
}

static void nwg_ensure_cfg(void)
{
    const surface_news_feed_entry_t *def;
    char buf[448];
    ssize_t got;
    int fd;

    if (nwg_cfg_loaded) return;
    nwg_cfg_loaded = 1;
    def = surface_news_builtin_feed(0);
    if (def) {
        snprintf(nwg_url, sizeof nwg_url, "%s", def->url);
        snprintf(nwg_label, sizeof nwg_label, "%s", def->label);
    } else {
        nwg_url[0] = '\0';
        snprintf(nwg_label, sizeof nwg_label, "News");
    }
    nwg_refresh_min = 15u;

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
        }
        if (!nl) break;
        line = nl + 1;
    }
}

/*---------------------------------------------------------------------------*/
/* TRANSFER, IMAGE CACHE & WORKER-THREAD JOBS                                */
/*---------------------------------------------------------------------------*/

static void nwg_clear_images(void)
{
    for (int i = 0; i < SURFACE_RSS_ITEMS_MAX; i++) {
        tiku_image_free(&nwg_imgs[i]);
        nwg_img_state[i] = NWG_IMG_NONE;
    }
    nwg_img_loaded_count = 0;
}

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
    free(nwg_xfer_buf);
    nwg_xfer_buf = NULL;
    nwg_xfer_len = 0u;
    nwg_xfer_cap = 0u;
}

static int nwg_xfer_append(const uint8_t *data, size_t n, size_t max_bytes)
{
    if (n == 0u) return 1;
    if (nwg_xfer_len + n > max_bytes) return 0;
    if (nwg_xfer_len + n + 1u > nwg_xfer_cap) {
        size_t next_cap = nwg_xfer_cap ? nwg_xfer_cap * 2u : 16384u;
        uint8_t *nb;
        while (next_cap < nwg_xfer_len + n + 1u) next_cap *= 2u;
        if (next_cap > max_bytes + 1u) next_cap = max_bytes + 1u;
        nb = realloc(nwg_xfer_buf, next_cap);
        if (!nb) return 0;
        nwg_xfer_buf = nb;
        nwg_xfer_cap = next_cap;
    }
    memcpy(nwg_xfer_buf + nwg_xfer_len, data, n);
    nwg_xfer_len += n;
    nwg_xfer_buf[nwg_xfer_len] = '\0';
    return 1;
}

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

static void nwg_start_featured_image_if_needed(void)
{
    uint32_t id;

    if (!nwg_has_feed || !nwg_feed || nwg_xfer_kind != NWG_XFER_NONE ||
        nwg_parse_pending || nwg_decode_pending) {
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
        nwg_img_state[nwg_featured] = NWG_IMG_FAILED;
        return;
    }
    nwg_xfer_kind = NWG_XFER_IMG;
    nwg_xfer_item = nwg_featured;
    nwg_req_id = id;
    nwg_xfer_len = 0u;
    nwg_xfer_cap = 0u;
    nwg_img_state[nwg_featured] = NWG_IMG_LOADING;
}

static void nwg_schedule_next_refresh(void)
{
    if (nwg_refresh_min > 0u && nwg_last_now_us > 0) {
        nwg_next_fetch_us = nwg_last_now_us +
                            (int64_t)nwg_refresh_min * 60LL * 1000000LL;
    } else {
        nwg_next_fetch_us = 0;
    }
}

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
            j->out_feed->item_count = full->item_count;
            for (int i = 0; i < full->item_count; i++) {
                snprintf(j->out_feed->items[i].title,
                         sizeof j->out_feed->items[i].title, "%s",
                         full->items[i].title);
                snprintf(j->out_feed->items[i].image_url,
                         sizeof j->out_feed->items[i].image_url, "%s",
                         full->items[i].image_url);
                snprintf(j->out_feed->items[i].published,
                         sizeof j->out_feed->items[i].published, "%s",
                         full->items[i].published);
                snprintf(j->out_feed->items[i].summary,
                         sizeof j->out_feed->items[i].summary, "%s",
                         full->items[i].summary);
            }
            j->ok = 1;
        }
    }
    free(full);
    free(j->raw);
    j->raw = NULL;
}

static void nwg_parse_job_done(void *ctx)
{
    nwg_parse_job_t *j = ctx;

    if (!j || !nwg_win || !nwg_win->open ||
        nwg_session_gen != j->session_gen ||
        nwg_feed_gen != j->feed_gen) {
        return;
    }
    nwg_parse_pending = 0;
    if (!j->ok || !j->out_feed) {
        snprintf(nwg_error, sizeof nwg_error, "No readable stories (HTTP %u)",
                 (unsigned)j->status_code);
        snprintf(nwg_status, sizeof nwg_status, "No stories found");
        nwg_cache.valid = 0;
        nwg_schedule_next_refresh();
        nwg_redraw();
        return;
    }

    free(nwg_feed);
    nwg_feed = j->out_feed;
    j->out_feed = NULL;
    nwg_has_feed = 1;
    nwg_featured = 0;
    nwg_error[0] = '\0';
    nwg_cache.valid = 0;
    nwg_format_now_hhmm(nwg_updated, sizeof nwg_updated);

    /* Prefer the first story with a photo as the initial prominent story. */
    for (int i = 0; i < nwg_feed->item_count; i++) {
        nwg_img_state[i] = (nwg_feed->items[i].image_url[0] != '\0')
                               ? NWG_IMG_PENDING : NWG_IMG_NONE;
    }
    if (nwg_feed->item_count > 0 && nwg_img_state[0] != NWG_IMG_PENDING) {
        for (int i = 1; i < nwg_feed->item_count && i < 5; i++) {
            if (nwg_img_state[i] == NWG_IMG_PENDING) {
                nwg_featured = i;
                break;
            }
        }
    }

    nwg_update_idle_status();
    nwg_schedule_next_refresh();
    nwg_start_featured_image_if_needed();
    nwg_redraw();
}

static void nwg_parse_job_free(void *ctx)
{
    nwg_parse_job_t *j = ctx;
    if (!j) return;
    free(j->raw);
    free(j->out_feed);
    free(j);
}

static void nwg_img_job_run(void *ctx)
{
    nwg_img_job_t *j = ctx;
    tiku_image_t dec;
    int fw, fh;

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
    tiku_image_fit_size(dec.w, dec.h, NWG_PHOTO_W, NWG_PHOTO_H, &fw, &fh);
    if (surface_news_resample_rgb(&dec, fw, fh, j->bg_rgb, &j->photo)) {
        j->ok = 1;
    }
    tiku_image_free(&dec);
}

static void nwg_img_job_done(void *ctx)
{
    nwg_img_job_t *j = ctx;
    int idx;

    if (!j || !nwg_win || !nwg_win->open ||
        nwg_session_gen != j->session_gen ||
        nwg_feed_gen != j->feed_gen) {
        return;
    }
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

static void nwg_img_job_free(void *ctx)
{
    nwg_img_job_t *j = ctx;
    if (!j) return;
    free(j->raw);
    tiku_image_free(&j->photo);
    free(j);
}

static void nwg_finish_feed_xfer(const tiku_app_http_status_t *hs)
{
    uint8_t *raw = nwg_xfer_buf;
    size_t raw_len = nwg_xfer_len;
    nwg_parse_job_t *job;
    tiku_work_job_t work;

    nwg_xfer_buf = NULL;
    nwg_xfer_len = 0u;
    nwg_xfer_cap = 0u;
    nwg_xfer_kind = NWG_XFER_NONE;
    nwg_req_id = 0u;

    if (hs->state == TIKU_APP_HTTP_ERROR || raw == NULL || raw_len == 0u) {
        const char *err = hs->error[0] ? hs->error : "Could not load feed";
        free(raw);
        snprintf(nwg_error, sizeof nwg_error, "%.110s", err);
        snprintf(nwg_status, sizeof nwg_status, "Error: %.60s", err);
        nwg_schedule_next_refresh();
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

    memset(&work, 0, sizeof work);
    work.run = nwg_parse_job_run;
    work.done = nwg_parse_job_done;
    work.free = nwg_parse_job_free;
    work.ctx = job;
    snprintf(work.key, sizeof work.key, "%s", NWG_WORK_PARSE_KEY);

    if (tiku_work_post_slow(&work) != 0) {
        nwg_parse_job_free(job);
        snprintf(nwg_status, sizeof nwg_status, "Worker busy");
        nwg_redraw();
        return;
    }
    nwg_parse_pending = 1;
    snprintf(nwg_status, sizeof nwg_status, "Parsing %s...", nwg_label);
    nwg_redraw();
}

static void nwg_finish_img_xfer(const tiku_app_http_status_t *hs)
{
    int idx = nwg_xfer_item;
    uint8_t *raw = nwg_xfer_buf;
    size_t raw_len = nwg_xfer_len;
    nwg_img_job_t *job;
    tiku_work_job_t work;

    nwg_xfer_buf = NULL;
    nwg_xfer_len = 0u;
    nwg_xfer_cap = 0u;
    nwg_xfer_kind = NWG_XFER_NONE;
    nwg_xfer_item = -1;
    nwg_req_id = 0u;

    if (!nwg_feed || idx < 0 || idx >= nwg_feed->item_count ||
        hs->state != TIKU_APP_HTTP_DONE || hs->status_code != 200u ||
        raw == NULL || raw_len <= 32u) {
        free(raw);
        if (nwg_feed && idx >= 0 && idx < nwg_feed->item_count) {
            nwg_img_state[idx] = NWG_IMG_FAILED;
            if (idx == nwg_featured) nwg_redraw();
        }
        return;
    }

    job = calloc(1u, sizeof *job);
    if (!job) {
        free(raw);
        nwg_img_state[idx] = NWG_IMG_FAILED;
        return;
    }
    job->session_gen = nwg_session_gen;
    job->feed_gen = nwg_feed_gen;
    job->item_idx = idx;
    job->bg_rgb = wmore_card_bg();
    job->raw = raw;
    job->raw_len = raw_len;

    memset(&work, 0, sizeof work);
    work.run = nwg_img_job_run;
    work.done = nwg_img_job_done;
    work.free = nwg_img_job_free;
    work.ctx = job;
    snprintf(work.key, sizeof work.key, "%s", NWG_WORK_IMG_KEY);

    if (tiku_work_post_slow(&work) != 0) {
        nwg_img_job_free(job);
        nwg_img_state[idx] = NWG_IMG_FAILED;
        return;
    }
    nwg_decode_pending = 1;
    nwg_img_state[idx] = NWG_IMG_DECODING;
}

static void nwg_start_feed_fetch(void)
{
    uint32_t id;

    nwg_ensure_cfg();
    if (nwg_url[0] == '\0') return;
    nwg_cancel_xfer();
    (void)tiku_work_cancel(NWG_WORK_PARSE_KEY);
    (void)tiku_work_cancel(NWG_WORK_IMG_KEY);
    nwg_parse_pending = 0;
    nwg_decode_pending = 0;
    nwg_feed_gen++;
    nwg_clear_images();
    nwg_error[0] = '\0';
    nwg_cache.valid = 0;

    id = nwg_http_start(nwg_url);
    if (id == 0u) {
        snprintf(nwg_error, sizeof nwg_error, "Network unavailable");
        snprintf(nwg_status, sizeof nwg_status, "Network unavailable");
        nwg_schedule_next_refresh();
        nwg_redraw();
        return;
    }
    nwg_xfer_kind = NWG_XFER_FEED;
    nwg_req_id = id;
    snprintf(nwg_status, sizeof nwg_status, "Loading %s...", nwg_label);
    nwg_redraw();
}

static void nwg_poll_xfer(void)
{
    tiku_app_http_status_t hs;
    uint8_t chunk[4096];
    size_t max_bytes;
    int overflow = 0, reads = 0;

    if (nwg_xfer_kind == NWG_XFER_NONE || nwg_req_id == 0u) return;
    max_bytes = (nwg_xfer_kind == NWG_XFER_FEED) ? NWG_FEED_BYTES_MAX
                                                 : NWG_IMG_BYTES_MAX;
    nwg_http_poll(nwg_req_id, &hs);

    while (reads < 8) {
        size_t got = nwg_http_read(nwg_req_id, chunk, sizeof chunk);
        if (got == 0u) break;
        reads++;
        if (!nwg_xfer_append(chunk, got, max_bytes)) {
            overflow = 1;
            break;
        }
    }

    if (overflow) {
        if (nwg_xfer_kind == NWG_XFER_FEED) {
            nwg_http_cancel(nwg_req_id);
            hs.state = TIKU_APP_HTTP_DONE;
            nwg_finish_feed_xfer(&hs);
        } else {
            int idx = nwg_xfer_item;
            nwg_cancel_xfer();
            if (nwg_feed && idx >= 0 && idx < nwg_feed->item_count) {
                nwg_img_state[idx] = NWG_IMG_FAILED;
                if (idx == nwg_featured) nwg_redraw();
            }
        }
        return;
    }

    if ((hs.state == TIKU_APP_HTTP_DONE || hs.state == TIKU_APP_HTTP_ERROR) &&
        reads < 8) {
        if (nwg_xfer_kind == NWG_XFER_FEED) nwg_finish_feed_xfer(&hs);
        else nwg_finish_img_xfer(&hs);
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
            unsigned kb16 = (unsigned)((nwg_xfer_len / 1024u) & ~15u);
            if (kb16 > 0u) {
                snprintf(next_st, sizeof next_st, "Loading %s (%u KB)...",
                         nwg_label, kb16);
            } else {
                snprintf(next_st, sizeof next_st, "Loading %s...", nwg_label);
            }
        }
        if (next_st[0] != '\0' && strcmp(nwg_status, next_st) != 0) {
            snprintf(nwg_status, sizeof nwg_status, "%s", next_st);
            nwg_redraw();
        }
    }
}

/*---------------------------------------------------------------------------*/
/* LAYOUT, TEXT CACHE & PAINTING                                             */
/*---------------------------------------------------------------------------*/

static void nwg_compute_layout(tiku_rect_t c, nwg_layout_t *L)
{
    int x = c.x + NWG_PAD;
    int y = c.y + NWG_PAD;
    int w = c.w - 2 * NWG_PAD;
    int open_w = tiku_ui_button_w("Open", 46);
    int sync_w = tiku_ui_button_w("Sync", 46);
    int src_max_w;
    int src_w;

    memset(L, 0, sizeof *L);
    if (w < 200) w = 200;

    L->open_btn = (tiku_rect_t){ x + w - open_w, y + 1, open_w, 24 };
    L->sync_btn = (tiku_rect_t){ L->open_btn.x - 5 - sync_w, y + 1, sync_w, 24 };
    src_max_w = L->sync_btn.x - 6 - x;
    if (src_max_w < 72) src_max_w = 72;

    src_w = tiku_text_width(tiku_font_bold(), nwg_label) + 30;
    if (src_w < 84) src_w = 84;
    if (src_w > src_max_w) src_w = src_max_w;
    L->source_btn = (tiku_rect_t){ x, y + 1, src_w, 24 };

    y += NWG_HDR_H + 6;
    L->hero_card = (tiku_rect_t){ x, y, w, NWG_HERO_H };
    L->photo_box = (tiku_rect_t){ x + 10, y + 10, NWG_PHOTO_W, NWG_PHOTO_H };

    y += NWG_HERO_H + 6;
    L->subhdr = (tiku_rect_t){ x, y, w, NWG_SUBHDR_H };
    L->next_btn = (tiku_rect_t){ x + w - 22, y, 22, 18 };
    L->prev_btn = (tiku_rect_t){ L->next_btn.x - 25, y, 22, 18 };

    y += NWG_SUBHDR_H + 4;
    for (int i = 0; i < NWG_HEADLINE_ROWS; i++) {
        L->rows[i] = (tiku_rect_t){ x, y + i * NWG_ROW_H, w, NWG_ROW_H };
    }

    L->footer = (tiku_rect_t){ c.x, c.y + c.h - NWG_FTR_H, c.w, NWG_FTR_H };
}

static void nwg_ensure_text_cache(const nwg_layout_t *L)
{
    const tiku_font_t *bold = tiku_font_bold();
    const tiku_font_t *plain = tiku_font_plain();
    const tiku_font_t *sf = tiku_font_small();
    int hero_tw, sum_tw, row_tw;

    if (!nwg_has_feed || !nwg_feed || nwg_feed->item_count <= 0) {
        nwg_cache.valid = 0;
        return;
    }
    if (nwg_featured < 0 || nwg_featured >= nwg_feed->item_count) {
        nwg_featured = 0;
    }
    if (nwg_cache.valid && nwg_cache.feed_gen == nwg_feed_gen &&
        nwg_cache.featured == nwg_featured &&
        nwg_cache.font_h == bold->height) {
        return;
    }

    memset(&nwg_cache, 0, sizeof nwg_cache);
    nwg_cache.valid = 1;
    nwg_cache.feed_gen = nwg_feed_gen;
    nwg_cache.featured = nwg_featured;
    nwg_cache.font_h = bold->height;

    hero_tw = (L->hero_card.x + L->hero_card.w - 10) -
              (L->photo_box.x + L->photo_box.w + 10);
    sum_tw = L->hero_card.w - 20;
    row_tw = L->rows[0].w - 22;

    {
        const nwg_item_t *it = &nwg_feed->items[nwg_featured];
        const char *sum = it->summary[0]
                              ? it->summary
                              : "Tap story to read full article in TikuNews";
        nwg_cache.hero_lines = surface_news_wrap_lines(bold, hero_tw, it->title,
                                                       3, nwg_cache.hero_title);
        (void)surface_news_wrap_lines(sf, sum_tw, sum, 1, nwg_cache.hero_summary);
    }

    if (nwg_feed->item_count > 1) {
        int max_rows = nwg_feed->item_count - 1;
        if (max_rows > NWG_HEADLINE_ROWS) max_rows = NWG_HEADLINE_ROWS;
        for (int r = 0; r < max_rows; r++) {
            int idx = (nwg_featured + 1 + r) % nwg_feed->item_count;
            char one[1][128];
            nwg_cache.row_idx[r] = idx;
            (void)surface_news_wrap_lines(plain, row_tw,
                                          nwg_feed->items[idx].title, 1, one);
            snprintf(nwg_cache.row_text[r], sizeof nwg_cache.row_text[r],
                     "%s", one[0]);
            nwg_cache.row_count++;
        }
    }
}

static void nwg_draw_photo_placeholder(tiku_surface_t *s, tiku_rect_t box,
                                       int loading, tiku_rgb_t border)
{
    tiku_rgb_t bg = tiku_rgb_mix(wmore_card_bg(), TIKU_C_PANEL, 140u);
    tiku_rgb_t fg = tiku_dim(TIKU_C_TEXT, bg);

    tiku_fill(s, box, bg);
    tiku_frame(s, box, border);
    if (loading) {
        tiku_text_centered(s, wmore_small_font(), box, "Loading photo...", fg);
    } else {
        int lx = box.x + 18;
        int ly = box.y + 22;
        int lw = box.w - 36;
        tiku_fill(s, (tiku_rect_t){ lx, ly, lw, 10 },
                  tiku_rgb_mix(bg, fg, 90u));
        tiku_hline(s, lx, ly + 22, lw, fg);
        tiku_hline(s, lx, ly + 31, lw - 16, fg);
        tiku_hline(s, lx, ly + 40, lw - 8, fg);
    }
}

static void nwg_paint(tiku_window_t *w, tiku_surface_t *s, tiku_rect_t c,
                      void *ctx)
{
    const tiku_font_t *bold = tiku_font_bold();
    const tiku_font_t *plain = tiku_font_plain();
    const tiku_font_t *sf = wmore_small_font();
    tiku_rgb_t card_bg = wmore_card_bg();
    tiku_rgb_t border = wmore_border();
    tiku_rgb_t accent = wmore_color(TIKU_C_SELECT);
    tiku_rgb_t quiet = tiku_dim(TIKU_C_TEXT, TIKU_C_PANEL);
    tiku_rgb_t card_quiet = tiku_dim(TIKU_C_TEXT, card_bg);
    tiku_rgb_t sep = tiku_rgb_mix(TIKU_C_PANEL, border, 110u);
    tiku_rect_t saved = s->clip;
    nwg_layout_t L;
    int busy;

    (void)w;
    (void)ctx;
    nwg_ensure_cfg();
    nwg_compute_layout(c, &L);
    nwg_ensure_text_cache(&L);
    busy = (nwg_xfer_kind == NWG_XFER_FEED || nwg_parse_pending);

    wmore_paint_bg(s, c);

    /* Top header: source switcher pill + BeOS Sync & Open buttons. */
    {
        tiku_rgb_t pill_bg = (nwg_press_hit == NWG_HIT_SOURCE)
                                 ? tiku_rgb_mix(TIKU_C_PANEL, accent, 80u)
                                 : tiku_rgb_mix(TIKU_C_PANEL, accent, 42u);
        tiku_rgb_t pill_fg = wmore_is_dark()
                                 ? tiku_rgb_mix(accent, 0xffffff, 140u)
                                 : accent;
        char fit[1][128];
        tiku_rect_t arrow_r = {
            L.source_btn.x + L.source_btn.w - 19, L.source_btn.y + 4,
            14, L.source_btn.h - 8
        };

        tiku_fill_round(s, L.source_btn, 4, TIKU_CORNER_ALL, pill_bg);
        tiku_frame_round(s, L.source_btn, 4, TIKU_CORNER_ALL,
                         tiku_rgb_mix(border, accent, 120u));
        (void)surface_news_wrap_lines(bold, L.source_btn.w - 28, nwg_label,
                                      1, fit);
        wmore_text(s, bold, L.source_btn.x + 9,
                   L.source_btn.y + (L.source_btn.h - bold->height) / 2,
                   fit[0], pill_fg);
        tiku_ui_arrow(s, arrow_r, 1, 1);

        tiku_ui_button(s, L.sync_btn, busy ? "..." : "Sync",
                       nwg_press_hit == NWG_HIT_SYNC ? TIKU_S_PRESSED : 0u);
        tiku_ui_button(s, L.open_btn, "Open",
                       (nwg_press_hit == NWG_HIT_OPEN ? TIKU_S_PRESSED : 0u) |
                       TIKU_S_DEFAULT);
    }

    /* Prominent featured story hero card. */
    {
        tiku_rgb_t hbg = (nwg_press_hit == NWG_HIT_HERO)
                             ? tiku_rgb_mix(card_bg, accent, 36u)
                             : card_bg;
        tiku_fill_round(s, L.hero_card, 5, TIKU_CORNER_ALL, hbg);
        tiku_frame_round(s, L.hero_card, 5, TIKU_CORNER_ALL, border);
        tiku_fill(s, (tiku_rect_t){
            L.hero_card.x + 1, L.hero_card.y + 6, 3, L.hero_card.h - 12
        }, accent);

        if (!nwg_has_feed || !nwg_feed || nwg_feed->item_count <= 0) {
            const char *msg = nwg_error[0]
                                  ? nwg_error
                                  : (busy ? "Fetching latest headlines..."
                                          : "Tap Sync to load headlines");
            tiku_text_centered(s, plain, L.hero_card, msg, card_quiet);
        } else {
            int tx = L.photo_box.x + L.photo_box.w + 10;
            int ty = L.hero_card.y + 10;
            const nwg_item_t *it = &nwg_feed->items[nwg_featured];

            /* Left prominent featured photo. */
            if (nwg_img_state[nwg_featured] == NWG_IMG_READY &&
                nwg_imgs[nwg_featured].px != NULL) {
                const tiku_image_t *im = &nwg_imgs[nwg_featured];
                tiku_rect_t dst = {
                    L.photo_box.x + (L.photo_box.w - im->w) / 2,
                    L.photo_box.y + (L.photo_box.h - im->h) / 2,
                    im->w, im->h
                };
                if (im->w < L.photo_box.w || im->h < L.photo_box.h) {
                    tiku_fill(s, L.photo_box,
                              tiku_rgb_mix(card_bg, TIKU_C_PANEL, 120u));
                }
                tiku_paint_rgb_image(s, im->px, im->w, im->h, dst,
                                     tiku_rect_intersect(saved, L.photo_box));
                tiku_frame(s, L.photo_box, border);
            } else {
                int img_busy = (nwg_img_state[nwg_featured] == NWG_IMG_LOADING ||
                                nwg_img_state[nwg_featured] == NWG_IMG_DECODING ||
                                nwg_img_state[nwg_featured] == NWG_IMG_PENDING);
                nwg_draw_photo_placeholder(s, L.photo_box, img_busy, border);
            }

            /* Right kicker + bold 3-line headline. */
            {
                char kicker[48];
                tiku_rgb_t kfg = wmore_is_dark()
                                     ? tiku_rgb_mix(accent, 0xffffff, 130u)
                                     : accent;
                if (it->published[0] != '\0') {
                    snprintf(kicker, sizeof kicker, "%s \xC2\xB7 %s",
                             nwg_featured == 0 ? "TOP STORY" : "FEATURED",
                             it->published);
                } else {
                    snprintf(kicker, sizeof kicker, "%s",
                             nwg_featured == 0 ? "TOP STORY" : "FEATURED");
                }
                wmore_text(s, sf, tx, ty, kicker, kfg);
                ty += sf->height + 5;
                for (int i = 0; i < nwg_cache.hero_lines; i++) {
                    wmore_text(s, bold, tx, ty, nwg_cache.hero_title[i],
                               TIKU_C_TEXT);
                    ty += bold->height + 2;
                }
            }

            /* Full-width lead summary line at base of hero card. */
            if (nwg_cache.hero_summary[0][0] != '\0') {
                int sy = L.photo_box.y + L.photo_box.h + 8;
                tiku_hline(s, L.hero_card.x + 10, sy - 4,
                           L.hero_card.w - 20, sep);
                wmore_text(s, sf, L.hero_card.x + 10, sy,
                           nwg_cache.hero_summary[0], card_quiet);
            }
        }
    }

    /* Headlines subheader + Prev/Next stepper. */
    {
        char counter[24];
        wmore_text(s, sf, L.subhdr.x + 2,
                   L.subhdr.y + (L.subhdr.h - sf->height) / 2,
                   "HEADLINES", quiet);
        if (nwg_has_feed && nwg_feed && nwg_feed->item_count > 0) {
            snprintf(counter, sizeof counter, "%d/%d",
                     nwg_featured + 1, nwg_feed->item_count);
            wmore_text_right(s, sf,
                             (tiku_rect_t){ L.subhdr.x, L.subhdr.y,
                                            L.prev_btn.x - 6 - L.subhdr.x,
                                            L.subhdr.h },
                             counter, quiet);
        }
        tiku_ui_button(s, L.prev_btn, "<",
                       nwg_press_hit == NWG_HIT_PREV ? TIKU_S_PRESSED : 0u);
        tiku_ui_button(s, L.next_btn, ">",
                       nwg_press_hit == NWG_HIT_NEXT ? TIKU_S_PRESSED : 0u);
    }

    /* Four headline rows below the prominent featured card. */
    for (int r = 0; r < NWG_HEADLINE_ROWS; r++) {
        tiku_rect_t row = L.rows[r];
        if (r > 0) {
            tiku_hline(s, row.x + 4, row.y, row.w - 8, sep);
        }
        if (r < nwg_cache.row_count) {
            int hit_id = NWG_HIT_ROW0 + r;
            if (nwg_press_hit == hit_id) {
                tiku_fill(s, row, tiku_rgb_mix(TIKU_C_PANEL, accent, 38u));
            }
            wmore_fill_circle(s, row.x + 8, row.y + row.h / 2, 2, accent);
            wmore_text(s, plain, row.x + 17,
                       row.y + (row.h - plain->height) / 2,
                       nwg_cache.row_text[r], TIKU_C_TEXT);
        } else if (r == 0 && (!nwg_has_feed || !nwg_feed || nwg_feed->item_count <= 1)) {
            wmore_text(s, sf, row.x + 6,
                       row.y + (row.h - sf->height) / 2,
                       busy ? "Waiting for headlines..." : "No more headlines",
                       quiet);
        }
    }

    /* Footer bar. */
    {
        tiku_rect_t fl = {
            L.footer.x + NWG_PAD, L.footer.y + 1,
            L.footer.w - 2 * NWG_PAD, L.footer.h - 2
        };
        const char *right_hint = nwg_has_feed ? "Tap hero to read" : "";
        int rw = right_hint[0] ? tiku_text_width(sf, right_hint) + 10 : 0;
        char left_fit[1][128];

        tiku_hline(s, L.footer.x + 1, L.footer.y, L.footer.w - 2, border);
        (void)surface_news_wrap_lines(sf, fl.w - rw, nwg_status, 1, left_fit);
        wmore_text(s, sf, fl.x, fl.y + (fl.h - sf->height) / 2,
                   left_fit[0], quiet);
        if (right_hint[0]) {
            wmore_text_right(s, sf, fl, right_hint, quiet);
        }
    }
}

/*---------------------------------------------------------------------------*/
/* INPUT & INTERACTION                                                       */
/*---------------------------------------------------------------------------*/

static int nwg_hit_test(const nwg_layout_t *L, int x, int y)
{
    if (wmore_pt_in(L->source_btn, x, y)) return NWG_HIT_SOURCE;
    if (wmore_pt_in(L->sync_btn, x, y)) return NWG_HIT_SYNC;
    if (wmore_pt_in(L->open_btn, x, y)) return NWG_HIT_OPEN;
    if (wmore_pt_in(L->hero_card, x, y)) return NWG_HIT_HERO;
    if (wmore_pt_in(L->prev_btn, x, y)) return NWG_HIT_PREV;
    if (wmore_pt_in(L->next_btn, x, y)) return NWG_HIT_NEXT;
    for (int r = 0; r < NWG_HEADLINE_ROWS; r++) {
        if (r < nwg_cache.row_count && wmore_pt_in(L->rows[r], x, y)) {
            return NWG_HIT_ROW0 + r;
        }
    }
    return NWG_HIT_NONE;
}

static void nwg_select_featured(int idx)
{
    if (!nwg_has_feed || !nwg_feed || idx < 0 || idx >= nwg_feed->item_count) return;
    if (nwg_featured == idx) return;
    nwg_featured = idx;
    nwg_cache.valid = 0;
    if (nwg_xfer_kind == NWG_XFER_IMG && nwg_xfer_item != idx) {
        nwg_cancel_xfer();
    }
    nwg_start_featured_image_if_needed();
    nwg_redraw();
}

static int nwg_event(tiku_window_t *w, const tiku_event_t *ev, void *ctx)
{
    tiku_rect_t c = tiku_window_content(w);
    nwg_layout_t L;
    int tapped;

    (void)ctx;
    nwg_compute_layout(c, &L);

    if (ev->type == TIKU_EVENT_POINTER_DOWN && ev->button == 1u) {
        nwg_press_hit = nwg_hit_test(&L, ev->x, ev->y);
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
            } else if (hit == NWG_HIT_SYNC) {
                nwg_start_feed_fetch();
            } else if (hit == NWG_HIT_OPEN || hit == NWG_HIT_HERO) {
                surface_news_widget_launch_news();
                nwg_redraw();
            } else if (hit == NWG_HIT_PREV && nwg_has_feed && nwg_feed &&
                       nwg_feed->item_count > 1) {
                int prev = (nwg_featured > 0) ? nwg_featured - 1
                                              : nwg_feed->item_count - 1;
                nwg_select_featured(prev);
            } else if (hit == NWG_HIT_NEXT && nwg_has_feed && nwg_feed &&
                       nwg_feed->item_count > 1) {
                int next = (nwg_featured + 1) % nwg_feed->item_count;
                nwg_select_featured(next);
            } else if (hit >= NWG_HIT_ROW0 &&
                       hit < NWG_HIT_ROW0 + NWG_HEADLINE_ROWS) {
                int r = hit - NWG_HIT_ROW0;
                if (r < nwg_cache.row_count) {
                    nwg_select_featured(nwg_cache.row_idx[r]);
                }
            } else {
                nwg_redraw();
            }
        } else if (pressed != NWG_HIT_NONE) {
            nwg_redraw();
        }
    }
    return 0;
}

static void nwg_destroy(tiku_window_t *w, void *ctx)
{
    (void)w;
    (void)ctx;
    wmore_drag_cancel(nwg_ws, &nwg_drag, w);
    nwg_press_hit = NWG_HIT_NONE;
    nwg_feed_gen++;
    nwg_cancel_xfer();
    (void)tiku_work_cancel(NWG_WORK_PARSE_KEY);
    (void)tiku_work_cancel(NWG_WORK_IMG_KEY);
    nwg_parse_pending = 0;
    nwg_decode_pending = 0;
    nwg_clear_images();
    free(nwg_feed);
    nwg_feed = NULL;
    nwg_has_feed = 0;
    nwg_cache.valid = 0;
    nwg_win = NULL;
}

/*---------------------------------------------------------------------------*/
/* PUBLIC API                                                                */
/*---------------------------------------------------------------------------*/

tiku_window_t *surface_news_widget_open(tiku_workspace_t *workspace,
                                        tiku_rect_t area, int *dirty,
                                        const char *path)
{
    tiku_rect_t frame;

    nwg_ensure_cfg();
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

    frame = wmore_place(area, NWG_W, NWG_H, 5);
    nwg_win = wmore_open_win(workspace, "News", frame,
                             nwg_paint, nwg_event, nwg_destroy);
    if (!nwg_win) return NULL;
    if (!nwg_has_feed) {
        nwg_start_feed_fetch();
    } else {
        nwg_start_featured_image_if_needed();
        nwg_redraw();
    }
    return nwg_win;
}

void surface_news_widget_tick(int64_t now)
{
    nwg_last_now_us = now;
    if (!nwg_win || !nwg_win->open) return;

    if (nwg_xfer_kind != NWG_XFER_NONE) {
        if (now - nwg_last_poll_us < NWG_POLL_US && now >= nwg_last_poll_us) {
            return;
        }
        nwg_last_poll_us = now;
        nwg_poll_xfer();
        return;
    }

    if (nwg_parse_pending || nwg_decode_pending) return;
    if (now - nwg_last_poll_us < NWG_IDLE_POLL_US && now >= nwg_last_poll_us) {
        return;
    }
    nwg_last_poll_us = now;

    if (nwg_has_feed && nwg_feed && nwg_featured >= 0 &&
        nwg_featured < nwg_feed->item_count &&
        nwg_img_state[nwg_featured] == NWG_IMG_PENDING) {
        nwg_start_featured_image_if_needed();
        return;
    }

    if (nwg_refresh_min > 0u && nwg_next_fetch_us > 0 && now >= nwg_next_fetch_us) {
        nwg_start_feed_fetch();
    }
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
    out->item_count = (nwg_has_feed && nwg_feed) ? (uint16_t)nwg_feed->item_count : 0u;
    out->loading = (nwg_xfer_kind != NWG_XFER_NONE ||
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

    nwg_ensure_cfg();
    if (!url || !surface_browser_url_parse(url, &parsed) ||
        (parsed.scheme != SURFACE_BROWSER_SCHEME_HTTP &&
         parsed.scheme != SURFACE_BROWSER_SCHEME_HTTPS) ||
        !surface_browser_url_format(&parsed, norm, sizeof norm)) {
        return 0;
    }
    snprintf(nwg_url, sizeof nwg_url, "%s", norm);
    surface_news_resolve_label(nwg_url, nwg_label, sizeof nwg_label);
    nwg_cfg_save();
    if (nwg_win && nwg_win->open) {
        nwg_has_feed = 0;
        nwg_start_feed_fetch();
    }
    return 1;
}

int surface_news_widget_set_source_index(int idx)
{
    surface_news_feed_entry_t feeds[SURFACE_NEWS_FEEDS_MAX];
    int n = surface_news_load_feeds(feeds, SURFACE_NEWS_FEEDS_MAX);

    if (idx < 0 || idx >= n) return 0;
    nwg_ensure_cfg();
    snprintf(nwg_url, sizeof nwg_url, "%s", feeds[idx].url);
    snprintf(nwg_label, sizeof nwg_label, "%s", feeds[idx].label);
    nwg_cfg_save();
    if (nwg_win && nwg_win->open) {
        nwg_has_feed = 0;
        nwg_start_feed_fetch();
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

void surface_news_widget_reload(void)
{
    nwg_ensure_cfg();
    if (nwg_win && nwg_win->open) {
        nwg_start_feed_fetch();
    }
}

void surface_news_widget_launch_news(void)
{
    const char *title = NULL;

    nwg_ensure_cfg();
    if (nwg_has_feed && nwg_feed && nwg_featured >= 0 &&
        nwg_featured < nwg_feed->item_count) {
        title = nwg_feed->items[nwg_featured].title;
    }
    surface_news_open_story(nwg_url, title);
    if (!tiku_trk_builtin_shell_embed_raise(surface_news_app.id)) {
        (void)tiku_trk_builtin_shell_launch("news");
    }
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
