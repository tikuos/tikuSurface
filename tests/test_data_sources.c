/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_data_sources.c - Data source tests
 *
 * Exercises the parsing and storage of weather and stock data with host
 * fixtures.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "data_sources.h"
#include <stdio.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

static unsigned checks_run;
static unsigned checks_failed;

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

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
static unsigned notify_dengue;
static surface_weather_snapshot_t last_weather;
static surface_stocks_snapshot_t  last_stocks;
static surface_dengue_snapshot_t  last_dengue;
static unsigned weather_applies;
static unsigned stocks_applies;
static unsigned dengue_applies;

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

static void h_notify(const char *path)
{
    if (strcmp(path, "/surface/sync/weather/seq") == 0) notify_weather++;
    if (strcmp(path, "/surface/sync/stocks/seq") == 0) notify_stocks++;
    if (strcmp(path, "/surface/sync/dengue/seq") == 0) notify_dengue++;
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

static int h_apply_dengue(const surface_dengue_snapshot_t *snap)
{
    last_dengue = *snap;
    dengue_applies++;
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
    .apply_dengue  = h_apply_dengue,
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
    notify_weather = notify_stocks = notify_dengue = 0u;
    weather_applies = stocks_applies = dengue_applies = 0u;
    memset(&last_weather, 0, sizeof last_weather);
    memset(&last_stocks, 0, sizeof last_stocks);
    memset(&last_dengue, 0, sizeof last_dengue);
    surface_sync_init(&test_hooks);
}

static uint32_t test_crc32(const uint8_t *buf, size_t len)
{
    uint32_t crc = 0xffffffffu;
    for (size_t i = 0; i < len; i++) {
        crc ^= buf[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc & 1u) ? ((crc >> 1) ^ 0xedb88320u) : (crc >> 1);
        }
    }
    return ~crc;
}

/*---------------------------------------------------------------------------*/
/* TEST CASES                                                                */
/*---------------------------------------------------------------------------*/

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
    CHECK(strstr(tkt.path, "&forecast_hours=12&timezone=auto") != NULL);
    const char *om_json =
        "{\"current\":{\"temperature_2m\":30.6,\"apparent_temperature\":34.2,"
        "\"relative_humidity_2m\":74,\"wind_speed_10m\":13.8,\"weather_code\":2}}";
    CHECK(surface_sync_parse_weather_json((const uint8_t *)om_json, strlen(om_json),
                                          "Singapore,1.35,103.82", &wsnap) == SURFACE_SYNC_OK);
    CHECK(wsnap.valid == 1u && wsnap.temp_c == 31 && wsnap.feels_c == 34 &&
          wsnap.humidity == 74 && wsnap.wind_kmh == 14 &&
          strcmp(wsnap.condition, "partly_cloudy") == 0 &&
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

    /* An Internet response in flight loses priority when the agent takes over. */
    CHECK(surface_sync_begin_fetch(SURFACE_SYNC_FEED_WEATHER, 10u, 1, &tkt) == SURFACE_SYNC_OK);
    /* Switch Weather to Agent while Internet fetch is in flight. */
    CHECK(surface_sync_set_feed_mode(SURFACE_SYNC_FEED_WEATHER, SURFACE_SYNC_MODE_AGENT) == SURFACE_SYNC_OK);
    CHECK(surface_sync_allow_producer(SURFACE_SYNC_FEED_WEATHER, SURFACE_SYNC_SRC_AGENT) == 1);
    CHECK(surface_sync_allow_producer(SURFACE_SYNC_FEED_WEATHER, SURFACE_SYNC_SRC_INTERNET) == 0);
    CHECK(surface_sync_allow_producer(SURFACE_SYNC_FEED_WEATHER, SURFACE_SYNC_SRC_MANUAL) == 0);
    surface_sync_note_direct_write(SURFACE_SYNC_FEED_WEATHER, SURFACE_SYNC_SRC_AGENT);
    CHECK(notify_weather == 2u);
    /* The response belongs to the previous producer. */
    CHECK(surface_sync_parse_weather_json((const uint8_t *)om_json, strlen(om_json),
                                          "LateCity", &wsnap) == SURFACE_SYNC_OK);
    CHECK(surface_sync_commit_weather(&wsnap, tkt.req_id, tkt.cfg_rev,
                                      tkt.link_gen, 10u) == SURFACE_SYNC_STALE);
    CHECK(weather_applies == 1u && notify_weather == 2u);
    surface_sync_get_feed_status(SURFACE_SYNC_FEED_WEATHER, &st);
    CHECK(st.last_source == SURFACE_SYNC_SRC_AGENT && st.stale_discards == 1u);

    /* A delayed agent update leaves manual edits intact. */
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

    /* 7. Real Open-Meteo payload with current_units + daily + hourly (issue #25). */
    const char *live_om =
        "{\"latitude\":1.37,\"longitude\":103.80,"
        "\"current_units\":{\"time\":\"iso8601\",\"temperature_2m\":\"C\","
        "\"apparent_temperature\":\"C\",\"relative_humidity_2m\":\"%\","
        "\"wind_speed_10m\":\"km/h\",\"weather_code\":\"wmo code\"},"
        "\"current\":{\"time\":\"2026-12-16T12:45\",\"interval\":900,"
        "\"temperature_2m\":27.8,\"apparent_temperature\":33.8,"
        "\"relative_humidity_2m\":88,\"wind_speed_10m\":8.0,\"weather_code\":81},"
        "\"daily\":{\"time\":[\"2026-12-16\",\"2026-12-17\",\"2026-12-18\",\"2026-12-19\"],"
        "\"temperature_2m_max\":[31.4,32.1,30.2,31.9],"
        "\"temperature_2m_min\":[25.2,25.8,24.9,25.5],"
        "\"weather_code\":[81,3,0,2]},"
        "\"hourly\":{\"time\":[\"2026-12-16T12:00\",\"2026-12-16T13:00\",\"2026-12-16T14:00\","
        "\"2026-12-16T15:00\",\"2026-12-16T16:00\",\"2026-12-16T17:00\",\"2026-12-16T18:00\","
        "\"2026-12-16T19:00\",\"2026-12-16T20:00\",\"2026-12-16T21:00\"],"
        "\"temperature_2m\":[28.1,28.5,29.0,29.4,28.9,28.2,27.3,26.8,26.4,26.1],"
        "\"weather_code\":[81,81,3,3,2,2,2,0,0,0]}}";
    CHECK(surface_sync_parse_weather_json((const uint8_t *)live_om, strlen(live_om),
                                          "Singapore,1.3521,103.8198", &wsnap) == SURFACE_SYNC_OK);
    CHECK(wsnap.temp_c == 28 && wsnap.feels_c == 34 && wsnap.humidity == 88 && wsnap.wind_kmh == 8);
    CHECK(wsnap.high_c == 31 && wsnap.low_c == 25);
    CHECK(strcmp(wsnap.condition, "moderate_rain") == 0);
    CHECK(strcmp(wsnap.updated, "12:45") == 0);
    CHECK(strcmp(wsnap.forecast, "Thu:cloudy:32/26 Fri:clear:30/25 Sat:partly_cloudy:32/26") == 0);
    CHECK(strcmp(wsnap.hourly, "12:00:moderate_rain:28 15:00:cloudy:29 18:00:partly_cloudy:27 21:00:clear:26") == 0);

    /* 7c. The bench's Forecast fixture, as the Weather feed parses it. */
    {
        static char fixture[SURFACE_SYNC_BODY_MAX];
        FILE *file = fopen("bench/fixtures/forecast.json", "rb");
        size_t length;

        CHECK(file != NULL);
        length = file ? fread(fixture, 1, sizeof fixture, file) : 0u;
        if (file) fclose(file);
        CHECK(length > 0u && length < sizeof fixture);
        CHECK(surface_sync_parse_weather_json((const uint8_t *)fixture, length,
                                              "Bench,0.5,0.5", &wsnap) == SURFACE_SYNC_OK);
        CHECK(strcmp(wsnap.city, "Bench") == 0 && wsnap.temp_c == 21 && wsnap.feels_c == 20 &&
              wsnap.humidity == 55 && wsnap.wind_kmh == 12 && wsnap.high_c == 24 && wsnap.low_c == 15);
        CHECK(strcmp(wsnap.condition, "cloudy") == 0 && strcmp(wsnap.updated, "10:30") == 0);
        CHECK(strcmp(wsnap.forecast, "Fri:clear:26/16 Sat:light_rain:23/15 Sun:partly_cloudy:27/18") == 0);
        CHECK(strcmp(wsnap.hourly, "10:00:cloudy:21 13:00:partly_cloudy:24 16:00:clear:23 19:00:cloudy:20") == 0);
    }

    /* 7b. WMO rainfall intensity mapping (drizzle, light, moderate, heavy) and aliases. */
    {
        static const struct {
            int         wmo;
            const char *expect;
        } rain_wmo[] = {
            { 51, "drizzle" },       { 53, "drizzle" },       { 55, "drizzle" },
            { 56, "drizzle" },       { 57, "drizzle" },
            { 61, "light_rain" },    { 66, "light_rain" },    { 80, "light_rain" },
            { 63, "moderate_rain" }, { 81, "moderate_rain" },
            { 65, "heavy_rain" },    { 67, "heavy_rain" },    { 82, "heavy_rain" },
            { 95, "storm" },         { 99, "storm" }
        };
        for (size_t i = 0u; i < sizeof rain_wmo / sizeof rain_wmo[0]; i++) {
            char jbuf[128];
            snprintf(jbuf, sizeof jbuf,
                     "{\"current\":{\"temperature_2m\":27,\"weather_code\":%d}}",
                     rain_wmo[i].wmo);
            CHECK(surface_sync_parse_weather_json((const uint8_t *)jbuf, strlen(jbuf),
                                                  "Singapore", &wsnap) == SURFACE_SYNC_OK);
            CHECK(strcmp(wsnap.condition, rain_wmo[i].expect) == 0);
        }
        static const struct {
            const char *raw;
            const char *expect;
        } rain_str[] = {
            { "Drizzle",          "drizzle" },
            { "Light Rain",       "light_rain" },
            { "Slight Showers",   "light_rain" },
            { "Medium Rain",      "moderate_rain" },
            { "Moderate Showers", "moderate_rain" },
            { "Heavy Rain",       "heavy_rain" },
            { "Violent Showers",  "heavy_rain" },
            { "Downpour",         "heavy_rain" },
            { "Rain",             "rain" }
        };
        for (size_t i = 0u; i < sizeof rain_str / sizeof rain_str[0]; i++) {
            char jbuf[128];
            snprintf(jbuf, sizeof jbuf,
                     "{\"temp\":27,\"condition\":\"%s\"}", rain_str[i].raw);
            CHECK(surface_sync_parse_weather_json((const uint8_t *)jbuf, strlen(jbuf),
                                                  "Singapore", &wsnap) == SURFACE_SYNC_OK);
            CHECK(strcmp(wsnap.condition, rain_str[i].expect) == 0);
        }
    }

    /* 8. Real Yahoo Finance v8 chart payload & symbol URL builder. */
    char yh_host[64], yh_path[256], entry[48];
    CHECK(surface_sync_build_stock_symbol_url("^GSPC", yh_host, sizeof yh_host,
                                              yh_path, sizeof yh_path) == SURFACE_SYNC_OK);
    CHECK(strcmp(yh_host, "query1.finance.yahoo.com") == 0);
    CHECK(strcmp(yh_path, "/v8/finance/chart/%5EGSPC?range=1d&interval=1d") == 0);
    const char *live_yh =
        "{\"chart\":{\"result\":[{\"meta\":{\"symbol\":\"^GSPC\","
        "\"regularMarketPrice\":6893.46,\"regularMarketChangePercent\":-1.305,"
        "\"fulldayChange\":-91.12,\"chartPreviousClose\":6984.58}}]}}";
    CHECK(surface_sync_parse_yahoo_chart_json((const uint8_t *)live_yh, strlen(live_yh),
                                              "SPX", entry, sizeof entry) == SURFACE_SYNC_OK);
    CHECK(strcmp(entry, "SPX:6893.46:-91.12:-1.31") == 0);
    const char *live_aapl =
        "{\"chart\":{\"result\":[{\"meta\":{\"symbol\":\"AAPL\","
        "\"regularMarketPrice\":327.68,\"chartPreviousClose\":332.67}}]}}";
    CHECK(surface_sync_parse_yahoo_chart_json((const uint8_t *)live_aapl, strlen(live_aapl),
                                              NULL, entry, sizeof entry) == SURFACE_SYNC_OK);
    CHECK(strcmp(entry, "AAPL:327.68:-4.99:-1.50") == 0);
    CHECK(ssnap.valid == 0u);

    /* 9. Dengue (Singapore): postal validation, 82-sector lookup, distance & formatting. */
    {
        char norm[8], area[32], dstr[24], cstr[24];
        int32_t lat1 = 0, lon1 = 0, lat2 = 0, lon2 = 0;

        CHECK(surface_dengue_valid_postal("119077", 6u, norm) == 1 && strcmp(norm, "119077") == 0);
        CHECK(surface_dengue_valid_postal(" 560609\n", 8u, norm) == 1 && strcmp(norm, "560609") == 0);
        CHECK(surface_dengue_valid_postal("018956", 6u, norm) == 1 && strcmp(norm, "018956") == 0);
        CHECK(surface_dengue_valid_postal("740123", 6u, norm) == 0); /* sector 74 unused */
        CHECK(surface_dengue_valid_postal("000123", 6u, norm) == 0);
        CHECK(surface_dengue_valid_postal("830001", 6u, norm) == 0);
        CHECK(surface_dengue_valid_postal("11907", 5u, norm) == 0);
        CHECK(surface_dengue_valid_postal("11A077", 6u, norm) == 0);

        CHECK(surface_dengue_sector_lookup("119077", &lat1, &lon1, area, sizeof area) == 1);
        CHECK(strcmp(area, "Kent Ridge") == 0);
        CHECK(surface_dengue_sector_lookup("018956", &lat2, &lon2, area, sizeof area) == 1);
        CHECK(strstr(area, "Marina") != NULL || strstr(area, "Raffles") != NULL);
        uint32_t d_nus_mb = surface_dengue_distance_m(lat1, lon1, lat2, lon2);
        CHECK(d_nus_mb > 7000u && d_nus_mb < 12000u);
        CHECK(surface_dengue_distance_m(lat1, lon1, lat1, lon1) == 0u);

        surface_dengue_format_dist(320u, dstr, sizeof dstr);
        CHECK(strcmp(dstr, "320 m") == 0);
        surface_dengue_format_dist(1460u, dstr, sizeof dstr);
        CHECK(strcmp(dstr, "1.5 km") == 0);
        surface_dengue_format_commas(0u, cstr, sizeof cstr);
        CHECK(strcmp(cstr, "0") == 0);
        surface_dengue_format_commas(3337u, cstr, sizeof cstr);
        CHECK(strcmp(cstr, "3,337") == 0);
        surface_dengue_format_commas(123456u, cstr, sizeof cstr);
        CHECK(strcmp(cstr, "123,456") == 0);
    }

    /* 10. Dengue parsers: Nominatim, poll-download, streaming GeoJSON & NEA HTML. */
    {
        int32_t lat = 0, lon = 0;
        char area[32], host[64], path[256];
        const char *nom_ok =
            "[{\"lat\":\"1.29664\",\"lon\":\"103.77639\","
            "\"display_name\":\"21 Lower Kent Ridge Rd, Queenstown, 119077, Singapore\"}]";
        CHECK(surface_dengue_parse_nominatim((const uint8_t *)nom_ok, strlen(nom_ok),
                                             &lat, &lon, area, sizeof area) == 0);
        CHECK(lat == 129664 && lon == 10377639);
        const char *nom_bad = "[{\"lat\":\"51.50\",\"lon\":\"-0.12\"}]";
        CHECK(surface_dengue_parse_nominatim((const uint8_t *)nom_bad, strlen(nom_bad),
                                             &lat, &lon, area, sizeof area) != 0);

        const char *poll_ok =
            "{\"code\":0,\"data\":{\"url\":\"https://s3.ap-southeast-1.amazonaws.com/bucket/dengue.geojson?X-Amz-Sig=abc\"}}";
        CHECK(surface_dengue_parse_poll_download((const uint8_t *)poll_ok, strlen(poll_ok),
                                                 host, sizeof host, path, sizeof path) == 0);
        CHECK(strcmp(host, "s3.ap-southeast-1.amazonaws.com") == 0);
        CHECK(strcmp(path, "/bucket/dengue.geojson?X-Amz-Sig=abc") == 0);
        CHECK(surface_dengue_parse_poll_download((const uint8_t *)"{}", 2u,
                                                 host, sizeof host, path, sizeof path) != 0);

        /* Streaming GeoJSON across 1-byte and 7-byte chunks. */
        const char *geo_sample =
            "{\"type\":\"FeatureCollection\",\"features\":["
            "{\"type\":\"Feature\",\"properties\":{\"LOCALITY\":\"Woodlands Dr 14\",\"CASE_SIZE\":\"6\"},"
            "\"geometry\":{\"type\":\"Polygon\",\"coordinates\":[[[103.7900,1.4340],[103.7920,1.4360]]]}},"
            "{\"type\":\"Feature\",\"properties\":{\"LOCALITY\":\"Ang Mo Kio Ave 4 (Blk 609)\",\"CASE_SIZE\":22},"
            "\"geometry\":{\"type\":\"MultiPolygon\",\"coordinates\":[[[[103.8370,1.3790],[103.8380,1.3800]]]]}}"
            "]}";
        static const size_t chunks[3] = { 1u, 7u, 512u };
        for (unsigned ci = 0; ci < 3u; ci++) {
            surface_dengue_snapshot_t ds;
            surface_dengue_geo_stream_t gst;
            memset(&ds, 0, sizeof ds);
            surface_dengue_geo_init(&gst, 137850, 10383750, &ds);
            size_t len = strlen(geo_sample);
            for (size_t off = 0; off < len; off += chunks[ci]) {
                size_t n = (len - off < chunks[ci]) ? (len - off) : chunks[ci];
                surface_dengue_geo_feed(&gst, (const uint8_t *)geo_sample + off, n);
            }
            CHECK(surface_dengue_geo_finish(&gst) == 0);
            CHECK(ds.active_clusters == 2u && ds.red_clusters == 1u &&
                  ds.cluster_cases_total == 28u && ds.cluster_count == 2u);
            CHECK(strcmp(ds.clusters[0].locality, "Ang Mo Kio Ave 4 (Blk 609)") == 0);
            CHECK(ds.clusters[0].cases == 22u && ds.clusters[0].dist_m < 300u);
            CHECK(strcmp(ds.clusters[1].locality, "Woodlands Dr 14") == 0);
        }

        /* Streaming NEA HTML across 1-byte and 13-byte chunks + early stop. */
        const char *nea_sample =
            "<html><body><div>Weekly reported cases</div>"
            "<div><span class=\"text-5xl font-bold\">48</span>"
            "<span>E-Week 51: 13 to 16 Dec 2026</span></div>"
            "<div>Total cases so far</div>"
            "<div><span class=\"text-5xl font-bold\">3,337</span>"
            "<div>Based on the first 49 E-weeks of 2026</div></div>"
            "<p><strong>Weekly dengue cases:</strong> 112 cases were reported in the preceding week.</p>"
            "<p>TRAILING_PADDING_NOT_NEEDED_AFTER_EARLY_STOP</p></body></html>";
        static const size_t nchunks[3] = { 1u, 13u, 512u };
        for (unsigned ci = 0; ci < 3u; ci++) {
            surface_dengue_snapshot_t ds;
            surface_dengue_nea_stream_t nst;
            int stopped = 0;
            memset(&ds, 0, sizeof ds);
            surface_dengue_nea_init(&nst, &ds);
            size_t len = strlen(nea_sample);
            for (size_t off = 0; off < len; off += nchunks[ci]) {
                size_t n = (len - off < nchunks[ci]) ? (len - off) : nchunks[ci];
                if (!surface_dengue_nea_feed(&nst, (const uint8_t *)nea_sample + off, n)) {
                    stopped = 1;
                    break;
                }
            }
            CHECK(stopped == 1);
            CHECK(surface_dengue_nea_finish(&nst) == 0);
            CHECK(ds.cases_now == 48u && ds.cases_year == 3337u && ds.cases_prev_week == 112u);
            CHECK(strcmp(ds.week_label, "13 to 16 Dec 2026") == 0);
            CHECK(strstr(ds.year_label, "First 49 E-weeks") != NULL);
        }
    }

    /* 11. Dengue Data Sources config v2 round-trip, v1 migration & 4-way gate. */
    {
        surface_dengue_snapshot_t dsnap;
        reset_env();
        CHECK(surface_sync_set_global_mode(SURFACE_SYNC_SRC_INTERNET) == SURFACE_SYNC_OK);
        CHECK(surface_sync_set_dengue_postal("560609", 6u) == SURFACE_SYNC_OK);
        CHECK(surface_sync_set_dengue_postal("740123", 6u) == SURFACE_SYNC_EINVAL);
        CHECK(surface_sync_set_feed_mode(SURFACE_SYNC_FEED_DENGUE, SURFACE_SYNC_MODE_INTERNET) == SURFACE_SYNC_OK);

        /* Reload v2 persisted config. */
        surface_sync_init(&test_hooks);
        surface_sync_get_config(&cfg);
        CHECK(strcmp(cfg.dengue_postal, "560609") == 0);
        CHECK(cfg.feed_mode[SURFACE_SYNC_FEED_DENGUE] == SURFACE_SYNC_MODE_INTERNET);

        /* Backward-compatible decode of a v1 config blob (128 bytes). */
        uint8_t v1[128];
        memset(v1, 0, sizeof v1);
        v1[0] = 0x43u; v1[1] = 0x4eu; v1[2] = 0x59u; v1[3] = 0x53u; /* 0x53594E43 LE */
        v1[4] = 1u; /* version 1 */
        v1[5] = SURFACE_SYNC_SRC_INTERNET;
        v1[6] = SURFACE_SYNC_MODE_AGENT;
        v1[7] = SURFACE_SYNC_MODE_MANUAL;
        v1[8] = 0x2cu; v1[9] = 0x01u; /* 300s LE */
        snprintf((char *)(v1 + 12), SURFACE_SYNC_LOC_MAX, "Singapore,1.35,103.82");
        snprintf((char *)(v1 + 12 + SURFACE_SYNC_LOC_MAX), SURFACE_SYNC_SYM_MAX, "AAPL NVDA");
        uint32_t crc = test_crc32(v1, 124u);
        v1[124] = (uint8_t)(crc & 0xffu);
        v1[125] = (uint8_t)((crc >> 8) & 0xffu);
        v1[126] = (uint8_t)((crc >> 16) & 0xffu);
        v1[127] = (uint8_t)((crc >> 24) & 0xffu);
        CHECK(surface_sync_config_decode(v1, sizeof v1, &cfg) == SURFACE_SYNC_OK);
        CHECK(cfg.global_mode == SURFACE_SYNC_SRC_INTERNET);
        CHECK(cfg.feed_mode[SURFACE_SYNC_FEED_WEATHER] == SURFACE_SYNC_MODE_AGENT);
        CHECK(cfg.feed_mode[SURFACE_SYNC_FEED_DENGUE] == SURFACE_SYNC_MODE_INHERIT);
        CHECK(strcmp(cfg.dengue_postal, "119077") == 0);

        /* 4-way gate on SURFACE_SYNC_FEED_DENGUE. */
        surface_dengue_seed_default(&dsnap, "560609");
        CHECK(surface_sync_begin_fetch(SURFACE_SYNC_FEED_DENGUE, 30u, 1, &tkt) == SURFACE_SYNC_OK);
        /* Postal change bumps cfg_rev -> in-flight Dengue snapshot discarded! */
        CHECK(surface_sync_set_dengue_postal("018956", 6u) == SURFACE_SYNC_OK);
        CHECK(surface_sync_commit_dengue(&dsnap, tkt.req_id, tkt.cfg_rev,
                                         tkt.link_gen, 30u) == SURFACE_SYNC_STALE);
        CHECK(dengue_applies == 0u);
        surface_sync_cancel_inflight(SURFACE_SYNC_FEED_DENGUE, NULL);
        CHECK(surface_sync_begin_fetch(SURFACE_SYNC_FEED_DENGUE, 30u, 1, &tkt) == SURFACE_SYNC_OK);
        CHECK(surface_sync_commit_dengue(&dsnap, tkt.req_id, tkt.cfg_rev,
                                         tkt.link_gen, 30u) == SURFACE_SYNC_OK);
        CHECK(dengue_applies == 1u && notify_dengue == 1u &&
              strcmp(last_dengue.postal, "560609") == 0);
    }

    printf("test_data_sources: %u/%u checks passed\n",
           checks_run - checks_failed, checks_run);
    return checks_failed ? 1 : 0;
}
