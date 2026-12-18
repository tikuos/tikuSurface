/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * timezone.c - Desktop time zones
 *
 * VFS writes store the selected zone index in static memory. The desktop sets
 * TZ and calls tzset() on its next turn.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "timezone.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef TIKU_SURFACE_TIKUOS
void surface_desktop_set_tz_env(const char *posix_tz);
#endif

/*---------------------------------------------------------------------------*/
/* STATIC DATA                                                               */
/*---------------------------------------------------------------------------*/

static const surface_tz_entry_t tz_catalog[] = {
    { "UTC",                  "UTC (UTC+0)",                   "UTC",  "UTC0",                              0,     0,      0 },
    { "Pacific/Honolulu",     "Honolulu (UTC-10)",             "HST",  "HST10",                          -600,   213,  -1579 },
    { "America/Anchorage",    "Anchorage (UTC-9)",             "AKST", "AKST9AKDT,M3.2.0,M11.1.0",       -540,   612,  -1499 },
    { "America/Los_Angeles",  "Los Angeles (UTC-8)",           "PST",  "PST8PDT,M3.2.0,M11.1.0",         -480,   341,  -1182 },
    { "America/Denver",       "Denver (UTC-7)",                "MST",  "MST7MDT,M3.2.0,M11.1.0",         -420,   397,  -1050 },
    { "America/Chicago",      "Chicago (UTC-6)",               "CST",  "CST6CDT,M3.2.0,M11.1.0",         -360,   419,   -876 },
    { "America/Mexico_City",  "Mexico City (UTC-6)",           "CST",  "CST6",                           -360,   194,   -991 },
    { "America/New_York",     "New York (UTC-5)",              "EST",  "EST5EDT,M3.2.0,M11.1.0",         -300,   407,   -740 },
    { "America/Lima",         "Lima / Bogota (UTC-5)",         "PET",  "PET5",                           -300,  -120,   -770 },
    { "America/Sao_Paulo",    "Sao Paulo (UTC-3)",             "BRT",  "BRT3",                           -180,  -235,   -466 },
    { "Europe/London",        "London (UTC+0/+1)",             "GMT",  "GMT0BST,M3.5.0/1,M10.5.0",          0,   515,     -1 },
    { "Europe/Berlin",        "Berlin / Paris (UTC+1/+2)",     "CET",  "CET-1CEST,M3.5.0,M10.5.0/3",       60,   525,    134 },
    { "Europe/Stockholm",     "Stockholm (UTC+1/+2)",          "CET",  "CET-1CEST,M3.5.0,M10.5.0/3",       60,   593,    181 },
    { "Africa/Lagos",         "Lagos (UTC+1)",                 "WAT",  "WAT-1",                            60,    65,     34 },
    { "Europe/Athens",        "Athens / Cairo (UTC+2/+3)",     "EET",  "EET-2EEST,M3.5.0/3,M10.5.0/4",    120,   380,    237 },
    { "Africa/Johannesburg",  "Johannesburg (UTC+2)",          "SAST", "SAST-2",                          120,  -262,    280 },
    { "Europe/Moscow",        "Moscow / Istanbul (UTC+3)",     "MSK",  "MSK-3",                           180,   558,    376 },
    { "Africa/Nairobi",       "Nairobi (UTC+3)",               "EAT",  "EAT-3",                           180,   -13,    368 },
    { "Asia/Dubai",           "Dubai (UTC+4)",                 "GST",  "GST-4",                           240,   253,    553 },
    { "Asia/Karachi",         "Karachi (UTC+5)",               "PKT",  "PKT-5",                           300,   249,    670 },
    { "Asia/Kolkata",         "India (UTC+5:30)",              "IST",  "IST-5:30",                        330,   212,    790 },
    { "Asia/Dhaka",           "Dhaka (UTC+6)",                 "BST",  "BST-6",                           360,   238,    904 },
    { "Asia/Bangkok",         "Bangkok / Jakarta (UTC+7)",     "ICT",  "ICT-7",                           420,   138,   1005 },
    { "Asia/Singapore",       "Singapore (UTC+8)",             "SGT",  "SGT-8",                           480,    14,   1038 },
    { "Australia/Perth",      "Perth (UTC+8)",                 "AWST", "AWST-8",                          480,  -320,   1159 },
    { "Asia/Shanghai",        "Beijing / Taipei / HK (UTC+8)", "CST",  "CST-8",                           480,   312,   1215 },
    { "Asia/Tokyo",           "Tokyo / Seoul (UTC+9)",         "JST",  "JST-9",                           540,   357,   1397 },
    { "Australia/Adelaide",   "Adelaide (UTC+9:30)",           "ACST", "ACST-9:30ACDT,M10.1.0,M4.1.0/3",  570,  -349,   1386 },
    { "Australia/Sydney",     "Sydney (UTC+10/+11)",           "AEST", "AEST-10AEDT,M10.1.0,M4.1.0/3",    600,  -339,   1512 },
    { "Pacific/Auckland",     "Auckland (UTC+12/+13)",         "NZST", "NZST-12NZDT,M9.5.0,M4.1.0/3",     720,  -368,   1748 }
};

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

#define TZ_COUNT (sizeof tz_catalog / sizeof tz_catalog[0])

static surface_tz_hooks_t tz_hooks;
static volatile size_t    tz_cur_index;
static volatile uint32_t  tz_gen = 1u;
static uint32_t           tz_applied_gen;
static uint8_t            tz_inited;

/*---------------------------------------------------------------------------*/
/* PRIVATE FUNCTIONS                                                         */
/*---------------------------------------------------------------------------*/

static int eq_ci(const char *a, const char *b)
{
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static int parse_utc_offset(const char *s, int *out_min)
{
    int sign = 1;
    int h = 0, m = 0;

    if ((s[0] == 'U' || s[0] == 'u') &&
        (s[1] == 'T' || s[1] == 't') &&
        (s[2] == 'C' || s[2] == 'c')) {
        s += 3;
    } else if ((s[0] == 'G' || s[0] == 'g') &&
               (s[1] == 'M' || s[1] == 'm') &&
               (s[2] == 'T' || s[2] == 't')) {
        s += 3;
    } else {
        return 0;
    }
    if (*s == '\0') {
        *out_min = 0;
        return 1;
    }
    if (*s == '+') {
        sign = 1;
        s++;
    } else if (*s == '-') {
        sign = -1;
        s++;
    } else {
        return 0;
    }
    if (!isdigit((unsigned char)*s)) return 0;
    while (isdigit((unsigned char)*s)) {
        h = h * 10 + (*s++ - '0');
        if (h > 14) return 0;
    }
    if (*s == ':') {
        s++;
        if (!isdigit((unsigned char)s[0]) || !isdigit((unsigned char)s[1])) return 0;
        m = (s[0] - '0') * 10 + (s[1] - '0');
        s += 2;
        if (m >= 60) return 0;
    }
    if (*s != '\0') return 0;
    *out_min = sign * (h * 60 + m);
    return 1;
}

/*---------------------------------------------------------------------------*/
/* PUBLIC FUNCTIONS                                                          */
/*---------------------------------------------------------------------------*/

void surface_tz_reset(void)
{
    memset(&tz_hooks, 0, sizeof tz_hooks);
    tz_cur_index = 0u;
    tz_gen = 1u;
    tz_applied_gen = 0u;
    tz_inited = 0u;
}

int surface_tz_is_inited(void)
{
    return tz_inited != 0u;
}

void surface_tz_init(const surface_tz_hooks_t *hooks)
{
    char saved[48];

    memset(&tz_hooks, 0, sizeof tz_hooks);
    if (hooks != NULL) {
        tz_hooks = *hooks;
    }
    tz_cur_index = 0u;
    if (tz_hooks.persist_load != NULL &&
        tz_hooks.persist_load(saved, sizeof saved) == 0 &&
        saved[0] != '\0') {
        int idx = surface_tz_find(saved);
        if (idx >= 0) {
            tz_cur_index = (size_t)idx;
        }
    }
    tz_gen++;
    if (tz_gen == 0u) tz_gen = 1u;
    tz_applied_gen = 0u;
    tz_inited = 1u;
}

size_t surface_tz_count(void)
{
    return TZ_COUNT;
}

const surface_tz_entry_t *surface_tz_at(size_t index)
{
    if (index >= TZ_COUNT) return NULL;
    return &tz_catalog[index];
}

size_t surface_tz_current_index(void)
{
    size_t idx = tz_cur_index;
    return idx < TZ_COUNT ? idx : 0u;
}

const surface_tz_entry_t *surface_tz_current(void)
{
    return &tz_catalog[surface_tz_current_index()];
}

uint32_t surface_tz_generation(void)
{
    return tz_gen;
}

int surface_tz_find(const char *spec)
{
    char clean[48];
    size_t len = 0u;
    int off_min = 0;

    if (spec == NULL) return -1;
    while (*spec == ' ' || *spec == '\t' || *spec == '\r' || *spec == '\n') spec++;
    while (spec[len] != '\0' && spec[len] != '\r' && spec[len] != '\n' &&
           len + 1u < sizeof clean) {
        clean[len] = spec[len];
        len++;
    }
    while (len > 0u && (clean[len - 1u] == ' ' || clean[len - 1u] == '\t')) len--;
    clean[len] = '\0';
    if (len == 0u) return -1;

    /* Exact or case-insensitive IANA id match first. */
    for (size_t i = 0u; i < TZ_COUNT; i++) {
        if (eq_ci(tz_catalog[i].id, clean)) return (int)i;
    }
    /* Match city suffix after '/' (e.g. "Singapore", "London", "Tokyo"). */
    for (size_t i = 0u; i < TZ_COUNT; i++) {
        const char *slash = strchr(tz_catalog[i].id, '/');
        if (slash != NULL && eq_ci(slash + 1, clean)) return (int)i;
    }
    /* Match standard abbreviation (e.g. "SGT", "IST", "JST", "EST"). */
    for (size_t i = 0u; i < TZ_COUNT; i++) {
        if (eq_ci(tz_catalog[i].abbr, clean)) return (int)i;
    }
    /* Match "UTC+8", "UTC-5", "UTC+5:30", "GMT+8", etc. */
    if (parse_utc_offset(clean, &off_min)) {
        for (size_t i = 0u; i < TZ_COUNT; i++) {
            if (tz_catalog[i].offset_min == off_min) return (int)i;
        }
    }
    return -1;
}

size_t surface_tz_nearest_geo(int lat_deg10, int lon_deg10)
{
    size_t best = 0u;
    int64_t best_d2 = INT64_MAX;

    for (size_t i = 0u; i < TZ_COUNT; i++) {
        int dlat = lat_deg10 - (int)tz_catalog[i].lat_deg10;
        int dlon = lon_deg10 - (int)tz_catalog[i].lon_deg10;
        int64_t d2;

        while (dlon > 1800) dlon -= 3600;
        while (dlon < -1800) dlon += 3600;
        d2 = (int64_t)dlat * dlat + (int64_t)dlon * dlon;
        if (d2 < best_d2) {
            best_d2 = d2;
            best = i;
        }
    }
    return best;
}

int surface_tz_set_index(size_t index)
{
    if (index >= TZ_COUNT) return -1;
    if (!tz_inited) tz_inited = 1u;
    tz_cur_index = index;
    tz_gen++;
    if (tz_gen == 0u) tz_gen = 1u;
    if (tz_hooks.persist_save != NULL) {
        const char *id = tz_catalog[index].id;
        (void)tz_hooks.persist_save(id, strlen(id));
    }
    if (tz_hooks.notify_vfs != NULL) {
        tz_hooks.notify_vfs();
    }
    return 0;
}

int surface_tz_set(const char *spec)
{
    int idx = surface_tz_find(spec);
    if (idx < 0) return -1;
    return surface_tz_set_index((size_t)idx);
}

void surface_tz_format_hm(uint32_t epoch_utc, char *out, size_t cap)
{
    const surface_tz_entry_t *e = surface_tz_current();
    int64_t adj;
    int64_t sec_day;
    unsigned hh, mm;

    if (out == NULL || cap == 0u) return;
    if (epoch_utc == 0u) {
        out[0] = '\0';
        return;
    }
    adj = (int64_t)epoch_utc + (int64_t)e->offset_min * 60LL;
    sec_day = adj % 86400LL;
    if (sec_day < 0) sec_day += 86400LL;
    hh = (unsigned)(sec_day / 3600LL);
    mm = (unsigned)((sec_day % 3600LL) / 60LL);
    snprintf(out, cap, "%02u:%02u", hh, mm);
}

int surface_tz_sync_desktop(void)
{
    uint32_t gen = tz_gen;
    const surface_tz_entry_t *e;

    if (tz_applied_gen == gen) return 0;
    e = surface_tz_current();
#ifdef TIKU_SURFACE_TIKUOS
    surface_desktop_set_tz_env(e->posix_tz);
#else
    (void)setenv("TZ", e->posix_tz, 1);
#endif
    tzset();
    tz_applied_gen = gen;
    return 1;
}
