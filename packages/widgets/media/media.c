/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * media.c - standalone loadable Now Playing desktop widget (.tsp).
 * SPDX-License-Identifier: Apache-2.0
 */
#include "widget_sdk_util.h"

#define MEDIA_W          284
#define MEDIA_H          208
#define MEDIA_TRACKS     4
#define MEDIA_STORE_PATH "/data/ts/media"

typedef struct {
    const char *title;
    const char *artist;
    int         dur_sec;
} media_track_t;

static const media_track_t media_tracks[MEDIA_TRACKS] = {
    { "Midnight Groove", "Tiku Radio - Lo-Fi",  238 },
    { "Neon Horizon",    "Synthwave FM",        196 },
    { "Rain on Glass",   "Ambient Study",       274 },
    { "Dawn Pulse",      "Focus Beats",         212 }
};

typedef struct {
    wsdk_win_t win;
    int        track;
    int        state;    /* 0=stopped, 1=playing, 2=paused */
    int        pos_sec;
    int        volume;
    unsigned   eq_phase;
    int64_t    last_us;
    int64_t    acc_us;
} media_app_t;

static void media_save(const media_app_t *st)
{
    char buf[64];
    int n = snprintf(buf, sizeof buf, "track=%d\nvolume=%d\n",
                     st->track, st->volume);
    if (n > 0 && (size_t)n < sizeof buf) {
        (void)wsdk_write_file(MEDIA_STORE_PATH, buf, (size_t)n);
    }
}

static void media_load(media_app_t *st)
{
    char val[32];
    if (wsdk_kv_read(MEDIA_STORE_PATH, "track", val, sizeof val) && val[0]) {
        int t = atoi(val);
        if (t >= 0 && t < MEDIA_TRACKS) st->track = t;
    }
    if (wsdk_kv_read(MEDIA_STORE_PATH, "volume", val, sizeof val) && val[0]) {
        int v = atoi(val);
        if (v >= 0 && v <= 100) st->volume = v;
    }
}

static void media_layout(tiku_rect_t r, tiku_rect_t *prog_bar,
                         tiku_rect_t *b_prev, tiku_rect_t *b_play,
                         tiku_rect_t *b_next, tiku_rect_t *vol_bar)
{
    int pad = 10, gap = 6;
    int bw_side = 64;
    int bw_mid = r.w - 2 * pad - 2 * bw_side - 2 * gap;

    *prog_bar = (tiku_rect_t){ r.x + pad, r.y + 94, r.w - 2 * pad, 14 };
    *b_prev = (tiku_rect_t){ r.x + pad, r.y + 124, bw_side, 34 };
    *b_play = (tiku_rect_t){ b_prev->x + bw_side + gap, r.y + 124, bw_mid, 34 };
    *b_next = (tiku_rect_t){ b_play->x + bw_mid + gap, r.y + 124, bw_side, 34 };
    *vol_bar = (tiku_rect_t){ r.x + 48, r.y + 170, r.w - 102, 18 };
}

static void media_draw_art(const media_app_t *st, tiku_surface_t *s,
                           tiku_rect_t box)
{
    tiku_rgb_t bg = wsdk_color(TIKU_RGB(0x22, 0x2c, 0x42));
    tiku_rgb_t disc = wsdk_color(TIKU_RGB(0x12, 0x16, 0x1f));
    tiku_rgb_t acc = wsdk_color(TIKU_RGB(0x3a, 0x8e, 0xe8));
    tiku_rgb_t ring = wsdk_color(TIKU_RGB(0x38, 0x42, 0x56));
    int cx = box.x + box.w / 2;
    int cy = box.y + box.h / 2;
    static const int eq_h[4][4] = {
        { 6, 12, 9, 14 }, { 11, 7, 14, 8 },
        { 8, 14, 6, 11 }, { 13, 9, 12, 6 }
    };
    const int *bars = eq_h[st->eq_phase & 3u];

    tiku_fill_round(s, box, 7, TIKU_CORNER_ALL, bg);
    tiku_fill_circle(s, cx, cy, 21, disc);
    wsdk_ring_arc(s, cx, cy, 17, 15, 1.0f, ring, ring);
    tiku_fill_circle(s, cx, cy, 8, acc);
    tiku_fill_circle(s, cx, cy, 2, TIKU_RGB(0xf0, 0xf2, 0xf5));

    for (int i = 0; i < 4; i++) {
        int bh = (st->state == 1) ? bars[i] : 3;
        tiku_fill(s, (tiku_rect_t){ box.x + box.w - 19 + i * 4,
                                    box.y + box.h - 4 - bh, 3, bh },
                  wsdk_color(TIKU_RGB(0x52, 0xd1, 0x8c)));
    }
}

static void media_paint(void *ctx, uint32_t id, tiku_surface_t *s)
{
    media_app_t *st = ctx;
    const media_track_t *trk = &media_tracks[st->track];
    const tiku_font_t *sf = wsdk_small_font();
    const tiku_font_t *bf = tiku_font_bold();
    tiku_rect_t r = { 0, 0, s->w, s->h };
    tiku_rgb_t quiet = tiku_dim(TIKU_C_TEXT, TIKU_C_PANEL);
    tiku_rgb_t card = wsdk_card_bg();
    tiku_rgb_t bd = wsdk_border();
    tiku_rgb_t acc = TIKU_RGB(0x3a, 0x8e, 0xe8);
    tiku_rgb_t track = wsdk_is_dark()
                           ? tiku_tint(TIKU_C_PANEL, 1.32f)
                           : tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_2);
    tiku_rect_t hero = { r.x + 10, r.y + 10, r.w - 20, 74 };
    tiku_rect_t art = { hero.x + 9, hero.y + 9, 56, 56 };
    tiku_rect_t prog_bar, b_prev, b_play, b_next, vol_bar;
    tiku_rect_t saved = s->clip;
    char pstr[16], dstr[16], vstr[12];
    float pfrac = trk->dur_sec > 0
                      ? (float)st->pos_sec / (float)trk->dur_sec
                      : 0.0f;

    (void)id;
    wsdk_paint_bg(s, r);
    media_layout(r, &prog_bar, &b_prev, &b_play, &b_next, &vol_bar);

    tiku_fill_round(s, hero, 8, TIKU_CORNER_ALL, card);
    tiku_frame_round(s, hero, 8, TIKU_CORNER_ALL, bd);
    media_draw_art(st, s, art);

    tiku_clip_set(s, wsdk_clip_intersect(saved,
        (tiku_rect_t){ art.x + art.w + 10, hero.y + 8,
                       hero.w - art.w - 26, hero.h - 14 }));
    wsdk_text(s, bf, art.x + art.w + 10, hero.y + 12, trk->title, TIKU_C_TEXT);
    wsdk_text(s, sf, art.x + art.w + 10, hero.y + 32, trk->artist, quiet);
    wsdk_text(s, sf, art.x + art.w + 10, hero.y + 50,
              st->state == 1 ? "Playing"
            : st->state == 2 ? "Paused" : "Stopped",
              st->state == 1 ? wsdk_color(acc) : quiet);
    tiku_clip_set(s, saved);

    wsdk_bar(s, (tiku_rect_t){ prog_bar.x, prog_bar.y + 4, prog_bar.w, 6 },
             pfrac, track, acc);
    snprintf(pstr, sizeof pstr, "%d:%02d", st->pos_sec / 60, st->pos_sec % 60);
    snprintf(dstr, sizeof dstr, "%d:%02d", trk->dur_sec / 60, trk->dur_sec % 60);
    wsdk_text(s, sf, prog_bar.x, prog_bar.y + 13, pstr, quiet);
    wsdk_text_right(s, sf,
                    (tiku_rect_t){ prog_bar.x + prog_bar.w / 2, prog_bar.y + 13,
                                   prog_bar.w / 2, sf->height },
                    dstr, quiet);

    wsdk_button(s, b_prev, "<<", 0);
    wsdk_button(s, b_play, st->state == 1 ? "Pause" : "Play", 1);
    wsdk_button(s, b_next, ">>", 0);

    wsdk_text(s, sf, r.x + 12, vol_bar.y + 3, "Vol", quiet);
    wsdk_bar(s, (tiku_rect_t){ vol_bar.x, vol_bar.y + 6, vol_bar.w, 6 },
             (float)st->volume / 100.0f, track, TIKU_RGB(0x2f, 0xa8, 0x6b));
    snprintf(vstr, sizeof vstr, "%d%%", st->volume);
    wsdk_text_right(s, sf,
                    (tiku_rect_t){ vol_bar.x + vol_bar.w + 4, vol_bar.y + 3,
                                   38, sf->height },
                    vstr, TIKU_C_TEXT);
}

static int media_event(void *state, const tiku_event_t *ev)
{
    media_app_t *st = state;
    tiku_rect_t r = { 0, 0, st->win.w, st->win.h };
    tiku_rect_t prog_bar, b_prev, b_play, b_next, vol_bar;
    int dur = media_tracks[st->track].dur_sec;

    if (wsdk_common_event(&st->win, ev)) return 1;
    if (ev->type != TIKU_EVENT_POINTER_DOWN || ev->button != 1u) return 0;
    media_layout(r, &prog_bar, &b_prev, &b_play, &b_next, &vol_bar);

    if (wsdk_pt_in(b_play, ev->x, ev->y)) {
        st->state = (st->state == 1) ? 2 : 1;
        st->last_us = -1;
        wsdk_redraw(&st->win);
    } else if (wsdk_pt_in(b_prev, ev->x, ev->y)) {
        st->track = (st->track + MEDIA_TRACKS - 1) % MEDIA_TRACKS;
        st->pos_sec = 0;
        st->last_us = -1;
        media_save(st);
        wsdk_redraw(&st->win);
    } else if (wsdk_pt_in(b_next, ev->x, ev->y)) {
        st->track = (st->track + 1) % MEDIA_TRACKS;
        st->pos_sec = 0;
        st->last_us = -1;
        media_save(st);
        wsdk_redraw(&st->win);
    } else if (wsdk_pt_in(vol_bar, ev->x, ev->y)) {
        int v = ((ev->x - vol_bar.x) * 100) / (vol_bar.w > 1 ? vol_bar.w : 1);
        if (v < 0) v = 0;
        if (v > 100) v = 100;
        st->volume = v;
        media_save(st);
        wsdk_redraw(&st->win);
    } else if (wsdk_pt_in(prog_bar, ev->x, ev->y) && dur > 0) {
        int p = ((ev->x - prog_bar.x) * dur) / (prog_bar.w > 1 ? prog_bar.w : 1);
        if (p < 0) p = 0;
        if (p > dur) p = dur;
        st->pos_sec = p;
        wsdk_redraw(&st->win);
    }
    return 0;
}

static void media_tick(void *state, int64_t now_us)
{
    media_app_t *st = state;
    int dur = media_tracks[st->track].dur_sec;

    if (st->state != 1) {
        st->last_us = -1;
        return;
    }
    if (st->last_us < 0 || now_us < st->last_us) {
        st->last_us = now_us;
        return;
    }
    st->acc_us += now_us - st->last_us;
    st->last_us = now_us;
    if (st->acc_us < 1000000) return;

    int sec = 0;
    while (st->acc_us >= 1000000 && sec < 3600) {
        st->acc_us -= 1000000;
        sec++;
    }
    if (st->acc_us >= 1000000) st->acc_us = 0;
    st->eq_phase++;
    if (dur > 0) {
        st->pos_sec += sec;
        if (st->pos_sec >= dur) {
            st->track = (st->track + 1) % MEDIA_TRACKS;
            st->pos_sec = 0;
        }
    }
    wsdk_redraw(&st->win);
}

static void media_stop(void *state)
{
    media_app_t *st = state;
    if (!st) return;
    wsdk_close(&st->win);
    free(st);
}

static int media_start(void **state, const tiku_app_services_t *services)
{
    media_app_t *st = calloc(1u, sizeof *st);
    if (!st) return -1;
    st->state = 1;
    st->pos_sec = 102;
    st->volume = 72;
    st->last_us = -1;
    media_load(st);
    if (wsdk_open(&st->win, services, "Now Playing", MEDIA_W, MEDIA_H, 0,
                  media_paint, st) != 0) {
        media_stop(st);
        return -1;
    }
    *state = st;
    return 0;
}

static const tiku_app_descriptor_t media_desc = {
    .id    = "org.tikuos.widget.media",
    .name  = "Now Playing",
    .start = media_start,
    .stop  = media_stop,
    .event = media_event,
    .tick  = media_tick
};

WSDK_EXPORT_APP(widget_media_app, media_desc);
