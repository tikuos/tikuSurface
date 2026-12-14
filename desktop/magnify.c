/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * magnify.c - BeOS-style live screen magnifier loupe for TikuSurface.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "magnify.h"
#include "tiku_font.h"
#include "tiku_gfx.h"
#include "tiku_ui.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAG_DEF_W        364
#define MAG_DEF_H        344
#define MAG_PAD          8
#define MAG_BAR_H        28
#define MAG_INFO_H       44
#define MAG_POLL_US      80000
#define MAG_COPY_NOTE_US 1500000

enum {
    CMD_ZOOM_IN = 1,
    CMD_ZOOM_OUT,
    CMD_TOGGLE_GRID,
    CMD_TOGGLE_CROSS,
    CMD_TOGGLE_FREEZE,
    CMD_COPY_HEX,
    CMD_CLOSE
};

static const int zoom_steps[] = { 2, 4, 6, 8, 12, 16 };
#define ZOOM_COUNT ((int)(sizeof zoom_steps / sizeof zoom_steps[0]))

typedef struct {
    tiku_rect_t zoom_out;
    tiku_rect_t zoom_lbl;
    tiku_rect_t zoom_in;
    tiku_rect_t grid_btn;
    tiku_rect_t cross_btn;
    tiku_rect_t freeze_btn;

    tiku_rect_t loupe;
    tiku_rect_t grid_area;
    int         cols;
    int         rows;
    int         zoom;

    tiku_rect_t info;
    tiku_rect_t swatch;
    tiku_rect_t copy_btn;
} mag_layout_t;

typedef struct {
    const tiku_app_services_t *services;
    uint32_t                   id;
    int                        w;
    int                        h;
    tiku_surface_t            *frame;

    int                        zoom_idx;
    int                        show_grid;
    int                        show_cross;
    int                        frozen;

    int                        screen_w;
    int                        screen_h;
    int                        cx;          /* center screen X */
    int                        cy;          /* center screen Y */
    int                        pick_dx;     /* frozen crosshair offset X */
    int                        pick_dy;     /* frozen crosshair offset Y */
    uint32_t                   seen_seq;
    int64_t                    last_poll_us;
    int64_t                    copy_until_us;
    char                       copy_note[24];

    uint32_t                  *patch;
    uint8_t                   *valid;
    uint32_t                  *scratch;
    uint8_t                   *scratch_valid;
    int                        patch_cols;
    int                        patch_rows;
    size_t                     patch_cap;
    int                        has_patch;

    int                        panning;
    int                        pan_moved;
    int                        pan_x0;
    int                        pan_y0;
    int                        pan_cx0;
    int                        pan_cy0;
} mag_state_t;

/*---------------------------------------------------------------------------*/
/* HELPERS                                                                   */
/*---------------------------------------------------------------------------*/

/** @brief Clamp @p v to [@p lo, @p hi]. */
static int clamp_i(int v, int lo, int hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

/** @brief Whether (@p x, @p y) falls inside @p r. */
static int pt_in(tiku_rect_t r, int x, int y)
{
    return r.w > 0 && r.h > 0 &&
           x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

/** @brief Intersect two rectangles, returning empty when disjoint. */
static tiku_rect_t clip_intersect(tiku_rect_t a, tiku_rect_t b)
{
    int x0 = a.x > b.x ? a.x : b.x;
    int y0 = a.y > b.y ? a.y : b.y;
    int x1 = (a.x + a.w < b.x + b.w) ? a.x + a.w : b.x + b.w;
    int y1 = (a.y + a.h < b.y + b.h) ? a.y + a.h : b.y + b.h;

    return (tiku_rect_t){ x0, y0, x1 > x0 ? x1 - x0 : 0,
                          y1 > y0 ? y1 - y0 : 0 };
}

/** @brief Compact UI font for toolbar and coordinate metadata. */
static const tiku_font_t *small_font(void)
{
    int px = tiku_font_size() - 2;
    const tiku_font_t *f = tiku_font_at(px < 10 ? 10 : px);

    return f ? f : tiku_font_plain();
}

static void magnify_paint(void *app, uint32_t id, tiku_surface_t *s);

/** @brief Schedule a repaint of the Magnify window. */
static void request_redraw(mag_state_t *st)
{
    if (!st->services || !st->id) return;
    if (st->services->redraw) {
        st->services->redraw(st->services->ctx, st->id);
        return;
    }
    if (!st->services->frame || st->w <= 0 || st->h <= 0) return;
    if (!st->frame || st->frame->w != st->w || st->frame->h != st->h) {
        tiku_surface_free(st->frame);
        st->frame = tiku_surface_new(st->w, st->h, 0);
        if (!st->frame) return;
    }
    magnify_paint(st, st->id, st->frame);
    (void)st->services->frame(st->services->ctx, st->id,
                              st->frame->px, st->frame->w, st->frame->h);
}

/** @brief Record the host's latest global pointer sequence so local clicks are ignored. */
static void sync_seen_pointer(mag_state_t *st)
{
    int sw = 0, sh = 0;
    uint32_t seq = st->seen_seq;

    if (surface_host_screen_info(&sw, &sh, NULL, NULL, &seq)) {
        if (sw > 0 && sh > 0) {
            st->screen_w = sw;
            st->screen_h = sh;
        }
        st->seen_seq = seq;
    }
}

/** @brief Compute every toolbar, loupe and info-bar rectangle. */
static void compute_layout(const mag_state_t *st, mag_layout_t *L)
{
    int w = st->w > 220 ? st->w : 220;
    int h = st->h > 180 ? st->h : 180;
    int zoom = zoom_steps[clamp_i(st->zoom_idx, 0, ZOOM_COUNT - 1)];
    int loupe_y = MAG_PAD + MAG_BAR_H + 6;
    int loupe_h = h - loupe_y - MAG_INFO_H - MAG_PAD - 6;
    int rx;

    if (loupe_h < 48) loupe_h = 48;
    memset(L, 0, sizeof *L);
    L->zoom = zoom;

    L->zoom_out = (tiku_rect_t){ MAG_PAD, MAG_PAD, 26, MAG_BAR_H };
    L->zoom_lbl = (tiku_rect_t){ MAG_PAD + 28, MAG_PAD, 36, MAG_BAR_H };
    L->zoom_in  = (tiku_rect_t){ MAG_PAD + 66, MAG_PAD, 26, MAG_BAR_H };

    rx = w - MAG_PAD;
    L->freeze_btn = (tiku_rect_t){ rx - 58, MAG_PAD, 58, MAG_BAR_H };
    rx -= 62;
    L->cross_btn  = (tiku_rect_t){ rx - 52, MAG_PAD, 52, MAG_BAR_H };
    rx -= 56;
    L->grid_btn   = (tiku_rect_t){ rx - 46, MAG_PAD, 46, MAG_BAR_H };

    L->loupe = (tiku_rect_t){ MAG_PAD, loupe_y, w - 2 * MAG_PAD, loupe_h };
    {
        tiku_rect_t inner = tiku_inset(L->loupe, 2);
        int cols = inner.w / zoom;
        int rows = inner.h / zoom;
        int gw, gh;

        if (cols < 3) cols = 3;
        if (rows < 3) rows = 3;
        if ((cols & 1) == 0 && cols > 3) cols--;
        if ((rows & 1) == 0 && rows > 3) rows--;
        gw = cols * zoom;
        gh = rows * zoom;
        L->cols = cols;
        L->rows = rows;
        L->grid_area = (tiku_rect_t){
            inner.x + (inner.w - gw) / 2,
            inner.y + (inner.h - gh) / 2,
            gw,
            gh
        };
    }

    L->info = (tiku_rect_t){
        MAG_PAD,
        L->loupe.y + L->loupe.h + 6,
        w - 2 * MAG_PAD,
        MAG_INFO_H
    };
    L->swatch = (tiku_rect_t){
        L->info.x,
        L->info.y + (L->info.h - 30) / 2,
        30,
        30
    };
    L->copy_btn = (tiku_rect_t){
        L->info.x + L->info.w - 56,
        L->info.y + (L->info.h - 26) / 2,
        56,
        26
    };
}

/** @brief Ensure pixel patch buffers can hold at least @p cells pixels. */
static int ensure_patch_cap(mag_state_t *st, size_t cells)
{
    uint32_t *np, *ns;
    uint8_t *nv, *nsv;

    if (cells <= st->patch_cap) return 1;
    np  = realloc(st->patch, cells * sizeof *np);
    if (np == NULL) return 0;
    st->patch = np;

    nv  = realloc(st->valid, cells * sizeof *nv);
    if (nv == NULL) return 0;
    st->valid = nv;

    ns  = realloc(st->scratch, cells * sizeof *ns);
    if (ns == NULL) return 0;
    st->scratch = ns;

    nsv = realloc(st->scratch_valid, cells * sizeof *nsv);
    if (nsv == NULL) return 0;
    st->scratch_valid = nsv;

    st->patch_cap = cells;
    return 1;
}

/** @brief Sample the live desktop patch around (@c cx, @c cy); returns 1 if changed. */
static int capture_patch(mag_state_t *st, int force)
{
    mag_layout_t L;
    size_t cells;
    int x0, y0;

    if (st->frozen && st->has_patch && !force) return 0;
    compute_layout(st, &L);
    cells = (size_t)L.cols * (size_t)L.rows;
    if (cells == 0u || !ensure_patch_cap(st, cells)) return 0;

    x0 = st->cx - L.cols / 2;
    y0 = st->cy - L.rows / 2;
    if (!surface_host_sample_rect(x0, y0, L.cols, L.rows,
                                  st->scratch, st->scratch_valid)) {
        return 0;
    }

    if (!force && st->has_patch &&
        st->patch_cols == L.cols && st->patch_rows == L.rows &&
        memcmp(st->patch, st->scratch, cells * sizeof *st->patch) == 0 &&
        memcmp(st->valid, st->scratch_valid, cells * sizeof *st->valid) == 0) {
        return 0;
    }

    memcpy(st->patch, st->scratch, cells * sizeof *st->patch);
    memcpy(st->valid, st->scratch_valid, cells * sizeof *st->valid);
    st->patch_cols = L.cols;
    st->patch_rows = L.rows;
    st->has_patch = 1;
    return 1;
}

/** @brief Return the currently inspected pixel's screen coordinates and RGB value. */
static int inspected_pixel(const mag_state_t *st, int *out_x, int *out_y,
                           uint32_t *out_rgb)
{
    int cc, cr, tc, tr;
    size_t idx;

    if (!st->has_patch || st->patch_cols <= 0 || st->patch_rows <= 0) {
        if (out_x) *out_x = st->cx;
        if (out_y) *out_y = st->cy;
        if (out_rgb) *out_rgb = 0u;
        return 0;
    }
    cc = st->patch_cols / 2;
    cr = st->patch_rows / 2;
    tc = clamp_i(cc + (st->frozen ? st->pick_dx : 0), 0, st->patch_cols - 1);
    tr = clamp_i(cr + (st->frozen ? st->pick_dy : 0), 0, st->patch_rows - 1);
    if (out_x) *out_x = st->cx + (tc - cc);
    if (out_y) *out_y = st->cy + (tr - cr);
    idx = (size_t)tr * (size_t)st->patch_cols + (size_t)tc;
    if (out_rgb) *out_rgb = st->patch[idx] & 0x00ffffffu;
    return st->valid[idx] != 0u;
}

/** @brief Copy the inspected pixel's #RRGGBB string to the clipboard. */
static void copy_hex(mag_state_t *st)
{
    uint32_t rgb = 0u;
    char hex[12];

    (void)inspected_pixel(st, NULL, NULL, &rgb);
    snprintf(hex, sizeof hex, "#%06lX", (unsigned long)rgb);
    if (st->services && st->services->clip_set) {
        (void)st->services->clip_set(st->services->ctx, hex);
    }
    snprintf(st->copy_note, sizeof st->copy_note, "Copied %s", hex);
    st->copy_until_us = st->last_poll_us + MAG_COPY_NOTE_US;
}

/*---------------------------------------------------------------------------*/
/* DRAWING                                                                   */
/*---------------------------------------------------------------------------*/

/** @brief Paint the magnified pixel grid, optional gridlines, and center crosshair. */
static void paint_loupe(const mag_state_t *st, tiku_surface_t *s,
                        const mag_layout_t *L)
{
    tiku_rect_t saved = s->clip;
    tiku_rect_t inner = tiku_inset(L->loupe, 2);
    int z = L->zoom;
    int ox = L->grid_area.x;
    int oy = L->grid_area.y;

    tiku_ui_sunken(s, L->loupe, 0x1a1e24);
    tiku_clip_set(s, clip_intersect(saved, inner));

    if (!st->has_patch || st->patch_cols <= 0 || st->patch_rows <= 0) {
        const tiku_font_t *sf = small_font();
        tiku_text(s, sf, inner.x + 10, inner.y + 18 + sf->ascent,
                  "Waiting for desktop frame...", 0xc0c8d0);
        tiku_clip_set(s, saved);
        return;
    }

    /* Map current viewport cells cleanly onto the captured patch (even when frozen & zoomed). */
    {
        int half_vc = L->cols / 2;
        int half_vr = L->rows / 2;
        int half_pc = st->patch_cols / 2;
        int half_pr = st->patch_rows / 2;

        for (int r = 0; r < L->rows; r++) {
            int pr = half_pr + (r - half_vr);
            int py = oy + r * z;

            for (int c = 0; c < L->cols; c++) {
                int pc = half_pc + (c - half_vc);
                int px = ox + c * z;
                tiku_rgb_t col;

                if (pr >= 0 && pr < st->patch_rows &&
                    pc >= 0 && pc < st->patch_cols) {
                    size_t idx = (size_t)pr * (size_t)st->patch_cols + (size_t)pc;
                    if (st->valid[idx]) {
                        col = st->patch[idx] & 0x00ffffffu;
                    } else {
                        col = ((r + c) & 1) ? 0x2a2e36 : 0x1d2026;
                    }
                } else {
                    col = ((r + c) & 1) ? 0x2a2e36 : 0x1d2026;
                }
                tiku_fill(s, (tiku_rect_t){ px, py, z, z }, col);
            }
        }
    }

    /* Pixel grid lines (classic BeOS Magnify look when zoom >= 4). */
    if (st->show_grid && z >= 4) {
        tiku_rgb_t gcol = 0x7c828a;

        for (int c = 0; c <= L->cols; c++) {
            tiku_vline(s, ox + c * z, oy, L->rows * z, gcol);
        }
        for (int r = 0; r <= L->rows; r++) {
            tiku_hline(s, ox, oy + r * z, L->cols * z, gcol);
        }
    }

    /* Contrasting crosshair and center pixel frame. */
    if (st->show_cross) {
        int tc = L->cols / 2 + (st->frozen ? st->pick_dx : 0);
        int tr = L->rows / 2 + (st->frozen ? st->pick_dy : 0);

        if (tc >= 0 && tc < L->cols && tr >= 0 && tr < L->rows) {
            int cx = ox + tc * z;
            int cy = oy + tr * z;
            uint32_t rgb = 0u;
            unsigned r8, g8, b8, luma;
            tiku_rgb_t outer, inner_c;

            (void)inspected_pixel(st, NULL, NULL, &rgb);
            r8 = (rgb >> 16) & 0xffu;
            g8 = (rgb >> 8) & 0xffu;
            b8 = rgb & 0xffu;
            luma = (r8 * 3u + g8 * 6u + b8) / 10u;
            outer   = luma > 128u ? 0x000000 : 0xffffff;
            inner_c = luma > 128u ? 0xffffff : 0x000000;

            /* Subtle edge ticks along the center axis outside the target pixel. */
            if (tc > 0) {
                tiku_hline(s, ox, cy + z / 2, cx - ox - 1, outer);
            }
            if (tc + 1 < L->cols) {
                int rx = cx + z + 1;
                tiku_hline(s, rx, cy + z / 2, (ox + L->cols * z) - rx, outer);
            }
            if (tr > 0) {
                tiku_vline(s, cx + z / 2, oy, cy - oy - 1, outer);
            }
            if (tr + 1 < L->rows) {
                int by = cy + z + 1;
                tiku_vline(s, cx + z / 2, by, (oy + L->rows * z) - by, outer);
            }

            /* Crisp double box framing the exact inspected pixel. */
            tiku_frame(s, (tiku_rect_t){ cx - 1, cy - 1, z + 2, z + 2 }, outer);
            tiku_frame(s, (tiku_rect_t){ cx, cy, z, z }, inner_c);
        }
    }

    tiku_clip_set(s, saved);
}

/** @brief Paint the complete Magnify window. */
static void magnify_paint(void *app, uint32_t id, tiku_surface_t *s)
{
    mag_state_t *st = app;
    mag_layout_t L;
    const tiku_font_t *bf = tiku_font_bold();
    const tiku_font_t *sf = small_font();
    char buf[64];
    int px = 0, py = 0, ok;
    uint32_t rgb = 0u;

    (void)id;
    st->w = s->w;
    st->h = s->h;
    compute_layout(st, &L);

    tiku_ui_panel(s, (tiku_rect_t){ 0, 0, s->w, s->h });

    /* Top toolbar */
    tiku_ui_button(s, L.zoom_out, "-",
                   st->zoom_idx <= 0 ? TIKU_S_DISABLED : 0);
    snprintf(buf, sizeof buf, "%dx", L.zoom);
    {
        int tw = tiku_text_width(bf, buf);
        tiku_text(s, bf,
                  L.zoom_lbl.x + (L.zoom_lbl.w - tw) / 2,
                  L.zoom_lbl.y + (L.zoom_lbl.h - bf->height) / 2 + bf->ascent,
                  buf, TIKU_C_TEXT);
    }
    tiku_ui_button(s, L.zoom_in, "+",
                   st->zoom_idx >= ZOOM_COUNT - 1 ? TIKU_S_DISABLED : 0);
    tiku_ui_button(s, L.grid_btn, "Grid",
                   st->show_grid ? TIKU_S_PRESSED : 0);
    tiku_ui_button(s, L.cross_btn, "Cross",
                   st->show_cross ? TIKU_S_PRESSED : 0);
    tiku_ui_button(s, L.freeze_btn, st->frozen ? "Live" : "Freeze",
                   st->frozen ? TIKU_S_PRESSED : 0);

    paint_loupe(st, s, &L);

    /* Bottom color swatch and coordinate readout */
    ok = inspected_pixel(st, &px, &py, &rgb);
    tiku_ui_sunken(s, L.swatch, ok ? rgb : 0x262a30);
    {
        int tx = L.swatch.x + L.swatch.w + 8;
        int tw_avail = L.copy_btn.x - 6 - tx;
        tiku_rect_t saved = s->clip;

        tiku_clip_set(s, clip_intersect(saved, (tiku_rect_t){
            tx, L.info.y, tw_avail > 0 ? tw_avail : 0, L.info.h
        }));
        if (ok) {
            snprintf(buf, sizeof buf, "#%06lX   R:%u  G:%u  B:%u",
                     (unsigned long)rgb,
                     (unsigned)((rgb >> 16) & 0xffu),
                     (unsigned)((rgb >> 8) & 0xffu),
                     (unsigned)(rgb & 0xffu));
        } else {
            snprintf(buf, sizeof buf, "Outside screen");
        }
        tiku_text(s, bf, tx, L.info.y + 4 + bf->ascent, buf, TIKU_C_TEXT);

        if (st->copy_note[0] != '\0' && st->last_poll_us <= st->copy_until_us) {
            tiku_text(s, sf, tx, L.info.y + 4 + bf->height + 4 + sf->ascent,
                      st->copy_note, 0x166a2e);
        } else if (st->frozen) {
            snprintf(buf, sizeof buf, "x:%d, y:%d  \xC2\xB7  %dx%d  \xC2\xB7  FROZEN",
                     px, py, L.cols, L.rows);
            tiku_text(s, sf, tx, L.info.y + 4 + bf->height + 4 + sf->ascent,
                      buf, 0x9a4a12);
        } else {
            snprintf(buf, sizeof buf, "x:%d, y:%d  \xC2\xB7  %dx%d  \xC2\xB7  Drag to pan",
                     px, py, L.cols, L.rows);
            tiku_text(s, sf, tx, L.info.y + 4 + bf->height + 4 + sf->ascent,
                      buf, tiku_dim(TIKU_C_TEXT, TIKU_C_PANEL));
        }
        tiku_clip_set(s, saved);
    }
    tiku_ui_button(s, L.copy_btn, "Copy", 0);
}

/*---------------------------------------------------------------------------*/
/* MENUS, EVENTS AND LIFECYCLE                                               */
/*---------------------------------------------------------------------------*/

/** @brief Publish Magnify's menu bar using transient heap storage. */
static void publish_menus(mag_state_t *st)
{
    tiku_menuset_t *set;

    if (!st->services || !st->services->menus || !st->id) return;
    set = calloc(1, sizeof *set);
    if (set == NULL) return;

    set->nmenu = 1;
    snprintf(set->menu[0].title, sizeof set->menu[0].title, "Magnify");
    set->menu[0].nitem = 7;

    snprintf(set->menu[0].item[0].label, sizeof set->menu[0].item[0].label,
             "Zoom In (+)");
    set->menu[0].item[0].command = CMD_ZOOM_IN;
    set->menu[0].item[0].enabled = st->zoom_idx < ZOOM_COUNT - 1;

    snprintf(set->menu[0].item[1].label, sizeof set->menu[0].item[1].label,
             "Zoom Out (-)");
    set->menu[0].item[1].command = CMD_ZOOM_OUT;
    set->menu[0].item[1].enabled = st->zoom_idx > 0;

    snprintf(set->menu[0].item[2].label, sizeof set->menu[0].item[2].label,
             "%s", st->show_grid ? "Hide Grid" : "Show Grid");
    set->menu[0].item[2].command = CMD_TOGGLE_GRID;
    set->menu[0].item[2].enabled = 1;

    snprintf(set->menu[0].item[3].label, sizeof set->menu[0].item[3].label,
             "%s", st->show_cross ? "Hide Crosshair" : "Show Crosshair");
    set->menu[0].item[3].command = CMD_TOGGLE_CROSS;
    set->menu[0].item[3].enabled = 1;

    snprintf(set->menu[0].item[4].label, sizeof set->menu[0].item[4].label,
             "%s", st->frozen ? "Resume Live Update" : "Freeze Image");
    set->menu[0].item[4].command = CMD_TOGGLE_FREEZE;
    set->menu[0].item[4].enabled = 1;

    snprintf(set->menu[0].item[5].label, sizeof set->menu[0].item[5].label,
             "Copy Color (#RRGGBB)");
    set->menu[0].item[5].command = CMD_COPY_HEX;
    set->menu[0].item[5].enabled = 1;

    snprintf(set->menu[0].item[6].label, sizeof set->menu[0].item[6].label,
             "Close");
    set->menu[0].item[6].command = CMD_CLOSE;
    set->menu[0].item[6].enabled = 1;

    (void)st->services->menus(st->services->ctx, st->id, set);
    free(set);
}

/** @brief Step zoom index by @p delta and refresh patch and menus. */
static void step_zoom(mag_state_t *st, int delta)
{
    int next = clamp_i(st->zoom_idx + delta, 0, ZOOM_COUNT - 1);

    if (next == st->zoom_idx) return;
    st->zoom_idx = next;
    if (!st->frozen) (void)capture_patch(st, 1);
    publish_menus(st);
    request_redraw(st);
}

/** @brief Toggle Freeze / Live state cleanly. */
static void toggle_freeze(mag_state_t *st)
{
    st->frozen = !st->frozen;
    st->pick_dx = 0;
    st->pick_dy = 0;
    if (!st->frozen) {
        sync_seen_pointer(st);
        (void)capture_patch(st, 1);
    }
    publish_menus(st);
    request_redraw(st);
}

/** @brief Nudge center pixel (or frozen crosshair) by (@p dx, @p dy). */
static void nudge_target(mag_state_t *st, int dx, int dy)
{
    if (st->frozen) {
        int lim_x = st->patch_cols > 1 ? st->patch_cols / 2 : 0;
        int lim_y = st->patch_rows > 1 ? st->patch_rows / 2 : 0;
        st->pick_dx = clamp_i(st->pick_dx + dx, -lim_x, lim_x);
        st->pick_dy = clamp_i(st->pick_dy + dy, -lim_y, lim_y);
        request_redraw(st);
        return;
    }
    st->cx = clamp_i(st->cx + dx, 0, st->screen_w - 1);
    st->cy = clamp_i(st->cy + dy, 0, st->screen_h - 1);
    (void)capture_patch(st, 1);
    request_redraw(st);
}

/** @brief Handle pointer, keyboard and resize events. */
static int magnify_event(void *state, const tiku_event_t *ev)
{
    mag_state_t *st = state;
    mag_layout_t L;

    if (ev->type == TIKU_EVENT_CLOSE ||
        (ev->type == TIKU_EVENT_KEY_DOWN && (ev->modifiers & TIKU_MOD_CMD) &&
         (ev->key == 'w' || ev->key == 'q'))) return 1;
    if (ev->type == TIKU_EVENT_RESIZE) {
        st->w = ev->width;
        st->h = ev->height;
        if (!st->frozen) (void)capture_patch(st, 1);
        request_redraw(st);
        return 0;
    }
    if (ev->type == TIKU_EVENT_DEACTIVATED) {
        st->panning = 0;
        return 0;
    }

    if (ev->type == TIKU_EVENT_POINTER_DOWN ||
        ev->type == TIKU_EVENT_POINTER_MOVE ||
        ev->type == TIKU_EVENT_POINTER_UP) {
        /* Ignore Magnify's own pointer events in global cursor tracking. */
        sync_seen_pointer(st);
    }

    compute_layout(st, &L);

    if (ev->type == TIKU_EVENT_POINTER_DOWN) {
        if (pt_in(L.zoom_out, ev->x, ev->y)) {
            step_zoom(st, -1);
            return 0;
        }
        if (pt_in(L.zoom_in, ev->x, ev->y)) {
            step_zoom(st, 1);
            return 0;
        }
        if (pt_in(L.grid_btn, ev->x, ev->y)) {
            st->show_grid = !st->show_grid;
            publish_menus(st);
            request_redraw(st);
            return 0;
        }
        if (pt_in(L.cross_btn, ev->x, ev->y)) {
            st->show_cross = !st->show_cross;
            publish_menus(st);
            request_redraw(st);
            return 0;
        }
        if (pt_in(L.freeze_btn, ev->x, ev->y)) {
            toggle_freeze(st);
            return 0;
        }
        if (pt_in(L.copy_btn, ev->x, ev->y)) {
            copy_hex(st);
            request_redraw(st);
            return 0;
        }
        if (pt_in(L.loupe, ev->x, ev->y)) {
            st->panning = 1;
            st->pan_moved = 0;
            st->pan_x0 = ev->x;
            st->pan_y0 = ev->y;
            st->pan_cx0 = st->cx;
            st->pan_cy0 = st->cy;
            return 0;
        }
        return 0;
    }

    if (ev->type == TIKU_EVENT_POINTER_MOVE) {
        if (st->panning && !st->frozen) {
            int dx = ev->x - st->pan_x0;
            int dy = ev->y - st->pan_y0;

            if (dx > 4 || dx < -4 || dy > 4 || dy < -4) st->pan_moved = 1;
            if (st->pan_moved) {
                int ncx = clamp_i(st->pan_cx0 - dx / L.zoom, 0, st->screen_w - 1);
                int ncy = clamp_i(st->pan_cy0 - dy / L.zoom, 0, st->screen_h - 1);
                if (ncx != st->cx || ncy != st->cy) {
                    st->cx = ncx;
                    st->cy = ncy;
                    (void)capture_patch(st, 1);
                    request_redraw(st);
                }
            }
        }
        return 0;
    }

    if (ev->type == TIKU_EVENT_POINTER_UP) {
        if (st->panning && !st->pan_moved && pt_in(L.grid_area, ev->x, ev->y)) {
            int col = (ev->x - L.grid_area.x) / L.zoom;
            int row = (ev->y - L.grid_area.y) / L.zoom;
            int dcol = col - L.cols / 2;
            int drow = row - L.rows / 2;

            if (st->frozen) {
                int lim_x = st->patch_cols > 1 ? st->patch_cols / 2 : 0;
                int lim_y = st->patch_rows > 1 ? st->patch_rows / 2 : 0;
                st->pick_dx = clamp_i(dcol, -lim_x, lim_x);
                st->pick_dy = clamp_i(drow, -lim_y, lim_y);
                request_redraw(st);
            } else {
                st->cx = clamp_i(st->cx + dcol, 0, st->screen_w - 1);
                st->cy = clamp_i(st->cy + drow, 0, st->screen_h - 1);
                (void)capture_patch(st, 1);
                request_redraw(st);
            }
        }
        st->panning = 0;
        st->pan_moved = 0;
        return 0;
    }

    if (ev->type == TIKU_EVENT_KEY_DOWN) {
        char ch = (ev->text[0] != '\0' && ev->text[1] == '\0') ? ev->text[0] : 0;

        if (ch == 0 && ev->key >= 32u && ev->key < 127u) ch = (char)ev->key;
        switch (ev->key) {
        case TIKU_KEY_LEFT:  nudge_target(st, -1, 0); return 0;
        case TIKU_KEY_RIGHT: nudge_target(st, 1, 0);  return 0;
        case TIKU_KEY_UP:    nudge_target(st, 0, -1); return 0;
        case TIKU_KEY_DOWN:  nudge_target(st, 0, 1);  return 0;
        default: break;
        }
        switch (ch) {
        case '+':
        case '=': step_zoom(st, 1); return 0;
        case '-': step_zoom(st, -1); return 0;
        case 'g':
        case 'G':
            st->show_grid = !st->show_grid;
            publish_menus(st);
            request_redraw(st);
            return 0;
        case 'c':
        case 'C':
            st->show_cross = !st->show_cross;
            publish_menus(st);
            request_redraw(st);
            return 0;
        case ' ':
            toggle_freeze(st);
            return 0;
        default:
            break;
        }
    }
    return 0;
}

/** @brief Handle Magnify menu bar commands. */
static int magnify_pick(void *state, uint32_t window, int command)
{
    mag_state_t *st = state;

    (void)window;
    switch (command) {
    case CMD_ZOOM_IN:       step_zoom(st, 1); break;
    case CMD_ZOOM_OUT:      step_zoom(st, -1); break;
    case CMD_TOGGLE_GRID:
        st->show_grid = !st->show_grid;
        publish_menus(st);
        request_redraw(st);
        break;
    case CMD_TOGGLE_CROSS:
        st->show_cross = !st->show_cross;
        publish_menus(st);
        request_redraw(st);
        break;
    case CMD_TOGGLE_FREEZE: toggle_freeze(st); break;
    case CMD_COPY_HEX:
        copy_hex(st);
        request_redraw(st);
        break;
    case CMD_CLOSE:         return 1;
    default:                break;
    }
    return 0;
}

/** @brief Periodic tick: track global pointer outside Magnify and live-refresh pixels. */
static void magnify_tick(void *state, int64_t now_us)
{
    mag_state_t *st = state;
    int sw = 0, sh = 0, gx = 0, gy = 0;
    uint32_t seq = st->seen_seq;
    int dirty = 0;

    if (now_us > 0 && st->copy_note[0] != '\0' && now_us > st->copy_until_us) {
        st->copy_note[0] = '\0';
        dirty = 1;
    }

    if (st->frozen) {
        if (now_us > 0) st->last_poll_us = now_us;
        if (dirty) request_redraw(st);
        return;
    }

    if (surface_host_screen_info(&sw, &sh, &gx, &gy, &seq)) {
        if (sw > 0 && sh > 0) {
            st->screen_w = sw;
            st->screen_h = sh;
        }
        if (seq != st->seen_seq && !st->panning) {
            st->seen_seq = seq;
            gx = clamp_i(gx, 0, st->screen_w - 1);
            gy = clamp_i(gy, 0, st->screen_h - 1);
            if (gx != st->cx || gy != st->cy) {
                st->cx = gx;
                st->cy = gy;
                dirty = 1;
            }
        }
    }

    if (dirty || now_us <= 0 || st->last_poll_us == 0 ||
        now_us - st->last_poll_us >= MAG_POLL_US) {
        if (now_us > 0) st->last_poll_us = now_us;
        if (capture_patch(st, dirty)) dirty = 1;
    }
    if (dirty) request_redraw(st);
}

/** @brief Open the Magnify window and capture the initial screen patch. */
static int magnify_start(void **state, const tiku_app_services_t *services)
{
    mag_state_t *st;
    int sw = 1024, sh = 600, gx = 0, gy = 0;
    uint32_t seq = 0u;

    if (!services) return -1;
    if (!(services->open_drawn && services->redraw) &&
        !(services->open && services->frame)) {
        return -1;
    }
    st = calloc(1, sizeof *st);
    if (st == NULL) return -1;

    st->services = services;
    st->w = MAG_DEF_W;
    st->h = MAG_DEF_H;
    st->zoom_idx = 3; /* 8x */
    st->show_grid = 1;
    st->show_cross = 1;
    st->screen_w = sw;
    st->screen_h = sh;

    if (surface_host_screen_info(&sw, &sh, &gx, &gy, &seq)) {
        if (sw > 0 && sh > 0) {
            st->screen_w = sw;
            st->screen_h = sh;
        }
        st->seen_seq = seq;
        st->cx = (gx > 0 || gy > 0) ? clamp_i(gx, 0, st->screen_w - 1)
                                    : st->screen_w / 2;
        st->cy = (gx > 0 || gy > 0) ? clamp_i(gy, 0, st->screen_h - 1)
                                    : st->screen_h / 2;
    } else {
        st->cx = st->screen_w / 2;
        st->cy = st->screen_h / 2;
    }

    (void)capture_patch(st, 1);

    if (services->open_drawn && services->redraw) {
        st->id = services->open_drawn(services->ctx, "Magnify",
                                      st->w, st->h, magnify_paint, st);
    } else {
        st->id = services->open(services->ctx, "Magnify", st->w, st->h);
    }
    if (!st->id) {
        free(st->patch);
        free(st->valid);
        free(st->scratch);
        free(st->scratch_valid);
        free(st);
        return -1;
    }
    if (services->sizeable) services->sizeable(services->ctx, st->id);
    publish_menus(st);
    request_redraw(st);
    *state = st;
    return 0;
}

/** @brief Release Magnify state and patch buffers on window close. */
static void magnify_stop(void *state)
{
    mag_state_t *st = state;

    if (st == NULL) return;
    tiku_surface_free(st->frame);
    free(st->patch);
    free(st->valid);
    free(st->scratch);
    free(st->scratch_valid);
    free(st);
}

const tiku_app_descriptor_t surface_magnify_app = {
    .id = "org.tikuos.magnify",
    .name = "Magnify",
    .start = magnify_start,
    .stop = magnify_stop,
    .event = magnify_event,
    .tick = magnify_tick,
    .pick = magnify_pick
};

#ifdef SURFACE_APP_MODULE
const tiku_app_export_t tiku_app_v1 = {
    TIKU_APP_ABI, sizeof surface_magnify_app, &surface_magnify_app
};
#endif
