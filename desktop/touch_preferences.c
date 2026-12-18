/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * touch_preferences.c - Touch preferences
 *
 * Provides controls for touch magnification and calibration in the Settings
 * window.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "touch_preferences.h"
#include "tiku_dialog.h"
#include "tiku_font.h"
#include "tiku_gfx.h"
#include "tiku_posix.h"
#include "tiku_text_layout_paint.h"
#include "tiku_ui.h"
#include <fcntl.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

#define TOUCH_WIN_W 360
#define TOUCH_PAD 12
#define TOUCH_GAP 8

/*---------------------------------------------------------------------------*/
/* STATIC DATA                                                               */
/*---------------------------------------------------------------------------*/

static const char magnifier_file[] = "/data/ts/touch";
static int magnifier = 1;
static int save_failed;
static tiku_window_t *window;
static tiku_dialog_t dialog;

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/** @brief Load the saved touch magnifier setting from /data/ts/touch. */
void surface_touch_preferences_load(void)
{
    char value[2];
    int fd = tiku_posix_open(magnifier_file, O_RDONLY);
    magnifier = 1;
    if (fd < 0) return;
    ssize_t n = tiku_posix_read(fd, value, sizeof value);
    tiku_posix_close(fd);
    if (n == 1 && value[0] == '0') magnifier = 0;
}

/** @brief Return whether touch magnification of small controls is enabled. */
int surface_touch_magnifier(void)
{
    return magnifier;
}

/** @brief Persist the touch magnifier toggle to /data/ts/touch. */
static int save_magnifier(int enabled)
{
    char value = enabled ? '1' : '0';
    int fd = tiku_posix_open(magnifier_file, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) return 0;
    ssize_t n = tiku_posix_write(fd, &value, 1);
    int rc = tiku_posix_close(fd);
    if (n != 1 || rc < 0) return 0;
    magnifier = enabled;
    return 1;
}

int surface_touch_set_magnifier(int enabled)
{
    return save_magnifier(enabled != 0);
}

enum { MAGNIFY, CALIBRATE };

/** @brief Centre a rectangle of (@p w, @p h) inside @p box. */
static tiku_rect_t center_box(tiku_rect_t box, int w, int h)
{
    return (tiku_rect_t){ box.x + (box.w - w) / 2, box.y + (box.h - h) / 2, w, h };
}

/** @brief Compute the tile row height from the active plain font. */
static int tile_height(void)
{
    return 44 + tiku_font_plain()->height + 10;
}

/** @brief Lay out the Magnifier and Calibrate tiles side by side. */
static void layout(tiku_rect_t r)
{
    int bold = tiku_font_bold()->height;
    int width = r.w - 2 * TOUCH_PAD;
    int left_w = (width - TOUCH_GAP) / 2;
    int right_w = width - TOUCH_GAP - left_w;
    int y = r.y + TOUCH_PAD + bold + 4;
    int h = tile_height();

    tiku_dialog_begin(&dialog, -1, -1);
    tiku_dialog_add(&dialog, MAGNIFY,
                    (tiku_rect_t){ r.x + TOUCH_PAD, y, left_w, h },
                    TIKU_DIALOG_TOGGLE, 1);
    tiku_dialog_add(&dialog, CALIBRATE,
                    (tiku_rect_t){ r.x + TOUCH_PAD + left_w + TOUCH_GAP, y,
                                   right_w, h },
                    TIKU_DIALOG_BUTTON, 1);
    tiku_dialog_end(&dialog);
}

/** @brief Draw a magnifying lens enlarging a control target. */
static void draw_magnifier_glyph(tiku_surface_t *s, tiku_rect_t art)
{
    tiku_rect_t g = center_box(art, 32, 30);
    tiku_rect_t lens = { g.x + 2, g.y + 2, 20, 20 };

    tiku_fill_round(s, lens, 10, TIKU_CORNER_ALL, TIKU_C_BACKDROP);
    tiku_frame_round(s, lens, 10, TIKU_CORNER_ALL, TIKU_C_TEXT);
    tiku_fill_round(s, tiku_inset(lens, 1), 9, TIKU_CORNER_ALL, TIKU_C_BACKDROP);
    tiku_frame_round(s, tiku_inset(lens, 1), 9, TIKU_CORNER_ALL, TIKU_C_TEXT);
    /* Enlarged button inside the lens. */
    tiku_fill(s, (tiku_rect_t){ lens.x + 6, lens.y + 7, 8, 6 }, TIKU_C_TAB);
    tiku_frame(s, (tiku_rect_t){ lens.x + 6, lens.y + 7, 8, 6 }, TIKU_C_SELTEXT);
    /* Diagonal handle extending to the lower right. */
    for (int k = 0; k < 9; k++) {
        tiku_fill(s, (tiku_rect_t){ lens.x + 17 + k, lens.y + 17 + k, 3, 3 },
                  TIKU_C_TEXT);
    }
}

/** @brief Draw a screen showing nine calibration crosshairs. */
static void draw_calibrate_glyph(tiku_surface_t *s, tiku_rect_t art)
{
    tiku_rect_t screen = center_box(art, 46, 30);
    tiku_rect_t in = tiku_inset(screen, 1);

    tiku_fill(s, screen, TIKU_C_BACKDROP);
    tiku_frame(s, screen, TIKU_C_TEXT);
    for (int row = 0; row < 3; row++) {
        int py = in.y + 5 + row * 9;

        for (int col = 0; col < 3; col++) {
            int px = in.x + 7 + col * 15;

            if (row == 1 && col == 1) {
                tiku_hline(s, px - 5, py, 11, TIKU_C_TAB);
                tiku_vline(s, px, py - 5, 11, TIKU_C_TAB);
                tiku_fill(s, (tiku_rect_t){ px - 1, py - 1, 3, 3 },
                          TIKU_C_SELTEXT);
            } else {
                tiku_hline(s, px - 2, py, 5, TIKU_C_SELTEXT);
                tiku_vline(s, px, py - 2, 5, TIKU_C_SELTEXT);
            }
        }
    }
}

/** @brief Paint the Touch Preferences tiles and any save error. */
static void paint(tiku_window_t *w, tiku_surface_t *s, tiku_rect_t r, void *ctx)
{
    const tiku_font_t *bold = tiku_font_bold();
    const tiku_font_t *plain = tiku_font_plain();
    tiku_rect_t c0, c1, art;
    unsigned s0, s1;

    (void)w;
    (void)ctx;
    layout(r);
    tiku_fill(s, r, TIKU_C_PANEL);
    c0 = dialog.control[MAGNIFY].rect;
    c1 = dialog.control[CALIBRATE].rect;
    tiku_text(s, bold, c0.x, c0.y - 4 - bold->height + bold->ascent,
              "Touchscreen", TIKU_C_TEXT);

    s0 = (magnifier ? TIKU_S_ON : 0u) |
         (tiku_dialog_focused(&dialog, MAGNIFY) ? TIKU_S_FOCUS : 0u) |
         (tiku_dialog_pressed(&dialog, MAGNIFY) ? TIKU_S_PRESSED : 0u);
    tiku_ui_tile(s, c0, "Magnifier", s0, &art);
    draw_magnifier_glyph(s, art);

    s1 = (tiku_dialog_focused(&dialog, CALIBRATE) ? TIKU_S_FOCUS : 0u) |
         (tiku_dialog_pressed(&dialog, CALIBRATE) ? TIKU_S_PRESSED : 0u);
    tiku_ui_tile(s, c1, "Calibrate", s1, &art);
    draw_calibrate_glyph(s, art);

    if (save_failed) {
        tiku_text_line_draw(
            s, (tiku_rect_t){ c0.x, c0.y + c0.h + 6, r.w - 2 * TOUCH_PAD,
                              plain->height + 4 },
            0, "Could not save touch settings.", TIKU_C_TEXT);
    }
}

/** @brief Handle pointer and keyboard activation of the touch tiles. */
static int event(tiku_window_t *w, const tiku_event_t *ev, void *ctx)
{
    int *dirty = ctx;

    layout(tiku_window_content(w));
    tiku_dialog_result_t result = tiku_dialog_event(&dialog, ev);
    if (result.activated == MAGNIFY) {
        save_failed = !save_magnifier(!magnifier);
    } else if (result.activated == CALIBRATE) {
        surface_desktop_calibrate_touch();
    }
    if (result.taken && dirty) {
        *dirty = 1;
    }
    return result.taken;
}

/** @brief Clear the cached window handle when closed. */
static void closed(tiku_window_t *w, void *ctx)
{
    (void)w;
    (void)ctx;
    window = NULL;
}

/** @brief Open Touch Preferences or activate its open window. */
tiku_window_t *surface_touch_preferences_open(tiku_workspace_t *workspace,
                                              tiku_rect_t area,
                                              int *dirty, const char *path)
{
    (void)path;
    if (!window) {
        int content_h = TOUCH_PAD + tiku_font_bold()->height + 4 +
                        tile_height() + tiku_font_plain()->height + 16;
        int frame_h = content_h + tiku_window_tab_h() + TIKU_WINDOW_BORDER;
        tiku_rect_t frame = { area.x + (area.w - TOUCH_WIN_W) / 2,
                              area.y + (area.h - frame_h) / 2,
                              TOUCH_WIN_W, frame_h };

        tiku_dialog_init(&dialog);
        save_failed = 0;
        window = tiku_workspace_open(workspace, "Touch Preferences", frame,
                                     paint, dirty, NULL);
        if (!window) return NULL;
        tiku_window_set_handlers(window, event, NULL, closed);
        window->min_width = 245;
        window->min_height = 166;
    }
    tiku_workspace_activate(workspace, window);
    if (dirty) *dirty = 1;
    return window;
}
