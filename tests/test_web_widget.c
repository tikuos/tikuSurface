/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_web_widget.c - Web Page widget tests
 *
 * Exercises the floating web view on the host and can render a preview of the
 * window.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "widgets_web.h"
#include "browser.h"
#include "browser_http.h"
#include "tiku_font.h"
#include "tiku_gfx.h"
#include "tiku_trk_builtin.h"
#include "tiku_window.h"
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

static int  damage_calls;
static int  launch_calls;
static char last_launch_id[32];
static char last_browser_url[SURFACE_BROWSER_URL_MAX];
static int  browser_loading_flag;

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

void tiku_trk_builtin_damage(tiku_window_t *w, tiku_rect_t rect)
{
    (void)w; (void)rect;
    damage_calls++;
}

int tiku_trk_builtin_shell_embed_raise(const char *app_id)
{
    (void)app_id;
    return 0;
}

int tiku_trk_builtin_shell_launch(const char *id)
{
    launch_calls++;
    snprintf(last_launch_id, sizeof last_launch_id, "%s", id ? id : "");
    return 1;
}

void surface_browser_open_url(const char *url)
{
    snprintf(last_browser_url, sizeof last_browser_url, "%s", url ? url : "");
}

int surface_browser_is_loading(void)
{
    return browser_loading_flag;
}

const tiku_app_descriptor_t surface_browser_app = {
    .id = "org.tikuos.browser",
    .name = "TikuBrowser"
};

/*---------------------------------------------------------------------------*/
/* MOCK ASYNC FETCH BACKEND                                                  */
/*---------------------------------------------------------------------------*/

typedef struct {
    uint32_t                       next_id;
    uint32_t                       last_id;
    int                            start_count;
    int                            cancel_count;
    int                            poll_step;
    surface_browser_url_t          last_url;
    surface_browser_fetch_status_t next_result;
    size_t                         read_off;      /* body bytes handed over */
    size_t                         read_piece;    /* bytes per read, 0 for 61 */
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
    if (m->poll_step == 1) {
        out->state = SURFACE_BROWSER_FETCH_READING;
        return;
    }
    *out = m->next_result;
    out->req_id = req_id;
    out->body = NULL;
}

static void mock_cancel(void *ctx, uint32_t req_id)
{
    mock_fetch_t *m = ctx;
    (void)req_id;
    m->cancel_count++;
}

static void tap(tiku_window_t *w, int x, int y)
{
    tiku_event_t ev = { .type = TIKU_EVENT_POINTER_DOWN, .button = 1u,
                        .x = x, .y = y };
    w->event(w, &ev, NULL);
    ev.type = TIKU_EVENT_POINTER_UP;
    w->event(w, &ev, NULL);
}

static void save_ppm(const tiku_surface_t *s, tiku_rect_t crop, const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", crop.w, crop.h);
    for (int y = 0; y < crop.h; y++) {
        for (int x = 0; x < crop.w; x++) {
            tiku_rgb_t c = s->px[(crop.y + y) * s->w + (crop.x + x)];
            unsigned char rgb[3] = {
                (unsigned char)((c >> 16) & 0xffu),
                (unsigned char)((c >> 8) & 0xffu),
                (unsigned char)(c & 0xffu)
            };
            fwrite(rgb, 1u, 3u, f);
        }
    }
    fclose(f);
}

static const char npr_sample_html[] =
    "<h1>NPR Text Headlines</h1>"
    "<p>Top stories formatted cleanly for lightweight embedded browsers.</p>"
    "<ul>"
    "<li><a href='/story/1'>Global chipmakers expand RISC-V tooling</a></li>"
    "<li><a href='/story/2'>Open wireless firmware reaches low-power displays</a></li>"
    "<li><a href='/story/3'>Weekend weather outlook across Southeast Asia</a></li>"
    "</ul>"
    "<p>Additional paragraph line 1 for touch scroll verification.</p>"
    "<p>Additional paragraph line 2 for touch scroll verification.</p>"
    "<p>Additional paragraph line 3 for touch scroll verification.</p>";

/*---------------------------------------------------------------------------*/
/* TEST CASES                                                                */
/*---------------------------------------------------------------------------*/

int main(int argc, char **argv)
{
    const char *render_dir = (argc >= 3 && strcmp(argv[1], "--render") == 0)
                                 ? argv[2] : NULL;
    mock_fetch_t mf;
    surface_browser_fetch_ops_t ops;
    surface_web_widget_status_t st;
    tiku_workspace_t *ws;
    tiku_surface_t *surf;
    tiku_window_t *w;
    tiku_rect_t area = { 0, 28, 1024, 572 };
    int dirty = 0;

    memset(&mf, 0, sizeof mf);
    ops.start = mock_start;
    ops.poll = mock_poll;
    ops.cancel = mock_cancel;
    ops.read = mock_read;
    surface_browser_set_fetch_ops(&ops, &mf);

    /* Configure URL + auto-refresh before opening widget. */
    CHECK(surface_web_widget_set_url("javascript:alert(1)") == 0);
    CHECK(surface_web_widget_set_url("text.npr.org") == 1);
    CHECK(surface_web_widget_set_refresh_min(7) == 0);
    CHECK(surface_web_widget_set_refresh_min(5) == 1);

    surface_web_widget_status(&st);
    CHECK(st.open == 0);
    CHECK(strcmp(st.url, "https://text.npr.org/") == 0);
    CHECK(st.refresh_min == 5u);

    /* Prepare mock response and open floating widget. */
    memset(&mf.next_result, 0, sizeof mf.next_result);
    mf.next_result.state = SURFACE_BROWSER_FETCH_DONE;
    mf.next_result.status_code = 200u;
    mf.next_result.is_tls = 1u;
    mf.next_result.body = npr_sample_html;
    mf.next_result.body_len = (uint32_t)strlen(npr_sample_html);
    snprintf(mf.next_result.final_url, sizeof mf.next_result.final_url,
             "https://text.npr.org/");
    snprintf(mf.next_result.content_type, sizeof mf.next_result.content_type,
             "text/html");

    surf = tiku_surface_new(1024, 600, TIKU_C_BACKDROP);
    ws = tiku_workspace_new(surf);
    CHECK(ws != NULL && surf != NULL);

    w = surface_web_widget_open(ws, area, &dirty, NULL);
    CHECK(w != NULL && w->open);
    CHECK(mf.start_count == 1);
    CHECK(strcmp(mf.last_url.host, "text.npr.org") == 0);

    surface_web_widget_tick(200000);
    surface_web_widget_tick(400000);

    surface_web_widget_status(&st);
    CHECK(st.open == 1);
    CHECK(st.loading == 0u);
    CHECK(st.status_code == 200u);

    tiku_theme_set(NULL);
    tiku_workspace_draw(ws);
    if (render_dir != NULL) {
        char p[256];
        snprintf(p, sizeof p, "%s/web_widget_light.ppm", render_dir);
        save_ppm(surf, w->frame, p);
        tiku_theme_set(tiku_theme_dark());
        tiku_workspace_draw(ws);
        snprintf(p, sizeof p, "%s/web_widget_dark.ppm", render_dir);
        save_ppm(surf, w->frame, p);
        tiku_theme_set(NULL);
        tiku_workspace_draw(ws);
    }

    /* Touch scroll inside HTML body does not re-fetch or launch. */
    {
        tiku_rect_t r = tiku_window_content(w);
        tiku_event_t ev;
        int before = mf.start_count;
        memset(&ev, 0, sizeof ev);
        ev.type = TIKU_EVENT_POINTER_DOWN;
        ev.button = 1u;
        ev.x = r.x + 120;
        ev.y = r.y + 180;
        w->event(w, &ev, NULL);
        ev.type = TIKU_EVENT_POINTER_MOVE;
        ev.y = r.y + 120;
        w->event(w, &ev, NULL);
        ev.type = TIKU_EVENT_POINTER_UP;
        w->event(w, &ev, NULL);
        CHECK(mf.start_count == before);
    }

    /* Tap Open button in widget header -> hands URL to TikuBrowser and launches. */
    {
        tiku_rect_t r = tiku_window_content(w);
        tap(w, r.x + r.w - 26, r.y + 20);
        CHECK(launch_calls == 1);
        CHECK(strcmp(last_launch_id, "browser") == 0);
        CHECK(strcmp(last_browser_url, "https://text.npr.org/") == 0);
    }

    /* Tap Reload button -> starts a fresh fetch. */
    {
        tiku_rect_t r = tiku_window_content(w);
        int before = mf.start_count;
        tap(w, r.x + r.w - 86, r.y + 20);
        CHECK(mf.start_count == before + 1);
    }

    /* Close cleanly frees HTML view and cancels in-flight fetch. */
    surface_web_widget_close();
    CHECK(mf.cancel_count >= 1);
    surface_web_widget_status(&st);
    CHECK(st.open == 0);

    tiku_workspace_free(ws);
    tiku_surface_free(surf);
    surface_browser_set_fetch_ops(NULL, NULL);

    printf("test_web_widget: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
