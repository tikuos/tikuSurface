/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * data_sources.c - Data Sources policy, CRC-protected persistence, pure worker
 *                  JSON parsers, and 4-way kernel publication gating.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "data_sources.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SYNC_CFG_MAGIC   0x53594E43u /* "SYNC" */
#define SYNC_CFG_VERSION 1u
#define SYNC_CFG_WIRE_SZ (4u + 1u + 1u + 2u + 4u + SURFACE_SYNC_LOC_MAX + SURFACE_SYNC_SYM_MAX + 4u)

typedef struct {
    surface_sync_config_t      cfg;
    surface_sync_hooks_t       hooks;
    uint32_t                   config_rev;
    uint32_t                   next_req_id;
    uint8_t                    refresh_pending[SURFACE_SYNC_FEED_COUNT];
    uint32_t                   last_attempt_mono_s[SURFACE_SYNC_FEED_COUNT];
    surface_sync_feed_status_t feed[SURFACE_SYNC_FEED_COUNT];
    uint8_t                    initialized;
} sync_engine_t;

static sync_engine_t eng;

/*---------------------------------------------------------------------------*/
/* HELPERS & CRC32                                                           */
/*---------------------------------------------------------------------------*/

static uint32_t crc32_compute(const uint8_t *data, size_t len)
{
    uint32_t crc = 0xffffffffu;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (unsigned b = 0; b < 8u; b++) {
            uint32_t mask = (uint32_t)-(int32_t)(crc & 1u);
            crc = (crc >> 1) ^ (0xedb88320u & mask);
        }
    }
    return ~crc;
}

static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static uint32_t get_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint32_t get_epoch(void)
{
    return eng.hooks.now_epoch ? eng.hooks.now_epoch() : 0u;
}

static uint32_t get_mono_s(void)
{
    return eng.hooks.now_mono_s ? eng.hooks.now_mono_s() : 0u;
}

static void notify_seq(surface_sync_feed_t feed)
{
    if (eng.hooks.notify_vfs == NULL) {
        return;
    }
    if (feed == SURFACE_SYNC_FEED_WEATHER) {
        eng.hooks.notify_vfs("/surface/sync/weather/seq");
    } else if (feed == SURFACE_SYNC_FEED_STOCKS) {
        eng.hooks.notify_vfs("/surface/sync/stocks/seq");
    }
}

static void set_defaults(surface_sync_config_t *cfg)
{
    memset(cfg, 0, sizeof *cfg);
    cfg->global_mode = SURFACE_SYNC_SRC_MANUAL;
    cfg->feed_mode[SURFACE_SYNC_FEED_WEATHER] = SURFACE_SYNC_MODE_INHERIT;
    cfg->feed_mode[SURFACE_SYNC_FEED_STOCKS] = SURFACE_SYNC_MODE_INHERIT;
    cfg->interval_sec = SURFACE_SYNC_INTERVAL_DEF;
    snprintf(cfg->weather_location, sizeof cfg->weather_location,
             "Singapore,1.3521,103.8198");
    snprintf(cfg->stocks_symbols, sizeof cfg->stocks_symbols,
             "AAPL MSFT NVDA GOOG");
}

static int printable_trimmed(const char *s, size_t len, size_t *out_start,
                             size_t *out_len)
{
    size_t start = 0u, end = len;
    if (s == NULL) return 0;
    while (start < end && (s[start] == ' ' || s[start] == '\t' ||
                           s[start] == '\r' || s[start] == '\n')) {
        start++;
    }
    while (end > start && (s[end - 1u] == ' ' || s[end - 1u] == '\t' ||
                           s[end - 1u] == '\r' || s[end - 1u] == '\n')) {
        end--;
    }
    for (size_t i = start; i < end; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x20u || c >= 0x7fu) {
            return 0;
        }
    }
    *out_start = start;
    *out_len = end - start;
    return 1;
}

static void sync_effective_modes(void)
{
    for (unsigned i = 0; i < SURFACE_SYNC_FEED_COUNT; i++) {
        eng.feed[i].mode = eng.cfg.feed_mode[i];
        eng.feed[i].effective_mode = (eng.cfg.feed_mode[i] == SURFACE_SYNC_MODE_INHERIT)
                                     ? eng.cfg.global_mode
                                     : eng.cfg.feed_mode[i];
    }
}

static void persist_config(void)
{
    uint8_t wire[SYNC_CFG_WIRE_SZ];
    size_t n;

    if (eng.hooks.persist_save == NULL) {
        return;
    }
    n = surface_sync_config_encode(&eng.cfg, wire, sizeof wire);
    if (n > 0u) {
        (void)eng.hooks.persist_save(wire, n);
    }
}

static void bump_config_rev(void)
{
    eng.config_rev++;
    if (eng.config_rev == 0u) {
        eng.config_rev = 1u;
    }
    sync_effective_modes();
    /* Clear pending refresh if feed left Internet mode; invalidate any
     * in-flight ticket naturally via config_rev mismatch too. */
    for (unsigned i = 0; i < SURFACE_SYNC_FEED_COUNT; i++) {
        if (eng.feed[i].effective_mode != SURFACE_SYNC_SRC_INTERNET) {
            eng.refresh_pending[i] = 0u;
            if (eng.feed[i].state == SURFACE_SYNC_ST_FETCHING ||
                eng.feed[i].state == SURFACE_SYNC_ST_PARSING) {
                eng.feed[i].state = SURFACE_SYNC_ST_IDLE;
            }
            eng.feed[i].inflight_req_id = 0u;
        }
    }
    persist_config();
}

/*---------------------------------------------------------------------------*/
/* LIFECYCLE & PERSISTENCE CODEC                                             */
/*---------------------------------------------------------------------------*/

void surface_sync_reset(void)
{
    memset(&eng, 0, sizeof eng);
    set_defaults(&eng.cfg);
    eng.config_rev = 1u;
    eng.next_req_id = 1u;
    sync_effective_modes();
    eng.initialized = 1u;
}

void surface_sync_init(const surface_sync_hooks_t *hooks)
{
    uint8_t wire[SYNC_CFG_WIRE_SZ];
    size_t n = 0u;

    surface_sync_reset();
    if (hooks != NULL) {
        eng.hooks = *hooks;
    }
    if (eng.hooks.persist_load != NULL &&
        eng.hooks.persist_load(wire, sizeof wire, &n) == 0 &&
        n > 0u) {
        surface_sync_config_t loaded;
        if (surface_sync_config_decode(wire, n, &loaded) == SURFACE_SYNC_OK) {
            eng.cfg = loaded;
            sync_effective_modes();
        }
    }
}

size_t surface_sync_config_encode(const surface_sync_config_t *cfg,
                                  uint8_t *out, size_t cap)
{
    size_t p = 0u;
    uint32_t crc;

    if (cfg == NULL || out == NULL || cap < SYNC_CFG_WIRE_SZ) {
        return 0u;
    }
    memset(out, 0, SYNC_CFG_WIRE_SZ);
    put_le32(out + p, SYNC_CFG_MAGIC); p += 4u;
    out[p++] = SYNC_CFG_VERSION;
    out[p++] = cfg->global_mode;
    out[p++] = cfg->feed_mode[SURFACE_SYNC_FEED_WEATHER];
    out[p++] = cfg->feed_mode[SURFACE_SYNC_FEED_STOCKS];
    put_le32(out + p, cfg->interval_sec); p += 4u;
    memcpy(out + p, cfg->weather_location, SURFACE_SYNC_LOC_MAX);
    out[p + SURFACE_SYNC_LOC_MAX - 1u] = '\0';
    p += SURFACE_SYNC_LOC_MAX;
    memcpy(out + p, cfg->stocks_symbols, SURFACE_SYNC_SYM_MAX);
    out[p + SURFACE_SYNC_SYM_MAX - 1u] = '\0';
    p += SURFACE_SYNC_SYM_MAX;
    crc = crc32_compute(out, p);
    put_le32(out + p, crc); p += 4u;
    return p;
}

int surface_sync_config_decode(const uint8_t *in, size_t len,
                               surface_sync_config_t *out)
{
    surface_sync_config_t tmp;
    size_t p = 0u;
    uint32_t magic, stored_crc, calc_crc;

    if (in == NULL || out == NULL || len != SYNC_CFG_WIRE_SZ) {
        return SURFACE_SYNC_EINVAL;
    }
    magic = get_le32(in + p); p += 4u;
    if (magic != SYNC_CFG_MAGIC || in[p] != SYNC_CFG_VERSION) {
        return SURFACE_SYNC_EINVAL;
    }
    p++;
    stored_crc = get_le32(in + len - 4u);
    calc_crc = crc32_compute(in, len - 4u);
    if (stored_crc != calc_crc) {
        return SURFACE_SYNC_EINVAL;
    }
    memset(&tmp, 0, sizeof tmp);
    tmp.global_mode = in[p++];
    tmp.feed_mode[SURFACE_SYNC_FEED_WEATHER] = in[p++];
    tmp.feed_mode[SURFACE_SYNC_FEED_STOCKS] = in[p++];
    tmp.interval_sec = get_le32(in + p); p += 4u;
    memcpy(tmp.weather_location, in + p, SURFACE_SYNC_LOC_MAX);
    tmp.weather_location[SURFACE_SYNC_LOC_MAX - 1u] = '\0';
    p += SURFACE_SYNC_LOC_MAX;
    memcpy(tmp.stocks_symbols, in + p, SURFACE_SYNC_SYM_MAX);
    tmp.stocks_symbols[SURFACE_SYNC_SYM_MAX - 1u] = '\0';

    if (tmp.global_mode < SURFACE_SYNC_SRC_INTERNET ||
        tmp.global_mode > SURFACE_SYNC_SRC_MANUAL) {
        return SURFACE_SYNC_EINVAL;
    }
    for (unsigned i = 0; i < SURFACE_SYNC_FEED_COUNT; i++) {
        if (tmp.feed_mode[i] > SURFACE_SYNC_MODE_MANUAL) {
            return SURFACE_SYNC_EINVAL;
        }
    }
    if (tmp.interval_sec != 0u &&
        (tmp.interval_sec < SURFACE_SYNC_INTERVAL_MIN ||
         tmp.interval_sec > SURFACE_SYNC_INTERVAL_MAX)) {
        return SURFACE_SYNC_EINVAL;
    }
    *out = tmp;
    return SURFACE_SYNC_OK;
}

/*---------------------------------------------------------------------------*/
/* NAME CODECS & CONFIGURATION MUTATORS                                      */
/*---------------------------------------------------------------------------*/

const char *surface_sync_source_name(uint8_t src)
{
    switch (src) {
    case SURFACE_SYNC_SRC_INTERNET: return "internet";
    case SURFACE_SYNC_SRC_AGENT:    return "agent";
    case SURFACE_SYNC_SRC_MANUAL:   return "manual";
    default:                        return "none";
    }
}

const char *surface_sync_feed_mode_name(uint8_t mode)
{
    switch (mode) {
    case SURFACE_SYNC_MODE_INHERIT:  return "inherit";
    case SURFACE_SYNC_MODE_INTERNET: return "internet";
    case SURFACE_SYNC_MODE_AGENT:    return "agent";
    case SURFACE_SYNC_MODE_MANUAL:   return "manual";
    default:                         return "manual";
    }
}

const char *surface_sync_state_name(uint8_t state)
{
    switch (state) {
    case SURFACE_SYNC_ST_FETCHING: return "fetching";
    case SURFACE_SYNC_ST_PARSING:  return "parsing";
    case SURFACE_SYNC_ST_OK:       return "ok";
    case SURFACE_SYNC_ST_ERROR:    return "error";
    default:                       return "idle";
    }
}

int surface_sync_parse_global_mode(const char *s, size_t len, uint8_t *out)
{
    size_t st = 0u, n = 0u;
    if (out == NULL || !printable_trimmed(s, len, &st, &n)) {
        return SURFACE_SYNC_EINVAL;
    }
    s += st;
    if (n == 8u && memcmp(s, "internet", 8u) == 0) {
        *out = SURFACE_SYNC_SRC_INTERNET;
        return SURFACE_SYNC_OK;
    }
    if (n == 5u && memcmp(s, "agent", 5u) == 0) {
        *out = SURFACE_SYNC_SRC_AGENT;
        return SURFACE_SYNC_OK;
    }
    if (n == 6u && memcmp(s, "manual", 6u) == 0) {
        *out = SURFACE_SYNC_SRC_MANUAL;
        return SURFACE_SYNC_OK;
    }
    return SURFACE_SYNC_EINVAL;
}

int surface_sync_parse_feed_mode(const char *s, size_t len, uint8_t *out)
{
    size_t st = 0u, n = 0u;
    if (out == NULL || !printable_trimmed(s, len, &st, &n)) {
        return SURFACE_SYNC_EINVAL;
    }
    if (n == 7u && memcmp(s + st, "inherit", 7u) == 0) {
        *out = SURFACE_SYNC_MODE_INHERIT;
        return SURFACE_SYNC_OK;
    }
    return surface_sync_parse_global_mode(s + st, n, out);
}

void surface_sync_get_config(surface_sync_config_t *out)
{
    if (!eng.initialized) surface_sync_reset();
    if (out != NULL) *out = eng.cfg;
}

uint32_t surface_sync_config_rev(void)
{
    if (!eng.initialized) surface_sync_reset();
    return eng.config_rev;
}

uint8_t surface_sync_effective_mode(surface_sync_feed_t feed)
{
    if (!eng.initialized) surface_sync_reset();
    if ((unsigned)feed >= SURFACE_SYNC_FEED_COUNT) {
        return SURFACE_SYNC_SRC_MANUAL;
    }
    return eng.feed[feed].effective_mode;
}

void surface_sync_get_feed_status(surface_sync_feed_t feed,
                                  surface_sync_feed_status_t *out)
{
    if (!eng.initialized) surface_sync_reset();
    if (out == NULL) return;
    if ((unsigned)feed >= SURFACE_SYNC_FEED_COUNT) {
        memset(out, 0, sizeof *out);
        return;
    }
    *out = eng.feed[feed];
}

uint32_t surface_sync_feed_age_sec(surface_sync_feed_t feed, uint32_t now_mono_s)
{
    if (!eng.initialized) surface_sync_reset();
    if ((unsigned)feed >= SURFACE_SYNC_FEED_COUNT ||
        eng.feed[feed].last_source == SURFACE_SYNC_SRC_NONE) {
        return 0u;
    }
    if (now_mono_s < eng.feed[feed].last_success_mono_s) {
        return 0u;
    }
    return now_mono_s - eng.feed[feed].last_success_mono_s;
}

int surface_sync_set_global_mode(uint8_t mode)
{
    if (!eng.initialized) surface_sync_reset();
    if (mode < SURFACE_SYNC_SRC_INTERNET || mode > SURFACE_SYNC_SRC_MANUAL) {
        return SURFACE_SYNC_EINVAL;
    }
    if (eng.cfg.global_mode != mode) {
        eng.cfg.global_mode = mode;
        bump_config_rev();
    }
    return SURFACE_SYNC_OK;
}

int surface_sync_set_feed_mode(surface_sync_feed_t feed, uint8_t mode)
{
    if (!eng.initialized) surface_sync_reset();
    if ((unsigned)feed >= SURFACE_SYNC_FEED_COUNT ||
        mode > SURFACE_SYNC_MODE_MANUAL) {
        return SURFACE_SYNC_EINVAL;
    }
    if (eng.cfg.feed_mode[feed] != mode) {
        eng.cfg.feed_mode[feed] = mode;
        bump_config_rev();
    }
    return SURFACE_SYNC_OK;
}

int surface_sync_set_interval(uint32_t interval_sec)
{
    if (!eng.initialized) surface_sync_reset();
    if (interval_sec != 0u &&
        (interval_sec < SURFACE_SYNC_INTERVAL_MIN ||
         interval_sec > SURFACE_SYNC_INTERVAL_MAX)) {
        return SURFACE_SYNC_EINVAL;
    }
    if (eng.cfg.interval_sec != interval_sec) {
        eng.cfg.interval_sec = interval_sec;
        bump_config_rev();
    }
    return SURFACE_SYNC_OK;
}

int surface_sync_set_weather_location(const char *loc, size_t len)
{
    size_t st = 0u, n = 0u;
    if (!eng.initialized) surface_sync_reset();
    if (!printable_trimmed(loc, len, &st, &n) || n == 0u ||
        n >= SURFACE_SYNC_LOC_MAX) {
        return SURFACE_SYNC_EINVAL;
    }
    if (strlen(eng.cfg.weather_location) != n ||
        memcmp(eng.cfg.weather_location, loc + st, n) != 0) {
        memcpy(eng.cfg.weather_location, loc + st, n);
        eng.cfg.weather_location[n] = '\0';
        bump_config_rev();
    }
    return SURFACE_SYNC_OK;
}

int surface_sync_set_stocks_symbols(const char *syms, size_t len)
{
    size_t st = 0u, n = 0u;
    char norm[SURFACE_SYNC_SYM_MAX];
    size_t out_n = 0u;

    if (!eng.initialized) surface_sync_reset();
    if (!printable_trimmed(syms, len, &st, &n) || n == 0u ||
        n >= SURFACE_SYNC_SYM_MAX) {
        return SURFACE_SYNC_EINVAL;
    }
    /* Normalize separators and uppercase ticker symbols. */
    for (size_t i = 0; i < n; i++) {
        char ch = syms[st + i];
        if (ch == ',' || ch == ';' || ch == '\t') {
            ch = ' ';
        }
        if (ch == ' ') {
            if (out_n > 0u && norm[out_n - 1u] != ' ') {
                norm[out_n++] = ' ';
            }
            continue;
        }
        if ((ch >= 'a' && ch <= 'z')) {
            ch = (char)(ch - 'a' + 'A');
        }
        if (!((ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
              ch == '.' || ch == '^' || ch == '-' || ch == '=')) {
            return SURFACE_SYNC_EINVAL;
        }
        if (out_n + 1u >= sizeof norm) {
            return SURFACE_SYNC_EINVAL;
        }
        norm[out_n++] = ch;
    }
    while (out_n > 0u && norm[out_n - 1u] == ' ') {
        out_n--;
    }
    if (out_n == 0u) {
        return SURFACE_SYNC_EINVAL;
    }
    norm[out_n] = '\0';
    if (strcmp(eng.cfg.stocks_symbols, norm) != 0) {
        memcpy(eng.cfg.stocks_symbols, norm, out_n + 1u);
        bump_config_rev();
    }
    return SURFACE_SYNC_OK;
}

/*---------------------------------------------------------------------------*/
/* PRODUCER GATING & KERNEL-OWNER PUBLICATION                                */
/*---------------------------------------------------------------------------*/

int surface_sync_allow_producer(surface_sync_feed_t feed,
                                surface_sync_source_t producer)
{
    if (!eng.initialized) surface_sync_reset();
    if ((unsigned)feed >= SURFACE_SYNC_FEED_COUNT) {
        return 0;
    }
    return (producer == (surface_sync_source_t)eng.feed[feed].effective_mode) ? 1 : 0;
}

void surface_sync_note_direct_write(surface_sync_feed_t feed,
                                    surface_sync_source_t producer)
{
    surface_sync_feed_status_t *f;

    if (!eng.initialized) surface_sync_reset();
    if ((unsigned)feed >= SURFACE_SYNC_FEED_COUNT) {
        return;
    }
    if (!surface_sync_allow_producer(feed, producer)) {
        return;
    }
    f = &eng.feed[feed];
    f->last_source = (uint8_t)producer;
    f->last_success_epoch = get_epoch();
    f->last_success_mono_s = get_mono_s();
    f->last_error[0] = '\0';
    f->state = SURFACE_SYNC_ST_OK;
    f->seq++;
    notify_seq(feed);
}

int surface_sync_request_refresh(surface_sync_feed_t feed)
{
    if (!eng.initialized) surface_sync_reset();
    if ((unsigned)feed >= SURFACE_SYNC_FEED_COUNT) {
        return SURFACE_SYNC_EINVAL;
    }
    if (eng.feed[feed].effective_mode != SURFACE_SYNC_SRC_INTERNET) {
        return SURFACE_SYNC_EACCES;
    }
    if (eng.feed[feed].inflight_req_id != 0u) {
        return SURFACE_SYNC_EBUSY;
    }
    eng.refresh_pending[feed] = 1u;
    return SURFACE_SYNC_OK;
}

int surface_sync_refresh_due(surface_sync_feed_t feed, uint32_t now_mono_s)
{
    if (!eng.initialized) surface_sync_reset();
    if ((unsigned)feed >= SURFACE_SYNC_FEED_COUNT) {
        return 0;
    }
    if (eng.feed[feed].effective_mode != SURFACE_SYNC_SRC_INTERNET ||
        eng.feed[feed].inflight_req_id != 0u) {
        return 0;
    }
    if (eng.refresh_pending[feed]) {
        return 1;
    }
    if (eng.cfg.interval_sec == 0u) {
        return 0;
    }
    if (eng.last_attempt_mono_s[feed] == 0u) {
        return 1;
    }
    return (now_mono_s >= eng.last_attempt_mono_s[feed] &&
            (now_mono_s - eng.last_attempt_mono_s[feed]) >= eng.cfg.interval_sec)
           ? 1 : 0;
}

int surface_sync_build_feed_url(surface_sync_feed_t feed,
                                char *host_out, size_t host_cap,
                                char *path_out, size_t path_cap)
{
    if (!eng.initialized) surface_sync_reset();
    if (host_out == NULL || path_out == NULL || host_cap < 16u || path_cap < 32u) {
        return SURFACE_SYNC_EINVAL;
    }
    if (feed == SURFACE_SYNC_FEED_WEATHER) {
        /* Parse optional "City,lat,lon" or fall back to Singapore coordinates. */
        const char *c1 = strchr(eng.cfg.weather_location, ',');
        const char *c2 = c1 ? strchr(c1 + 1, ',') : NULL;
        char lat[16] = "1.3521";
        char lon[16] = "103.8198";
        if (c1 != NULL && c2 != NULL) {
            size_t l1 = (size_t)(c2 - (c1 + 1));
            size_t l2 = strlen(c2 + 1);
            if (l1 > 0u && l1 < sizeof lat && l2 > 0u && l2 < sizeof lon) {
                memcpy(lat, c1 + 1, l1); lat[l1] = '\0';
                memcpy(lon, c2 + 1, l2); lon[l2] = '\0';
            }
        }
        snprintf(host_out, host_cap, "api.open-meteo.com");
        snprintf(path_out, path_cap,
                 "/v1/forecast?latitude=%s&longitude=%s"
                 "&current=temperature_2m,apparent_temperature,"
                 "relative_humidity_2m,wind_speed_10m,weather_code",
                 lat, lon);
        return SURFACE_SYNC_OK;
    }
    if (feed == SURFACE_SYNC_FEED_STOCKS) {
        char syms_csv[SURFACE_SYNC_SYM_MAX];
        size_t n = strlen(eng.cfg.stocks_symbols);
        if (n >= sizeof syms_csv) n = sizeof syms_csv - 1u;
        for (size_t i = 0; i < n; i++) {
            syms_csv[i] = (eng.cfg.stocks_symbols[i] == ' ') ? ',' : eng.cfg.stocks_symbols[i];
        }
        syms_csv[n] = '\0';
        snprintf(host_out, host_cap, "query1.finance.yahoo.com");
        snprintf(path_out, path_cap, "/v7/finance/quote?symbols=%s", syms_csv);
        return SURFACE_SYNC_OK;
    }
    return SURFACE_SYNC_EINVAL;
}

int surface_sync_begin_fetch(surface_sync_feed_t feed,
                             uint32_t link_gen,
                             int rtc_synced,
                             surface_sync_fetch_ticket_t *out_ticket)
{
    surface_sync_feed_status_t *f;
    uint32_t now_mono;

    if (!eng.initialized) surface_sync_reset();
    if ((unsigned)feed >= SURFACE_SYNC_FEED_COUNT || out_ticket == NULL) {
        return SURFACE_SYNC_EINVAL;
    }
    f = &eng.feed[feed];
    if (f->effective_mode != SURFACE_SYNC_SRC_INTERNET) {
        return SURFACE_SYNC_EACCES;
    }
    if (f->inflight_req_id != 0u) {
        return SURFACE_SYNC_EBUSY;
    }
    now_mono = get_mono_s();
    eng.refresh_pending[feed] = 0u;
    eng.last_attempt_mono_s[feed] = now_mono ? now_mono : 1u;

    if (link_gen == 0u) {
        f->state = SURFACE_SYNC_ST_ERROR;
        snprintf(f->last_error, sizeof f->last_error, "network offline");
        return SURFACE_SYNC_OFFLINE;
    }
    if (!rtc_synced || get_epoch() == 0u) {
        f->state = SURFACE_SYNC_ST_ERROR;
        snprintf(f->last_error, sizeof f->last_error, "time not set");
        return SURFACE_SYNC_NO_TIME;
    }

    memset(out_ticket, 0, sizeof *out_ticket);
    if (surface_sync_build_feed_url(feed, out_ticket->host, sizeof out_ticket->host,
                                    out_ticket->path, sizeof out_ticket->path) != SURFACE_SYNC_OK) {
        return SURFACE_SYNC_EINVAL;
    }
    f->inflight_req_id = eng.next_req_id++;
    if (eng.next_req_id == 0u) eng.next_req_id = 1u;
    f->inflight_cfg_rev = eng.config_rev;
    f->inflight_link_gen = link_gen;
    f->state = SURFACE_SYNC_ST_FETCHING;

    out_ticket->req_id = f->inflight_req_id;
    out_ticket->cfg_rev = f->inflight_cfg_rev;
    out_ticket->link_gen = link_gen;
    out_ticket->feed = (uint8_t)feed;
    return SURFACE_SYNC_OK;
}

void surface_sync_mark_parsing(surface_sync_feed_t feed, uint32_t req_id)
{
    if (!eng.initialized || (unsigned)feed >= SURFACE_SYNC_FEED_COUNT) return;
    if (eng.feed[feed].inflight_req_id == req_id && req_id != 0u) {
        eng.feed[feed].state = SURFACE_SYNC_ST_PARSING;
    }
}

static int verify_commit_gate(surface_sync_feed_t feed, uint32_t req_id,
                              uint32_t cfg_rev, uint32_t link_gen,
                              uint32_t current_link_gen)
{
    surface_sync_feed_status_t *f;

    if (!eng.initialized || (unsigned)feed >= SURFACE_SYNC_FEED_COUNT) {
        return 0;
    }
    f = &eng.feed[feed];
    if (f->effective_mode != SURFACE_SYNC_SRC_INTERNET ||
        cfg_rev != eng.config_rev ||
        req_id == 0u || req_id != f->inflight_req_id ||
        link_gen == 0u || link_gen != f->inflight_link_gen ||
        link_gen != current_link_gen) {
        f->stale_discards++;
        return 0;
    }
    return 1;
}

int surface_sync_commit_weather(const surface_weather_snapshot_t *snap,
                                uint32_t req_id, uint32_t cfg_rev,
                                uint32_t link_gen, uint32_t current_link_gen)
{
    surface_sync_feed_status_t *f = &eng.feed[SURFACE_SYNC_FEED_WEATHER];

    if (snap == NULL) {
        return SURFACE_SYNC_EINVAL;
    }
    if (!verify_commit_gate(SURFACE_SYNC_FEED_WEATHER, req_id, cfg_rev,
                            link_gen, current_link_gen)) {
        return SURFACE_SYNC_STALE;
    }
    f->inflight_req_id = 0u;
    if (!snap->valid) {
        f->state = SURFACE_SYNC_ST_ERROR;
        snprintf(f->last_error, sizeof f->last_error, "%s",
                 snap->err[0] ? snap->err : "malformed weather data");
        return SURFACE_SYNC_BAD_DATA;
    }
    if (eng.hooks.apply_weather != NULL && eng.hooks.apply_weather(snap) != 0) {
        f->state = SURFACE_SYNC_ST_ERROR;
        snprintf(f->last_error, sizeof f->last_error, "apply failed");
        return SURFACE_SYNC_BAD_DATA;
    }
    f->last_source = SURFACE_SYNC_SRC_INTERNET;
    f->last_success_epoch = get_epoch();
    f->last_success_mono_s = get_mono_s();
    f->last_error[0] = '\0';
    f->state = SURFACE_SYNC_ST_OK;
    f->seq++;
    notify_seq(SURFACE_SYNC_FEED_WEATHER);
    return SURFACE_SYNC_OK;
}

int surface_sync_commit_stocks(const surface_stocks_snapshot_t *snap,
                               uint32_t req_id, uint32_t cfg_rev,
                               uint32_t link_gen, uint32_t current_link_gen)
{
    surface_sync_feed_status_t *f = &eng.feed[SURFACE_SYNC_FEED_STOCKS];

    if (snap == NULL) {
        return SURFACE_SYNC_EINVAL;
    }
    if (!verify_commit_gate(SURFACE_SYNC_FEED_STOCKS, req_id, cfg_rev,
                            link_gen, current_link_gen)) {
        return SURFACE_SYNC_STALE;
    }
    f->inflight_req_id = 0u;
    if (!snap->valid) {
        f->state = SURFACE_SYNC_ST_ERROR;
        snprintf(f->last_error, sizeof f->last_error, "%s",
                 snap->err[0] ? snap->err : "malformed stocks data");
        return SURFACE_SYNC_BAD_DATA;
    }
    if (eng.hooks.apply_stocks != NULL && eng.hooks.apply_stocks(snap) != 0) {
        f->state = SURFACE_SYNC_ST_ERROR;
        snprintf(f->last_error, sizeof f->last_error, "apply failed");
        return SURFACE_SYNC_BAD_DATA;
    }
    f->last_source = SURFACE_SYNC_SRC_INTERNET;
    f->last_success_epoch = get_epoch();
    f->last_success_mono_s = get_mono_s();
    f->last_error[0] = '\0';
    f->state = SURFACE_SYNC_ST_OK;
    f->seq++;
    notify_seq(SURFACE_SYNC_FEED_STOCKS);
    return SURFACE_SYNC_OK;
}

int surface_sync_fail_fetch(surface_sync_feed_t feed,
                            uint32_t req_id, uint32_t cfg_rev,
                            uint32_t link_gen, uint32_t current_link_gen,
                            const char *err_msg)
{
    surface_sync_feed_status_t *f;

    if (!verify_commit_gate(feed, req_id, cfg_rev, link_gen, current_link_gen)) {
        return SURFACE_SYNC_STALE;
    }
    f = &eng.feed[feed];
    f->inflight_req_id = 0u;
    f->state = SURFACE_SYNC_ST_ERROR;
    snprintf(f->last_error, sizeof f->last_error, "%s",
             (err_msg != NULL && err_msg[0] != '\0') ? err_msg : "fetch failed");
    return SURFACE_SYNC_OK;
}

void surface_sync_cancel_inflight(surface_sync_feed_t feed, const char *reason)
{
    surface_sync_feed_status_t *f;

    if (!eng.initialized || (unsigned)feed >= SURFACE_SYNC_FEED_COUNT) return;
    f = &eng.feed[feed];
    if (f->inflight_req_id != 0u) {
        f->inflight_req_id = 0u;
        f->state = SURFACE_SYNC_ST_IDLE;
        if (reason != NULL && reason[0] != '\0') {
            snprintf(f->last_error, sizeof f->last_error, "%s", reason);
        }
    }
}

/*---------------------------------------------------------------------------*/
/* PURE WORKER JSON PARSERS (BOUNDED, ZERO HEAP, ZERO KERNEL/VFS CALLS)      */
/*---------------------------------------------------------------------------*/

static const char *skip_ws(const char *p, const char *end)
{
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) {
        p++;
    }
    return p;
}

/* Locate `"key" :` inside [start, end) while respecting string literals. */
static const char *json_find_value(const char *start, const char *end,
                                   const char *key)
{
    size_t klen = strlen(key);
    const char *p = start;

    while (p < end) {
        if (*p == '"') {
            const char *ks = p + 1;
            const char *ke = ks;
            while (ke < end && *ke != '"') {
                if (*ke == '\\' && ke + 1 < end) {
                    ke += 2;
                } else {
                    ke++;
                }
            }
            if (ke >= end) return NULL;
            p = ke + 1;
            if ((size_t)(ke - ks) == klen && memcmp(ks, key, klen) == 0) {
                const char *q = skip_ws(p, end);
                if (q < end && *q == ':') {
                    return skip_ws(q + 1, end);
                }
            }
        } else {
            p++;
        }
    }
    return NULL;
}

static int json_validate_braces(const char *buf, size_t len)
{
    int depth_obj = 0, depth_arr = 0;
    int in_str = 0, esc = 0;
    const char *p = skip_ws(buf, buf + len);
    const char *end = buf + len;

    if (p >= end || *p != '{') {
        return 0;
    }
    for (; p < end; p++) {
        char c = *p;
        if (in_str) {
            if (esc) {
                esc = 0;
            } else if (c == '\\') {
                esc = 1;
            } else if (c == '"') {
                in_str = 0;
            }
            continue;
        }
        if (c == '"') in_str = 1;
        else if (c == '{') depth_obj++;
        else if (c == '}') {
            depth_obj--;
            if (depth_obj < 0) return 0;
            if (depth_obj == 0 && depth_arr == 0) {
                const char *tail = skip_ws(p + 1, end);
                return tail == end ? 1 : 0;
            }
        } else if (c == '[') depth_arr++;
        else if (c == ']') {
            depth_arr--;
            if (depth_arr < 0) return 0;
        }
    }
    return 0;
}

static int json_parse_number_int(const char *val, const char *end, int *out)
{
    int neg = 0;
    long whole = 0;
    int frac_round = 0;
    const char *p = val;

    if (p == NULL || p >= end) return 0;
    if (*p == '-') { neg = 1; p++; }
    else if (*p == '+') { p++; }
    if (p >= end || !isdigit((unsigned char)*p)) return 0;
    while (p < end && isdigit((unsigned char)*p)) {
        whole = whole * 10 + (*p - '0');
        if (whole > 100000L) return 0;
        p++;
    }
    if (p < end && *p == '.') {
        p++;
        if (p < end && isdigit((unsigned char)*p)) {
            if (*p >= '5') frac_round = 1;
            while (p < end && isdigit((unsigned char)*p)) p++;
        }
    }
    if (p < end && !(*p == ',' || *p == '}' || *p == ']' ||
                     *p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) {
        return 0;
    }
    whole += frac_round;
    *out = neg ? (int)(-whole) : (int)whole;
    return 1;
}

static int json_parse_string(const char *val, const char *end,
                             char *out, size_t cap)
{
    size_t n = 0u;
    const char *p = val;

    if (p == NULL || p >= end || *p != '"' || out == NULL || cap < 2u) {
        return 0;
    }
    p++;
    while (p < end && *p != '"') {
        unsigned char c = (unsigned char)*p++;
        if (c == '\\') {
            if (p >= end) return 0;
            c = (unsigned char)*p++;
        }
        if (c < 0x20u || c >= 0x7fu) return 0;
        if (n + 1u < cap) {
            out[n++] = (char)c;
        }
    }
    if (p >= end || *p != '"') return 0;
    out[n] = '\0';
    return 1;
}

static const char *wmo_code_to_cond(int code)
{
    if (code == 0) return "clear";
    if (code <= 2) return "partly";
    if (code == 3) return "cloudy";
    if (code == 45 || code == 48) return "fog";
    if ((code >= 51 && code <= 67) || (code >= 80 && code <= 82)) return "rain";
    if ((code >= 71 && code <= 77) || code == 85 || code == 86) return "snow";
    if (code >= 95 && code <= 99) return "storm";
    return "partly";
}

static void canonicalize_condition(const char *raw, char out[20])
{
    char lc[20];
    size_t n = strlen(raw);
    if (n >= sizeof lc) n = sizeof lc - 1u;
    for (size_t i = 0; i < n; i++) {
        lc[i] = (char)tolower((unsigned char)raw[i]);
    }
    lc[n] = '\0';
    if (strstr(lc, "storm") || strstr(lc, "thunder")) snprintf(out, 20u, "storm");
    else if (strstr(lc, "snow") || strstr(lc, "sleet")) snprintf(out, 20u, "snow");
    else if (strstr(lc, "rain") || strstr(lc, "drizzle") || strstr(lc, "shower")) snprintf(out, 20u, "rain");
    else if (strstr(lc, "fog") || strstr(lc, "mist") || strstr(lc, "haze")) snprintf(out, 20u, "fog");
    else if (strstr(lc, "partly")) snprintf(out, 20u, "partly");
    else if (strstr(lc, "cloud") || strstr(lc, "overcast")) snprintf(out, 20u, "cloudy");
    else if (strstr(lc, "clear") || strstr(lc, "sun")) snprintf(out, 20u, "clear");
    else snprintf(out, 20u, "partly");
}

int surface_sync_parse_weather_json(const uint8_t *raw, size_t len,
                                    const char *default_location,
                                    surface_weather_snapshot_t *out)
{
    const char *buf, *end, *v;
    int temp_c = 0, feels_c = 0, high_c = 0, low_c = 0;
    int hum = 50, wind = 0, wmo = -1;
    char cond_raw[24] = "";

    if (out == NULL) return SURFACE_SYNC_EINVAL;
    memset(out, 0, sizeof *out);
    if (raw == NULL || len < 2u || len > SURFACE_SYNC_BODY_MAX) {
        snprintf(out->err, sizeof out->err, "weather payload size invalid");
        return SURFACE_SYNC_BAD_DATA;
    }
    buf = (const char *)raw;
    end = buf + len;
    if (!json_validate_braces(buf, len)) {
        snprintf(out->err, sizeof out->err, "malformed weather json");
        return SURFACE_SYNC_BAD_DATA;
    }

    /* Extract temperature (required): supports compact "temp" or Open-Meteo "temperature_2m". */
    v = json_find_value(buf, end, "temperature_2m");
    if (v == NULL) v = json_find_value(buf, end, "temp");
    if (!json_parse_number_int(v, end, &temp_c) || temp_c < -60 || temp_c > 60) {
        snprintf(out->err, sizeof out->err, "missing or invalid temp");
        return SURFACE_SYNC_BAD_DATA;
    }

    feels_c = temp_c;
    v = json_find_value(buf, end, "apparent_temperature");
    if (v == NULL) v = json_find_value(buf, end, "feels");
    if (v != NULL && (!json_parse_number_int(v, end, &feels_c) ||
                      feels_c < -60 || feels_c > 60)) {
        snprintf(out->err, sizeof out->err, "invalid feels temp");
        return SURFACE_SYNC_BAD_DATA;
    }

    high_c = temp_c + 2;
    if (high_c > 60) high_c = 60;
    v = json_find_value(buf, end, "high");
    if (v != NULL && (!json_parse_number_int(v, end, &high_c) ||
                      high_c < -60 || high_c > 60)) {
        snprintf(out->err, sizeof out->err, "invalid high temp");
        return SURFACE_SYNC_BAD_DATA;
    }

    low_c = temp_c - 2;
    if (low_c < -60) low_c = -60;
    v = json_find_value(buf, end, "low");
    if (v != NULL && (!json_parse_number_int(v, end, &low_c) ||
                      low_c < -60 || low_c > 60)) {
        snprintf(out->err, sizeof out->err, "invalid low temp");
        return SURFACE_SYNC_BAD_DATA;
    }

    v = json_find_value(buf, end, "relative_humidity_2m");
    if (v == NULL) v = json_find_value(buf, end, "humidity");
    if (v != NULL && (!json_parse_number_int(v, end, &hum) || hum < 0 || hum > 100)) {
        snprintf(out->err, sizeof out->err, "invalid humidity");
        return SURFACE_SYNC_BAD_DATA;
    }

    v = json_find_value(buf, end, "wind_speed_10m");
    if (v == NULL) v = json_find_value(buf, end, "wind");
    if (v != NULL && (!json_parse_number_int(v, end, &wind) || wind < 0 || wind > 300)) {
        snprintf(out->err, sizeof out->err, "invalid wind speed");
        return SURFACE_SYNC_BAD_DATA;
    }

    v = json_find_value(buf, end, "condition");
    if (v != NULL && json_parse_string(v, end, cond_raw, sizeof cond_raw) && cond_raw[0]) {
        canonicalize_condition(cond_raw, out->condition);
    } else if ((v = json_find_value(buf, end, "weather_code")) != NULL &&
               json_parse_number_int(v, end, &wmo)) {
        snprintf(out->condition, sizeof out->condition, "%s", wmo_code_to_cond(wmo));
    } else {
        snprintf(out->condition, sizeof out->condition, "partly");
    }

    v = json_find_value(buf, end, "city");
    if (v == NULL || !json_parse_string(v, end, out->city, sizeof out->city) ||
        out->city[0] == '\0') {
        const char *src = (default_location != NULL && default_location[0])
                          ? default_location : "Local";
        const char *comma = strchr(src, ',');
        size_t n = comma ? (size_t)(comma - src) : strlen(src);
        if (n >= sizeof out->city) n = sizeof out->city - 1u;
        memcpy(out->city, src, n);
        out->city[n] = '\0';
    }

    v = json_find_value(buf, end, "updated");
    if (v == NULL || !json_parse_string(v, end, out->updated, sizeof out->updated)) {
        snprintf(out->updated, sizeof out->updated, "live");
    }
    v = json_find_value(buf, end, "forecast");
    if (v != NULL) {
        (void)json_parse_string(v, end, out->forecast, sizeof out->forecast);
    }
    v = json_find_value(buf, end, "hourly");
    if (v != NULL) {
        (void)json_parse_string(v, end, out->hourly, sizeof out->hourly);
    }

    out->temp_c = temp_c;
    out->feels_c = feels_c;
    out->high_c = high_c;
    out->low_c = low_c;
    out->humidity = hum;
    out->wind_kmh = wind;
    out->valid = 1u;
    return SURFACE_SYNC_OK;
}

static int valid_stock_list_str(const char *s, int max_items)
{
    int count = 0;
    const char *p = s;

    if (s == NULL || s[0] == '\0') return 0;
    while (*p) {
        while (*p == ' ') p++;
        if (*p == '\0') break;
        const char *tok = p;
        int colons = 0;
        while (*p && *p != ' ') {
            if (*p == ':') colons++;
            p++;
        }
        if (colons < 2 || colons > 3 || (size_t)(p - tok) < 5u) {
            return 0;
        }
        count++;
        if (count > max_items) return 0;
    }
    return count > 0;
}

int surface_sync_parse_stocks_json(const uint8_t *raw, size_t len,
                                   surface_stocks_snapshot_t *out)
{
    const char *buf, *end, *v;

    if (out == NULL) return SURFACE_SYNC_EINVAL;
    memset(out, 0, sizeof *out);
    if (raw == NULL || len < 2u || len > SURFACE_SYNC_BODY_MAX) {
        snprintf(out->err, sizeof out->err, "stocks payload size invalid");
        return SURFACE_SYNC_BAD_DATA;
    }
    buf = (const char *)raw;
    end = buf + len;
    if (!json_validate_braces(buf, len)) {
        snprintf(out->err, sizeof out->err, "malformed stocks json");
        return SURFACE_SYNC_BAD_DATA;
    }

    v = json_find_value(buf, end, "title");
    if (v == NULL || !json_parse_string(v, end, out->title, sizeof out->title) ||
        out->title[0] == '\0') {
        snprintf(out->title, sizeof out->title, "Markets");
    }
    v = json_find_value(buf, end, "status");
    if (v == NULL || !json_parse_string(v, end, out->status, sizeof out->status) ||
        out->status[0] == '\0') {
        snprintf(out->status, sizeof out->status, "Live");
    }

    v = json_find_value(buf, end, "indices");
    if (v != NULL) {
        if (!json_parse_string(v, end, out->indices, sizeof out->indices) ||
            !valid_stock_list_str(out->indices, 3)) {
            snprintf(out->err, sizeof out->err, "invalid stocks indices");
            return SURFACE_SYNC_BAD_DATA;
        }
    }

    v = json_find_value(buf, end, "watchlist");
    if (v != NULL) {
        if (!json_parse_string(v, end, out->watchlist, sizeof out->watchlist) ||
            !valid_stock_list_str(out->watchlist, 8)) {
            snprintf(out->err, sizeof out->err, "invalid stocks watchlist");
            return SURFACE_SYNC_BAD_DATA;
        }
    }

    if (out->indices[0] == '\0' && out->watchlist[0] == '\0') {
        snprintf(out->err, sizeof out->err, "empty stocks snapshot");
        return SURFACE_SYNC_BAD_DATA;
    }

    out->valid = 1u;
    return SURFACE_SYNC_OK;
}
