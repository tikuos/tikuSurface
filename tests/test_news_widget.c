/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_news_widget.c - News widget tests
 *
 * Checks how the headline window processes feed and image results on the host.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "news.h"
#include "rss_feed.h"
#include "tiku_dl.h"
#include "tiku_font.h"
#include "tiku_gfx.h"
#include "tiku_image.h"
#include "tiku_trk_builtin.h"
#include "tiku_ui.h"
#include "tiku_window.h"
#include "tiku_work.h"
#include "widgets_news.h"
#include "widgets_util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

static int g_checks;
static int g_fails;

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

#define CHECK(cond) do {                                                 \
    g_checks++;                                                          \
    if (!(cond)) {                                                       \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
        g_fails++;                                                       \
    }                                                                    \
} while (0)

/*---------------------------------------------------------------------------*/
/* PLATFORM STUBS                                                            */
/*---------------------------------------------------------------------------*/

static int g_damage_calls;
static int g_embed_raise_calls;
static int g_launch_calls;
static int g_frame_calls;
static int g_http_busy;
static char g_last_launch[64];
static char g_store_buf[512];
static size_t g_store_len;
static const char *g_sources_added = "";   /* TikuNews' own sources, as stored */

void tiku_trk_builtin_damage(tiku_window_t *w, tiku_rect_t r)
{
    (void)w; (void)r;
    g_damage_calls++;
}

int tiku_trk_builtin_shell_window_frame(uint32_t id, tiku_rect_t frame)
{
    (void)id; (void)frame;
    g_frame_calls++;
    return 1;
}

int surface_sync_app_http_busy(void)
{
    return g_http_busy;
}

int tiku_trk_builtin_shell_embed_raise(const char *descriptor_id)
{
    (void)descriptor_id;
    g_embed_raise_calls++;
    return 0;
}

int tiku_trk_builtin_shell_launch(const char *id)
{
    g_launch_calls++;
    snprintf(g_last_launch, sizeof g_last_launch, "%s", id ? id : "");
    return 1;
}

void surface_tz_format_hm(uint32_t epoch_utc, char *out, size_t cap)
{
    (void)epoch_utc;
    if (out && cap > 0u) snprintf(out, cap, "10:32");
}

int tiku_app_text_focus(const tiku_app_services_t *services, uint32_t id,
                        int active)
{
    (void)services; (void)id; (void)active;
    return 0;
}

void tiku_dl_miss(tiku_dl_t *dl) { (void)dl; }

const tiku_font_t *tiku_font_styled(const tiku_font_t *f, unsigned style)
{
    (void)style;
    return f ? f : tiku_font_bold();
}

int tiku_posix_open(const char *path, int flags, ...)
{
    (void)flags;
    if (path && strcmp(path, "/data/ts/news_feeds") == 0) return 8;
    if (!path || strcmp(path, "/data/ts/news_widget") != 0) return -1;
    return 7;
}

ssize_t tiku_posix_read(int fd, void *buf, size_t n)
{
    size_t take;
    if (fd == 8) {
        take = strlen(g_sources_added) < n ? strlen(g_sources_added) : n;
        memcpy(buf, g_sources_added, take);
        return (ssize_t)take;
    }
    if (fd != 7 || g_store_len == 0u) return 0;
    take = g_store_len < n ? g_store_len : n;
    memcpy(buf, g_store_buf, take);
    return (ssize_t)take;
}

ssize_t tiku_posix_write(int fd, const void *buf, size_t n)
{
    if (fd != 7) return -1;
    if (n >= sizeof g_store_buf) n = sizeof g_store_buf - 1u;
    memcpy(g_store_buf, buf, n);
    g_store_buf[n] = '\0';
    g_store_len = n;
    return (ssize_t)n;
}

int tiku_posix_close(int fd)
{
    return fd == 7 || fd == 8 ? 0 : -1;
}

/*---------------------------------------------------------------------------*/
/* DETERMINISTIC WORKER POOL MOCK                                            */
/*---------------------------------------------------------------------------*/

#define TEST_WORK_MAX 16

typedef struct {
    tiku_work_job_t job;
    int             used;
    int             cancelled;
} work_slot_t;

static work_slot_t g_work[TEST_WORK_MAX];
static int g_parse_jobs;
static int g_img_jobs;

static void work_reset(void)
{
    memset(g_work, 0, sizeof g_work);
    g_parse_jobs = 0;
    g_img_jobs = 0;
}

int tiku_work_post(const tiku_work_job_t *job)
{
    if (!job || !job->run) return -1;
    for (int i = 0; i < TEST_WORK_MAX; i++) {
        if (!g_work[i].used) {
            g_work[i].job = *job;
            g_work[i].used = 1;
            g_work[i].cancelled = 0;
            if (strcmp(job->key, "news-w-parse") == 0) g_parse_jobs++;
            if (strcmp(job->key, "news-w-img") == 0) g_img_jobs++;
            return 0;
        }
    }
    return -1;
}

int tiku_work_post_slow(const tiku_work_job_t *job)
{
    return tiku_work_post(job);
}

int tiku_work_cancel(const char *key)
{
    int n = 0;
    if (!key) return 0;
    for (int i = 0; i < TEST_WORK_MAX; i++) {
        if (g_work[i].used && !g_work[i].cancelled &&
            strcmp(g_work[i].job.key, key) == 0) {
            g_work[i].cancelled = 1;
            n++;
        }
    }
    return n;
}

int tiku_work_cancelled(const void *ctx)
{
    for (int i = 0; i < TEST_WORK_MAX; i++) {
        if (g_work[i].used && g_work[i].job.ctx == ctx) {
            return g_work[i].cancelled;
        }
    }
    return 0;
}

static int work_drain(void)
{
    int ran = 0;
    for (int i = 0; i < TEST_WORK_MAX; i++) {
        if (!g_work[i].used) continue;
        tiku_work_job_t j = g_work[i].job;
        int cancelled = g_work[i].cancelled;
        g_work[i].used = 0;
        if (!cancelled) {
            j.run(j.ctx);
            if (j.done) j.done(j.ctx);
        }
        if (j.free) j.free(j.ctx);
        ran++;
    }
    return ran;
}

static int work_finish_stale_one(void)
{
    for (int i = 0; i < TEST_WORK_MAX; i++) {
        if (!g_work[i].used) continue;
        tiku_work_job_t j = g_work[i].job;
        g_work[i].used = 0;
        j.run(j.ctx);
        if (j.done) j.done(j.ctx);
        if (j.free) j.free(j.ctx);
        return 1;
    }
    return 0;
}

/*---------------------------------------------------------------------------*/
/* PNG SYNTHESIZER AND MOCK HTTP STREAM                                      */
/*---------------------------------------------------------------------------*/

static uint8_t *make_test_png(int w, int h, tiku_rgb_t c_top, tiku_rgb_t c_bot,
                              size_t *out_len)
{
    tiku_rgb_t *px = calloc((size_t)w * (size_t)h, sizeof *px);
    char path[] = "/tmp/tiku-nwg-test-XXXXXX";
    int fd;
    FILE *f;
    uint8_t *buf = NULL;
    long sz;

    if (!px) return NULL;
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            tiku_rgb_t c = (y < h / 2) ? c_top : c_bot;
            if (y == h / 2 || y == h / 2 - 1) c = 0xF8FAFCu;
            if (x < 6 || x >= w - 6) c = tiku_rgb_mix(c, 0x0F172Au, 64u);
            px[(size_t)y * (size_t)w + (size_t)x] = c;
        }
    }
    fd = mkstemp(path);
    if (fd < 0) { free(px); return NULL; }
    if (tiku_png_write(path, px, w, h, 0) != 0) {
        free(px);
        remove(path);
        return NULL;
    }
    free(px);
    f = fopen(path, "rb");
    if (f) {
        fseek(f, 0, SEEK_END);
        sz = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (sz > 0) {
            buf = malloc((size_t)sz);
            if (buf && fread(buf, 1u, (size_t)sz, f) == (size_t)sz) {
                *out_len = (size_t)sz;
            } else {
                free(buf);
                buf = NULL;
            }
        }
        fclose(f);
    }
    remove(path);
    return buf;
}

typedef struct {
    const char    *feed_a;
    const char    *feed_b;
    uint8_t       *img_a;
    size_t         img_a_len;
    uint8_t       *img_b;
    size_t         img_b_len;
    uint32_t       next_id;
    uint32_t       active_id;
    const uint8_t *src;
    size_t         src_len;
    size_t         src_off;
    char           last_url[320];
    int            feed_fetches;
    int            img_fetches;
} mock_http_t;

static uint32_t mh_start(void *ctx, const char *url)
{
    mock_http_t *m = ctx;
    m->active_id = ++m->next_id;
    snprintf(m->last_url, sizeof m->last_url, "%s", url);
    m->src_off = 0u;
    if (strstr(url, "photo_gone.png") != NULL) {
        m->img_fetches++;
        m->src = (const uint8_t *)"not a photo";
        m->src_len = 11u;
    } else if (strstr(url, "photo_b.png") != NULL) {
        m->img_fetches++;
        m->src = m->img_b;
        m->src_len = m->img_b_len;
    } else if (strstr(url, "photo") != NULL) {
        m->img_fetches++;
        m->src = m->img_a;
        m->src_len = m->img_a_len;
    } else if (strstr(url, "category=6511") != NULL || strstr(url, "bbci") != NULL) {
        m->feed_fetches++;
        m->src = (const uint8_t *)m->feed_b;
        m->src_len = strlen(m->feed_b);
    } else {
        m->feed_fetches++;
        m->src = (const uint8_t *)m->feed_a;
        m->src_len = strlen(m->feed_a);
    }
    return m->active_id;
}

static void mh_poll(void *ctx, uint32_t req_id, tiku_app_http_status_t *out)
{
    mock_http_t *m = ctx;
    memset(out, 0, sizeof *out);
    out->req_id = req_id;
    if (req_id != m->active_id) {
        out->state = TIKU_APP_HTTP_IDLE;
        return;
    }
    out->status_code = 200u;
    out->is_tls = 1u;
    snprintf(out->final_url, sizeof out->final_url, "%.255s", m->last_url);
    out->body_len = (uint32_t)m->src_len;
    out->avail_bytes = (uint32_t)(m->src_len - m->src_off);
    out->state = (m->src_off >= m->src_len)
                     ? TIKU_APP_HTTP_DONE : TIKU_APP_HTTP_READING;
}

static size_t mh_read(void *ctx, uint32_t req_id, void *buf, size_t cap)
{
    mock_http_t *m = ctx;
    size_t rem, take;
    if (req_id != m->active_id || !m->src) return 0u;
    rem = m->src_len - m->src_off;
    if (rem == 0u) return 0u;
    take = rem < cap ? rem : cap;
    if (take > 1024u) take = 1024u;
    memcpy(buf, m->src + m->src_off, take);
    m->src_off += take;
    return take;
}

static void mh_cancel(void *ctx, uint32_t req_id)
{
    mock_http_t *m = ctx;
    if (req_id == m->active_id) m->active_id = 0u;
}

static uint32_t region_hash(const tiku_surface_t *s, int x0, int y0, int w, int h)
{
    uint32_t hash = 2166136261u;
    for (int y = y0; y < y0 + h && y < s->h; y++) {
        for (int x = x0; x < x0 + w && x < s->w; x++) {
            hash = (hash ^ (uint32_t)tiku_peek(s, x, y)) * 16777619u;
        }
    }
    return hash;
}

/**
 * @brief Whether a pixel row of the card from @p y0 up to @p y1 holds
 *        @p run equal pixels in sequence that differ from @p paper.
 */
static int has_run(const tiku_surface_t *s, tiku_rect_t c, int y0, int y1,
                   int run, tiku_rgb_t paper)
{
    for (int y = y0; y < y1; y++) {
        int n = 0;

        for (int x = c.x + 8; x < c.x + c.w - 8; x++) {
            tiku_rgb_t px = tiku_peek(s, x, y);

            if (px != paper && n > 0 && px == tiku_peek(s, x - 1, y)) n++;
            else n = (px != paper) ? 1 : 0;
            if (n >= run) return 1;
        }
    }
    return 0;
}

/** @brief Height of the lead story: from the masthead rule to the next rule. */
static int lead_height(const tiku_surface_t *s, tiku_rect_t c, tiku_rgb_t paper)
{
    int top = c.y + 40;

    for (int y = top + 8; y < c.y + c.h - 8; y++) {
        if (has_run(s, c, y, y + 1, 300, paper)) return y - top;
    }
    return -1;
}

/** @brief Number of headline rows: accent marks of @p mark down the card. */
static int count_marks(const tiku_surface_t *s, tiku_rect_t c, tiku_rgb_t mark)
{
    int marks = 0, n = 0;

    for (int y = c.y + 42; y < c.y + c.h - 6; y++) {
        n = (tiku_peek(s, c.x + 19, y) == mark) ? n + 1 : 0;
        if (n == 8) marks++;
    }
    return marks;
}

/** @brief Number of pixels of the lead story's first @p h rows that are not @p paper. */
static int lead_ink(const tiku_surface_t *s, tiku_rect_t c, int h, tiku_rgb_t paper)
{
    int ink = 0;

    for (int y = c.y + 42; y < c.y + 40 + h; y++) {
        for (int x = c.x + 8; x < c.x + c.w - 8; x++) {
            if (tiku_peek(s, x, y) != paper) ink++;
        }
    }
    return ink;
}

static void click_in(tiku_window_t *win, int lx, int ly)
{
    tiku_rect_t c = tiku_window_content(win);
    tiku_event_t ev;
    memset(&ev, 0, sizeof ev);
    ev.type = TIKU_EVENT_POINTER_DOWN;
    ev.button = 1;
    ev.x = c.x + lx;
    ev.y = c.y + ly;
    (void)tiku_window_send(win, &ev);
    ev.type = TIKU_EVENT_POINTER_UP;
    (void)tiku_window_send(win, &ev);
}

/** @brief A button press or release at content point (@p lx, @p ly). */
static void pointer(tiku_window_t *win, int type, int lx, int ly)
{
    tiku_rect_t c = tiku_window_content(win);
    tiku_event_t ev;

    memset(&ev, 0, sizeof ev);
    ev.type = type;
    ev.button = 1;
    ev.x = c.x + lx;
    ev.y = c.y + ly;
    (void)tiku_window_send(win, &ev);
}

/**
 * @brief The last column of the source button on its middle row.
 *
 * The button starts 18 columns into the content; @p name_w is the room
 * its name takes and @p place the text of its place in the list, or "".
 */
static int source_button_end(tiku_rect_t c, int name_w, const char *place)
{
    int w = name_w + 8 + 6 + 11 + 8;

    if (place[0] != '\0') {
        w += 6 + tiku_text_width(wmore_small_font(), place);
    }
    return c.x + 18 + w - 1;
}

/**
 * @brief Nonzero when the source button shows @p place after a name
 *        @p name_w wide: the marks of the text, column by column.
 */
static int source_place_is(const tiku_surface_t *s, tiku_rect_t c, int name_w,
                           const char *place)
{
    const tiku_font_t *sf = wmore_small_font();
    int w = tiku_text_width(sf, place);
    int x0 = c.x + 18 + 8 + name_w + 6;
    int y0 = c.y + 12 + (22 - sf->height) / 2;
    tiku_rgb_t ground = tiku_peek(s, c.x + 20, c.y + 15);
    tiku_rgb_t *px = calloc((size_t)s->w * (size_t)s->h, sizeof *px);
    tiku_surface_t ref = { .px = px, .w = s->w, .h = s->h,
                           .clip = { 0, 0, s->w, s->h }, .scale = 1 };
    int same = px != NULL && w > 0;

    if (px == NULL) return 0;
    wmore_text(&ref, sf, x0, y0, place, 0xffffffu);
    for (int y = y0; y < y0 + sf->height && same; y++) {
        for (int x = x0; x < x0 + w; x++) {
            if ((tiku_peek(&ref, x, y) != 0u) != (tiku_peek(s, x, y) != ground)) {
                same = 0;
                break;
            }
        }
    }
    free(px);
    return same;
}

static void pump(int64_t *now, int steps)
{
    for (int i = 0; i < steps; i++) {
        *now += 50000;
        (void)work_drain();
        surface_news_widget_tick(*now);
    }
    (void)work_drain();
}

/* Mock host for verifying TikuNews deep-link story selection. */
typedef struct {
    int redraws;
} news_app_host_t;

static uint32_t nah_open(void *ctx, const char *title, int w, int h,
                         void (*paint)(void *, uint32_t, tiku_surface_t *),
                         void *app)
{
    (void)ctx; (void)title; (void)w; (void)h; (void)paint; (void)app;
    return 1u;
}

static void nah_redraw(void *ctx, uint32_t id)
{
    news_app_host_t *h = ctx;
    (void)id;
    h->redraws++;
}

/*---------------------------------------------------------------------------*/
/* TEST CASES                                                                */
/*---------------------------------------------------------------------------*/

int main(int argc, char **argv)
{
    static const char feed_cna[] =
        "<?xml version=\"1.0\"?><rss version=\"2.0\" "
        "xmlns:media=\"http://search.yahoo.com/mrss/\"><channel>"
        "<title>CNA Singapore</title>"
        "<item><title>Solar Walkway Opens Along Marina Bay Waterfront Promenade</title>"
        "  <pubDate>Thu, 17 Dec 2026 18:10:00 GMT</pubDate>"
        "  <description>Bifacial canopy generates 1.4 GWh annually for coastal lighting.</description>"
        "  <media:thumbnail url=\"https://cdn.example.sg/photo_a.png\"/>"
        "</item>"
        "<item><title>Autonomous Ferry Trials Begin Between Marina South and Sentosa</title>"
        "  <pubDate>Thu, 17 Dec 2026 17:40:00 GMT</pubDate>"
        "  <description>Electric commuter ferries navigate harbour traffic with lidar.</description>"
        "  <media:thumbnail url=\"https://cdn.example.sg/photo_b.png\"/>"
        "</item>"
        "<item><title>Changi Terminal 5 Underground Automated Transit Reaches Milestone</title>"
        "  <pubDate>Thu, 17 Dec 2026 16:30:00 GMT</pubDate>"
        "  <description>Tunnelling completes ahead of schedule.</description>"
        "</item>"
        "<item><title>Singapore Expands Grid-Scale Battery Storage on Jurong Island</title>"
        "  <pubDate>Thu, 17 Dec 2026 15:15:00 GMT</pubDate>"
        "  <description>Adds 200 MWh of rapid frequency reserve.</description>"
        "</item>"
        "<item><title>Local Universities Launch Open Silicon RISC-V Research Hub</title>"
        "  <pubDate>Thu, 17 Dec 2026 14:00:00 GMT</pubDate>"
        "  <description>Shared tape-out program for embedded AI microcontrollers.</description>"
        "</item>"
        "<item><title>Tuas Desalination Plant Adds Energy-Recovery Membrane Line</title>"
        "  <pubDate>Thu, 17 Dec 2026 13:20:00 GMT</pubDate>"
        "  <description>Reduces specific power draw across coastal treatment trains.</description>"
        "</item>"
        "<item><title>MRT Thomson-East Coast Line Expands Off-Peak Train Frequency</title>"
        "  <pubDate>Thu, 17 Dec 2026 12:45:00 GMT</pubDate>"
        "  <description>Shorter waits across eastern residential interchanges.</description>"
        "</item>"
        "<item><title>National Library Opens Restored Heritage Map Reading Room</title>"
        "  <pubDate>Thu, 17 Dec 2026 12:00:00 GMT</pubDate>"
        "  <description>Digitised maritime charts now accessible to the public.</description>"
        "</item>"
        "<item><title>Port of Singapore Tests Autonomous Harbour Tug Coordination</title>"
        "  <pubDate>Thu, 17 Dec 2026 11:30:00 GMT</pubDate>"
        "  <description>Multi-vessel berthing trials cut idle fuel burn.</description>"
        "</item>"
        "</channel></rss>";

    static const char feed_cna_updated[] =
        "<?xml version=\"1.0\"?><rss version=\"2.0\" "
        "xmlns:media=\"http://search.yahoo.com/mrss/\"><channel>"
        "<title>CNA Singapore</title>"
        "<item><title>Breaking: Tuas Mega Port Opens Automated Phase 2 Container Berth</title>"
        "  <pubDate>Thu, 17 Dec 2026 19:30:00 GMT</pubDate>"
        "  <description>Driverless prime movers handle first ultra-large vessel.</description>"
        "  <media:thumbnail url=\"https://cdn.example.sg/photo_b.png\"/>"
        "</item>"
        "<item><title>Solar Walkway Opens Along Marina Bay Waterfront Promenade</title>"
        "  <pubDate>Thu, 17 Dec 2026 18:10:00 GMT</pubDate>"
        "  <description>Bifacial canopy generates 1.4 GWh annually for coastal lighting.</description>"
        "  <media:thumbnail url=\"https://cdn.example.sg/photo_a.png\"/>"
        "</item>"
        "<item><title>Autonomous Ferry Trials Begin Between Marina South and Sentosa</title>"
        "  <pubDate>Thu, 17 Dec 2026 17:40:00 GMT</pubDate>"
        "  <description>Electric commuter ferries navigate harbour traffic with lidar.</description>"
        "</item>"
        "<item><title>Changi Terminal 5 Underground Automated Transit Reaches Milestone</title>"
        "  <pubDate>Thu, 17 Dec 2026 16:30:00 GMT</pubDate>"
        "  <description>Tunnelling completes ahead of schedule.</description>"
        "</item>"
        "</channel></rss>";

    static const char feed_asia[] =
        "<?xml version=\"1.0\"?><rss version=\"2.0\" "
        "xmlns:media=\"http://search.yahoo.com/mrss/\"><channel>"
        "<title>CNA Asia</title>"
        "<item><title>Regional Clean Energy Grid Link Connects ASEAN Partners</title>"
        "  <pubDate>Thu, 17 Dec 2026 19:00:00 GMT</pubDate>"
        "  <description>Subsea interconnect boosts regional renewable power sharing.</description>"
        "  <media:thumbnail url=\"https://cdn.example.sg/photo_b.png\"/>"
        "</item>"
        "<item><title>Tokyo Unveils Next-Generation High-Speed Commuter Trains</title>"
        "  <pubDate>Thu, 17 Dec 2026 18:00:00 GMT</pubDate>"
        "  <description>Regenerative braking cuts peak energy draw by 20 percent.</description>"
        "</item>"
        "</channel></rss>";

    /* Stories without a photo whose description is a lone link. */
    static const char feed_links[] =
        "<?xml version=\"1.0\"?><rss version=\"2.0\"><channel>"
        "<title>Links</title>"
        "<item><title>Show: A pocket weather station that runs a year on one coin cell</title>"
        "  <pubDate>Thu, 17 Dec 2026 18:10:00 GMT</pubDate>"
        "  <description><![CDATA[<a href=\"https://example.org/item?id=1\">Comments</a>]]></description>"
        "</item>"
        "<item><title>Notes on writing a small file store for a board with very little memory</title>"
        "  <pubDate>Thu, 17 Dec 2026 17:40:00 GMT</pubDate>"
        "  <description><![CDATA[<a href=\"https://example.org/item?id=2\">Comments</a>]]></description>"
        "</item>"
        "<item><title>The tide tables of 1911</title>"
        "  <pubDate>Thu, 17 Dec 2026 16:30:00 GMT</pubDate>"
        "  <description><![CDATA[<a href=\"https://example.org/item?id=3\">Comments</a>]]></description>"
        "</item>"
        "<item><title>A slide rule for the classroom</title>"
        "  <pubDate>Thu, 17 Dec 2026 15:15:00 GMT</pubDate>"
        "  <description><![CDATA[<a href=\"https://example.org/item?id=4\">Comments</a>]]></description>"
        "</item>"
        "<item><title>Why the harbour clock runs slow</title>"
        "  <pubDate>Thu, 17 Dec 2026 14:00:00 GMT</pubDate>"
        "  <description><![CDATA[<a href=\"https://example.org/item?id=5\">Comments</a>]]></description>"
        "</item>"
        "<item><title>Reading old charts</title>"
        "  <pubDate>Thu, 17 Dec 2026 13:00:00 GMT</pubDate>"
        "</item>"
        "</channel></rss>";

    /* The same lead story with no description, and with a summary. */
    static const char feed_bare[] =
        "<?xml version=\"1.0\"?><rss version=\"2.0\"><channel>"
        "<title>Bare</title>"
        "<item><title>Show: A pocket weather station that runs a year on one coin cell</title>"
        "  <pubDate>Thu, 17 Dec 2026 18:10:00 GMT</pubDate>"
        "</item>"
        "<item><title>Notes on writing a small file store</title>"
        "  <pubDate>Thu, 17 Dec 2026 17:40:00 GMT</pubDate>"
        "</item>"
        "</channel></rss>";

    static const char feed_text[] =
        "<?xml version=\"1.0\"?><rss version=\"2.0\"><channel>"
        "<title>Text</title>"
        "<item><title>Show: A pocket weather station that runs a year on one coin cell</title>"
        "  <pubDate>Thu, 17 Dec 2026 18:10:00 GMT</pubDate>"
        "  <description>It reads pressure, humidity and wind from three small "
        "sensors and keeps a week of readings on a coin cell.</description>"
        "</item>"
        "<item><title>Notes on writing a small file store</title>"
        "  <pubDate>Thu, 17 Dec 2026 17:40:00 GMT</pubDate>"
        "</item>"
        "<item><title>The tide tables of 1911</title>"
        "  <pubDate>Thu, 17 Dec 2026 16:30:00 GMT</pubDate>"
        "</item>"
        "<item><title>A slide rule for the classroom</title>"
        "  <pubDate>Thu, 17 Dec 2026 15:15:00 GMT</pubDate>"
        "</item>"
        "<item><title>Why the harbour clock runs slow</title>"
        "  <pubDate>Thu, 17 Dec 2026 14:00:00 GMT</pubDate>"
        "</item>"
        "</channel></rss>";

    /* A lead story whose photo does not decode. */
    static const char feed_gone[] =
        "<?xml version=\"1.0\"?><rss version=\"2.0\" "
        "xmlns:media=\"http://search.yahoo.com/mrss/\"><channel>"
        "<title>Gone</title>"
        "<item><title>Show: A pocket weather station that runs a year on one coin cell</title>"
        "  <pubDate>Thu, 17 Dec 2026 18:10:00 GMT</pubDate>"
        "  <media:thumbnail url=\"https://cdn.example.sg/photo_gone.png\"/>"
        "</item>"
        "<item><title>Notes on writing a small file store</title>"
        "  <pubDate>Thu, 17 Dec 2026 17:40:00 GMT</pubDate>"
        "</item>"
        "</channel></rss>";

    const char *render_dir = NULL;
    tiku_rgb_t *pixels = NULL;
    tiku_surface_t target;
    tiku_surface_t *surf = &target;
    void *ws_storage = NULL;
    tiku_workspace_t *ws = NULL;
    tiku_window_t *win;
    tiku_rect_t screen = { 0, 0, 440, 600 };
    tiku_rect_t area = { 0, 28, 440, 572 };
    tiku_rect_t c;
    int dirty = 0;
    int64_t now = 100000;
    mock_http_t mhttp;
    surface_news_http_ops_t ops = { mh_start, mh_poll, mh_read, mh_cancel };
    surface_news_widget_status_t st;
    uint32_t photo_before, photo_after, photo_second, photo_synced;
    tiku_rgb_t paper, mark;

    if (argc >= 3 && strcmp(argv[1], "--render") == 0) {
        render_dir = argv[2];
    }

    /* The settings a board saved are read back: the address, the refresh
     * time, the size and whether a headline opens TikuNews. */
    if (argc >= 2 && strcmp(argv[1], "--saved") == 0) {
        g_store_len = (size_t)snprintf(g_store_buf, sizeof g_store_buf,
            "url=https://feeds.bbci.co.uk/news/world/rss.xml\n"
            "refresh_min=30\nlarge=1\nopen_news=1\n");
        surface_news_widget_status(&st);
        CHECK(strcmp(st.url, "https://feeds.bbci.co.uk/news/world/rss.xml") == 0);
        CHECK(st.refresh_min == 30u && st.large == 1u);
        CHECK(st.open_news == 1u);
        if (g_fails != 0) {
            fprintf(stderr, "test_news_widget saved: %d/%d checks failed\n",
                    g_fails, g_checks);
            return 1;
        }
        printf("test_news_widget saved: %d/%d checks passed\n",
               g_checks, g_checks);
        return 0;
    }

    memset(&mhttp, 0, sizeof mhttp);
    work_reset();
    mhttp.feed_a = feed_cna;
    mhttp.feed_b = feed_asia;
    mhttp.img_a = make_test_png(320, 180, 0x1D4ED8u, 0x0F766Eu, &mhttp.img_a_len);
    mhttp.img_b = make_test_png(320, 180, 0xB45309u, 0x991B1Bu, &mhttp.img_b_len);
    CHECK(mhttp.img_a != NULL && mhttp.img_b != NULL);

    surface_news_set_http_ops(&ops, &mhttp);

    pixels = calloc((size_t)screen.w * (size_t)screen.h, sizeof *pixels);
    memset(&target, 0, sizeof target);
    target.px = pixels;
    target.w = screen.w;
    target.h = screen.h;
    target.clip = screen;
    target.scale = 1;
    ws_storage = calloc(1u, tiku_workspace_size());
    ws = ws_storage ? tiku_workspace_init(ws_storage, tiku_workspace_size(),
                                          surf, NULL) : NULL;
    CHECK(pixels != NULL && ws != NULL);

    win = surface_news_widget_open(ws, area, &dirty, NULL);
    CHECK(win != NULL && win->open);
    CHECK(win->opaque == 1 && win->auto_hide_tab == 1);
    c = tiku_window_content(win);
    CHECK(c.w == 352 && c.h == 328);

    int loading_damage = g_damage_calls;
    tiku_workspace_draw(ws);
    uint32_t loading_pixels = region_hash(surf, c.x, c.y, c.w, c.h);
    /* Drain feed transfer: XML parsing must be queued onto worker pool. */
    for (int i = 0; i < 12 && g_parse_jobs == 0; i++) {
        now += 50000;
        surface_news_widget_tick(now);
    }
    CHECK(g_parse_jobs == 1);
    CHECK(mhttp.img_fetches == 0);
    surface_news_widget_status(&st);
    CHECK(strstr(st.status, "Parsing") != NULL);
    tiku_workspace_draw(ws);
    CHECK(region_hash(surf, c.x, c.y, c.w, c.h) == loading_pixels);
    CHECK(g_damage_calls == loading_damage);

    /* Complete worker XML parse -> hero story populates & photo fetch begins. */
    CHECK(work_drain() == 1);
    CHECK(g_damage_calls == loading_damage + 1);
    CHECK(mhttp.img_fetches == 1);
    surface_news_widget_status(&st);
    CHECK(st.open == 1 && st.item_count == 9 && st.large == 0u);
    CHECK(strcmp(st.source_label, "CNA Singapore") == 0);
    CHECK(strstr(st.featured_title, "Solar Walkway") != NULL);

    tiku_workspace_draw(ws);
    photo_before = region_hash(surf, c.x + 18, c.y + 52, 136, 90);

    /* While the photo is on its way its box stands in the lead story,
     * which has the height of the photo layout. */
    paper = tiku_peek(surf, c.x + 12, c.y + 46);
    CHECK(has_run(surf, c, c.y + 42, c.y + 74, 64, paper));
    CHECK(lead_height(surf, c, paper) == 114);

    /* Drain photo transfer -> worker decode & cover-crop updates hero photo. */
    pump(&now, 16);
    CHECK(g_img_jobs == 1);
    tiku_workspace_draw(ws);
    photo_after = region_hash(surf, c.x + 18, c.y + 52, 136, 90);
    CHECK(photo_after != photo_before);
    CHECK(has_run(surf, c, c.y + 42, c.y + 74, 64, paper));
    CHECK(lead_height(surf, c, paper) == 114);
    mark = tiku_peek(surf, c.x + 19, c.y + 155 + 26);
    CHECK(count_marks(surf, c, mark) == 3);

    /* An opened widget shows its source's place in the list. */
    CHECK(source_place_is(surf, c, tiku_text_width(tiku_font_bold(),
                                                   "CNA Singapore"), "1/6"));

    /* A tap on a story opens nothing until the setting asks for TikuNews:
     * no program is started or raised, the press draws nothing and asks
     * for no repaint, and no feed is fetched. */
    {
        uint32_t at_rest = region_hash(surf, c.x, c.y, c.w, c.h);
        int damage = g_damage_calls;
        int fetches = mhttp.feed_fetches;

        surface_news_widget_status(&st);
        CHECK(st.open_news == 0u);
        g_launch_calls = g_embed_raise_calls = 0;
        pointer(win, TIKU_EVENT_POINTER_DOWN, 160, 178);
        tiku_workspace_draw(ws);
        CHECK(region_hash(surf, c.x, c.y, c.w, c.h) == at_rest);
        pointer(win, TIKU_EVENT_POINTER_UP, 160, 178);
        click_in(win, 180, 96);
        click_in(win, 60, 96);
        for (int r = 0; r < 3; r++) click_in(win, 160, 155 + r * 54 + 26);
        CHECK(g_launch_calls == 0 && g_embed_raise_calls == 0);
        CHECK(g_damage_calls == damage);
        CHECK(mhttp.feed_fetches == fetches);
        tiku_workspace_draw(ws);
        CHECK(region_hash(surf, c.x, c.y, c.w, c.h) == at_rest);

        /* With the setting on a pressed story is drawn pressed, and the
         * setting is saved. */
        surface_news_widget_set_open_news(1);
        surface_news_widget_status(&st);
        CHECK(st.open_news == 1u);
        CHECK(strstr(g_store_buf, "open_news=1") != NULL);
        pointer(win, TIKU_EVENT_POINTER_DOWN, 160, 178);
        CHECK(g_damage_calls == damage + 1);
        tiku_workspace_draw(ws);
        CHECK(region_hash(surf, c.x, c.y, c.w, c.h) != at_rest);

        /* Turned off under a pressed story, the press is let go. */
        surface_news_widget_set_open_news(0);
        CHECK(strstr(g_store_buf, "open_news=0") != NULL);
        tiku_workspace_draw(ws);
        CHECK(region_hash(surf, c.x, c.y, c.w, c.h) == at_rest);
        pointer(win, TIKU_EVENT_POINTER_UP, 160, 178);
        CHECK(g_launch_calls == 0 && g_embed_raise_calls == 0);
        surface_news_widget_set_open_news(1);
    }

    /* Each of the three headline rows has its accent mark at the left of
     * the card, beside the title and not across the row's top edge. */
    for (int r = 0; r < 3; r++) {
        int top = c.y + 155 + r * 54;
        tiku_rgb_t paper = tiku_peek(surf, c.x + 12, top + 26);

        CHECK(tiku_peek(surf, c.x + 19, top + 26) != paper);
        CHECK(tiku_peek(surf, c.x + 19, top + 1) == paper);
    }

    if (render_dir) {
        char path[256];
        tiku_rgb_t *cpx = calloc((size_t)c.w * (size_t)c.h, sizeof *cpx);
        if (cpx) {
            tiku_surface_t card = {
                .px = cpx, .w = c.w, .h = c.h,
                .clip = { 0, 0, c.w, c.h }, .scale = 1
            };
            win->draw(win, &card, (tiku_rect_t){ 0, 0, c.w, c.h }, NULL);
            snprintf(path, sizeof path, "%s/news_widget_compact_light.png", render_dir);
            (void)tiku_png_write(path, card.px, card.w, card.h, 0);

            /* The source button held down, then let go without a tap. */
            pointer(win, TIKU_EVENT_POINTER_DOWN, 50, 22);
            win->draw(win, &card, (tiku_rect_t){ 0, 0, c.w, c.h }, NULL);
            snprintf(path, sizeof path, "%s/news_widget_source_pressed.png", render_dir);
            (void)tiku_png_write(path, card.px, card.w, card.h, 0);
            {
                tiku_event_t off = { .type = TIKU_EVENT_DEACTIVATED };
                (void)tiku_window_send(win, &off);
            }

            tiku_theme_set(tiku_theme_dark());
            win->draw(win, &card, (tiku_rect_t){ 0, 0, c.w, c.h }, NULL);
            snprintf(path, sizeof path, "%s/news_widget_compact_dark.png", render_dir);
            (void)tiku_png_write(path, card.px, card.w, card.h, 0);

            tiku_theme_set(NULL);
            free(cpx);
        }
    }

    /* Tap the small expand toggle button in the top-right masthead:
     * grows height to fill P4X screen and persists large=1. */
    click_in(win, 324, 22);
    c = tiku_window_content(win);
    CHECK(c.w == 352 && c.h >= 490 && c.h <= 560);
    CHECK(win->frame.y >= area.y && win->frame.y + win->frame.h <= screen.h);
    surface_news_widget_status(&st);
    CHECK(st.large == 1u);
    CHECK(strstr(g_store_buf, "large=1") != NULL);
    CHECK(g_frame_calls >= 1);

    if (render_dir) {
        char path[256];
        tiku_rgb_t *cpx = calloc((size_t)c.w * (size_t)c.h, sizeof *cpx);
        if (cpx) {
            tiku_surface_t card = {
                .px = cpx, .w = c.w, .h = c.h,
                .clip = { 0, 0, c.w, c.h }, .scale = 1
            };
            win->draw(win, &card, (tiku_rect_t){ 0, 0, c.w, c.h }, NULL);
            snprintf(path, sizeof path, "%s/news_widget_large_light.png", render_dir);
            (void)tiku_png_write(path, card.px, card.w, card.h, 0);

            tiku_theme_set(tiku_theme_dark());
            win->draw(win, &card, (tiku_rect_t){ 0, 0, c.w, c.h }, NULL);
            snprintf(path, sizeof path, "%s/news_widget_large_dark.png", render_dir);
            (void)tiku_png_write(path, card.px, card.w, card.h, 0);

            tiku_theme_set(NULL);
            free(cpx);
        }
    }

    /* Tap 6th recent headline row (visible in Large View) -> opens TikuNews. */
    g_launch_calls = 0;
    click_in(win, 160, 160 + 5 * 48 + 20);
    CHECK(g_launch_calls == 1);
    CHECK(strcmp(g_last_launch, "news") == 0);

    /* Periodic auto-refresh arrives with a new breaking top story + new photo:
     * both highlighted story title, photo, and headlines must update. */
    mhttp.feed_a = feed_cna_updated;
    now += 15LL * 60LL * 1000000LL + 1000000LL;
    pump(&now, 24);
    surface_news_widget_status(&st);
    CHECK(strstr(st.featured_title, "Tuas Mega Port") != NULL);
    CHECK(st.item_count == 4);
    tiku_workspace_draw(ws);
    photo_synced = region_hash(surf, c.x + 18, c.y + 52, 136, 90);
    CHECK(photo_synced != photo_after);

    /* Reload when top story photo URL is unchanged -> preserves cached photo
     * without re-downloading it. */
    {
        int imgs_before = mhttp.img_fetches;
        surface_news_widget_reload();
        pump(&now, 16);
        CHECK(mhttp.img_fetches == imgs_before);
    }

    /* TikuNews cross-sync immediately updates widget lead story & headlines. */
    {
        int requests = mhttp.img_fetches;
        surface_rss_feed_t *live = calloc(1u, sizeof *live);
        CHECK(live != NULL);
        if (live) {
            CHECK(surface_rss_parse(feed_cna, strlen(feed_cna), st.url, live) == 1);
            surface_news_widget_on_feed_updated(st.url, live);
            free(live);
        }
        surface_news_widget_status(&st);
        CHECK(strstr(st.featured_title, "Solar Walkway") != NULL);
        CHECK(st.item_count == 9);
        CHECK(mhttp.img_fetches == requests);
        g_http_busy = 1;
        pump(&now, 6);
        CHECK(mhttp.img_fetches == requests);
        g_http_busy = 0;
        pump(&now, 16);
        CHECK(mhttp.img_fetches == requests + 1);
    }

    /* Tap the toggle button again -> shrinks back to Compact (328 px). */
    click_in(win, 324, 22);
    c = tiku_window_content(win);
    CHECK(c.w == 352 && c.h == 328);
    surface_news_widget_status(&st);
    CHECK(st.large == 0u);
    CHECK(strstr(g_store_buf, "large=0") != NULL);

    /* Restore original feed_a for remaining interaction checks. */
    mhttp.feed_a = feed_cna;

    /* Tapping masthead timestamp / old Sync spot must be no-ops. */
    g_launch_calls = 0;
    {
        int fetches_before = mhttp.feed_fetches;
        click_in(win, 290, 22); /* masthead timestamp */
        click_in(win, 250, 22); /* old Sync spot */
        CHECK(mhttp.feed_fetches == fetches_before);
        CHECK(g_launch_calls == 0);
    }

    /* Tap Hero card -> launches TikuNews deep-linked to Solar Walkway. */
    g_launch_calls = 0;
    click_in(win, 180, 96);
    CHECK(g_launch_calls == 1);
    CHECK(strcmp(g_last_launch, "news") == 0);

    /* Tap headline row 0 (Autonomous Ferry) -> launches TikuNews directly
     * without reshuffling the featured top story. */
    g_launch_calls = 0;
    click_in(win, 160, 178);
    CHECK(g_launch_calls == 1);
    CHECK(strcmp(g_last_launch, "news") == 0);
    surface_news_widget_status(&st);
    CHECK(strstr(st.featured_title, "Solar Walkway") != NULL);

    /* Verify TikuNews consumes the queued story deep-link upon start + parse. */
    {
        news_app_host_t nh = { 0 };
        tiku_app_services_t svc;
        void *news_app = NULL;
        memset(&svc, 0, sizeof svc);
        svc.ctx = &nh;
        svc.open_drawn = nah_open;
        svc.redraw = nah_redraw;
        CHECK(surface_news_app.start(&news_app, &svc) == 0);
        for (int i = 0; i < 16; i++) {
            now += 50000;
            (void)work_drain();
            surface_news_app.tick(news_app, now);
        }
        (void)work_drain();
        surface_news_app.stop(news_app);
    }

    /* A feed without photos has no box in its lead story: the headline
     * runs across the card, and under its two lines a fourth row fits. */
    {
        int imgs = mhttp.img_fetches;
        int links_h, bare_h, text_h, bare_ink;

        mhttp.feed_a = feed_links;
        surface_news_widget_reload();
        pump(&now, 16);
        surface_news_widget_status(&st);
        CHECK(st.item_count == 6);
        CHECK(strstr(st.featured_title, "pocket weather") != NULL);
        CHECK(mhttp.img_fetches == imgs);
        tiku_workspace_draw(ws);
        CHECK(!has_run(surf, c, c.y + 42, c.y + 74, 64, paper));
        links_h = lead_height(surf, c, paper);
        CHECK(links_h >= 60 && links_h <= 77);
        CHECK(count_marks(surf, c, mark) == 4);
        /* The headline starts at the left edge of the card, where the
         * photo box stands in the other layout. */
        CHECK(tiku_peek(surf, c.x + 12, c.y + 46) == paper);
        {
            int left = 0;

            for (int y = c.y + 48; y < c.y + 68; y++) {
                for (int x = c.x + 18; x < c.x + 60; x++) {
                    if (tiku_peek(surf, x, y) != paper) left++;
                }
            }
            CHECK(left > 20);
        }

        if (render_dir) {
            char path[256];
            tiku_rgb_t *cpx = calloc((size_t)c.w * (size_t)c.h, sizeof *cpx);
            if (cpx) {
                tiku_surface_t card = {
                    .px = cpx, .w = c.w, .h = c.h,
                    .clip = { 0, 0, c.w, c.h }, .scale = 1
                };
                win->draw(win, &card, (tiku_rect_t){ 0, 0, c.w, c.h }, NULL);
                snprintf(path, sizeof path, "%s/news_widget_links_light.png", render_dir);
                (void)tiku_png_write(path, card.px, card.w, card.h, 0);
                tiku_theme_set(tiku_theme_dark());
                win->draw(win, &card, (tiku_rect_t){ 0, 0, c.w, c.h }, NULL);
                snprintf(path, sizeof path, "%s/news_widget_links_dark.png", render_dir);
                (void)tiku_png_write(path, card.px, card.w, card.h, 0);
                tiku_theme_set(NULL);
                free(cpx);
            }
        }

        /* A press just under the lead story lands on the first row. */
        {
            tiku_rect_t wc = tiku_window_content(win);
            tiku_event_t ev;

            memset(&ev, 0, sizeof ev);
            ev.type = TIKU_EVENT_POINTER_DOWN;
            ev.button = 1;
            ev.x = wc.x + 330;
            ev.y = wc.y + 40 + links_h + 6;
            (void)tiku_window_send(win, &ev);
            tiku_workspace_draw(ws);
            CHECK(tiku_peek(surf, c.x + 330, c.y + 40 + links_h + 6) != paper);
            CHECK(tiku_peek(surf, c.x + 12, c.y + 46) == paper);
            ev.type = TIKU_EVENT_DEACTIVATED;
            (void)tiku_window_send(win, &ev);
            tiku_workspace_draw(ws);
            CHECK(tiku_peek(surf, c.x + 330, c.y + 40 + links_h + 6) == paper);
        }

        /* A tap on the lead and on the fourth row each open a story. */
        g_launch_calls = 0;
        click_in(win, 180, 40 + links_h / 2);
        CHECK(g_launch_calls == 1);
        click_in(win, 160, 40 + links_h + (328 - 10 - 40 - links_h) * 7 / 8);
        CHECK(g_launch_calls == 2);

        /* The label of a lone link is no summary: the lead is as tall as
         * the same story with no description. */
        mhttp.feed_a = feed_bare;
        surface_news_widget_reload();
        pump(&now, 16);
        tiku_workspace_draw(ws);
        bare_h = lead_height(surf, c, paper);
        bare_ink = lead_ink(surf, c, bare_h, paper);
        CHECK(bare_h == links_h);
        CHECK(count_marks(surf, c, mark) == 1);

        /* A summary is drawn under the headline; the lead stays no taller
         * than one with a photo and three rows follow it. */
        mhttp.feed_a = feed_text;
        surface_news_widget_reload();
        pump(&now, 16);
        tiku_workspace_draw(ws);
        text_h = lead_height(surf, c, paper);
        CHECK(!has_run(surf, c, c.y + 42, c.y + 74, 64, paper));
        CHECK(text_h >= bare_h + 2 * 12 && text_h <= 114);
        CHECK(lead_ink(surf, c, text_h, paper) > 2 * bare_ink);
        CHECK(count_marks(surf, c, mark) == 3);
        CHECK(mhttp.img_fetches == imgs);

        if (render_dir) {
            char path[256];
            tiku_rgb_t *cpx = calloc((size_t)c.w * (size_t)c.h, sizeof *cpx);
            if (cpx) {
                tiku_surface_t card = {
                    .px = cpx, .w = c.w, .h = c.h,
                    .clip = { 0, 0, c.w, c.h }, .scale = 1
                };
                win->draw(win, &card, (tiku_rect_t){ 0, 0, c.w, c.h }, NULL);
                snprintf(path, sizeof path, "%s/news_widget_text_light.png", render_dir);
                (void)tiku_png_write(path, card.px, card.w, card.h, 0);
                free(cpx);
            }
        }

        /* A photo that does not decode leaves no box behind: the box
         * stands while the photo is fetched and goes when it fails. */
        mhttp.feed_a = feed_gone;
        surface_news_widget_reload();
        for (int i = 0; i < 12 && mhttp.img_fetches == imgs; i++) {
            now += 50000;
            (void)work_drain();
            surface_news_widget_tick(now);
        }
        CHECK(mhttp.img_fetches == imgs + 1);
        tiku_workspace_draw(ws);
        CHECK(has_run(surf, c, c.y + 42, c.y + 74, 64, paper));
        pump(&now, 16);
        tiku_workspace_draw(ws);
        CHECK(!has_run(surf, c, c.y + 42, c.y + 74, 64, paper));
        CHECK(lead_height(surf, c, paper) == bare_h);
        CHECK(mhttp.img_fetches == imgs + 1);

        /* The photo layout returns with a feed that has photos. */
        mhttp.feed_a = feed_cna;
        surface_news_widget_reload();
        pump(&now, 24);
        tiku_workspace_draw(ws);
        CHECK(has_run(surf, c, c.y + 42, c.y + 74, 64, paper));
        CHECK(lead_height(surf, c, paper) == 114);
        CHECK(count_marks(surf, c, mark) == 3);
    }

    /* The source button is a framed button that holds the source's name,
     * its place in the list of six and the two arrows: it ends where
     * those end, and the card's paper follows. */
    {
        int mid = c.y + 23;
        int end = source_button_end(c, tiku_text_width(tiku_font_bold(),
                                                       "CNA Singapore"), "1/6");
        tiku_rgb_t ground, select;
        int damage;

        tiku_workspace_draw(ws);
        paper = tiku_peek(surf, c.x + 12, c.y + 46);
        ground = tiku_peek(surf, c.x + 20, c.y + 15);
        CHECK(ground != paper);
        CHECK(tiku_peek(surf, c.x + 18, mid) != paper &&
              tiku_peek(surf, c.x + 18, mid) != ground);
        CHECK(tiku_peek(surf, end, mid) == tiku_peek(surf, c.x + 18, mid));
        CHECK(tiku_peek(surf, end + 1, mid) == paper);
        CHECK(tiku_peek(surf, c.x + 17, mid) == paper);
        CHECK(source_place_is(surf, c, tiku_text_width(tiku_font_bold(),
                                                       "CNA Singapore"), "1/6"));
        CHECK(!source_place_is(surf, c, tiku_text_width(tiku_font_bold(),
                                                        "CNA Singapore"), "2/6"));
        /* The arrows: the upper one's shaft and its head's back, the
         * lower one's shaft, and the button's ground between them. */
        CHECK(tiku_peek(surf, end - 8 - 6, c.y + 18 + 2) != ground);
        CHECK(tiku_peek(surf, end - 8 - 2, c.y + 18) != ground);
        CHECK(tiku_peek(surf, end - 8 - 6, c.y + 18 + 7) != ground);
        CHECK(tiku_peek(surf, end - 8 - 6, c.y + 18 + 4) == ground);

        /* Held down, the button is in the selection colour. */
        damage = g_damage_calls;
        pointer(win, TIKU_EVENT_POINTER_DOWN, 50, 22);
        CHECK(g_damage_calls == damage + 1);
        tiku_workspace_draw(ws);
        select = tiku_peek(surf, c.x + 20, c.y + 15);
        CHECK(select != ground && select != paper);
        CHECK(select == wmore_color(TIKU_C_SELECT));

        /* Released, it steps to CNA Asia, the second of six, and stays in
         * the selection colour for 200 ms from the paint that shows it. */
        pointer(win, TIKU_EVENT_POINTER_UP, 50, 22);
        surface_news_widget_status(&st);
        CHECK(strcmp(st.source_label, "CNA Asia") == 0);
        now += 150000;
        surface_news_widget_tick(now);
        tiku_workspace_draw(ws);
        CHECK(tiku_peek(surf, c.x + 20, c.y + 15) == select);
        end = source_button_end(c, tiku_text_width(tiku_font_bold(),
                                                   "CNA Asia"), "2/6");
        CHECK(tiku_peek(surf, end, mid) != paper);
        CHECK(tiku_peek(surf, end + 1, mid) == paper);
        now += 150000;
        surface_news_widget_tick(now);
        tiku_workspace_draw(ws);
        CHECK(tiku_peek(surf, c.x + 20, c.y + 15) == select);
        damage = g_damage_calls;
        now += 60000;
        surface_news_widget_tick(now);
        CHECK(g_damage_calls > damage);
        tiku_workspace_draw(ws);
        CHECK(tiku_peek(surf, c.x + 20, c.y + 15) == ground);
        CHECK(source_place_is(surf, c, tiku_text_width(tiku_font_bold(),
                                                       "CNA Asia"), "2/6"));
    }

    /* The step from CNA Singapore to CNA Asia fetches feed_b. */
    pump(&now, 16);
    surface_news_widget_status(&st);
    CHECK(strcmp(st.source_label, "CNA Asia") == 0);
    CHECK(st.item_count == 2);
    CHECK(strstr(st.featured_title, "Regional Clean Energy") != NULL);
    CHECK(strstr(g_store_buf, "category=6511") != NULL);
    tiku_workspace_draw(ws);
    photo_second = region_hash(surf, c.x + 18, c.y + 52, 136, 90);
    CHECK(photo_second != photo_after);

    /* Configure refresh interval and verify persistence. */
    CHECK(surface_news_widget_set_refresh_min(30) == 1);
    CHECK(surface_news_widget_set_refresh_min(7) == 0);
    surface_news_widget_status(&st);
    CHECK(st.refresh_min == 30u);
    CHECK(strstr(g_store_buf, "refresh_min=30") != NULL);

    /* The size button is in the selection colour for its tap too. */
    {
        tiku_rgb_t ground;
        int damage;

        tiku_workspace_draw(ws);
        ground = tiku_peek(surf, c.x + 317, c.y + 22);
        click_in(win, 324, 22);
        c = tiku_window_content(win);
        tiku_workspace_draw(ws);
        CHECK(tiku_peek(surf, c.x + 317, c.y + 22) == wmore_color(TIKU_C_SELECT));
        now += 150000;
        surface_news_widget_tick(now);
        tiku_workspace_draw(ws);
        CHECK(tiku_peek(surf, c.x + 317, c.y + 22) == wmore_color(TIKU_C_SELECT));
        damage = g_damage_calls;
        now += 60000;
        surface_news_widget_tick(now);
        CHECK(g_damage_calls > damage);
        tiku_workspace_draw(ws);
        CHECK(tiku_peek(surf, c.x + 317, c.y + 22) == ground);
        click_in(win, 324, 22);
        c = tiku_window_content(win);
        now += 300000;
        surface_news_widget_tick(now);
    }

    /* The last source of the list steps to the first one. */
    CHECK(surface_news_widget_set_source_index(5) == 1);
    tiku_workspace_draw(ws);
    surface_news_widget_status(&st);
    CHECK(source_place_is(surf, c, tiku_text_width(tiku_font_bold(),
                                                   st.source_label), "6/6"));
    click_in(win, 50, 22);
    surface_news_widget_status(&st);
    CHECK(strcmp(st.source_label, "CNA Singapore") == 0);
    now += 300000;
    surface_news_widget_tick(now);

    /* A source added in TikuNews is counted once TikuNews hands over a
     * feed, whichever source the feed is of. */
    {
        static surface_rss_feed_t other;
        int name_w = tiku_text_width(tiku_font_bold(), "CNA Singapore");

        g_sources_added = "Example\thttps://example.org/feed.xml\n";
        tiku_workspace_draw(ws);
        CHECK(source_place_is(surf, c, name_w, "1/6"));
        other.item_count = 1;
        surface_news_widget_on_feed_updated("https://example.net/other.xml",
                                            &other);
        tiku_workspace_draw(ws);
        CHECK(source_place_is(surf, c, name_w, "1/7"));
        CHECK(surface_news_widget_set_source_index(6) == 1);
        surface_news_widget_status(&st);
        CHECK(strcmp(st.source_label, "Example") == 0);
        tiku_workspace_draw(ws);
        CHECK(source_place_is(surf, c, tiku_text_width(tiku_font_bold(),
                                                       "Example"), "7/7"));
        click_in(win, 50, 22);
        surface_news_widget_status(&st);
        CHECK(strcmp(st.source_label, "CNA Singapore") == 0);
        g_sources_added = "";
        now += 300000;
        surface_news_widget_tick(now);
    }

    /* An address that is not in the list has no place beside its name. */
    CHECK(surface_news_widget_set_url("https://example.org/feed.xml") == 1);
    surface_news_widget_status(&st);
    {
        int end = source_button_end(c, tiku_text_width(tiku_font_bold(),
                                                       st.source_label), "");

        tiku_workspace_draw(ws);
        paper = tiku_peek(surf, c.x + 12, c.y + 46);
        CHECK(tiku_peek(surf, end, c.y + 23) != paper);
        CHECK(tiku_peek(surf, end + 1, c.y + 23) == paper);
    }

    /* With the setting off again a story's tap opens nothing. */
    surface_news_widget_set_open_news(0);
    g_launch_calls = g_embed_raise_calls = 0;
    click_in(win, 180, 96);
    click_in(win, 160, 178);
    CHECK(g_launch_calls == 0 && g_embed_raise_calls == 0);
    CHECK(strstr(g_store_buf, "open_news=0") != NULL);

    /* Close while a reload worker job is queued; stale job completion must not crash. */
    surface_news_widget_reload();
    for (int i = 0; i < 10; i++) {
        now += 50000;
        surface_news_widget_tick(now);
    }
    surface_news_widget_close();
    surface_news_widget_status(&st);
    CHECK(st.open == 0);
    (void)work_finish_stale_one();
    (void)work_drain();

    surface_news_set_http_ops(NULL, NULL);
    free(ws_storage);
    free(pixels);
    free(mhttp.img_a);
    free(mhttp.img_b);

    if (g_fails != 0) {
        fprintf(stderr, "test_news_widget: %d/%d checks failed\n", g_fails, g_checks);
        return 1;
    }
    printf("test_news_widget: %d/%d checks passed\n", g_checks, g_checks);
    return 0;
}
