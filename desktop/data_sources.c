/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * data_sources.c - Weather and stock data sources
 *
 * Checks saved settings by CRC, parses JSON on workers and publishes updates
 * from the selected producer.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "data_sources.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

#define SYNC_CFG_MAGIC      0x53594E43u /* "SYNC" */
#define SYNC_CFG_VERSION_V1 1u
#define SYNC_CFG_VERSION    2u
#define SYNC_CFG_WIRE_V1_SZ (4u + 1u + 1u + 2u + 4u + SURFACE_SYNC_LOC_MAX + SURFACE_SYNC_SYM_MAX + 4u)
#define SYNC_CFG_WIRE_SZ    (4u + 1u + 1u + 3u + 4u + SURFACE_SYNC_LOC_MAX + SURFACE_SYNC_SYM_MAX + SURFACE_SYNC_POSTAL_MAX + 4u)

/*---------------------------------------------------------------------------*/
/* PRIVATE TYPES                                                             */
/*---------------------------------------------------------------------------*/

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

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

static sync_engine_t eng;

/*---------------------------------------------------------------------------*/
/* HELPERS AND CRC32                                                         */
/*---------------------------------------------------------------------------*/

static int sync_valid_postal(const char *raw, size_t len, char norm_out[8])
{
#if !SURFACE_EXTERNAL_WIDGETS
    return surface_dengue_valid_postal(raw, len, norm_out);
#else
    size_t s = 0u, e = len;
    if (raw == NULL) return 0;
    while (s < e && (raw[s] == ' ' || raw[s] == '\t' || raw[s] == '\r' || raw[s] == '\n')) s++;
    while (e > s && (raw[e - 1u] == ' ' || raw[e - 1u] == '\t' || raw[e - 1u] == '\r' || raw[e - 1u] == '\n')) e--;
    if (e - s != 6u) return 0;
    for (size_t i = 0u; i < 6u; i++) {
        if (raw[s + i] < '0' || raw[s + i] > '9') return 0;
    }
    if (norm_out != NULL) {
        memcpy(norm_out, raw + s, 6u);
        norm_out[6] = '\0';
    }
    return 1;
#endif
}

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
    } else if (feed == SURFACE_SYNC_FEED_DENGUE) {
        eng.hooks.notify_vfs("/surface/sync/dengue/seq");
    }
}

static void set_defaults(surface_sync_config_t *cfg)
{
    memset(cfg, 0, sizeof *cfg);
    cfg->global_mode = SURFACE_SYNC_SRC_MANUAL;
    cfg->feed_mode[SURFACE_SYNC_FEED_WEATHER] = SURFACE_SYNC_MODE_INHERIT;
    cfg->feed_mode[SURFACE_SYNC_FEED_STOCKS] = SURFACE_SYNC_MODE_INHERIT;
    cfg->feed_mode[SURFACE_SYNC_FEED_DENGUE] = SURFACE_SYNC_MODE_INHERIT;
    cfg->interval_sec = SURFACE_SYNC_INTERVAL_DEF;
    snprintf(cfg->weather_location, sizeof cfg->weather_location,
             "Singapore,1.3521,103.8198");
    snprintf(cfg->stocks_symbols, sizeof cfg->stocks_symbols,
             "AAPL MSFT NVDA GOOG");
    snprintf(cfg->dengue_postal, sizeof cfg->dengue_postal, "119077");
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
/* LIFECYCLE AND PERSISTENCE CODEC                                           */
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
    out[p++] = cfg->feed_mode[SURFACE_SYNC_FEED_DENGUE];
    put_le32(out + p, cfg->interval_sec); p += 4u;
    memcpy(out + p, cfg->weather_location, SURFACE_SYNC_LOC_MAX);
    out[p + SURFACE_SYNC_LOC_MAX - 1u] = '\0';
    p += SURFACE_SYNC_LOC_MAX;
    memcpy(out + p, cfg->stocks_symbols, SURFACE_SYNC_SYM_MAX);
    out[p + SURFACE_SYNC_SYM_MAX - 1u] = '\0';
    p += SURFACE_SYNC_SYM_MAX;
    memcpy(out + p, cfg->dengue_postal, SURFACE_SYNC_POSTAL_MAX);
    out[p + SURFACE_SYNC_POSTAL_MAX - 1u] = '\0';
    p += SURFACE_SYNC_POSTAL_MAX;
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
    uint8_t ver;

    if (in == NULL || out == NULL ||
        (len != SYNC_CFG_WIRE_SZ && len != SYNC_CFG_WIRE_V1_SZ)) {
        return SURFACE_SYNC_EINVAL;
    }
    magic = get_le32(in + p); p += 4u;
    ver = in[p++];
    if (magic != SYNC_CFG_MAGIC ||
        (ver == SYNC_CFG_VERSION && len != SYNC_CFG_WIRE_SZ) ||
        (ver == SYNC_CFG_VERSION_V1 && len != SYNC_CFG_WIRE_V1_SZ) ||
        (ver != SYNC_CFG_VERSION && ver != SYNC_CFG_VERSION_V1)) {
        return SURFACE_SYNC_EINVAL;
    }
    stored_crc = get_le32(in + len - 4u);
    calc_crc = crc32_compute(in, len - 4u);
    if (stored_crc != calc_crc) {
        return SURFACE_SYNC_EINVAL;
    }
    set_defaults(&tmp);
    tmp.global_mode = in[p++];
    tmp.feed_mode[SURFACE_SYNC_FEED_WEATHER] = in[p++];
    tmp.feed_mode[SURFACE_SYNC_FEED_STOCKS] = in[p++];
    if (ver == SYNC_CFG_VERSION) {
        tmp.feed_mode[SURFACE_SYNC_FEED_DENGUE] = in[p++];
    }
    tmp.interval_sec = get_le32(in + p); p += 4u;
    memcpy(tmp.weather_location, in + p, SURFACE_SYNC_LOC_MAX);
    tmp.weather_location[SURFACE_SYNC_LOC_MAX - 1u] = '\0';
    p += SURFACE_SYNC_LOC_MAX;
    memcpy(tmp.stocks_symbols, in + p, SURFACE_SYNC_SYM_MAX);
    tmp.stocks_symbols[SURFACE_SYNC_SYM_MAX - 1u] = '\0';
    p += SURFACE_SYNC_SYM_MAX;
    if (ver == SYNC_CFG_VERSION) {
        char norm[8];
        memcpy(tmp.dengue_postal, in + p, SURFACE_SYNC_POSTAL_MAX);
        tmp.dengue_postal[SURFACE_SYNC_POSTAL_MAX - 1u] = '\0';
        if (!sync_valid_postal(tmp.dengue_postal,
                               strlen(tmp.dengue_postal), norm)) {
            return SURFACE_SYNC_EINVAL;
        }
        snprintf(tmp.dengue_postal, sizeof tmp.dengue_postal, "%s", norm);
    }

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
/* NAME CODECS AND CONFIGURATION MUTATORS                                    */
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

int surface_sync_set_dengue_postal(const char *postal, size_t len)
{
    char norm[8];

    if (!eng.initialized) surface_sync_reset();
    if (!sync_valid_postal(postal, len, norm)) {
        return SURFACE_SYNC_EINVAL;
    }
    if (strcmp(eng.cfg.dengue_postal, norm) != 0) {
        snprintf(eng.cfg.dengue_postal, sizeof eng.cfg.dengue_postal, "%s", norm);
        bump_config_rev();
    }
    return SURFACE_SYNC_OK;
}

/*---------------------------------------------------------------------------*/
/* PRODUCER GATING AND KERNEL-OWNER PUBLICATION                              */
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

int surface_sync_build_stock_symbol_url(const char *symbol,
                                        char *host_out, size_t host_cap,
                                        char *path_out, size_t path_cap)
{
    char enc[32];
    size_t ei = 0u;

    if (symbol == NULL || symbol[0] == '\0' ||
        host_out == NULL || path_out == NULL ||
        host_cap < 32u || path_cap < 48u) {
        return SURFACE_SYNC_EINVAL;
    }
    for (size_t i = 0; symbol[i] != '\0'; i++) {
        unsigned char c = (unsigned char)symbol[i];
        if (c == '^') {
            if (ei + 3u >= sizeof enc) return SURFACE_SYNC_EINVAL;
            enc[ei++] = '%';
            enc[ei++] = '5';
            enc[ei++] = 'E';
        } else if (isalnum(c) || c == '.' || c == '-' || c == '_') {
            if (ei + 1u >= sizeof enc) return SURFACE_SYNC_EINVAL;
            enc[ei++] = (char)c;
        } else {
            return SURFACE_SYNC_EINVAL;
        }
    }
    if (ei == 0u) return SURFACE_SYNC_EINVAL;
    enc[ei] = '\0';
    snprintf(host_out, host_cap, "query1.finance.yahoo.com");
    snprintf(path_out, path_cap, "/v8/finance/chart/%s?range=1d&interval=1d", enc);
    return SURFACE_SYNC_OK;
}

#if !SURFACE_EXTERNAL_WIDGETS
int surface_sync_build_dengue_nominatim_url(const char *postal,
                                            char *host_out, size_t host_cap,
                                            char *path_out, size_t path_cap)
{
    char norm[8];

    if (host_out == NULL || path_out == NULL || host_cap < 32u || path_cap < 80u ||
        postal == NULL || !surface_dengue_valid_postal(postal, strlen(postal), norm)) {
        return SURFACE_SYNC_EINVAL;
    }
    snprintf(host_out, host_cap, "nominatim.openstreetmap.org");
    snprintf(path_out, path_cap,
             "/search?postalcode=%s&country=Singapore&format=json&limit=1", norm);
    return SURFACE_SYNC_OK;
}

int surface_sync_build_dengue_poll_url(char *host_out, size_t host_cap,
                                       char *path_out, size_t path_cap)
{
    if (host_out == NULL || path_out == NULL || host_cap < 24u || path_cap < 96u) {
        return SURFACE_SYNC_EINVAL;
    }
    snprintf(host_out, host_cap, "api-open.data.gov.sg");
    snprintf(path_out, path_cap,
             "/v1/public/api/datasets/d_dbfabf16158d1b0e1c420627c0819168/poll-download");
    return SURFACE_SYNC_OK;
}

int surface_sync_build_dengue_nea_url(char *host_out, size_t host_cap,
                                      char *path_out, size_t path_cap)
{
    if (host_out == NULL || path_out == NULL || host_cap < 20u || path_cap < 72u) {
        return SURFACE_SYNC_EINVAL;
    }
    snprintf(host_out, host_cap, "www.nea.gov.sg");
    snprintf(path_out, path_cap,
             "/service-and-information/dengue-zika/dengue-cases-and-trends");
    return SURFACE_SYNC_OK;
}
#endif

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
                 "relative_humidity_2m,wind_speed_10m,weather_code"
                 "&daily=temperature_2m_max,temperature_2m_min,weather_code"
                 "&hourly=temperature_2m,weather_code"
                 "&forecast_days=4&forecast_hours=12&timezone=auto",
                 lat, lon);
        return SURFACE_SYNC_OK;
    }
    if (feed == SURFACE_SYNC_FEED_STOCKS) {
        char first_sym[16];
        const char *p = eng.cfg.stocks_symbols;
        size_t n = 0u;
        while (*p == ' ') p++;
        while (*p != '\0' && *p != ' ' && n + 1u < sizeof first_sym) {
            first_sym[n++] = *p++;
        }
        first_sym[n] = '\0';
        if (n == 0u) snprintf(first_sym, sizeof first_sym, "AAPL");
        return surface_sync_build_stock_symbol_url(first_sym, host_out, host_cap,
                                                   path_out, path_cap);
    }
#if !SURFACE_EXTERNAL_WIDGETS
    if (feed == SURFACE_SYNC_FEED_DENGUE) {
        return surface_sync_build_dengue_poll_url(host_out, host_cap,
                                                  path_out, path_cap);
    }
#endif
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

#if !SURFACE_EXTERNAL_WIDGETS
int surface_sync_commit_dengue(const surface_dengue_snapshot_t *snap,
                               uint32_t req_id, uint32_t cfg_rev,
                               uint32_t link_gen, uint32_t current_link_gen)
{
    surface_sync_feed_status_t *f = &eng.feed[SURFACE_SYNC_FEED_DENGUE];

    if (snap == NULL) {
        return SURFACE_SYNC_EINVAL;
    }
    if (!verify_commit_gate(SURFACE_SYNC_FEED_DENGUE, req_id, cfg_rev,
                            link_gen, current_link_gen)) {
        return SURFACE_SYNC_STALE;
    }
    f->inflight_req_id = 0u;
    if (!snap->valid) {
        f->state = SURFACE_SYNC_ST_ERROR;
        snprintf(f->last_error, sizeof f->last_error, "%s",
                 snap->err[0] ? snap->err : "malformed dengue data");
        return SURFACE_SYNC_BAD_DATA;
    }
    if (eng.hooks.apply_dengue != NULL && eng.hooks.apply_dengue(snap) != 0) {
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
    notify_seq(SURFACE_SYNC_FEED_DENGUE);
    return SURFACE_SYNC_OK;
}
#endif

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
    if (code <= 2) return "partly_cloudy";
    if (code == 3) return "cloudy";
    if (code == 45 || code == 48) return "fog";
    if (code >= 50 && code <= 57) return "drizzle";
    if (code == 60 || code == 61 || code == 66 || code == 80) return "light_rain";
    if (code == 62 || code == 63 || code == 81) return "moderate_rain";
    if (code == 64 || code == 65 || code == 67 || code == 82) return "heavy_rain";
    if ((code >= 71 && code <= 77) || code == 85 || code == 86) return "snow";
    if (code >= 95 && code <= 99) return "storm";
    return "partly_cloudy";
}

static void canonicalize_condition(const char *raw, char out[20])
{
    char lc[24];
    size_t n = strlen(raw);
    if (n >= sizeof lc) n = sizeof lc - 1u;
    for (size_t i = 0; i < n; i++) {
        lc[i] = (char)tolower((unsigned char)raw[i]);
    }
    lc[n] = '\0';
    if (strstr(lc, "storm") || strstr(lc, "thunder")) snprintf(out, 20u, "storm");
    else if (strstr(lc, "snow") || strstr(lc, "sleet")) snprintf(out, 20u, "snow");
    else if (strstr(lc, "drizzle")) snprintf(out, 20u, "drizzle");
    else if (strstr(lc, "downpour") || strstr(lc, "torrential")) {
        snprintf(out, 20u, "heavy_rain");
    } else if (strstr(lc, "rain") || strstr(lc, "shower")) {
        if (strstr(lc, "heavy") || strstr(lc, "violent") || strstr(lc, "intense")) {
            snprintf(out, 20u, "heavy_rain");
        } else if (strstr(lc, "moderate") || strstr(lc, "medium")) {
            snprintf(out, 20u, "moderate_rain");
        } else if (strstr(lc, "light") || strstr(lc, "slight") || strstr(lc, "sprinkle")) {
            snprintf(out, 20u, "light_rain");
        } else {
            snprintf(out, 20u, "rain");
        }
    } else if (strstr(lc, "fog") || strstr(lc, "mist") || strstr(lc, "haze")) {
        snprintf(out, 20u, "fog");
    } else if (strstr(lc, "partly") || strstr(lc, "scattered")) {
        snprintf(out, 20u, "partly_cloudy");
    } else if (strstr(lc, "cloud") || strstr(lc, "overcast")) {
        snprintf(out, 20u, "cloudy");
    } else if (strstr(lc, "night") || strstr(lc, "moon")) {
        snprintf(out, 20u, "night");
    } else if (strstr(lc, "clear") || strstr(lc, "sun")) {
        snprintf(out, 20u, "clear");
    } else {
        snprintf(out, 20u, "partly_cloudy");
    }
}

/* Locate a balanced `{...}` or `[...]` container value for @p key. */
static int json_find_container(const char *start, const char *end,
                               const char *key, char open_ch,
                               const char **out_s, const char **out_e)
{
    char close_ch = (open_ch == '{') ? '}' : ']';
    const char *v = json_find_value(start, end, key);
    int depth = 0, in_str = 0, esc = 0;

    if (v == NULL || v >= end || *v != open_ch) return 0;
    for (const char *p = v; p < end; p++) {
        char c = *p;
        if (in_str) {
            if (esc) esc = 0;
            else if (c == '\\') esc = 1;
            else if (c == '"') in_str = 0;
            continue;
        }
        if (c == '"') in_str = 1;
        else if (c == open_ch) depth++;
        else if (c == close_ch) {
            depth--;
            if (depth == 0) {
                *out_s = v;
                *out_e = p + 1;
                return 1;
            }
        }
    }
    return 0;
}

static int json_array_elem(const char *arr_s, const char *arr_e, int idx,
                           const char **elem_s)
{
    const char *p;
    int cur = 0, depth = 0, in_str = 0, esc = 0;

    if (arr_s == NULL || arr_e == NULL || arr_s >= arr_e || *arr_s != '[') return 0;
    p = skip_ws(arr_s + 1, arr_e);
    if (p >= arr_e || *p == ']') return 0;
    if (idx == 0) { *elem_s = p; return 1; }
    for (; p < arr_e; p++) {
        char c = *p;
        if (in_str) {
            if (esc) esc = 0;
            else if (c == '\\') esc = 1;
            else if (c == '"') in_str = 0;
            continue;
        }
        if (c == '"') in_str = 1;
        else if (c == '[' || c == '{') depth++;
        else if (c == ']' || c == '}') {
            if (depth == 0) break;
            depth--;
        } else if (c == ',' && depth == 0) {
            cur++;
            p = skip_ws(p + 1, arr_e);
            if (cur == idx) {
                if (p < arr_e && *p != ']') { *elem_s = p; return 1; }
                return 0;
            }
            p--;
        }
    }
    return 0;
}

/** @brief Read the newest complete observation from the RainViewer index. */
int surface_sync_parse_radar(const uint8_t *raw, size_t len,
                             surface_radar_frame_t *out)
{
    static const char host[] = "\"https://tilecache.rainviewer.com\"";
    static const char prefix[] = "\"/v2/radar/";
    const char *s = (const char *)raw, *e, *rs, *re, *a, *b, *v;
    surface_radar_frame_t frame = {0};

    if (!s || !out || !len || len > SURFACE_SYNC_BODY_MAX ||
        !json_validate_braces(s, len)) return 0;
    e = s + len;
    v = json_find_value(s, e, "host");
    if (!v || (size_t)(e - v) < sizeof host - 1 ||
        memcmp(v, host, sizeof host - 1) ||
        !json_find_container(s, e, "radar", '{', &rs, &re) ||
        !json_find_container(rs, re, "past", '[', &a, &b)) return 0;

    /* Each past frame has a timestamp and a path with an opaque tile ID. */
    for (int i = 0; i < 32 && json_array_elem(a, b, i, &s); i++) {
        uint32_t epoch = 0;
        const char *id;
        size_t n;

        if (*s != '{') continue;
        e = memchr(s, '}', (size_t)(b - s));
        if (!e) return 0;
        v = json_find_value(s, e, "time");
        if (!v) continue;
        while (v < e && *v >= '0' && *v <= '9') {
            unsigned d = (unsigned)(*v++ - '0');
            if (epoch > (UINT32_MAX - d) / 10u) return 0;
            epoch = epoch * 10u + d;
        }
        v = skip_ws(v, e);
        if (epoch <= frame.epoch || (v < e && *v != ',')) continue;
        v = json_find_value(s, e, "path");
        if (!v || (size_t)(e - v) < sizeof prefix ||
            memcmp(v, prefix, sizeof prefix - 1)) continue;
        id = v + sizeof prefix - 1;
        v = id;
        while (v < e && (isalnum((unsigned char)*v) || *v == '-' || *v == '_')) v++;
        n = (size_t)(v - id);
        if (!n || n >= sizeof frame.id || v == e || *v != '"') continue;
        memcpy(frame.id, id, n);
        frame.id[n] = '\0';
        frame.epoch = epoch;
    }
    if (!frame.epoch) return 0;
    *out = frame;
    return 1;
}

/* Sakamoto algorithm: return 3-letter weekday for YYYY-MM-DD, or "Day". */
static const char *iso_date_weekday(const char *iso)
{
    static const char *const days[7] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
    static const int t[12] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    int y, m, d;

    if (iso == NULL || strlen(iso) < 10u || iso[4] != '-' || iso[7] != '-') {
        return "Day";
    }
    y = atoi(iso);
    m = atoi(iso + 5);
    d = atoi(iso + 8);
    if (y < 1970 || m < 1 || m > 12 || d < 1 || d > 31) return "Day";
    if (m < 3) y--;
    return days[(y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7];
}

int surface_sync_parse_weather_json(const uint8_t *raw, size_t len,
                                    const char *default_location,
                                    surface_weather_snapshot_t *out)
{
    const char *buf, *end, *cur_s, *cur_e, *v;
    const char *day_s = NULL, *day_e = NULL;
    const char *hr_s = NULL, *hr_e = NULL;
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

    /* Search inside "current":{...} when present so Open-Meteo's "current_units"
     * string entries never shadow the numeric values in "current". */
    if (!json_find_container(buf, end, "current", '{', &cur_s, &cur_e)) {
        cur_s = buf;
        cur_e = end;
    }

    v = json_find_value(cur_s, cur_e, "temperature_2m");
    if (v == NULL) v = json_find_value(cur_s, cur_e, "temp");
    if (!json_parse_number_int(v, cur_e, &temp_c) || temp_c < -60 || temp_c > 60) {
        snprintf(out->err, sizeof out->err, "missing or invalid temp");
        return SURFACE_SYNC_BAD_DATA;
    }

    feels_c = temp_c;
    v = json_find_value(cur_s, cur_e, "apparent_temperature");
    if (v == NULL) v = json_find_value(cur_s, cur_e, "feels");
    if (v != NULL && (!json_parse_number_int(v, cur_e, &feels_c) ||
                      feels_c < -60 || feels_c > 60)) {
        snprintf(out->err, sizeof out->err, "invalid feels temp");
        return SURFACE_SYNC_BAD_DATA;
    }

    high_c = temp_c + 2;
    if (high_c > 60) high_c = 60;
    v = json_find_value(cur_s, cur_e, "high");
    if (v != NULL && (!json_parse_number_int(v, cur_e, &high_c) ||
                      high_c < -60 || high_c > 60)) {
        snprintf(out->err, sizeof out->err, "invalid high temp");
        return SURFACE_SYNC_BAD_DATA;
    }

    low_c = temp_c - 2;
    if (low_c < -60) low_c = -60;
    v = json_find_value(cur_s, cur_e, "low");
    if (v != NULL && (!json_parse_number_int(v, cur_e, &low_c) ||
                      low_c < -60 || low_c > 60)) {
        snprintf(out->err, sizeof out->err, "invalid low temp");
        return SURFACE_SYNC_BAD_DATA;
    }

    v = json_find_value(cur_s, cur_e, "relative_humidity_2m");
    if (v == NULL) v = json_find_value(cur_s, cur_e, "humidity");
    if (v != NULL && (!json_parse_number_int(v, cur_e, &hum) || hum < 0 || hum > 100)) {
        snprintf(out->err, sizeof out->err, "invalid humidity");
        return SURFACE_SYNC_BAD_DATA;
    }

    v = json_find_value(cur_s, cur_e, "wind_speed_10m");
    if (v == NULL) v = json_find_value(cur_s, cur_e, "wind");
    if (v != NULL && (!json_parse_number_int(v, cur_e, &wind) || wind < 0 || wind > 300)) {
        snprintf(out->err, sizeof out->err, "invalid wind speed");
        return SURFACE_SYNC_BAD_DATA;
    }

    v = json_find_value(cur_s, cur_e, "condition");
    if (v != NULL && json_parse_string(v, cur_e, cond_raw, sizeof cond_raw) && cond_raw[0]) {
        canonicalize_condition(cond_raw, out->condition);
    } else if ((v = json_find_value(cur_s, cur_e, "weather_code")) != NULL &&
               json_parse_number_int(v, cur_e, &wmo)) {
        snprintf(out->condition, sizeof out->condition, "%s", wmo_code_to_cond(wmo));
    } else {
        snprintf(out->condition, sizeof out->condition, "partly_cloudy");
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
    if (v != NULL && json_parse_string(v, end, out->updated, sizeof out->updated) &&
        out->updated[0] != '\0') {
        /* Explicit updated string provided. */
    } else {
        char iso[24];
        v = json_find_value(cur_s, cur_e, "time");
        if (v != NULL && json_parse_string(v, cur_e, iso, sizeof iso)) {
            const char *tpos = strchr(iso, 'T');
            if (tpos != NULL && strlen(tpos + 1) >= 5u) {
                snprintf(out->updated, sizeof out->updated, "%.5s", tpos + 1);
            } else {
                snprintf(out->updated, sizeof out->updated, "live");
            }
        } else {
            snprintf(out->updated, sizeof out->updated, "live");
        }
    }

    v = json_find_value(buf, end, "forecast");
    if (v != NULL) {
        (void)json_parse_string(v, end, out->forecast, sizeof out->forecast);
    }
    v = json_find_value(buf, end, "hourly");
    if (v != NULL && *v == '"') {
        (void)json_parse_string(v, end, out->hourly, sizeof out->hourly);
    }

    /* Parse Open-Meteo "daily":{time, temperature_2m_max, temperature_2m_min, weather_code}. */
    if (json_find_container(buf, end, "daily", '{', &day_s, &day_e)) {
        const char *dt_s, *dt_e, *hi_s, *hi_e, *lo_s, *lo_e, *wc_s, *wc_e;
        if (json_find_container(day_s, day_e, "temperature_2m_max", '[', &hi_s, &hi_e) &&
            json_find_container(day_s, day_e, "temperature_2m_min", '[', &lo_s, &lo_e)) {
            const char *e0 = NULL;
            int dhi = 0, dlo = 0;
            if (json_array_elem(hi_s, hi_e, 0, &e0) &&
                json_parse_number_int(e0, hi_e, &dhi) && dhi >= -60 && dhi <= 60) {
                high_c = dhi;
            }
            if (json_array_elem(lo_s, lo_e, 0, &e0) &&
                json_parse_number_int(e0, lo_e, &dlo) && dlo >= -60 && dlo <= 60) {
                low_c = dlo;
            }
            if (out->forecast[0] == '\0' &&
                json_find_container(day_s, day_e, "time", '[', &dt_s, &dt_e) &&
                json_find_container(day_s, day_e, "weather_code", '[', &wc_s, &wc_e)) {
                size_t pos = 0u;
                for (int d = 1; d <= 3; d++) {
                    const char *ed = NULL, *eh = NULL, *el = NULL, *ew = NULL;
                    char dstr[16];
                    int fv_hi = 0, fv_lo = 0, fv_wc = 2;
                    if (!json_array_elem(dt_s, dt_e, d, &ed) ||
                        !json_parse_string(ed, dt_e, dstr, sizeof dstr) ||
                        !json_array_elem(hi_s, hi_e, d, &eh) ||
                        !json_parse_number_int(eh, hi_e, &fv_hi) ||
                        !json_array_elem(lo_s, lo_e, d, &el) ||
                        !json_parse_number_int(el, lo_e, &fv_lo)) {
                        break;
                    }
                    if (json_array_elem(wc_s, wc_e, d, &ew)) {
                        (void)json_parse_number_int(ew, wc_e, &fv_wc);
                    }
                    int w = snprintf(out->forecast + pos, sizeof out->forecast - pos,
                                     "%s%s:%s:%d/%d",
                                     pos ? " " : "", iso_date_weekday(dstr),
                                     wmo_code_to_cond(fv_wc), fv_hi, fv_lo);
                    if (w <= 0 || (size_t)w >= sizeof out->forecast - pos) break;
                    pos += (size_t)w;
                }
            }
        }
    }

    /* Parse Open-Meteo "hourly":{time, temperature_2m, weather_code} (4 slots, 3h apart). */
    if (out->hourly[0] == '\0' &&
        json_find_container(buf, end, "hourly", '{', &hr_s, &hr_e)) {
        const char *ht_s, *ht_e, *tp_s, *tp_e, *wc_s, *wc_e;
        if (json_find_container(hr_s, hr_e, "time", '[', &ht_s, &ht_e) &&
            json_find_container(hr_s, hr_e, "temperature_2m", '[', &tp_s, &tp_e) &&
            json_find_container(hr_s, hr_e, "weather_code", '[', &wc_s, &wc_e)) {
            size_t pos = 0u;
            for (int k = 0; k < 4; k++) {
                int idx = k * 3;
                const char *et = NULL, *ep = NULL, *ew = NULL;
                char tstr[24];
                int hv_t = 0, hv_wc = 2;
                if (!json_array_elem(ht_s, ht_e, idx, &et) ||
                    !json_parse_string(et, ht_e, tstr, sizeof tstr) ||
                    !json_array_elem(tp_s, tp_e, idx, &ep) ||
                    !json_parse_number_int(ep, tp_e, &hv_t)) {
                    break;
                }
                if (json_array_elem(wc_s, wc_e, idx, &ew)) {
                    (void)json_parse_number_int(ew, wc_e, &hv_wc);
                }
                const char *tpos = strchr(tstr, 'T');
                const char *hhmm = (tpos && strlen(tpos + 1) >= 5u) ? (tpos + 1) : "00:00";
                int w = snprintf(out->hourly + pos, sizeof out->hourly - pos,
                                 "%s%.5s:%s:%d",
                                 pos ? " " : "", hhmm,
                                 wmo_code_to_cond(hv_wc), hv_t);
                if (w <= 0 || (size_t)w >= sizeof out->hourly - pos) break;
                pos += (size_t)w;
            }
        }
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

static int json_parse_fixed2(const char *val, const char *end, int64_t *out_cents)
{
    int neg = 0;
    int64_t whole = 0, frac = 0;
    int frac_digits = 0;
    const char *p = val;

    if (p == NULL || p >= end) return 0;
    if (*p == '-') { neg = 1; p++; }
    else if (*p == '+') { p++; }
    if (p >= end || !isdigit((unsigned char)*p)) return 0;
    while (p < end && isdigit((unsigned char)*p)) {
        if (whole > 1000000000LL) return 0;
        whole = whole * 10 + (*p - '0');
        p++;
    }
    if (p < end && *p == '.') {
        p++;
        int round_up = 0;
        while (p < end && isdigit((unsigned char)*p)) {
            if (frac_digits < 2) {
                frac = frac * 10 + (*p - '0');
                frac_digits++;
            } else if (frac_digits == 2) {
                if (*p >= '5') round_up = 1;
                frac_digits++;
            }
            p++;
        }
        while (frac_digits < 2) {
            frac *= 10;
            frac_digits++;
        }
        frac += round_up;
    }
    if (p < end && !(*p == ',' || *p == '}' || *p == ']' ||
                     *p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) {
        return 0;
    }
    int64_t v = whole * 100 + frac;
    *out_cents = neg ? -v : v;
    return 1;
}

static void fmt_fixed2(int64_t cents, int with_sign, char *out, size_t cap)
{
    int neg = cents < 0;
    uint64_t mag = (uint64_t)(neg ? -cents : cents);
    const char *sign = neg ? "-" : (with_sign ? "+" : "");
    snprintf(out, cap, "%s%llu.%02llu", sign,
             (unsigned long long)(mag / 100u),
             (unsigned long long)(mag % 100u));
}

int surface_sync_parse_yahoo_chart_json(const uint8_t *raw, size_t len,
                                        const char *display_sym,
                                        char *entry_out, size_t entry_cap)
{
    const char *buf, *end, *meta_s, *meta_e, *v;
    char sym[16] = "";
    char pstr[16], cstr[16], kstr[16];
    int64_t price_c = 0, prev_c = 0, chg_c = 0, pct_c = 0;
    int has_chg = 0, has_pct = 0;

    if (entry_out == NULL || entry_cap < 16u) return SURFACE_SYNC_EINVAL;
    entry_out[0] = '\0';
    if (raw == NULL || len < 2u || len > SURFACE_SYNC_BODY_MAX) {
        return SURFACE_SYNC_BAD_DATA;
    }
    buf = (const char *)raw;
    end = buf + len;
    if (!json_find_container(buf, end, "meta", '{', &meta_s, &meta_e)) {
        return SURFACE_SYNC_BAD_DATA;
    }
    if (display_sym != NULL && display_sym[0] != '\0') {
        snprintf(sym, sizeof sym, "%s", display_sym);
    } else {
        v = json_find_value(meta_s, meta_e, "symbol");
        if (v == NULL || !json_parse_string(v, meta_e, sym, sizeof sym) || sym[0] == '\0') {
            return SURFACE_SYNC_BAD_DATA;
        }
    }
    v = json_find_value(meta_s, meta_e, "regularMarketPrice");
    if (!json_parse_fixed2(v, meta_e, &price_c) || price_c <= 0) {
        return SURFACE_SYNC_BAD_DATA;
    }
    v = json_find_value(meta_s, meta_e, "fulldayChange");
    if (v != NULL && json_parse_fixed2(v, meta_e, &chg_c)) {
        has_chg = 1;
    }
    v = json_find_value(meta_s, meta_e, "regularMarketChangePercent");
    if (v != NULL && json_parse_fixed2(v, meta_e, &pct_c)) {
        has_pct = 1;
    }
    v = json_find_value(meta_s, meta_e, "chartPreviousClose");
    if (v == NULL) v = json_find_value(meta_s, meta_e, "previousClose");
    if (v != NULL && json_parse_fixed2(v, meta_e, &prev_c) && prev_c > 0) {
        if (!has_chg) chg_c = price_c - prev_c;
        if (!has_pct) {
            int64_t num = chg_c * 10000LL;
            num += (num >= 0) ? (prev_c / 2) : -(prev_c / 2);
            pct_c = num / prev_c;
        }
    }
    fmt_fixed2(price_c, 0, pstr, sizeof pstr);
    fmt_fixed2(chg_c, 1, cstr, sizeof cstr);
    fmt_fixed2(pct_c, 1, kstr, sizeof kstr);
    int n = snprintf(entry_out, entry_cap, "%s:%s:%s:%s", sym, pstr, cstr, kstr);
    if (n <= 0 || (size_t)n >= entry_cap) return SURFACE_SYNC_BAD_DATA;
    return SURFACE_SYNC_OK;
}
