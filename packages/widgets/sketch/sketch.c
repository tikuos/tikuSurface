/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * sketch.c - standalone loadable Touch Sketchpad desktop widget (.tsp).
 * SPDX-License-Identifier: Apache-2.0
 */
#include "widget_sdk_util.h"

#define SKETCH_W       292
#define SKETCH_H       254
#define SKETCH_CW      272
#define SKETCH_CH      200
#define SKETCH_COLORS  6

typedef struct {
    wsdk_win_t win;
    uint8_t   *buf;
    int        color;    /* 0=ink, 1=blue, 2=red, 3=green, 4=amber, 5=eraser */
    int        brush;    /* 1=thin (r=1), 2=thick (r=3) */
    uint32_t   strokes;
    int        drawing;
    int        prev_x;
    int        prev_y;
} sketch_app_t;

static tiku_rgb_t sketch_paper_color(void)
{
    if (tiku_theme_achromatic()) return TIKU_RGB(0xf4, 0xf4, 0xf4);
    return wsdk_is_dark()
               ? TIKU_RGB(0x1b, 0x20, 0x28)
               : TIKU_RGB(0xfc, 0xfb, 0xf6);
}

static tiku_rgb_t sketch_palette(int idx)
{
    tiku_rgb_t c;
    switch (idx) {
    case 0:  c = wsdk_is_dark() ? TIKU_RGB(0xf0, 0xf2, 0xf5) : TIKU_RGB(0x1c, 0x1f, 0x24); break;
    case 1:  c = TIKU_RGB(0x28, 0x76, 0xd8); break;
    case 2:  c = TIKU_RGB(0xd9, 0x43, 0x3d); break;
    case 3:  c = TIKU_RGB(0x28, 0x9e, 0x61); break;
    case 4:  c = TIKU_RGB(0xe8, 0x9a, 0x1e); break;
    default: return sketch_paper_color();
    }
    return wsdk_color(c);
}

static void sketch_set_px(sketch_app_t *st, int x, int y, uint8_t code)
{
    if (!st->buf || x < 0 || y < 0 || x >= SKETCH_CW || y >= SKETCH_CH) return;
    int pos = y * SKETCH_CW + x;
    uint8_t *slot = &st->buf[pos >> 1];
    if (pos & 1) {
        *slot = (uint8_t)((*slot & 0x0fu) | ((code & 0x0fu) << 4));
    } else {
        *slot = (uint8_t)((*slot & 0xf0u) | (code & 0x0fu));
    }
}

static uint8_t sketch_get_px(const sketch_app_t *st, int x, int y)
{
    int pos = y * SKETCH_CW + x;
    uint8_t v = st->buf[pos >> 1];
    return (uint8_t)((pos & 1) ? (v >> 4) : (v & 0x0fu));
}

static void sketch_stamp(sketch_app_t *st, int cx, int cy, int rad, uint8_t code)
{
    int r2 = rad * rad;
    for (int dy = -rad; dy <= rad; dy++) {
        for (int dx = -rad; dx <= rad; dx++) {
            if (dx * dx + dy * dy <= r2) {
                sketch_set_px(st, cx + dx, cy + dy, code);
            }
        }
    }
}

static void sketch_stroke(sketch_app_t *st, int x0, int y0, int x1, int y1)
{
    uint8_t code = (st->color == 5) ? 0u : (uint8_t)(st->color + 1);
    int rad = (st->color == 5) ? 5 : (st->brush == 2 ? 3 : 1);
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;

    for (;;) {
        sketch_stamp(st, x0, y0, rad, code);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

static void sketch_layout(tiku_rect_t r, tiku_rect_t swatches[SKETCH_COLORS],
                          tiku_rect_t *b_brush, tiku_rect_t *b_clear,
                          tiku_rect_t *canvas)
{
    for (int i = 0; i < SKETCH_COLORS; i++) {
        swatches[i] = (tiku_rect_t){ r.x + 10 + i * 26, r.y + 8, 22, 22 };
    }
    *b_clear = (tiku_rect_t){ r.x + r.w - 54, r.y + 6, 44, 26 };
    *b_brush = (tiku_rect_t){ b_clear->x - 52, r.y + 6, 46, 26 };
    *canvas = (tiku_rect_t){ r.x + (r.w - SKETCH_CW) / 2, r.y + 38,
                             SKETCH_CW, SKETCH_CH };
}

static void sketch_paint(void *ctx, uint32_t id, tiku_surface_t *s)
{
    sketch_app_t *st = ctx;
    const tiku_font_t *sf = wsdk_small_font();
    tiku_rect_t r = { 0, 0, s->w, s->h };
    tiku_rgb_t paper = sketch_paper_color();
    tiku_rgb_t bd = wsdk_border();
    tiku_rgb_t quiet = tiku_dim(TIKU_C_TEXT, paper);
    tiku_rect_t swatches[SKETCH_COLORS], b_brush, b_clear, canvas;
    tiku_rgb_t lut[6];

    (void)id;
    wsdk_paint_bg(s, r);
    sketch_layout(r, swatches, &b_brush, &b_clear, &canvas);

    for (int i = 0; i < SKETCH_COLORS; i++) {
        tiku_rect_t sw = swatches[i];
        int cx = sw.x + sw.w / 2;
        int cy = sw.y + sw.h / 2;
        if (i == st->color) {
            tiku_fill_circle(s, cx, cy, 10, wsdk_color(TIKU_C_SELECT));
            tiku_fill_circle(s, cx, cy, 8, TIKU_C_PANEL);
        }
        tiku_fill_circle(s, cx, cy, 7, sketch_palette(i));
        if (i == 5) {
            tiku_line(s, cx - 4, cy + 4, cx + 4, cy - 4, 1,
                      wsdk_color(TIKU_C_DANGER));
        }
    }
    wsdk_pill(s, b_brush, st->brush == 2 ? "5px" : "2px", st->brush == 2);
    wsdk_pill(s, b_clear, "Clr", 0);

    tiku_fill(s, canvas, paper);
    for (int i = 0; i < 5; i++) lut[i + 1] = sketch_palette(i);
    for (int y = 0; y < SKETCH_CH; y++) {
        for (int x = 0; x < SKETCH_CW; x++) {
            uint8_t code = sketch_get_px(st, x, y);
            if (code >= 1u && code <= 5u) {
                tiku_pixel(s, canvas.x + x, canvas.y + y, lut[code]);
            }
        }
    }
    if (st->strokes == 0u) {
        tiku_text_centered(s, sf, canvas, "Draw here with finger", quiet);
    }
    tiku_frame(s, canvas, bd);
}

static int sketch_event(void *state, const tiku_event_t *ev)
{
    sketch_app_t *st = state;
    tiku_rect_t r = { 0, 0, st->win.w, st->win.h };
    tiku_rect_t swatches[SKETCH_COLORS], b_brush, b_clear, canvas;

    if (wsdk_common_event(&st->win, ev)) return 1;
    sketch_layout(r, swatches, &b_brush, &b_clear, &canvas);

    if (ev->type == TIKU_EVENT_POINTER_DOWN && ev->button == 1u) {
        if (wsdk_pt_in(canvas, ev->x, ev->y)) {
            st->drawing = 1;
            st->prev_x = ev->x - canvas.x;
            st->prev_y = ev->y - canvas.y;
            sketch_stroke(st, st->prev_x, st->prev_y, st->prev_x, st->prev_y);
            if (st->color != 5) st->strokes++;
            wsdk_redraw(&st->win);
            return 0;
        }
        for (int i = 0; i < SKETCH_COLORS; i++) {
            if (wsdk_pt_in(swatches[i], ev->x, ev->y)) {
                st->color = i;
                wsdk_redraw(&st->win);
                return 0;
            }
        }
        if (wsdk_pt_in(b_brush, ev->x, ev->y)) {
            st->brush = (st->brush == 1) ? 2 : 1;
            wsdk_redraw(&st->win);
        } else if (wsdk_pt_in(b_clear, ev->x, ev->y)) {
            memset(st->buf, 0, (SKETCH_CW * SKETCH_CH) / 2u);
            st->strokes = 0u;
            wsdk_redraw(&st->win);
        }
        return 0;
    }
    if (ev->type == TIKU_EVENT_POINTER_MOVE && st->drawing) {
        int nx = ev->x - canvas.x;
        int ny = ev->y - canvas.y;
        if (nx < 0) nx = 0;
        if (ny < 0) ny = 0;
        if (nx >= SKETCH_CW) nx = SKETCH_CW - 1;
        if (ny >= SKETCH_CH) ny = SKETCH_CH - 1;
        sketch_stroke(st, st->prev_x, st->prev_y, nx, ny);
        st->prev_x = nx;
        st->prev_y = ny;
        wsdk_redraw(&st->win);
        return 0;
    }
    if ((ev->type == TIKU_EVENT_POINTER_UP ||
         ev->type == TIKU_EVENT_DEACTIVATED) && st->drawing) {
        st->drawing = 0;
    }
    return 0;
}

static void sketch_stop(void *state)
{
    sketch_app_t *st = state;
    if (!st) return;
    wsdk_close(&st->win);
    free(st->buf);
    free(st);
}

static int sketch_start(void **state, const tiku_app_services_t *services)
{
    sketch_app_t *st = calloc(1u, sizeof *st);
    if (!st) return -1;
    st->buf = calloc(1u, (SKETCH_CW * SKETCH_CH) / 2u);
    if (!st->buf) {
        free(st);
        return -1;
    }
    st->brush = 1;
    if (wsdk_open(&st->win, services, "Sketchpad", SKETCH_W, SKETCH_H, 0,
                  sketch_paint, st) != 0) {
        sketch_stop(st);
        return -1;
    }
    *state = st;
    return 0;
}

static const tiku_app_descriptor_t sketch_desc = {
    .id    = "org.tikuos.widget.sketch",
    .name  = "Sketchpad",
    .start = sketch_start,
    .stop  = sketch_stop,
    .event = sketch_event
};

WSDK_EXPORT_APP(widget_sketch_app, sketch_desc);
