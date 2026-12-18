/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * network_preferences.h - Network settings and tray interface
 *
 * Shares network observations and controls between Settings and the desktop
 * tray.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_NETWORK_PREFERENCES_H
#define SURFACE_NETWORK_PREFERENCES_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "tiku_app.h"
#include <stddef.h>
#include <stdint.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS AND MACROS                                                      */
/*---------------------------------------------------------------------------*/

/** Capability bits parsed from /sys/net/capabilities/<id>. */
#define SURFACE_NET_CAP_STATIC        (1u << 0)
#define SURFACE_NET_CAP_DHCP          (1u << 1)
#define SURFACE_NET_CAP_WIFI_SCAN     (1u << 2)
#define SURFACE_NET_CAP_WIFI_OPEN     (1u << 3)
#define SURFACE_NET_CAP_WIFI_WPA2     (1u << 4)
#define SURFACE_NET_CAP_WIFI_WPA3     (1u << 5)
#define SURFACE_NET_CAP_WIFI_VAULT    (1u << 6)
#define SURFACE_NET_CAP_WIFI_AP       (1u << 7)
#define SURFACE_NET_CAP_LINK_COUNTERS (1u << 8)
#define SURFACE_NET_CAP_DHCP_RENEW    (1u << 9)

#define SURFACE_NET_TRANSPORTS_MAX 4u
#define SURFACE_NET_SCAN_MAX       16u
#define SURFACE_NET_SAVED_MAX      4u

/*---------------------------------------------------------------------------*/
/* TYPES                                                                     */
/*---------------------------------------------------------------------------*/

/** Per-transport staged/committed view read from /sys/net/config/<id>. */
typedef struct {
    char     id[16];
    uint32_t caps;
    char     mode[12];
    char     address[20];
    char     netmask[20];
    char     gateway[20];
    char     dns[20];
} surface_net_transport_view_t;

/** One parsed Wi-Fi scan row from /sys/net/wifi/scan_results/N. */
typedef struct {
    char ssid[33];
    char auth[16];
    char bssid[20];
    int  rssi;
    int  channel;
} surface_net_scan_entry_t;

/** Coherent snapshot shared by Network Preferences and the Deskbar tray. */
typedef struct {
    int                          available;
    uint32_t                     generation;
    unsigned                     transport_count;
    surface_net_transport_view_t transports[SURFACE_NET_TRANSPORTS_MAX];
    char                         active[16];
    char                         target[16];
    char                         state[16];
    char                         last_error[64];

    char                         ip_addr[20];
    char                         ip_netmask[20];
    char                         ip_gateway[20];
    char                         ip_link[24];

    int                          has_dns;
    char                         dns_state[16];
    char                         dns_default[20];
    char                         dns_override[20];

    int                          has_dhcp;
    char                         dhcp_state[16];
    uint32_t                     dhcp_lease_s;

    int                          has_wifi;
    int                          wifi_power;
    char                         wifi_state[20];
    char                         wifi_ssid[33];
    int                          wifi_rssi;
    char                         wifi_mac[20];
    char                         wifi_saved[64];
    char                         wifi_lifetime[80];
    uint32_t                     wifi_scan_gen;
    unsigned                     wifi_scan_count;
    surface_net_scan_entry_t     wifi_scans[SURFACE_NET_SCAN_MAX];

    int                          has_vault;
    char                         vault_state[16];

    int                          has_saved_store;
    unsigned                     wifi_saved_count;
    char                         wifi_saved_ssids[SURFACE_NET_SAVED_MAX][33];

    int                          has_slip;
    int                          slip_active;
    uint32_t                     slip_baud;
    uint32_t                     slip_tx_pkts;
    uint32_t                     slip_rx_pkts;
    uint32_t                     slip_rx_err;
    uint32_t                     slip_tx_drops;

    int                          has_ntp;
    char                         ntp_state[16];
    char                         ntp_server[48];
    uint32_t                     ntp_last_sync;
    char                         ntp_last_error[48];
} surface_net_snapshot_t;

/** @brief Embedded Network Preferences application descriptor. */
extern const tiku_app_descriptor_t surface_network_prefs_app;

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/** @brief Read a generation-consistent snapshot passively from /sys/net.
 *  @return 0 on coherent read (available=0 if networking is absent), -1 on
 *          retry exhaustion or invalid @p out. */
int surface_net_snapshot_read(surface_net_snapshot_t *out);

/** @brief Force the next tray/window check to refresh from /sys/net. */
void surface_net_snapshot_invalidate(void);

/** @brief Register the built-in HVIF Wi-Fi icons (wifi_connected, wifi_idle,
 *         wifi_off) once with the desktop icon cache. */
void surface_net_icons_init(void);

/** @brief Query the Deskbar network tray icon state using the shared snapshot.
 *  Sets *@p available to 0 when /sys/net/enabled is absent or 0. */
void surface_net_tray_status(int *available, char *icon, size_t icon_cap,
                             char *tip, size_t tip_cap);

/** @brief Deterministic variant of surface_net_tray_status() using @p now_us. */
void surface_net_tray_status_at(int64_t now_us, int *available, char *icon,
                                size_t icon_cap, char *tip, size_t tip_cap);

#endif
