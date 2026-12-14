/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * test_calculator.c - host tests for Basic and Scientific Calculator app.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "calculator.h"
#include "tiku_gfx.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void (*draw_cb)(void *, uint32_t, tiku_surface_t *);
static void *draw_app;
static int win_w, win_h;
static int sizeable_called, menus_called, resize_called, redraws;
static char clip_buf[64];
static tiku_surface_t *surf;

static uint32_t host_open_drawn(void *ctx, const char *title, int w, int h,
                                void (*draw)(void *, uint32_t, tiku_surface_t *),
                                void *app)
{
    (void)ctx;
    assert(strcmp(title, "Calculator") == 0);
    win_w = w;
    win_h = h;
    draw_cb = draw;
    draw_app = app;
    surf = tiku_surface_new(w, h, TIKU_C_PANEL);
    assert(surf != NULL);
    return 1u;
}

static void host_redraw(void *ctx, uint32_t id)
{
    (void)ctx;
    assert(id == 1u);
    redraws++;
    if (draw_cb && surf) draw_cb(draw_app, id, surf);
}

static int host_sizeable(void *ctx, uint32_t id)
{
    (void)ctx;
    assert(id == 1u);
    sizeable_called++;
    return 1;
}

static int host_resize(void *ctx, uint32_t id, int w, int h)
{
    (void)ctx;
    assert(id == 1u && w > 0 && h > 0);
    win_w = w;
    win_h = h;
    resize_called++;
    tiku_surface_free(surf);
    surf = tiku_surface_new(w, h, TIKU_C_PANEL);
    assert(surf != NULL);
    return 0;
}

static int host_menus(void *ctx, uint32_t id, const tiku_menuset_t *set)
{
    (void)ctx;
    assert(id == 1u && set->nmenu == 1 && set->menu[0].nitem == 7);
    menus_called++;
    return 1;
}

static int host_clip_set(void *ctx, const char *text)
{
    (void)ctx;
    snprintf(clip_buf, sizeof clip_buf, "%s", text ? text : "");
    return 1;
}

static const char *host_clip_text(void *ctx, unsigned *stamp)
{
    (void)ctx;
    if (stamp) *stamp = 1u;
    return clip_buf;
}

static void tap(void *app, int x, int y)
{
    tiku_event_t d = { .type = TIKU_EVENT_POINTER_DOWN, .button = 1, .x = x, .y = y };
    tiku_event_t u = { .type = TIKU_EVENT_POINTER_UP, .button = 1, .x = x, .y = y };
    assert(surface_calculator_app.event(app, &d) == 0);
    assert(surface_calculator_app.event(app, &u) == 0);
}

static void press_key(void *app, unsigned key, char ch)
{
    tiku_event_t e = { .type = TIKU_EVENT_KEY_DOWN, .key = key };
    if (ch) e.text[0] = ch;
    assert(surface_calculator_app.event(app, &e) == 0);
}

static void type_str(void *app, const char *s)
{
    while (*s) {
        press_key(app, (unsigned)(unsigned char)*s, *s);
        s++;
    }
}

/* Copy current readout via Copy menu command (4) into clip_buf and return it. */
static const char *readout(void *app)
{
    clip_buf[0] = '\0';
    assert(surface_calculator_app.pick(app, 1, 4) == 0);
    return clip_buf;
}

static void assert_near(void *app, double expected, double tol)
{
    const char *s = readout(app);
    double got = strtod(s, NULL);
    assert(fabs(got - expected) <= tol);
}

/* Center of cell (row, col) matching calculator.c layout constants. */
static void tap_cell(void *app, int scientific, int row, int col)
{
    int cols = scientific ? 8 : 4;
    int grid_x = 10;
    int grid_y = 10 + 28 + 8 + 68 + 10;
    int grid_w = win_w - 20;
    int grid_h = win_h - grid_y - 10;
    int split_gap = scientific ? 10 : 0;
    int avail_w = grid_w - split_gap - (cols - 1) * 6;
    int avail_h = grid_h - 4 * 6;
    int cw = avail_w / cols;
    int ch = avail_h / 5;
    int x = grid_x + col * (cw + 6) + (scientific && col >= 4 ? split_gap : 0);
    int y = grid_y + row * (ch + 6);
    tap(app, x + cw / 2, y + ch / 2);
}

int main(void)
{
    static const tiku_app_services_t services = {
        .open_drawn = host_open_drawn,
        .redraw = host_redraw,
        .sizeable = host_sizeable,
        .resize = host_resize,
        .menus = host_menus,
        .clip_set = host_clip_set,
        .clip_text = host_clip_text
    };
    void *app = NULL;

    assert(surface_calculator_app.start(&app, &services) == 0);
    assert(app != NULL && sizeable_called == 1 && menus_called == 1 && redraws >= 1);
    assert(win_w == 324 && win_h == 416);
    assert(strcmp(readout(app), "0") == 0);

    /* Basic mode: precedence 2 + 3 * 4 = 14. */
    type_str(app, "2+3*4=");
    assert(strcmp(readout(app), "14") == 0);

    /* Repeated '=' repeats '+ 3' -> 8, 11, 14. */
    type_str(app, "5+3=");
    assert(strcmp(readout(app), "8") == 0);
    press_key(app, TIKU_KEY_RETURN, 0);
    assert(strcmp(readout(app), "11") == 0);

    /* Operator replacement: 5 + * 3 = 15. */
    assert(surface_calculator_app.pick(app, 1, 6) == 0); /* Clear All */
    type_str(app, "5+*3=");
    assert(strcmp(readout(app), "15") == 0);

    /* Context-aware percent: 200 + 15 % = 230. */
    type_str(app, "200+15%=");
    assert(strcmp(readout(app), "230") == 0);

    /* Smart C clears current entry only: 12 + 99 -> tap C -> 5 = 17. */
    type_str(app, "12+99");
    tap_cell(app, 0, 0, 0); /* C */
    assert(strcmp(readout(app), "0") == 0);
    type_str(app, "5=");
    assert(strcmp(readout(app), "17") == 0);

    /* Basic touchscreen keypad taps: 7, 8, Backspace -> 7, +/- -> -7, +, 10, = -> 3. */
    tap_cell(app, 0, 1, 0); /* 7 */
    tap_cell(app, 0, 1, 1); /* 8 */
    tap_cell(app, 0, 0, 1); /* Backspace -> 7 */
    tap_cell(app, 0, 4, 0); /* +/- -> -7 */
    tap_cell(app, 0, 3, 3); /* + */
    tap_cell(app, 0, 3, 0); /* 1 */
    tap_cell(app, 0, 4, 1); /* 0 */
    tap_cell(app, 0, 4, 3); /* = */
    assert(strcmp(readout(app), "3") == 0);

    /* Division by zero -> Error, next digit recovers cleanly. */
    type_str(app, "9/0=");
    assert(strcmp(readout(app), "Error") == 0);
    type_str(app, "4+6=");
    assert(strcmp(readout(app), "10") == 0);

    /* Paste from clipboard into calculator. */
    snprintf(clip_buf, sizeof clip_buf, "42.5");
    assert(surface_calculator_app.pick(app, 1, 5) == 0); /* Paste */
    type_str(app, "*2=");
    assert(strcmp(readout(app), "85") == 0);

    /* Switch to Scientific mode by tapping top-bar "Scientific" button. */
    tap(app, 10 + 72 + 4 + 44, 10 + 14);
    assert(resize_called == 1 && win_w == 560 && win_h == 440);

    /* Parentheses and implicit multiplication: (2 + 3) * 4 = 20, 2(3 + 4) = 14. */
    type_str(app, "(2+3)*4=");
    assert(strcmp(readout(app), "20") == 0);
    type_str(app, "2(3+4)=");
    assert(strcmp(readout(app), "14") == 0);

    /* Right-associative power: 2 ^ 3 ^ 2 = 512. */
    type_str(app, "2^3^2=");
    assert(strcmp(readout(app), "512") == 0);

    /* Trig in DEG mode: sin(30) = 0.5, cos(90) = 0, tan(90) = Error. */
    type_str(app, "30");
    tap_cell(app, 1, 1, 0); /* sin */
    assert_near(app, 0.5, 1e-9);

    type_str(app, "90");
    tap_cell(app, 1, 1, 1); /* cos */
    assert(strcmp(readout(app), "0") == 0);

    type_str(app, "90");
    tap_cell(app, 1, 1, 2); /* tan */
    assert(strcmp(readout(app), "Error") == 0);

    /* Switch to RAD via DEG/RAD button (row 0, col 3): sin(pi / 2) = 1. */
    tap_cell(app, 1, 0, 3); /* DEG -> RAD */
    tap_cell(app, 1, 3, 2); /* pi */
    type_str(app, "/2=");
    tap_cell(app, 1, 1, 0); /* sin */
    assert_near(app, 1.0, 1e-9);
    tap_cell(app, 1, 0, 3); /* RAD -> DEG */

    /* 2nd shift mode: asin(0.5) = 30, cbrt(-8) = -2, 27 yroot 3 = 3, 17 mod 5 = 2. */
    tap_cell(app, 1, 0, 0); /* 2nd ON */
    type_str(app, "0.5");
    tap_cell(app, 1, 1, 0); /* asin */
    assert_near(app, 30.0, 1e-9);

    type_str(app, "8");
    tap_cell(app, 1, 4, 4); /* +/- -> -8 */
    tap_cell(app, 1, 2, 2); /* cbrt */
    assert_near(app, -2.0, 1e-9);

    type_str(app, "27");
    tap_cell(app, 1, 1, 3); /* yroot */
    type_str(app, "3=");
    assert_near(app, 3.0, 1e-9);

    type_str(app, "17");
    tap_cell(app, 1, 3, 1); /* mod */
    type_str(app, "5=");
    assert(strcmp(readout(app), "2") == 0);

    /* EE scientific notation with exponent sign toggle: 1.5e-3 = 0.0015. */
    type_str(app, "1.5");
    tap_cell(app, 1, 3, 3); /* EE (2nd is ON) */
    type_str(app, "3");
    tap_cell(app, 1, 4, 4); /* +/- flips exponent to -3 */
    type_str(app, "=");
    assert_near(app, 0.0015, 1e-12);
    tap_cell(app, 1, 0, 0); /* 2nd OFF */

    /* ln(e) = 1, log(1000) = 3, sqrt(81) = 9, 5! = 120, (-1)! = Error. */
    tap_cell(app, 1, 3, 3); /* e */
    tap_cell(app, 1, 2, 0); /* ln */
    assert_near(app, 1.0, 1e-9);

    type_str(app, "1000");
    tap_cell(app, 1, 2, 1); /* log10 */
    assert(strcmp(readout(app), "3") == 0);

    type_str(app, "81");
    tap_cell(app, 1, 2, 2); /* sqrt */
    assert(strcmp(readout(app), "9") == 0);

    type_str(app, "5");
    tap_cell(app, 1, 3, 1); /* n! */
    assert(strcmp(readout(app), "120") == 0);

    type_str(app, "1");
    tap_cell(app, 1, 4, 4); /* -1 */
    tap_cell(app, 1, 3, 1); /* (-1)! -> Error */
    assert(strcmp(readout(app), "Error") == 0);

    /* Memory register: M+ 25, M- 10, MR -> 15, MC -> MR -> 0. */
    type_str(app, "25");
    tap_cell(app, 1, 4, 2); /* M+ */
    type_str(app, "10");
    tap_cell(app, 1, 4, 3); /* M- */
    type_str(app, "99");
    tap_cell(app, 1, 4, 1); /* MR -> 15 */
    assert(strcmp(readout(app), "15") == 0);
    tap_cell(app, 1, 4, 0); /* MC */
    tap_cell(app, 1, 4, 1); /* MR -> 0 */
    assert(strcmp(readout(app), "0") == 0);

    /* Switch back to Basic via menu command 1 -> resizes back to 324x416. */
    assert(surface_calculator_app.pick(app, 1, 1) == 0);
    assert(resize_called == 2 && win_w == 324 && win_h == 416);

    /* Close via menu command 7 returns 1. */
    assert(surface_calculator_app.pick(app, 1, 7) == 1);
    surface_calculator_app.stop(app);
    tiku_surface_free(surf);
    puts("PASS Calculator: Basic/Scientific modes, precedence, parens, trig, 2nd shift, EE, memory and clipboard");
    return 0;
}
