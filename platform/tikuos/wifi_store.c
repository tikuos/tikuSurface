/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * wifi_store.c - Wi-Fi credential storage
 *
 * Derives a 32-byte key from device identity and a per-record salt with
 * HMAC-SHA256. Protects the stored Wi-Fi profiles with AES-256-GCM.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "wifi_store.h"
#include <tikukits/crypto/gcm/tiku_kits_crypto_gcm.h>
#include <tikukits/crypto/hmac/tiku_kits_crypto_hmac.h>
#include <stdio.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

#define WIFI_STORE_MAGIC   0x54535731u /* "TSW1" */
#define WIFI_STORE_DEV_LEN 16u
#define WIFI_STORE_HDR_LEN 36u         /* magic(4) + ver(4) + salt(16) + nonce(12) */

/*---------------------------------------------------------------------------*/
/* PRIVATE TYPES                                                             */
/*---------------------------------------------------------------------------*/

typedef struct {
    uint32_t magic;
    uint8_t  version[4];
    uint8_t  salt[16];
    uint8_t  nonce[12];
    uint8_t  ciphertext[sizeof(surface_wifi_profile_t) * SURFACE_WIFI_STORE_MAX];
    uint8_t  tag[16];
} wifi_store_blob_t;

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

static surface_wifi_store_hooks_t store_hooks;
static surface_wifi_profile_t     profiles[SURFACE_WIFI_STORE_MAX];
static surface_wifi_profile_t     staged;
static wifi_store_blob_t          blob_scratch;
static uint8_t                    store_inited;

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

void surface_wifi_store_wipe(void *ptr, size_t len)
{
    volatile uint8_t *p = (volatile uint8_t *)ptr;
    while (len-- > 0u) {
        *p++ = 0u;
    }
}

int surface_wifi_auth_parse(const char *s, uint8_t *out_auth)
{
    if (s == NULL || out_auth == NULL) return -1;
    if (strcmp(s, "open") == 0) {
        *out_auth = SURFACE_WIFI_AUTH_OPEN;
        return 0;
    }
    if (strcmp(s, "wpa2") == 0) {
        *out_auth = SURFACE_WIFI_AUTH_WPA2;
        return 0;
    }
    if (strcmp(s, "wpa3") == 0) {
        *out_auth = SURFACE_WIFI_AUTH_WPA3;
        return 0;
    }
    return -1;
}

const char *surface_wifi_auth_name(uint8_t auth)
{
    if (auth == SURFACE_WIFI_AUTH_OPEN) return "open";
    if (auth == SURFACE_WIFI_AUTH_WPA3) return "wpa3";
    return "wpa2";
}

static int valid_fields(const char *ssid, uint8_t auth, const char *psk)
{
    size_t slen, plen;

    if (ssid == NULL) return 0;
    slen = strnlen(ssid, SURFACE_WIFI_SSID_MAX + 1u);
    plen = psk ? strnlen(psk, SURFACE_WIFI_PSK_MAX + 1u) : 0u;
    if (slen == 0u || slen > SURFACE_WIFI_SSID_MAX || plen > SURFACE_WIFI_PSK_MAX) {
        return 0;
    }
    if (auth == SURFACE_WIFI_AUTH_OPEN) {
        return plen == 0u;
    }
    if (auth == SURFACE_WIFI_AUTH_WPA2) {
        return plen >= 8u;
    }
    if (auth == SURFACE_WIFI_AUTH_WPA3) {
        return plen >= 1u;
    }
    return 0;
}

static int valid_profile(const surface_wifi_profile_t *p)
{
    if (p->valid == 0u) return 1;
    if (p->valid != 1u || p->reserved != 0u || p->auto_connect > 1u) return 0;
    if (p->ssid[SURFACE_WIFI_SSID_MAX] != '\0' ||
        p->psk[SURFACE_WIFI_PSK_MAX] != '\0') {
        return 0;
    }
    return valid_fields(p->ssid, p->auth, p->psk);
}

static int derive_device_key(const uint8_t salt[16], uint8_t key[32])
{
    static const char domain[] = "TSW1-wifi-key|";
    uint8_t dev[WIFI_STORE_DEV_LEN];
    uint8_t msg[sizeof domain - 1u + 16u];
    int rc;

    memset(dev, 0, sizeof dev);
    if (store_hooks.device_id == NULL ||
        store_hooks.device_id(dev, sizeof dev) != 0) {
        return -1;
    }
    memcpy(msg, domain, sizeof domain - 1u);
    memcpy(msg + sizeof domain - 1u, salt, 16u);
    rc = tiku_kits_crypto_hmac_sha256(dev, sizeof dev,
                                      msg, (uint16_t)sizeof msg, key);
    surface_wifi_store_wipe(dev, sizeof dev);
    surface_wifi_store_wipe(msg, sizeof msg);
    return rc == TIKU_KITS_CRYPTO_OK ? 0 : -1;
}

static int persist_profiles(void)
{
    uint8_t key[32];
    tiku_kits_crypto_gcm_ctx_t gcm;
    int rc = -1;

    if (store_hooks.persist_save == NULL || store_hooks.random_bytes == NULL) {
        return 0;
    }
    memset(&blob_scratch, 0, sizeof blob_scratch);
    memset(key, 0, sizeof key);
    memset(&gcm, 0, sizeof gcm);

    blob_scratch.magic = WIFI_STORE_MAGIC;
    memcpy(blob_scratch.version, "TSW1", 4u);
    if (store_hooks.random_bytes(blob_scratch.salt, sizeof blob_scratch.salt) == 0 &&
        store_hooks.random_bytes(blob_scratch.nonce, sizeof blob_scratch.nonce) == 0 &&
        derive_device_key(blob_scratch.salt, key) == 0 &&
        tiku_kits_crypto_gcm_init256(&gcm, key) == TIKU_KITS_CRYPTO_OK &&
        tiku_kits_crypto_gcm_encrypt(&gcm, blob_scratch.nonce,
                                     (const uint8_t *)&blob_scratch,
                                     WIFI_STORE_HDR_LEN,
                                     (const uint8_t *)profiles,
                                     (uint16_t)sizeof profiles,
                                     blob_scratch.ciphertext,
                                     blob_scratch.tag) == TIKU_KITS_CRYPTO_OK) {
        rc = store_hooks.persist_save((const uint8_t *)&blob_scratch,
                                      sizeof blob_scratch);
    }

    surface_wifi_store_wipe(key, sizeof key);
    surface_wifi_store_wipe(&gcm, sizeof gcm);
    surface_wifi_store_wipe(&blob_scratch, sizeof blob_scratch);
    return rc;
}

static void load_profiles(void)
{
    surface_wifi_profile_t tmp[SURFACE_WIFI_STORE_MAX];
    uint8_t key[32];
    tiku_kits_crypto_gcm_ctx_t gcm;
    size_t got = 0u;
    int ok = 0;

    surface_wifi_store_wipe(profiles, sizeof profiles);
    if (store_hooks.persist_load == NULL) return;

    memset(&blob_scratch, 0, sizeof blob_scratch);
    memset(tmp, 0, sizeof tmp);
    memset(key, 0, sizeof key);
    memset(&gcm, 0, sizeof gcm);

    if (store_hooks.persist_load((uint8_t *)&blob_scratch,
                                 sizeof blob_scratch, &got) == 0 &&
        got == sizeof blob_scratch &&
        blob_scratch.magic == WIFI_STORE_MAGIC &&
        memcmp(blob_scratch.version, "TSW1", 4u) == 0 &&
        derive_device_key(blob_scratch.salt, key) == 0 &&
        tiku_kits_crypto_gcm_init256(&gcm, key) == TIKU_KITS_CRYPTO_OK &&
        tiku_kits_crypto_gcm_decrypt(&gcm, blob_scratch.nonce,
                                     (const uint8_t *)&blob_scratch,
                                     WIFI_STORE_HDR_LEN,
                                     blob_scratch.ciphertext,
                                     (uint16_t)sizeof tmp,
                                     blob_scratch.tag,
                                     (uint8_t *)tmp) == TIKU_KITS_CRYPTO_OK) {
        ok = 1;
        for (size_t i = 0u; i < SURFACE_WIFI_STORE_MAX; i++) {
            if (!valid_profile(&tmp[i])) {
                ok = 0;
                break;
            }
        }
    }
    if (ok) {
        memcpy(profiles, tmp, sizeof profiles);
    }

    surface_wifi_store_wipe(tmp, sizeof tmp);
    surface_wifi_store_wipe(key, sizeof key);
    surface_wifi_store_wipe(&gcm, sizeof gcm);
    surface_wifi_store_wipe(&blob_scratch, sizeof blob_scratch);
}

void surface_wifi_store_reset(void)
{
    memset(&store_hooks, 0, sizeof store_hooks);
    surface_wifi_store_wipe(profiles, sizeof profiles);
    surface_wifi_store_wipe(&staged, sizeof staged);
    store_inited = 1u;
}

void surface_wifi_store_init(const surface_wifi_store_hooks_t *hooks)
{
    memset(&store_hooks, 0, sizeof store_hooks);
    if (hooks != NULL) {
        store_hooks = *hooks;
    }
    surface_wifi_store_wipe(&staged, sizeof staged);
    load_profiles();
    store_inited = 1u;
}

int surface_wifi_store_stage(const char *ssid, uint8_t auth, const char *psk)
{
    if (!valid_fields(ssid, auth, psk)) return -1;
    surface_wifi_store_wipe(&staged, sizeof staged);
    staged.valid = 1u;
    staged.auth = auth;
    staged.auto_connect = 1u;
    snprintf(staged.ssid, sizeof staged.ssid, "%s", ssid);
    if (psk != NULL && psk[0] != '\0') {
        snprintf(staged.psk, sizeof staged.psk, "%s", psk);
    }
    return 0;
}

int surface_wifi_store_has_staged(void)
{
    return staged.valid != 0u;
}

void surface_wifi_store_clear_staged(void)
{
    surface_wifi_store_wipe(&staged, sizeof staged);
}

int surface_wifi_store_save(const char *ssid, uint8_t auth, const char *psk)
{
    surface_wifi_profile_t next[SURFACE_WIFI_STORE_MAX];
    size_t dst = 1u;
    int rc;

    if (!valid_fields(ssid, auth, psk)) return -1;
    if (!store_inited) store_inited = 1u;

    memset(next, 0, sizeof next);
    next[0].valid = 1u;
    next[0].auth = auth;
    next[0].auto_connect = 1u;
    snprintf(next[0].ssid, sizeof next[0].ssid, "%s", ssid);
    if (psk != NULL && psk[0] != '\0') {
        snprintf(next[0].psk, sizeof next[0].psk, "%s", psk);
    }

    /* Keep existing distinct profiles in MRU order up to capacity. */
    for (size_t i = 0u; i < SURFACE_WIFI_STORE_MAX && dst < SURFACE_WIFI_STORE_MAX; i++) {
        if (!profiles[i].valid) continue;
        if (strcmp(profiles[i].ssid, ssid) == 0) continue;
        next[dst++] = profiles[i];
    }

    memcpy(profiles, next, sizeof profiles);
    surface_wifi_store_wipe(next, sizeof next);
    rc = persist_profiles();
    return rc;
}

int surface_wifi_store_commit_staged(const char *joined_ssid)
{
    int rc;

    if (!staged.valid) return 0;
    if (joined_ssid == NULL || strcmp(staged.ssid, joined_ssid) != 0) {
        return 0;
    }
    rc = surface_wifi_store_save(staged.ssid, staged.auth, staged.psk);
    surface_wifi_store_clear_staged();
    return rc;
}

int surface_wifi_store_forget(const char *ssid)
{
    surface_wifi_profile_t next[SURFACE_WIFI_STORE_MAX];
    size_t dst = 0u;
    int removed = 0;

    if (ssid == NULL || ssid[0] == '\0') return -1;
    if (staged.valid && (strcmp(ssid, "*") == 0 || strcmp(staged.ssid, ssid) == 0)) {
        surface_wifi_store_clear_staged();
    }
    memset(next, 0, sizeof next);
    if (strcmp(ssid, "*") == 0) {
        for (size_t i = 0u; i < SURFACE_WIFI_STORE_MAX; i++) {
            if (profiles[i].valid) removed = 1;
        }
    } else {
        for (size_t i = 0u; i < SURFACE_WIFI_STORE_MAX; i++) {
            if (!profiles[i].valid) continue;
            if (strcmp(profiles[i].ssid, ssid) == 0) {
                removed = 1;
                continue;
            }
            next[dst++] = profiles[i];
        }
    }
    memcpy(profiles, next, sizeof profiles);
    surface_wifi_store_wipe(next, sizeof next);
    if (!removed) return 0;
    return persist_profiles();
}

size_t surface_wifi_store_count(void)
{
    size_t n = 0u;
    for (size_t i = 0u; i < SURFACE_WIFI_STORE_MAX; i++) {
        if (profiles[i].valid) n++;
    }
    return n;
}

int surface_wifi_store_contains(const char *ssid)
{
    if (ssid == NULL || ssid[0] == '\0') return 0;
    for (size_t i = 0u; i < SURFACE_WIFI_STORE_MAX; i++) {
        if (profiles[i].valid && strcmp(profiles[i].ssid, ssid) == 0) {
            return 1;
        }
    }
    return 0;
}

int surface_wifi_store_lookup(const char *ssid, surface_wifi_profile_t *out)
{
    if (ssid == NULL || out == NULL) return -1;
    for (size_t i = 0u; i < SURFACE_WIFI_STORE_MAX; i++) {
        if (profiles[i].valid && strcmp(profiles[i].ssid, ssid) == 0) {
            *out = profiles[i];
            return 0;
        }
    }
    return -1;
}

int surface_wifi_store_first_auto(surface_wifi_profile_t *out)
{
    if (out == NULL) return -1;
    for (size_t i = 0u; i < SURFACE_WIFI_STORE_MAX; i++) {
        if (profiles[i].valid && profiles[i].auto_connect) {
            *out = profiles[i];
            return 0;
        }
    }
    return -1;
}

int surface_wifi_store_list(char *out, size_t cap)
{
    size_t pos = 0u;

    if (out == NULL || cap == 0u) return -1;
    out[0] = '\0';
    for (size_t i = 0u; i < SURFACE_WIFI_STORE_MAX; i++) {
        int n;
        if (!profiles[i].valid) continue;
        n = snprintf(out + pos, cap - pos, "%s\t%s\n",
                     profiles[i].ssid, surface_wifi_auth_name(profiles[i].auth));
        if (n <= 0 || pos + (size_t)n >= cap) break;
        pos += (size_t)n;
    }
    return (int)pos;
}
