/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * test_news.c - Host ASan/UBSan tests for RSS/Atom parser (rss_feed.c) and
 *               TikuNews top-bar source menus, progressive photo decoding,
 *               and editorial article layout.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "news.h"
#include "rss_feed.h"
#include "tiku_font.h"
#include "tiku_gfx.h"
#include "tiku_image.h"
#include "tiku_msg.h"
#include "tiku_remote.h"
#include "tiku_ui.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int g_checks;
static int g_fails;

#define CHECK(cond) do {                                                 \
    g_checks++;                                                          \
    if (!(cond)) {                                                       \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
        g_fails++;                                                       \
    }                                                                    \
} while (0)

static int g_text_focus_state;
static int g_text_focus_calls;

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
            /* Clean landscape sky-and-horizon gradient photo for preview tests. */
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
/* RSS 2.0 & ATOM 1.0 PARSER TESTS                                           */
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
}

/*---------------------------------------------------------------------------*/
/* MOCK HOST, MENUS & STREAMING HTTP TRANSPORT FOR TIKUNEWS APP TESTS        */
/*---------------------------------------------------------------------------*/

typedef struct {
    int            w, h;
    tiku_rgb_t    *px;
    tiku_surface_t surf;
    void         (*paint)(void *app, uint32_t id, tiku_surface_t *s);
    void          *paint_app;
    uint32_t       win_id;
    int            redraw_count;
    int            menu_updates;
    tiku_menuset_t last_menus;
} mock_host_t;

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

    if (strstr(url, "photo0.png") != NULL || strstr(url, "photo2.png") != NULL) {
        m->img_fetches++;
        m->src = m->img_good;
        m->src_len = m->img_good_len;
    } else if (strstr(url, "tiny1.png") != NULL) {
        m->img_fetches++;
        m->src = m->img_tiny;
        m->src_len = m->img_tiny_len;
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
    out->body_len = (uint32_t)m->src_len;
    out->avail_bytes = (uint32_t)(m->src_len - m->src_off);
    snprintf(out->final_url, sizeof out->final_url, "%.255s", m->last_url);
    out->state = (m->src_off >= m->src_len)
                     ? TIKU_APP_HTTP_DONE : TIKU_APP_HTTP_READING;
}

static size_t mhttp_read(void *ctx, uint32_t req_id, void *buf, size_t cap)
{
    mock_http_t *m = ctx;
    size_t rem, take;
    if (req_id != m->active_id || m->src == NULL) return 0u;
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
        "<?xml version=\"1.0\"?><rss version=\"2.0\"><channel>"
        "<title>BBC World</title>"
        "<item><title>Global Climate Talks Reach Grid Pact</title>"
        "  <pubDate>Thu, 17 Dec 2026 15:00:00 GMT</pubDate>"
        "  <description>Ministers signed a cross-border renewable transmission agreement.</description>"
        "</item></channel></rss>";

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

    memset(&mh, 0, sizeof mh);
    memset(&mhttp, 0, sizeof mhttp);
    memset(&svc, 0, sizeof svc);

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

    CHECK(surface_news_app.start(&app, &svc) == 0);
    CHECK(surface_news_is_loading() == 1);
    CHECK(mh.menu_updates >= 1);
    CHECK(mh.last_menus.nmenu == 2);
    CHECK(strcmp(mh.last_menus.menu[0].title, "News") == 0);
    CHECK(strcmp(mh.last_menus.menu[1].title, "Sources") == 0);
    ent = find_menu_entry(&mh.last_menus, "Sources", "CNA Singapore");
    CHECK(ent != NULL && ent->marked == 1u);

    /* Pump initial feed XML until parsed and first photo starts. */
    while (mhttp.img_fetches == 0 && now < 2000000) {
        now += 100000;
        surface_news_app.tick(app, now);
    }
    CHECK(mhttp.img_fetches == 1);

    thumb_before = region_hash(&mh.surf, 18, 18, 78, 58);
    hero_before = region_hash(&mh.surf, 360, 110, 320, 160);

    /* Pump progressive photos (photo0 -> tiny1 rejected -> photo2). */
    for (int k = 0; k < 24; k++) {
        now += 100000;
        surface_news_app.tick(app, now);
    }
    CHECK(mhttp.img_fetches == 3);
    CHECK(surface_news_is_loading() == 0);

    thumb_after = region_hash(&mh.surf, 18, 18, 78, 58);
    hero_after = region_hash(&mh.surf, 360, 110, 320, 160);
    CHECK(thumb_after != thumb_before);
    CHECK(hero_after != hero_before);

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

    /* Switch feed via the top 'Sources' dropdown menu -> 'BBC World'. */
    ent = find_menu_entry(&mh.last_menus, "Sources", "BBC World");
    CHECK(ent != NULL && ent->marked == 0u);
    CHECK(surface_news_app.pick(app, 1u, ent->command) == 0);
    CHECK(strstr(mhttp.last_url, "bbci.co.uk/news/world/rss.xml") != NULL);
    ent = find_menu_entry(&mh.last_menus, "Sources", "BBC World");
    CHECK(ent != NULL && ent->marked == 1u);
    for (int k = 0; k < 8; k++) {
        now += 100000;
        surface_news_app.tick(app, now);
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
    for (int k = 0; k < 8; k++) {
        now += 100000;
        surface_news_app.tick(app, now);
    }
    ent = find_menu_entry(&mh.last_menus, "Sources", "Custom");
    CHECK(ent != NULL && ent->marked == 1u);
    ent = find_menu_entry(&mh.last_menus, "News", "Remove Active Source");
    CHECK(ent != NULL && ent->enabled == 1u);

    /* Remove custom source via 'News' -> 'Remove Active Source'. */
    CHECK(surface_news_app.pick(app, 1u, ent->command) == 0);
    CHECK(find_menu_entry(&mh.last_menus, "Sources", "Custom") == NULL);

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
        ev.type = TIKU_EVENT_CLOSE;
        CHECK(surface_news_app.event(app, &ev) == 1);
    }

    surface_news_app.stop(app);
    CHECK(surface_news_is_loading() == 0);

    surface_news_set_http_ops(NULL, NULL);
    free(mhttp.img_good);
    free(mhttp.img_tiny);
    free(mh.px);
}

int main(int argc, char **argv)
{
    const char *render_dir = NULL;
    if (argc >= 3 && strcmp(argv[1], "--render") == 0) {
        render_dir = argv[2];
    }
    test_rss_and_atom_parser();
    test_news_app_flow(render_dir);
    if (g_fails != 0) {
        fprintf(stderr, "test_news: %d/%d checks failed\n", g_fails, g_checks);
        return 1;
    }
    printf("test_news: %d/%d checks passed\n", g_checks, g_checks);
    return 0;
}
