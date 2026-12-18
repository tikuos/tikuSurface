/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_timezone_wifi_store.c - Time zone and Wi-Fi storage tests
 *
 * Checks time zone selection, local time conversion and persistence of network
 * settings.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#define _DEFAULT_SOURCE

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "timezone.h"
#include "wifi_store.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

static int checks;
static int fails;

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

#define CHECK(expr) do { \
    checks++; \
    if (!(expr)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); \
        fails++; \
    } \
} while (0)

/*---------------------------------------------------------------------------*/
/* TIMEZONE PERSISTENCE FIXTURE                                              */
/*---------------------------------------------------------------------------*/

static char saved_tz[64];
static int tz_save_count;
static int tz_notify_count;

static int tz_save_cb(const char *id, size_t len)
{
    if (len >= sizeof saved_tz) return -1;
    memcpy(saved_tz, id, len);
    saved_tz[len] = '\0';
    tz_save_count++;
    return 0;
}

static int tz_load_cb(char *out, size_t cap)
{
    if (saved_tz[0] == '\0') return -1;
    snprintf(out, cap, "%s", saved_tz);
    return 0;
}

static void tz_notify_cb(void)
{
    tz_notify_count++;
}

/*---------------------------------------------------------------------------*/
/* WI-FI STORE PERSISTENCE + CRYPTO HOOKS FIXTURE                            */
/*---------------------------------------------------------------------------*/

static uint8_t blob_mem[1024];
static size_t  blob_len;
static int     blob_saves;
static uint8_t dev_id_bytes[16] = {
    0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 'T', 'S', 'W', '1', '-', 'P', '4', 'X', 0, 0
};
static uint32_t prng_state = 0x12345678u;

static int wf_save_cb(const uint8_t *buf, size_t len)
{
    if (len > sizeof blob_mem) return -1;
    memcpy(blob_mem, buf, len);
    blob_len = len;
    blob_saves++;
    return 0;
}

static int wf_load_cb(uint8_t *buf, size_t cap, size_t *out_len)
{
    if (blob_len == 0u || blob_len > cap) return -1;
    memcpy(buf, blob_mem, blob_len);
    if (out_len != NULL) *out_len = blob_len;
    return 0;
}

static int wf_dev_id_cb(uint8_t *out, size_t len)
{
    size_t n = len < sizeof dev_id_bytes ? len : sizeof dev_id_bytes;
    memset(out, 0, len);
    memcpy(out, dev_id_bytes, n);
    return 0;
}

static int wf_rand_cb(uint8_t *out, size_t len)
{
    for (size_t i = 0u; i < len; i++) {
        prng_state = prng_state * 1664525u + 1013904223u;
        out[i] = (uint8_t)(prng_state >> 24);
    }
    return 0;
}

static int contains_bytes(const uint8_t *hay, size_t hlen,
                          const char *needle)
{
    size_t nlen = strlen(needle);
    if (nlen == 0u || nlen > hlen) return 0;
    for (size_t i = 0u; i + nlen <= hlen; i++) {
        if (memcmp(hay + i, needle, nlen) == 0) return 1;
    }
    return 0;
}

static void test_timezone(void)
{
    const surface_tz_hooks_t hooks = {
        .persist_save = tz_save_cb,
        .persist_load = tz_load_cb,
        .notify_vfs   = tz_notify_cb
    };
    char hm[16];
    time_t ref_utc = 1797400800; /* 2026-12-16 06:00:00 UTC */
    struct tm tmv;

    saved_tz[0] = '\0';
    tz_save_count = 0;
    tz_notify_count = 0;
    surface_tz_init(&hooks);
    CHECK(surface_tz_count() >= 20u);
    CHECK(strcmp(surface_tz_current()->id, "UTC") == 0);

    /* Lookup by IANA id, city, abbreviation, and UTC offset. */
    CHECK(surface_tz_find("Asia/Singapore") >= 0);
    CHECK(surface_tz_find("singapore") == surface_tz_find("Asia/Singapore"));
    CHECK(surface_tz_find("SGT") == surface_tz_find("Asia/Singapore"));
    CHECK(surface_tz_find("UTC+8") == surface_tz_find("Asia/Singapore"));
    CHECK(surface_tz_find("UTC+5:30") == surface_tz_find("Asia/Kolkata"));
    CHECK(surface_tz_find("IST") == surface_tz_find("Asia/Kolkata"));
    CHECK(surface_tz_find("America/New_York") >= 0);
    CHECK(surface_tz_find("Not/ATimezone") < 0);
    CHECK(surface_tz_find("") < 0);

    /* Set to Singapore -> persists, notifies, formats +8h, shifts localtime_r. */
    CHECK(surface_tz_set("Asia/Singapore") == 0);
    CHECK(strcmp(saved_tz, "Asia/Singapore") == 0);
    CHECK(tz_save_count == 1 && tz_notify_count == 1);
    surface_tz_format_hm((uint32_t)ref_utc, hm, sizeof hm);
    CHECK(strcmp(hm, "14:00") == 0);
    CHECK(surface_tz_sync_desktop() == 1);
    CHECK(surface_tz_sync_desktop() == 0); /* idempotent until next change */
    (void)localtime_r(&ref_utc, &tmv);
    CHECK(tmv.tm_hour == 14 && tmv.tm_min == 0);

    /* Half-hour timezone (India UTC+5:30) and negative offset (Honolulu UTC-10). */
    CHECK(surface_tz_set("Asia/Kolkata") == 0);
    surface_tz_format_hm((uint32_t)ref_utc, hm, sizeof hm);
    CHECK(strcmp(hm, "11:30") == 0);
    CHECK(surface_tz_sync_desktop() == 1);
    (void)localtime_r(&ref_utc, &tmv);
    CHECK(tmv.tm_hour == 11 && tmv.tm_min == 30);

    CHECK(surface_tz_set("Pacific/Honolulu") == 0);
    surface_tz_format_hm((uint32_t)ref_utc, hm, sizeof hm);
    CHECK(strcmp(hm, "20:00") == 0); /* 06:00 - 10h wraps to 20:00 previous day */

    /* Simulate reboot: surface_tz_init() restores persisted Pacific/Honolulu. */
    surface_tz_reset();
    CHECK(!surface_tz_is_inited());
    CHECK(strcmp(surface_tz_current()->id, "UTC") == 0);
    surface_tz_init(&hooks);
    CHECK(surface_tz_is_inited());
    CHECK(strcmp(surface_tz_current()->id, "Pacific/Honolulu") == 0);

    /* Geographic nearest-zone lookup (used by the interactive world map). */
    for (size_t i = 0u; i < surface_tz_count(); i++) {
        const surface_tz_entry_t *e = surface_tz_at(i);
        CHECK(surface_tz_nearest_geo(e->lat_deg10, e->lon_deg10) == i);
    }
    CHECK((int)surface_tz_nearest_geo(15, 1040) == surface_tz_find("Asia/Singapore"));
    CHECK((int)surface_tz_nearest_geo(410, -735) == surface_tz_find("America/New_York"));
    CHECK((int)surface_tz_nearest_geo(515, 0) == surface_tz_find("Europe/London"));
    CHECK((int)surface_tz_nearest_geo(-340, 1510) == surface_tz_find("Australia/Sydney"));
    /* Dateline wraparound: -179 deg E at -37 deg S is closest to Auckland (+174.8 deg E). */
    CHECK((int)surface_tz_nearest_geo(-370, -1790) == surface_tz_find("Pacific/Auckland"));

    /* Restore UTC so host test environment ends cleanly. */
    CHECK(surface_tz_set("UTC") == 0);
    (void)surface_tz_sync_desktop();
}

static void test_wifi_store(void)
{
    const surface_wifi_store_hooks_t hooks = {
        .persist_save = wf_save_cb,
        .persist_load = wf_load_cb,
        .device_id    = wf_dev_id_cb,
        .random_bytes = wf_rand_cb
    };
    surface_wifi_profile_t prof;
    char list_buf[256];

    blob_len = 0u;
    blob_saves = 0;
    surface_wifi_store_init(&hooks);
    CHECK(surface_wifi_store_count() == 0u);
    CHECK(surface_wifi_store_first_auto(&prof) != 0);

    /* Staged credentials reach storage when the committed SSID matches. */
    CHECK(surface_wifi_store_stage("HomeWiFi", SURFACE_WIFI_AUTH_WPA2,
                                   "SuperSecretPass99") == 0);
    CHECK(surface_wifi_store_has_staged() == 1);
    CHECK(blob_saves == 0 && surface_wifi_store_count() == 0u);
    CHECK(surface_wifi_store_commit_staged("OtherSSID") == 0);
    CHECK(blob_saves == 0 && surface_wifi_store_has_staged() == 1);

    /* Commit on matching joined SSID -> encrypted blob written, no plaintext! */
    CHECK(surface_wifi_store_commit_staged("HomeWiFi") == 0);
    CHECK(surface_wifi_store_has_staged() == 0);
    CHECK(blob_saves == 1 && blob_len > 64u);
    CHECK(!contains_bytes(blob_mem, blob_len, "HomeWiFi"));
    CHECK(!contains_bytes(blob_mem, blob_len, "SuperSecretPass99"));

    /* Listing exposes SSID + auth only, never passwords. */
    CHECK(surface_wifi_store_list(list_buf, sizeof list_buf) > 0);
    CHECK(strstr(list_buf, "HomeWiFi\twpa2\n") != NULL);
    CHECK(strstr(list_buf, "SuperSecretPass99") == NULL);

    /* Simulated reboot with same device ID restores exact profile. */
    surface_wifi_store_reset();
    CHECK(surface_wifi_store_count() == 0u);
    surface_wifi_store_init(&hooks);
    CHECK(surface_wifi_store_count() == 1u);
    CHECK(surface_wifi_store_contains("HomeWiFi") == 1);
    CHECK(surface_wifi_store_first_auto(&prof) == 0);
    CHECK(strcmp(prof.ssid, "HomeWiFi") == 0 &&
          strcmp(prof.psk, "SuperSecretPass99") == 0 &&
          prof.auth == SURFACE_WIFI_AUTH_WPA2);
    surface_wifi_store_wipe(&prof, sizeof prof);

    /* Tampering 1 bit in ciphertext fails GCM authentication cleanly. */
    blob_mem[48] ^= 0x01u;
    surface_wifi_store_init(&hooks);
    CHECK(surface_wifi_store_count() == 0u);
    blob_mem[48] ^= 0x01u; /* restore */

    /* Tampering 1 bit in GCM tag fails cleanly. */
    blob_mem[blob_len - 1u] ^= 0x80u;
    surface_wifi_store_init(&hooks);
    CHECK(surface_wifi_store_count() == 0u);
    blob_mem[blob_len - 1u] ^= 0x80u; /* restore */

    /* Different device ID cannot decrypt the stored blob. */
    dev_id_bytes[0] ^= 0xffu;
    surface_wifi_store_init(&hooks);
    CHECK(surface_wifi_store_count() == 0u);
    dev_id_bytes[0] ^= 0xffu; /* restore */
    surface_wifi_store_init(&hooks);
    CHECK(surface_wifi_store_count() == 1u);

    /* MRU ordering & 4-entry cap: saving 4 more evicts oldest ("HomeWiFi"). */
    CHECK(surface_wifi_store_save("CafeOpen", SURFACE_WIFI_AUTH_OPEN, "") == 0);
    CHECK(surface_wifi_store_save("LabWPA3", SURFACE_WIFI_AUTH_WPA3, "sae1234") == 0);
    CHECK(surface_wifi_store_save("Office5G", SURFACE_WIFI_AUTH_WPA2, "office-pass-1") == 0);
    CHECK(surface_wifi_store_count() == 4u);
    CHECK(surface_wifi_store_save("HotelNet", SURFACE_WIFI_AUTH_WPA2, "hotel-pass-2") == 0);
    CHECK(surface_wifi_store_count() == 4u);
    CHECK(surface_wifi_store_contains("HotelNet") == 1);
    CHECK(surface_wifi_store_contains("HomeWiFi") == 0);
    CHECK(surface_wifi_store_first_auto(&prof) == 0);
    CHECK(strcmp(prof.ssid, "HotelNet") == 0);

    /* Selective forget & wildcard forget. */
    CHECK(surface_wifi_store_forget("LabWPA3") == 0);
    CHECK(surface_wifi_store_count() == 3u && surface_wifi_store_contains("LabWPA3") == 0);
    surface_wifi_store_init(&hooks);
    CHECK(surface_wifi_store_count() == 3u && surface_wifi_store_contains("HotelNet") == 1);

    CHECK(surface_wifi_store_forget("*") == 0);
    CHECK(surface_wifi_store_count() == 0u);
    surface_wifi_store_init(&hooks);
    CHECK(surface_wifi_store_count() == 0u);

    /* Validation rejects invalid auth / short WPA2 password / open with password. */
    CHECK(surface_wifi_store_save("BadWPA2", SURFACE_WIFI_AUTH_WPA2, "short") != 0);
    CHECK(surface_wifi_store_save("BadOpen", SURFACE_WIFI_AUTH_OPEN, "nonempty") != 0);
    CHECK(surface_wifi_store_save("", SURFACE_WIFI_AUTH_OPEN, "") != 0);
}

/*---------------------------------------------------------------------------*/
/* TEST CASES                                                                */
/*---------------------------------------------------------------------------*/

int main(void)
{
    test_timezone();
    test_wifi_store();
    printf("test_timezone_wifi_store: %d/%d checks passed\n",
           checks - fails, checks);
    return fails ? 1 : 0;
}
