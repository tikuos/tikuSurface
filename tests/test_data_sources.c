/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * test_data_sources.c - host ASan/UBSan tests for Data Sources policy,
 *                       persistence, bounded worker JSON parsing, missing time,
 *                       malformed data, and late-update producer isolation.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "data_sources.h"
#include <stdio.h>
#include <string.h>

static unsigned checks_run;
static unsigned checks_failed;

#define CHECK(cond) do {                                                     \
    checks_run++;                                                            \
    if (!(cond)) {                                                           \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
        checks_failed++;                                                     \
    }                                                                        \
} while (0)

static uint32_t sim_epoch = 1797385000u;
static uint32_t sim_mono = 100u;
static uint8_t  persisted[256];
static size_t   persisted_len;
static unsigned notify_weather;
static unsigned notify_stocks;
static surface_weather_snapshot_t last_weather;
static surface_stocks_snapshot_t  last_stocks;
static unsigned weather_applies;
static unsigned stocks_applies;

static void h_notify(const char *path)
{
    if (strcmp(path, "/surface/sync/weather/seq") == 0) notify_weather++;
    if (strcmp(path, "/surface/sync/stocks/seq") == 0) notify_stocks++;
}

static int h_apply_weather(const surface_weather_snapshot_t *snap)
{
    last_weather = *snap;
    weather_applies++;
    return 0;
}

static int h_apply_stocks(const surface_stocks_snapshot_t *snap)
{
    last_stocks = *snap;
    stocks_applies++;
    return 0;
}

static int h_save(const uint8_t *buf, size_t len)
{
    if (len > sizeof persisted) return -1;
    memcpy(persisted, buf, len);
    persisted_len = len;
    return 0;
}

static int h_load(uint8_t *buf, size_t cap, size_t *out_len)
{
    if (persisted_len == 0u || persisted_len > cap) return -1;
    memcpy(buf, persisted, persisted_len);
    *out_len = persisted_len;
    return 0;
}

static uint32_t h_epoch(void) { return sim_epoch; }
static uint32_t h_mono(void) { return sim_mono; }

static const surface_sync_hooks_t test_hooks = {
    .notify_vfs    = h_notify,
    .apply_weather = h_apply_weather,
    .apply_stocks  = h_apply_stocks,
    .persist_save  = h_save,
    .persist_load  = h_load,
    .now_epoch     = h_epoch,
    .now_mono_s    = h_mono
};

static void reset_env(void)
{
    sim_epoch = 1797385000u;
    sim_mono = 100u;
    persisted_len = 0u;
    notify_weather = notify_stocks = 0u;
    weather_applies = stocks_applies = 0u;
    memset(&last_weather, 0, sizeof last_weather);
    memset(&last_stocks, 0, sizeof last_stocks);
    surface_sync_init(&test_hooks);
}

int main(void)
{
    surface_sync_config_t cfg;
    surface_sync_feed_status_t st;
    surface_sync_fetch_ticket_t tkt;
    surface_weather_snapshot_t wsnap;
    surface_stocks_snapshot_t ssnap;

    /* 1. Default modes, inherit resolution, persistence round-trip & CRC check. */
    reset_env();
    surface_sync_get_config(&cfg);
    CHECK(cfg.global_mode == SURFACE_SYNC_SRC_MANUAL);
    CHECK(surface_sync_effective_mode(SURFACE_SYNC_FEED_WEATHER) == SURFACE_SYNC_SRC_MANUAL);
    CHECK(surface_sync_effective_mode(SURFACE_SYNC_FEED_STOCKS) == SURFACE_SYNC_SRC_MANUAL);

    uint32_t rev0 = surface_sync_config_rev();
    CHECK(surface_sync_set_global_mode(SURFACE_SYNC_SRC_INTERNET) == SURFACE_SYNC_OK);
    CHECK(surface_sync_config_rev() == rev0 + 1u);
    CHECK(surface_sync_effective_mode(SURFACE_SYNC_FEED_WEATHER) == SURFACE_SYNC_SRC_INTERNET);
    CHECK(surface_sync_set_feed_mode(SURFACE_SYNC_FEED_STOCKS, SURFACE_SYNC_MODE_AGENT) == SURFACE_SYNC_OK);
    CHECK(surface_sync_effective_mode(SURFACE_SYNC_FEED_STOCKS) == SURFACE_SYNC_SRC_AGENT);
    CHECK(surface_sync_set_weather_location("Tokyo,35.68,139.76", 18u) == SURFACE_SYNC_OK);
    CHECK(surface_sync_set_stocks_symbols("aapl, msft; nvda", 16u) == SURFACE_SYNC_OK);
    CHECK(surface_sync_set_interval(300u) == SURFACE_SYNC_OK);
    CHECK(surface_sync_set_interval(30u) == SURFACE_SYNC_EINVAL); /* below 60s min */
    CHECK(persisted_len > 0u);

    /* Reboot reload preserves exact choices. */
    surface_sync_init(&test_hooks);
    surface_sync_get_config(&cfg);
    CHECK(cfg.global_mode == SURFACE_SYNC_SRC_INTERNET);
    CHECK(cfg.feed_mode[SURFACE_SYNC_FEED_WEATHER] == SURFACE_SYNC_MODE_INHERIT);
    CHECK(cfg.feed_mode[SURFACE_SYNC_FEED_STOCKS] == SURFACE_SYNC_MODE_AGENT);
    CHECK(cfg.interval_sec == 300u);
    CHECK(strcmp(cfg.weather_location, "Tokyo,35.68,139.76") == 0);
    CHECK(strcmp(cfg.stocks_symbols, "AAPL MSFT NVDA") == 0);

    /* Corrupt persisted byte -> CRC rejected, falls back cleanly to defaults. */
    persisted[5] ^= 0xffu;
    surface_sync_init(&test_hooks);
    surface_sync_get_config(&cfg);
    CHECK(cfg.global_mode == SURFACE_SYNC_SRC_MANUAL);

    /* 2. Valid Internet weather fetch & publish + watcher notify + age tracking. */
    reset_env();
    CHECK(surface_sync_set_global_mode(SURFACE_SYNC_SRC_INTERNET) == SURFACE_SYNC_OK);
    CHECK(surface_sync_begin_fetch(SURFACE_SYNC_FEED_WEATHER, 10u, 1, &tkt) == SURFACE_SYNC_OK);
    CHECK(strstr(tkt.host, "open-meteo.com") != NULL);
    const char *om_json =
        "{\"current\":{\"temperature_2m\":30.6,\"apparent_temperature\":34.2,"
        "\"relative_humidity_2m\":74,\"wind_speed_10m\":13.8,\"weather_code\":2}}";
    CHECK(surface_sync_parse_weather_json((const uint8_t *)om_json, strlen(om_json),
                                          "Singapore,1.35,103.82", &wsnap) == SURFACE_SYNC_OK);
    CHECK(wsnap.valid == 1u && wsnap.temp_c == 31 && wsnap.feels_c == 34 &&
          wsnap.humidity == 74 && wsnap.wind_kmh == 14 &&
          strcmp(wsnap.condition, "partly") == 0 &&
          strcmp(wsnap.city, "Singapore") == 0);
    surface_sync_mark_parsing(SURFACE_SYNC_FEED_WEATHER, tkt.req_id);
    CHECK(surface_sync_commit_weather(&wsnap, tkt.req_id, tkt.cfg_rev,
                                      tkt.link_gen, 10u) == SURFACE_SYNC_OK);
    CHECK(weather_applies == 1u && notify_weather == 1u && last_weather.temp_c == 31);
    surface_sync_get_feed_status(SURFACE_SYNC_FEED_WEATHER, &st);
    CHECK(st.seq == 1u && st.last_source == SURFACE_SYNC_SRC_INTERNET &&
          st.state == SURFACE_SYNC_ST_OK && st.last_error[0] == '\0');

    /* 3. Missing wall-clock time fails cleanly while keeping last valid values & age! */
    sim_mono += 45u;
    CHECK(surface_sync_feed_age_sec(SURFACE_SYNC_FEED_WEATHER, sim_mono) == 45u);
    CHECK(surface_sync_begin_fetch(SURFACE_SYNC_FEED_WEATHER, 10u, 0, &tkt) == SURFACE_SYNC_NO_TIME);
    surface_sync_get_feed_status(SURFACE_SYNC_FEED_WEATHER, &st);
    CHECK(st.state == SURFACE_SYNC_ST_ERROR && strcmp(st.last_error, "time not set") == 0);
    CHECK(st.seq == 1u && st.last_source == SURFACE_SYNC_SRC_INTERNET);
    CHECK(last_weather.temp_c == 31); /* last valid value preserved */
    CHECK(surface_sync_feed_age_sec(SURFACE_SYNC_FEED_WEATHER, sim_mono) == 45u);

    /* 4. Malformed & out-of-range JSON rejected; last valid values & age preserved! */
    const char *bad_json[] = {
        "{\"current\":{\"temperature_2m\":30",      /* truncated */
        "[1,2,3]",                                   /* non-object */
        "{\"current\":{\"humidity\":50}}",           /* missing temp */
        "{\"temp\":95}",                             /* out of range */
        "{\"temp\":22,\"humidity\":140}"             /* invalid humidity */
    };
    for (unsigned i = 0; i < 5u; i++) {
        CHECK(surface_sync_parse_weather_json((const uint8_t *)bad_json[i],
                                              strlen(bad_json[i]), "X", &wsnap) == SURFACE_SYNC_BAD_DATA);
        CHECK(wsnap.valid == 0u);
    }
    CHECK(surface_sync_begin_fetch(SURFACE_SYNC_FEED_WEATHER, 10u, 1, &tkt) == SURFACE_SYNC_OK);
    CHECK(surface_sync_commit_weather(&wsnap, tkt.req_id, tkt.cfg_rev,
                                      tkt.link_gen, 10u) == SURFACE_SYNC_BAD_DATA);
    CHECK(weather_applies == 1u && notify_weather == 1u && last_weather.temp_c == 31);

    /* 5. Late Internet response CANNOT replace Agent data! */
    CHECK(surface_sync_begin_fetch(SURFACE_SYNC_FEED_WEATHER, 10u, 1, &tkt) == SURFACE_SYNC_OK);
    /* Switch Weather to Agent while Internet fetch is in flight. */
    CHECK(surface_sync_set_feed_mode(SURFACE_SYNC_FEED_WEATHER, SURFACE_SYNC_MODE_AGENT) == SURFACE_SYNC_OK);
    CHECK(surface_sync_allow_producer(SURFACE_SYNC_FEED_WEATHER, SURFACE_SYNC_SRC_AGENT) == 1);
    CHECK(surface_sync_allow_producer(SURFACE_SYNC_FEED_WEATHER, SURFACE_SYNC_SRC_INTERNET) == 0);
    CHECK(surface_sync_allow_producer(SURFACE_SYNC_FEED_WEATHER, SURFACE_SYNC_SRC_MANUAL) == 0);
    surface_sync_note_direct_write(SURFACE_SYNC_FEED_WEATHER, SURFACE_SYNC_SRC_AGENT);
    CHECK(notify_weather == 2u);
    /* Now the late Internet response arrives -> MUST be discarded! */
    CHECK(surface_sync_parse_weather_json((const uint8_t *)om_json, strlen(om_json),
                                          "LateCity", &wsnap) == SURFACE_SYNC_OK);
    CHECK(surface_sync_commit_weather(&wsnap, tkt.req_id, tkt.cfg_rev,
                                      tkt.link_gen, 10u) == SURFACE_SYNC_STALE);
    CHECK(weather_applies == 1u && notify_weather == 2u);
    surface_sync_get_feed_status(SURFACE_SYNC_FEED_WEATHER, &st);
    CHECK(st.last_source == SURFACE_SYNC_SRC_AGENT && st.stale_discards == 1u);

    /* 6. Late Agent update CANNOT replace Manual edits! */
    CHECK(surface_sync_set_feed_mode(SURFACE_SYNC_FEED_WEATHER, SURFACE_SYNC_MODE_MANUAL) == SURFACE_SYNC_OK);
    CHECK(surface_sync_allow_producer(SURFACE_SYNC_FEED_WEATHER, SURFACE_SYNC_SRC_MANUAL) == 1);
    CHECK(surface_sync_allow_producer(SURFACE_SYNC_FEED_WEATHER, SURFACE_SYNC_SRC_AGENT) == 0);
    CHECK(surface_sync_allow_producer(SURFACE_SYNC_FEED_WEATHER, SURFACE_SYNC_SRC_INTERNET) == 0);
    surface_sync_note_direct_write(SURFACE_SYNC_FEED_WEATHER, SURFACE_SYNC_SRC_MANUAL);
    surface_sync_note_direct_write(SURFACE_SYNC_FEED_WEATHER, SURFACE_SYNC_SRC_AGENT); /* ignored */
    surface_sync_get_feed_status(SURFACE_SYNC_FEED_WEATHER, &st);
    CHECK(st.last_source == SURFACE_SYNC_SRC_MANUAL && st.seq == 3u && notify_weather == 3u);

    /* 7. Config revision change, link-gen change, and stale req_id discard Stocks fetch! */
    const char *st_json =
        "{\"title\":\"Markets\",\"status\":\"Open\","
        "\"indices\":\"SPX:5980.1:+12.4:+0.21% NDX:21120:+85.0:+0.40%\","
        "\"watchlist\":\"AAPL:229.4:+1.2:+0.53% NVDA:142.8:+3.1:+2.22%\"}";
    CHECK(surface_sync_parse_stocks_json((const uint8_t *)st_json, strlen(st_json), &ssnap) == SURFACE_SYNC_OK);
    CHECK(ssnap.valid == 1u && strstr(ssnap.watchlist, "NVDA:142.8") != NULL);

    CHECK(surface_sync_set_feed_mode(SURFACE_SYNC_FEED_STOCKS, SURFACE_SYNC_MODE_INTERNET) == SURFACE_SYNC_OK);
    /* 7a. Link generation changed during fetch -> discarded! */
    CHECK(surface_sync_begin_fetch(SURFACE_SYNC_FEED_STOCKS, 20u, 1, &tkt) == SURFACE_SYNC_OK);
    CHECK(surface_sync_commit_stocks(&ssnap, tkt.req_id, tkt.cfg_rev,
                                     tkt.link_gen, 21u) == SURFACE_SYNC_STALE);
    CHECK(stocks_applies == 0u);
    /* 7b. Wrong req_id -> discarded! */
    CHECK(surface_sync_commit_stocks(&ssnap, tkt.req_id + 99u, tkt.cfg_rev,
                                     tkt.link_gen, 20u) == SURFACE_SYNC_STALE);
    /* 7c. Symbols changed (config_rev bumped) -> discarded! */
    CHECK(surface_sync_set_stocks_symbols("TSLA AMD", 8u) == SURFACE_SYNC_OK);
    CHECK(surface_sync_commit_stocks(&ssnap, tkt.req_id, tkt.cfg_rev,
                                     tkt.link_gen, 20u) == SURFACE_SYNC_STALE);
    /* 7d. Fresh fetch with matching 4-tuple succeeds! */
    surface_sync_cancel_inflight(SURFACE_SYNC_FEED_STOCKS, NULL);
    CHECK(surface_sync_begin_fetch(SURFACE_SYNC_FEED_STOCKS, 21u, 1, &tkt) == SURFACE_SYNC_OK);
    CHECK(surface_sync_commit_stocks(&ssnap, tkt.req_id, tkt.cfg_rev,
                                     tkt.link_gen, 21u) == SURFACE_SYNC_OK);
    CHECK(stocks_applies == 1u && notify_stocks == 1u &&
          strstr(last_stocks.indices, "SPX:5980.1") != NULL);

    /* 8. Malformed stocks JSON rejected. */
    const char *bad_st = "{\"watchlist\":\"BADTOKEN\"}";
    CHECK(surface_sync_parse_stocks_json((const uint8_t *)bad_st, strlen(bad_st), &ssnap) == SURFACE_SYNC_BAD_DATA);
    CHECK(ssnap.valid == 0u);

    printf("test_data_sources: %u/%u checks passed\n",
           checks_run - checks_failed, checks_run);
    return checks_failed ? 1 : 0;
}
