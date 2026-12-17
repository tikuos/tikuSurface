/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * smarthome.c - standalone loadable Smart Home desktop widget (.tsp).
 * SPDX-License-Identifier: Apache-2.0
 */
#include "widget_sdk_util.h"

#define HOME_W          284
#define HOME_H          276
#define HOME_DEVS       4
#define HOME_STORE_PATH "/data/ts/smarthome"
#define HOME_POLL_US    500000

typedef struct {
    char name[16];
    int  on;
    int  level;
} home_dev_t;

typedef struct {
    wsdk_win_t win;
    char       room[24];
    int        temp_c;
    int        hum;
    int        co2;
    home_dev_t devs[HOME_DEVS];
    uint32_t   cfg_stamp;
    int64_t    last_poll_us;
} home_app_t;

static void home_seed_default(home_app_t *st)
{
    static const home_dev_t defaults[HOME_DEVS] = {
        { "Desk Lamp", 1, 80 },
        { "Ceiling",   0,  0 },
        { "Air Con",   1, 65 },
        { "Desk Fan",  0,  0 }
    };
    snprintf(st->room, sizeof st->room, "Studio");
    st->temp_c = 23;
    st->hum = 48;
    st->co2 = 510;
    memcpy(st->devs, defaults, sizeof defaults);
}

static int home_parse_dev(const char *s, size_t n, home_dev_t *out)
{
    const char *c1 = memchr(s, ':', n);
    const char *end = s + n;
    const char *c2;
    size_t nlen;
    int on, lvl = 0;

    if (!c1) return 0;
    nlen = (size_t)(c1 - s);
    if (nlen == 0u || nlen >= sizeof out->name) return 0;
    c2 = memchr(c1 + 1, ':', (size_t)(end - (c1 + 1)));
    if (!c2 || c2 != c1 + 2 || (c1[1] != '0' && c1[1] != '1') || c2 + 1 >= end) {
        return 0;
    }
    on = c1[1] - '0';
    for (const char *p = c2 + 1; p < end; p++) {
        if (!isdigit((unsigned char)*p)) return 0;
        lvl = lvl * 10 + (*p - '0');
        if (lvl > 100) return 0;
    }
    if (out) {
        memcpy(out->name, s, nlen);
        out->name[nlen] = '\0';
        for (size_t i = 0u; i < nlen; i++) {
            if (out->name[i] == '_') out->name[i] = ' ';
        }
        out->on = on;
        out->level = lvl;
    }
    return 1;
}

static void home_save(home_app_t *st)
{
    char buf[320];
    size_t pos = (size_t)snprintf(buf, sizeof buf, "room=%s\ndevices=", st->room);

    for (int i = 0; i < HOME_DEVS && pos + 24u < sizeof buf; i++) {
        char nbuf[16];
        snprintf(nbuf, sizeof nbuf, "%s", st->devs[i].name);
        for (char *q = nbuf; *q; q++) {
            if (*q == ' ') *q = '_';
        }
        pos += (size_t)snprintf(buf + pos, sizeof buf - pos, "%s%s:%d:%d",
                                i ? " " : "", nbuf, st->devs[i].on,
                                st->devs[i].level);
    }
    if (pos + 2u < sizeof buf) {
        buf[pos++] = '\n';
        buf[pos] = '\0';
    }
    (void)wsdk_write_file(HOME_STORE_PATH, buf, pos);
    st->cfg_stamp = wsdk_file_stamp(HOME_STORE_PATH);
}

static int home_load(home_app_t *st)
{
    char val[224];
    int changed = 0;

    st->cfg_stamp = wsdk_file_stamp(HOME_STORE_PATH);
    if (wsdk_kv_read(HOME_STORE_PATH, "room", val, sizeof val) && val[0]) {
        if (strcmp(st->room, val) != 0) {
            wsdk_copy(st->room, sizeof st->room, val);
            changed = 1;
        }
    }
    if (wsdk_kv_read(HOME_STORE_PATH, "devices", val, sizeof val) && val[0]) {
        home_dev_t parsed[HOME_DEVS];
        int count = 0;
        const char *p = val;
        memcpy(parsed, st->devs, sizeof parsed);
        while (*p && count < HOME_DEVS) {
            while (*p == ' ') p++;
            if (!*p) break;
            const char *tok = p;
            while (*p && *p != ' ') p++;
            if (!home_parse_dev(tok, (size_t)(p - tok), &parsed[count])) {
                count = 0;
                break;
            }
            count++;
        }
        if (count > 0) {
            memcpy(st->devs, parsed, sizeof st->devs);
            changed = 1;
        }
    }
    return changed;
}

static tiku_rect_t home_tile_rect(tiku_rect_t r, int idx)
{
    int pad = 10, gap = 8;
    int tw = (r.w - 2 * pad - gap) / 2;
    int col = idx & 1;
    int row = idx >> 1;

    return (tiku_rect_t){ r.x + pad + col * (tw + gap),
                          r.y + 78 + row * (74 + gap), tw, 74 };
}

static void home_footer_rects(tiku_rect_t r, tiku_rect_t *b_on,
                              tiku_rect_t *b_off)
{
    int pad = 10, gap = 8;
    int bw = (r.w - 2 * pad - gap) / 2;
    int y = r.y + r.h - 34;

    *b_on = (tiku_rect_t){ r.x + pad, y, bw, 26 };
    *b_off = (tiku_rect_t){ r.x + pad + bw + gap, y, bw, 26 };
}

static void home_paint(void *ctx, uint32_t id, tiku_surface_t *s)
{
    home_app_t *st = ctx;
    const tiku_font_t *sf = wsdk_small_font();
    const tiku_font_t *bf = tiku_font_bold();
    tiku_rect_t r = { 0, 0, s->w, s->h };
    tiku_rgb_t quiet = tiku_dim(TIKU_C_TEXT, TIKU_C_PANEL);
    tiku_rgb_t card = wsdk_card_bg();
    tiku_rgb_t bd = wsdk_border();
    tiku_rgb_t on_c = TIKU_RGB(0xe6, 0x9d, 0x24);
    tiku_rgb_t ok_c = TIKU_RGB(0x2f, 0xa8, 0x6b);
    tiku_rgb_t track = wsdk_is_dark()
                           ? tiku_tint(TIKU_C_PANEL, 1.32f)
                           : tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_2);
    tiku_rect_t clim = { r.x + 10, r.y + 32, r.w - 20, 38 };
    tiku_rect_t b_on, b_off;
    int active = 0;
    char hdr[20], tstr[16], hstr[16], cstr[20];
    tiku_rgb_t co2_c = st->co2 > 1200 ? TIKU_C_DANGER
                     : st->co2 > 800  ? on_c : ok_c;

    (void)id;
    for (int i = 0; i < HOME_DEVS; i++) {
        if (st->devs[i].on) active++;
    }
    wsdk_paint_bg(s, r);
    wsdk_text(s, bf, r.x + 12, r.y + 10, st->room, TIKU_C_TEXT);
    snprintf(hdr, sizeof hdr, "%d/%d active", active, HOME_DEVS);
    wsdk_text_right(s, sf,
                    (tiku_rect_t){ r.x + 110, r.y + 11, r.w - 122, sf->height },
                    hdr, active > 0 ? wsdk_color(on_c) : quiet);

    tiku_fill_round(s, clim, 6, TIKU_CORNER_ALL, card);
    tiku_frame_round(s, clim, 6, TIKU_CORNER_ALL, bd);
    int cw = clim.w / 3;
    snprintf(tstr, sizeof tstr, "%d\xC2\xB0""C", st->temp_c);
    snprintf(hstr, sizeof hstr, "%d%% RH", st->hum);
    snprintf(cstr, sizeof cstr, "%d ppm", st->co2);
    tiku_text_centered(s, bf, (tiku_rect_t){ clim.x, clim.y + 4, cw, 16 },
                       tstr, TIKU_C_TEXT);
    tiku_text_centered(s, sf, (tiku_rect_t){ clim.x, clim.y + 20, cw, 14 },
                       "Temp", quiet);
    tiku_text_centered(s, bf, (tiku_rect_t){ clim.x + cw, clim.y + 4, cw, 16 },
                       hstr, TIKU_C_TEXT);
    tiku_text_centered(s, sf, (tiku_rect_t){ clim.x + cw, clim.y + 20, cw, 14 },
                       "Humid", quiet);
    tiku_text_centered(s, bf,
                       (tiku_rect_t){ clim.x + 2 * cw, clim.y + 4, cw, 16 },
                       cstr, wsdk_color(co2_c));
    tiku_text_centered(s, sf,
                       (tiku_rect_t){ clim.x + 2 * cw, clim.y + 20, cw, 14 },
                       "CO2", quiet);

    for (int i = 0; i < HOME_DEVS; i++) {
        tiku_rect_t tile = home_tile_rect(r, i);
        home_dev_t *d = &st->devs[i];
        tiku_rgb_t tbg = d->on
                             ? (wsdk_is_dark()
                                    ? wsdk_color(TIKU_RGB(0x2c, 0x34, 0x26))
                                    : wsdk_color(TIKU_RGB(0xf7, 0xf1, 0xe1)))
                             : card;
        tiku_rgb_t tbd = d->on ? wsdk_color(on_c) : bd;
        char lvl_s[16];

        tiku_fill_round(s, tile, 7, TIKU_CORNER_ALL, tbg);
        tiku_frame_round(s, tile, 7, TIKU_CORNER_ALL, tbd);
        tiku_fill_circle(s, tile.x + 14, tile.y + 15, 5,
                         d->on ? wsdk_color(on_c) : track);
        wsdk_text_right(s, sf,
                        (tiku_rect_t){ tile.x + 40, tile.y + 9,
                                       tile.w - 48, sf->height },
                        d->on ? "ON" : "OFF",
                        d->on ? wsdk_color(on_c) : quiet);
        wsdk_text(s, bf, tile.x + 10, tile.y + 28, d->name, TIKU_C_TEXT);
        if (d->on && d->level > 0) {
            snprintf(lvl_s, sizeof lvl_s, "%d%%", d->level);
            wsdk_text(s, sf, tile.x + 10, tile.y + 46, lvl_s, quiet);
        } else {
            wsdk_text(s, sf, tile.x + 10, tile.y + 46,
                      d->on ? "Active" : "Standby", quiet);
        }
        wsdk_bar(s, (tiku_rect_t){ tile.x + 10, tile.y + tile.h - 10,
                                   tile.w - 20, 4 },
                 d->on ? (d->level > 0 ? (float)d->level / 100.0f : 1.0f) : 0.0f,
                 track, on_c);
    }

    home_footer_rects(r, &b_on, &b_off);
    wsdk_button(s, b_on, "All On", 0);
    wsdk_button(s, b_off, "All Off", active > 0);
}

static int home_event(void *state, const tiku_event_t *ev)
{
    home_app_t *st = state;
    tiku_rect_t r = { 0, 0, st->win.w, st->win.h };
    tiku_rect_t b_on, b_off;

    if (wsdk_common_event(&st->win, ev)) return 1;
    if (ev->type != TIKU_EVENT_POINTER_DOWN || ev->button != 1u) return 0;

    for (int i = 0; i < HOME_DEVS; i++) {
        tiku_rect_t tile = home_tile_rect(r, i);
        if (wsdk_pt_in(tile, ev->x, ev->y)) {
            st->devs[i].on = !st->devs[i].on;
            if (st->devs[i].on && st->devs[i].level == 0) {
                st->devs[i].level = 75;
            }
            home_save(st);
            wsdk_redraw(&st->win);
            return 0;
        }
    }
    home_footer_rects(r, &b_on, &b_off);
    if (wsdk_pt_in(b_on, ev->x, ev->y)) {
        for (int i = 0; i < HOME_DEVS; i++) {
            st->devs[i].on = 1;
            if (st->devs[i].level == 0) st->devs[i].level = 75;
        }
        home_save(st);
        wsdk_redraw(&st->win);
    } else if (wsdk_pt_in(b_off, ev->x, ev->y)) {
        for (int i = 0; i < HOME_DEVS; i++) st->devs[i].on = 0;
        home_save(st);
        wsdk_redraw(&st->win);
    }
    return 0;
}

static void home_tick(void *state, int64_t now_us)
{
    home_app_t *st = state;
    if (now_us - st->last_poll_us < HOME_POLL_US && now_us >= st->last_poll_us) {
        return;
    }
    st->last_poll_us = now_us;
    uint32_t stamp = wsdk_file_stamp(HOME_STORE_PATH);
    if (stamp != st->cfg_stamp) {
        if (home_load(st)) wsdk_redraw(&st->win);
    }
}

static void home_stop(void *state)
{
    home_app_t *st = state;
    if (!st) return;
    wsdk_close(&st->win);
    free(st);
}

static int home_start(void **state, const tiku_app_services_t *services)
{
    home_app_t *st = calloc(1u, sizeof *st);
    if (!st) return -1;
    home_seed_default(st);
    (void)home_load(st);
    if (wsdk_open(&st->win, services, "Smart Home", HOME_W, HOME_H, 0,
                  home_paint, st) != 0) {
        home_stop(st);
        return -1;
    }
    *state = st;
    return 0;
}

static const tiku_app_descriptor_t smarthome_desc = {
    .id    = "org.tikuos.widget.smarthome",
    .name  = "Smart Home",
    .start = home_start,
    .stop  = home_stop,
    .event = home_event,
    .tick  = home_tick
};

WSDK_EXPORT_APP(widget_smarthome_app, smarthome_desc);
