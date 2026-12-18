/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_browser.c - Browser tests
 *
 * Exercises the browser on the host and supports preview rendering for visual
 * checks.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "browser.h"
#include "browser_http.h"
#include "tiku_gfx.h"
#include "tiku_iconpaint.h"
#include "tiku_measure.h"
#include "tiku_remote.h"
#include "tiku_ui.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

static int checks;
static int fails;

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

#define CHECK(expr) do { \
    checks++; \
    if (!(expr)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); \
        fails++; \
    } \
} while (0)

/*---------------------------------------------------------------------------*/
/* ICON AND TEXT-FOCUS STUBS FOR PORTABLE HOST BUILD                         */
/*---------------------------------------------------------------------------*/

int tiku_icon_paint(tiku_surface_t *s, const char *name, int x, int y, int size)
{
    (void)s; (void)name; (void)x; (void)y; (void)size;
    return 0; /* Exercise crisp fallback labels/glyphs cleanly in host test. */
}

int tiku_icon_paint_dim(tiku_surface_t *s, const char *name,
                        int x, int y, int size, float mix, tiku_rgb_t over)
{
    (void)s; (void)name; (void)x; (void)y; (void)size; (void)mix; (void)over;
    return 0;
}

const tiku_font_t *tiku_font_for_measure(int face)
{
    if (face == TIKU_MEASURE_BOLD) return tiku_font_bold();
    if (face == TIKU_MEASURE_MONO) return tiku_font_mono(0);
    if (face >= TIKU_MEASURE_FONT_BASE && face < TIKU_MEASURE_FONT_BASE + 4096) {
        unsigned family = ((unsigned)face >> 10) & 3u;
        unsigned cut = ((unsigned)face >> 8) & 3u;
        if (family == TIKU_MEASURE_FAMILY_MONO) return tiku_font_mono(0);
        if (cut & 1u) return tiku_font_bold();
    }
    return tiku_font_plain();
}

static int text_focus_active;
static int text_focus_calls;

int tiku_app_text_focus(const tiku_app_services_t *services, uint32_t id,
                        int active)
{
    (void)services; (void)id;
    text_focus_active = active;
    text_focus_calls++;
    return 0;
}

/*---------------------------------------------------------------------------*/
/* MOCK ASYNC FETCH BACKEND                                                  */
/*---------------------------------------------------------------------------*/

typedef struct {
    uint32_t                       next_id;
    uint32_t                       last_id;
    uint32_t                       canceled_id;
    int                            start_count;
    int                            cancel_count;
    int                            poll_step;
    surface_browser_url_t          last_url;
    surface_browser_fetch_status_t next_result;
    int                            hold_loading;
} mock_fetch_t;

static uint32_t mock_start(void *ctx, const surface_browser_url_t *url)
{
    mock_fetch_t *m = ctx;
    m->start_count++;
    m->last_url = *url;
    m->last_id = ++m->next_id;
    m->poll_step = 0;
    return m->last_id;
}

static void mock_poll(void *ctx, uint32_t req_id,
                      surface_browser_fetch_status_t *out)
{
    mock_fetch_t *m = ctx;
    memset(out, 0, sizeof *out);
    out->req_id = req_id;
    if (req_id != m->last_id) {
        out->state = SURFACE_BROWSER_FETCH_IDLE;
        return;
    }
    m->poll_step++;
    if (m->hold_loading) {
        out->state = SURFACE_BROWSER_FETCH_READING;
        return;
    }
    if (m->poll_step == 1) {
        out->state = SURFACE_BROWSER_FETCH_TLS;
        return;
    }
    *out = m->next_result;
    out->req_id = req_id;
}

static void mock_cancel(void *ctx, uint32_t req_id)
{
    mock_fetch_t *m = ctx;
    m->cancel_count++;
    m->canceled_id = req_id;
}

/*---------------------------------------------------------------------------*/
/* HOST WINDOW HARNESS                                                       */
/*---------------------------------------------------------------------------*/

typedef void (*draw_cb_t)(void *app, uint32_t id, tiku_surface_t *s);

typedef struct {
    tiku_surface_t surf;
    tiku_rgb_t    *px;
    draw_cb_t      paint;
    void          *paint_ctx;
    int            redraws;
} host_ctx_t;

static uint32_t h_open_drawn(void *ctx, const char *title, int w, int h,
                             draw_cb_t paint, void *paint_ctx)
{
    host_ctx_t *hc = ctx;
    (void)title;
    free(hc->px);
    hc->px = calloc((size_t)w * (size_t)h, sizeof *hc->px);
    if (!hc->px) return 0u;
    hc->surf.px = hc->px;
    hc->surf.w = w;
    hc->surf.h = h;
    hc->surf.scale = 1;
    hc->surf.clip = (tiku_rect_t){ 0, 0, w, h };
    hc->paint = paint;
    hc->paint_ctx = paint_ctx;
    return 1u;
}

static void h_redraw(void *ctx, uint32_t id)
{
    host_ctx_t *hc = ctx;
    hc->redraws++;
    if (hc->paint) hc->paint(hc->paint_ctx, id, &hc->surf);
}

static int h_sizeable(void *ctx, uint32_t id)
{
    (void)ctx; (void)id;
    return 1;
}

static void write_ppm(const char *path, const tiku_surface_t *s)
{
    FILE *fp = fopen(path, "wb");
    if (!fp) return;
    fprintf(fp, "P6\n%d %d\n255\n", s->w, s->h);
    for (int i = 0; i < s->w * s->h; i++) {
        tiku_rgb_t c = s->px[i];
        unsigned char rgb[3] = {
            (unsigned char)((c >> 16) & 0xffu),
            (unsigned char)((c >> 8) & 0xffu),
            (unsigned char)(c & 0xffu)
        };
        fwrite(rgb, 1u, 3u, fp);
    }
    fclose(fp);
}

static void send_click(void *app_state, int x, int y)
{
    tiku_event_t ev;
    memset(&ev, 0, sizeof ev);
    ev.type = TIKU_EVENT_POINTER_DOWN;
    ev.button = 1;
    ev.x = x;
    ev.y = y;
    (void)surface_browser_app.event(app_state, &ev);
    ev.type = TIKU_EVENT_POINTER_UP;
    (void)surface_browser_app.event(app_state, &ev);
}

/* Matches desktop/touch_keyboard.c event format for printable characters. */
static void send_text(void *app_state, const char *s)
{
    for (const char *p = s; *p != '\0'; p++) {
        tiku_event_t ev;
        memset(&ev, 0, sizeof ev);
        ev.type = TIKU_EVENT_KEY_DOWN;
        ev.key = (uint32_t)(unsigned char)*p;
        ev.text[0] = *p;
        ev.text[1] = '\0';
        (void)surface_browser_app.event(app_state, &ev);
    }
}

static void send_key(void *app_state, int key, unsigned mods)
{
    tiku_event_t ev;
    memset(&ev, 0, sizeof ev);
    ev.type = TIKU_EVENT_KEY_DOWN;
    ev.key = key;
    ev.modifiers = mods;
    (void)surface_browser_app.event(app_state, &ev);
}

/*---------------------------------------------------------------------------*/
/* UNIT TESTS: URL AND STREAMING HTTP PARSER                                 */
/*---------------------------------------------------------------------------*/

static void test_url_parser(void)
{
    surface_browser_url_t u, r;
    char out[SURFACE_BROWSER_URL_MAX];
    uint8_t ip[4];

    CHECK(surface_browser_url_parse("about:home", &u) == 1);
    CHECK(u.scheme == SURFACE_BROWSER_SCHEME_ABOUT);
    CHECK(strcmp(u.path, "home") == 0);
    CHECK(surface_browser_url_format(&u, out, sizeof out) == 1);
    CHECK(strcmp(out, "about:home") == 0);

    CHECK(surface_browser_url_parse("about:", &u) == 1);
    CHECK(strcmp(u.path, "home") == 0);

    CHECK(surface_browser_url_parse("http://info.cern.ch/", &u) == 1);
    CHECK(u.scheme == SURFACE_BROWSER_SCHEME_HTTP);
    CHECK(u.port == 80u);
    CHECK(strcmp(u.host, "info.cern.ch") == 0);
    CHECK(strcmp(u.path, "/") == 0);

    CHECK(surface_browser_url_parse("EXAMPLE.COM/dir/page.html?q=1#sec2", &u) == 1);
    CHECK(u.scheme == SURFACE_BROWSER_SCHEME_HTTPS);
    CHECK(u.port == 443u);
    CHECK(strcmp(u.host, "example.com") == 0);
    CHECK(strcmp(u.path, "/dir/page.html?q=1") == 0);
    CHECK(strcmp(u.fragment, "sec2") == 0);
    CHECK(surface_browser_url_format(&u, out, sizeof out) == 1);
    CHECK(strcmp(out, "https://example.com/dir/page.html?q=1#sec2") == 0);

    CHECK(surface_browser_url_parse("http://192.168.1.1:8080/status", &u) == 1);
    CHECK(u.scheme == SURFACE_BROWSER_SCHEME_HTTP);
    CHECK(u.port == 8080u);
    CHECK(strcmp(u.host, "192.168.1.1") == 0);
    CHECK(surface_browser_parse_ipv4(u.host, ip) == 1);
    CHECK(ip[0] == 192u && ip[1] == 168u && ip[2] == 1u && ip[3] == 1u);
    CHECK(surface_browser_url_format(&u, out, sizeof out) == 1);
    CHECK(strcmp(out, "http://192.168.1.1:8080/status") == 0);

    CHECK(surface_browser_parse_ipv4("example.com", ip) == 0);
    CHECK(surface_browser_parse_ipv4("256.0.0.1", ip) == 0);
    CHECK(surface_browser_parse_ipv4("1.2.3", ip) == 0);

    CHECK(surface_browser_url_parse("javascript:alert(1)", &u) == 0);
    CHECK(surface_browser_url_parse("mailto:user@example.com", &u) == 0);
    CHECK(surface_browser_url_parse("ftp://files.example.com/", &u) == 0);
    CHECK(surface_browser_url_parse("http://example.com:99999/", &u) == 0);
    CHECK(surface_browser_url_parse("", &u) == 0);

    /* Resolution against base https://example.com/news/2026/index.html */
    CHECK(surface_browser_url_parse("https://example.com/news/2026/index.html", &u) == 1);

    CHECK(surface_browser_url_resolve(&u, "story.html", &r) == 1);
    CHECK(strcmp(r.path, "/news/2026/story.html") == 0);

    CHECK(surface_browser_url_resolve(&u, "../archive/./old.html", &r) == 1);
    CHECK(strcmp(r.path, "/news/archive/old.html") == 0);

    CHECK(surface_browser_url_resolve(&u, "/top.html#h1", &r) == 1);
    CHECK(strcmp(r.path, "/top.html") == 0);
    CHECK(strcmp(r.fragment, "h1") == 0);

    CHECK(surface_browser_url_resolve(&u, "?page=2", &r) == 1);
    CHECK(strcmp(r.path, "/news/2026/index.html?page=2") == 0);

    CHECK(surface_browser_url_resolve(&u, "//cdn.example.com/a.html", &r) == 1);
    CHECK(r.scheme == SURFACE_BROWSER_SCHEME_HTTPS);
    CHECK(strcmp(r.host, "cdn.example.com") == 0);
    CHECK(strcmp(r.path, "/a.html") == 0);

    CHECK(surface_browser_url_resolve(&u, "mailto:info@example.com", &r) == 0);
    CHECK(surface_browser_url_resolve(&u, "javascript:void(0)", &r) == 0);
}

static void test_http_parser(void)
{
    surface_browser_http_t p;
    uint8_t buf[256];

    /* 1. Raw HTTP/1.0 response fed 1 byte at a time. */
    const char *raw =
        "HTTP/1.0 200 OK\r\n"
        "Content-Type: text/html; charset=UTF-8\r\n"
        "\r\n"
        "<h1>Hello</h1>";
    surface_browser_http_init(&p, buf, sizeof buf);
    for (size_t i = 0; i < strlen(raw); i++) {
        (void)surface_browser_http_feed(&p, (const uint8_t *)(raw + i), 1u);
    }
    CHECK(p.status_code == 200u);
    CHECK(strcmp(p.content_type, "text/html") == 0);
    CHECK(p.body_len == 14u);
    CHECK(strcmp((char *)buf, "<h1>Hello</h1>") == 0);

    /* 2. Chunked transfer encoding with chunk extension. */
    const char *chunked =
        "HTTP/1.1 200 OK\r\n"
        "Transfer-Encoding: chunked\r\n"
        "Content-Type: text/plain\r\n"
        "\r\n"
        "5;ext=1\r\nHello\r\n"
        "6\r\n World\r\n"
        "0\r\n\r\n";
    surface_browser_http_init(&p, buf, sizeof buf);
    int cont = 1;
    for (size_t i = 0; i < strlen(chunked) && cont; i++) {
        cont = surface_browser_http_feed(&p, (const uint8_t *)(chunked + i), 1u);
    }
    CHECK(cont == 0);
    CHECK(p.state == SURFACE_BROWSER_HTTP_DONE);
    CHECK(p.body_len == 11u);
    CHECK(strcmp((char *)buf, "Hello World") == 0);

    /* 3. 301 Redirect stops at end of headers and extracts Location. */
    const char *redir =
        "HTTP/1.1 301 Moved Permanently\r\n"
        "Location: https://example.com/\r\n"
        "\r\n"
        "ignored body";
    surface_browser_http_init(&p, buf, sizeof buf);
    CHECK(surface_browser_http_feed(&p, (const uint8_t *)redir, strlen(redir)) == 0);
    CHECK(surface_browser_http_is_redirect(p.status_code) == 1);
    CHECK(strcmp(p.location, "https://example.com/") == 0);

    /* 4. Gzip detection stops cleanly at end of headers. */
    const char *gz =
        "HTTP/1.1 200 OK\r\n"
        "Content-Encoding: gzip\r\n"
        "\r\n\x1f\x8b\x08";
    surface_browser_http_init(&p, buf, sizeof buf);
    CHECK(surface_browser_http_feed(&p, (const uint8_t *)gz, strlen(gz)) == 0);
    CHECK(p.gzip == 1u);

    /* 5. Bounded truncation. */
    uint8_t tiny[8];
    const char *big =
        "HTTP/1.1 200 OK\r\n"
        "Content-Length: 20\r\n"
        "\r\n"
        "0123456789abcdefghij";
    surface_browser_http_init(&p, tiny, sizeof tiny);
    CHECK(surface_browser_http_feed(&p, (const uint8_t *)big, strlen(big)) == 0);
    CHECK(p.truncated == 1u);
    CHECK(p.body_len == 7u);
    CHECK(strcmp((char *)tiny, "0123456") == 0);

    /* 6. Plain text escaper escapes title and body. */
    char wrapped[256];
    size_t wn = surface_browser_wrap_text("a<b&c>", "<tag>&val", 9u,
                                          wrapped, sizeof wrapped);
    CHECK(wn > 0u);
    CHECK(strstr(wrapped, "<h3>a&lt;b&amp;c&gt;</h3>") != NULL);
    CHECK(strstr(wrapped, "<pre>&lt;tag&gt;&amp;val</pre>") != NULL);
}

/*---------------------------------------------------------------------------*/
/* UI HARNESS TESTS + OPTIONAL RENDER CAPTURE                                */
/*---------------------------------------------------------------------------*/

static const char sample_page_html[] =
    "<h1>Example Domain</h1>"
    "<p>This domain is for use in illustrative examples in documents. "
    "You may use this domain in literature without prior coordination.</p>"
    "<h2>Highlights</h2>"
    "<ul>"
    "<li>Plain HTTP and TLS 1.3 / 1.2 HTTPS transport</li>"
    "<li>Zero JavaScript, bounded 64 KB response buffer</li>"
    "<li><a href='/more.html'>More information...</a></li>"
    "</ul>"
    "<p>Paragraph 1 for scroll coverage on TikuBrowser.</p>"
    "<p>Paragraph 2 for scroll coverage on TikuBrowser.</p>"
    "<p>Paragraph 3 for scroll coverage on TikuBrowser.</p>"
    "<p>Paragraph 4 for scroll coverage on TikuBrowser.</p>"
    "<p>Paragraph 5 for scroll coverage on TikuBrowser.</p>"
    "<p>Paragraph 6 for scroll coverage on TikuBrowser.</p>"
    "<p>Paragraph 7 for scroll coverage on TikuBrowser.</p>"
    "<p>Paragraph 8 for scroll coverage on TikuBrowser.</p>"
    "<p>Paragraph 9 for scroll coverage on TikuBrowser.</p>"
    "<p>Paragraph 10 for scroll coverage on TikuBrowser.</p>";

static const char sample_more_html[] =
    "<h1>More Information</h1>"
    "<p>Relative links resolve against the active page URL.</p>"
    "<p><a href='about:home'>Back to Start Page</a></p>";

static void test_browser_ui(const char *render_dir)
{
    host_ctx_t hc;
    mock_fetch_t mf;
    tiku_app_services_t svc;
    surface_browser_fetch_ops_t ops;
    void *app = NULL;
    char path[256];

    memset(&hc, 0, sizeof hc);
    memset(&mf, 0, sizeof mf);
    memset(&svc, 0, sizeof svc);
    svc.ctx = &hc;
    svc.open_drawn = h_open_drawn;
    svc.redraw = h_redraw;
    svc.sizeable = h_sizeable;

    ops.start = mock_start;
    ops.poll = mock_poll;
    ops.cancel = mock_cancel;
    surface_browser_set_fetch_ops(&ops, &mf);

    text_focus_active = 0;
    text_focus_calls = 0;
    tiku_theme_set(NULL);

    CHECK(surface_browser_app.start(&app, &svc) == 0);
    CHECK(app != NULL);
    CHECK(hc.redraws >= 1);

    if (render_dir != NULL) {
        snprintf(path, sizeof path, "%s/start_light.ppm", render_dir);
        write_ppm(path, &hc.surf);
        tiku_theme_set(tiku_theme_dark());
        h_redraw(&hc, 1u);
        snprintf(path, sizeof path, "%s/start_dark.ppm", render_dir);
        write_ppm(path, &hc.surf);
        tiku_theme_set(NULL);
        h_redraw(&hc, 1u);
    }

    /* 1. Click URL bar -> focuses and raises uniform bottom touch keyboard. */
    send_click(app, 320, 20);
    CHECK(text_focus_active == 1);

    /* 2. Type bare host + Return -> dismisses touch keyboard & starts HTTPS fetch. */
    memset(&mf.next_result, 0, sizeof mf.next_result);
    mf.next_result.state = SURFACE_BROWSER_FETCH_DONE;
    mf.next_result.status_code = 200u;
    mf.next_result.is_tls = 1u;
    mf.next_result.body = sample_page_html;
    mf.next_result.body_len = (uint32_t)strlen(sample_page_html);
    snprintf(mf.next_result.final_url, sizeof mf.next_result.final_url,
             "https://example.com/");
    snprintf(mf.next_result.content_type, sizeof mf.next_result.content_type,
             "text/html");

    send_text(app, "example.com");
    send_key(app, TIKU_KEY_RETURN, 0u);
    CHECK(text_focus_active == 0);
    CHECK(mf.start_count == 1);
    CHECK(mf.last_url.scheme == SURFACE_BROWSER_SCHEME_HTTPS);
    CHECK(strcmp(mf.last_url.host, "example.com") == 0);

    /* Tick through TLS -> DONE. */
    surface_browser_app.tick(app, 200000);
    surface_browser_app.tick(app, 400000);

    if (render_dir != NULL) {
        snprintf(path, sizeof path, "%s/page_light.ppm", render_dir);
        write_ppm(path, &hc.surf);
        tiku_theme_set(tiku_theme_dark());
        h_redraw(&hc, 1u);
        snprintf(path, sizeof path, "%s/page_dark.ppm", render_dir);
        write_ppm(path, &hc.surf);
        tiku_theme_set(NULL);
        h_redraw(&hc, 1u);
    }

    /* 3. Touch vertical drag inside viewport scrolls without navigating. */
    {
        tiku_event_t ev;
        int before_starts = mf.start_count;
        memset(&ev, 0, sizeof ev);
        ev.type = TIKU_EVENT_POINTER_DOWN;
        ev.button = 1;
        ev.x = 200;
        ev.y = 280;
        (void)surface_browser_app.event(app, &ev);
        ev.type = TIKU_EVENT_POINTER_MOVE;
        ev.y = 180;
        (void)surface_browser_app.event(app, &ev);
        ev.type = TIKU_EVENT_POINTER_UP;
        (void)surface_browser_app.event(app, &ev);
        CHECK(mf.start_count == before_starts);
    }

    /* 4. Tab to first link and press Return -> resolves '/more.html'. */
    memset(&mf.next_result, 0, sizeof mf.next_result);
    mf.next_result.state = SURFACE_BROWSER_FETCH_DONE;
    mf.next_result.status_code = 200u;
    mf.next_result.is_tls = 1u;
    mf.next_result.body = sample_more_html;
    mf.next_result.body_len = (uint32_t)strlen(sample_more_html);
    snprintf(mf.next_result.final_url, sizeof mf.next_result.final_url,
             "https://example.com/more.html");
    snprintf(mf.next_result.content_type, sizeof mf.next_result.content_type,
             "text/html");

    send_key(app, TIKU_KEY_TAB, 0u);
    send_key(app, TIKU_KEY_RETURN, 0u);
    CHECK(mf.start_count == 2);
    CHECK(strcmp(mf.last_url.path, "/more.html") == 0);
    surface_browser_app.tick(app, 600000);
    surface_browser_app.tick(app, 800000);

    /* 5. Click Back button -> fetches previous URL https://example.com/. */
    send_click(app, 20, 20);
    CHECK(mf.start_count == 3);
    CHECK(strcmp(mf.last_url.path, "/") == 0);

    /* 6. While loading, click Stop button -> cancels active request. */
    mf.hold_loading = 1;
    send_click(app, 90, 20); /* Reload/Stop button */
    CHECK(mf.cancel_count >= 1);
    mf.hold_loading = 0;

    /* 7. Plain-text response wraps safely without crashing. */
    memset(&mf.next_result, 0, sizeof mf.next_result);
    mf.next_result.state = SURFACE_BROWSER_FETCH_DONE;
    mf.next_result.status_code = 200u;
    mf.next_result.is_tls = 0u;
    mf.next_result.body = "plain <text> & line 2\n";
    mf.next_result.body_len = 22u;
    snprintf(mf.next_result.final_url, sizeof mf.next_result.final_url,
             "http://info.cern.ch/readme.txt");
    snprintf(mf.next_result.content_type, sizeof mf.next_result.content_type,
             "text/plain");
    send_click(app, 320, 20);
    send_text(app, "http://info.cern.ch/readme.txt");
    send_key(app, TIKU_KEY_RETURN, 0u);
    surface_browser_app.tick(app, 1000000);
    surface_browser_app.tick(app, 1200000);

    /* 7b. RSS/Atom feed response auto-renders into readable HTML stories. */
    {
        static const char rss_body[] =
            "<?xml version=\"1.0\"?><rss version=\"2.0\"><channel>"
            "<title>Test Wire</title>"
            "<item><title>Story One</title><link>https://example.com/1</link>"
            "<description>First item summary.</description></item>"
            "<item><title>Story Two</title><link>https://example.com/2</link>"
            "<description>Second item summary.</description></item>"
            "</channel></rss>";
        memset(&mf.next_result, 0, sizeof mf.next_result);
        mf.next_result.state = SURFACE_BROWSER_FETCH_DONE;
        mf.next_result.status_code = 200u;
        mf.next_result.is_tls = 1u;
        mf.next_result.body = rss_body;
        mf.next_result.body_len = (uint32_t)strlen(rss_body);
        snprintf(mf.next_result.final_url, sizeof mf.next_result.final_url,
                 "https://example.com/rss.xml");
        snprintf(mf.next_result.content_type, sizeof mf.next_result.content_type,
                 "application/rss+xml");
        surface_browser_open_url("https://example.com/rss.xml");
        surface_browser_app.tick(app, 1300000);
        surface_browser_app.tick(app, 1450000);
        CHECK(surface_browser_is_loading() == 0);
    }

    /* 8. Error response renders clean error page. */
    memset(&mf.next_result, 0, sizeof mf.next_result);
    mf.next_result.state = SURFACE_BROWSER_FETCH_ERROR;
    snprintf(mf.next_result.error, sizeof mf.next_result.error,
             "Wi-Fi offline - open Settings > Network");
    send_click(app, 320, 20);
    send_text(app, "https://text.npr.org/");
    send_key(app, TIKU_KEY_RETURN, 0u);
    surface_browser_app.tick(app, 1600000);
    surface_browser_app.tick(app, 1800000);

    /* 9. Live surface_browser_open_url navigates an already-open browser. */
    {
        int before = mf.start_count;
        surface_browser_open_url("http://info.cern.ch/");
        CHECK(mf.start_count == before + 1);
        CHECK(mf.last_url.scheme == SURFACE_BROWSER_SCHEME_HTTP);
        CHECK(strcmp(mf.last_url.host, "info.cern.ch") == 0);
        CHECK(surface_browser_is_loading() == 1);
    }

    /* 10. Close event cancels and returns 1. */
    {
        tiku_event_t ev;
        memset(&ev, 0, sizeof ev);
        ev.type = TIKU_EVENT_CLOSE;
        CHECK(surface_browser_app.event(app, &ev) == 1);
    }

    surface_browser_app.stop(app);
    CHECK(surface_browser_is_loading() == 0);

    /* 11. Pending URL queued before launch opens directly on start(). */
    {
        void *app2 = NULL;
        int before = mf.start_count;
        surface_browser_open_url("https://lite.cnn.com/");
        CHECK(surface_browser_app.start(&app2, &svc) == 0);
        CHECK(mf.start_count == before + 1);
        CHECK(strcmp(mf.last_url.host, "lite.cnn.com") == 0);
        surface_browser_app.stop(app2);
    }

    surface_browser_set_fetch_ops(NULL, NULL);
    free(hc.px);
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

    test_url_parser();
    test_http_parser();
    test_browser_ui(render_dir);

    printf("test_browser: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
