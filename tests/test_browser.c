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
#include "browser_filter.h"
#include "browser_images.h"
#include "browser_styles.h"
#include "tiku_gfx.h"
#include "tiku_html_view.h"
#include "tiku_image.h"
#include "tiku_work.h"
#include "tiku_iconpaint.h"
#include "tiku_measure.h"
#include "tiku_remote.h"
#include "tiku_ui.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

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
    surface_browser_page_t page;

    for (int i = 0; i < 2000 && surface_browser_page(&page) && page.loading; i++) {
        *now += 150000;
        surface_browser_app.tick(app, *now);
    }
    CHECK(surface_browser_page(&page) == 1 && page.loading == 0);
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
/* PICTURES                                                                  */
/*---------------------------------------------------------------------------*/

/* The worker queue: jobs wait in a table until a test runs them. */
#define WORK_MAX 8

static struct {
    tiku_work_job_t job;
    int             used;
    int             cancelled;
} work[WORK_MAX];
static int work_posted, work_cancels, work_refuses;

int tiku_work_post(const tiku_work_job_t *job)
{
    if (work_refuses || job == NULL || job->run == NULL) return -1;
    for (int i = 0; i < WORK_MAX; i++) {
        if (work[i].used) continue;
        work[i].job = *job;
        work[i].used = 1;
        work[i].cancelled = 0;
        work_posted++;
        return 0;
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

    for (int i = 0; i < WORK_MAX; i++) {
        if (work[i].used && !work[i].cancelled && strcmp(work[i].job.key, key) == 0) {
            work[i].cancelled = 1;
            work_cancels++;
            n++;
        }
    }
    return n;
}

int tiku_work_cancelled(const void *ctx)
{
    for (int i = 0; i < WORK_MAX; i++) {
        if (work[i].used && work[i].job.ctx == ctx) return work[i].cancelled;
    }
    return 0;
}

/** @brief Run the waiting jobs as a worker and the loop's collection do:
 *         a cancelled job is freed without its run or its done.
 *  @param stale  run and finish the first job even when it was cancelled,
 *                as a worker does that had finished it before the cancel */
static int work_run(int stale)
{
    int ran = 0;

    for (int i = 0; i < WORK_MAX; i++) {
        tiku_work_job_t job = work[i].job;
        int cancelled = work[i].cancelled;

        if (!work[i].used) continue;
        if (stale || !cancelled) {
            job.run(job.ctx);
            if (job.done) job.done(job.ctx);
        }
        work[i].used = 0;
        if (job.free) job.free(job.ctx);
        ran++;
        if (stale) break;
    }
    return ran;
}

/** @brief A PNG of @p w by @p h pixels: @p left in its left half and
 *         @p right in its right half, each 0xAARRGGBB; the caller frees it. */
static uint8_t *make_png(int w, int h, uint32_t left, uint32_t right, size_t *len)
{
    uint32_t *px = malloc((size_t)w * (size_t)h * sizeof *px);
    char path[] = "/tmp/tikubrowser_test_XXXXXX";
    uint8_t *bytes = NULL;
    FILE *f;
    int fd = mkstemp(path);

    for (int i = 0; i < w * h; i++) px[i] = (i % w) < w / 2 ? left : right;
    if (fd >= 0) close(fd);
    if (fd >= 0 && tiku_png_write(path, px, w, h, 1) == 0 &&
        (f = fopen(path, "rb")) != NULL) {
        long size;

        fseek(f, 0, SEEK_END);
        size = ftell(f);
        fseek(f, 0, SEEK_SET);
        bytes = malloc((size_t)size);
        *len = fread(bytes, 1u, (size_t)size, f);
        fclose(f);
    }
    if (fd >= 0) unlink(path);
    free(px);
    return bytes;
}

/* 48 by 32 pixels, red in the left half and blue in the right. */
static const uint8_t small_jpeg[] = {
    0xff,0xd8,0xff,0xe0,0x00,0x10,0x4a,0x46,0x49,0x46,0x00,0x01,0x01,0x00,0x00,0x01,
    0x00,0x01,0x00,0x00,0xff,0xdb,0x00,0x43,0x00,0x0d,0x09,0x0a,0x0b,0x0a,0x08,0x0d,
    0x0b,0x0a,0x0b,0x0e,0x0e,0x0d,0x0f,0x13,0x20,0x15,0x13,0x12,0x12,0x13,0x27,0x1c,
    0x1e,0x17,0x20,0x2e,0x29,0x31,0x30,0x2e,0x29,0x2d,0x2c,0x33,0x3a,0x4a,0x3e,0x33,
    0x36,0x46,0x37,0x2c,0x2d,0x40,0x57,0x41,0x46,0x4c,0x4e,0x52,0x53,0x52,0x32,0x3e,
    0x5a,0x61,0x5a,0x50,0x60,0x4a,0x51,0x52,0x4f,0xff,0xdb,0x00,0x43,0x01,0x0e,0x0e,
    0x0e,0x13,0x11,0x13,0x26,0x15,0x15,0x26,0x4f,0x35,0x2d,0x35,0x4f,0x4f,0x4f,0x4f,
    0x4f,0x4f,0x4f,0x4f,0x4f,0x4f,0x4f,0x4f,0x4f,0x4f,0x4f,0x4f,0x4f,0x4f,0x4f,0x4f,
    0x4f,0x4f,0x4f,0x4f,0x4f,0x4f,0x4f,0x4f,0x4f,0x4f,0x4f,0x4f,0x4f,0x4f,0x4f,0x4f,
    0x4f,0x4f,0x4f,0x4f,0x4f,0x4f,0x4f,0x4f,0x4f,0x4f,0x4f,0x4f,0x4f,0x4f,0xff,0xc0,
    0x00,0x11,0x08,0x00,0x20,0x00,0x30,0x03,0x01,0x22,0x00,0x02,0x11,0x01,0x03,0x11,
    0x01,0xff,0xc4,0x00,0x15,0x00,0x01,0x01,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x05,0xff,0xc4,0x00,0x14,0x10,0x01,0x00,0x00,
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xff,0xc4,
    0x00,0x16,0x01,0x01,0x01,0x01,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x05,0x06,0x04,0xff,0xc4,0x00,0x19,0x11,0x01,0x00,0x03,0x01,0x01,
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x05,0x81,0xc1,0x42,
    0x43,0xff,0xda,0x00,0x0c,0x03,0x01,0x00,0x02,0x11,0x03,0x11,0x00,0x3f,0x00,0x8c,
    0x03,0x02,0xb8,0x4d,0x52,0x4d,0x3d,0x07,0xe9,0x5a,0x12,0x63,0x8b,0xc0,0x03,0xe1,
    0x54,0x80,0x41,0x2d,0x44,0xd5,0x24,0xd3,0xd0,0x7e,0x95,0xa1,0x26,0x38,0xbc,0x00,
    0x3e,0x15,0xff,0xd9,
};

/* A transport that answers each address with what a table holds for it. */
enum { SITE_ERROR = 1, SITE_REFUSED, SITE_FORGOTTEN };

typedef struct {
    const char    *tail;     /* the end of the address it answers */
    const uint8_t *body;
    size_t         len;
    const char    *type;
    unsigned       code;     /* 0 is 200 */
    int            fault;    /* SITE_* or 0 */
} site_page_t;

typedef struct {
    site_page_t page[24];
    int         pages;
    uint32_t    id;
    int         at;          /* page of the request under way, or -1 */
    size_t      taken;
    char        asked[32][SURFACE_BROWSER_URL_MAX];
    int         starts, cancels;
    uint32_t    cancelled_id;
    int         reading;     /* polls a request is still held at its body */
} site_t;

static void site_add(site_t *site, const char *tail, const void *body,
                     size_t len, const char *type)
{
    site->page[site->pages++] = (site_page_t){ tail, body, len, type, 0u, 0 };
}

static uint32_t site_start(void *ctx, const surface_browser_url_t *url)
{
    site_t *site = ctx;
    char address[SURFACE_BROWSER_URL_MAX];

    (void)surface_browser_url_format(url, address, sizeof address);
    if (site->starts < 32) {
        snprintf(site->asked[site->starts], sizeof site->asked[0], "%s", address);
    }
    site->starts++;
    site->at = -1;
    site->taken = 0u;
    for (int i = 0; i < site->pages; i++) {
        size_t n = strlen(address), t = strlen(site->page[i].tail);

        if (n >= t && strcmp(address + n - t, site->page[i].tail) == 0) site->at = i;
    }
    if (site->at >= 0 && site->page[site->at].fault == SITE_REFUSED) return 0u;
    return ++site->id;
}

static void site_poll(void *ctx, uint32_t req_id, surface_browser_fetch_status_t *out)
{
    site_t *site = ctx;
    const site_page_t *page = site->at >= 0 ? &site->page[site->at] : NULL;

    memset(out, 0, sizeof *out);
    out->req_id = req_id;
    if (req_id != site->id || (page && page->fault == SITE_FORGOTTEN)) return;
    if (page && page->fault == SITE_ERROR) {
        out->state = SURFACE_BROWSER_FETCH_ERROR;
        snprintf(out->error, sizeof out->error, "connection reset");
        return;
    }
    if (site->reading > 0) {
        site->reading--;
        out->state = SURFACE_BROWSER_FETCH_READING;
        out->body_len = 512u;
        return;
    }
    out->state = SURFACE_BROWSER_FETCH_DONE;
    out->status_code = (uint16_t)(page ? (page->code ? page->code : 200u) : 404u);
    out->is_tls = 1u;
    out->body_len = (uint32_t)(page ? page->len : 0u);
    snprintf(out->content_type, sizeof out->content_type, "%s", page ? page->type : "");
}

static size_t site_read(void *ctx, uint32_t req_id, uint8_t *buf, size_t cap)
{
    site_t *site = ctx;
    const site_page_t *page = site->at >= 0 ? &site->page[site->at] : NULL;
    size_t n = page ? page->len - site->taken : 0u;

    if (req_id != site->id) return 0u;
    if (n > cap) n = cap;
    if (n > 0u) memcpy(buf, page->body + site->taken, n);
    site->taken += n;
    return n;
}

static void site_cancel(void *ctx, uint32_t req_id)
{
    site_t *site = ctx;

    site->cancels++;
    site->cancelled_id = req_id;
}

static const surface_browser_fetch_ops_t site_ops = {
    site_start, site_poll, site_cancel, site_read
};

/** @brief Tick @p im and run its decodes until nothing waits.
 *  @return how many ticks said a picture became ready */
static int pictures_settle(surface_browser_images_t *im)
{
    int changes = 0;

    for (int i = 0; i < 200 && surface_browser_images_busy(im); i++) {
        changes += surface_browser_images_tick(im);
        (void)work_run(0);
    }
    return changes + surface_browser_images_tick(im);
}

static int picture_is(const surface_browser_images_t *im, int i, int state,
                      int w, int h)
{
    if (i >= im->count || im->item[i].state != state) return 0;
    return state != SURFACE_BROWSER_IMAGE_READY ||
           (im->item[i].image.w == w && im->item[i].image.h == h);
}

static void test_binary_fetch(void)
{
    static const char bytes[] = "\x89PNG\0\0<script>x</script><!-- c -->\0\0tail";
    stream_t t;
    surface_browser_fetch_status_t fs;
    surface_browser_url_t u;
    uint32_t id, len = 77u;
    uint8_t *taken;

    memset(&t, 0, sizeof t);
    t.type = "text/html";
    t.body = bytes;
    t.len = sizeof bytes - 1u;
    t.step = 7u;
    surface_browser_set_fetch_ops(&stream_ops, &t);
    CHECK(surface_browser_url_parse("https://example.com/p.png", &u) == 1);

    /* The body is kept byte for byte, whatever its type. */
    id = surface_browser_fetch_start_binary(&u);
    CHECK(id != 0u);
    CHECK(surface_browser_fetch_take(id, &len) == NULL && len == 77u);
    for (int i = 0; i < 100; i++) {
        surface_browser_fetch_poll(id, &fs);
        if (fs.state == SURFACE_BROWSER_FETCH_DONE) break;
        CHECK(surface_browser_fetch_take(id, &len) == NULL);
    }
    CHECK(fs.state == SURFACE_BROWSER_FETCH_DONE && fs.truncated == 0u);
    CHECK(fs.body_len == sizeof bytes - 1u &&
          memcmp(fs.body, bytes, sizeof bytes - 1u) == 0);
    /* Taken, it is the caller's, and the fetch layer has no page. */
    CHECK(surface_browser_fetch_take(id + 1u, &len) == NULL);
    CHECK(surface_browser_fetch_take(0u, &len) == NULL);
    CHECK(surface_browser_fetch_take(id, NULL) == NULL);
    taken = surface_browser_fetch_take(id, &len);
    CHECK(taken != NULL && taken == (const uint8_t *)fs.body && len == sizeof bytes - 1u);
    CHECK(surface_browser_fetch_take(id, &len) == NULL);
    surface_browser_fetch_poll(id, &fs);
    CHECK(fs.body == NULL);
    free(taken);

    /* The fetch after it is a page again. */
    t.step = 0u;
    id = surface_browser_fetch_start(&u);
    for (int i = 0; i < 3; i++) surface_browser_fetch_poll(id, &fs);
    CHECK(fs.state == SURFACE_BROWSER_FETCH_DONE &&
          strcmp(fs.body, "\x89PNG    tail") == 0);
    surface_browser_fetch_release(id);

    /* A body longer than the page limit is cut, and says so. */
    {
        char *big = long_body("", "\1\2\3", SURFACE_BROWSER_PAGE_MAX + 9u, "");

        t.body = big;
        t.len = SURFACE_BROWSER_PAGE_MAX + 9u;
        id = surface_browser_fetch_start_binary(&u);
        for (int i = 0; i < 3; i++) surface_browser_fetch_poll(id, &fs);
        CHECK(fs.state == SURFACE_BROWSER_FETCH_DONE && fs.truncated == 1u &&
              fs.body_len == SURFACE_BROWSER_PAGE_MAX);
        surface_browser_fetch_release(id);
        free(big);
    }
    t.fail = 2;
    surface_browser_set_fetch_ops(NULL, NULL);
}

static void test_pictures(void)
{
    static surface_browser_images_t im;
    static site_t site;
    tiku_html_view_t view;
    surface_browser_url_t base;
    size_t n_small, n_wide, n_tall, n_tiny, n_big, n_edge, n_over, n_clear, n_flat;
    uint8_t *small = make_png(64, 48, 0xFF2060C0u, 0xFF2060C0u, &n_small);
    uint8_t *wide = make_png(960, 720, 0xFF336699u, 0xFF336699u, &n_wide);
    uint8_t *tall = make_png(100, 720, 0xFF336699u, 0xFF336699u, &n_tall);
    uint8_t *tiny = make_png(15, 64, 0xFF000000u, 0xFF000000u, &n_tiny);
    uint8_t *big = make_png(480, 360, 0xFF101010u, 0xFF101010u, &n_big);
    uint8_t *edge = make_png(1024, 1024, 0xFF202020u, 0xFF202020u, &n_edge);
    uint8_t *over = make_png(1100, 954, 0xFF202020u, 0xFF202020u, &n_over);
    uint8_t *clear = make_png(64, 64, 0x00FF0000u, 0x8000FF00u, &n_clear);
    uint8_t *flat = make_png(64, 15, 0xFF000000u, 0xFF000000u, &n_flat);
    /* A whole PNG with bytes after it, one byte past the fetch limit. */
    char *long_file = long_body("", "\7", SURFACE_BROWSER_PAGE_MAX + 1u, "");
    int w = 0, h = 0;

    CHECK(small && wide && tall && tiny && big && edge && over && clear && flat);
    memcpy(long_file, small, n_small);
    memset(&im, 0, sizeof im);
    memset(&site, 0, sizeof site);
    tiku_theme_set(NULL);
    tiku_html_view_init(&view, NULL);
    surface_browser_set_fetch_ops(&site_ops, &site);
    CHECK(surface_browser_url_parse("https://example.com/dir/page.html", &base) == 1);

    /* An empty set does nothing. */
    CHECK(surface_browser_images_busy(&im) == 0 && surface_browser_images_tick(&im) == 0);
    CHECK(surface_browser_images_busy(NULL) == 0 && surface_browser_images_tick(NULL) == 0);
    CHECK(surface_browser_images_ready(&im) == 0 && site.starts == 0);
    surface_browser_images_clear(&im);
    surface_browser_images_clear(NULL);
    surface_browser_images_page(&im, NULL, &base, 400);
    CHECK(im.count == 0);

    /* The names a page's pictures are listed by, and the addresses asked. */
    CHECK(tiku_html_view_load(&view,
        "<img src='a.png'><img src='/b.jpg'><img src='//cdn.example.org/c.JPG?x=1'>"
        "<img src='data:image/png;base64,AAAA'><img src='e.svg'><img src='f.GIF'>"
        "<img src='g.webp?w=1'><img src='h.avif#x'><img src='/favicon.ICO'>"
        "<img src='a.png'><img src='mailto:a@example.org'><img src=''><img alt='none'>"
        "<img src='https://other.example/d.bmp'><img src='photo.jpeg?svg'>"
        "<img src='x.svg/y'>", NULL) == 1);
    surface_browser_images_page(&im, view.doc, &base, 400);
    CHECK(im.count == 6 && im.max_w == 400 && im.current == -1);
    CHECK(strcmp(im.item[0].src, "a.png") == 0 && strcmp(im.item[1].src, "/b.jpg") == 0);
    CHECK(strcmp(im.item[2].src, "//cdn.example.org/c.JPG?x=1") == 0);
    CHECK(strcmp(im.item[3].src, "https://other.example/d.bmp") == 0);
    CHECK(strcmp(im.item[4].src, "photo.jpeg?svg") == 0);
    CHECK(strcmp(im.item[5].src, "x.svg/y") == 0);
    CHECK(surface_browser_images_busy(&im) == 1);
    CHECK(pictures_settle(&im) == 0 && surface_browser_images_busy(&im) == 0);
    CHECK(site.starts == 6);
    CHECK(strcmp(site.asked[0], "https://example.com/dir/a.png") == 0);
    CHECK(strcmp(site.asked[1], "https://example.com/b.jpg") == 0);
    CHECK(strcmp(site.asked[2], "https://cdn.example.org/c.JPG?x=1") == 0);
    CHECK(strcmp(site.asked[3], "https://other.example/d.bmp") == 0);
    CHECK(strcmp(site.asked[4], "https://example.com/dir/photo.jpeg?svg") == 0);
    CHECK(strcmp(site.asked[5], "https://example.com/dir/x.svg/y") == 0);
    for (int i = 0; i < 6; i++) CHECK(picture_is(&im, i, SURFACE_BROWSER_IMAGE_FAILED, 0, 0));

    /* A format is told by the end of the path, after a dot, in any case. */
    CHECK(tiku_html_view_load(&view,
        "<img src='notsvg'><img src='B.SVG'><img src='c.svg?x=.png'>"
        "<img src='d.png?x=.svg'><img src='e.png#f.gif'><img src='.ico'>", NULL) == 1);
    surface_browser_images_page(&im, view.doc, &base, 400);
    CHECK(im.count == 3 && strcmp(im.item[0].src, "notsvg") == 0);
    CHECK(strcmp(im.item[1].src, "d.png?x=.svg") == 0);
    CHECK(strcmp(im.item[2].src, "e.png#f.gif") == 0);

    /* No more than the first twelve are listed, and a name too long is not. */
    {
        char html[2048] = "", name[400];
        size_t at = 0u;

        memset(name, 'n', sizeof name - 1u);
        name[sizeof name - 1u] = '\0';
        at += (size_t)snprintf(html + at, sizeof html - at, "<img src='%s.png'>", name);
        for (int i = 0; i < 15; i++) {
            at += (size_t)snprintf(html + at, sizeof html - at, "<img src='p%d.png'>", i);
        }
        CHECK(tiku_html_view_load(&view, html, NULL) == 1);
        surface_browser_images_page(&im, view.doc, &base, 400);
        CHECK(im.count == SURFACE_BROWSER_IMAGES_MAX && view.doc->nimage == 16);
        CHECK(strcmp(im.item[0].src, "p0.png") == 0 && strcmp(im.item[11].src, "p11.png") == 0);
    }

    /* One picture at a time: asked for, decoded by a worker, then kept. */
    site_add(&site, "/dir/one.png", small, n_small, "image/png");
    site_add(&site, "/dir/two.jpg", small_jpeg, sizeof small_jpeg, "image/jpeg");
    site_add(&site, "/dir/clear.png", clear, n_clear, "application/octet-stream");
    CHECK(tiku_html_view_load(&view, "<img src=one.png><img src=two.jpg>"
                                     "<img src=clear.png>", NULL) == 1);
    surface_browser_images_page(&im, view.doc, &base, 400);
    site.starts = 0;
    work_posted = 0;
    CHECK(surface_browser_images_size(&im, "one.png", &w, &h) == 0);
    CHECK(surface_browser_images_tick(&im) == 0);
    CHECK(site.starts == 1 && picture_is(&im, 0, SURFACE_BROWSER_IMAGE_LOADING, 0, 0));
    CHECK(picture_is(&im, 1, SURFACE_BROWSER_IMAGE_WAITING, 0, 0) && im.current == 0);
    CHECK(surface_browser_images_tick(&im) == 0);
    CHECK(work_posted == 1 && picture_is(&im, 0, SURFACE_BROWSER_IMAGE_DECODING, 0, 0));
    CHECK(surface_browser_images_tick(&im) == 0 && site.starts == 1);
    CHECK(work_run(0) == 1);
    CHECK(picture_is(&im, 0, SURFACE_BROWSER_IMAGE_READY, 64, 48) && im.pixels == 64u * 48u);
    CHECK(surface_browser_images_tick(&im) == 1 && site.starts == 2);
    CHECK(surface_browser_images_tick(&im) == 0);
    CHECK(pictures_settle(&im) == 2 && site.starts == 3 && work_posted == 3);
    CHECK(picture_is(&im, 1, SURFACE_BROWSER_IMAGE_READY, 48, 32));
    CHECK(picture_is(&im, 2, SURFACE_BROWSER_IMAGE_READY, 64, 64));
    CHECK(surface_browser_images_ready(&im) == 3);
    CHECK(im.pixels == 64u * 48u + 48u * 32u + 64u * 64u);
    CHECK(surface_browser_images_size(&im, "one.png", &w, &h) == 1 && w == 64 && h == 48);
    CHECK(surface_browser_images_size(&im, "two.jpg", &w, &h) == 1 && w == 48 && h == 32);
    CHECK(surface_browser_images_size(&im, "/dir/one.png", &w, &h) == 0);
    CHECK(surface_browser_images_size(&im, NULL, &w, &h) == 0);
    CHECK(surface_browser_images_size(NULL, "one.png", &w, &h) == 0);
    /* Its pixels: the PNG's colour, the JPEG's two halves, and the page's
     * colour where the picture is clear. */
    {
        tiku_rgb_t paper = TIKU_C_DOC & 0xFFFFFFu;
        tiku_rgb_t jl = im.item[1].image.px[16 * 48 + 8];
        tiku_rgb_t jr = im.item[1].image.px[16 * 48 + 40];
        tiku_rgb_t half = im.item[2].image.px[32 * 64 + 48];
        tiku_surface_t canvas, *s = &canvas;

        memset(&canvas, 0, sizeof canvas);
        canvas.px = malloc(200u * 120u * sizeof *canvas.px);
        canvas.w = 200;
        canvas.h = 120;
        canvas.scale = 1;
        canvas.clip = (tiku_rect_t){ 0, 0, 200, 120 };
        for (int i = 0; i < 200 * 120; i++) canvas.px[i] = 0xFFFFFFu;

        CHECK(im.item[0].image.px[0] == 0x2060C0u && im.item[0].image.px[64 * 48 - 1] == 0x2060C0u);
        CHECK(((jl >> 16) & 255u) > 170u && (jl & 255u) < 80u);
        CHECK((jr & 255u) > 170u && ((jr >> 16) & 255u) < 80u);
        CHECK(im.item[2].image.px[32 * 64 + 8] == paper);
        CHECK(((half >> 8) & 255u) > (((paper >> 8) & 255u) + 255u) / 2u - 3u &&
              ((half >> 8) & 255u) < (((paper >> 8) & 255u) + 255u) / 2u + 3u);
        surface_browser_images_draw(&im, s, "one.png", (tiku_rect_t){ 10, 20, 64, 48 });
        CHECK((s->px[20 * 200 + 10] & 0xFFFFFFu) == 0x2060C0u);
        CHECK((s->px[67 * 200 + 73] & 0xFFFFFFu) == 0x2060C0u);
        CHECK((s->px[19 * 200 + 10] & 0xFFFFFFu) == 0xFFFFFFu);
        CHECK((s->px[68 * 200 + 74] & 0xFFFFFFu) == 0xFFFFFFu);
        surface_browser_images_draw(&im, s, "none.png", (tiku_rect_t){ 100, 0, 64, 48 });
        surface_browser_images_draw(&im, NULL, "one.png", (tiku_rect_t){ 100, 0, 64, 48 });
        surface_browser_images_draw(NULL, s, "one.png", (tiku_rect_t){ 100, 0, 64, 48 });
        CHECK((s->px[10 * 200 + 110] & 0xFFFFFFu) == 0xFFFFFFu);
        free(canvas.px);
    }

    /* A picture is reduced to the column, and to 480 by 360. */
    site_add(&site, "/dir/wide.png", wide, n_wide, "image/png");
    site_add(&site, "/dir/tall.png", tall, n_tall, "image/png");
    CHECK(tiku_html_view_load(&view, "<img src=wide.png><img src=tall.png>", NULL) == 1);
    surface_browser_images_page(&im, view.doc, &base, 300);
    CHECK(pictures_settle(&im) >= 1);
    CHECK(picture_is(&im, 0, SURFACE_BROWSER_IMAGE_READY, 300, 225));
    CHECK(picture_is(&im, 1, SURFACE_BROWSER_IMAGE_READY, 50, 360));
    surface_browser_images_page(&im, view.doc, &base, 2000);
    CHECK(im.max_w == SURFACE_BROWSER_IMAGE_W_MAX);
    (void)pictures_settle(&im);
    CHECK(picture_is(&im, 0, SURFACE_BROWSER_IMAGE_READY, 480, 360));
    surface_browser_images_page(&im, view.doc, &base, 3);
    CHECK(im.max_w == SURFACE_BROWSER_IMAGE_SIDE_MIN);

    /* Pictures that are not kept, each followed by one that is. */
    site_add(&site, "/dir/tiny.png", tiny, n_tiny, "image/png");
    site_add(&site, "/dir/text.png", (const uint8_t *)"<html>not a picture</html>", 26u, "image/png");
    site_add(&site, "/dir/gone.png", small, n_small, "image/png");
    site.page[site.pages - 1].code = 404u;
    site_add(&site, "/dir/long.png", (const uint8_t *)long_file, SURFACE_BROWSER_PAGE_MAX + 1u, "image/png");
    site_add(&site, "/dir/reset.png", small, n_small, "image/png");
    site.page[site.pages - 1].fault = SITE_ERROR;
    site_add(&site, "/dir/refused.png", small, n_small, "image/png");
    site.page[site.pages - 1].fault = SITE_REFUSED;
    site_add(&site, "/dir/forgotten.png", small, n_small, "image/png");
    site.page[site.pages - 1].fault = SITE_FORGOTTEN;
    site_add(&site, "/dir/empty.png", small, 0u, "image/png");
    site_add(&site, "/dir/flat.png", flat, n_flat, "image/png");
    site_add(&site, "/dir/over.png", over, n_over, "image/png");
    site_add(&site, "/dir/edge.png", edge, n_edge, "image/png");
    CHECK(tiku_html_view_load(&view,
        "<img src=tiny.png><img src=text.png><img src=gone.png><img src=long.png>"
        "<img src=reset.png><img src=refused.png><img src=forgotten.png>"
        "<img src=empty.png><img src=flat.png><img src=over.png><img src=edge.png>"
        "<img src=one.png>", NULL) == 1);
    surface_browser_images_page(&im, view.doc, &base, 400);
    CHECK(im.count == 12);
    CHECK(pictures_settle(&im) == 2);
    for (int i = 0; i < 10; i++) CHECK(picture_is(&im, i, SURFACE_BROWSER_IMAGE_FAILED, 0, 0));
    CHECK(picture_is(&im, 10, SURFACE_BROWSER_IMAGE_READY, 360, 360));
    CHECK(picture_is(&im, 11, SURFACE_BROWSER_IMAGE_READY, 64, 48));
    CHECK(surface_browser_images_size(&im, "tiny.png", &w, &h) == 0);
    CHECK(surface_browser_images_ready(&im) == 2 && im.current == -1 && im.req_id == 0u);

    /* A name the site does not have is asked for and left out. */
    CHECK(tiku_html_view_load(&view, "<img src=absent.png>", NULL) == 1);
    surface_browser_images_page(&im, view.doc, &base, 400);
    site.starts = 0;
    CHECK(pictures_settle(&im) == 0 && site.starts == 1);
    CHECK(picture_is(&im, 0, SURFACE_BROWSER_IMAGE_FAILED, 0, 0));

    /* A refused start goes on to the next picture in the same tick, and
     * a picture left out leaves no body with the fetch layer. */
    CHECK(tiku_html_view_load(&view, "<img src=refused.png><img src=gone.png>", NULL) == 1);
    surface_browser_images_page(&im, view.doc, &base, 400);
    site.starts = 0;
    CHECK(surface_browser_images_tick(&im) == 0 && site.starts == 2);
    CHECK(picture_is(&im, 1, SURFACE_BROWSER_IMAGE_LOADING, 0, 0));
    CHECK(pictures_settle(&im) == 0 && site.starts == 2);
    {
        surface_browser_fetch_status_t left;

        surface_browser_fetch_poll(site.id, &left);
        CHECK(left.state == SURFACE_BROWSER_FETCH_DONE && left.body == NULL);
    }

    /* A queue that takes no job leaves the picture out. */
    work_refuses = 1;
    CHECK(tiku_html_view_load(&view, "<img src=one.png><img src=two.jpg>", NULL) == 1);
    surface_browser_images_page(&im, view.doc, &base, 400);
    CHECK(surface_browser_images_tick(&im) == 0 && surface_browser_images_tick(&im) == 0);
    CHECK(picture_is(&im, 0, SURFACE_BROWSER_IMAGE_FAILED, 0, 0));
    work_refuses = 0;
    CHECK(pictures_settle(&im) == 1 && picture_is(&im, 1, SURFACE_BROWSER_IMAGE_READY, 48, 32));

    /* The pictures of one page hold 524288 pixels together: a picture
     * that does not fit is left out, and a later one that fits is kept. */
    site_add(&site, "/dir/big1.png", big, n_big, "image/png");
    site_add(&site, "/dir/big2.png", big, n_big, "image/png");
    site_add(&site, "/dir/big3.png", big, n_big, "image/png");
    site_add(&site, "/dir/big4.png", big, n_big, "image/png");
    site_add(&site, "/dir/s1.png", clear, n_clear, "image/png");
    site_add(&site, "/dir/s2.png", clear, n_clear, "image/png");
    CHECK(tiku_html_view_load(&view,
        "<img src=big1.png><img src=big2.png><img src=big3.png><img src=big4.png>"
        "<img src=s1.png><img src=s2.png><img src=two.jpg>", NULL) == 1);
    surface_browser_images_page(&im, view.doc, &base, 480);
    CHECK(pictures_settle(&im) == 5);
    CHECK(picture_is(&im, 2, SURFACE_BROWSER_IMAGE_READY, 480, 360));
    CHECK(picture_is(&im, 3, SURFACE_BROWSER_IMAGE_FAILED, 0, 0));
    CHECK(picture_is(&im, 4, SURFACE_BROWSER_IMAGE_READY, 64, 64));
    CHECK(picture_is(&im, 5, SURFACE_BROWSER_IMAGE_FAILED, 0, 0));
    CHECK(picture_is(&im, 6, SURFACE_BROWSER_IMAGE_READY, 48, 32));
    CHECK(im.pixels == 3u * 480u * 360u + 64u * 64u + 48u * 32u);
    CHECK(im.pixels <= SURFACE_BROWSER_IMAGES_PIXELS);
    /* Given up, the set holds nothing. */
    surface_browser_images_clear(&im);
    CHECK(im.count == 0 && im.pixels == 0u && surface_browser_images_ready(&im) == 0);
    CHECK(surface_browser_images_size(&im, "big1.png", &w, &h) == 0);

    /* Giving up a set ends the fetch under way. */
    CHECK(tiku_html_view_load(&view, "<img src=one.png><img src=two.jpg>", NULL) == 1);
    surface_browser_images_page(&im, view.doc, &base, 400);
    site.cancels = 0;
    work_cancels = 0;
    CHECK(surface_browser_images_tick(&im) == 0 && im.req_id == site.id);
    surface_browser_images_clear(&im);
    CHECK(site.cancels == 1 && site.cancelled_id == site.id && work_cancels == 0);
    CHECK(im.count == 0 && im.req_id == 0u && im.current == -1);
    /* It ends the decode under way, and a decode that had finished before
     * that leaves the set alone: here the set of the page after it. */
    surface_browser_images_page(&im, view.doc, &base, 400);
    (void)surface_browser_images_tick(&im);
    (void)surface_browser_images_tick(&im);
    CHECK(picture_is(&im, 0, SURFACE_BROWSER_IMAGE_DECODING, 0, 0));
    site.cancels = 0;
    CHECK(tiku_html_view_load(&view, "<img src=two.jpg>", NULL) == 1);
    surface_browser_images_page(&im, view.doc, &base, 400);
    CHECK(work_cancels == 1 && site.cancels == 0);
    (void)surface_browser_images_tick(&im);
    (void)surface_browser_images_tick(&im);
    CHECK(picture_is(&im, 0, SURFACE_BROWSER_IMAGE_DECODING, 0, 0));
    CHECK(work_run(1) == 1);
    CHECK(picture_is(&im, 0, SURFACE_BROWSER_IMAGE_DECODING, 0, 0) && im.pixels == 0u);
    CHECK(work_run(0) == 1);
    CHECK(picture_is(&im, 0, SURFACE_BROWSER_IMAGE_READY, 48, 32));
    CHECK(surface_browser_images_tick(&im) == 1);
    /* A cancelled decode that never ran is freed with the picture's bytes. */
    surface_browser_images_page(&im, view.doc, &base, 400);
    (void)surface_browser_images_tick(&im);
    (void)surface_browser_images_tick(&im);
    surface_browser_images_clear(&im);
    CHECK(work_run(0) == 1 && im.count == 0);

    tiku_html_view_free(&view);
    surface_browser_set_fetch_ops(NULL, NULL);
    free(small); free(wide); free(tall); free(tiny); free(big);
    free(edge); free(over); free(clear); free(flat); free(long_file);
}

/** @brief How many pixels of the window are @p colour. */
static int window_pixels(const host_ctx_t *hc, tiku_rgb_t colour)
{
    int n = 0;

    for (int i = 0; i < hc->surf.w * hc->surf.h; i++) {
        if ((hc->px[i] & 0xFFFFFFu) == colour) n++;
    }
    return n;
}

static void test_browser_pictures(void)
{
    static site_t site;
    static const char html[] =
        "<html><body><p>Top</p><img src=\"pic.png\" alt=\"A picture\"><p>Bottom</p>"
        "<img src=\"/mark.svg\"><img src=\"missing.png\"></body></html>";
    static const char other[] = "<p>Another page</p>";
    static const char plain[] = "<img src=\"pic.png\"> as text";
    static const char solo[] =
        "<p>Only</p><img src=\"pic.png\" alt=\"A picture\"><p>End</p>";
    host_ctx_t hc;
    tiku_app_services_t svc;
    surface_browser_page_t page;
    void *app = NULL;
    int64_t now = 0;
    size_t n_pic;
    uint8_t *pic = make_png(120, 80, 0xFFC02060u, 0xFFC02060u, &n_pic);

    memset(&hc, 0, sizeof hc);
    memset(&svc, 0, sizeof svc);
    memset(&site, 0, sizeof site);
    svc.ctx = &hc;
    svc.open_drawn = h_open_drawn;
    svc.redraw = h_redraw;
    svc.sizeable = h_sizeable;
    site_add(&site, "/page", (const uint8_t *)html, sizeof html - 1u, "text/html");
    site_add(&site, "/other", (const uint8_t *)other, sizeof other - 1u, "text/html");
    site_add(&site, "/plain", (const uint8_t *)plain, sizeof plain - 1u, "text/plain");
    site_add(&site, "/solo", (const uint8_t *)solo, sizeof solo - 1u, "text/html");
    site_add(&site, "/pic.png", pic, n_pic, "image/png");
    surface_browser_set_fetch_ops(&site_ops, &site);
    tiku_theme_set(NULL);
    CHECK(surface_browser_app.start(&app, &svc) == 0);

    /* The page is shown first, with a frame where its picture goes. */
    browse(app, "https://example.com/page", &now);
    CHECK(surface_browser_page(&page) == 1 && page.pictures == 0);
    CHECK(site.starts == 1 && page_has("Top") && page_has("Bottom"));
    h_redraw(&hc, 1u);
    CHECK(window_pixels(&hc, 0xC02060u) == 0);
    /* Then its pictures are fetched, one at a time. */
    now += 150000;
    surface_browser_app.tick(app, now);
    CHECK(site.starts == 2 && strcmp(site.asked[1], "https://example.com/pic.png") == 0);
    /* The window is fetching, for whoever shares its fetch slot, and the
     * page itself is loaded. */
    CHECK(surface_browser_is_loading() == 1);
    CHECK((surface_browser_page(&page), page.loading) == 0);
    now += 1000;
    surface_browser_app.tick(app, now);
    CHECK(work_posted >= 1 && site.starts == 2);
    now += 150000;
    surface_browser_app.tick(app, now);
    CHECK(work_run(0) == 1);
    CHECK(surface_browser_page(&page) == 1 && page.pictures == 1);
    /* The next tick lays the page out with the picture and draws it. */
    hc.redraws = 0;
    now += 150000;
    surface_browser_app.tick(app, now);
    CHECK(hc.redraws >= 1);
    CHECK(window_pixels(&hc, 0xC02060u) == 120 * 80);
    CHECK(page_has("Top") && page_has("Bottom") && status_has("HTTPS 200"));
    /* The picture that is not there is asked for once; the SVG never. */
    for (int i = 0; i < 6; i++) {
        now += 150000;
        surface_browser_app.tick(app, now);
        (void)work_run(0);
    }
    CHECK(site.starts == 3 && strcmp(site.asked[2], "https://example.com/missing.png") == 0);
    CHECK(surface_browser_is_loading() == 0);
    CHECK((surface_browser_page(&page), page.pictures) == 1);
    CHECK(window_pixels(&hc, 0xC02060u) == 120 * 80);

    /* Another page has none of them. */
    browse(app, "https://example.com/other", &now);
    CHECK((surface_browser_page(&page), page.pictures) == 0 && page_has("Another page"));
    h_redraw(&hc, 1u);
    CHECK(window_pixels(&hc, 0xC02060u) == 0);
    for (int i = 0; i < 3; i++) {
        now += 150000;
        surface_browser_app.tick(app, now);
    }
    CHECK(site.starts == 4);

    /* Leaving a page ends the fetch of its picture. */
    browse(app, "https://example.com/page", &now);
    now += 150000;
    surface_browser_app.tick(app, now);
    CHECK(site.starts == 6 && strcmp(site.asked[5], "https://example.com/pic.png") == 0);
    site.cancels = 0;
    {
        uint32_t picture_id = site.id;

        surface_browser_open_url("about:home");
        CHECK(site.cancels >= 1 && site.cancelled_id == picture_id);
    }
    CHECK((surface_browser_page(&page), page.pictures) == 0 && page_has("12 pictures"));
    for (int i = 0; i < 3; i++) {
        now += 150000;
        surface_browser_app.tick(app, now);
        (void)work_run(0);
    }
    CHECK(site.starts == 6 && (surface_browser_page(&page), page.pictures) == 0);

    /* Text that names a picture is text. */
    browse(app, "https://example.com/plain", &now);
    for (int i = 0; i < 3; i++) {
        now += 150000;
        surface_browser_app.tick(app, now);
    }
    CHECK(site.starts == 7 && page_has("as text"));

    /* The last picture of a page is laid out and drawn as the others
     * are: by the tick after its decode, with no picture left to wait
     * for; the ticks after that one do nothing. */
    browse(app, "https://example.com/solo", &now);
    for (int i = 0; i < 3; i++) {
        now += 150000;
        surface_browser_app.tick(app, now);
    }
    CHECK(work_run(0) == 1);
    CHECK((surface_browser_page(&page), page.pictures) == 1 && surface_browser_is_loading() == 0);
    CHECK(window_pixels(&hc, 0xC02060u) == 0);
    hc.redraws = 0;
    now += 150000;
    surface_browser_app.tick(app, now);
    CHECK(hc.redraws >= 1 && window_pixels(&hc, 0xC02060u) == 120 * 80);
    CHECK(page_has("Only") && page_has("End"));
    hc.redraws = 0;
    for (int i = 0; i < 3; i++) {
        now += 150000;
        surface_browser_app.tick(app, now);
    }
    CHECK(hc.redraws == 0);

    /* A window closed while a picture is decoded leaves the decode's
     * result unused. */
    browse(app, "https://example.com/page", &now);
    for (int i = 0; i < 2; i++) {
        now += 150000;
        surface_browser_app.tick(app, now);
    }
    work_cancels = 0;
    surface_browser_app.stop(app);
    CHECK(work_cancels == 1);
    CHECK(work_run(1) == 1);
    surface_browser_set_fetch_ops(NULL, NULL);
    free(hc.px);
    free(pic);
}

/*---------------------------------------------------------------------------*/
/* LINKED STYLE SHEETS                                                       */
/*---------------------------------------------------------------------------*/

/** @brief A style sheet link as browser_filter.h leaves it in a page. */
#define SHEET(href) SURFACE_BROWSER_FILTER_SHEET href SURFACE_BROWSER_FILTER_SHEET_END

/** @brief Tick @p ss until no sheet waits.
 *  @return how many ticks said the sheets are ready to lay out */
static int styles_settle(surface_browser_styles_t *ss)
{
    int ready = 0;

    for (int i = 0; i < 200 && surface_browser_styles_busy(ss); i++) {
        ready += surface_browser_styles_tick(ss);
    }
    return ready + surface_browser_styles_tick(ss);
}

static void test_styles(void)
{
    static site_t site;
    static surface_browser_styles_t ss;
    static char big[20000], huge[SURFACE_BROWSER_PAGE_MAX + 4096u];
    static const char one[] = ".a{color:red}";
    static const char two[] = ".b{color:blue}";
    static const char nul[] = ".c{color:red}\0.d{color:blue}";
    static const char shut[] = ".e{color:red}</STYLE><p>x</p>";
    static const char near_shut[] = ".f{content:'</styl'}";
    surface_browser_url_t base;
    char page[2048];

    memset(big, ' ', sizeof big);
    memcpy(big, ".big{color:red}", 15u);
    memset(huge, ' ', sizeof huge);
    memset(&site, 0, sizeof site);
    memset(&ss, 0, sizeof ss);
    site_add(&site, "/css/one.css", one, sizeof one - 1u, "text/css");
    site_add(&site, "/two.css?v=1&w=2", two, sizeof two - 1u, "text/css; charset=utf-8");
    site_add(&site, "/untyped.css", two, sizeof two - 1u, "");
    site_add(&site, "/upper.css", two, sizeof two - 1u, "TEXT/CSS");
    site_add(&site, "/html.css", one, sizeof one - 1u, "text/html");
    site_add(&site, "/plain.css", one, sizeof one - 1u, "text/plain");
    site_add(&site, "/nul.css", nul, sizeof nul - 1u, "text/css");
    site_add(&site, "/shut.css", shut, sizeof shut - 1u, "text/css");
    site_add(&site, "/near.css", near_shut, sizeof near_shut - 1u, "text/css");
    site_add(&site, "/big.css", big, sizeof big, "text/css");
    site_add(&site, "/huge.css", huge, sizeof huge, "text/css");
    site_add(&site, "/empty.css", "", 0u, "text/css");
    site_add(&site, "/gone.css", one, sizeof one - 1u, "text/css");
    site.page[site.pages - 1].code = 404u;
    site_add(&site, "/reset.css", one, sizeof one - 1u, "text/css");
    site.page[site.pages - 1].fault = SITE_ERROR;
    site_add(&site, "/refused.css", one, sizeof one - 1u, "text/css");
    site.page[site.pages - 1].fault = SITE_REFUSED;
    site_add(&site, "/forgotten.css", one, sizeof one - 1u, "text/css");
    site.page[site.pages - 1].fault = SITE_FORGOTTEN;
    surface_browser_set_fetch_ops(&site_ops, &site);
    CHECK(surface_browser_url_parse("https://example.com/dir/page.html", &base) == 1);

    /* A page with no link has no sheets and keeps no copy. */
    CHECK(surface_browser_styles_page(&ss, "<p>plain</p>", 12u, &base) == 0);
    CHECK(ss.page == NULL && !surface_browser_styles_busy(&ss));
    CHECK(surface_browser_styles_tick(&ss) == 0 && site.starts == 0);
    CHECK(surface_browser_styles_page(&ss, NULL, 0u, &base) == 0);
    CHECK(surface_browser_styles_page(&ss, "<p>x</p>", 8u, NULL) == 0);
    CHECK(surface_browser_styles_page(NULL, "<p>x</p>", 8u, &base) == 0);
    CHECK(surface_browser_styles_busy(NULL) == 0 && surface_browser_styles_tick(NULL) == 0);
    surface_browser_styles_clear(NULL);

    /* Links resolve against the page; "&amp;" is '&'; a link named twice
     * is one sheet; a link that is no http address is not listed. */
    snprintf(page, sizeof page, "<p>a</p>%s%s%s%s%s%s<p>z</p>",
             SHEET("/css/one.css"), SHEET("../two.css?v=1&amp;w=2"), SHEET("/css/one.css"),
             SHEET("javascript:void(0)"), SHEET("about:home"), SHEET("untyped.css"));
    CHECK(surface_browser_styles_page(&ss, page, (uint32_t)strlen(page), &base) == 3);
    CHECK(ss.count == 3 && strcmp(ss.href[0], "/css/one.css") == 0 &&
          strcmp(ss.href[1], "../two.css?v=1&w=2") == 0 &&
          strcmp(ss.href[2], "untyped.css") == 0);
    CHECK(ss.page != NULL && ss.page != page && strcmp(ss.page, page) == 0);
    CHECK(surface_browser_styles_busy(&ss) == 1 && site.starts == 0);
    /* One sheet at a time, in the page's order. */
    CHECK(surface_browser_styles_tick(&ss) == 0 && site.starts == 1);
    CHECK(strcmp(site.asked[0], "https://example.com/css/one.css") == 0);
    CHECK(surface_browser_styles_tick(&ss) == 0 && site.starts == 2 && ss.kept == 1);
    CHECK(strcmp(site.asked[1], "https://example.com/two.css?v=1&w=2") == 0);
    CHECK(surface_browser_styles_tick(&ss) == 0 && site.starts == 3 && ss.kept == 2);
    CHECK(strcmp(site.asked[2], "https://example.com/dir/untyped.css") == 0);
    /* The tick that deals with the last sheet says so, once. */
    CHECK(surface_browser_styles_tick(&ss) == 1 && ss.kept == 3);
    CHECK(!surface_browser_styles_busy(&ss) && surface_browser_styles_tick(&ss) == 0);
    CHECK(strcmp(ss.css, ".a{color:red}\n.b{color:blue}\n.b{color:blue}\n") == 0);
    CHECK(ss.css_len == strlen(ss.css) && site.starts == 3);

    /* No more than SURFACE_BROWSER_STYLES_MAX sheets are listed. */
    snprintf(page, sizeof page, "%s%s%s%s%s%s", SHEET("1.css"), SHEET("2.css"), SHEET("3.css"),
             SHEET("4.css"), SHEET("5.css"), SHEET("6.css"));
    CHECK(SURFACE_BROWSER_STYLES_MAX == 4);
    CHECK(surface_browser_styles_page(&ss, page, (uint32_t)strlen(page), &base) == 4);
    CHECK(strcmp(ss.href[3], "4.css") == 0 && ss.kept == 0 && ss.css == NULL);
    /* None of them is there: the set ends with nothing to lay out. */
    site.starts = 0;
    CHECK(styles_settle(&ss) == 0 && site.starts == 4 && ss.kept == 0 && ss.css == NULL);
    /* A link that does not end, and one too long to hold, are not listed. */
    snprintf(page, sizeof page, "%s%s", SHEET("ok.css"), SURFACE_BROWSER_FILTER_SHEET "open.css");
    CHECK(surface_browser_styles_page(&ss, page, (uint32_t)strlen(page), &base) == 1);
    {
        size_t at = (size_t)snprintf(page, sizeof page, "%s", SURFACE_BROWSER_FILTER_SHEET);

        memset(page + at, 'h', SURFACE_BROWSER_URL_MAX);
        snprintf(page + at + SURFACE_BROWSER_URL_MAX, sizeof page - at - SURFACE_BROWSER_URL_MAX,
                 "%s%s", SURFACE_BROWSER_FILTER_SHEET_END, SHEET("after.css"));
        CHECK(surface_browser_styles_page(&ss, page, (uint32_t)strlen(page), &base) == 1);
        CHECK(strcmp(ss.href[0], "after.css") == 0);
        memset(page + at, 'h', SURFACE_BROWSER_URL_MAX - 1u);
        snprintf(page + at + SURFACE_BROWSER_URL_MAX - 1u, sizeof page - at - SURFACE_BROWSER_URL_MAX,
                 "%s", SURFACE_BROWSER_FILTER_SHEET_END);
        CHECK(surface_browser_styles_page(&ss, page, (uint32_t)strlen(page), &base) == 1);
        CHECK(strlen(ss.href[0]) == SURFACE_BROWSER_URL_MAX - 1u);
    }
    snprintf(page, sizeof page, "%s", SHEET(""));
    CHECK(surface_browser_styles_page(&ss, page, (uint32_t)strlen(page), &base) == 0);

    /* What is not a whole style sheet is left out, and the rest kept. */
    snprintf(page, sizeof page, "%s%s%s%s", SHEET("/html.css"), SHEET("/plain.css"),
             SHEET("/gone.css"), SHEET("/upper.css"));
    CHECK(surface_browser_styles_page(&ss, page, (uint32_t)strlen(page), &base) == 4);
    CHECK(styles_settle(&ss) == 1 && ss.kept == 1 && strcmp(ss.css, ".b{color:blue}\n") == 0);
    snprintf(page, sizeof page, "%s%s%s%s", SHEET("/nul.css"), SHEET("/shut.css"),
             SHEET("/empty.css"), SHEET("/near.css"));
    CHECK(surface_browser_styles_page(&ss, page, (uint32_t)strlen(page), &base) == 4);
    CHECK(styles_settle(&ss) == 1 && ss.kept == 1 &&
          strcmp(ss.css, ".f{content:'</styl'}\n") == 0);
    snprintf(page, sizeof page, "%s%s%s%s", SHEET("/reset.css"), SHEET("/refused.css"),
             SHEET("/forgotten.css"), SHEET("/css/one.css"));
    CHECK(surface_browser_styles_page(&ss, page, (uint32_t)strlen(page), &base) == 4);
    site.starts = 0;
    CHECK(styles_settle(&ss) == 1 && ss.kept == 1 && site.starts == 4);
    /* A start that is refused goes on to the next sheet in the same tick. */
    snprintf(page, sizeof page, "%s%s", SHEET("/refused.css"), SHEET("/css/one.css"));
    CHECK(surface_browser_styles_page(&ss, page, (uint32_t)strlen(page), &base) == 2);
    site.starts = 0;
    CHECK(surface_browser_styles_tick(&ss) == 0 && site.starts == 2 && ss.req_id != 0u);
    CHECK(surface_browser_styles_tick(&ss) == 1 && ss.kept == 1);
    /* A page whose only sheet is refused at its start is done at once. */
    snprintf(page, sizeof page, "%s", SHEET("/refused.css"));
    CHECK(surface_browser_styles_page(&ss, page, (uint32_t)strlen(page), &base) == 1);
    CHECK(surface_browser_styles_tick(&ss) == 0 && !surface_browser_styles_busy(&ss));

    /* A sheet left out is given back to the fetch when it is. */
    snprintf(page, sizeof page, "%s", SHEET("/html.css"));
    CHECK(surface_browser_styles_page(&ss, page, (uint32_t)strlen(page), &base) == 1);
    CHECK(surface_browser_styles_tick(&ss) == 0 && ss.req_id != 0u);
    {
        uint32_t id = ss.req_id, len = 0u;

        CHECK(surface_browser_styles_tick(&ss) == 0 && !surface_browser_styles_busy(&ss));
        CHECK(surface_browser_fetch_take(id, &len) == NULL);
    }

    /* The sheets together hold SURFACE_BROWSER_STYLES_BYTES: one that
     * does not fit what is left is left out, a later one that fits kept. */
    CHECK(sizeof big * 2u > SURFACE_BROWSER_STYLES_BYTES);
    snprintf(page, sizeof page, "%s%s%s%s", SHEET("/big.css"), SHEET("/big.css?again"),
             SHEET("/css/one.css"), SHEET("/huge.css"));
    site_add(&site, "/big.css?again", big, sizeof big, "text/css");
    CHECK(surface_browser_styles_page(&ss, page, (uint32_t)strlen(page), &base) == 4);
    CHECK(styles_settle(&ss) == 1 && ss.kept == 2);
    CHECK(ss.css_len == sizeof big + 1u + sizeof one - 1u + 1u &&
          memcmp(ss.css, ".big{color:red}", 15u) == 0 &&
          strcmp(ss.css + sizeof big + 1u, ".a{color:red}\n") == 0);
    CHECK(ss.css_len <= SURFACE_BROWSER_STYLES_BYTES);
    /* A sheet of exactly what is left, less its line end, is kept. */
    {
        static char exact[SURFACE_BROWSER_STYLES_BYTES];

        memset(exact, ' ', sizeof exact);
        site_add(&site, "/exact.css", exact, SURFACE_BROWSER_STYLES_BYTES - 1u, "text/css");
        site_add(&site, "/over.css", exact, SURFACE_BROWSER_STYLES_BYTES, "text/css");
        snprintf(page, sizeof page, "%s", SHEET("/exact.css"));
        CHECK(surface_browser_styles_page(&ss, page, (uint32_t)strlen(page), &base) == 1);
        CHECK(styles_settle(&ss) == 1 && ss.css_len == SURFACE_BROWSER_STYLES_BYTES);
        snprintf(page, sizeof page, "%s", SHEET("/over.css"));
        CHECK(surface_browser_styles_page(&ss, page, (uint32_t)strlen(page), &base) == 1);
        CHECK(styles_settle(&ss) == 0 && ss.kept == 0);
    }

    /* Giving the set up ends the fetch under way; taking another page's
     * sheets gives up the set before it. */
    snprintf(page, sizeof page, "%s%s", SHEET("/css/one.css"), SHEET("/upper.css"));
    CHECK(surface_browser_styles_page(&ss, page, (uint32_t)strlen(page), &base) == 2);
    CHECK(surface_browser_styles_tick(&ss) == 0 && ss.req_id != 0u);
    site.cancels = 0;
    {
        uint32_t id = ss.req_id;

        surface_browser_styles_clear(&ss);
        CHECK(site.cancels == 1 && site.cancelled_id == id);
    }
    CHECK(ss.page == NULL && ss.css == NULL && ss.count == 0 && ss.req_id == 0u &&
          !surface_browser_styles_busy(&ss));
    site.cancels = 0;
    surface_browser_styles_clear(&ss);
    CHECK(site.cancels == 0);
    CHECK(surface_browser_styles_page(&ss, page, (uint32_t)strlen(page), &base) == 2);
    (void)surface_browser_styles_tick(&ss);
    (void)surface_browser_styles_tick(&ss);
    CHECK(ss.kept == 1 && ss.req_id != 0u);
    site.cancels = 0;
    snprintf(page, sizeof page, "%s", SHEET("/untyped.css"));
    CHECK(surface_browser_styles_page(&ss, page, (uint32_t)strlen(page), &base) == 1);
    CHECK(site.cancels == 1 && ss.kept == 0 && ss.css == NULL && ss.next == 0);
    CHECK(styles_settle(&ss) == 1 && strcmp(ss.css, ".b{color:blue}\n") == 0);
    surface_browser_styles_clear(&ss);
    surface_browser_set_fetch_ops(NULL, NULL);
}

static void test_browser_styles(void)
{
    static site_t site;
    static char long_html[8192];
    static const char html[] =
        "<html><head><link rel=\"stylesheet\" href=\"site.css\"></head><body><p class=\"hot\">Warm</p>"
        "<img src=\"pic.png\"><p>Tail</p></body></html>";
    static const char bare[] =
        "<html><head><link rel=\"stylesheet\" href=\"gone.css\"></head><body><p class=\"hot\">Bare</p>"
        "<img src=\"pic.png\"></body></html>";
    static const char raw[] =
        "<html><head><LINK REL=\"stylesheet\" TYPE=\"text/css\" HREF=\"site.css\"></head>"
        "<body><p class=\"hot\">Source</p></body></html>";
    static const char other[] = "<p class=\"hot\">Another page</p>";
    static const char forged[] =
        "<html><head><link href=\"site.css\"></head><body><p class=\"hot\">Forged</p>"
        "</body></html>";
    static const char sheet[] = ".hot{background:#c02060}.mark{background:#20c060}"
                                ".push{padding-top:900px}.end{background:#2060c0}";
    host_ctx_t hc;
    tiku_app_services_t svc;
    surface_browser_page_t page;
    void *app = NULL;
    int64_t now = 0;
    size_t n_pic, at;
    uint8_t *pic = make_png(40, 30, 0xFF4080F0u, 0xFF4080F0u, &n_pic);

    at = (size_t)snprintf(long_html, sizeof long_html,
                          "<html><head><link rel=\"stylesheet\" href=\"site.css\"></head>"
                          "<body><p class=\"mark\">Top mark</p>"
                          "<div class=\"push\"><p>Pushed</p></div>");
    for (int i = 0; i < 60; i++) {
        at += (size_t)snprintf(long_html + at, sizeof long_html - at, "<p>Line %d of many</p>", i);
    }
    at += (size_t)snprintf(long_html + at, sizeof long_html - at,
                           "<p id=\"low\" class=\"hot\">Low mark</p>");
    for (int i = 0; i < 60; i++) {
        at += (size_t)snprintf(long_html + at, sizeof long_html - at, "<p>After %d</p>", i);
    }
    snprintf(long_html + at, sizeof long_html - at,
             "<p class=\"end\">End mark</p></body></html>");

    memset(&hc, 0, sizeof hc);
    memset(&svc, 0, sizeof svc);
    memset(&site, 0, sizeof site);
    svc.ctx = &hc;
    svc.open_drawn = h_open_drawn;
    svc.redraw = h_redraw;
    svc.sizeable = h_sizeable;
    site_add(&site, "/page", html, sizeof html - 1u, "text/html");
    site_add(&site, "/bare", bare, sizeof bare - 1u, "text/html");
    site_add(&site, "/raw", raw, sizeof raw - 1u, "text/html");
    site_add(&site, "/other", other, sizeof other - 1u, "text/html");
    site_add(&site, "/forged", forged, sizeof forged - 1u, "text/html");
    site_add(&site, "/long", long_html, strlen(long_html), "text/html");
    site_add(&site, "/long#low", long_html, strlen(long_html), "text/html");
    site_add(&site, "/site.css", sheet, sizeof sheet - 1u, "text/css");
    site_add(&site, "/pic.png", pic, n_pic, "image/png");
    surface_browser_set_fetch_ops(&site_ops, &site);
    tiku_theme_set(NULL);
    CHECK(surface_browser_app.start(&app, &svc) == 0);

    /* The page is shown first, as it is without its sheet. */
    browse(app, "https://example.com/page", &now);
    CHECK(surface_browser_page(&page) == 1 && page.sheets == 0 && page.pictures == 0);
    CHECK(site.starts == 1 && page_has("Warm") && page_has("Tail"));
    h_redraw(&hc, 1u);
    CHECK(window_pixels(&hc, 0xC02060u) == 0);
    /* The window is fetching, for whoever shares its fetch slot. */
    CHECK(surface_browser_is_loading() == 1 && page.loading == 0);
    /* Then its sheet is fetched, before its pictures. */
    now += 150000;
    surface_browser_app.tick(app, now);
    CHECK(site.starts == 2 && strcmp(site.asked[1], "https://example.com/site.css") == 0);
    CHECK((surface_browser_page(&page), page.sheets) == 0);
    /* The sheet arrives: the page is laid out with it and drawn. */
    hc.redraws = 0;
    now += 150000;
    surface_browser_app.tick(app, now);
    CHECK(surface_browser_page(&page) == 1 && page.sheets == 1 && hc.redraws >= 1);
    CHECK(window_pixels(&hc, 0xC02060u) > 500);
    CHECK(page_has("Warm") && page_has("Tail") && status_has("HTTPS 200"));
    CHECK(site.starts == 2 && surface_browser_is_loading() == 1);
    /* Its pictures follow. */
    now += 150000;
    surface_browser_app.tick(app, now);
    CHECK(site.starts == 3 && strcmp(site.asked[2], "https://example.com/pic.png") == 0);
    for (int i = 0; i < 6; i++) {
        now += 150000;
        surface_browser_app.tick(app, now);
        (void)work_run(0);
    }
    CHECK((surface_browser_page(&page), page.pictures) == 1 && page.sheets == 1);
    CHECK(window_pixels(&hc, 0x4080F0u) == 40 * 30 && window_pixels(&hc, 0xC02060u) > 500);
    CHECK(surface_browser_is_loading() == 0 && site.starts == 3);

    /* The link is read from the page's source as the fetch reduces it. */
    browse(app, "https://example.com/raw", &now);
    for (int i = 0; i < 3; i++) {
        now += 150000;
        surface_browser_app.tick(app, now);
    }
    CHECK((surface_browser_page(&page), page.sheets) == 1 && page_has("Source"));
    CHECK(window_pixels(&hc, 0xC02060u) > 500);

    /* A page with no link is not laid out again, and has no sheet. */
    site.starts = 0;
    browse(app, "https://example.com/other", &now);
    CHECK(surface_browser_is_loading() == 0);
    for (int i = 0; i < 3; i++) {
        now += 150000;
        surface_browser_app.tick(app, now);
    }
    CHECK(site.starts == 1 && (surface_browser_page(&page), page.sheets) == 0);
    h_redraw(&hc, 1u);
    CHECK(window_pixels(&hc, 0xC02060u) == 0 && page_has("Another page"));

    /* A link with no rel is no sheet, in the form the fetch copies a
     * sheet's link as or in any other. */
    site.starts = 0;
    browse(app, "https://example.com/forged", &now);
    for (int i = 0; i < 3; i++) {
        now += 150000;
        surface_browser_app.tick(app, now);
    }
    CHECK(site.starts == 1 && (surface_browser_page(&page), page.sheets) == 0 &&
          page_has("Forged"));

    /* A sheet that is not there leaves the page as shown; its pictures
     * are fetched all the same. */
    site.starts = 0;
    browse(app, "https://example.com/bare", &now);
    for (int i = 0; i < 8; i++) {
        now += 150000;
        surface_browser_app.tick(app, now);
        (void)work_run(0);
    }
    CHECK(site.starts == 3 && strcmp(site.asked[1], "https://example.com/gone.css") == 0 &&
          strcmp(site.asked[2], "https://example.com/pic.png") == 0);
    CHECK((surface_browser_page(&page), page.sheets) == 0 && page.pictures == 1);
    CHECK(window_pixels(&hc, 0xC02060u) == 0 && page_has("Bare"));
    CHECK(surface_browser_is_loading() == 0);

    /* Leaving a page ends the fetch of its sheet, and the page after it
     * is not laid out with it. */
    site.starts = 0;
    browse(app, "https://example.com/page", &now);
    now += 150000;
    surface_browser_app.tick(app, now);
    CHECK(site.starts == 2 && strcmp(site.asked[1], "https://example.com/site.css") == 0);
    site.cancels = 0;
    {
        uint32_t sheet_id = site.id;

        surface_browser_open_url("about:home");
        CHECK(site.cancels >= 1 && site.cancelled_id == sheet_id);
    }
    for (int i = 0; i < 4; i++) {
        now += 150000;
        surface_browser_app.tick(app, now);
    }
    CHECK(site.starts == 2 && (surface_browser_page(&page), page.sheets) == 0);
    CHECK(surface_browser_is_loading() == 0 && page_has("12 pictures"));
    h_redraw(&hc, 1u);
    CHECK(window_pixels(&hc, 0xC02060u) == 0);

    /* A reader who moved the page before its sheet arrived stays at the
     * offset reached: the mark at the page's top stays out of sight. */
    browse(app, "https://example.com/long", &now);
    h_redraw(&hc, 1u);
    CHECK(page_has("Top mark") && window_pixels(&hc, 0x20C060u) == 0);
    send_key(app, TIKU_KEY_PAGE_DOWN, 0u);
    send_key(app, TIKU_KEY_PAGE_DOWN, 0u);
    for (int i = 0; i < 3; i++) {
        now += 150000;
        surface_browser_app.tick(app, now);
    }
    CHECK((surface_browser_page(&page), page.sheets) == 1);
    h_redraw(&hc, 1u);
    CHECK(window_pixels(&hc, 0x20C060u) == 0);
    /* One who did not is at the page's top, where the mark now shows. */
    browse(app, "https://example.com/long", &now);
    for (int i = 0; i < 3; i++) {
        now += 150000;
        surface_browser_app.tick(app, now);
    }
    h_redraw(&hc, 1u);
    CHECK((surface_browser_page(&page), page.sheets) == 1 && window_pixels(&hc, 0x20C060u) > 500);
    /* One who came for a fragment is taken to where the sheet puts it:
     * 900 pixels further down the page. */
    browse(app, "https://example.com/long#low", &now);
    h_redraw(&hc, 1u);
    CHECK(window_pixels(&hc, 0xC02060u) == 0 && window_pixels(&hc, 0x20C060u) == 0);
    for (int i = 0; i < 3; i++) {
        now += 150000;
        surface_browser_app.tick(app, now);
    }
    h_redraw(&hc, 1u);
    CHECK((surface_browser_page(&page), page.sheets) == 1);
    CHECK(window_pixels(&hc, 0xC02060u) > 500 && window_pixels(&hc, 0x20C060u) == 0);

    /* A reader who comes back to a page is taken to the offset it was
     * left at, which the page is long enough for only with its sheet. */
    browse(app, "https://example.com/long", &now);
    for (int i = 0; i < 3; i++) {
        now += 150000;
        surface_browser_app.tick(app, now);
    }
    send_key(app, TIKU_KEY_END, 0u);
    h_redraw(&hc, 1u);
    CHECK(window_pixels(&hc, 0x2060C0u) > 500 && window_pixels(&hc, 0x20C060u) == 0);
    browse(app, "https://example.com/other", &now);
    CHECK(page_has("Another page"));
    send_click(app, 20, 20);
    for (int i = 0; i < 2000 && surface_browser_page(&page) && page.loading; i++) {
        now += 150000;
        surface_browser_app.tick(app, now);
    }
    CHECK(page_has("End mark") && (surface_browser_page(&page), page.sheets) == 0);
    for (int i = 0; i < 3; i++) {
        now += 150000;
        surface_browser_app.tick(app, now);
    }
    h_redraw(&hc, 1u);
    CHECK((surface_browser_page(&page), page.sheets) == 1);
    CHECK(window_pixels(&hc, 0x2060C0u) > 500 && window_pixels(&hc, 0x20C060u) == 0 &&
          window_pixels(&hc, 0xC02060u) == 0);

    /* A window closed while its sheet is fetched gives the fetch up. */
    browse(app, "https://example.com/page", &now);
    now += 150000;
    surface_browser_app.tick(app, now);
    site.cancels = 0;
    {
        uint32_t sheet_id = site.id;

        surface_browser_app.stop(app);
        CHECK(site.cancels >= 1 && site.cancelled_id == sheet_id);
    }
    surface_browser_set_fetch_ops(NULL, NULL);
    free(hc.px);
    free(pic);
}

/*---------------------------------------------------------------------------*/
/* THE PAGE AREA'S PIXELS UNDER A SCROLL                                     */
/*---------------------------------------------------------------------------*/

/* The window the part repaints of the browser are made on, or NULL to
 * refuse them: the browser then asks for its whole window. */
static host_ctx_t *damage_host;
static int         damage_calls;
static tiku_rect_t damage_last;

/* Draw the window as the desktop draws a part of one: with the drawing
 * held to @p rect. */
static void paint_part(host_ctx_t *hc, tiku_rect_t rect)
{
    tiku_clip_damage(&hc->surf, &rect);
    hc->paint(hc->paint_ctx, 1u, &hc->surf);
    tiku_clip_damage(&hc->surf, NULL);
}

/* The desktop's part repaint of a window. */
int tiku_trk_builtin_shell_embed_damage(const char *descriptor_id,
                                        uint32_t win_id, tiku_rect_t rect)
{
    host_ctx_t *hc = damage_host;

    (void)descriptor_id;
    (void)win_id;
    if (hc == NULL || hc->paint == NULL) return 0;
    damage_calls++;
    damage_last = rect;
    paint_part(hc, rect);
    return 1;
}

/* The browser's layout of a window w by h: its page well, the page area
 * inside it, its scroll bar and its address field. */
#define SCROLL_WELL_Y   67
#define SCROLL_VP_X     18
#define SCROLL_VP_Y     75
#define SCROLL_VP_W(w)  ((w) - 52)
#define SCROLL_VP_H(h)  ((h) - 107)
#define SCROLL_SB_X(w)  ((w) - 24)
#define SCROLL_SB_H(h)  ((h) - 91)
#define SCROLL_URL_X    200
#define SCROLL_URL_Y    20
#define SCROLL_UNDRAWN  0x00FE01FEu

static uint32_t window_hash(const host_ctx_t *hc)
{
    uint32_t h = 2166136261u;

    for (int i = 0; i < hc->surf.w * hc->surf.h; i++) {
        h = (h ^ (hc->px[i] & 0xFFFFFFu)) * 16777619u;
    }
    return h;
}

static void window_size(host_ctx_t *hc, int w, int h)
{
    free(hc->px);
    hc->px = calloc((size_t)w * (size_t)h, sizeof *hc->px);
    hc->surf.px = hc->px;
    hc->surf.w = w;
    hc->surf.h = h;
    hc->surf.clip = (tiku_rect_t){ 0, 0, w, h };
}

static void send_pointer(void *app, int type, int x, int y)
{
    tiku_event_t ev;

    memset(&ev, 0, sizeof ev);
    ev.type = type;
    ev.button = 1;
    ev.x = x;
    ev.y = y;
    (void)surface_browser_app.event(app, &ev);
}

static void send_wheel(void *app, int dy)
{
    tiku_event_t ev;

    memset(&ev, 0, sizeof ev);
    ev.type = TIKU_EVENT_WHEEL;
    ev.dy = dy;
    ev.x = 300;
    ev.y = 200;
    (void)surface_browser_app.event(app, &ev);
}

/* Have the whole window drawn with none of the pixels the browser keeps:
 * on a surface that names a list to record on, which this build never
 * writes to, the browser draws the page itself.  The window is first
 * filled with a colour no theme has. */
static void draw_afresh(host_ctx_t *hc)
{
    static int no_list;

    for (int i = 0; i < hc->surf.w * hc->surf.h; i++) hc->px[i] = SCROLL_UNDRAWN;
    hc->surf.record = (struct tiku_dl *)&no_list;
    hc->paint(hc->paint_ctx, 1u, &hc->surf);
    hc->surf.record = NULL;
}

static unsigned scroll_rng;

static int scroll_pick(int n)
{
    scroll_rng = scroll_rng * 1103515245u + 12345u;
    return (int)((scroll_rng >> 16) % (unsigned)n);
}

/* Open a window on the long page of @p site and draw it. */
static void *scroll_open(site_t *site, host_ctx_t *hc, tiku_app_services_t *svc,
                         int64_t *now)
{
    surface_browser_page_t page;
    void *app = NULL;

    memset(hc, 0, sizeof *hc);
    memset(svc, 0, sizeof *svc);
    svc->ctx = hc;
    svc->open_drawn = h_open_drawn;
    svc->redraw = h_redraw;
    svc->sizeable = h_sizeable;
    site->starts = 0;
    surface_browser_set_fetch_ops(&site_ops, site);
    tiku_theme_set(NULL);
    CHECK(surface_browser_app.start(&app, svc) == 0);
    browse(app, "https://example.com/scroll", now);
    for (int i = 0; i < 12; i++) {
        *now += 150000;
        surface_browser_app.tick(app, *now);
        (void)work_run(0);
    }
    CHECK(surface_browser_page(&page) == 1 && page.sheets == 1 && page.pictures == 1);
    CHECK(surface_browser_is_loading() == 0);
    h_redraw(hc, 1u);
    return app;
}

static void scroll_close(void *app, host_ctx_t *hc)
{
    surface_browser_app.stop(app);
    surface_browser_set_fetch_ops(NULL, NULL);
    damage_host = NULL;
    tiku_theme_set(NULL);
    free(hc->px);
}

#define SCROLL_STEPS 1500

/**
 * Open the long page and make SCROLL_STEPS changes of its place, its
 * focus, its toolbar, its theme and its window, chosen by a fixed
 * sequence, with the page loaded again now and then.  With @p afresh the
 * window is drawn after each with none of the pixels the browser keeps;
 * without it the window is as the browser's own repaints leave it.
 * @p hash takes the window's pixels after each step and @p rows the rows
 * of the page area drawn in all.
 */
static void scroll_run(site_t *site, int afresh, int partial, uint32_t *hash,
                       unsigned long *rows)
{
    static const int sizes[5][2] = {
        { 740, 440 }, { 600, 440 }, { 740, 400 }, { 600, 380 }, { 820, 520 }
    };
    host_ctx_t hc;
    tiku_app_services_t svc;
    surface_browser_page_t page;
    int64_t now = 0;
    int w = 740, h = 440, held = 0, hx = 0, hy = 0, dark = 0;
    void *app = scroll_open(site, &hc, &svc, &now);

    damage_host = partial ? &hc : NULL;
    scroll_rng = 20261226u;
    for (int step = 0; step < SCROLL_STEPS; step++) {
        int kind = held ? 3 : scroll_pick(16);

        if (kind == 0 || kind == 1) {
            send_wheel(app, scroll_pick(2) ? scroll_pick(3) + 1 : -(scroll_pick(3) + 1));
        } else if (kind == 2) {
            static const int keys[4] = { TIKU_KEY_DOWN, TIKU_KEY_UP,
                                         TIKU_KEY_PAGE_DOWN, TIKU_KEY_PAGE_UP };
            send_key(app, keys[scroll_pick(4)], 0);
        } else if (kind == 3 || kind == 4) {
            /* A finger on the page: put down, moved eight times by more
             * than a tap moves, and lifted where it is. */
            if (!held) {
                hx = SCROLL_VP_X + 10 + scroll_pick(SCROLL_VP_W(w) - 20);
                hy = SCROLL_VP_Y + 10 + scroll_pick(SCROLL_VP_H(h) - 20);
                send_pointer(app, TIKU_EVENT_POINTER_DOWN, hx, hy);
                held = 9;
            } else if (held > 1) {
                hy += held == 9 ? (scroll_pick(2) ? 24 : -24) : scroll_pick(81) - 40;
                send_pointer(app, TIKU_EVENT_POINTER_MOVE, hx, hy);
                held--;
            } else {
                send_pointer(app, TIKU_EVENT_POINTER_UP, hx, hy);
                held = 0;
            }
        } else if (kind == 5) {
            /* The scroll bar: an arrow, or the track at a random height. */
            int y = SCROLL_WELL_Y + (scroll_pick(4) == 0 ? 4 :
                                     scroll_pick(3) == 0 ? SCROLL_SB_H(h) - 4 :
                                     20 + scroll_pick(SCROLL_SB_H(h) - 40));
            send_pointer(app, TIKU_EVENT_POINTER_DOWN, SCROLL_SB_X(w) + 8, y);
            send_pointer(app, TIKU_EVENT_POINTER_MOVE, SCROLL_SB_X(w) + 8,
                         y + scroll_pick(121) - 60);
            send_pointer(app, TIKU_EVENT_POINTER_UP, SCROLL_SB_X(w) + 8, y);
        } else if (kind == 6) {
            send_key(app, TIKU_KEY_TAB, scroll_pick(3) == 0 ? TIKU_MOD_SHIFT : 0);
        } else if (kind == 7) {
            send_key(app, scroll_pick(2) ? TIKU_KEY_HOME : TIKU_KEY_END, 0);
        } else if (kind == 8 && scroll_pick(4) == 0) {
            /* The theme changes under the window, which is then drawn. */
            dark = !dark;
            tiku_theme_set(dark ? tiku_theme_dark() : NULL);
            h_redraw(&hc, 1u);
        } else if (kind == 9 && scroll_pick(4) == 0) {
            /* The window takes another size, and is drawn at it. */
            int pick = scroll_pick(5);

            w = sizes[pick][0];
            h = sizes[pick][1];
            window_size(&hc, w, h);
            h_redraw(&hc, 1u);
        } else if (kind == 10 && scroll_pick(3) == 0) {
            /* Every word selected, or the selection and the focus let go. */
            if (scroll_pick(2)) send_key(app, 'a', TIKU_MOD_CMD);
            else send_key(app, TIKU_KEY_ESCAPE, 0);
        } else if (kind == 11) {
            /* The address field takes the focus, or a key goes to
             * whatever has it. */
            if (scroll_pick(3) == 0) send_click(app, SCROLL_URL_X, SCROLL_URL_Y);
            else send_key(app, scroll_pick(2) ? TIKU_KEY_RIGHT : TIKU_KEY_BACKSPACE, 0);
        } else if (kind == 12 && scroll_pick(8) == 0) {
            /* The page is fetched again: the window shows the fetch
             * under way over the page it has. */
            site->reading = 2;
            surface_browser_open_url("https://example.com/scroll");
        } else if (kind == 13 && scroll_pick(2) == 0) {
            /* A press on a toolbar button, let go off it. */
            send_pointer(app, TIKU_EVENT_POINTER_DOWN, 22, 20);
            send_pointer(app, TIKU_EVENT_POINTER_UP, 22, 300);
        } else {
            send_wheel(app, scroll_pick(2) ? 1 : -1);
        }
        now += 150000;
        surface_browser_app.tick(app, now);
        (void)work_run(0);
        if (afresh) draw_afresh(&hc);
        hash[step] = window_hash(&hc);
    }
    if (afresh) CHECK(window_pixels(&hc, SCROLL_UNDRAWN & 0xFFFFFFu) == 0);
    CHECK(surface_browser_page(&page) == 1 && page_has("Paragraph 0"));
    *rows = page.rows_drawn;
    scroll_close(app, &hc);
}

static void test_browser_scroll(void)
{
    static site_t site;
    static char html[32768];
    static uint32_t fresh[SCROLL_STEPS], whole[SCROLL_STEPS], part[SCROLL_STEPS];
    static const char sheet[] =
        ".c1{background:#c02060}.c2{background:#20c060}"
        ".box{border:2px solid #2060c0;padding:6px;background:#f0e0a0}"
        ".small{font-size:10px}.big{font-size:20px}";
    host_ctx_t hc;
    tiku_app_services_t svc;
    surface_browser_page_t page;
    void *app = NULL;
    int64_t now = 0;
    unsigned long rows_fresh = 0, rows_whole = 0, rows_part = 0, before;
    int vp_h = SCROLL_VP_H(440), step = tiku_measure_height(TIKU_MEASURE_PLAIN) * 3;
    int differ_whole = -1, differ_part = -1, place, distinct = 0;
    uint32_t want;
    tiku_rgb_t *shown;
    size_t n_pic, at;
    uint8_t *pic = make_png(120, 90, 0xFF4080F0u, 0xFFF08040u, &n_pic);

    at = (size_t)snprintf(html, sizeof html,
                          "<html><head><link rel=\"stylesheet\" href=\"site.css\"></head>"
                          "<body><p><a href=\"#near\">Jump</a></p><h1>A long page</h1>"
                          "<p>Before the place.</p><h2 id=\"near\">The place</h2>");
    for (int i = 0; i < 70; i++) {
        at += (size_t)snprintf(html + at, sizeof html - at,
                               "<p>Paragraph %d has <a href=\"/l%d\">a link numbered %d "
                               "whose words are many enough that the link runs from the "
                               "end of one line of the page area on to the next one</a>, "
                               "<u>underlined words</u>, <b>bold words</b> and <s>struck "
                               "words</s>.</p>", i, i, i);
        if (i == 2) at += (size_t)snprintf(html + at, sizeof html - at,
                                           "<img src=\"pic.png\" alt=\"A picture\">");
        if (i % 5 == 1) at += (size_t)snprintf(html + at, sizeof html - at,
            "<table border=\"1\"><tr><td class=\"c1\">Cell %d</td><td class=\"c2\">"
            "<a href=\"/c%d\">A link in a cell</a></td></tr><tr><td>Below</td>"
            "<td class=\"small\">Small words</td></tr></table>", i, i);
        if (i % 7 == 3) at += (size_t)snprintf(html + at, sizeof html - at,
            "<pre>code %d\n  indented\n    twice</pre>", i);
        if (i % 9 == 4) at += (size_t)snprintf(html + at, sizeof html - at,
            "<blockquote>Quoted %d</blockquote><hr>"
            "<p><img alt=\"Words for a picture\"></p>", i);
        if (i % 11 == 5) at += (size_t)snprintf(html + at, sizeof html - at,
            "<div class=\"box\">Boxed %d with <a href=\"/b%d\">its link</a></div>"
            "<h2 class=\"big\">Heading %d</h2>", i, i, i);
    }
    snprintf(html + at, sizeof html - at, "<p>The end</p></body></html>");
    CHECK(strlen(html) + 64u < sizeof html);

    memset(&site, 0, sizeof site);
    site_add(&site, "/scroll", html, strlen(html), "text/html");
    site_add(&site, "/site.css", sheet, sizeof sheet - 1u, "text/css");
    site_add(&site, "/pic.png", pic, n_pic, "image/png");

    /* A window left to the browser's own repaints shows, after each of
     * the changes, what it shows drawn with none of the pixels the
     * browser keeps: when the browser is given its whole window to draw,
     * and when it is given the part it asks for. */
    scroll_run(&site, 1, 0, fresh, &rows_fresh);
    scroll_run(&site, 0, 0, whole, &rows_whole);
    scroll_run(&site, 0, 1, part, &rows_part);
    for (int i = SCROLL_STEPS - 1; i >= 0; i--) {
        if (whole[i] != fresh[i]) differ_whole = i;
        if (part[i] != fresh[i]) differ_part = i;
    }
    if (differ_whole >= 0) fprintf(stderr, "whole-window repaints differ at step %d\n", differ_whole);
    if (differ_part >= 0) fprintf(stderr, "part repaints differ at step %d\n", differ_part);
    CHECK(differ_whole < 0);
    CHECK(differ_part < 0);
    /* The changes moved the page: the window was not one picture. */
    for (int i = 1; i < SCROLL_STEPS; i++) distinct += fresh[i] != fresh[i - 1];
    CHECK(distinct > SCROLL_STEPS / 2);
    /* The three runs drew the same rows, under a quarter of the rows of
     * the smallest page area drawn whole at each step. */
    CHECK(rows_whole == rows_fresh && rows_part == rows_fresh);
    CHECK(rows_whole > 0 &&
          rows_whole * 4ul < (unsigned long)SCROLL_STEPS * (unsigned long)SCROLL_VP_H(380));

    /* The rows a change draws, and the part of the window it asks for. */
    app = scroll_open(&site, &hc, &svc, &now);
    damage_host = &hc;
    CHECK(surface_browser_page(&page) == 1 && page.place == 0);
    before = page.rows_drawn;
    /* The toolbar is drawn: its rows are not all of the panel's colour. */
    {
        int marks = 0;

        for (int i = 0; i < 740 * 60; i++) marks += (hc.px[i] & 0xFFFFFFu) != (hc.px[0] & 0xFFFFFFu);
        CHECK(marks > 2000);
    }
    /* A window drawn again with nothing changed draws no row. */
    h_redraw(&hc, 1u);
    CHECK((surface_browser_page(&page), page.rows_drawn) == before);
    /* A turn of the wheel draws the rows it brings in, and asks for the
     * window from the page well down. */
    damage_calls = 0;
    hc.redraws = 0;
    send_wheel(app, -1);
    CHECK(surface_browser_page(&page) == 1 && page.place == step);
    CHECK(page.rows_drawn == before + (unsigned long)step);
    CHECK(damage_calls == 1 && hc.redraws == 0);
    CHECK(damage_last.x == 0 && damage_last.y == SCROLL_WELL_Y &&
          damage_last.w == 740 && damage_last.h == 440 - SCROLL_WELL_Y);
    before = page.rows_drawn;
    send_wheel(app, 1);
    CHECK((surface_browser_page(&page), page.place) == 0);
    CHECK(page.rows_drawn == before + (unsigned long)step);
    /* The toolbar above the part asked for is left as it is. */
    for (int i = 0; i < 740 * SCROLL_WELL_Y; i++) hc.px[i] = SCROLL_UNDRAWN;
    send_wheel(app, -2);
    {
        int kept = 0;

        for (int i = 0; i < 740 * SCROLL_WELL_Y; i++) kept += hc.px[i] == SCROLL_UNDRAWN;
        CHECK(kept == 740 * SCROLL_WELL_Y);
    }
    h_redraw(&hc, 1u);
    CHECK(window_pixels(&hc, SCROLL_UNDRAWN & 0xFFFFFFu) == 0);
    /* A move of the page area's height or more draws every row once. */
    before = (surface_browser_page(&page), page.rows_drawn);
    place = page.place;
    send_key(app, TIKU_KEY_PAGE_DOWN, 0);
    CHECK((surface_browser_page(&page), page.rows_drawn) == before + (unsigned long)vp_h);
    CHECK(page.place == place + vp_h);
    before = page.rows_drawn;
    send_key(app, TIKU_KEY_END, 0);
    CHECK((surface_browser_page(&page), page.rows_drawn) == before + (unsigned long)vp_h);
    /* A move of one row less draws that many. */
    place = page.place;
    before = page.rows_drawn;
    send_pointer(app, TIKU_EVENT_POINTER_DOWN, 700, 100);
    send_pointer(app, TIKU_EVENT_POINTER_MOVE, 700, 100 + vp_h - 1);
    CHECK((surface_browser_page(&page), page.place) == place - (vp_h - 1));
    CHECK(page.rows_drawn == before + (unsigned long)(vp_h - 1));
    send_pointer(app, TIKU_EVENT_POINTER_UP, 700, 100 + vp_h - 1);
    CHECK((surface_browser_page(&page), page.rows_drawn) == before + (unsigned long)(vp_h - 1));
    /* The focus on a link draws the rows of the link, not the page. */
    send_key(app, TIKU_KEY_HOME, 0);
    before = (surface_browser_page(&page), page.rows_drawn);
    send_key(app, TIKU_KEY_TAB, 0);
    surface_browser_page(&page);
    CHECK(page.rows_drawn > before + (unsigned long)page.place);
    CHECK(page.rows_drawn < before + (unsigned long)page.place + (unsigned long)(vp_h / 4));
    send_key(app, TIKU_KEY_ESCAPE, 0);
    /* A surface that records what is drawn on it is drawn from the page:
     * none of the kept rows is drawn for it, also under another theme. */
    before = (surface_browser_page(&page), page.rows_drawn);
    tiku_theme_set(tiku_theme_dark());
    draw_afresh(&hc);
    CHECK((surface_browser_page(&page), page.rows_drawn) == before);
    CHECK(window_pixels(&hc, SCROLL_UNDRAWN & 0xFFFFFFu) == 0);
    tiku_theme_set(NULL);
    h_redraw(&hc, 1u);
    /* A change of the toolbar alone draws no row and asks for the
     * window: the address field taking the focus, a key in it, a button
     * pressed. */
    before = (surface_browser_page(&page), page.rows_drawn);
    damage_calls = 0;
    hc.redraws = 0;
    send_pointer(app, TIKU_EVENT_POINTER_DOWN, SCROLL_URL_X, SCROLL_URL_Y);
    CHECK(damage_calls == 0 && hc.redraws == 1);
    send_pointer(app, TIKU_EVENT_POINTER_UP, SCROLL_URL_X, SCROLL_URL_Y);
    send_key(app, TIKU_KEY_RIGHT, 0);
    CHECK(damage_calls == 0 && hc.redraws >= 2);
    CHECK((surface_browser_page(&page), page.rows_drawn) == before);
    /* A turn of the wheel leaves the focus where it is: a part is asked
     * for.  A press on the page takes the focus from the address field:
     * the window is asked for, and shows the field without it. */
    send_wheel(app, -1);
    CHECK(damage_calls == 1);
    hc.redraws = 0;
    send_pointer(app, TIKU_EVENT_POINTER_DOWN, 700, 300);
    send_pointer(app, TIKU_EVENT_POINTER_UP, 700, 300);
    CHECK(hc.redraws == 1 && damage_calls == 2);
    want = window_hash(&hc);
    draw_afresh(&hc);
    CHECK(window_hash(&hc) == want);
    before = (surface_browser_page(&page), page.rows_drawn);
    hc.redraws = 0;
    send_pointer(app, TIKU_EVENT_POINTER_DOWN, 22, 20);
    CHECK(hc.redraws == 1 && (surface_browser_page(&page), page.rows_drawn) == before);
    send_pointer(app, TIKU_EVENT_POINTER_UP, 22, 300);
    /* A link to a place in the page moves the page there, and draws the
     * rows the move brings in. */
    send_key(app, TIKU_KEY_HOME, 0);
    before = (surface_browser_page(&page), page.rows_drawn);
    damage_calls = 0;
    send_click(app, SCROLL_VP_X + 8, SCROLL_VP_Y + 8);
    surface_browser_page(&page);
    CHECK(page.place > 0 && page.place < vp_h && page_has("Paragraph 0"));
    CHECK(page.rows_drawn < before + (unsigned long)page.place + (unsigned long)(vp_h / 4));
    CHECK(damage_calls == 2);
    /* While a page is fetched the status line and the stripe change at
     * each poll: a part is asked for and no row is drawn. */
    send_key(app, TIKU_KEY_HOME, 0);
    site.reading = 3;
    surface_browser_open_url("https://example.com/scroll");
    now += 150000;
    surface_browser_app.tick(app, now);
    before = (surface_browser_page(&page), page.rows_drawn);
    damage_calls = 0;
    hc.redraws = 0;
    now += 150000;
    surface_browser_app.tick(app, now);
    CHECK(surface_browser_is_loading() == 1);
    CHECK(damage_calls == 1 && hc.redraws == 0);
    CHECK((surface_browser_page(&page), page.rows_drawn) == before);
    want = window_hash(&hc);
    draw_afresh(&hc);
    CHECK(window_hash(&hc) == want);
    for (int i = 0; i < 40; i++) {
        now += 150000;
        surface_browser_app.tick(app, now);
        (void)work_run(0);
    }
    CHECK(surface_browser_is_loading() == 0 && page_has("Paragraph 0"));
    /* A theme put under the window draws every row, as does a selection
     * of every word. */
    before = (surface_browser_page(&page), page.rows_drawn);
    tiku_theme_set(tiku_theme_dark());
    h_redraw(&hc, 1u);
    CHECK((surface_browser_page(&page), page.rows_drawn) == before + (unsigned long)vp_h);
    before = page.rows_drawn;
    send_key(app, 'a', TIKU_MOD_CMD);
    CHECK((surface_browser_page(&page), page.rows_drawn) == before + (unsigned long)vp_h);
    send_key(app, TIKU_KEY_ESCAPE, 0);
    tiku_theme_set(NULL);
    h_redraw(&hc, 1u);
    /* A part of the window drawn alone holds what the whole window
     * shows there, and nothing is drawn outside it: with the rows the
     * browser keeps begun partway down the page area. */
    send_key(app, TIKU_KEY_HOME, 0);
    send_pointer(app, TIKU_EVENT_POINTER_DOWN, 700, 300);
    send_pointer(app, TIKU_EVENT_POINTER_MOVE, 700, 300 - 457);
    send_pointer(app, TIKU_EVENT_POINTER_UP, 700, 300 - 457);
    CHECK((surface_browser_page(&page), page.place) == 457 && 457 % vp_h != 0);
    draw_afresh(&hc);
    shown = malloc(740u * 440u * sizeof *shown);
    memcpy(shown, hc.px, 740u * 440u * sizeof *shown);
    scroll_rng = 7u;
    {
        int wrong = 0;

        for (int n = 0; n < 60; n++) {
            tiku_rect_t r = { scroll_pick(700), scroll_pick(400), 0, 0 };

            r.w = 1 + scroll_pick(740 - r.x);
            r.h = 1 + scroll_pick(440 - r.y);
            if (n == 0) r = (tiku_rect_t){ 100, 150, 200, 100 };    /* in the page */
            if (n == 1) r = (tiku_rect_t){ 0, 0, 740, 60 };         /* the toolbar */
            if (n == 2) r = (tiku_rect_t){ 0, 60, 740, 30 };        /* the well's top */
            if (n == 3) r = (tiku_rect_t){ 5, 300, 30, 140 };       /* its left edge */
            for (int i = 0; i < 740 * 440; i++) hc.px[i] = SCROLL_UNDRAWN;
            paint_part(&hc, r);
            for (int y = 0; y < 440; y++) {
                for (int x = 0; x < 740; x++) {
                    int in = x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
                    tiku_rgb_t is = hc.px[y * 740 + x];

                    wrong += in ? (is & 0xFFFFFFu) != (shown[y * 740 + x] & 0xFFFFFFu)
                                : is != SCROLL_UNDRAWN;
                }
            }
        }
        CHECK(wrong == 0);
    }
    free(shown);
    h_redraw(&hc, 1u);
    /* A window of another height holds other rows: all are drawn. */
    before = (surface_browser_page(&page), page.rows_drawn);
    window_size(&hc, 740, 400);
    h_redraw(&hc, 1u);
    CHECK((surface_browser_page(&page), page.rows_drawn) ==
          before + (unsigned long)SCROLL_VP_H(400));
    /* With no part repaint to be had the browser asks for its window. */
    damage_host = NULL;
    hc.redraws = 0;
    before = page.rows_drawn;
    send_wheel(app, -1);
    CHECK(hc.redraws == 1);
    CHECK((surface_browser_page(&page), page.rows_drawn) == before + (unsigned long)step);
    scroll_close(app, &hc);
    free(pic);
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
    test_binary_fetch();
    test_pictures();
    test_browser_pictures();
    test_styles();
    test_browser_styles();
    test_browser_scroll();

    printf("test_browser: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
