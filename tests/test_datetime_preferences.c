/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_datetime_preferences.c - Date and time settings tests
 *
 * Exercises time zone selection from the map and checks the corresponding
 * controls in Settings.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "datetime_preferences.h"
#include "bridge_os.h"
#include "timezone.h"
#include "widgets.h"
#include "tiku_gfx.h"
#include "tiku_posix.h"
#include "tiku_remote.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
/* MOCK VFS + DESKTOP SERVICES                                               */
/*---------------------------------------------------------------------------*/

static int mock_clock_state = SURFACE_CLOCK_SET;
static char mock_ntp_state[24] = "synced";
static char mock_net_state[24] = "ready";
static char last_tz_written[64];
static int tz_write_count;
static int ntp_sync_count;
static int widget_tz_notify_count;

typedef struct {
    int    used;
    int    writing;
    char   path[64];
    char   data[128];
    size_t len;
    size_t off;
} mock_fd_t;

static mock_fd_t fds[8];

int tiku_posix_open(const char *path, int flags)
{
    int wr = ((flags & O_ACCMODE) != O_RDONLY);
    int slot = -1;

    if (path == NULL) {
        errno = EINVAL;
        return -1;
    }
    for (int i = 0; i < 8; i++) {
        if (!fds[i].used) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        errno = EMFILE;
        return -1;
    }
    memset(&fds[slot], 0, sizeof fds[slot]);
    fds[slot].used = 1;
    fds[slot].writing = wr;
    snprintf(fds[slot].path, sizeof fds[slot].path, "%s", path);
    if (!wr) {
        if (strcmp(path, "/sys/net/ntp/state") == 0) {
            snprintf(fds[slot].data, sizeof fds[slot].data, "%s", mock_ntp_state);
        } else if (strcmp(path, "/sys/net/ntp/last_error") == 0) {
            fds[slot].data[0] = '\0';
        } else if (strcmp(path, "/sys/net/state") == 0) {
            snprintf(fds[slot].data, sizeof fds[slot].data, "%s", mock_net_state);
        } else {
            fds[slot].used = 0;
            errno = ENOENT;
            return -1;
        }
        fds[slot].len = strlen(fds[slot].data);
    }
    return slot + 10;
}

ssize_t tiku_posix_read(int fd, void *buf, size_t count)
{
    int slot = fd - 10;
    size_t rem;

    if (slot < 0 || slot >= 8 || !fds[slot].used || fds[slot].writing) {
        errno = EBADF;
        return -1;
    }
    rem = fds[slot].len - fds[slot].off;
    if (count > rem) count = rem;
    if (count > 0u) {
        memcpy(buf, fds[slot].data + fds[slot].off, count);
        fds[slot].off += count;
    }
    return (ssize_t)count;
}

ssize_t tiku_posix_write(int fd, const void *buf, size_t count)
{
    int slot = fd - 10;

    if (slot < 0 || slot >= 8 || !fds[slot].used || !fds[slot].writing) {
        errno = EBADF;
        return -1;
    }
    if (strcmp(fds[slot].path, "/surface/settings/timezone") == 0) {
        size_t n = count < sizeof last_tz_written - 1u ? count : sizeof last_tz_written - 1u;
        memcpy(last_tz_written, buf, n);
        last_tz_written[n] = '\0';
        tz_write_count++;
        if (surface_tz_set(last_tz_written) != 0) return -1;
        return (ssize_t)count;
    }
    errno = EROFS;
    return -1;
}

int tiku_posix_close(int fd)
{
    int slot = fd - 10;
    if (slot < 0 || slot >= 8 || !fds[slot].used) {
        errno = EBADF;
        return -1;
    }
    fds[slot].used = 0;
    return 0;
}

int surface_os_clock_state(void)
{
    return mock_clock_state;
}

int surface_os_net_write(const char *path, const void *value, size_t bytes)
{
    (void)value;
    (void)bytes;
    if (path != NULL && strcmp(path, "/sys/net/ntp/sync") == 0) {
        ntp_sync_count++;
        return 0;
    }
    return -1;
}

void surface_widgets_on_timezone_changed(void)
{
    widget_tz_notify_count++;
}

typedef void (*dt_draw_cb_t)(void *, uint32_t, tiku_surface_t *);

typedef struct {
    uint32_t             win_id;
    int                  win_w;
    int                  win_h;
    dt_draw_cb_t         draw;
    void                *draw_ctx;
    int                  redraws;
} mock_host_t;

static uint32_t mock_open_drawn(void *ctx, const char *title, int w, int h,
                                dt_draw_cb_t draw, void *draw_ctx)
{
    mock_host_t *mh = ctx;
    (void)title;
    mh->win_id = 1u;
    mh->win_w = w;
    mh->win_h = h;
    mh->draw = draw;
    mh->draw_ctx = draw_ctx;
    return mh->win_id;
}

static void mock_redraw(void *ctx, uint32_t id)
{
    mock_host_t *mh = ctx;
    (void)id;
    mh->redraws++;
}

static void send_click(void *app, int x, int y, int64_t t_us)
{
    tiku_event_t ev;

    memset(&ev, 0, sizeof ev);
    ev.type = TIKU_EVENT_POINTER_DOWN;
    ev.button = 1;
    ev.x = x;
    ev.y = y;
    ev.time_us = t_us;
    (void)surface_datetime_prefs_app.event(app, &ev);

    ev.type = TIKU_EVENT_POINTER_UP;
    ev.time_us = t_us + 20000;
    (void)surface_datetime_prefs_app.event(app, &ev);
}

static void send_key(void *app, int key)
{
    tiku_event_t ev;
    memset(&ev, 0, sizeof ev);
    ev.type = TIKU_EVENT_KEY_DOWN;
    ev.key = key;
    (void)surface_datetime_prefs_app.event(app, &ev);
}

static void maybe_dump_ppm(const tiku_surface_t *s, const char *name)
{
    const char *dir = getenv("DT_DUMP_DIR");
    char path[256];
    FILE *fp;

    if (dir == NULL || dir[0] == '\0') return;
    snprintf(path, sizeof path, "%s/%s", dir, name);
    fp = fopen(path, "wb");
    if (fp == NULL) return;
    fprintf(fp, "P6\n%d %d\n255\n", s->w, s->h);
    for (int y = 0; y < s->h; y++) {
        for (int x = 0; x < s->w; x++) {
            tiku_rgb_t c = s->px[(size_t)y * (size_t)s->w + (size_t)x];
            uint8_t rgb[3] = {
                (uint8_t)((c >> 16) & 0xFFu),
                (uint8_t)((c >> 8) & 0xFFu),
                (uint8_t)(c & 0xFFu)
            };
            (void)fwrite(rgb, 1, 3, fp);
        }
    }
    fclose(fp);
}

/*---------------------------------------------------------------------------*/
/* TEST CASES                                                                */
/*---------------------------------------------------------------------------*/

int main(void)
{
    mock_host_t mh;
    tiku_app_services_t svcs;
    void *app = NULL;
    tiku_surface_t surf;
    tiku_rgb_t *px;
    const surface_tz_entry_t *sg;
    const surface_tz_entry_t *ny;
    int map_x = 13, map_y = 89, map_w = 576, map_h = 224;
    int sx, sy, nx, ny_y;

    memset(&mh, 0, sizeof mh);
    memset(&svcs, 0, sizeof svcs);
    svcs.ctx = &mh;
    svcs.open_drawn = mock_open_drawn;
    svcs.redraw = mock_redraw;

    surface_tz_reset();
    CHECK(surface_tz_set("UTC") == 0);
    (void)surface_tz_sync_desktop();

    CHECK(surface_datetime_prefs_app.start(&app, &svcs) == 0);
    CHECK(app != NULL);
    CHECK(mh.win_w == 602 && mh.win_h == 420);
    CHECK(mh.draw != NULL);

    px = calloc((size_t)mh.win_w * (size_t)mh.win_h, sizeof *px);
    CHECK(px != NULL);
    memset(&surf, 0, sizeof surf);
    surf.px = px;
    surf.w = mh.win_w;
    surf.h = mh.win_h;
    surf.scale = 1;
    surf.clip = (tiku_rect_t){ 0, 0, mh.win_w, mh.win_h };

    /* 1. Tap Singapore on the world map -> selects Singapore; Apply persists it. */
    sg = surface_tz_at((size_t)surface_tz_find("Asia/Singapore"));
    CHECK(sg != NULL);
    sx = map_x + ((sg->lon_deg10 + 1800) * map_w + 1800) / 3600;
    sy = map_y + ((800 - sg->lat_deg10) * map_h + 700) / 1400;
    send_click(app, sx, sy, 1000000LL);
    mh.draw(mh.draw_ctx, mh.win_id, &surf);
    CHECK(strcmp(surface_tz_current()->id, "UTC") == 0); /* not applied yet */

    /* Click Apply button (bottom-right: x=602-12-96..602-12, y=420-12-32..420-12). */
    send_click(app, 602 - 12 - 48, 420 - 12 - 16, 1200000LL);
    CHECK(tz_write_count == 1);
    CHECK(strcmp(last_tz_written, "Asia/Singapore") == 0);
    CHECK(strcmp(surface_tz_current()->id, "Asia/Singapore") == 0);
    CHECK(widget_tz_notify_count >= 1);

    /* Render light, dark, and mono views while Singapore is active. */
    tiku_theme_set(NULL);
    mh.draw(mh.draw_ctx, mh.win_id, &surf);
    maybe_dump_ppm(&surf, "dt_light.ppm");

    tiku_theme_set(tiku_theme_dark());
    mh.draw(mh.draw_ctx, mh.win_id, &surf);
    maybe_dump_ppm(&surf, "dt_dark.ppm");

    tiku_theme_set(tiku_theme_mono());
    mh.draw(mh.draw_ctx, mh.win_id, &surf);
    maybe_dump_ppm(&surf, "dt_mono.ppm");
    tiku_theme_set(NULL);

    /* 2. Double-tap New York on the world map -> applies immediately. */
    ny = surface_tz_at((size_t)surface_tz_find("America/New_York"));
    CHECK(ny != NULL);
    nx = map_x + ((ny->lon_deg10 + 1800) * map_w + 1800) / 3600;
    ny_y = map_y + ((800 - ny->lat_deg10) * map_h + 700) / 1400;
    send_click(app, nx, ny_y, 2000000LL);
    send_click(app, nx, ny_y, 2150000LL);
    CHECK(strcmp(surface_tz_current()->id, "America/New_York") == 0);

    /* 3. Open dropdown, render popup, pick next zone with keys, and Apply. */
    send_click(app, 260, 346, 3000000LL);
    mh.draw(mh.draw_ctx, mh.win_id, &surf);
    maybe_dump_ppm(&surf, "dt_dropdown.ppm");

    send_key(app, TIKU_KEY_DOWN);
    send_key(app, TIKU_KEY_RETURN); /* closes popup */
    send_key(app, TIKU_KEY_RETURN); /* applies selected zone (America/Lima) */
    CHECK(strcmp(surface_tz_current()->id, "America/Lima") == 0);

    /* 4. Step button '>' advances one zone east to Sao Paulo, then Apply. */
    send_click(app, 602 - 12 - 16, 346, 4000000LL);
    send_click(app, 602 - 12 - 48, 420 - 12 - 16, 4200000LL);
    CHECK(strcmp(surface_tz_current()->id, "America/Sao_Paulo") == 0);

    /* 5. Sync Now button triggers /sys/net/ntp/sync write. */
    send_click(app, 602 - 12 - 50, 12 + 66 - 20, 5000000LL);
    CHECK(ntp_sync_count == 1);

    /* 6. Cmd-W, the key the desktop sends for a close request, and Cmd-Q
     * close; a plain w does not. */
    {
        tiku_event_t key;

        memset(&key, 0, sizeof key);
        key.type = TIKU_EVENT_KEY_DOWN;
        key.key = 'w';
        CHECK(surface_datetime_prefs_app.event(app, &key) == 0);
        key.modifiers = TIKU_MOD_CMD;
        CHECK(surface_datetime_prefs_app.event(app, &key) == 1);
        key.key = 'q';
        CHECK(surface_datetime_prefs_app.event(app, &key) == 1);
        key.key = 'e';
        CHECK(surface_datetime_prefs_app.event(app, &key) == 0);
    }

    /* 7. Tick and clean shutdown. */
    surface_datetime_prefs_app.tick(app, 6000000LL);
    surface_datetime_prefs_app.stop(app);
    free(px);

    CHECK(surface_tz_set("UTC") == 0);
    (void)surface_tz_sync_desktop();

    printf("datetime_preferences: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
