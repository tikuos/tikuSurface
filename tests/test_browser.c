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
    size_t                         read_off;      /* body bytes handed over */
    size_t                         read_piece;    /* bytes per read, 0 for 61 */
    int                            hold_loading;
} mock_fetch_t;

static uint32_t mock_start(void *ctx, const surface_browser_url_t *url)
{
    mock_fetch_t *m = ctx;
    m->start_count++;
    m->last_url = *url;
    m->last_id = ++m->next_id;
    m->poll_step = 0;
    m->read_off = 0u;
    return m->last_id;
}

/* The body of next_result, a piece at a time, once the request is done. */
static size_t mock_read(void *ctx, uint32_t req_id, uint8_t *buf, size_t cap)
{
    mock_fetch_t *m = ctx;
    size_t piece = m->read_piece ? m->read_piece : 61u;
    size_t left;

    if (req_id != m->last_id || m->poll_step < 2 ||
        m->next_result.state != SURFACE_BROWSER_FETCH_DONE ||
        m->next_result.body == NULL) {
        return 0u;
    }
    left = (size_t)m->next_result.body_len - m->read_off;
    if (piece > left) piece = left;
    if (piece > cap) piece = cap;
    memcpy(buf, m->next_result.body + m->read_off, piece);
    m->read_off += piece;
    return piece;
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
    out->body = NULL;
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
    ops.read = mock_read;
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
/* SEARCH                                                                    */
/*---------------------------------------------------------------------------*/

static int searches(const char *input, const char *want)
{
    char out[SURFACE_BROWSER_URL_MAX];
    surface_browser_url_t u;

    memset(out, 'x', sizeof out);
    if (!surface_browser_search_url(input, out, sizeof out)) return 0;
    if (strcmp(out, want) != 0) {
        printf("  search for [%s] gives [%s]\n", input, out);
        return 0;
    }
    return surface_browser_url_parse(out, &u) &&
           u.scheme == SURFACE_BROWSER_SCHEME_HTTPS &&
           strcmp(u.host, "html.duckduckgo.com") == 0;
}

static int is_address(const char *input)
{
    char out[SURFACE_BROWSER_URL_MAX] = "untouched";

    return !surface_browser_search_url(input, out, sizeof out) &&
           strcmp(out, "untouched") == 0;
}

static int leads_to(const char *href, const char *want)
{
    char out[SURFACE_BROWSER_URL_MAX];

    return surface_browser_search_target(href, out, sizeof out) &&
           strcmp(out, want) == 0;
}

static int leads_nowhere(const char *href)
{
    char out[SURFACE_BROWSER_URL_MAX];

    return !surface_browser_search_target(href, out, sizeof out);
}

static void test_search(void)
{
    char words[600], out[SURFACE_BROWSER_URL_MAX], small[40];
    surface_browser_url_t u;

    /* Addresses are left alone. */
    CHECK(is_address("example.com"));
    CHECK(is_address("  text.npr.org  "));
    CHECK(is_address("https://example.com/a b"));
    CHECK(is_address("HTTP://intranet/"));
    CHECK(is_address("about:home"));
    CHECK(is_address("localhost"));
    CHECK(is_address("LocalHost:8080/x"));
    CHECK(is_address("192.168.1.1"));
    CHECK(is_address("node.js"));
    CHECK(is_address(""));
    CHECK(is_address("   "));
    CHECK(is_address("?"));
    CHECK(is_address("?  "));
    CHECK(!surface_browser_search_url(NULL, out, sizeof out));
    CHECK(!surface_browser_search_url("tiku os", NULL, sizeof out));

    /* Words are searched for. */
    CHECK(searches("tiku os", "https://html.duckduckgo.com/html/?q=tiku+os"));
    CHECK(searches("weather", "https://html.duckduckgo.com/html/?q=weather"));
    CHECK(searches("  what is c++?\t", "https://html.duckduckgo.com/html/?q=what+is+c%2B%2B%3F"));
    CHECK(searches("example.com news", "https://html.duckduckgo.com/html/?q=example.com+news"));
    CHECK(searches("example.com/a b", "https://html.duckduckgo.com/html/?q=example.com%2Fa+b"));
    CHECK(searches("?example.com", "https://html.duckduckgo.com/html/?q=example.com"));
    CHECK(searches("? a_b-c~d", "https://html.duckduckgo.com/html/?q=a_b-c~d"));
    CHECK(searches("localhosts", "https://html.duckduckgo.com/html/?q=localhosts"));
    CHECK(searches("intranet:8080", "https://html.duckduckgo.com/html/?q=intranet%3A8080"));
    CHECK(searches("caf\xc3\xa9 & \"tea\"/2",
                   "https://html.duckduckgo.com/html/?q=caf%C3%A9+%26+%22tea%22%2F2"));

    /* Words past the path limit are cut between two of their bytes'
     * encodings: the address parses, and its path is full to the limit. */
    memset(words, 'a', sizeof words - 1u);
    words[sizeof words - 1u] = '\0';
    words[1] = ' ';
    CHECK(surface_browser_search_url(words, out, sizeof out) == 1);
    CHECK(surface_browser_url_parse(out, &u) == 1);
    CHECK(strlen(u.path) == SURFACE_BROWSER_PATH_MAX - 1u);
    memset(words, '%', sizeof words - 1u);
    words[1] = ' ';
    CHECK(surface_browser_search_url(words, out, sizeof out) == 1);
    CHECK(surface_browser_url_parse(out, &u) == 1);
    /* "/html/?q=" and "%25+" leave 242 bytes: 80 whole encodings. */
    CHECK(strlen(u.path) == 9u + 4u + 80u * 3u);
    CHECK(strcmp(u.path + strlen(u.path) - 6u, "%25%25") == 0);

    /* An output too small for the search address takes nothing. */
    CHECK(surface_browser_search_url("tiku os", small, 39u) == 0);
    CHECK(surface_browser_search_url("tiku os", small, 40u) == 1);
    CHECK(strcmp(small, "https://html.duckduckgo.com/html/?q=tik") == 0);

    /* A result link leads to the address in its uddg parameter. */
    CHECK(leads_to("//duckduckgo.com/l/?uddg=https%3A%2F%2Fen.wikipedia.org%2Fwiki%2FX&rut=0369",
                   "https://en.wikipedia.org/wiki/X"));
    CHECK(leads_to("https://duckduckgo.com/l/?uddg=http%3a%2f%2fexample.org%2Fa%3Fb%3D1%26c%3D2",
                   "http://example.org/a?b=1&c=2"));
    CHECK(leads_to("HTTP://DuckDuckGo.com/l/?rut=1&uddg=https://example.org/#top",
                   "https://example.org/"));
    CHECK(leads_to("//duckduckgo.com/l/?kh=1&uddg=https%3A%2F%2Fexample.org%2F%25",
                   "https://example.org/%"));
    CHECK(leads_nowhere("//duckduckgo.com/l/?rut=1"));
    CHECK(leads_nowhere("//duckduckgo.com/l/?xuddg=https%3A%2F%2Fexample.org%2F"));
    CHECK(leads_nowhere("//duckduckgo.com/l/?uddg=javascript%3Aalert(1)"));
    CHECK(leads_nowhere("//duckduckgo.com/l/?uddg=https%3A%2F%2Fexample.org%2F%0Ax"));
    CHECK(leads_nowhere("//duckduckgo.com/l/?uddg="));
    CHECK(leads_nowhere("//duckduckgo.com/html/?uddg=https%3A%2F%2Fexample.org%2F"));
    CHECK(leads_nowhere("//example.org/l/?uddg=https%3A%2F%2Fexample.org%2F"));
    CHECK(leads_nowhere("/l/?uddg=https%3A%2F%2Fexample.org%2F"));
    CHECK(leads_nowhere("duckduckgo.com/l/?uddg=https%3A%2F%2Fexample.org%2F"));
    CHECK(leads_nowhere("/duckduckgo.com/l/?uddg=https%3A%2F%2Fexample.org%2F"));
    CHECK(leads_nowhere("https:duckduckgo.com/l/?uddg=https%3A%2F%2Fexample.org%2F"));
    CHECK(leads_nowhere("ftp://duckduckgo.com/l/?uddg=https%3A%2F%2Fexample.org%2F"));
    CHECK(leads_nowhere("https://example.org/"));
    CHECK(leads_nowhere(""));
    CHECK(!surface_browser_search_target(NULL, out, sizeof out));
    CHECK(surface_browser_search_target("//duckduckgo.com/l/?uddg=https%3A%2F%2Fa.io%2F",
                                        small, 14u) == 1);
    CHECK(strcmp(small, "https://a.io/") == 0);
    CHECK(surface_browser_search_target("//duckduckgo.com/l/?uddg=https%3A%2F%2Fa.io%2F",
                                        small, 13u) == 0);
}

/*---------------------------------------------------------------------------*/
/* PAGE COLLECTION                                                           */
/*---------------------------------------------------------------------------*/

/* A transport whose body arrives a step at a time. */
typedef struct {
    uint32_t    id;
    const char *body;
    size_t      len;
    size_t      step;        /* body bytes that arrive with each poll; 0: all */
    size_t      arrived;
    size_t      taken;
    size_t      withheld;    /* bytes counted as received and never handed over */
    const char *type;
    int         fail;        /* the request ends in an error */
    int         no_bytes;    /* read() hands nothing over */
    int         any_id;      /* poll and read answer for an id not started */
    int         starts, polls, cancels, reads;
    uint32_t    cancelled_id;
} stream_t;

static uint32_t stream_start(void *ctx, const surface_browser_url_t *url)
{
    stream_t *t = ctx;

    (void)url;
    t->starts++;
    t->arrived = t->taken = 0u;
    t->polls = 0;
    return ++t->id;
}

static void stream_poll(void *ctx, uint32_t req_id,
                        surface_browser_fetch_status_t *out)
{
    stream_t *t = ctx;

    memset(out, 0, sizeof *out);
    out->req_id = req_id;
    if (req_id != t->id && !t->any_id) return;
    t->polls++;
    if (t->polls == 1) {
        out->state = SURFACE_BROWSER_FETCH_CONNECT;
        return;
    }
    if (t->fail) {
        out->state = SURFACE_BROWSER_FETCH_ERROR;
        snprintf(out->error, sizeof out->error, "request timeout");
        return;
    }
    t->arrived += t->step ? t->step : t->len;
    if (t->arrived > t->len) t->arrived = t->len;
    out->state = t->arrived == t->len ? SURFACE_BROWSER_FETCH_DONE
                                      : SURFACE_BROWSER_FETCH_READING;
    out->body_len = (uint32_t)(t->arrived +
        (out->state == SURFACE_BROWSER_FETCH_DONE ? t->withheld : 0u));
    out->status_code = 200u;
    out->is_tls = 1u;
    snprintf(out->content_type, sizeof out->content_type, "%s", t->type);
    snprintf(out->final_url, sizeof out->final_url, "https://example.com/final");
}

static size_t stream_read(void *ctx, uint32_t req_id, uint8_t *buf, size_t cap)
{
    stream_t *t = ctx;
    size_t n = t->arrived - t->taken;

    if ((req_id != t->id && !t->any_id) || t->no_bytes) return 0u;
    t->reads++;
    if (n > cap) n = cap;
    memcpy(buf, t->body + t->taken, n);
    t->taken += n;
    return n;
}

static void stream_cancel(void *ctx, uint32_t req_id)
{
    stream_t *t = ctx;

    t->cancels++;
    t->cancelled_id = req_id;
}

static const surface_browser_fetch_ops_t stream_ops = {
    stream_start, stream_poll, stream_cancel, stream_read
};

/** @brief Start a fetch on @p t and poll it to its end.  @return its id. */
static uint32_t fetch_all(stream_t *t, surface_browser_fetch_status_t *fs)
{
    surface_browser_url_t u;
    uint32_t id;

    CHECK(surface_browser_url_parse("https://example.com/", &u) == 1);
    id = surface_browser_fetch_start(&u);
    for (int i = 0; i < 100000; i++) {
        surface_browser_fetch_poll(id, fs);
        if (fs->state == SURFACE_BROWSER_FETCH_DONE ||
            fs->state == SURFACE_BROWSER_FETCH_ERROR) {
            break;
        }
        CHECK(fs->body == NULL);
    }
    return id;
}

/** @brief @p n bytes: @p head, then @p unit repeated, then @p tail. */
static char *long_body(const char *head, const char *unit, size_t n, const char *tail)
{
    size_t h = strlen(head), u = strlen(unit), t = strlen(tail);
    char *s = malloc(n + 1u);

    memcpy(s, head, h);
    for (size_t i = h; i < n - t; i++) s[i] = unit[(i - h) % u];
    memcpy(s + n - t, tail, t + 1u);
    return s;
}

static void test_page_collection(void)
{
    stream_t t;
    surface_browser_fetch_status_t fs, again;
    uint32_t id;
    char *body;

    memset(&t, 0, sizeof t);
    t.type = "text/html";
    surface_browser_set_fetch_ops(&stream_ops, &t);

    /* A page whose text follows 200 KB of script is whole. */
    body = long_body("<html><head><script>", "var a = 1; ", 200000u,
                     "</script></head><body><p data-x=1>the text</p></body></html>");
    t.body = body;
    t.len = strlen(body);
    t.step = 3001u;
    id = fetch_all(&t, &fs);
    CHECK(fs.state == SURFACE_BROWSER_FETCH_DONE && fs.truncated == 0u);
    CHECK(fs.raw_len == 200000u && fs.status_code == 200u && fs.is_tls == 1u);
    CHECK(strcmp(fs.content_type, "text/html") == 0);
    CHECK(strcmp(fs.final_url, "https://example.com/final") == 0);
    CHECK(fs.body != NULL &&
          strcmp(fs.body, "<html><head></head><body><p>the text</p></body></html>") == 0);
    CHECK(fs.body_len == strlen(fs.body));
    CHECK(t.cancels == 0);
    /* The finished page is reported again without asking the transport. */
    {
        int polls = t.polls;

        surface_browser_fetch_poll(id, &again);
        CHECK(again.state == SURFACE_BROWSER_FETCH_DONE && again.body == fs.body &&
              again.body_len == fs.body_len && again.raw_len == fs.raw_len);
        CHECK(t.polls == polls);
    }
    /* A cut shortens it and marks it; a longer cut does nothing. */
    surface_browser_fetch_cut(id, 1000u);
    surface_browser_fetch_cut(id, fs.body_len);
    surface_browser_fetch_poll(id, &again);
    CHECK(again.body_len == fs.body_len && again.truncated == 0u);
    surface_browser_fetch_cut(id + 1u, 6u);
    surface_browser_fetch_cut(0u, 6u);
    surface_browser_fetch_poll(id, &again);
    CHECK(again.body_len == fs.body_len && again.truncated == 0u);
    surface_browser_fetch_cut(id, 6u);
    surface_browser_fetch_poll(id, &again);
    CHECK(again.body_len == 6u && again.truncated == 1u && strcmp(again.body, "<html>") == 0);
    /* Released, it is the transport's to report. */
    surface_browser_fetch_release(id + 1u);
    surface_browser_fetch_poll(id, &again);
    CHECK(again.body != NULL);
    surface_browser_fetch_release(id);
    surface_browser_fetch_poll(id, &again);
    CHECK(again.body == NULL);
    free(body);

    /* The same split another way gives the same page. */
    body = long_body("<p>a</p><!--", " c ", 70000u, "--><p title=t>b</p>");
    t.body = body;
    t.len = strlen(body);
    for (size_t step = 0u; step <= 5000u; step += 997u) {
        t.step = step;
        id = fetch_all(&t, &fs);
        CHECK(fs.state == SURFACE_BROWSER_FETCH_DONE && fs.raw_len == 70000u);
        CHECK(fs.body != NULL && strcmp(fs.body, "<p>a</p><p>b</p>") == 0);
        surface_browser_fetch_release(id);
    }
    free(body);

    /* A page that fills the limit ends the request there. */
    body = long_body("<p>", "word ", SURFACE_BROWSER_PAGE_MAX + 50000u, "</p>");
    t.body = body;
    t.len = strlen(body);
    t.step = 8000u;
    t.cancels = 0;
    id = fetch_all(&t, &fs);
    CHECK(fs.state == SURFACE_BROWSER_FETCH_DONE && fs.truncated == 1u);
    CHECK(fs.body_len == SURFACE_BROWSER_PAGE_MAX && strlen(fs.body) == fs.body_len);
    CHECK(memcmp(fs.body, body, SURFACE_BROWSER_PAGE_MAX) == 0);
    CHECK(t.cancels == 1 && t.cancelled_id == id);
    CHECK(t.arrived < t.len);
    surface_browser_fetch_release(id);
    /* One byte under the limit is whole; at the limit too. */
    for (size_t len = SURFACE_BROWSER_PAGE_MAX - 1u; len <= SURFACE_BROWSER_PAGE_MAX + 1u; len++) {
        body[len] = '\0';
        t.len = len;
        t.step = 0u;
        t.cancels = 0;
        id = fetch_all(&t, &fs);
        CHECK(fs.state == SURFACE_BROWSER_FETCH_DONE);
        CHECK(fs.truncated == (len > SURFACE_BROWSER_PAGE_MAX));
        CHECK(fs.body_len == (len > SURFACE_BROWSER_PAGE_MAX ? SURFACE_BROWSER_PAGE_MAX : len));
        /* A finished response cut short is given up too: the transport
         * holds the bytes that were not read. */
        CHECK(t.cancels == (len > SURFACE_BROWSER_PAGE_MAX));
        surface_browser_fetch_release(id);
        body[len] = 'w';
    }
    free(body);

    /* Text that is not HTML is taken as it is, to the same limit. */
    body = long_body("<script>x</script> <!-- c -->", "line\n",
                     SURFACE_BROWSER_PAGE_MAX + 10u, "");
    t.body = body;
    t.len = strlen(body);
    t.type = "text/plain";
    t.step = 50000u;
    t.cancels = 0;
    id = fetch_all(&t, &fs);
    CHECK(fs.truncated == 1u && fs.body_len == SURFACE_BROWSER_PAGE_MAX);
    CHECK(memcmp(fs.body, body, SURFACE_BROWSER_PAGE_MAX) == 0);
    CHECK(t.cancels == 1 && t.arrived == t.len);
    surface_browser_fetch_release(id);
    t.type = "application/json";
    t.len = 40u;
    t.step = 0u;
    id = fetch_all(&t, &fs);
    CHECK(fs.truncated == 0u && fs.body_len == 40u && memcmp(fs.body, body, 40u) == 0);
    surface_browser_fetch_release(id);
    /* HTML by its type, by XHTML's, and with no type at all. */
    t.type = "application/xhtml+xml";
    id = fetch_all(&t, &fs);
    CHECK(fs.body_len == 12u && strcmp(fs.body, " line\nline\nl") == 0);
    surface_browser_fetch_release(id);
    t.type = "";
    id = fetch_all(&t, &fs);
    CHECK(fs.body_len == 12u);
    surface_browser_fetch_release(id);
    t.type = "TEXT/HTML";
    id = fetch_all(&t, &fs);
    CHECK(fs.body_len == 12u);
    surface_browser_fetch_release(id);
    free(body);

    /* A feed sent as HTML keeps its link elements: it is not reduced,
     * whether its first bytes come in one read or a byte at a time. */
    {
        static const char feed[] =
            "<?xml version=\"1.0\"?><!-- wire --><rss version=\"2.0\"><channel>"
            "<item><title>One</title><link>https://example.com/1</link></item>"
            "</channel></rss>";

        t.type = "text/html";
        t.body = feed;
        t.len = sizeof feed - 1u;
        for (size_t step = 0u; step <= 1u; step++) {
            t.step = step;
            id = fetch_all(&t, &fs);
            CHECK(fs.body_len == sizeof feed - 1u && strcmp(fs.body, feed) == 0);
            surface_browser_fetch_release(id);
        }
    }
    /* The feed is looked for in the first 512 bytes. */
    {
        char probe[700];

        memset(probe, ' ', sizeof probe);
        memcpy(probe + 508, "<rss", 4u);
        CHECK(surface_browser_looks_like_feed(probe, sizeof probe) == 1);
        CHECK(surface_browser_looks_like_feed(probe, 511u) == 0);
        memcpy(probe + 508, " <RSS ", 6u);
        CHECK(surface_browser_looks_like_feed(probe, sizeof probe) == 0);
        memcpy(probe, "<Feed xmlns", 11u);
        CHECK(surface_browser_looks_like_feed(probe, sizeof probe) == 1);
        CHECK(surface_browser_looks_like_feed(probe, 11u) == 0);
        CHECK(surface_browser_looks_like_feed(probe, 12u) == 1);
        memcpy(probe, "<rdf:RDF><channel>", 18u);
        CHECK(surface_browser_looks_like_feed(probe, 18u) == 1);
        CHECK(surface_browser_looks_like_feed("<html><body>plain</body>", 24u) == 0);
        CHECK(surface_browser_looks_like_feed(NULL, 24u) == 0);
    }
    body = long_body("<p>", "x", 600u, "</p><rss><link>l</link></rss>");
    t.body = body;
    t.len = strlen(body);
    t.step = 100u;
    id = fetch_all(&t, &fs);
    CHECK(strstr(fs.body, "<rss>l</link></rss>") != NULL);
    surface_browser_fetch_release(id);
    free(body);

    /* A NUL byte in the body is a space in the page. */
    {
        static const char holed[] = "<p>a\0b</p>\0";

        t.body = holed;
        t.len = sizeof holed - 1u;
        t.step = 0u;
        id = fetch_all(&t, &fs);
        CHECK(fs.body_len == 11u && strcmp(fs.body, "<p>a b</p> ") == 0);
        surface_browser_fetch_release(id);
    }

    /* A response with no body has no page. */
    t.len = 0u;
    id = fetch_all(&t, &fs);
    CHECK(fs.state == SURFACE_BROWSER_FETCH_DONE && fs.body == NULL &&
          fs.body_len == 0u && fs.raw_len == 0u && fs.truncated == 0u);
    surface_browser_fetch_release(id);

    /* A body with more script than the raw limit is cut there. */
    body = long_body("<p>seen</p><script>", "var a; ", SURFACE_BROWSER_RAW_MAX + 70000u,
                     "</script><p>unseen</p>");
    t.body = body;
    t.len = strlen(body);
    t.step = 300000u;
    t.cancels = 0;
    id = fetch_all(&t, &fs);
    CHECK(fs.state == SURFACE_BROWSER_FETCH_DONE && fs.truncated == 1u);
    CHECK(fs.raw_len == SURFACE_BROWSER_RAW_MAX && strcmp(fs.body, "<p>seen</p>") == 0);
    CHECK(t.cancels == 1);
    surface_browser_fetch_release(id);
    free(body);
    /* The bytes up to that limit are in the page, and none past it. */
    body = long_body("<script>", "var a; ", SURFACE_BROWSER_RAW_MAX + 4u,
                     "</script><p>near</p>past");
    t.body = body;
    t.len = strlen(body);
    id = fetch_all(&t, &fs);
    CHECK(fs.truncated == 1u && fs.raw_len == SURFACE_BROWSER_RAW_MAX);
    CHECK(strcmp(fs.body, "<p>near</p>") == 0);
    surface_browser_fetch_release(id);
    free(body);

    /* Body bytes the transport received and did not hand over mark the
     * page cut. */
    t.body = "<p>part</p>";
    t.len = 11u;
    t.step = 0u;
    t.withheld = 5u;
    id = fetch_all(&t, &fs);
    CHECK(fs.truncated == 1u && fs.raw_len == 11u && strcmp(fs.body, "<p>part</p>") == 0);
    surface_browser_fetch_release(id);
    t.withheld = 0u;
    t.no_bytes = 1;
    id = fetch_all(&t, &fs);
    CHECK(fs.state == SURFACE_BROWSER_FETCH_DONE && fs.truncated == 1u &&
          fs.body == NULL && fs.body_len == 0u);
    surface_browser_fetch_release(id);
    t.no_bytes = 0;

    /* An error is the transport's; the next request is not marked by it. */
    t.fail = 1;
    id = fetch_all(&t, &fs);
    CHECK(fs.state == SURFACE_BROWSER_FETCH_ERROR && fs.body == NULL);
    CHECK(strcmp(fs.error, "request timeout") == 0);
    t.fail = 0;
    id = fetch_all(&t, &fs);
    CHECK(fs.state == SURFACE_BROWSER_FETCH_DONE && fs.truncated == 0u &&
          strcmp(fs.body, "<p>part</p>") == 0);

    /* A status asked for under another id takes no bytes of the page
     * being read. */
    surface_browser_fetch_release(id);
    {
        surface_browser_url_t u;

        CHECK(surface_browser_url_parse("https://example.com/", &u) == 1);
        id = surface_browser_fetch_start(&u);
        t.any_id = 1;
        for (int i = 0; i < 3; i++) surface_browser_fetch_poll(id + 9u, &again);
        CHECK(again.state == SURFACE_BROWSER_FETCH_DONE && again.body == NULL);
        CHECK(t.reads == 0 || t.taken == 0u);
        t.any_id = 0;
        surface_browser_fetch_poll(id, &fs);
        CHECK(fs.state == SURFACE_BROWSER_FETCH_DONE && fs.body != NULL &&
              strcmp(fs.body, "<p>part</p>") == 0);
    }

    /* A start gives up the page before it, and a cancel the page of its
     * request; another request's status carries no page. */
    {
        surface_browser_url_t u;
        uint32_t next;

        CHECK(surface_browser_url_parse("https://example.com/", &u) == 1);
        next = surface_browser_fetch_start(&u);
        CHECK(next != id);
        surface_browser_fetch_poll(id, &again);
        CHECK(again.body == NULL && again.state == SURFACE_BROWSER_FETCH_IDLE);
        for (int i = 0; i < 3; i++) surface_browser_fetch_poll(next, &fs);
        CHECK(fs.state == SURFACE_BROWSER_FETCH_DONE && fs.body != NULL);
        t.cancels = 0;
        surface_browser_fetch_cancel(next);
        CHECK(t.cancels == 1 && t.cancelled_id == next);
        surface_browser_fetch_poll(next, &again);
        CHECK(again.body == NULL);
    }

    /* A transport with no read hands no body over. */
    {
        surface_browser_fetch_ops_t blind = stream_ops;

        blind.read = NULL;
        surface_browser_set_fetch_ops(&blind, &t);
        id = fetch_all(&t, &fs);
        CHECK(fs.state == SURFACE_BROWSER_FETCH_DONE && fs.body == NULL &&
              fs.truncated == 1u);
    }
    surface_browser_set_fetch_ops(NULL, NULL);
}

/*---------------------------------------------------------------------------*/
/* PAGES IN THE WINDOW                                                       */
/*---------------------------------------------------------------------------*/

static int page_has(const char *needle)
{
    surface_browser_page_t page;
    size_t n = strlen(needle);

    if (!surface_browser_page(&page)) return 0;
    for (int at = 0; at + (int)n <= page.text_len; at++) {
        if (memcmp(page.text + at, needle, n) == 0) return 1;
    }
    return 0;
}

static int status_has(const char *needle)
{
    surface_browser_page_t page;

    return surface_browser_page(&page) && strstr(page.status, needle) != NULL;
}

/** @brief Open @p address in the window and tick until the fetch ends. */
static void browse(void *app, const char *address, int64_t *now)
{
    surface_browser_open_url(address);
    for (int i = 0; i < 2000 && surface_browser_is_loading(); i++) {
        *now += 150000;
        surface_browser_app.tick(app, *now);
    }
    CHECK(surface_browser_is_loading() == 0);
}

static void test_browser_pages(void)
{
    host_ctx_t hc;
    stream_t t;
    tiku_app_services_t svc;
    surface_browser_page_t page;
    mock_fetch_t mf;
    surface_browser_fetch_ops_t ops;
    void *app = NULL;
    int64_t now = 0;
    char *body;

    memset(&hc, 0, sizeof hc);
    memset(&t, 0, sizeof t);
    memset(&svc, 0, sizeof svc);
    memset(&mf, 0, sizeof mf);
    memset(&ops, 0, sizeof ops);
    svc.ctx = &hc;
    svc.open_drawn = h_open_drawn;
    svc.redraw = h_redraw;
    svc.sizeable = h_sizeable;
    t.type = "text/html";
    surface_browser_set_fetch_ops(&stream_ops, &t);
    tiku_theme_set(NULL);

    CHECK(surface_browser_page(&page) == 0);
    CHECK(surface_browser_page(NULL) == 0);
    CHECK(surface_browser_app.start(&app, &svc) == 0);
    CHECK(surface_browser_page(&page) == 1);
    CHECK(strcmp(page.address, "about:home") == 0 && page.loading == 0);
    CHECK(page_has("words of a search") && page.links == 7);

    /* The text behind 200 KB of script and style is shown, and the status
     * line gives the bytes received. */
    body = long_body("<html><head><style>", "p{color:red} ", 150000u, "</style><script>");
    {
        char *rest = long_body("", "var a; ", 50000u,
                               "</script></head><body><h1>Headlines</h1>"
                               "<p>First story.</p><a href=\"/more\">More</a></body></html>");
        char *both = malloc(200001u);

        memcpy(both, body, 150000u);
        memcpy(both + 150000u, rest, 50001u);
        free(rest);
        free(body);
        body = both;
    }
    t.body = body;
    t.len = 200000u;
    t.step = 30000u;
    browse(app, "https://example.com/", &now);
    CHECK(surface_browser_page(&page) == 1);
    CHECK(page_has("Headlines") && page_has("First story.") && page.links == 1);
    CHECK(!page_has("var a;") && !page_has("color:red"));
    CHECK(strcmp(page.status, "HTTPS 200 - 195.3 KB") == 0);
    CHECK(strcmp(page.address, "https://example.com/final") == 0);
    free(body);

    /* While the body arrives the status line counts it. */
    body = long_body("<p>", "word ", 100000u, "</p>");
    t.body = body;
    t.len = 100000u;
    t.step = 20480u;
    surface_browser_open_url("https://example.com/slow");
    now += 150000;
    surface_browser_app.tick(app, now);
    CHECK(status_has("Connecting to example.com..."));
    now += 150000;
    surface_browser_app.tick(app, now);
    CHECK(strcmp((surface_browser_page(&page), page.status),
                 "Reading example.com... 20.0 KB") == 0);
    now += 150000;
    surface_browser_app.tick(app, now);
    CHECK(status_has("Reading example.com... 40.0 KB") && page.loading == 1);
    browse(app, "https://example.com/slow", &now);
    CHECK(strcmp((surface_browser_page(&page), page.status), "HTTPS 200 - 97.6 KB") == 0);
    free(body);

    /* A page of prose near the limit is shown whole. */
    body = long_body("<p>start ", "word ", 250000u, " end</p>");
    t.body = body;
    t.len = strlen(body);
    t.step = 0u;
    browse(app, "https://example.com/prose", &now);
    CHECK(page_has("start word") && page_has(" end"));
    CHECK(strcmp((surface_browser_page(&page), page.status), "HTTPS 200 - 244.1 KB") == 0);
    free(body);

    /* A page past the limit is shown to the limit and marked. */
    body = long_body("<p>start ", "word ", SURFACE_BROWSER_PAGE_MAX + 40000u, " end</p>");
    t.body = body;
    t.len = strlen(body);
    t.step = 60000u;
    t.cancels = 0;
    browse(app, "https://example.com/long", &now);
    CHECK(page_has("start word") && !page_has(" end"));
    CHECK(status_has("(truncated)") && t.cancels == 1);
    free(body);

    /* A page the document memory refuses whole is cut until it fits. */
    body = long_body("first", "x<br>", 260000u, "");
    t.body = body;
    t.len = strlen(body);
    t.step = 0u;
    browse(app, "https://example.com/dense", &now);
    CHECK(page_has("first") && !page_has("Page Too Large"));
    CHECK(strcmp((surface_browser_page(&page), page.status),
                 "HTTPS 200 - 253.9 KB (truncated)") == 0);
    free(body);
    body = long_body("first", "<hr>", 260000u, "");
    t.body = body;
    t.len = strlen(body);
    browse(app, "https://example.com/rules", &now);
    CHECK(page_has("first") && !page_has("Page Too Large") && status_has("(truncated)"));
    free(body);

    /* Words in the address bar start a search. */
    t.body = "<p>Results</p><a href=\"//duckduckgo.com/l/?uddg=https%3A%2F%2Fexample.org"
             "%2Fa%3Fb%3D1&amp;rut=77\">A result</a>";
    t.len = strlen(t.body);
    {
        ops.start = mock_start;
        ops.poll = mock_poll;
        ops.cancel = mock_cancel;
        ops.read = mock_read;
        surface_browser_set_fetch_ops(&ops, &mf);
        mf.next_result.state = SURFACE_BROWSER_FETCH_DONE;
        mf.next_result.status_code = 200u;
        mf.next_result.is_tls = 1u;
        mf.next_result.body = t.body;
        mf.next_result.body_len = (uint32_t)t.len;
        snprintf(mf.next_result.content_type, sizeof mf.next_result.content_type, "text/html");

        send_click(app, 320, 20);
        send_text(app, "tiku os & c++");
        send_key(app, TIKU_KEY_RETURN, 0u);
        CHECK(mf.start_count == 1);
        CHECK(mf.last_url.scheme == SURFACE_BROWSER_SCHEME_HTTPS);
        CHECK(strcmp(mf.last_url.host, "html.duckduckgo.com") == 0);
        CHECK(strcmp(mf.last_url.path, "/html/?q=tiku+os+%26+c%2B%2B") == 0);
        now += 150000;
        surface_browser_app.tick(app, now);
        now += 150000;
        surface_browser_app.tick(app, now);
        CHECK(page_has("A result"));

        /* A result is opened at its own address. */
        send_key(app, TIKU_KEY_TAB, 0u);
        send_key(app, TIKU_KEY_RETURN, 0u);
        CHECK(mf.start_count == 2);
        CHECK(strcmp(mf.last_url.host, "example.org") == 0);
        CHECK(strcmp(mf.last_url.path, "/a?b=1") == 0);

        /* An address is opened as one. */
        send_click(app, 320, 20);
        send_text(app, "text.npr.org");
        send_key(app, TIKU_KEY_RETURN, 0u);
        CHECK(mf.start_count == 3 && strcmp(mf.last_url.host, "text.npr.org") == 0);
        CHECK(strcmp(mf.last_url.path, "/") == 0 || mf.last_url.path[0] == '\0');
    }

    surface_browser_app.stop(app);
    CHECK(surface_browser_page(&page) == 0);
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
    test_search();
    test_page_collection();
    test_browser_ui(render_dir);
    test_browser_pages();

    printf("test_browser: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
