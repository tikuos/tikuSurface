/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * slideshow.c - standalone loadable photo Slideshow desktop widget (.tsp).
 * SPDX-License-Identifier: Apache-2.0
 */
#include "tiku_iconpaint.h"
#include "tiku_image.h"
#include "widget_sdk_util.h"
#include <dirent.h>

#define SLIDE_W          256
#define SLIDE_H          196
#define SLIDE_MAX        64
#define SLIDE_PATH_MAX   192
#define SLIDE_STEP_US    5000000
#define SLIDE_STORE_PATH "/data/ts/slideshow"

typedef struct {
    wsdk_win_t   win;
    char         dir_path[SLIDE_PATH_MAX];
    char         paths[SLIDE_MAX][SLIDE_PATH_MAX];
    int          count;
    int          index;
    int          playing;
    int64_t      last_step_us;
    int64_t      last_poll_us;
    uint32_t     cfg_stamp;
    tiku_image_t img;
    char         caption[64];
} slide_app_t;

static int has_ext_ci(const char *name, const char *ext)
{
    size_t nlen = strlen(name), elen = strlen(ext);
    if (nlen <= elen) return 0;
    return strcasecmp(name + nlen - elen, ext) == 0;
}

static int is_image_name(const char *name)
{
    if (!name || name[0] == '.') return 0;
    return has_ext_ci(name, ".jpg") || has_ext_ci(name, ".jpeg") ||
           has_ext_ci(name, ".png") || has_ext_ci(name, ".bmp");
}

static void slide_scan(slide_app_t *st, const char *dir_path)
{
    DIR *d = opendir(dir_path);
    struct dirent *de;

    st->count = 0;
    st->index = 0;
    if (!d) return;
    while ((de = readdir(d)) != NULL && st->count < SLIDE_MAX) {
        size_t dlen, nlen;
        if (!is_image_name(de->d_name)) continue;
        dlen = strlen(dir_path);
        nlen = strlen(de->d_name);
        if (dlen + 1u + nlen >= SLIDE_PATH_MAX) continue;
        memcpy(st->paths[st->count], dir_path, dlen);
        st->paths[st->count][dlen] = '/';
        memcpy(st->paths[st->count] + dlen + 1u, de->d_name, nlen + 1u);
        st->count++;
    }
    closedir(d);
    for (int i = 1; i < st->count; i++) {
        char key[SLIDE_PATH_MAX];
        snprintf(key, sizeof key, "%s", st->paths[i]);
        int j = i - 1;
        while (j >= 0 && strcmp(st->paths[j], key) > 0) {
            snprintf(st->paths[j + 1], SLIDE_PATH_MAX, "%s", st->paths[j]);
            j--;
        }
        snprintf(st->paths[j + 1], SLIDE_PATH_MAX, "%s", key);
    }
}

static void slide_load_current(slide_app_t *st)
{
    tiku_image_free(&st->img);
    st->caption[0] = '\0';
    if (st->count <= 0) return;
    if (st->index < 0) st->index = 0;
    if (st->index >= st->count) st->index = st->index % st->count;
    const char *p = st->paths[st->index];
    const char *base = strrchr(p, '/');
    wsdk_copy(st->caption, sizeof st->caption, base ? base + 1 : p);
    int max_w = st->win.w > 20 ? st->win.w - 16 : SLIDE_W - 16;
    int max_h = st->win.h > 48 ? st->win.h - 44 : SLIDE_H - 44;
    (void)tiku_image_load_fit(p, max_w, max_h, &st->img);
}

static void slide_load_dir(slide_app_t *st)
{
    char val[SLIDE_PATH_MAX];
    if (wsdk_kv_read(SLIDE_STORE_PATH, "dir", val, sizeof val) && val[0] == '/') {
        snprintf(st->dir_path, sizeof st->dir_path, "%s", val);
    } else if (st->dir_path[0] == '\0') {
        snprintf(st->dir_path, sizeof st->dir_path, "/system/wallpapers");
    }
    st->cfg_stamp = wsdk_file_stamp(SLIDE_STORE_PATH);
    slide_scan(st, st->dir_path);
    if (st->count == 0 && strcmp(st->dir_path, "/home/Documents") != 0) {
        slide_scan(st, "/home/Documents");
    }
    slide_load_current(st);
}

static void slide_layout(tiku_rect_t r, tiku_rect_t *canvas,
                         tiku_rect_t *b_prev, tiku_rect_t *b_play,
                         tiku_rect_t *b_next)
{
    int pad = 6, ctrl_h = 24;
    *canvas = (tiku_rect_t){ r.x + pad, r.y + pad, r.w - 2 * pad,
                             r.h - 2 * pad - ctrl_h - 4 };
    int cy = r.y + r.h - pad - ctrl_h;
    *b_prev = (tiku_rect_t){ r.x + pad, cy, 36, ctrl_h };
    *b_play = (tiku_rect_t){ b_prev->x + 40, cy, 56, ctrl_h };
    *b_next = (tiku_rect_t){ b_play->x + 60, cy, 36, ctrl_h };
}

static void slide_paint(void *ctx, uint32_t id, tiku_surface_t *s)
{
    slide_app_t *st = ctx;
    const tiku_font_t *sf = wsdk_small_font();
    tiku_rect_t r = { 0, 0, s->w, s->h };
    tiku_rect_t canvas, b_prev, b_play, b_next;
    tiku_rect_t saved = s->clip;
    tiku_rgb_t quiet = tiku_dim(TIKU_C_TEXT, TIKU_C_PANEL);
    tiku_rgb_t bd = wsdk_border();
    char cap[80];

    (void)id;
    wsdk_paint_bg(s, r);
    slide_layout(r, &canvas, &b_prev, &b_play, &b_next);

    tiku_fill(s, canvas, TIKU_RGB(0x18, 0x1a, 0x1e));
    if (st->img.px != NULL && st->img.w > 0 && st->img.h > 0) {
        tiku_rect_t dst = {
            canvas.x + (canvas.w - st->img.w) / 2,
            canvas.y + (canvas.h - st->img.h) / 2,
            st->img.w,
            st->img.h
        };
        tiku_rect_t clip = wsdk_clip_intersect(saved, canvas);
        tiku_paint_image(s, &st->img, dst, clip);
    } else {
        tiku_text_centered(s, sf, canvas, "No images found", quiet);
    }
    tiku_frame(s, canvas, bd);

    wsdk_pill(s, b_prev, "<", 0);
    wsdk_pill(s, b_play, st->playing ? "Pause" : "Play", st->playing);
    wsdk_pill(s, b_next, ">", 0);

    if (st->count > 0) {
        char raw[80];
        snprintf(raw, sizeof raw, "%d/%d %.60s", st->index + 1, st->count, st->caption);
        int rx = b_next.x + b_next.w + 8;
        int rw = r.x + r.w - rx - 6;
        wsdk_fit_text(sf, raw, rw, cap, sizeof cap);
        wsdk_text_right(s, sf, (tiku_rect_t){ rx, b_prev.y, rw, b_prev.h },
                        cap, quiet);
    }
}

static int slide_event(void *state, const tiku_event_t *ev)
{
    slide_app_t *st = state;
    tiku_rect_t r = { 0, 0, st->win.w, st->win.h };
    tiku_rect_t canvas, b_prev, b_play, b_next;

    if (wsdk_common_event(&st->win, ev)) return 1;
    if (ev->type == TIKU_EVENT_RESIZE) {
        slide_load_current(st);
        wsdk_redraw(&st->win);
        return 0;
    }
    slide_layout(r, &canvas, &b_prev, &b_play, &b_next);

    if (ev->type == TIKU_EVENT_POINTER_DOWN && ev->button == 1u) {
        if (wsdk_pt_in(b_prev, ev->x, ev->y) && st->count > 0) {
            st->index = (st->index + st->count - 1) % st->count;
            st->last_step_us = -1;
            slide_load_current(st);
            wsdk_redraw(&st->win);
        } else if (wsdk_pt_in(b_next, ev->x, ev->y) && st->count > 0) {
            st->index = (st->index + 1) % st->count;
            st->last_step_us = -1;
            slide_load_current(st);
            wsdk_redraw(&st->win);
        } else if (wsdk_pt_in(b_play, ev->x, ev->y)) {
            st->playing = !st->playing;
            st->last_step_us = -1;
            wsdk_redraw(&st->win);
        }
    }
    return 0;
}

static void slide_tick(void *state, int64_t now_us)
{
    slide_app_t *st = state;
    if (now_us - st->last_poll_us >= 500000 || now_us < st->last_poll_us) {
        st->last_poll_us = now_us;
        uint32_t stamp = wsdk_file_stamp(SLIDE_STORE_PATH);
        if (stamp != st->cfg_stamp) {
            slide_load_dir(st);
            wsdk_redraw(&st->win);
            return;
        }
    }
    if (!st->playing || st->count <= 1) return;
    if (st->last_step_us < 0 || now_us < st->last_step_us) {
        st->last_step_us = now_us;
        return;
    }
    if (now_us - st->last_step_us >= SLIDE_STEP_US) {
        st->last_step_us = now_us;
        st->index = (st->index + 1) % st->count;
        slide_load_current(st);
        wsdk_redraw(&st->win);
    }
}

static void slide_stop(void *state)
{
    slide_app_t *st = state;
    if (!st) return;
    tiku_image_free(&st->img);
    wsdk_close(&st->win);
    free(st);
}

static int slide_start(void **state, const tiku_app_services_t *services)
{
    slide_app_t *st = calloc(1u, sizeof *st);
    if (!st) return -1;
    st->playing = 1;
    st->last_step_us = -1;
    if (wsdk_open(&st->win, services, "Slideshow", SLIDE_W, SLIDE_H, 1,
                  slide_paint, st) != 0) {
        slide_stop(st);
        return -1;
    }
    slide_load_dir(st);
    wsdk_redraw(&st->win);
    *state = st;
    return 0;
}

static const tiku_app_descriptor_t slide_desc = {
    .id    = "org.tikuos.widget.slideshow",
    .name  = "Slideshow",
    .start = slide_start,
    .stop  = slide_stop,
    .event = slide_event,
    .tick  = slide_tick
};

WSDK_EXPORT_APP(widget_slideshow_app, slide_desc);
