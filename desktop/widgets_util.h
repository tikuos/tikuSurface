/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * widgets_util.h - shared layout, touch drag and vector painting helpers for
 * TikuSurface floating desktop widgets.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef SURFACE_WIDGETS_UTIL_H_
#define SURFACE_WIDGETS_UTIL_H_

#include "tiku_font.h"
#include "tiku_gfx.h"
#include "tiku_text_layout.h"
#include "tiku_trk_builtin.h"
#include "tiku_ui.h"
#include "tiku_window.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define WMORE_DRAG_SLOP 5
#define WMORE_PI        3.14159265f

/** @brief Body-drag state shared across floating widget event handlers. */
typedef struct {
    int down;
    int dragging;
    int start_x;
    int start_y;
} wmore_drag_t;

/** @brief Smaller plain face one step below the active UI font size. */
static inline const tiku_font_t *wmore_small_font(void)
{
    return tiku_font_small();
}

/** @brief Large bold face for primary numeric readouts. */
static inline const tiku_font_t *wmore_big_font(void)
{
    const tiku_font_t *base = tiku_font_at(14);
    const tiku_font_t *bold = base ? tiku_font_styled(base, TIKU_FONT_BOLD) : NULL;

    if (bold && bold->hi) return bold->hi;
    if (base && base->hi) return base->hi;
    return tiku_font_bold();
}

/** @brief Medium bold face one step above the default UI font. */
static inline const tiku_font_t *wmore_med_font(void)
{
    const tiku_font_t *base = tiku_font_at(16);
    const tiku_font_t *bold = base ? tiku_font_styled(base, TIKU_FONT_BOLD) : NULL;

    return bold ? bold : tiku_font_bold();
}

/** @brief Whether point (@p x, @p y) lies inside @p r. */
static inline int wmore_pt_in(tiku_rect_t r, int x, int y)
{
    return tiku_rect_contains(r, x, y);
}

/** @brief Drain chromatic color @p c to luminance under monochrome theme. */
static inline tiku_rgb_t wmore_color(tiku_rgb_t c)
{
    return tiku_theme_color(c);
}

/** @brief Whether the active theme panel surface is dark. */
static inline int wmore_is_dark(void)
{
    return tiku_theme_is_dark();
}

/** @brief Subtle inner card surface color adapted to light and dark themes. */
static inline tiku_rgb_t wmore_card_bg(void)
{
    return wmore_is_dark()
               ? tiku_tint(TIKU_C_PANEL, 0.86f)
               : tiku_tint(TIKU_C_PANEL, 0.50f);
}

/** @brief Subtle card border adapted to light and dark themes. */
static inline tiku_rgb_t wmore_border(void)
{
    return wmore_is_dark()
               ? tiku_tint(TIKU_C_PANEL, 1.40f)
               : tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_2);
}

/** @brief Cancel any in-flight body drag on widget @p w. */
static inline void wmore_drag_cancel(tiku_workspace_t *ws, wmore_drag_t *d,
                                     tiku_window_t *w)
{
    if (d->dragging && ws && tiku_workspace_moving(ws) == w) {
        tiku_workspace_end_track(ws);
    }
    d->down = 0;
    d->dragging = 0;
}

/** @brief Handle body dragging on @p w; return 1 on a clean tap release. */
static inline int wmore_drag_step(tiku_workspace_t *ws, wmore_drag_t *d,
                                  tiku_window_t *w, const tiku_event_t *ev,
                                  int *dirty)
{
    if (ev->type == TIKU_EVENT_POINTER_DOWN && ev->button == 1u) {
        d->down = 1;
        d->dragging = 0;
        d->start_x = ev->x;
        d->start_y = ev->y;
        return 0;
    }
    if (ev->type == TIKU_EVENT_POINTER_MOVE && d->down) {
        if (!d->dragging && ws &&
            (abs(ev->x - d->start_x) >= WMORE_DRAG_SLOP ||
             abs(ev->y - d->start_y) >= WMORE_DRAG_SLOP)) {
            tiku_workspace_begin_track(ws, w, TIKU_HIT_TAB,
                                       d->start_x, d->start_y);
            d->dragging = 1;
        }
        if (d->dragging && ws && tiku_workspace_track(ws, ev->x, ev->y)) {
            if (dirty) *dirty = 1;
        }
        return 0;
    }
    if (ev->type == TIKU_EVENT_POINTER_UP && d->down) {
        int was_drag = d->dragging;

        wmore_drag_cancel(ws, d, w);
        if (was_drag) {
            if (dirty) *dirty = 1;
            return 0;
        }
        return 1;
    }
    if (ev->type == TIKU_EVENT_DEACTIVATED) {
        wmore_drag_cancel(ws, d, w);
    }
    return 0;
}

/** @brief Paint left-aligned text with top edge at @p top_y. */
static inline void wmore_text(tiku_surface_t *s, const tiku_font_t *f,
                              int x, int top_y, const char *text, tiku_rgb_t c)
{
    tiku_text(s, f, x, top_y + f->ascent, text, c);
}

/** @brief Paint right-aligned text vertically centered inside @p r. */
static inline void wmore_text_right(tiku_surface_t *s, const tiku_font_t *f,
                                    tiku_rect_t r, const char *text,
                                    tiku_rgb_t c)
{
    int tw = tiku_text_width(f, text);
    int tx = r.x + r.w - tw;
    int ty = r.y + (r.h - f->height) / 2 + f->ascent;

    if (tx < r.x) tx = r.x;
    tiku_text(s, f, tx, ty, text, c);
}

/** @brief Paint a rounded touch pill button with optional active fill. */
static inline void wmore_pill(tiku_surface_t *s, tiku_rect_t r,
                              const char *label, int active,
                              tiku_rgb_t accent)
{
    const tiku_font_t *sf = wmore_small_font();
    tiku_rgb_t acc = wmore_color(accent);
    tiku_rgb_t bg = active
                        ? acc
                        : (wmore_is_dark()
                               ? tiku_tint(TIKU_C_PANEL, 1.18f)
                               : tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_1));
    tiku_rgb_t bd = active ? acc : wmore_border();
    tiku_rgb_t ink = active ? TIKU_C_SELTEXT : TIKU_C_TEXT;

    tiku_fill_round(s, r, 5, TIKU_CORNER_ALL, bg);
    tiku_frame_round(s, r, 5, TIKU_CORNER_ALL, bd);
    tiku_text_centered(s, sf, r, label, ink);
}

/** @brief Paint a larger bold primary touch button. */
static inline void wmore_button(tiku_surface_t *s, tiku_rect_t r,
                                const char *label, int active,
                                tiku_rgb_t accent)
{
    const tiku_font_t *bf = tiku_font_bold();
    tiku_rgb_t acc = wmore_color(accent);
    tiku_rgb_t bg = active
                        ? acc
                        : (wmore_is_dark()
                               ? tiku_tint(TIKU_C_PANEL, 1.22f)
                               : tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_1));
    tiku_rgb_t bd = active ? acc : wmore_border();
    tiku_rgb_t ink = active ? TIKU_C_SELTEXT : TIKU_C_TEXT;

    tiku_fill_round(s, r, 6, TIKU_CORNER_ALL, bg);
    tiku_frame_round(s, r, 6, TIKU_CORNER_ALL, bd);
    tiku_text_centered(s, bf, r, label, ink);
}

/** @brief Paint a rounded horizontal progress bar filled to @p frac (0..1). */
static inline void wmore_bar(tiku_surface_t *s, tiku_rect_t r, float frac,
                             tiku_rgb_t track, tiku_rgb_t fill)
{
    tiku_ui_bar(s, r, frac, track, tiku_theme_color(fill));
}

/** @brief Draw a filled circle centered at (@p cx, @p cy) with radius @p rad. */
static inline void wmore_fill_circle(tiku_surface_t *s, int cx, int cy,
                                     int rad, tiku_rgb_t c)
{
    tiku_fill_circle(s, cx, cy, rad, c);
}

/** @brief Draw a crisp clockwise progress ring starting at 12 o'clock. */
static inline void wmore_ring_arc(tiku_surface_t *s, int cx, int cy,
                                  int r_out, int r_in, float frac,
                                  tiku_rgb_t track, tiku_rgb_t fill)
{
    int pm;

    if (frac < 0.0f) frac = 0.0f;
    if (frac > 1.0f) frac = 1.0f;
    pm = (int)(frac * 1000.0f + 0.5f);
    tiku_ring_arc(s, cx, cy, r_out, r_in, 1000, track);
    if (pm > 0) {
        tiku_ring_arc(s, cx, cy, r_out, r_in, pm, tiku_theme_color(fill));
    }
}

/** @brief Draw a line segment from (@p x0,@p y0) to (@p x1,@p y1). */
static inline void wmore_line(tiku_surface_t *s, int x0, int y0,
                              int x1, int y1, int thick, tiku_rgb_t c)
{
    tiku_line(s, x0, y0, x1, y1, thick, c);
}

/** @brief Draw a standard rounded floating widget outer panel frame. */
static inline void wmore_paint_bg(tiku_surface_t *s, tiku_rect_t r)
{
    tiku_fill(s, r, TIKU_C_PANEL);
    tiku_frame(s, r, wmore_border());
}

/** @brief Trigger a bounded damage repaint on widget window @p w. */
static inline void wmore_redraw(tiku_window_t *w, int *dirty)
{
    if (!w || !w->open) return;
    tiku_trk_builtin_damage(w, tiku_window_content(w));
    if (dirty) *dirty = 1;
}

/** @brief Place a widget with content size (@p cw, @p ch) inside @p area. */
static inline tiku_rect_t wmore_place(tiku_rect_t area, int cw, int ch, int slot)
{
    int fw = cw + 2 * TIKU_WINDOW_BORDER;
    int fh = ch + tiku_window_tab_h() + 2 * TIKU_WINDOW_BORDER;
    int x = area.x + 28 + (slot % 4) * 34;
    int y = area.y + 24 + (slot % 3) * 30;

    if (x + fw > area.x + area.w - 16) x = area.x + area.w - fw - 16;
    if (y + fh > area.y + area.h - 16) y = area.y + area.h - fh - 16;
    if (x < area.x + 8) x = area.x + 8;
    if (y < area.y + 8) y = area.y + 8;
    return (tiku_rect_t){ x, y, fw, fh };
}

/** @brief Open a floating widget window with auto-hide tab and body drag support. */
static inline tiku_window_t *
wmore_open_win(tiku_workspace_t *ws, const char *title, tiku_rect_t frame,
               tiku_window_draw_fn paint, tiku_window_event_fn event,
               tiku_window_destroy_fn destroy)
{
    tiku_window_t *w = tiku_workspace_open(ws, title, frame, paint, NULL, NULL);

    if (!w) return NULL;
    tiku_window_set_opaque(w, 1);
    tiku_window_set_size_controls(w, 0, 0);
    tiku_window_set_tab_auto_hide(w, 1);
    tiku_window_set_handlers(w, event, NULL, destroy);
    return w;
}

#endif /* SURFACE_WIDGETS_UTIL_H_ */
