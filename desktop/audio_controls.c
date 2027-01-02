/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * audio_controls.c - The controls of a window that plays sound
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "audio_controls.h"
#include "tiku_model.h"
#include "tiku_work.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

#define FIELD 0xFF10161Cu       /* behind the bars, in every theme */
#define BAR_LOW 0xFF2E8B6Fu
#define BAR_HIGH 0xFF7FE0B8u

/*---------------------------------------------------------------------------*/
/* TEXT                                                                      */
/*---------------------------------------------------------------------------*/

void surface_audio_timecode(char *out, size_t max, uint32_t ms)
{
    unsigned long s = ms / 1000u;

    if (s >= 3600u) snprintf(out, max, "%lu:%02lu:%02lu", s / 3600u, s / 60u % 60u, s % 60u);
    else snprintf(out, max, "%lu:%02lu", s / 60u, s % 60u);
}

void surface_audio_kind(char *out, size_t max, const surface_audio_info_t *info)
{
    unsigned long tenths = info->rate / 100u;
    char rate[16];

    if (tenths % 10u) snprintf(rate, sizeof rate, "%lu.%lu", tenths / 10u, tenths % 10u);
    else snprintf(rate, sizeof rate, "%lu", tenths / 10u);
    if (info->kbps)
        snprintf(out, max, "%s, %s kHz, %lu kbit/s", info->format, rate, (unsigned long)info->kbps);
    else
        snprintf(out, max, "%s, %s kHz", info->format, rate);
}

/*---------------------------------------------------------------------------*/
/* DRAWING                                                                   */
/*---------------------------------------------------------------------------*/

/** @brief A triangle @p w wide and @p h high whose point is at @p x + @p w,
 *         or at @p x with @p left. */
static void triangle(tiku_surface_t *s, int x, int y, int w, int h, int left, tiku_rgb_t ink)
{
    for (int row = 0; row < h; row++) {
        int from = row < h / 2 ? row : h - 1 - row, n = (2 * from + 1) * w / h;

        if (n > 0) tiku_hline(s, left ? x + w - n : x, y + row, n, ink);
    }
}

void surface_audio_glyph(tiku_surface_t *s, tiku_rect_t r, int glyph, tiku_rgb_t ink)
{
    int h = r.h / 2, x = r.x + (r.w - h) / 2, y = r.y + (r.h - h) / 2, bar = h / 5 > 2 ? h / 5 : 2;

    switch (glyph) {
    case SURFACE_GLYPH_NONE:
        break;
    case SURFACE_GLYPH_PLAY:
        triangle(s, x + h / 8, y, h, h, 0, ink);
        break;
    case SURFACE_GLYPH_PAUSE:
        tiku_fill(s, (tiku_rect_t){x + h / 8, y, h / 4 + 1, h}, ink);
        tiku_fill(s, (tiku_rect_t){x + h - h / 8 - h / 4 - 1, y, h / 4 + 1, h}, ink);
        break;
    case SURFACE_GLYPH_STOP:
        tiku_fill(s, (tiku_rect_t){x + 1, y + 1, h - 2, h - 2}, ink);
        break;
    case SURFACE_GLYPH_PREVIOUS:
        tiku_fill(s, (tiku_rect_t){x, y, bar, h}, ink);
        triangle(s, x + bar, y, h - bar, h, 1, ink);
        break;
    case SURFACE_GLYPH_NEXT:
        triangle(s, x, y, h - bar, h, 0, ink);
        tiku_fill(s, (tiku_rect_t){x + h - bar, y, bar, h}, ink);
        break;
    case SURFACE_GLYPH_LIST:
        for (int i = 0; i < 3; i++) {
            tiku_fill(s, (tiku_rect_t){x, y + i * (h - 3) / 2, 3, 3}, ink);
            tiku_fill(s, (tiku_rect_t){x + 5, y + i * (h - 3) / 2, h - 5, 3}, ink);
        }
        break;
    case SURFACE_GLYPH_CLOSE:
        tiku_line(s, x + 1, y + 1, x + h - 2, y + h - 2, 2, ink);
        tiku_line(s, x + h - 2, y + 1, x + 1, y + h - 2, 2, ink);
        break;
    case SURFACE_GLYPH_BACK:
        tiku_line(s, x + h * 2 / 3, y + 1, x + h / 4, y + h / 2, 2, ink);
        tiku_line(s, x + h / 4, y + h / 2, x + h * 2 / 3, y + h - 2, 2, ink);
        break;
    default:                    /* a speaker */
        tiku_fill(s, (tiku_rect_t){x, y + h / 4, h / 4, h - 2 * (h / 4)}, ink);
        triangle(s, x, y, h / 2 + 1, h, 1, ink);
        tiku_vline(s, x + h * 5 / 8 + 1, y + h / 3, h - 2 * (h / 3), ink);
        tiku_vline(s, x + h * 7 / 8 + 1, y + h / 6, h - 2 * (h / 6), ink);
        break;
    }
}

void surface_audio_button(tiku_surface_t *s, const tiku_dialog_t *d, int id, int glyph,
                          const char *label, unsigned look)
{
    int main_one = (look & SURFACE_BUTTON_MAIN) != 0;

    for (int i = 0; i < d->count; i++) {
        const tiku_dialog_control_t *c = &d->control[i];
        unsigned flags;
        tiku_rgb_t ink;

        if (c->id != id) continue;
        flags = tiku_ui_dialog_flags(d, id, c->enabled) | (look & SURFACE_BUTTON_HELD ? TIKU_S_PRESSED : 0u);
        ink = !c->enabled ? tiku_dim(TIKU_C_TEXT, TIKU_C_PANEL) : main_one ? TIKU_C_SELTEXT : TIKU_C_TEXT;
        /* The filled one shows a press by its colour. */
        tiku_ui_button(s, c->rect, label, (main_one ? flags & ~TIKU_S_PRESSED : flags) | TIKU_S_ICON);
        if (main_one)
            tiku_fill_round(s, tiku_inset(c->rect, 1), c->rect.h / 2 - 1, TIKU_CORNER_ALL,
                            c->enabled ? tiku_tint(TIKU_C_SELECT, flags & TIKU_S_PRESSED ? 1.3f : 1.0f)
                                       : tiku_tint(TIKU_C_PANEL, 1.1f));
        surface_audio_glyph(s, c->rect, glyph, ink);
    }
}

void surface_audio_bars(tiku_surface_t *s, tiku_rect_t r, const surface_audio_player_t *player)
{
    uint8_t level[SURFACE_AUDIO_BARS] = {0};
    int step = (r.w - 12) / SURFACE_AUDIO_BARS, most = r.h - 16;
    int x = r.x + (r.w - step * SURFACE_AUDIO_BARS) / 2 + 1;

    tiku_fill_round(s, r, 6, TIKU_CORNER_ALL, FIELD);
    if (step < 2 || most < 4) return;
    if (player) surface_audio_player_levels(player, level, SURFACE_AUDIO_BARS);
    for (int i = 0; i < SURFACE_AUDIO_BARS; i++, x += step) {
        int h = 2 + level[i] * (most - 2) / 255, low = h < most * 2 / 3 ? h : most * 2 / 3;

        tiku_fill(s, (tiku_rect_t){x, r.y + r.h - 8 - low, step - 1, low}, tiku_theme_color(BAR_LOW));
        if (h > low)
            tiku_fill(s, (tiku_rect_t){x, r.y + r.h - 8 - h, step - 1, h - low}, tiku_theme_color(BAR_HIGH));
    }
}

void surface_audio_track(tiku_surface_t *s, tiku_rect_t r, const tiku_slider_t *slider, int on)
{
    int radius = r.h / 2 < 8 ? r.h / 2 : 8, side = r.h / 2 - radius, x;
    tiku_rect_t knob = tiku_slider_knob(slider, r), bar = {r.x + side, r.y + r.h / 2 - 3, r.w - 2 * side, 6};

    if (r.w < 2 * r.h) return;
    x = knob.x + knob.w / 2;
    tiku_ui_bar(s, bar, on ? (float)(x - bar.x) / (float)bar.w : 0.0f, tiku_theme_color(0xFFA0A0A0u),
                TIKU_C_SELECT);
    if (on) tiku_fill_circle(s, x, r.y + r.h / 2, radius, TIKU_C_SELECT);
}

int surface_audio_track_event(tiku_slider_t *slider, tiku_rect_t r, const tiku_event_t *ev)
{
    if (ev->type == TIKU_EVENT_DEACTIVATED) tiku_slider_release(slider);
    if (ev->type == TIKU_EVENT_POINTER_DOWN) {
        if (!tiku_rect_contains(r, ev->x, ev->y)) return 0;
        (void)tiku_slider_press(slider, r, ev->x);
        return 1;
    }
    if (!slider->tracking || (ev->type != TIKU_EVENT_POINTER_MOVE && ev->type != TIKU_EVENT_POINTER_UP))
        return 0;
    (void)tiku_slider_drag(slider, r, ev->x);
    if (ev->type == TIKU_EVENT_POINTER_UP) tiku_slider_release(slider);
    return 1;
}

int surface_audio_list_event(tiku_scrollview_t *list, tiku_rect_t well, const tiku_event_t *ev, int *chosen)
{
    int tapped = ev->type == TIKU_EVENT_POINTER_UP ? list->drag_press_row : -1;
    tiku_scrollview_result_t res = tiku_scrollview_event(list, ev, well, 1);
    tiku_rect_t rows, bar;

    tiku_scrollview_layout(list, well, &rows, &bar);
    if (tapped >= 0 && tiku_list_at(&list->list, rows, ev->x, ev->y) != tapped) tapped = -1;
    if (ev->type == TIKU_EVENT_KEY_DOWN && res.activated >= 0) tapped = res.activated;
    *chosen = tapped;
    return res.handled;
}

/*---------------------------------------------------------------------------*/
/* THE FOLDER                                                                */
/*---------------------------------------------------------------------------*/

/** @brief A small file on its way to storage. */
typedef struct {
    char name[32];
    char text[];
} keep_t;

void surface_audio_home(char *out, size_t max, const char *name)
{
    const char *home = getenv("HOME");

    snprintf(out, max, "%s/Music%s%s", home && home[0] ? home : "/home", name[0] ? "/" : "", name);
}

/** @brief Write a file beside the old one, which it replaces when whole. */
static void keep_run(void *ctx)
{
    const keep_t *job = ctx;
    char path[TIKU_PATH_MAX], part[TIKU_PATH_MAX];
    int bad;
    FILE *f;

    surface_audio_home(path, sizeof path, "");
    (void)mkdir(path, 0755);
    surface_audio_home(path, sizeof path, job->name);
    if (snprintf(part, sizeof part, "%s.new", path) >= (int)sizeof part) return;
    if ((f = fopen(part, "w")) == NULL) return;
    bad = fputs(job->text, f) < 0;
    bad |= fclose(f) != 0;
    if (bad || rename(part, path) != 0) (void)remove(part);
}

void surface_audio_keep(const char *name, const char *text)
{
    size_t n = strlen(text) + 1u;
    keep_t *job = malloc(sizeof *job + n);
    tiku_work_job_t work = {keep_run, NULL, free, job, "audio-keep"};

    if (!job) return;
    snprintf(job->name, sizeof job->name, "%s", name);
    memcpy(job->text, text, n);
    if (tiku_work_post(&work) != 0) free(job);
}

size_t surface_audio_kept(const char *name, char *out, size_t max)
{
    char path[TIKU_PATH_MAX];
    size_t n = 0;
    FILE *f;

    surface_audio_home(path, sizeof path, name);
    if ((f = fopen(path, "r")) != NULL) {
        n = fread(out, 1, max - 1u, f);
        (void)fclose(f);
    }
    out[n] = '\0';
    return n;
}
