/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_news.c - News reader tests
 *
 * Exercises RSS and Atom parsing, source menus and worker results in the
 * article and feed panes.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "news.h"
#include "rss_feed.h"
#include "tiku_font.h"
#include "tiku_gfx.h"
#include "tiku_image.h"
#include "tiku_msg.h"
#include "tiku_remote.h"
#include "tiku_ui.h"
#include "tiku_work.h"
#include "ui_vfs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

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

static int g_text_focus_state;
static int g_text_focus_calls;

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

int tiku_app_text_focus(const tiku_app_services_t *services, uint32_t id,
                        int active)
{
    (void)services; (void)id;
    g_text_focus_state = active;
    g_text_focus_calls++;
    return 0;
}

void tiku_dl_miss(tiku_dl_t *dl) { (void)dl; }

const tiku_font_t *tiku_font_styled(const tiku_font_t *f, unsigned style)
{
    (void)style;
    return f ? f : tiku_font_bold();
}

/*---------------------------------------------------------------------------*/
/* DETERMINISTIC WORKER POOL MOCK FOR ASYNC PARSE AND PHOTO DECODE TESTS     */
/*---------------------------------------------------------------------------*/

#define TEST_WORK_MAX 16

typedef struct {
    tiku_work_job_t job;
    int             used;
    int             cancelled;
} test_work_slot_t;

static test_work_slot_t g_work[TEST_WORK_MAX];
static int g_work_posted;
static int g_work_parse_posted;
static int g_work_img_posted;
static int g_work_cancelled_total;

static void test_work_reset(void)
{
    memset(g_work, 0, sizeof g_work);
    g_work_posted = 0;
    g_work_parse_posted = 0;
    g_work_img_posted = 0;
    g_work_cancelled_total = 0;
}

int tiku_work_post(const tiku_work_job_t *job)
{
    if (!job || !job->run) return -1;
    for (int i = 0; i < TEST_WORK_MAX; i++) {
        if (!g_work[i].used) {
            g_work[i].job = *job;
            g_work[i].used = 1;
            g_work[i].cancelled = 0;
            g_work_posted++;
            if (strcmp(job->key, "news-parse") == 0) g_work_parse_posted++;
            if (strcmp(job->key, "news-img") == 0) g_work_img_posted++;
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
            g_work_cancelled_total++;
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

/** @brief Run and collect all currently queued worker jobs (simulating CPU1). */
static int test_work_drain(void)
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

/** @brief Run the first queued job's run() and done() even if later cancelled. */
static int test_work_finish_stale_one(void)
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
/* SYNTHETIC PNG GENERATOR FOR IN-MEMORY IMAGE DECODE TESTS                  */
/*---------------------------------------------------------------------------*/

static uint8_t *make_test_png(int w, int h, uint32_t c1, uint32_t c2,
                              size_t *out_len)
{
    uint32_t *px = malloc((size_t)w * (size_t)h * sizeof *px);
    char path[] = "/tmp/tikunews_test_XXXXXX";
    int fd;
    FILE *f;
    long sz;
    uint8_t *buf;

    if (!px) return NULL;
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            int horizon = (h * 55) / 100;
            uint32_t col = (y < horizon) ? c1 : c2;
            if (y >= horizon - 3 && y <= horizon + 3) col = 0xF8FAFCu;
            px[y * w + x] = 0xFF000000u | col;
        }
    }
    fd = mkstemp(path);
    if (fd < 0) { free(px); return NULL; }
    close(fd);
    if (tiku_png_write(path, px, w, h, 0) != 0) {
        unlink(path);
        free(px);
        return NULL;
    }
    free(px);
    f = fopen(path, "rb");
    unlink(path);
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    buf = malloc((size_t)sz);
    if (!buf || fread(buf, 1u, (size_t)sz, f) != (size_t)sz) {
        fclose(f);
        free(buf);
        return NULL;
    }
    fclose(f);
    *out_len = (size_t)sz;
    return buf;
}

/*---------------------------------------------------------------------------*/
/* RSS 2.0 AND ATOM 1.0 PARSER TESTS                                         */
/*---------------------------------------------------------------------------*/

static void test_rss_and_atom_parser(void)
{
    static const char rss_xml[] =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
        "<rss version=\"2.0\" xmlns:media=\"http://search.yahoo.com/mrss/\""
        " xmlns:content=\"http://purl.org/rss/1.0/modules/content/\""
        " xmlns:dc=\"http://purl.org/dc/elements/1.1/\">"
        "<channel>"
        "<title>CNA &amp; World News</title>"
        "<link>https://www.channelnewsasia.com/</link>"
        "<description><![CDATA[Latest <b>breaking</b> updates &mdash; Asia]]></description>"
        "<image><title>Logo</title><url>https://example.com/logo.png</url></image>"
        "<item>"
        "  <title><![CDATA[Singapore's MRT Line Opens &ldquo;Fast&rdquo; Extension]]></title>"
        "  <guid isPermaLink=\"false\">urn:cna:story:1001</guid>"
        "  <link>https://www.channelnewsasia.com/singapore/mrt-extension-1001</link>"
        "  <dc:creator>L. Tan</dc:creator>"
        "  <pubDate>Thu, 17 Dec 2026 19:30:00 GMT</pubDate>"
        "  <description><![CDATA[<p>New stations connect <b>east</b> to west.</p>"
        "    <img src=\"https://media.npr.org/tracking/npr-rss-pixel.png\" width=\"1\" height=\"1\"/>"
        "    <script>alert(1)</script>]]></description>"
        "  <media:content width=\"140\" url=\"https://i.guim.co.uk/img/a.jpg?width=140&amp;s=abc\"/>"
        "  <media:content width=\"460\" url=\"https://i.guim.co.uk/img/a.jpg?width=460&amp;s=def\"/>"
        "  <media:content width=\"800\" url=\"https://i.guim.co.uk/img/a.webp\"/>"
        "</item>"
        "<item>"
        "  <title>Long Cloudinary URL &amp; Entities &#39;Test&#39;</title>"
        "  <link>/asia/summit-2026</link>"
        "  <description>Leaders gather in Singapore.</description>"
        "  <media:thumbnail url=\"https://dam.mediacorp.sg/image/upload/s--fFv9xt8D--/fl_relative,g_south_east,l_mediacorp:cna:watermark:2024-04:reuters_1,w_0.1/f_auto,q_auto/c_fill,g_auto,h_468,w_830/v1/one-cms/core/2026-11-17T115511Z_1_LYNXNPEMAG11S_RTROPTP_3_ASEAN-SUMMIT.JPG?itok=1UpMR-dc\"/>"
        "</item>"
        "<item>"
        "  <title>Inline HTML Image Story</title>"
        "  <guid>https://example.org/story/3</guid>"
        "  <content:encoded><![CDATA[<p>Body with <a href=\"https://example.org/ref\">ref</a>.</p>"
        "    <img src=\"/photos/hero.jpg\" width=\"320\" height=\"200\"/>]]></content:encoded>"
        "</item>"
        "</channel></rss>";

    static const char atom_xml[] =
        "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
        "<feed xmlns=\"http://www.w3.org/2005/Atom\">"
        "  <title>Tech Dispatch</title>"
        "  <subtitle>Hardware &amp; Embedded Systems</subtitle>"
        "  <link rel=\"alternate\" href=\"https://tech.example.com/\"/>"
        "  <entry>"
        "    <title>RISC-V Dual Core Milestone</title>"
        "    <link rel=\"alternate\" href=\"/posts/riscv-dual-core\"/>"
        "    <link rel=\"enclosure\" type=\"image/png\" href=\"/img/riscv.png\"/>"
        "    <author><name>A. Engineer</name></author>"
        "    <updated>2026-12-17T08:45:00Z</updated>"
        "    <summary>Dual-core worker threads boost frame rates.</summary>"
        "  </entry>"
        "</feed>";

    surface_rss_feed_t feed;
    char html[4096];

    CHECK(surface_rss_is_feed("application/rss+xml", "x", 1u) == 1);
    CHECK(surface_rss_is_feed("application/atom+xml", "x", 1u) == 1);
    CHECK(surface_rss_is_feed("text/xml", rss_xml, strlen(rss_xml)) == 1);
    CHECK(surface_rss_is_feed("text/plain", atom_xml, strlen(atom_xml)) == 1);
    CHECK(surface_rss_is_feed("text/html", "<html><body>Hi</body></html>", 28u) == 0);

    CHECK(surface_rss_parse(rss_xml, strlen(rss_xml),
                            "https://www.channelnewsasia.com/rss.xml", &feed) == 1);
    CHECK(feed.is_atom == 0);
    CHECK(strcmp(feed.title, "CNA & World News") == 0);
    CHECK(strcmp(feed.description, "Latest breaking updates - Asia") == 0);
    CHECK(feed.item_count == 3);

    CHECK(strcmp(feed.items[0].title,
                 "Singapore's MRT Line Opens \"Fast\" Extension") == 0);
    CHECK(strcmp(feed.items[0].link,
                 "https://www.channelnewsasia.com/singapore/mrt-extension-1001") == 0);
    CHECK(strcmp(feed.items[0].author, "L. Tan") == 0);
    CHECK(strcmp(feed.items[0].published, "17 Dec 19:30") == 0);
    CHECK(strcmp(feed.items[0].image_url,
                 "https://i.guim.co.uk/img/a.jpg?width=460&s=def") == 0);
    CHECK(strstr(feed.items[0].body_html, "alert(1)") == NULL);
    CHECK(strstr(feed.items[0].body_html, "<b>east</b>") != NULL);

    CHECK(strcmp(feed.items[1].title, "Long Cloudinary URL & Entities 'Test'") == 0);
    CHECK(strcmp(feed.items[1].link, "https://www.channelnewsasia.com/asia/summit-2026") == 0);
    CHECK(strstr(feed.items[1].image_url, "ASEAN-SUMMIT.JPG?itok=1UpMR-dc") != NULL);

    CHECK(strcmp(feed.items[2].link, "https://example.org/story/3") == 0);
    CHECK(strcmp(feed.items[2].image_url,
                 "https://www.channelnewsasia.com/photos/hero.jpg") == 0);

    /* Item HTML formatter must omit 'Read full article online' and raw &middot;. */
    CHECK(surface_rss_render_item_html(&feed, 0, 1, html, sizeof html) > 0u);
    CHECK(strstr(html, "Read full article online") == NULL);
    CHECK(strstr(html, "&middot;") == NULL);
    CHECK(surface_rss_render_feed_html(&feed, html, sizeof html) > 0u);
    CHECK(strstr(html, "<h1>CNA &amp; World News</h1>") != NULL);

    /* Atom 1.0 feed parsing. */
    CHECK(surface_rss_parse(atom_xml, strlen(atom_xml),
                            "https://tech.example.com/feed.atom", &feed) == 1);
    CHECK(feed.is_atom == 1);
    CHECK(strcmp(feed.title, "Tech Dispatch") == 0);
    CHECK(feed.item_count == 1);
    CHECK(strcmp(feed.items[0].link, "https://tech.example.com/posts/riscv-dual-core") == 0);
    CHECK(strcmp(feed.items[0].image_url, "https://tech.example.com/img/riscv.png") == 0);
    CHECK(strcmp(feed.items[0].author, "A. Engineer") == 0);
    CHECK(strcmp(feed.items[0].published, "17 Dec 08:45") == 0);

    /* An RFC 2822 time outside 00:00 to 23:59 keeps the date and drops the time. */
    {
        static const char times_xml[] =
            "<rss version=\"2.0\"><channel><title>Times</title>"
            "<item><title>A</title><link>https://t.example/a</link>"
            "<pubDate>Thu, 17 Dec 2026 23:59:00 GMT</pubDate></item>"
            "<item><title>B</title><link>https://t.example/b</link>"
            "<pubDate>Thu, 17 Dec 2026 99:99:00 GMT</pubDate></item>"
            "<item><title>C</title><link>https://t.example/c</link>"
            "<pubDate>Thu, 17 Dec 2026 24:00:00 GMT</pubDate></item>"
            "<item><title>D</title><link>https://t.example/d</link>"
            "<pubDate>Thu, 17 Dec 2026 12:60:00 GMT</pubDate></item>"
            "</channel></rss>";

        CHECK(surface_rss_parse(times_xml, strlen(times_xml),
                                "https://t.example/rss.xml", &feed) == 1);
        CHECK(feed.item_count == 4);
        CHECK(strcmp(feed.items[0].published, "17 Dec 23:59") == 0);
        CHECK(strcmp(feed.items[1].published, "17 Dec") == 0);
        CHECK(strcmp(feed.items[2].published, "17 Dec") == 0);
        CHECK(strcmp(feed.items[3].published, "17 Dec") == 0);
    }
}

/*---------------------------------------------------------------------------*/
/* MOCK HOST, MENUS AND STREAMING HTTP TRANSPORT FOR TIKUNEWS APP TESTS      */
/*---------------------------------------------------------------------------*/

typedef struct {
    int            w, h;
    tiku_rgb_t    *px;
    tiku_surface_t surf;
    void         (*paint)(void *app, uint32_t id, tiku_surface_t *s);
    void          *paint_app;
    uint32_t       win_id;
    int            redraw_count;
    int            partial_redraw_count;
    tiku_rect_t    last_damage;
    int            menu_updates;
    tiku_menuset_t last_menus;
} mock_host_t;

static mock_host_t *g_active_host;

int tiku_trk_builtin_shell_embed_damage(const char *descriptor_id,
                                        uint32_t win_id,
                                        tiku_rect_t rect)
{
    mock_host_t *mh = g_active_host;
    tiku_rect_t saved;

    if (!mh || !descriptor_id || strcmp(descriptor_id, surface_news_app.id) != 0 ||
        win_id != mh->win_id || rect.w <= 0 || rect.h <= 0) {
        return 0;
    }
    mh->partial_redraw_count++;
    mh->last_damage = rect;
    if (mh->paint && mh->px) {
        saved = mh->surf.clip;
        mh->surf.clip = rect;
        mh->paint(mh->paint_app, mh->win_id, &mh->surf);
        mh->surf.clip = saved;
    }
    return 1;
}

static uint32_t mh_open_drawn(void *ctx, const char *title, int w, int h,
                              void (*paint)(void *app, uint32_t id,
                                            tiku_surface_t *s),
                              void *app)
{
    mock_host_t *mh = ctx;
    (void)title;
    mh->w = w;
    mh->h = h;
    free(mh->px);
    mh->px = calloc((size_t)w * (size_t)h, sizeof *mh->px);
    mh->surf.px = mh->px;
    mh->surf.w = w;
    mh->surf.h = h;
    mh->surf.scale = 1;
    mh->surf.clip = (tiku_rect_t){ 0, 0, w, h };
    mh->paint = paint;
    mh->paint_app = app;
    mh->win_id = 1u;
    return 1u;
}

static void mh_redraw(void *ctx, uint32_t id)
{
    mock_host_t *mh = ctx;
    (void)id;
    mh->redraw_count++;
    if (mh->paint && mh->px) {
        mh->paint(mh->paint_app, mh->win_id, &mh->surf);
    }
}

static int mh_sizeable(void *ctx, uint32_t id) { (void)ctx; (void)id; return 1; }

static int mh_menus(void *ctx, uint32_t id, const tiku_menuset_t *set)
{
    mock_host_t *mh = ctx;
    (void)id;
    if (set) {
        mh->last_menus = *set;
        mh->menu_updates++;
    }
    return 0;
}

static const tiku_menu_entry_t *find_menu_entry(const tiku_menuset_t *set,
                                                const char *menu_title,
                                                const char *item_label)
{
    for (int m = 0; m < set->nmenu; m++) {
        if (strcmp(set->menu[m].title, menu_title) != 0) continue;
        for (int i = 0; i < set->menu[m].nitem; i++) {
            if (!set->menu[m].item[i].separator &&
                strcmp(set->menu[m].item[i].label, item_label) == 0) {
                return &set->menu[m].item[i];
            }
        }
    }
    return NULL;
}

typedef struct {
    const char *feed_xml;
    const char *bbc_xml;
    const char *custom_xml;
    uint8_t    *img_good;
    size_t      img_good_len;
    uint8_t    *img_tiny;
    size_t      img_tiny_len;

    uint32_t    next_id;
    uint32_t    active_id;
    const uint8_t *src;
    size_t      src_len;
    size_t      src_off;
    uint16_t    status_code;
    int         stall_tls_polls;
    int         read_calls;
    char        last_url[320];
    int         start_count;
    int         cancel_count;
    int         img_fetches;
} mock_http_t;

static uint32_t mhttp_start(void *ctx, const char *url)
{
    mock_http_t *m = ctx;
    m->start_count++;
    m->active_id = ++m->next_id;
    snprintf(m->last_url, sizeof m->last_url, "%s", url);
    m->src_off = 0u;
    m->status_code = 200u;

    if (strstr(url, "tiny1.png") != NULL) {
        m->img_fetches++;
        m->src = m->img_tiny;
        m->src_len = m->img_tiny_len;
    } else if (strstr(url, "photo") != NULL) {
        m->img_fetches++;
        m->src = m->img_good;
        m->src_len = m->img_good_len;
    } else if (strstr(url, "bbci.co.uk") != NULL) {
        m->src = (const uint8_t *)m->bbc_xml;
        m->src_len = strlen(m->bbc_xml);
    } else if (strstr(url, "custom.example") != NULL) {
        m->src = (const uint8_t *)m->custom_xml;
        m->src_len = strlen(m->custom_xml);
    } else {
        m->src = (const uint8_t *)m->feed_xml;
        m->src_len = strlen(m->feed_xml);
    }
    return m->active_id;
}

static void mhttp_poll(void *ctx, uint32_t req_id, tiku_app_http_status_t *out)
{
    mock_http_t *m = ctx;
    memset(out, 0, sizeof *out);
    out->req_id = req_id;
    if (req_id != m->active_id) {
        out->state = TIKU_APP_HTTP_IDLE;
        return;
    }
    out->status_code = m->status_code;
    out->is_tls = 1u;
    snprintf(out->final_url, sizeof out->final_url, "%.255s", m->last_url);
    if (m->stall_tls_polls > 0) {
        m->stall_tls_polls--;
        out->state = TIKU_APP_HTTP_TLS;
        return;
    }
    out->body_len = (uint32_t)m->src_len;
    out->avail_bytes = (uint32_t)(m->src_len - m->src_off);
    out->state = (m->src_off >= m->src_len)
                     ? TIKU_APP_HTTP_DONE : TIKU_APP_HTTP_READING;
}

static size_t mhttp_read(void *ctx, uint32_t req_id, void *buf, size_t cap)
{
    mock_http_t *m = ctx;
    size_t rem, take;
    m->read_calls++;
    if (req_id != m->active_id || m->src == NULL || m->stall_tls_polls > 0) {
        return 0u;
    }
    rem = m->src_len - m->src_off;
    if (rem == 0u) return 0u;
    take = rem < cap ? rem : cap;
    if (take > 512u) take = 512u;
    memcpy(buf, m->src + m->src_off, take);
    m->src_off += take;
    return take;
}

static void mhttp_cancel(void *ctx, uint32_t req_id)
{
    mock_http_t *m = ctx;
    m->cancel_count++;
    if (req_id == m->active_id) m->active_id = 0u;
}

/** @brief Supply a full ring read and count the calls in one desktop turn. */
static size_t read_block(void *ctx, uint32_t req_id, void *buf, size_t cap)
{
    int *calls = ctx;
    (void)req_id;
    memset(buf, ++*calls, cap);
    return cap;
}

/** @brief Exercise both read budgets and the exact feed size limit. */
static void test_transfer_budget(void)
{
    int calls = 0;
    surface_news_http_ops_t ops = {.read = read_block};
    surface_news_body_t body = {0};
    size_t limit = 256u * 1024u;

    surface_news_set_http_ops(&ops, &calls);
    CHECK(surface_news_drain(&body, 1, 0, 0) == 0);
    CHECK(body.data == NULL && calls == 0);
    CHECK(surface_news_drain(&body, 1, limit, 1) == 1);
    CHECK(body.len == 4096 && calls == 1);
    CHECK(surface_news_drain(&body, 1, limit - body.len, 0) == 1);
    CHECK(body.len == 4096 + 32768 && calls == 2);
    CHECK(body.data[4095] == 1 && body.data[4096] == 2 && body.data[body.len] == 0);
    for (int i = 0; i < 6; ++i)
        CHECK(surface_news_drain(&body, 1, limit - body.len, 0) == 1);
    CHECK(surface_news_drain(&body, 1, limit - body.len, 0) == 0);
    CHECK(body.len == limit && body.data[limit] == 0 && calls == 9);
    CHECK(surface_news_drain(&body, 1, 1, 0) == -1);
    CHECK(body.len == limit && calls == 9);
    free(body.data);
    surface_news_set_http_ops(NULL, NULL);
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

static void send_key(void *app, int key)
{
    tiku_event_t ev;
    memset(&ev, 0, sizeof ev);
    ev.type = TIKU_EVENT_KEY_DOWN;
    ev.key = key;
    (void)surface_news_app.event(app, &ev);
}

static void send_text(void *app, const char *s)
{
    for (const char *p = s; *p != '\0'; p++) {
        tiku_event_t ev;
        memset(&ev, 0, sizeof ev);
        ev.type = TIKU_EVENT_KEY_DOWN;
        ev.key = (uint32_t)(unsigned char)*p;
        ev.text[0] = *p;
        ev.text[1] = '\0';
        (void)surface_news_app.event(app, &ev);
    }
}

static void pump_until_idle(void *app, int64_t *now, int steps)
{
    for (int k = 0; k < steps; k++) {
        *now += 150000;
        (void)test_work_drain();
        surface_news_app.tick(app, *now);
    }
    (void)test_work_drain();
}

static void test_news_app_flow(const char *render_dir)
{
    static const char mock_rss[] =
        "<?xml version=\"1.0\"?><rss version=\"2.0\" "
        "xmlns:media=\"http://search.yahoo.com/mrss/\" "
        "xmlns:dc=\"http://purl.org/dc/elements/1.1/\"><channel>"
        "<title>CNA Singapore</title>"
        "<item><title>Harbourfront Solar Walkway Opens Along Marina Promenade</title>"
        "  <link>https://news.example.sg/story/0</link>"
        "  <dc:creator>L. Tan</dc:creator>"
        "  <pubDate>Thu, 17 Dec 2026 18:10:00 GMT</pubDate>"
        "  <description><![CDATA["
        "    <p>Engineers unveiled a 2 km shaded waterfront walkway lined with "
        "       high-efficiency bifacial solar panels connecting Marina Bay to "
        "       the southern coastal trail.</p>"
        "    <h3>Key Project Highlights</h3>"
        "    <ul><li>Generates 1.4 GWh annually for waterfront lighting.</li>"
        "        <li>Lowers daytime walkway temperatures by up to 4 C.</li></ul>"
        "    <blockquote>The canopy turns everyday commuting into clean local "
        "       energy generation while keeping pedestrians cool.</blockquote>"
        "    <p>At the ferry terminal the path turns inland and joins the "
        "       riverside trail. Passengers can walk to the station under "
        "       cover, with benches at each entrance.</p>"
        "    <p>The next section runs along the canal to the reservoir. "
        "       A new bridge will connect the two banks in June.</p>"
        "    <p>Crews will measure power production at noon and after rain. "
        "       The council will publish the readings each month.</p>"
        "    <p>Residents can visit the western end of the walkway on Saturday "
        "       to see how the panels supply the lamps and ticket machines.</p>"
        "  ]]></description>"
        "  <media:thumbnail url=\"https://cdn.example.sg/photo0.png\" width=\"320\"/>"
        "</item>"
        "<item><title>Tiny Tracking Pixel Story</title>"
        "  <link>https://news.example.sg/story/1</link>"
        "  <pubDate>Thu, 17 Dec 2026 17:00:00 GMT</pubDate>"
        "  <description>Tests tiny 8x8 pixel rejection after decode.</description>"
        "  <media:thumbnail url=\"https://cdn.example.sg/tiny1.png\"/>"
        "</item>"
        "<item><title>TikuOS Ships Two-Pane Editorial News Reader</title>"
        "  <link>https://news.example.sg/story/2</link>"
        "  <pubDate>Thu, 17 Dec 2026 16:00:00 GMT</pubDate>"
        "  <description><![CDATA[<p>Clean RSS &amp; Atom reader with photos.</p>]]></description>"
        "  <media:thumbnail url=\"https://cdn.example.sg/photo2.png\" width=\"320\"/>"
        "</item>"
        "</channel></rss>";

    static const char bbc_rss[] =
        "<?xml version=\"1.0\"?><rss version=\"2.0\" "
        "xmlns:media=\"http://search.yahoo.com/mrss/\"><channel>"
        "<title>BBC World</title>"
        "<item><title>Story 0</title><description>Body 0</description><media:thumbnail url=\"https://cdn.example.sg/photo0.png\"/></item>"
        "<item><title>Story 1</title><description>Body 1</description><media:thumbnail url=\"https://cdn.example.sg/photo1.png\"/></item>"
        "<item><title>Story 2</title><description>Body 2</description><media:thumbnail url=\"https://cdn.example.sg/photo2.png\"/></item>"
        "<item><title>Story 3</title><description>Body 3</description><media:thumbnail url=\"https://cdn.example.sg/photo3.png\"/></item>"
        "<item><title>Story 4</title><description>Body 4</description><media:thumbnail url=\"https://cdn.example.sg/photo4.png\"/></item>"
        "<item><title>Story 5</title><description>Body 5</description><media:thumbnail url=\"https://cdn.example.sg/photo5.png\"/></item>"
        "<item><title>Story 6 Offscreen</title><description>Body 6</description><media:thumbnail url=\"https://cdn.example.sg/photo6.png\"/></item>"
        "<item><title>Story 7 Offscreen</title><description>Body 7</description><media:thumbnail url=\"https://cdn.example.sg/photo7.png\"/></item>"
        "<item><title>Story 8 Offscreen</title><description>Body 8</description><media:thumbnail url=\"https://cdn.example.sg/photo8.png\"/></item>"
        "<item><title>Story 9 Offscreen</title><description>Body 9</description><media:thumbnail url=\"https://cdn.example.sg/photo9.png\"/></item>"
        "</channel></rss>";

    static const char custom_atom[] =
        "<?xml version=\"1.0\"?><feed xmlns=\"http://www.w3.org/2005/Atom\">"
        "<title>Custom Lab Feed</title>"
        "<entry><title>Custom Atom Entry</title>"
        "  <link href=\"https://custom.example/entry1\"/>"
        "  <updated>2026-12-17T20:00:00Z</updated>"
        "  <summary>Loaded from custom third-party source URL.</summary>"
        "</entry></feed>";

    mock_host_t mh;
    mock_http_t mhttp;
    surface_news_http_ops_t ops = {
        mhttp_start, mhttp_poll, mhttp_read, mhttp_cancel
    };
    tiku_app_services_t svc;
    void *app = NULL;
    int64_t now = 100000;
    uint32_t thumb_before, hero_before, thumb_after, hero_after;
    const tiku_menu_entry_t *ent;
    surface_news_reading_t reading;
    int redraws_before_stall, partial_before_stall;

    memset(&mh, 0, sizeof mh);
    memset(&mhttp, 0, sizeof mhttp);
    memset(&svc, 0, sizeof svc);
    g_active_host = &mh;
    test_work_reset();

    mhttp.feed_xml = mock_rss;
    mhttp.bbc_xml = bbc_rss;
    mhttp.custom_xml = custom_atom;
    mhttp.img_good = make_test_png(320, 180, 0x1D4ED8u, 0x0F766Eu, &mhttp.img_good_len);
    mhttp.img_tiny = make_test_png(8, 8, 0xFF0000u, 0xFFFFFFu, &mhttp.img_tiny_len);
    CHECK(mhttp.img_good != NULL && mhttp.img_good_len > 64u);
    CHECK(mhttp.img_tiny != NULL && mhttp.img_tiny_len > 32u);

    svc.ctx = &mh;
    svc.open_drawn = mh_open_drawn;
    svc.redraw = mh_redraw;
    svc.sizeable = mh_sizeable;
    svc.menus = mh_menus;
    g_text_focus_state = 0;
    g_text_focus_calls = 0;

    surface_news_set_http_ops(&ops, &mhttp);

    /* Stall TLS for 12 polls to verify redraw-storm suppression during XFER_FEED. */
    mhttp.stall_tls_polls = 12;
    surface_news_reading(&reading);
    CHECK(reading.article == -1 && reading.anchor_line == -1 && !reading.photo_h);
    CHECK(surface_news_app.start(&app, &svc) == 0);
    CHECK(surface_news_is_loading() == 1);
    CHECK(mh.menu_updates >= 1);
    CHECK(mh.last_menus.nmenu == 2);
    CHECK(strcmp(mh.last_menus.menu[0].title, "News") == 0);
    CHECK(strcmp(mh.last_menus.menu[1].title, "Sources") == 0);
    ent = find_menu_entry(&mh.last_menus, "Sources", "CNA Singapore");
    CHECK(ent != NULL && ent->marked == 1u);

    redraws_before_stall = mh.redraw_count;
    partial_before_stall = mh.partial_redraw_count;
    for (int k = 0; k < 12; k++) {
        now += 50000;
        surface_news_app.tick(app, now);
    }
    /* Unchanged "Securing CNA Singapore..." status must redraw at most once,
     * and only the bottom status strip via bounded sub-rect damage. */
    CHECK(mh.redraw_count == redraws_before_stall);
    CHECK(mh.partial_redraw_count - partial_before_stall <= 1);
    CHECK(mh.last_damage.y >= mh.h - 24 && mh.last_damage.h <= 24);
    CHECK(mhttp.read_calls == 0);

    /* Drain feed bytes; XML parsing must be queued onto the worker pool, not inline. */
    for (int k = 0; k < 8 && g_work_parse_posted == 0; k++) {
        now += 50000;
        surface_news_app.tick(app, now);
    }
    CHECK(g_work_parse_posted == 1);
    CHECK(mhttp.img_fetches == 0); /* not parsed yet until worker runs */
    CHECK(surface_news_is_loading() == 1);

    /* Complete worker parse job -> story list appears & first photo fetch begins. */
    CHECK(test_work_drain() == 1);
    CHECK(mhttp.img_fetches == 1);

    thumb_before = region_hash(&mh.surf, 18, 18, 84, 50);
    hero_before = region_hash(&mh.surf, 360, 110, 320, 160);

    /* Drain photo0 transfer: decode must be posted to worker pool, not inline. */
    for (int k = 0; k < 6 && g_work_img_posted == 0; k++) {
        now += 50000;
        surface_news_app.tick(app, now);
    }
    CHECK(g_work_img_posted == 1);

    /* Keep the same text under a held finger when a photo above it arrives. */
    {
        tiku_event_t drag = {.type = TIKU_EVENT_POINTER_DOWN, .button = 1,
                             .x = 500, .y = 400};
        int full = mh.redraw_count;
        (void)surface_news_app.event(app, &drag);
        drag.type = TIKU_EVENT_POINTER_MOVE;
        drag.y = 160;
        (void)surface_news_app.event(app, &drag);
        CHECK(surface_news_in_motion(now));
        uint32_t body = region_hash(&mh.surf, 350, 20, 400, 350);
        surface_news_reading(&reading);
        CHECK(reading.article == 0 && reading.photo_state == SURFACE_NEWS_PHOTO_LOADING);
        CHECK(!reading.photo_h && reading.scroll_y == 240 && reading.anchor_line > 0);
        surface_news_reading_t placeholder = reading;
        CHECK(test_work_drain() == 1);
        CHECK(region_hash(&mh.surf, 350, 20, 400, 350) == body);
        /* The photo replaces a 132-pixel placeholder and its 16-pixel gap with
         * itself and a 20-pixel gap; the reading position holds. */
        surface_news_reading(&reading);
        CHECK(reading.photo_state == SURFACE_NEWS_PHOTO_READY && reading.photo_h > 0);
        CHECK(reading.anchor_line == placeholder.anchor_line);
        CHECK(reading.anchor_y == placeholder.anchor_y);
        CHECK(reading.scroll_y - placeholder.scroll_y == reading.photo_h - 128);
        drag.y -= 5;
        (void)surface_news_app.event(app, &drag);
        CHECK(region_hash(&mh.surf, 350, 15, 400, 350) == body);
        /* The anchor line now crosses the top of the view. */
        surface_news_reading(&reading);
        CHECK(reading.anchor_line == placeholder.anchor_line);
        CHECK(reading.anchor_y == placeholder.anchor_y - 5 && reading.anchor_y < 0);
        drag.type = TIKU_EVENT_POINTER_UP;
        (void)surface_news_app.event(app, &drag);
        CHECK(!surface_news_in_motion(now));
        drag.type = TIKU_EVENT_WHEEL;
        drag.dy = 20;
        (void)surface_news_app.event(app, &drag);
        CHECK(mh.redraw_count == full);
    }

    /* Pump all three visible photos (photo0 -> tiny1 rejected -> photo2). */
    pump_until_idle(app, &now, 32);
    CHECK(mhttp.img_fetches == 3);
    CHECK(g_work_img_posted == 3);
    CHECK(surface_news_is_loading() == 0);

    thumb_after = region_hash(&mh.surf, 18, 18, 84, 50);
    hero_after = region_hash(&mh.surf, 360, 110, 320, 160);
    CHECK(thumb_after != thumb_before);
    CHECK(hero_after != hero_before);

    /* Scroll article down and back up; must use right-pane sub-rect damage only,
     * never touch the left list, and emit zero redraws once clamped. */
    {
        tiku_event_t wev;
        uint32_t left_before = region_hash(&mh.surf, 8, 8, 290, 430);
        uint32_t right_before = region_hash(&mh.surf, 330, 8, 470, 430);
        memset(&wev, 0, sizeof wev);
        wev.type = TIKU_EVENT_WHEEL;
        wev.x = 500;
        wev.y = 200;
        wev.dy = -2;
        int rc0 = mh.redraw_count;
        int pc0 = mh.partial_redraw_count;
        (void)surface_news_app.event(app, &wev);
        CHECK(mh.redraw_count == rc0);
        CHECK(mh.partial_redraw_count == pc0 + 1);
        CHECK(mh.last_damage.x > 300 && mh.last_damage.w < mh.w);
        CHECK(region_hash(&mh.surf, 8, 8, 290, 430) == left_before);
        CHECK(region_hash(&mh.surf, 330, 8, 470, 430) != right_before);
        /* Repaint a strip through the photo and its frame over fresh pixels. */
        uint32_t scrolled = region_hash(&mh.surf, 0, 0, mh.w, mh.h);
        tiku_rect_t strip = {345, 82, 430, 39};
        tiku_fill(&mh.surf, strip, 0xff00ff);
        CHECK(tiku_trk_builtin_shell_embed_damage(surface_news_app.id, mh.win_id, strip));
        CHECK(region_hash(&mh.surf, 0, 0, mh.w, mh.h) == scrolled);
        /* Scrolling up when already at top (after scrolling back) does zero redraws. */
        wev.dy = 20;
        (void)surface_news_app.event(app, &wev);
        int pc2 = mh.partial_redraw_count;
        (void)surface_news_app.event(app, &wev);
        CHECK(mh.redraw_count == rc0);
        CHECK(mh.partial_redraw_count == pc2);
    }

    /* Switching stories updates the cards, reader and status in place. */
    {
        int full = mh.redraw_count;
        uint32_t first = region_hash(&mh.surf, 0, 0, mh.w, mh.h);
        send_key(app, TIKU_KEY_DOWN);
        uint32_t second = region_hash(&mh.surf, 0, 0, mh.w, mh.h);
        CHECK(first != second && mh.redraw_count == full);
        mh_redraw(&mh, 1u);
        CHECK(region_hash(&mh.surf, 0, 0, mh.w, mh.h) == second);
        send_key(app, TIKU_KEY_UP);
        CHECK(mh.redraw_count == full + 1);
        CHECK(region_hash(&mh.surf, 0, 0, mh.w, mh.h) == first);
    }

    /* A story selected and not yet painted has no layout to read. */
    {
        void (*paint)(void *, uint32_t, tiku_surface_t *) = mh.paint;

        mh.paint = NULL;
        send_key(app, TIKU_KEY_DOWN);
        surface_news_reading(&reading);
        CHECK(reading.article == 1 && reading.anchor_line == -1 && !reading.photo_h);
        mh.paint = paint;
        mh_redraw(&mh, 1u);
        surface_news_reading(&reading);
        CHECK(reading.article == 1 && reading.anchor_line == 0 && reading.anchor_y > 0);
        send_key(app, TIKU_KEY_UP);
    }

    if (render_dir) {
        char path[256];
        snprintf(path, sizeof path, "%s/news_editorial_light.png", render_dir);
        (void)tiku_png_write(path, mh.px, mh.w, mh.h, 0);
        tiku_theme_set(tiku_theme_dark());
        mh_redraw(&mh, 1u);
        snprintf(path, sizeof path, "%s/news_editorial_dark.png", render_dir);
        (void)tiku_png_write(path, mh.px, mh.w, mh.h, 0);
        tiku_theme_set(NULL);
        mh_redraw(&mh, 1u);
    }

    /* Switch feed via 'Sources' -> 'BBC World' (10 stories, only ~6 visible). */
    mhttp.img_fetches = 0;
    ent = find_menu_entry(&mh.last_menus, "Sources", "BBC World");
    CHECK(ent != NULL && ent->marked == 0u);
    CHECK(surface_news_app.pick(app, 1u, ent->command) == 0);
    CHECK(strstr(mhttp.last_url, "bbci.co.uk/news/world/rss.xml") != NULL);
    ent = find_menu_entry(&mh.last_menus, "Sources", "BBC World");
    CHECK(ent != NULL && ent->marked == 1u);
    pump_until_idle(app, &now, 48);
    /* At the top of the list, request photos for visible stories. */
    CHECK(mhttp.img_fetches >= 5 && mhttp.img_fetches <= 7);
    CHECK(surface_news_is_loading() == 0);

    /* Touch-drag left story list: strictly bounded to left pane, zero full
     * redraws, right article pixels unchanged, and pixel-identical to full paint. */
    {
        tiku_event_t ev;
        uint32_t left_before = region_hash(&mh.surf, 8, 8, 303, 444);
        uint32_t right_before = region_hash(&mh.surf, 320, 8, 480, 444);
        int rc0 = mh.redraw_count;
        int pc0 = mh.partial_redraw_count;

        memset(&ev, 0, sizeof ev);
        ev.type = TIKU_EVENT_POINTER_DOWN;
        ev.button = 1;
        ev.x = 120;
        ev.y = 260;
        (void)surface_news_app.event(app, &ev);
        CHECK(mh.redraw_count == rc0 && mh.partial_redraw_count == pc0);

        ev.type = TIKU_EVENT_POINTER_MOVE;
        ev.y = 140;
        (void)surface_news_app.event(app, &ev);
        CHECK(mh.redraw_count == rc0);
        CHECK(mh.partial_redraw_count == pc0 + 1);
        CHECK(mh.last_damage.x < 16 && mh.last_damage.x + mh.last_damage.w < 330);
        CHECK(mh.last_damage.y + mh.last_damage.h < mh.h - 18);

        ev.type = TIKU_EVENT_POINTER_UP;
        (void)surface_news_app.event(app, &ev);
        CHECK(mh.redraw_count == rc0);

        uint32_t left_partial = region_hash(&mh.surf, 8, 8, 303, 444);
        CHECK(left_partial != left_before);
        CHECK(region_hash(&mh.surf, 320, 8, 480, 444) == right_before);

        /* Full repaint must match the sub-rect painted left pane pixel-for-pixel. */
        mh_redraw(&mh, 1u);
        CHECK(region_hash(&mh.surf, 8, 8, 303, 444) == left_partial);
    }

    /* Add a third-party source via 'Sources' -> 'Add Third-Party Source...'. */
    ent = find_menu_entry(&mh.last_menus, "Sources", "Add Third-Party Source...");
    CHECK(ent != NULL);
    CHECK(surface_news_app.pick(app, 1u, ent->command) == 0);
    CHECK(g_text_focus_state == 1);
    send_text(app, "custom.example/atom.xml");
    send_key(app, TIKU_KEY_RETURN);
    CHECK(g_text_focus_state == 0);
    CHECK(strstr(mhttp.last_url, "custom.example/atom.xml") != NULL);
    pump_until_idle(app, &now, 10);
    ent = find_menu_entry(&mh.last_menus, "Sources", "Custom");
    CHECK(ent != NULL && ent->marked == 1u);
    ent = find_menu_entry(&mh.last_menus, "News", "Remove Active Source");
    CHECK(ent != NULL && ent->enabled == 1u);

    /* Remove custom source and verify stale worker job completing after stop is safe. */
    CHECK(surface_news_app.pick(app, 1u, ent->command) == 0);
    CHECK(find_menu_entry(&mh.last_menus, "Sources", "Custom") == NULL);
    /* Drain transfer until parse job is queued, then close app before worker completes. */
    for (int k = 0; k < 8; k++) {
        now += 50000;
        surface_news_app.tick(app, now);
    }

    /* Close command via 'News' -> 'Close' returns 1. */
    ent = find_menu_entry(&mh.last_menus, "News", "Close");
    CHECK(ent != NULL);
    CHECK(surface_news_app.pick(app, 1u, ent->command) == 1);

    /* Exercise mono theme + resize + close cleanly. */
    tiku_theme_set(tiku_theme_mono());
    mh_redraw(&mh, 1u);
    tiku_theme_set(NULL);
    {
        tiku_event_t ev;
        memset(&ev, 0, sizeof ev);
        ev.type = TIKU_EVENT_RESIZE;
        ev.x = 640; ev.y = 380;
        (void)surface_news_app.event(app, &ev);
        /* Cmd-W, the key the desktop sends for a close request, and Cmd-Q
         * close; a plain w does not. */
        memset(&ev, 0, sizeof ev);
        ev.type = TIKU_EVENT_KEY_DOWN;
        ev.key = 'w';
        CHECK(surface_news_app.event(app, &ev) == 0);
        ev.modifiers = TIKU_MOD_CMD;
        CHECK(surface_news_app.event(app, &ev) == 1);
        ev.key = 'q';
        CHECK(surface_news_app.event(app, &ev) == 1);
        ev.key = 'e';
        CHECK(surface_news_app.event(app, &ev) == 0);
        memset(&ev, 0, sizeof ev);
        ev.type = TIKU_EVENT_CLOSE;
        CHECK(surface_news_app.event(app, &ev) == 1);
    }

    surface_news_app.stop(app);
    CHECK(surface_news_is_loading() == 0);
    /* Stale worker job landing after stop() must not crash or leak under ASan. */
    (void)test_work_finish_stale_one();
    (void)test_work_drain();

    surface_news_set_http_ops(NULL, NULL);
    g_active_host = NULL;
    free(mhttp.img_good);
    free(mhttp.img_tiny);
    free(mh.px);
}

/*---------------------------------------------------------------------------*/
/* TEST CASES                                                                */
/*---------------------------------------------------------------------------*/

int main(int argc, char **argv)
{
    const char *render_dir = NULL;
    if (argc >= 3 && strcmp(argv[1], "--render") == 0) {
        render_dir = argv[2];
    }
    test_rss_and_atom_parser();
    test_transfer_budget();
    test_news_app_flow(render_dir);
    if (g_fails != 0) {
        fprintf(stderr, "test_news: %d/%d checks failed\n", g_fails, g_checks);
        return 1;
    }
    printf("test_news: %d/%d checks passed\n", g_checks, g_checks);
    return 0;
}
