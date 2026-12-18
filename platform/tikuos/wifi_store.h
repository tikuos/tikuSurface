/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * wifi_store.h - Remembered Wi-Fi networks
 *
 * Keeps up to four profiles in /data in order of recent use. A join stages
 * credentials until the matching network is ready.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_TIKUOS_WIFI_STORE_H
#define SURFACE_TIKUOS_WIFI_STORE_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include <stddef.h>
#include <stdint.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS AND MACROS                                                      */
/*---------------------------------------------------------------------------*/

#define SURFACE_WIFI_STORE_MAX      4u
#define SURFACE_WIFI_SSID_MAX      32u
#define SURFACE_WIFI_PSK_MAX       64u

/*---------------------------------------------------------------------------*/
/* TYPES                                                                     */
/*---------------------------------------------------------------------------*/

enum {
    SURFACE_WIFI_AUTH_OPEN = 0u,
    SURFACE_WIFI_AUTH_WPA2 = 1u,
    SURFACE_WIFI_AUTH_WPA3 = 2u
};

typedef struct {
    uint8_t valid;
    uint8_t auth;
    uint8_t auto_connect;
    uint8_t reserved;
    char    ssid[SURFACE_WIFI_SSID_MAX + 1u];
    char    psk[SURFACE_WIFI_PSK_MAX + 1u];
} surface_wifi_profile_t;

typedef struct {
    int (*persist_save)(const uint8_t *buf, size_t len);
    int (*persist_load)(uint8_t *buf, size_t cap, size_t *out_len);
    int (*device_id)(uint8_t *out, size_t len);
    int (*random_bytes)(uint8_t *out, size_t len);
} surface_wifi_store_hooks_t;

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

void surface_wifi_store_wipe(void *ptr, size_t len);
void surface_wifi_store_reset(void);
void surface_wifi_store_init(const surface_wifi_store_hooks_t *hooks);

/* Parse auth string ("open", "wpa2", "wpa3") to SURFACE_WIFI_AUTH_*. */
int surface_wifi_auth_parse(const char *s, uint8_t *out_auth);
const char *surface_wifi_auth_name(uint8_t auth);

/* Stage credentials in RAM while joining; commit to flash only once ready. */
int surface_wifi_store_stage(const char *ssid, uint8_t auth, const char *psk);
int surface_wifi_store_has_staged(void);
void surface_wifi_store_clear_staged(void);
int surface_wifi_store_commit_staged(const char *joined_ssid);

/* Direct save/forget/query APIs (kernel context only for lookup). */
int surface_wifi_store_save(const char *ssid, uint8_t auth, const char *psk);
int surface_wifi_store_forget(const char *ssid);
size_t surface_wifi_store_count(void);
int surface_wifi_store_contains(const char *ssid);
int surface_wifi_store_lookup(const char *ssid, surface_wifi_profile_t *out);
int surface_wifi_store_first_auto(surface_wifi_profile_t *out);

/* Format saved SSIDs and auth types without exposing passwords. */
int surface_wifi_store_list(char *out, size_t cap);

#endif
