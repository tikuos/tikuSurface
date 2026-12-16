/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * network_preferences.c - board-independent Network Preferences and tray view.
 *
 * Reads /sys/net passively with generation-consistency checks, shares one
 * cached snapshot with the Deskbar tray indicator, and submits all control
 * mutations through surface_os_net_write().  UI controls are driven solely by
 * /sys/net/transports and /sys/net/capabilities/<id>.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "network_preferences.h"
#include "bridge_os.h"
#include "wifi_icons.h"
#include "tiku_dialog.h"
#include "tiku_field.h"
#include "tiku_field_event.h"
#include "tiku_font.h"
#include "tiku_gfx.h"
#include "tiku_icons.h"
#include "tiku_iconpaint.h"
#include "tiku_list.h"
#include "tiku_msg.h"
#include "tiku_posix.h"
#include "tiku_remote.h"
#include "tiku_scroll.h"
#include "tiku_text_layout_paint.h"
#include "tiku_ui.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define NET_WIN_W          520
#define NET_WIN_H          396
#define NET_PAD            12
#define NET_ROW_H          32
#define NET_BAR_W          18
#define NET_BTN_H          34
#define NET_TAB_H          26
#define NET_POLL_US        250000
#define NET_TRAY_POLL_US   500000
#define NET_DEBOUNCE_US    200000
#define NET_SCAN_TMO_US    15000000LL
#define NET_DBLTAP_US      500000LL

static int wifi_icons_ready;

void surface_net_icons_init(void)
{
    if (wifi_icons_ready) return;
    wifi_icons_ready = 1;
    (void)tiku_icons_add("wifi_connected", surface_icon_wifi_connected,
                         sizeof surface_icon_wifi_connected);
    (void)tiku_icons_add("wifi_idle", surface_icon_wifi_idle,
                         sizeof surface_icon_wifi_idle);
    (void)tiku_icons_add("wifi_off", surface_icon_wifi_off,
                         sizeof surface_icon_wifi_off);
}

/*---------------------------------------------------------------------------*/
/* SHARED SNAPSHOT AND PASSIVE VFS READER                                    */
/*---------------------------------------------------------------------------*/

static surface_net_snapshot_t shared_snap;
static int shared_valid;
static int64_t shared_stamp_us;

static void secure_zero(void *ptr, size_t len)
{
    volatile uint8_t *p = ptr;
    while (len-- > 0u) *p++ = 0u;
}

static void trim_ws(char *s)
{
    size_t n = strlen(s);
    while (n > 0u && (s[n - 1u] == '\n' || s[n - 1u] == '\r' ||
                      s[n - 1u] == ' ' || s[n - 1u] == '\t')) {
        s[--n] = '\0';
    }
}

/* Passive single-file read via compat/posix O_RDONLY; returns bytes or -1. */
static int vfs_read_str(const char *path, char *out, size_t cap)
{
    int fd;
    size_t total = 0u;

    if (out == NULL || cap == 0u) return -1;
    out[0] = '\0';
    fd = tiku_posix_open(path, O_RDONLY);
    if (fd < 0) return -1;
    while (total + 1u < cap) {
        ssize_t r = tiku_posix_read(fd, out + total, cap - 1u - total);
        if (r <= 0) break;
        total += (size_t)r;
    }
    (void)tiku_posix_close(fd);
    out[total] = '\0';
    trim_ws(out);
    return (int)total;
}

static int vfs_read_u32(const char *path, uint32_t *out)
{
    char buf[32];
    char *end = NULL;
    unsigned long v;

    if (vfs_read_str(path, buf, sizeof buf) < 0 || buf[0] == '\0') return -1;
    v = strtoul(buf, &end, 10);
    if (end == buf || *end != '\0') return -1;
    *out = (uint32_t)v;
    return 0;
}

static uint32_t parse_caps(const char *text)
{
    uint32_t caps = 0u;
    const char *p = text;

    while (*p != '\0') {
        char tok[32];
        size_t n = 0u;
        while (*p == ' ' || *p == '\t' || *p == ',' || *p == '\n' || *p == '\r') p++;
        while (*p != '\0' && *p != ' ' && *p != '\t' && *p != ',' &&
               *p != '\n' && *p != '\r') {
            if (n + 1u < sizeof tok) tok[n++] = *p;
            p++;
        }
        tok[n] = '\0';
        if (n == 0u) continue;
        char *eq = strchr(tok, '=');
        if (eq != NULL) {
            *eq = '\0';
            if (strcmp(eq + 1, "1") != 0) continue;
            if (!strcmp(tok, "static")) caps |= SURFACE_NET_CAP_STATIC;
            else if (!strcmp(tok, "dhcp")) caps |= SURFACE_NET_CAP_DHCP;
            else if (!strcmp(tok, "dhcp_renew")) caps |= SURFACE_NET_CAP_DHCP_RENEW;
            else if (!strcmp(tok, "scan") || !strcmp(tok, "wifi_scan")) {
                caps |= SURFACE_NET_CAP_WIFI_SCAN;
            } else if (!strcmp(tok, "open") || !strcmp(tok, "wifi_open")) {
                caps |= SURFACE_NET_CAP_WIFI_OPEN;
            } else if (!strcmp(tok, "wpa2") || !strcmp(tok, "wifi_wpa2")) {
                caps |= SURFACE_NET_CAP_WIFI_WPA2;
            } else if (!strcmp(tok, "wpa3") || !strcmp(tok, "wifi_wpa3")) {
                caps |= SURFACE_NET_CAP_WIFI_WPA3;
            } else if (!strcmp(tok, "vault") || !strcmp(tok, "wifi_vault")) {
                caps |= SURFACE_NET_CAP_WIFI_VAULT;
            } else if (!strcmp(tok, "ap") || !strcmp(tok, "wifi_ap")) {
                caps |= SURFACE_NET_CAP_WIFI_AP;
            } else if (!strcmp(tok, "counters") || !strcmp(tok, "link_counters")) {
                caps |= SURFACE_NET_CAP_LINK_COUNTERS;
            }
            continue;
        }
        if (!strcmp(tok, "static")) caps |= SURFACE_NET_CAP_STATIC;
        else if (!strcmp(tok, "dhcp")) caps |= SURFACE_NET_CAP_DHCP;
        else if (!strcmp(tok, "wifi_scan")) caps |= SURFACE_NET_CAP_WIFI_SCAN;
        else if (!strcmp(tok, "wifi_open")) caps |= SURFACE_NET_CAP_WIFI_OPEN;
        else if (!strcmp(tok, "wifi_wpa2")) caps |= SURFACE_NET_CAP_WIFI_WPA2;
        else if (!strcmp(tok, "wifi_wpa3")) caps |= SURFACE_NET_CAP_WIFI_WPA3;
        else if (!strcmp(tok, "wifi_vault")) caps |= SURFACE_NET_CAP_WIFI_VAULT;
        else if (!strcmp(tok, "wifi_ap")) caps |= SURFACE_NET_CAP_WIFI_AP;
        else if (!strcmp(tok, "link_counters")) caps |= SURFACE_NET_CAP_LINK_COUNTERS;
        else if (!strcmp(tok, "dhcp_renew")) caps |= SURFACE_NET_CAP_DHCP_RENEW;
    }
    return caps;
}

static void parse_scan_row(const char *line, surface_net_scan_entry_t *e)
{
    char copy[160];
    char *fields[5];
    unsigned nf = 0u;
    char *p;

    memset(e, 0, sizeof *e);
    snprintf(copy, sizeof copy, "%s", line);
    p = copy;
    if (strchr(copy, '\t') != NULL) {
        while (nf < 5u && p != NULL) {
            char *sep = strchr(p, '\t');
            if (sep != NULL) *sep++ = '\0';
            fields[nf++] = p;
            p = sep;
        }
        if (nf >= 1u) snprintf(e->ssid, sizeof e->ssid, "%s", fields[0]);
        if (nf >= 2u) e->rssi = atoi(fields[1]);
        if (nf >= 3u) e->channel = atoi(fields[2]);
        if (nf >= 4u) snprintf(e->auth, sizeof e->auth, "%s", fields[3]);
        if (nf >= 5u) snprintf(e->bssid, sizeof e->bssid, "%s", fields[4]);
    } else if (strstr(copy, "ssid=") != NULL && strstr(copy, "channel=") != NULL) {
        char *sp = strchr(copy, ' ');
        if (sp != NULL) {
            *sp = '\0';
            snprintf(e->bssid, sizeof e->bssid, "%.*s",
                     (int)(sizeof e->bssid - 1u), copy);
            p = sp + 1;
        }
        char *ch = strstr(p, "channel=");
        if (ch != NULL) e->channel = atoi(ch + 8);
        char *rs = strstr(p, "rssi_dbm=");
        if (rs != NULL) e->rssi = atoi(rs + 9);
        char *au = strstr(p, "auth=");
        if (au != NULL) {
            au += 5;
            size_t n = 0u;
            while (au[n] != '\0' && au[n] != ' ' && n + 1u < sizeof e->auth) {
                e->auth[n] = au[n];
                n++;
            }
            e->auth[n] = '\0';
        }
        char *ss = strstr(p, "ssid=");
        if (ss != NULL) {
            snprintf(e->ssid, sizeof e->ssid, "%.*s",
                     (int)(sizeof e->ssid - 1u), ss + 5);
        }
    } else {
        while (nf < 4u && *p != '\0') {
            while (*p == ' ') p++;
            if (*p == '\0') break;
            fields[nf++] = p;
            while (*p != '\0' && *p != ' ') p++;
            if (*p == ' ') *p++ = '\0';
        }
        if (nf >= 1u) snprintf(e->ssid, sizeof e->ssid, "%s", fields[0]);
        if (nf >= 2u) e->rssi = atoi(fields[1]);
        if (nf >= 3u) e->channel = atoi(fields[2]);
        if (nf >= 4u) snprintf(e->auth, sizeof e->auth, "%s", fields[3]);
    }
}

static int snapshot_read_once(surface_net_snapshot_t *out)
{
    char buf[160];
    char path[72];
    uint32_t g0 = 0u, g1 = 0u, v = 0u;
    int has_gen = 0;

    memset(out, 0, sizeof *out);
    if (vfs_read_str("/sys/net/enabled", buf, sizeof buf) < 0 ||
        strcmp(buf, "1") != 0) {
        out->available = 0;
        return 0;
    }
    out->available = 1;
    has_gen = (vfs_read_u32("/sys/net/generation", &g0) == 0);
    out->generation = g0;

    if (vfs_read_str("/sys/net/transports", buf, sizeof buf) >= 0) {
        const char *p = buf;
        while (*p != '\0' && out->transport_count < SURFACE_NET_TRANSPORTS_MAX) {
            surface_net_transport_view_t *tv = &out->transports[out->transport_count];
            size_t n = 0u;
            while (*p == '\n' || *p == '\r' || *p == ' ') p++;
            while (*p != '\0' && *p != '\n' && *p != '\r' && *p != ' ') {
                if (n + 1u < sizeof tv->id) tv->id[n++] = *p;
                p++;
            }
            tv->id[n] = '\0';
            if (n > 0u) out->transport_count++;
        }
    }

    for (unsigned i = 0u; i < out->transport_count; i++) {
        surface_net_transport_view_t *tv = &out->transports[i];
        snprintf(path, sizeof path, "/sys/net/capabilities/%s", tv->id);
        if (vfs_read_str(path, buf, sizeof buf) >= 0) tv->caps = parse_caps(buf);
        snprintf(path, sizeof path, "/sys/net/config/%s/mode", tv->id);
        (void)vfs_read_str(path, tv->mode, sizeof tv->mode);
        snprintf(path, sizeof path, "/sys/net/config/%s/address", tv->id);
        (void)vfs_read_str(path, tv->address, sizeof tv->address);
        snprintf(path, sizeof path, "/sys/net/config/%s/netmask", tv->id);
        (void)vfs_read_str(path, tv->netmask, sizeof tv->netmask);
        snprintf(path, sizeof path, "/sys/net/config/%s/gateway", tv->id);
        (void)vfs_read_str(path, tv->gateway, sizeof tv->gateway);
        snprintf(path, sizeof path, "/sys/net/config/%s/dns", tv->id);
        (void)vfs_read_str(path, tv->dns, sizeof tv->dns);
    }

    (void)vfs_read_str("/sys/net/active", out->active, sizeof out->active);
    (void)vfs_read_str("/sys/net/target", out->target, sizeof out->target);
    (void)vfs_read_str("/sys/net/state", out->state, sizeof out->state);
    (void)vfs_read_str("/sys/net/last_error", out->last_error, sizeof out->last_error);

    (void)vfs_read_str("/sys/net/ipv4/address", out->ip_addr, sizeof out->ip_addr);
    (void)vfs_read_str("/sys/net/ipv4/netmask", out->ip_netmask, sizeof out->ip_netmask);
    (void)vfs_read_str("/sys/net/ipv4/gateway", out->ip_gateway, sizeof out->ip_gateway);
    (void)vfs_read_str("/sys/net/ipv4/link", out->ip_link, sizeof out->ip_link);

    if (vfs_read_str("/sys/net/dns/default_server", out->dns_default,
                     sizeof out->dns_default) >= 0) {
        out->has_dns = 1;
        (void)vfs_read_str("/sys/net/dns/state", out->dns_state, sizeof out->dns_state);
        (void)vfs_read_str("/sys/net/dns/override", out->dns_override,
                           sizeof out->dns_override);
    }

    if (vfs_read_str("/sys/net/dhcp/state", out->dhcp_state,
                     sizeof out->dhcp_state) >= 0) {
        out->has_dhcp = 1;
        if (vfs_read_u32("/sys/net/dhcp/lease_seconds", &v) == 0) {
            out->dhcp_lease_s = v;
        }
    }

    if (vfs_read_str("/sys/net/wifi/state", out->wifi_state,
                     sizeof out->wifi_state) >= 0) {
        out->has_wifi = 1;
        if (vfs_read_u32("/sys/net/wifi/power", &v) == 0) out->wifi_power = (v != 0u);
        (void)vfs_read_str("/sys/net/wifi/ssid", out->wifi_ssid, sizeof out->wifi_ssid);
        if (vfs_read_str("/sys/net/wifi/rssi_dbm", buf, sizeof buf) >= 0 && buf[0]) {
            out->wifi_rssi = atoi(buf);
        }
        (void)vfs_read_str("/sys/net/wifi/mac", out->wifi_mac, sizeof out->wifi_mac);
        (void)vfs_read_str("/sys/net/wifi/saved", out->wifi_saved, sizeof out->wifi_saved);
        (void)vfs_read_str("/sys/net/wifi/profile_lifetime", out->wifi_lifetime,
                           sizeof out->wifi_lifetime);
        if (vfs_read_u32("/sys/net/wifi/scan_generation", &v) == 0) {
            out->wifi_scan_gen = v;
        }
        if (vfs_read_u32("/sys/net/wifi/scan_count", &v) == 0) {
            unsigned n = v > SURFACE_NET_SCAN_MAX ? SURFACE_NET_SCAN_MAX : (unsigned)v;
            for (unsigned i = 0u; i < n; i++) {
                snprintf(path, sizeof path, "/sys/net/wifi/scan_results/%u", i);
                if (vfs_read_str(path, buf, sizeof buf) >= 0 && buf[0] != '\0') {
                    parse_scan_row(buf, &out->wifi_scans[out->wifi_scan_count++]);
                }
            }
            /* Sort scanned networks by strongest signal first (stable). */
            for (unsigned i = 1u; i < out->wifi_scan_count; i++) {
                surface_net_scan_entry_t key = out->wifi_scans[i];
                unsigned j = i;
                while (j > 0u && out->wifi_scans[j - 1u].rssi < key.rssi) {
                    out->wifi_scans[j] = out->wifi_scans[j - 1u];
                    j--;
                }
                out->wifi_scans[j] = key;
            }
        }
        if (vfs_read_str("/sys/net/wifi/vault/state", out->vault_state,
                         sizeof out->vault_state) >= 0) {
            out->has_vault = 1;
        }
        if (vfs_read_str("/surface/net/saved_wifi", buf, sizeof buf) >= 0) {
            const char *p = buf;
            out->has_saved_store = 1;
            while (*p != '\0' && out->wifi_saved_count < SURFACE_NET_SAVED_MAX) {
                char row[48];
                size_t n = 0u;
                char *tab;
                while (*p == '\n' || *p == '\r') p++;
                while (*p != '\0' && *p != '\n' && *p != '\r') {
                    if (n + 1u < sizeof row) row[n++] = *p;
                    p++;
                }
                row[n] = '\0';
                tab = strchr(row, '\t');
                if (tab != NULL) *tab = '\0';
                if (row[0] != '\0') {
                    snprintf(out->wifi_saved_ssids[out->wifi_saved_count++],
                             sizeof out->wifi_saved_ssids[0], "%.*s",
                             (int)(sizeof out->wifi_saved_ssids[0] - 1u), row);
                }
            }
        }
    }

    if (vfs_read_u32("/sys/net/slip/active", &v) == 0) {
        out->has_slip = 1;
        out->slip_active = (v != 0u);
        if (vfs_read_u32("/sys/net/slip/baud", &v) == 0) out->slip_baud = v;
        if (vfs_read_u32("/sys/net/slip/tx_pkts", &v) == 0) out->slip_tx_pkts = v;
        if (vfs_read_u32("/sys/net/slip/rx_pkts", &v) == 0) out->slip_rx_pkts = v;
        if (vfs_read_u32("/sys/net/slip/rx_err", &v) == 0) out->slip_rx_err = v;
        if (vfs_read_u32("/sys/net/slip/tx_drops", &v) == 0) out->slip_tx_drops = v;
    }

    if (vfs_read_str("/sys/net/ntp/state", out->ntp_state,
                     sizeof out->ntp_state) >= 0) {
        out->has_ntp = 1;
        (void)vfs_read_str("/sys/net/ntp/server", out->ntp_server,
                           sizeof out->ntp_server);
        if (vfs_read_u32("/sys/net/ntp/last_sync", &v) == 0) out->ntp_last_sync = v;
        (void)vfs_read_str("/sys/net/ntp/last_error", out->ntp_last_error,
                           sizeof out->ntp_last_error);
    }

    if (has_gen && vfs_read_u32("/sys/net/generation", &g1) == 0 && g1 != g0) {
        return 1;
    }
    return 0;
}

int surface_net_snapshot_read(surface_net_snapshot_t *out)
{
    if (out == NULL) return -1;
    for (unsigned attempt = 0u; attempt < 3u; attempt++) {
        int rc = snapshot_read_once(out);
        if (rc == 0) {
            shared_snap = *out;
            shared_valid = 1;
            return 0;
        }
    }
    return -1;
}

void surface_net_snapshot_invalidate(void)
{
    shared_valid = 0;
}

static int64_t monotonic_us(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (int64_t)ts.tv_sec * 1000000LL + (int64_t)ts.tv_nsec / 1000LL;
}

static int snap_has_wifi(const surface_net_snapshot_t *s)
{
    if (s->has_wifi) return 1;
    for (unsigned i = 0u; i < s->transport_count; i++) {
        if ((s->transports[i].caps & (SURFACE_NET_CAP_WIFI_SCAN |
                                      SURFACE_NET_CAP_WIFI_OPEN |
                                      SURFACE_NET_CAP_WIFI_WPA2 |
                                      SURFACE_NET_CAP_WIFI_WPA3)) != 0u) {
            return 1;
        }
    }
    return 0;
}

static const char *snap_wifi_icon(const surface_net_snapshot_t *s)
{
    if (!snap_has_wifi(s)) return "section_radio";
    if (!strcmp(s->state, "ready")) return "wifi_connected";
    if (!strcmp(s->state, "idle") || !strcmp(s->state, "starting") ||
        !strcmp(s->state, "joining") || !strcmp(s->state, "acquiring")) {
        return "wifi_idle";
    }
    return "wifi_off";
}

void surface_net_tray_status_at(int64_t now_us, int *available, char *icon,
                                size_t icon_cap, char *tip, size_t tip_cap)
{
    surface_net_icons_init();
    if (!shared_valid || now_us - shared_stamp_us >= NET_TRAY_POLL_US ||
        now_us < shared_stamp_us) {
        surface_net_snapshot_t tmp;
        if (surface_net_snapshot_read(&tmp) == 0) {
            shared_stamp_us = now_us;
        }
    }
    if (!shared_valid || !shared_snap.available) {
        if (available) *available = 0;
        if (icon && icon_cap) icon[0] = '\0';
        if (tip && tip_cap) tip[0] = '\0';
        return;
    }
    if (available) *available = 1;
    int wifi = snap_has_wifi(&shared_snap);
    if (icon && icon_cap) snprintf(icon, icon_cap, "%s", snap_wifi_icon(&shared_snap));
    if (tip && tip_cap) {
        if (!strcmp(shared_snap.state, "ready")) {
            if (wifi && shared_snap.wifi_ssid[0] != '\0') {
                snprintf(tip, tip_cap, "Wi-Fi: %s (%s)",
                         shared_snap.wifi_ssid, shared_snap.ip_addr);
            } else {
                snprintf(tip, tip_cap, "Network: %s %s",
                         shared_snap.active[0] ? shared_snap.active : "online",
                         shared_snap.ip_addr);
            }
        } else if (!strcmp(shared_snap.state, "failed")) {
            snprintf(tip, tip_cap, wifi ? "Wi-Fi: Failed" : "Network: Failed");
        } else if (!strcmp(shared_snap.state, "starting") ||
                   !strcmp(shared_snap.state, "joining") ||
                   !strcmp(shared_snap.state, "acquiring")) {
            snprintf(tip, tip_cap, wifi ? "Wi-Fi: Connecting" : "Network: Connecting");
        } else if (!strcmp(shared_snap.state, "stopping")) {
            snprintf(tip, tip_cap, wifi ? "Wi-Fi: Stopping" : "Network: Stopping");
        } else if (!strcmp(shared_snap.state, "idle")) {
            snprintf(tip, tip_cap, wifi ? "Wi-Fi: Ready" : "Network: %s idle",
                     shared_snap.active);
        } else {
            snprintf(tip, tip_cap, wifi ? "Wi-Fi: Off" : "Network: Offline");
        }
    }
}

void surface_net_tray_status(int *available, char *icon, size_t icon_cap,
                             char *tip, size_t tip_cap)
{
    surface_net_tray_status_at(monotonic_us(), available, icon, icon_cap,
                               tip, tip_cap);
}

/*---------------------------------------------------------------------------*/
/* NETWORK PREFERENCES WINDOW                                                */
/*---------------------------------------------------------------------------*/

enum {
    TAB_WIFI = 0,
    TAB_SLIP,
    TAB_IPV4,
    TAB_NTP
};

enum {
    MODAL_NONE = 0,
    MODAL_JOIN,
    MODAL_VAULT
};

enum {
    FIELD_NONE = -1,
    FIELD_SSID = 0,
    FIELD_PASS,
    FIELD_VAULT,
    FIELD_ADDR,
    FIELD_MASK,
    FIELD_GW,
    FIELD_DNS,
    FIELD_DNS_OVR,
    FIELD_NTP_SRV,
    FIELD_COUNT
};

enum {
    CTL_TR0 = 0,
    CTL_TR1,
    CTL_TR2,
    CTL_TR3,
    CTL_ENABLE,
    CTL_RETRY,
    CTL_TAB_WIFI,
    CTL_TAB_SLIP,
    CTL_TAB_IPV4,
    CTL_TAB_NTP,
    /* Wi-Fi controls */
    CTL_WIFI_LIST,
    CTL_WIFI_SCAN,
    CTL_WIFI_JOIN,
    CTL_WIFI_DISC,
    CTL_WIFI_VAULT,
    CTL_WIFI_FORGET_SAVED,
    /* Modal controls */
    CTL_AUTH_OPEN,
    CTL_AUTH_WPA2,
    CTL_AUTH_WPA3,
    CTL_MODAL_SHOW,
    CTL_MODAL_REMEMBER,
    CTL_VAULT_SAVE,
    CTL_VAULT_UNLOCK,
    CTL_WIFI_FORGET,
    CTL_MODAL_OK,
    CTL_MODAL_CANCEL,
    /* IPv4 & DNS controls */
    CTL_MODE_STATIC,
    CTL_MODE_DHCP,
    CTL_CFG_APPLY,
    CTL_DHCP_RENEW,
    CTL_DHCP_RECONN,
    CTL_DHCP_REL,
    CTL_DNS_SET,
    CTL_DNS_AUTO,
    CTL_DNS_FLUSH,
    /* NTP controls */
    CTL_NTP_SET,
    CTL_NTP_SYNC
};

typedef struct {
    const tiku_app_services_t *services;
    uint32_t                   id;
    int                        w, h;
    surface_net_snapshot_t     snap;
    int                        selected_tr;
    int                        tab;
    int                        modal;
    int                        join_auth; /* 0=wpa2, 1=wpa3, 2=open */
    int                        join_remember;
    int                        cfg_mode_dhcp;
    int                        cfg_dirty;
    char                       cfg_loaded_id[16];

    /* Selected AP identity for stale-scan protection. */
    int                        ap_selected;
    uint32_t                   ap_scan_gen;
    char                       ap_ssid[33];
    char                       ap_auth[16];
    char                       ap_bssid[20];

    tiku_dialog_t              dialog;
    tiku_list_t                ap_list;
    tiku_scroll_t              ap_scroll;
    int                        ap_drag;
    int                        ap_press_y;
    int                        ap_press_top;
    int                        ap_press_row;

    tiku_field_t               fields[FIELD_COUNT];
    tiku_field_input_t         finputs[FIELD_COUNT];
    int                        focus_field;
    int                        text_focus_sent;

    char                       notice[96];
    int                        notice_err;
    int64_t                    last_poll_us;
    int64_t                    last_action_us;
    int                        scan_pending;
    int                        auto_scan;
    int64_t                    scan_started_us;
    int                        show_secret;
    int                        ap_last_row;
    int64_t                    ap_last_tap_us;
} net_prefs_t;

typedef struct {
    tiku_rect_t header;
    tiku_rect_t enable_sw;
    tiku_rect_t retry_btn;
    tiku_rect_t wifi_scan;
    tiku_rect_t tab_btn[4];
    tiku_rect_t tr_btn[SURFACE_NET_TRANSPORTS_MAX];
    tiku_rect_t well;
    tiku_rect_t grp1, grp2;
    tiku_rect_t status;
    /* Wi-Fi sub-rects */
    tiku_rect_t ap_well, ap_rows, ap_bar;
    tiku_rect_t wifi_join, wifi_disc, wifi_vault, wifi_forget_saved;
    /* Modal sub-rects */
    tiku_rect_t field_rect[FIELD_COUNT];
    tiku_rect_t auth_open, auth_wpa2, auth_wpa3;
    tiku_rect_t modal_show, modal_remember;
    tiku_rect_t vault_save, vault_unlock, wifi_forget;
    tiku_rect_t modal_ok, modal_cancel;
    /* IPv4 & DNS sub-rects */
    tiku_rect_t mode_dhcp, mode_static, cfg_apply;
    tiku_rect_t dhcp_renew, dhcp_reconn, dhcp_rel;
    tiku_rect_t dns_set, dns_auto, dns_flush;
    /* NTP sub-rects */
    tiku_rect_t ntp_set, ntp_sync;
} net_layout_t;

static int rect_has(tiku_rect_t r, int x, int y)
{
    return r.w > 0 && r.h > 0 &&
           x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

static const surface_net_transport_view_t *cur_transport(const net_prefs_t *st)
{
    if (st->snap.transport_count == 0u) return NULL;
    if (st->selected_tr < 0 || (unsigned)st->selected_tr >= st->snap.transport_count) {
        return &st->snap.transports[0];
    }
    return &st->snap.transports[st->selected_tr];
}

static int is_wifi_caps(uint32_t caps)
{
    return (caps & (SURFACE_NET_CAP_WIFI_SCAN | SURFACE_NET_CAP_WIFI_OPEN |
                    SURFACE_NET_CAP_WIFI_WPA2 | SURFACE_NET_CAP_WIFI_WPA3)) != 0u;
}

static int is_transitioning(const surface_net_snapshot_t *s)
{
    return strcmp(s->state, "starting") == 0 || strcmp(s->state, "stopping") == 0;
}

static int is_transport_active(const net_prefs_t *st, const char *id)
{
    return id != NULL && id[0] != '\0' && strcmp(st->snap.active, id) == 0;
}

static int is_saved_ssid(const net_prefs_t *st, const char *ssid)
{
    if (ssid == NULL || ssid[0] == '\0') return 0;
    for (unsigned i = 0u; i < st->snap.wifi_saved_count; i++) {
        if (strcmp(st->snap.wifi_saved_ssids[i], ssid) == 0) return 1;
    }
    return 0;
}

static const char *forget_target_ssid(const net_prefs_t *st)
{
    if (st->ap_selected && is_saved_ssid(st, st->ap_ssid)) return st->ap_ssid;
    if (st->snap.wifi_ssid[0] != '\0' && is_saved_ssid(st, st->snap.wifi_ssid)) {
        return st->snap.wifi_ssid;
    }
    return NULL;
}

static void wipe_secret_fields(net_prefs_t *st)
{
    secure_zero(st->fields[FIELD_PASS].text, sizeof st->fields[FIELD_PASS].text);
    secure_zero(st->fields[FIELD_VAULT].text, sizeof st->fields[FIELD_VAULT].text);
    secure_zero(&st->finputs[FIELD_PASS], sizeof st->finputs[FIELD_PASS]);
    secure_zero(&st->finputs[FIELD_VAULT], sizeof st->finputs[FIELD_VAULT]);
    tiku_field_start(&st->fields[FIELD_PASS], "");
    tiku_field_start(&st->fields[FIELD_VAULT], "");
    tiku_field_input_init(&st->finputs[FIELD_PASS]);
    tiku_field_input_init(&st->finputs[FIELD_VAULT]);
    st->show_secret = 0;
}

static void set_notice(net_prefs_t *st, const char *msg, int is_err)
{
    snprintf(st->notice, sizeof st->notice, "%s", msg ? msg : "");
    st->notice_err = is_err;
}

static void set_errno_notice(net_prefs_t *st, const char *action, int rc)
{
    int e = rc < 0 ? -rc : EIO;
    if (e == EBUSY) snprintf(st->notice, sizeof st->notice, "%s: busy, try again.", action);
    else if (e == EPERM) snprintf(st->notice, sizeof st->notice, "%s: permission denied.", action);
    else if (e == EINVAL) snprintf(st->notice, sizeof st->notice, "%s: invalid value.", action);
    else if (e == ENOTSUP) snprintf(st->notice, sizeof st->notice, "%s: unavailable now.", action);
    else snprintf(st->notice, sizeof st->notice, "%s failed.", action);
    st->notice_err = 1;
}

static void sync_text_focus(net_prefs_t *st, int field)
{
    int active = (field != FIELD_NONE);
    st->focus_field = field;
    if (st->text_focus_sent != active) {
        st->text_focus_sent = active;
#ifdef TIKU_MSG_TEXT_FOCUS
        (void)tiku_app_text_focus(st->services, st->id, active);
#endif
    }
}

static void request_redraw(net_prefs_t *st)
{
    if (st->services && st->services->redraw && st->id) {
        st->services->redraw(st->services->ctx, st->id);
    }
}

static void load_config_fields(net_prefs_t *st, int force)
{
    const surface_net_transport_view_t *tv = cur_transport(st);
    if (tv == NULL) return;
    if (!force && st->cfg_dirty && strcmp(st->cfg_loaded_id, tv->id) == 0) {
        return;
    }
    snprintf(st->cfg_loaded_id, sizeof st->cfg_loaded_id, "%s", tv->id);
    st->cfg_mode_dhcp = (strcmp(tv->mode, "dhcp") == 0);
    tiku_field_start(&st->fields[FIELD_ADDR], tv->address);
    tiku_field_start(&st->fields[FIELD_MASK], tv->netmask);
    tiku_field_start(&st->fields[FIELD_GW], tv->gateway);
    tiku_field_start(&st->fields[FIELD_DNS], tv->dns);
    tiku_field_input_init(&st->finputs[FIELD_ADDR]);
    tiku_field_input_init(&st->finputs[FIELD_MASK]);
    tiku_field_input_init(&st->finputs[FIELD_GW]);
    tiku_field_input_init(&st->finputs[FIELD_DNS]);
    if (st->focus_field != FIELD_DNS_OVR) {
        tiku_field_start(&st->fields[FIELD_DNS_OVR],
                         st->snap.dns_override[0] ? st->snap.dns_override : "");
        tiku_field_input_init(&st->finputs[FIELD_DNS_OVR]);
    }
    if (st->focus_field != FIELD_NTP_SRV) {
        tiku_field_start(&st->fields[FIELD_NTP_SRV], st->snap.ntp_server);
        tiku_field_input_init(&st->finputs[FIELD_NTP_SRV]);
    }
    st->cfg_dirty = 0;
}

static void pick_valid_tab(net_prefs_t *st)
{
    const surface_net_transport_view_t *tv = cur_transport(st);
    uint32_t caps = tv ? tv->caps : 0u;

    if (st->tab == TAB_WIFI && !is_wifi_caps(caps)) st->tab = TAB_IPV4;
    if (st->tab == TAB_SLIP && !(caps & SURFACE_NET_CAP_LINK_COUNTERS)) st->tab = TAB_IPV4;
    if (st->tab == TAB_NTP && !st->snap.has_ntp) st->tab = TAB_IPV4;
    if (st->tab == TAB_IPV4 && tv == NULL && st->snap.has_ntp) st->tab = TAB_NTP;
}

static void reconcile_ap_selection(net_prefs_t *st)
{
    int found = -1;

    tiku_list_set_count(&st->ap_list, (int)st->snap.wifi_scan_count);
    if (!st->ap_selected) {
        tiku_list_select_none(&st->ap_list);
        return;
    }
    for (unsigned i = 0u; i < st->snap.wifi_scan_count; i++) {
        const surface_net_scan_entry_t *e = &st->snap.wifi_scans[i];
        if (strcmp(e->ssid, st->ap_ssid) == 0 &&
            strcmp(e->auth, st->ap_auth) == 0 &&
            (st->ap_bssid[0] == '\0' || strcmp(e->bssid, st->ap_bssid) == 0)) {
            found = (int)i;
            break;
        }
    }
    if (found >= 0) {
        st->ap_scan_gen = st->snap.wifi_scan_gen;
        tiku_list_select_only(&st->ap_list, found);
    } else {
        st->ap_selected = 0;
        st->ap_ssid[0] = '\0';
        st->ap_auth[0] = '\0';
        st->ap_bssid[0] = '\0';
        tiku_list_select_none(&st->ap_list);
    }
}

static void refresh_snapshot(net_prefs_t *st, int force_cfg)
{
    surface_net_snapshot_t next;
    uint32_t prev_scan_gen = st->snap.wifi_scan_gen;

    if (surface_net_snapshot_read(&next) != 0) return;
    st->snap = next;
    if (st->scan_pending && next.wifi_scan_gen != prev_scan_gen) {
        st->scan_pending = 0;
        st->auto_scan = 0;
        st->scan_started_us = 0;
        if (next.wifi_scan_count == 0u) {
            set_notice(st, "No Wi-Fi networks found.", 0);
        } else {
            set_notice(st, "", 0);
        }
    }
    if (st->scan_pending &&
        (strcmp(next.state, "failed") == 0 ||
         (!st->auto_scan && strcmp(next.state, "offline") == 0))) {
        st->scan_pending = 0;
        st->auto_scan = 0;
        st->scan_started_us = 0;
    }
    if (!st->notice_err && strcmp(next.state, "ready") == 0 &&
        (strcmp(st->notice, "Joining network...") == 0 ||
         strcmp(st->notice, "Starting interface...") == 0 ||
         strcmp(st->notice, "Retrying activation...") == 0 ||
         strcmp(st->notice, "Turning on Wi-Fi to scan...") == 0)) {
        set_notice(st, "", 0);
    }
    if (!st->notice_err && strcmp(next.state, "failed") == 0 &&
        (strcmp(st->notice, "Joining network...") == 0 ||
         strcmp(st->notice, "Starting interface...") == 0 ||
         strcmp(st->notice, "Retrying activation...") == 0)) {
        set_notice(st, next.last_error[0] ? next.last_error : "Connection failed.", 1);
    }
    if (!st->notice_err && strcmp(st->notice, "Synchronizing clock...") == 0 &&
        strcmp(next.ntp_state, "synced") == 0) {
        set_notice(st, "Clock synchronized.", 0);
    }
    if (st->selected_tr >= (int)st->snap.transport_count) {
        st->selected_tr = 0;
    }
    if (force_cfg && st->snap.active[0] != '\0' &&
        strcmp(st->snap.active, "none") != 0) {
        for (unsigned i = 0u; i < st->snap.transport_count; i++) {
            if (strcmp(st->snap.transports[i].id, st->snap.active) == 0) {
                st->selected_tr = (int)i;
                break;
            }
        }
    }
    pick_valid_tab(st);
    reconcile_ap_selection(st);
    load_config_fields(st, force_cfg);
}

static int net_write_and_refresh(net_prefs_t *st, const char *path,
                                 const char *val, const char *label)
{
    int rc = surface_os_net_write(path, val, strlen(val));
    surface_net_snapshot_invalidate();
    if (rc != 0) {
        set_errno_notice(st, label, rc);
        refresh_snapshot(st, 0);
        return rc;
    }
    refresh_snapshot(st, 0);
    return 0;
}

static void format_subtitle(const net_prefs_t *st, char *out, size_t cap)
{
    const surface_net_transport_view_t *tv = cur_transport(st);
    if (!st->snap.available) {
        snprintf(out, cap, "Networking disabled");
    } else if (tv == NULL) {
        snprintf(out, cap, "No interfaces available");
    } else if (!strcmp(st->snap.state, "ready")) {
        int has_ip = (st->snap.ip_addr[0] != '\0' &&
                      strcmp(st->snap.ip_addr, "0.0.0.0") != 0);
        if (st->snap.wifi_ssid[0] != '\0' && has_ip) {
            snprintf(out, cap, "Connected to %s  (%s)",
                     st->snap.wifi_ssid, st->snap.ip_addr);
        } else if (st->snap.wifi_ssid[0] != '\0') {
            snprintf(out, cap, "Connected to %s", st->snap.wifi_ssid);
        } else if (has_ip) {
            snprintf(out, cap, "Connected  (%s)", st->snap.ip_addr);
        } else {
            snprintf(out, cap, "Connected");
        }
    } else if (!strcmp(st->snap.state, "failed")) {
        snprintf(out, cap, "Failed: %s",
                 st->snap.last_error[0] ? st->snap.last_error : "connection error");
    } else if (!strcmp(st->snap.state, "joining")) {
        snprintf(out, cap, "Joining network...");
    } else if (!strcmp(st->snap.state, "acquiring")) {
        snprintf(out, cap, "Obtaining IP address...");
    } else if (!strcmp(st->snap.state, "starting")) {
        snprintf(out, cap, "Starting interface...");
    } else if (!strcmp(st->snap.state, "stopping")) {
        snprintf(out, cap, "Stopping interface...");
    } else if (!strcmp(st->snap.state, "idle")) {
        if (st->snap.wifi_mac[0] != '\0' && strcmp(st->snap.wifi_mac, "00:00:00:00:00:00") != 0) {
            snprintf(out, cap, "Ready  (%s)", st->snap.wifi_mac);
        } else {
            snprintf(out, cap, "Ready to connect");
        }
    } else {
        snprintf(out, cap, "Off");
    }
}

/*---------------------------------------------------------------------------*/
/* LAYOUT                                                                    */
/*---------------------------------------------------------------------------*/

static void compute_layout(net_prefs_t *st, net_layout_t *L)
{
    const surface_net_transport_view_t *tv = cur_transport(st);
    uint32_t caps = tv ? tv->caps : 0u;
    int x = NET_PAD;
    int w = st->w - 2 * NET_PAD;
    int bottom = st->h - 10;
    int action_y = bottom - NET_BTN_H;
    int has_notice = (st->notice[0] != '\0');
    int well_top;
    int well_bottom;

    memset(L, 0, sizeof *L);
    tiku_dialog_begin(&st->dialog, TIKU_DIALOG_NONE,
                      st->modal ? CTL_MODAL_CANCEL : TIKU_DIALOG_NONE);

    /* Top header matches Bluetooth Preferences (32px icon + title + right controls). */
    L->header = (tiku_rect_t){ x, 8, w, 34 };
    if (st->modal == MODAL_NONE && st->snap.available && tv != NULL) {
        int rx = x + w;
        if (strcmp(st->snap.state, "failed") == 0) {
            L->retry_btn = (tiku_rect_t){ rx - 88, L->header.y, 88, NET_BTN_H };
            tiku_dialog_add(&st->dialog, CTL_RETRY, L->retry_btn,
                            TIKU_DIALOG_BUTTON, 1);
            rx = L->retry_btn.x - 8;
        } else if (st->tab == TAB_WIFI && (caps & SURFACE_NET_CAP_WIFI_SCAN)) {
            L->wifi_scan = (tiku_rect_t){ rx - 102, L->header.y, 102, NET_BTN_H };
            tiku_dialog_add(&st->dialog, CTL_WIFI_SCAN, L->wifi_scan,
                            TIKU_DIALOG_BUTTON,
                            !is_transitioning(&st->snap) && !st->scan_pending);
            rx = L->wifi_scan.x - 10;
        }
        int sw_w = tiku_ui_switch_w("");
        if (sw_w < 44) sw_w = 44;
        L->enable_sw = (tiku_rect_t){ rx - sw_w, L->header.y + 4, sw_w, 26 };
        tiku_dialog_add(&st->dialog, CTL_ENABLE, L->enable_sw,
                        TIKU_DIALOG_TOGGLE, !is_transitioning(&st->snap));
    }

    /* Integrated BeOS tab strip sits flush above the sunken document well. */
    if (st->modal == MODAL_NONE && st->snap.available) {
        int ty = L->header.y + L->header.h + 10;
        int tx = x;
        if (is_wifi_caps(caps)) {
            L->tab_btn[TAB_WIFI] = (tiku_rect_t){ tx, ty, 76, NET_TAB_H };
            tx += 76;
            tiku_dialog_add(&st->dialog, CTL_TAB_WIFI, L->tab_btn[TAB_WIFI],
                            TIKU_DIALOG_BUTTON, 1);
        }
        if (caps & SURFACE_NET_CAP_LINK_COUNTERS) {
            L->tab_btn[TAB_SLIP] = (tiku_rect_t){ tx, ty, 76, NET_TAB_H };
            tx += 76;
            tiku_dialog_add(&st->dialog, CTL_TAB_SLIP, L->tab_btn[TAB_SLIP],
                            TIKU_DIALOG_BUTTON, 1);
        }
        if (tv != NULL) {
            L->tab_btn[TAB_IPV4] = (tiku_rect_t){ tx, ty, 88, NET_TAB_H };
            tx += 88;
            tiku_dialog_add(&st->dialog, CTL_TAB_IPV4, L->tab_btn[TAB_IPV4],
                            TIKU_DIALOG_BUTTON, 1);
        }
        if (st->snap.has_ntp) {
            L->tab_btn[TAB_NTP] = (tiku_rect_t){ tx, ty, 68, NET_TAB_H };
            tx += 68;
            tiku_dialog_add(&st->dialog, CTL_TAB_NTP, L->tab_btn[TAB_NTP],
                            TIKU_DIALOG_BUTTON, 1);
        }
        /* Transport selector pills on the far right only when >1 transport exists. */
        if (st->snap.transport_count > 1u) {
            int rtx = x + w;
            for (int i = (int)st->snap.transport_count - 1; i >= 0; i--) {
                rtx -= 56;
                L->tr_btn[i] = (tiku_rect_t){ rtx, ty + 2, 54, NET_TAB_H - 4 };
                tiku_dialog_add(&st->dialog, CTL_TR0 + i, L->tr_btn[i],
                                TIKU_DIALOG_BUTTON, 1);
                rtx -= 4;
            }
        }
        well_top = ty + NET_TAB_H - 1;
    } else {
        well_top = L->header.y + L->header.h + 10;
    }

    L->status = (tiku_rect_t){ x, action_y - 24, w, 20 };
    well_bottom = has_notice ? L->status.y - 4 : action_y - 10;
    if (well_bottom < well_top + 80) well_bottom = well_top + 80;
    L->well = (tiku_rect_t){ x, well_top, w, well_bottom - well_top };

    if (!st->snap.available || tv == NULL) {
        tiku_dialog_end(&st->dialog);
        return;
    }

    if (st->modal == MODAL_JOIN) {
        L->grp1 = L->well;
        int gx = L->grp1.x + 14;
        int gy = L->grp1.y + 26;
        int gw = L->grp1.w - 28;
        L->field_rect[FIELD_SSID] = (tiku_rect_t){ gx + 82, gy, gw - 82, 26 };
        int ry = gy + 38;
        int ax = gx + 82;
        if (caps & SURFACE_NET_CAP_WIFI_OPEN) {
            L->auth_open = (tiku_rect_t){ ax, ry, 72, 22 };
            ax += 78;
            tiku_dialog_add(&st->dialog, CTL_AUTH_OPEN, L->auth_open,
                            TIKU_DIALOG_TOGGLE, 1);
        }
        if (caps & SURFACE_NET_CAP_WIFI_WPA2) {
            L->auth_wpa2 = (tiku_rect_t){ ax, ry, 72, 22 };
            ax += 78;
            tiku_dialog_add(&st->dialog, CTL_AUTH_WPA2, L->auth_wpa2,
                            TIKU_DIALOG_TOGGLE, 1);
        }
        if (caps & SURFACE_NET_CAP_WIFI_WPA3) {
            L->auth_wpa3 = (tiku_rect_t){ ax, ry, 72, 22 };
            tiku_dialog_add(&st->dialog, CTL_AUTH_WPA3, L->auth_wpa3,
                            TIKU_DIALOG_TOGGLE, 1);
        }
        if (st->join_auth != 2) {
            L->field_rect[FIELD_PASS] = (tiku_rect_t){ gx + 82, gy + 72, gw - 82, 26 };
            L->modal_show = (tiku_rect_t){ gx + 82, gy + 108, 156, 22 };
            tiku_dialog_add(&st->dialog, CTL_MODAL_SHOW, L->modal_show,
                            TIKU_DIALOG_TOGGLE, 1);
            if (st->snap.has_saved_store) {
                L->modal_remember = (tiku_rect_t){ gx + 244, gy + 108, 168, 22 };
                tiku_dialog_add(&st->dialog, CTL_MODAL_REMEMBER, L->modal_remember,
                                TIKU_DIALOG_TOGGLE, 1);
            }
        } else if (st->snap.has_saved_store) {
            L->modal_remember = (tiku_rect_t){ gx + 82, gy + 108, 168, 22 };
            tiku_dialog_add(&st->dialog, CTL_MODAL_REMEMBER, L->modal_remember,
                            TIKU_DIALOG_TOGGLE, 1);
        }
        L->modal_ok = (tiku_rect_t){ x + w - 102, action_y, 102, NET_BTN_H };
        L->modal_cancel = (tiku_rect_t){ L->modal_ok.x - 102, action_y, 96, NET_BTN_H };
        tiku_dialog_add(&st->dialog, CTL_MODAL_CANCEL, L->modal_cancel, TIKU_DIALOG_BUTTON, 1);
        tiku_dialog_add(&st->dialog, CTL_MODAL_OK, L->modal_ok, TIKU_DIALOG_BUTTON, 1);
    } else if (st->modal == MODAL_VAULT) {
        int can_forget = (st->snap.vault_state[0] != '\0' &&
                          strcmp(st->snap.vault_state, "absent") != 0);
        int is_locked = (strcmp(st->snap.vault_state, "locked") == 0);
        L->grp1 = L->well;
        int gx = L->grp1.x + 14;
        int gy = L->grp1.y + 26;
        int gw = L->grp1.w - 28;
        L->field_rect[FIELD_VAULT] = (tiku_rect_t){ gx + 92, gy + 50, gw - 92, 26 };
        L->modal_show = (tiku_rect_t){ gx + 92, gy + 86, 168, 22 };
        tiku_dialog_add(&st->dialog, CTL_MODAL_SHOW, L->modal_show,
                        TIKU_DIALOG_TOGGLE, 1);
        L->wifi_forget = (tiku_rect_t){ x, action_y, 88, NET_BTN_H };
        tiku_dialog_add(&st->dialog, CTL_WIFI_FORGET, L->wifi_forget,
                        TIKU_DIALOG_BUTTON, can_forget);
        L->vault_save = (tiku_rect_t){ x + w - 92, action_y, 92, NET_BTN_H };
        L->vault_unlock = (tiku_rect_t){ L->vault_save.x - 98, action_y, 92, NET_BTN_H };
        L->modal_cancel = (tiku_rect_t){ L->vault_unlock.x - 94, action_y, 88, NET_BTN_H };
        tiku_dialog_add(&st->dialog, CTL_MODAL_CANCEL, L->modal_cancel, TIKU_DIALOG_BUTTON, 1);
        tiku_dialog_add(&st->dialog, CTL_VAULT_UNLOCK, L->vault_unlock,
                        TIKU_DIALOG_BUTTON, is_locked);
        tiku_dialog_add(&st->dialog, CTL_VAULT_SAVE, L->vault_save, TIKU_DIALOG_BUTTON, 1);
    } else if (st->tab == TAB_WIFI) {
        int has_vault = (caps & SURFACE_NET_CAP_WIFI_VAULT) && st->snap.has_vault;
        int wifi_on = is_transport_active(st, tv->id);
        int joined = wifi_on && (strcmp(st->snap.wifi_state, "connected") == 0 ||
                                 strcmp(st->snap.wifi_state, "joined") == 0 ||
                                 strcmp(st->snap.state, "ready") == 0 ||
                                 strcmp(st->snap.state, "acquiring") == 0);

        L->ap_well = tiku_inset(L->well, 8);
        L->ap_rows = tiku_inset(L->ap_well, 2);
        int visible = tiku_list_visible_rows(&st->ap_list, L->ap_rows);
        tiku_scroll_set_range(&st->ap_scroll, st->ap_list.count, visible);
        tiku_list_scroll_to(&st->ap_list, st->ap_scroll.value, L->ap_rows);
        if (st->ap_list.count > visible) {
            L->ap_rows.w -= NET_BAR_W;
            L->ap_bar = (tiku_rect_t){ L->ap_rows.x + L->ap_rows.w, L->ap_rows.y,
                                       NET_BAR_W, L->ap_rows.h };
        }
        tiku_dialog_add(&st->dialog, CTL_WIFI_LIST, L->ap_rows,
                        TIKU_DIALOG_INPUT, st->ap_list.count > 0);
        if (has_vault) {
            L->wifi_vault = (tiku_rect_t){ x, action_y, 92, NET_BTN_H };
            tiku_dialog_add(&st->dialog, CTL_WIFI_VAULT, L->wifi_vault,
                            TIKU_DIALOG_BUTTON, 1);
        }
        if (st->snap.has_saved_store && forget_target_ssid(st) != NULL) {
            int fx = has_vault ? (L->wifi_vault.x + L->wifi_vault.w + 6) : x;
            L->wifi_forget_saved = (tiku_rect_t){ fx, action_y, 82, NET_BTN_H };
            tiku_dialog_add(&st->dialog, CTL_WIFI_FORGET_SAVED,
                            L->wifi_forget_saved, TIKU_DIALOG_BUTTON, 1);
        }
        L->wifi_join = (tiku_rect_t){ x + w - 102, action_y, 102, NET_BTN_H };
        tiku_dialog_add(&st->dialog, CTL_WIFI_JOIN, L->wifi_join,
                        TIKU_DIALOG_BUTTON, wifi_on);
        if (joined) {
            L->wifi_disc = (tiku_rect_t){ L->wifi_join.x - 108, action_y, 102, NET_BTN_H };
            tiku_dialog_add(&st->dialog, CTL_WIFI_DISC, L->wifi_disc,
                            TIKU_DIALOG_BUTTON, 1);
        }
    } else if (st->tab == TAB_IPV4) {
        int active_this = is_transport_active(st, tv->id);
        int can_edit = !active_this && !is_transitioning(&st->snap);
        int has_dhcp = (caps & SURFACE_NET_CAP_DHCP) != 0u;
        int dhcp_live = active_this && st->snap.has_dhcp &&
                        strcmp(tv->mode, "dhcp") == 0;

        L->grp1 = (tiku_rect_t){ L->well.x + 10, L->well.y + 8, L->well.w - 20, 114 };
        int g1x = L->grp1.x + 12;
        int g1y = L->grp1.y + 22;
        int g1w = L->grp1.w - 24;
        int rx = g1x;

        if (has_dhcp) {
            L->mode_dhcp = (tiku_rect_t){ rx, g1y, 146, 20 };
            tiku_dialog_add(&st->dialog, CTL_MODE_DHCP, L->mode_dhcp,
                            TIKU_DIALOG_TOGGLE, can_edit);
            rx += 154;
        }
        L->mode_static = (tiku_rect_t){ rx, g1y, 130, 20 };
        tiku_dialog_add(&st->dialog, CTL_MODE_STATIC, L->mode_static,
                        TIKU_DIALOG_TOGGLE, can_edit);

        int col2 = g1x + g1w / 2 + 8;
        int fw = g1w / 2 - 72;
        L->field_rect[FIELD_ADDR] = (tiku_rect_t){ g1x + 62, g1y + 26, fw, 24 };
        L->field_rect[FIELD_MASK] = (tiku_rect_t){ col2 + 62, g1y + 26, fw, 24 };
        L->field_rect[FIELD_GW]   = (tiku_rect_t){ g1x + 62, g1y + 56, fw, 24 };
        L->field_rect[FIELD_DNS]  = (tiku_rect_t){ col2 + 62, g1y + 56, fw, 24 };

        int g2top = L->grp1.y + L->grp1.h + 8;
        int g2h = L->well.y + L->well.h - 8 - g2top;
        if (g2h > 40 && ((has_dhcp && st->snap.has_dhcp) || st->snap.has_dns)) {
            L->grp2 = (tiku_rect_t){ L->well.x + 10, g2top, L->well.w - 20, g2h };
            int g2x = L->grp2.x + 12;
            int g2y = L->grp2.y + 22;
            int g2w = L->grp2.w - 24;
            int dy = g2y;
            if (has_dhcp && st->snap.has_dhcp) {
                int bx = g2x + g2w;
                L->dhcp_rel = (tiku_rect_t){ bx - 70, dy, 70, 24 };
                bx -= 76;
                L->dhcp_reconn = (tiku_rect_t){ bx - 84, dy, 84, 24 };
                bx -= 90;
                tiku_dialog_add(&st->dialog, CTL_DHCP_RECONN, L->dhcp_reconn,
                                TIKU_DIALOG_BUTTON, dhcp_live);
                tiku_dialog_add(&st->dialog, CTL_DHCP_REL, L->dhcp_rel,
                                TIKU_DIALOG_BUTTON, dhcp_live);
                if (caps & SURFACE_NET_CAP_DHCP_RENEW) {
                    L->dhcp_renew = (tiku_rect_t){ bx - 66, dy, 66, 24 };
                    tiku_dialog_add(&st->dialog, CTL_DHCP_RENEW, L->dhcp_renew,
                                    TIKU_DIALOG_BUTTON,
                                    dhcp_live && !strcmp(st->snap.dhcp_state, "bound"));
                }
                dy += 34;
            }
            if (st->snap.has_dns) {
                int fy = dy + 22;
                L->field_rect[FIELD_DNS_OVR] = (tiku_rect_t){ g2x + 62, fy, g2w - 266, 24 };
                L->dns_set = (tiku_rect_t){ g2x + g2w - 196, fy, 60, 24 };
                L->dns_auto = (tiku_rect_t){ g2x + g2w - 130, fy, 56, 24 };
                L->dns_flush = (tiku_rect_t){ g2x + g2w - 68, fy, 68, 24 };
                tiku_dialog_add(&st->dialog, CTL_DNS_SET, L->dns_set, TIKU_DIALOG_BUTTON, 1);
                tiku_dialog_add(&st->dialog, CTL_DNS_AUTO, L->dns_auto, TIKU_DIALOG_BUTTON, 1);
                tiku_dialog_add(&st->dialog, CTL_DNS_FLUSH, L->dns_flush, TIKU_DIALOG_BUTTON, 1);
            }
        }
        L->cfg_apply = (tiku_rect_t){ x + w - 102, action_y, 102, NET_BTN_H };
        tiku_dialog_add(&st->dialog, CTL_CFG_APPLY, L->cfg_apply,
                        TIKU_DIALOG_BUTTON, can_edit);
    } else if (st->tab == TAB_NTP) {
        L->grp1 = tiku_inset(L->well, 10);
        int gx = L->grp1.x + 12;
        int gy = L->grp1.y + 24;
        int gw = L->grp1.w - 24;
        L->field_rect[FIELD_NTP_SRV] = (tiku_rect_t){ gx + 76, gy, gw - 76, 26 };
        L->ntp_sync = (tiku_rect_t){ x + w - 108, action_y, 108, NET_BTN_H };
        L->ntp_set = (tiku_rect_t){ L->ntp_sync.x - 98, action_y, 92, NET_BTN_H };
        tiku_dialog_add(&st->dialog, CTL_NTP_SET, L->ntp_set, TIKU_DIALOG_BUTTON, 1);
        tiku_dialog_add(&st->dialog, CTL_NTP_SYNC, L->ntp_sync, TIKU_DIALOG_BUTTON,
                        strcmp(st->snap.state, "ready") == 0 &&
                        strcmp(st->snap.ntp_state, "resolving") != 0 &&
                        strcmp(st->snap.ntp_state, "querying") != 0);
    } else if (st->tab == TAB_SLIP) {
        L->grp1 = tiku_inset(L->well, 10);
    }

    tiku_dialog_end(&st->dialog);
}

/*---------------------------------------------------------------------------*/
/* DRAWING                                                                   */
/*---------------------------------------------------------------------------*/

static const tiku_dialog_control_t *find_ctl(const tiku_dialog_t *d, int id)
{
    for (int i = 0; i < d->count; i++) {
        if (d->control[i].id == id) return &d->control[i];
    }
    return NULL;
}

static unsigned ctl_flags(const net_prefs_t *st, const tiku_dialog_control_t *c,
                          int is_on, int is_default)
{
    int focused = (st->focus_field == FIELD_NONE) &&
                  tiku_dialog_focused(&st->dialog, c->id);
    return (c->enabled ? 0u : TIKU_S_DISABLED) |
           (is_on ? TIKU_S_ON : 0u) |
           (is_default && c->enabled ? TIKU_S_DEFAULT : 0u) |
           (focused ? TIKU_S_FOCUS : 0u) |
           (tiku_dialog_pressed(&st->dialog, c->id) ? TIKU_S_PRESSED : 0u);
}

static void draw_btn(tiku_surface_t *s, const net_prefs_t *st, int id,
                     const char *label, int is_default)
{
    const tiku_dialog_control_t *c = find_ctl(&st->dialog, id);
    if (c == NULL || c->rect.w <= 0) return;
    tiku_ui_button(s, c->rect, label, ctl_flags(st, c, 0, is_default));
}

static void draw_radio(tiku_surface_t *s, const net_prefs_t *st, int id,
                       const char *label, int on)
{
    const tiku_dialog_control_t *c = find_ctl(&st->dialog, id);
    if (c == NULL || c->rect.w <= 0) return;
    tiku_ui_radio(s, c->rect, label, ctl_flags(st, c, on, 0));
}

static void draw_checkbox(tiku_surface_t *s, const net_prefs_t *st, int id,
                          const char *label, int on)
{
    const tiku_dialog_control_t *c = find_ctl(&st->dialog, id);
    if (c == NULL || c->rect.w <= 0) return;
    tiku_ui_checkbox(s, c->rect, label, ctl_flags(st, c, on, 0));
}

static void draw_tab_pane(tiku_surface_t *s, tiku_rect_t r)
{
    tiku_rgb_t border = tiku_tint(TIKU_C_PANEL, 1.32f);
    tiku_rgb_t hi = tiku_tint(TIKU_C_PANEL, TIKU_LIGHTEN_MAX);
    tiku_rgb_t sh = tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_2);

    tiku_fill(s, r, TIKU_C_PANEL);
    tiku_frame(s, r, border);
    tiku_bevel(s, tiku_inset(r, 1), hi, sh);
}

static void draw_tab(tiku_surface_t *s, const net_prefs_t *st, int id,
                     const char *label, int active)
{
    const tiku_dialog_control_t *c = find_ctl(&st->dialog, id);
    const tiku_font_t *f = active ? tiku_font_bold() : tiku_font_plain();
    tiku_rgb_t border = tiku_tint(TIKU_C_PANEL, 1.32f);
    tiku_rgb_t hi = tiku_tint(TIKU_C_PANEL, TIKU_LIGHTEN_MAX);
    tiku_rgb_t sh = tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_2);
    tiku_rect_t r;

    if (c == NULL || c->rect.w <= 0) return;
    r = c->rect;
    if (!active) {
        r.y += 2;
        r.h -= 2;
        tiku_fill(s, r, tiku_tint(TIKU_C_PANEL, 1.07f));
    } else {
        tiku_fill(s, r, TIKU_C_PANEL);
    }
    tiku_hline(s, r.x + 1, r.y, r.w - 2, border);
    tiku_vline(s, r.x, r.y + 1, r.h - 1, border);
    tiku_vline(s, r.x + r.w - 1, r.y + 1, r.h - 1, border);
    if (active) {
        tiku_hline(s, r.x + 1, r.y + 1, r.w - 2, hi);
        tiku_vline(s, r.x + 1, r.y + 1, r.h - 1, hi);
        tiku_vline(s, r.x + r.w - 2, r.y + 2, r.h - 2, sh);
        /* Open the active tab into the panel body directly below it. */
        tiku_hline(s, r.x + 1, r.y + r.h - 1, r.w - 2, TIKU_C_PANEL);
        tiku_hline(s, r.x + 1, r.y + r.h, r.w - 2, TIKU_C_PANEL);
        tiku_pixel(s, r.x + 1, r.y + r.h, hi);
    } else {
        tiku_hline(s, r.x + 1, r.y + 1, r.w - 2,
                   tiku_tint(TIKU_C_PANEL, TIKU_LIGHTEN_1));
    }
    if (st->focus_field == FIELD_NONE && tiku_dialog_focused(&st->dialog, id)) {
        tiku_frame(s, tiku_inset(r, 2), TIKU_C_FOCUS);
    }
    (void)tiku_text_centered(s, f, r, label,
                             active ? TIKU_C_TEXT
                                    : tiku_dim(TIKU_C_TEXT, TIKU_C_PANEL));
}

static void draw_field(tiku_surface_t *s, const net_prefs_t *st,
                       tiku_rect_t r, int fid, int enabled, int secret)
{
    char masked[TIKU_FIELD_MAX];
    const char *text = st->fields[fid].text;
    int focused = (st->focus_field == fid && enabled);
    int caret = focused ? st->fields[fid].caret : -1;
    unsigned flags = (enabled ? 0u : TIKU_S_DISABLED) |
                     (focused ? TIKU_S_FOCUS : 0u);

    if (r.w <= 0 || r.h <= 0) return;
    if (secret) {
        size_t n = strlen(text);
        if (n >= sizeof masked) n = sizeof masked - 1u;
        memset(masked, '*', n);
        masked[n] = '\0';
        text = masked;
    }
    tiku_ui_textfield(s, r, text, caret, flags);
}

static void draw_signal_bars(tiku_surface_t *s, int x, int y_bottom,
                             int rssi, int chosen)
{
    int level = (rssi >= -55) ? 4 : (rssi >= -67) ? 3 : (rssi >= -78) ? 2 : 1;
    tiku_rgb_t lit = chosen ? TIKU_C_SELTEXT : TIKU_C_TEXT;
    tiku_rgb_t dim = chosen ? tiku_dim(TIKU_C_SELTEXT, TIKU_C_SELECT)
                            : tiku_dim(TIKU_C_PANEL, TIKU_C_DOC);
    for (int b = 0; b < 4; b++) {
        int bh = 4 + b * 3;
        tiku_fill(s, (tiku_rect_t){ x + b * 5, y_bottom - bh, 3, bh },
                  b < level ? lit : dim);
    }
}

static const char *pretty_auth(const char *auth)
{
    if (!auth || !auth[0] || !strcmp(auth, "open")) return "Open";
    if (!strcmp(auth, "wpa3")) return "WPA3";
    if (!strcmp(auth, "wpa2")) return "WPA2";
    return auth;
}

static void net_paint(void *app, uint32_t id, tiku_surface_t *s)
{
    net_prefs_t *st = app;
    net_layout_t L;
    const tiku_font_t *font = tiku_font_plain();
    const tiku_font_t *bold = tiku_font_bold();
    const surface_net_transport_view_t *tv = cur_transport(st);
    tiku_rgb_t muted_panel = tiku_dim(TIKU_C_TEXT, TIKU_C_PANEL);
    tiku_rgb_t muted_doc = tiku_dim(TIKU_C_TEXT, TIKU_C_DOC);
    char line[128];

    (void)id;
    st->w = s->w;
    st->h = s->h;
    compute_layout(st, &L);
    tiku_ui_panel(s, (tiku_rect_t){ 0, 0, s->w, s->h });

    /* Header (matches Bluetooth Preferences: 32px icon + title + controls). */
    (void)tiku_icon_paint(s, snap_wifi_icon(&st->snap),
                          L.header.x, L.header.y + 1, 32);
    const char *title = (st->modal == MODAL_JOIN) ? "Join Wi-Fi Network"
                      : (st->modal == MODAL_VAULT) ? "Wi-Fi Vault"
                      : "Network";
    tiku_text(s, bold, L.header.x + 42, L.header.y + bold->ascent + 1,
              title, TIKU_C_TEXT);
    format_subtitle(st, line, sizeof line);
    int sub_w = L.header.w - 42;
    if (L.enable_sw.w > 0) sub_w = L.enable_sw.x - (L.header.x + 42) - 8;
    if (sub_w > 40) {
        tiku_text_line_draw(s, (tiku_rect_t){ L.header.x + 42, L.header.y + 18,
                                              sub_w, 16 },
                            0, line, muted_panel);
    }

    if (st->modal == MODAL_NONE && tv != NULL) {
        const tiku_dialog_control_t *sw = find_ctl(&st->dialog, CTL_ENABLE);
        if (sw != NULL) {
            int on = is_transport_active(st, tv->id);
            tiku_ui_switch(s, sw->rect, "", ctl_flags(st, sw, on, 0));
        }
        draw_btn(s, st, CTL_RETRY, "Retry", 0);
        draw_btn(s, st, CTL_WIFI_SCAN,
                 st->scan_pending ? "Scanning..." : "Scan", 0);
    }

    if (st->modal == MODAL_NONE && st->snap.available) {
        /* Tab pane drawn first, then active tab opens into its top border. */
        draw_tab_pane(s, L.well);
        draw_tab(s, st, CTL_TAB_WIFI, "Wi-Fi", st->tab == TAB_WIFI);
        draw_tab(s, st, CTL_TAB_SLIP, "Serial", st->tab == TAB_SLIP);
        draw_tab(s, st, CTL_TAB_IPV4, "IP & DNS", st->tab == TAB_IPV4);
        draw_tab(s, st, CTL_TAB_NTP, "Time", st->tab == TAB_NTP);
        if (st->snap.transport_count > 1u) {
            for (unsigned i = 0u; i < st->snap.transport_count; i++) {
                draw_btn(s, st, (int)(CTL_TR0 + i),
                         st->snap.transports[i].id, (int)i == st->selected_tr);
            }
        }
    }

    if (!st->snap.available || tv == NULL) {
        tiku_ui_sunken(s, L.well, TIKU_C_DOC);
        tiku_text_line_draw(s, tiku_inset(L.well, 14), 0,
                            !st->snap.available
                                ? "Networking is not enabled in this build."
                                : "No network interfaces registered.",
                            TIKU_C_TEXT);
    } else if (st->modal == MODAL_JOIN) {
        (void)tiku_ui_group(s, L.grp1, "Wi-Fi Credentials");
        int gx = L.grp1.x + 14;
        int gy = L.grp1.y + 26;
        int gw = L.grp1.w - 28;
        tiku_text(s, font, gx, gy + 5 + font->ascent, "Network:", TIKU_C_TEXT);
        draw_field(s, st, L.field_rect[FIELD_SSID], FIELD_SSID, 1, 0);

        tiku_text(s, font, gx, gy + 41 + font->ascent, "Security:", TIKU_C_TEXT);
        draw_radio(s, st, CTL_AUTH_OPEN, "Open", st->join_auth == 2);
        draw_radio(s, st, CTL_AUTH_WPA2, "WPA2", st->join_auth == 0);
        draw_radio(s, st, CTL_AUTH_WPA3, "WPA3", st->join_auth == 1);

        if (st->join_auth != 2) {
            tiku_text(s, font, gx, gy + 77 + font->ascent, "Password:", TIKU_C_TEXT);
            draw_field(s, st, L.field_rect[FIELD_PASS], FIELD_PASS, 1, !st->show_secret);
            draw_checkbox(s, st, CTL_MODAL_SHOW, "Show password", st->show_secret);
        } else {
            tiku_text(s, font, gx + 82, gy + 77 + font->ascent,
                      "Open network (no password required).", muted_panel);
        }
        if (st->snap.has_saved_store) {
            draw_checkbox(s, st, CTL_MODAL_REMEMBER, "Remember network",
                          st->join_remember);
        }
        tiku_text_line_draw(s, (tiku_rect_t){ gx, L.grp1.y + L.grp1.h - 28, gw, 18 },
                            0, st->snap.has_saved_store
                                ? "Remembered networks are encrypted in flash and auto-connect."
                                : "Use Vault on the Wi-Fi tab to save credentials across reboots.",
                            muted_panel);
        draw_btn(s, st, CTL_MODAL_CANCEL, "Cancel", 0);
        draw_btn(s, st, CTL_MODAL_OK, "Connect", 1);
    } else if (st->modal == MODAL_VAULT) {
        const char *vs = st->snap.vault_state[0] ? st->snap.vault_state : "absent";
        (void)tiku_ui_group(s, L.grp1, "Encrypted Profile Vault");
        int gx = L.grp1.x + 14;
        int gy = L.grp1.y + 26;
        int gw = L.grp1.w - 28;
        snprintf(line, sizeof line, "Status: %s", vs);
        tiku_text(s, bold, gx, gy + bold->ascent, line, TIKU_C_TEXT);
        tiku_text_line_draw(s, (tiku_rect_t){ gx, gy + 20, gw, 20 }, 0,
                            !strcmp(vs, "locked")
                                ? "Enter your passphrase (12-128 chars) to unlock."
                                : "Enter a passphrase (12-128 chars) to save the active profile.",
                            muted_panel);
        tiku_text(s, font, gx, gy + 55 + font->ascent, "Passphrase:", TIKU_C_TEXT);
        draw_field(s, st, L.field_rect[FIELD_VAULT], FIELD_VAULT, 1, !st->show_secret);
        draw_checkbox(s, st, CTL_MODAL_SHOW, "Show passphrase", st->show_secret);
        draw_btn(s, st, CTL_WIFI_FORGET, "Forget", 0);
        draw_btn(s, st, CTL_MODAL_CANCEL, "Cancel", 0);
        draw_btn(s, st, CTL_VAULT_UNLOCK, "Unlock", !strcmp(vs, "locked"));
        draw_btn(s, st, CTL_VAULT_SAVE, "Save", strcmp(vs, "locked") != 0);
    } else if (st->tab == TAB_WIFI) {
        int wifi_on = is_transport_active(st, tv->id);
        tiku_ui_sunken(s, L.ap_well, TIKU_C_DOC);
        if (st->ap_list.count == 0) {
            tiku_rect_t msg = tiku_inset(L.ap_rows, 10);
            msg.h = 36;
            const char *empty_msg = st->scan_pending
                ? "Looking for nearby Wi-Fi networks..."
                : (!wifi_on
                    ? "Wi-Fi is off. Turn it on or tap Scan to find networks."
                    : "No networks found. Tap Scan to search again.");
            tiku_text_line_draw(s, msg, 0, empty_msg, muted_doc);
        }
        int end = st->ap_list.top + tiku_list_visible_rows(&st->ap_list, L.ap_rows);
        for (int i = st->ap_list.top; i < st->ap_list.count && i < end; i++) {
            const surface_net_scan_entry_t *e = &st->snap.wifi_scans[i];
            tiku_rect_t row = tiku_list_row_rect(&st->ap_list, L.ap_rows, i);
            int chosen = tiku_list_selected(&st->ap_list, i);
            int is_cur = st->snap.wifi_ssid[0] != '\0' &&
                         strcmp(st->snap.wifi_ssid, e->ssid) == 0 &&
                         strcmp(st->snap.state, "ready") == 0;
            tiku_rgb_t col = chosen ? TIKU_C_SELTEXT : TIKU_C_TEXT;
            if (chosen) {
                tiku_fill(s, row, TIKU_C_SELECT);
            } else if (i + 1 < st->ap_list.count && i + 1 < end) {
                tiku_hline(s, row.x + 10, row.y + row.h - 1, row.w - 20,
                           tiku_dim(TIKU_C_PANEL, TIKU_C_DOC));
            }
            const char *name = e->ssid[0] ? e->ssid : "Hidden network";
            int is_saved = is_saved_ssid(st, e->ssid);
            const char *tag = is_cur ? "Connected"
                            : (is_saved ? "Saved" : pretty_auth(e->auth));
            int tag_w = tiku_text_width(font, tag);
            int bars_x = row.x + row.w - 28;
            int tag_x = bars_x - 12 - tag_w;
            int name_w = tag_x - (row.x + 10) - 8;
            if (name_w < 40) name_w = 40;
            tiku_rect_t nr = { row.x + 10, row.y, name_w, row.h };
            if (is_cur) {
                tiku_text(s, bold, nr.x, nr.y + (nr.h - bold->height) / 2 + bold->ascent,
                          name, col);
            } else {
                tiku_text_line_draw(s, nr, 0, name, col);
            }
            tiku_text(s, font, tag_x, row.y + (row.h - font->height) / 2 + font->ascent,
                      tag, chosen ? TIKU_C_SELTEXT
                                  : (is_cur ? TIKU_C_SUCCESS
                                            : (is_saved ? TIKU_C_SELECT : muted_doc)));
            draw_signal_bars(s, bars_x, row.y + (row.h + 13) / 2, e->rssi, chosen);
        }
        if (L.ap_bar.w && tiku_scroll_max(&st->ap_scroll) > 0) {
            tiku_ui_scrollbar_held(s, L.ap_bar,
                                   (float)st->ap_scroll.value / tiku_scroll_max(&st->ap_scroll),
                                   (float)st->ap_scroll.visible / st->ap_scroll.total,
                                   0, st->ap_scroll.arrow_dir);
        }
        if (st->focus_field == FIELD_NONE && tiku_dialog_focused(&st->dialog, CTL_WIFI_LIST)) {
            tiku_frame(s, L.ap_well, TIKU_C_FOCUS);
        }
        draw_btn(s, st, CTL_WIFI_VAULT, "Vault...", 0);
        draw_btn(s, st, CTL_WIFI_FORGET_SAVED, "Forget", 0);
        draw_btn(s, st, CTL_WIFI_DISC, "Disconnect", 0);
        {
            int sel_saved = st->ap_selected && is_saved_ssid(st, st->ap_ssid);
            draw_btn(s, st, CTL_WIFI_JOIN,
                     sel_saved ? "Connect"
                               : (st->ap_selected ? "Connect..." : "Join..."),
                     st->ap_selected);
        }
    } else if (st->tab == TAB_SLIP) {
        (void)tiku_ui_group(s, L.grp1, "Serial IP (SLIP)");
        int gx = L.grp1.x + 12;
        int gy = L.grp1.y + 26;
        tiku_text(s, font, gx, gy + font->ascent, "Link:", muted_panel);
        snprintf(line, sizeof line, "%s  (baud %lu)",
                 st->snap.slip_active ? "Enabled" : "Disabled",
                 (unsigned long)st->snap.slip_baud);
        tiku_text(s, bold, gx + 86, gy + bold->ascent, line, TIKU_C_TEXT);

        tiku_text(s, font, gx, gy + 28 + font->ascent, "Address:", muted_panel);
        tiku_text(s, font, gx + 86, gy + 28 + font->ascent, st->snap.ip_addr, TIKU_C_TEXT);

        tiku_text(s, font, gx, gy + 56 + font->ascent, "Gateway:", muted_panel);
        tiku_text(s, font, gx + 86, gy + 56 + font->ascent, st->snap.ip_gateway, TIKU_C_TEXT);

        tiku_text(s, font, gx, gy + 84 + font->ascent, "Packets:", muted_panel);
        snprintf(line, sizeof line, "%lu sent, %lu received",
                 (unsigned long)st->snap.slip_tx_pkts,
                 (unsigned long)st->snap.slip_rx_pkts);
        tiku_text(s, font, gx + 86, gy + 84 + font->ascent, line, TIKU_C_TEXT);

        tiku_text(s, font, gx, gy + 112 + font->ascent, "Errors:", muted_panel);
        snprintf(line, sizeof line, "%lu RX errors, %lu TX drops",
                 (unsigned long)st->snap.slip_rx_err,
                 (unsigned long)st->snap.slip_tx_drops);
        tiku_text(s, font, gx + 86, gy + 112 + font->ascent, line, TIKU_C_TEXT);
    } else if (st->tab == TAB_IPV4) {
        int can_edit = !is_transport_active(st, tv->id) && !is_transitioning(&st->snap);
        int g1x = L.grp1.x + 12;
        int g1y = L.grp1.y + 22;
        int g1w = L.grp1.w - 24;
        int col2 = g1x + g1w / 2 + 8;

        (void)tiku_ui_group(s, L.grp1, "IPv4 Address");
        draw_radio(s, st, CTL_MODE_DHCP, "Automatic (DHCP)", st->cfg_mode_dhcp);
        draw_radio(s, st, CTL_MODE_STATIC, "Manual (Static)", !st->cfg_mode_dhcp);
        if (!can_edit) {
            const char *hint = "Turn off interface to edit";
            int hw = tiku_text_width(font, hint);
            tiku_text(s, font, g1x + g1w - hw, g1y + (20 - font->height) / 2 + font->ascent,
                      hint, muted_panel);
        }

        tiku_text(s, font, g1x, g1y + 30 + font->ascent, "Address:", TIKU_C_TEXT);
        draw_field(s, st, L.field_rect[FIELD_ADDR], FIELD_ADDR, can_edit, 0);
        tiku_text(s, font, col2, g1y + 30 + font->ascent, "Netmask:", TIKU_C_TEXT);
        draw_field(s, st, L.field_rect[FIELD_MASK], FIELD_MASK, can_edit, 0);
        tiku_text(s, font, g1x, g1y + 60 + font->ascent, "Gateway:", TIKU_C_TEXT);
        draw_field(s, st, L.field_rect[FIELD_GW], FIELD_GW, can_edit, 0);
        tiku_text(s, font, col2, g1y + 60 + font->ascent, "DNS:", TIKU_C_TEXT);
        draw_field(s, st, L.field_rect[FIELD_DNS], FIELD_DNS, can_edit, 0);

        if (L.grp2.h > 40) {
            int g2x = L.grp2.x + 12;
            int dy = L.grp2.y + 22;
            (void)tiku_ui_group(s, L.grp2, "Lease & DNS");
            if ((tv->caps & SURFACE_NET_CAP_DHCP) && st->snap.has_dhcp) {
                snprintf(line, sizeof line, "DHCP: %s (%lus)",
                         st->snap.dhcp_state, (unsigned long)st->snap.dhcp_lease_s);
                tiku_text(s, font, g2x, dy + 4 + font->ascent, line, TIKU_C_TEXT);
                draw_btn(s, st, CTL_DHCP_RENEW, "Renew", 0);
                draw_btn(s, st, CTL_DHCP_RECONN, "Reconnect", 0);
                draw_btn(s, st, CTL_DHCP_REL, "Release", 0);
                dy += 34;
            }
            if (st->snap.has_dns) {
                snprintf(line, sizeof line, "Active DNS: %s  (override: %s)",
                         st->snap.dns_default, st->snap.dns_override);
                tiku_text(s, font, g2x, dy + font->ascent, line, TIKU_C_TEXT);
                tiku_text(s, font, g2x, dy + 26 + font->ascent, "Override:", TIKU_C_TEXT);
                draw_field(s, st, L.field_rect[FIELD_DNS_OVR], FIELD_DNS_OVR, 1, 0);
                draw_btn(s, st, CTL_DNS_SET, "Set", 0);
                draw_btn(s, st, CTL_DNS_AUTO, "Auto", 0);
                draw_btn(s, st, CTL_DNS_FLUSH, "Flush", 0);
            }
        }
        draw_btn(s, st, CTL_CFG_APPLY, "Apply", can_edit);
    } else if (st->tab == TAB_NTP) {
        (void)tiku_ui_group(s, L.grp1, "Network Time (NTP)");
        int gx = L.grp1.x + 12;
        int gy = L.grp1.y + 24;
        tiku_text(s, font, gx, gy + 5 + font->ascent, "Server:", TIKU_C_TEXT);
        draw_field(s, st, L.field_rect[FIELD_NTP_SRV], FIELD_NTP_SRV, 1, 0);

        tiku_text(s, font, gx, gy + 44 + font->ascent, "Status:", muted_panel);
        tiku_text(s, bold, gx + 76, gy + 44 + bold->ascent,
                  st->snap.ntp_state[0] ? st->snap.ntp_state : "idle", TIKU_C_TEXT);

        tiku_text(s, font, gx, gy + 70 + font->ascent, "Last sync:", muted_panel);
        if (st->snap.ntp_last_sync != 0u) {
            snprintf(line, sizeof line, "%lu (UTC)",
                     (unsigned long)st->snap.ntp_last_sync);
        } else {
            snprintf(line, sizeof line, "Never");
        }
        tiku_text(s, font, gx + 76, gy + 70 + font->ascent, line, TIKU_C_TEXT);

        if (st->snap.ntp_last_error[0] != '\0') {
            tiku_text(s, font, gx, gy + 96 + font->ascent, "Error:", muted_panel);
            tiku_text(s, font, gx + 76, gy + 96 + font->ascent,
                      st->snap.ntp_last_error, TIKU_C_DANGER);
        }
        draw_btn(s, st, CTL_NTP_SET, "Save", 0);
        draw_btn(s, st, CTL_NTP_SYNC, "Sync Time", 1);
    }

    if (st->notice[0] != '\0') {
        tiku_text_line_draw(s, L.status, 0, st->notice,
                            st->notice_err ? TIKU_C_DANGER : TIKU_C_TEXT);
    }
}

/*---------------------------------------------------------------------------*/
/* ACTIONS AND EVENT DISPATCH                                                */
/*---------------------------------------------------------------------------*/

static void open_join_modal(net_prefs_t *st)
{
    const surface_net_transport_view_t *tv = cur_transport(st);
    uint32_t caps = tv ? tv->caps : 0u;
    int chosen = tiku_list_chosen(&st->ap_list);

    wipe_secret_fields(st);
    st->join_remember = 1;
    st->modal = MODAL_JOIN;
    if (chosen >= 0 && (unsigned)chosen < st->snap.wifi_scan_count &&
        st->ap_selected && st->ap_scan_gen == st->snap.wifi_scan_gen) {
        const surface_net_scan_entry_t *e = &st->snap.wifi_scans[chosen];
        tiku_field_start(&st->fields[FIELD_SSID], e->ssid);
        if (!strcmp(e->auth, "open") && (caps & SURFACE_NET_CAP_WIFI_OPEN)) st->join_auth = 2;
        else if (!strcmp(e->auth, "wpa3") && (caps & SURFACE_NET_CAP_WIFI_WPA3)) st->join_auth = 1;
        else if (caps & SURFACE_NET_CAP_WIFI_WPA2) st->join_auth = 0;
        else if (caps & SURFACE_NET_CAP_WIFI_OPEN) st->join_auth = 2;
        else st->join_auth = 1;
    } else {
        tiku_field_start(&st->fields[FIELD_SSID], "");
        if (caps & SURFACE_NET_CAP_WIFI_WPA2) st->join_auth = 0;
        else if (caps & SURFACE_NET_CAP_WIFI_WPA3) st->join_auth = 1;
        else st->join_auth = 2;
    }
    tiku_field_input_init(&st->finputs[FIELD_SSID]);
    sync_text_focus(st, st->fields[FIELD_SSID].text[0] && st->join_auth != 2
                        ? FIELD_PASS : FIELD_SSID);
}

static void submit_join(net_prefs_t *st)
{
    const char *ssid = st->fields[FIELD_SSID].text;
    const char *pass = st->fields[FIELD_PASS].text;
    const char *auth = st->join_auth == 2 ? "open" : st->join_auth == 1 ? "wpa3" : "wpa2";
    int rc;

    if (ssid[0] == '\0') {
        set_notice(st, "Network name (SSID) is required.", 1);
        sync_text_focus(st, FIELD_SSID);
        return;
    }
    if (st->snap.has_saved_store) {
        if (st->join_remember) {
            char staged[128];
            int n = snprintf(staged, sizeof staged, "%s\t%s\t%s",
                             ssid, auth, st->join_auth == 2 ? "" : pass);
            if (n > 0 && (size_t)n < sizeof staged) {
                (void)surface_os_net_write("/surface/net/stage_wifi",
                                           staged, (size_t)n);
            }
            secure_zero(staged, sizeof staged);
        } else {
            (void)surface_os_net_write("/surface/net/stage_wifi", "clear", 5u);
        }
    }
    rc = surface_os_net_write("/sys/net/wifi/profiles/0/clear", "clear", 5u);
    if (rc == 0) rc = surface_os_net_write("/sys/net/wifi/profiles/0/ssid", ssid, strlen(ssid));
    if (rc == 0) rc = surface_os_net_write("/sys/net/wifi/profiles/0/auth", auth, strlen(auth));
    if (rc == 0 && st->join_auth != 2) {
        rc = surface_os_net_write("/sys/net/wifi/profiles/0/password", pass, strlen(pass));
    }
    if (rc == 0) {
        rc = surface_os_net_write("/sys/net/wifi/profiles/0/connect", "connect", 7u);
    }
    wipe_secret_fields(st);
    surface_net_snapshot_invalidate();
    if (rc != 0) {
        set_errno_notice(st, "Join", rc);
    } else {
        st->modal = MODAL_NONE;
        sync_text_focus(st, FIELD_NONE);
        set_notice(st, "Joining network...", 0);
    }
    refresh_snapshot(st, 0);
}

static void submit_vault(net_prefs_t *st, int save_op)
{
    const char *pass = st->fields[FIELD_VAULT].text;
    size_t len = strlen(pass);
    const char *path = save_op ? "/sys/net/wifi/vault/save"
                               : "/sys/net/wifi/vault/unlock";
    const char *label = save_op ? "Vault save" : "Vault unlock";
    int rc;

    if (len < 12u || len > 128u) {
        set_notice(st, "Passphrase must be 12 to 128 characters.", 1);
        return;
    }
    rc = surface_os_net_write(path, pass, len);
    wipe_secret_fields(st);
    surface_net_snapshot_invalidate();
    if (rc != 0) {
        set_errno_notice(st, label, rc);
    } else {
        st->modal = MODAL_NONE;
        sync_text_focus(st, FIELD_NONE);
        set_notice(st, save_op ? "Profile saved to vault." : "Vault unlocked.", 0);
    }
    refresh_snapshot(st, 0);
}

static void submit_config_apply(net_prefs_t *st)
{
    const surface_net_transport_view_t *tv = cur_transport(st);
    char path[72];
    int rc;

    if (tv == NULL) return;
    snprintf(path, sizeof path, "/sys/net/config/%s/mode", tv->id);
    rc = surface_os_net_write(path, st->cfg_mode_dhcp ? "dhcp" : "static",
                              st->cfg_mode_dhcp ? 4u : 6u);
    if (rc == 0 && !st->cfg_mode_dhcp) {
        snprintf(path, sizeof path, "/sys/net/config/%s/address", tv->id);
        rc = surface_os_net_write(path, st->fields[FIELD_ADDR].text,
                                  strlen(st->fields[FIELD_ADDR].text));
        if (rc == 0) {
            snprintf(path, sizeof path, "/sys/net/config/%s/netmask", tv->id);
            rc = surface_os_net_write(path, st->fields[FIELD_MASK].text,
                                      strlen(st->fields[FIELD_MASK].text));
        }
        if (rc == 0) {
            snprintf(path, sizeof path, "/sys/net/config/%s/gateway", tv->id);
            rc = surface_os_net_write(path, st->fields[FIELD_GW].text,
                                      strlen(st->fields[FIELD_GW].text));
        }
    }
    if (rc == 0 && st->fields[FIELD_DNS].text[0] != '\0') {
        snprintf(path, sizeof path, "/sys/net/config/%s/dns", tv->id);
        rc = surface_os_net_write(path, st->fields[FIELD_DNS].text,
                                  strlen(st->fields[FIELD_DNS].text));
    }
    if (rc == 0) {
        snprintf(path, sizeof path, "/sys/net/config/%s/apply", tv->id);
        rc = surface_os_net_write(path, "apply", 5u);
    }
    surface_net_snapshot_invalidate();
    if (rc != 0) {
        set_errno_notice(st, "Apply settings", rc);
    } else {
        st->cfg_dirty = 0;
        set_notice(st, "Settings applied.", 0);
    }
    refresh_snapshot(st, rc == 0);
}

static void handle_activation(net_prefs_t *st, int id, int64_t now_us)
{
    const surface_net_transport_view_t *tv = cur_transport(st);

    if (id >= CTL_TR0 && id <= CTL_TR3) {
        int idx = id - CTL_TR0;
        if ((unsigned)idx < st->snap.transport_count) {
            st->selected_tr = idx;
            sync_text_focus(st, FIELD_NONE);
            pick_valid_tab(st);
            load_config_fields(st, 1);
            set_notice(st, "", 0);
        }
        return;
    }
    if (id == CTL_TAB_WIFI || id == CTL_TAB_SLIP ||
        id == CTL_TAB_IPV4 || id == CTL_TAB_NTP) {
        st->tab = id - CTL_TAB_WIFI;
        sync_text_focus(st, FIELD_NONE);
        return;
    }
    if (id == CTL_AUTH_OPEN) {
        st->join_auth = 2;
        wipe_secret_fields(st);
        sync_text_focus(st, FIELD_SSID);
        return;
    }
    if (id == CTL_AUTH_WPA2) {
        st->join_auth = 0;
        sync_text_focus(st, st->fields[FIELD_SSID].text[0] ? FIELD_PASS : FIELD_SSID);
        return;
    }
    if (id == CTL_AUTH_WPA3) {
        st->join_auth = 1;
        sync_text_focus(st, st->fields[FIELD_SSID].text[0] ? FIELD_PASS : FIELD_SSID);
        return;
    }
    if (id == CTL_MODAL_SHOW) {
        st->show_secret = !st->show_secret;
        return;
    }
    if (id == CTL_MODAL_REMEMBER) {
        st->join_remember = !st->join_remember;
        return;
    }
    if (id == CTL_MODAL_CANCEL) {
        wipe_secret_fields(st);
        st->modal = MODAL_NONE;
        sync_text_focus(st, FIELD_NONE);
        set_notice(st, "", 0);
        return;
    }
    if (id == CTL_MODE_STATIC) { st->cfg_mode_dhcp = 0; st->cfg_dirty = 1; return; }
    if (id == CTL_MODE_DHCP)   { st->cfg_mode_dhcp = 1; st->cfg_dirty = 1; return; }
    if (id == CTL_WIFI_JOIN) {
        if (st->ap_selected && st->snap.has_saved_store &&
            is_saved_ssid(st, st->ap_ssid)) {
            if (net_write_and_refresh(st, "/surface/net/connect_saved",
                                      st->ap_ssid, "Connect") == 0) {
                set_notice(st, "Joining network...", 0);
            }
            return;
        }
        open_join_modal(st);
        return;
    }
    if (id == CTL_WIFI_VAULT) {
        wipe_secret_fields(st);
        st->modal = MODAL_VAULT;
        sync_text_focus(st, FIELD_VAULT);
        set_notice(st, "", 0);
        return;
    }

    /* Debounce mutating network requests to absorb double-taps. */
    if (now_us > 0 && st->last_action_us > 0 &&
        now_us - st->last_action_us < NET_DEBOUNCE_US) {
        return;
    }
    st->last_action_us = now_us;

    if (id == CTL_ENABLE && tv != NULL) {
        int on = is_transport_active(st, tv->id);
        if (net_write_and_refresh(st, "/sys/net/active",
                                  on ? "none" : tv->id,
                                  on ? "Disable" : "Enable") == 0) {
            set_notice(st, on ? "Interface turned off." : "Starting interface...", 0);
        }
    } else if (id == CTL_RETRY && tv != NULL) {
        if (net_write_and_refresh(st, "/sys/net/active", tv->id, "Retry") == 0) {
            set_notice(st, "Retrying activation...", 0);
        }
    } else if (id == CTL_WIFI_SCAN) {
        if (tv != NULL && !is_transport_active(st, tv->id)) {
            if (net_write_and_refresh(st, "/sys/net/active", tv->id, "Enable") == 0) {
                st->scan_pending = 1;
                st->scan_started_us = now_us > 0 ? now_us : monotonic_us();
                if (is_transport_active(st, tv->id) &&
                    (strcmp(st->snap.state, "idle") == 0 ||
                     strcmp(st->snap.state, "ready") == 0)) {
                    if (net_write_and_refresh(st, "/sys/net/wifi/scan",
                                              "start", "Scan") == 0) {
                        st->auto_scan = 0;
                        set_notice(st, "Scanning for networks...", 0);
                    } else {
                        st->scan_pending = 0;
                    }
                } else {
                    st->auto_scan = 1;
                    set_notice(st, "Turning on Wi-Fi to scan...", 0);
                }
            }
        } else if (net_write_and_refresh(st, "/sys/net/wifi/scan",
                                         "start", "Scan") == 0) {
            st->scan_pending = 1;
            st->auto_scan = 0;
            st->scan_started_us = now_us > 0 ? now_us : monotonic_us();
            set_notice(st, "Scanning for networks...", 0);
        }
    } else if (id == CTL_WIFI_DISC) {
        if (net_write_and_refresh(st, "/sys/net/wifi/disconnect",
                                  "disconnect", "Disconnect") == 0) {
            set_notice(st, "Disconnected.", 0);
        }
    } else if (id == CTL_WIFI_FORGET_SAVED) {
        const char *target = forget_target_ssid(st);
        if (target != NULL &&
            net_write_and_refresh(st, "/surface/net/forget_wifi",
                                  target, "Forget") == 0) {
            set_notice(st, "Network forgotten.", 0);
        }
    } else if (id == CTL_VAULT_SAVE) {
        submit_vault(st, 1);
    } else if (id == CTL_VAULT_UNLOCK) {
        submit_vault(st, 0);
    } else if (id == CTL_WIFI_FORGET) {
        if (net_write_and_refresh(st, "/sys/net/wifi/saved", "forget", "Forget") == 0) {
            wipe_secret_fields(st);
            st->modal = MODAL_NONE;
            sync_text_focus(st, FIELD_NONE);
            set_notice(st, "Saved profile erased.", 0);
        }
    } else if (id == CTL_MODAL_OK) {
        if (st->modal == MODAL_JOIN) submit_join(st);
    } else if (id == CTL_CFG_APPLY) {
        submit_config_apply(st);
    } else if (id == CTL_DHCP_RENEW) {
        if (net_write_and_refresh(st, "/sys/net/dhcp/action", "renew", "Renew") == 0) {
            set_notice(st, "DHCP renew requested.", 0);
        }
    } else if (id == CTL_DHCP_RECONN) {
        if (net_write_and_refresh(st, "/sys/net/dhcp/action", "start", "Reconnect") == 0) {
            set_notice(st, "DHCP discovery started.", 0);
        }
    } else if (id == CTL_DHCP_REL) {
        if (net_write_and_refresh(st, "/sys/net/dhcp/action", "release", "Release") == 0) {
            set_notice(st, "DHCP lease released.", 0);
        }
    } else if (id == CTL_DNS_SET) {
        const char *v = st->fields[FIELD_DNS_OVR].text;
        if (net_write_and_refresh(st, "/sys/net/dns/override", v, "Set DNS") == 0) {
            set_notice(st, "DNS override saved.", 0);
        }
    } else if (id == CTL_DNS_AUTO) {
        if (net_write_and_refresh(st, "/sys/net/dns/override", "auto", "Auto DNS") == 0) {
            set_notice(st, "Using automatic DNS.", 0);
        }
    } else if (id == CTL_DNS_FLUSH) {
        if (net_write_and_refresh(st, "/sys/net/dns/cache_flush", "flush", "Flush DNS") == 0) {
            set_notice(st, "DNS cache cleared.", 0);
        }
    } else if (id == CTL_NTP_SET) {
        const char *v = st->fields[FIELD_NTP_SRV].text;
        if (net_write_and_refresh(st, "/sys/net/ntp/server", v, "Set NTP server") == 0) {
            set_notice(st, "Time server saved.", 0);
        }
    } else if (id == CTL_NTP_SYNC) {
        if (net_write_and_refresh(st, "/sys/net/ntp/sync", "sync", "Sync Time") == 0) {
            set_notice(st, "Synchronizing clock...", 0);
        }
    }
}

static int handle_ap_list(net_prefs_t *st, const tiku_event_t *ev, const net_layout_t *L)
{
    if (st->modal != MODAL_NONE || st->tab != TAB_WIFI) return 0;
    if (ev->type == TIKU_EVENT_WHEEL && rect_has(L->ap_well, ev->x, ev->y) && ev->dy) {
        int next = tiku_scroll_to(&st->ap_scroll, st->ap_list.top + ev->dy);
        tiku_list_scroll_to(&st->ap_list, next, L->ap_rows);
        return 1;
    }
    if (ev->type == TIKU_EVENT_POINTER_DOWN && ev->button == 1 &&
        rect_has(L->ap_well, ev->x, ev->y)) {
        sync_text_focus(st, FIELD_NONE);
        st->dialog.focus = CTL_WIFI_LIST;
        st->dialog.keyboard = 0;
        if (rect_has(L->ap_bar, ev->x, ev->y)) {
            int track = L->ap_bar.h - 2 * NET_BAR_W;
            int at = ev->y - L->ap_bar.y;
            st->ap_drag = 2;
            int next = tiku_scroll_press(&st->ap_scroll, track, at - NET_BAR_W);
            tiku_list_scroll_to(&st->ap_list, next, L->ap_rows);
        } else {
            st->ap_drag = 1;
            st->ap_press_y = ev->y;
            st->ap_press_top = st->ap_list.top;
            st->ap_press_row = tiku_list_at(&st->ap_list, L->ap_rows, ev->x, ev->y);
        }
        return 1;
    }
    if (st->ap_drag && ev->type == TIKU_EVENT_POINTER_MOVE) {
        if (st->ap_drag == 2 && st->ap_scroll.tracking) {
            int track = L->ap_bar.h - 2 * NET_BAR_W;
            int next = tiku_scroll_drag(&st->ap_scroll, track, ev->y - L->ap_bar.y - NET_BAR_W);
            tiku_list_scroll_to(&st->ap_list, next, L->ap_rows);
        } else if (st->ap_drag == 1) {
            int next = tiku_scroll_to(&st->ap_scroll,
                                      st->ap_press_top + (st->ap_press_y - ev->y) / NET_ROW_H);
            tiku_list_scroll_to(&st->ap_list, next, L->ap_rows);
        }
        return 1;
    }
    if (st->ap_drag && ev->type == TIKU_EVENT_POINTER_UP && ev->button == 1) {
        if (st->ap_drag == 1) {
            int row = tiku_list_at(&st->ap_list, L->ap_rows, ev->x, ev->y);
            if (row >= 0 && row == st->ap_press_row &&
                (unsigned)row < st->snap.wifi_scan_count) {
                const surface_net_scan_entry_t *e = &st->snap.wifi_scans[row];
                const surface_net_transport_view_t *tv = cur_transport(st);
                int dbl = (st->ap_last_row == row && st->ap_last_tap_us > 0 &&
                           ev->time_us > st->ap_last_tap_us &&
                           ev->time_us - st->ap_last_tap_us <= NET_DBLTAP_US);
                tiku_list_select_only(&st->ap_list, row);
                st->ap_selected = 1;
                st->ap_scan_gen = st->snap.wifi_scan_gen;
                snprintf(st->ap_ssid, sizeof st->ap_ssid, "%s", e->ssid);
                snprintf(st->ap_auth, sizeof st->ap_auth, "%s", e->auth);
                snprintf(st->ap_bssid, sizeof st->ap_bssid, "%s", e->bssid);
                st->ap_last_row = row;
                st->ap_last_tap_us = ev->time_us;
                if (dbl && tv != NULL && is_transport_active(st, tv->id)) {
                    st->ap_last_row = -1;
                    st->ap_last_tap_us = 0;
                    if (st->snap.has_saved_store && is_saved_ssid(st, st->ap_ssid)) {
                        if (net_write_and_refresh(st, "/surface/net/connect_saved",
                                                  st->ap_ssid, "Connect") == 0) {
                            set_notice(st, "Joining network...", 0);
                        }
                    } else {
                        open_join_modal(st);
                    }
                }
            }
        }
        st->ap_drag = 0;
        tiku_scroll_release(&st->ap_scroll);
        return 1;
    }
    return 0;
}

static int net_event(void *state, const tiku_event_t *ev)
{
    net_prefs_t *st = state;
    net_layout_t L;
    int dirty = 0;

    if (ev->type == TIKU_EVENT_CLOSE ||
        (ev->type == TIKU_EVENT_KEY_DOWN && (ev->modifiers & TIKU_MOD_CMD) &&
         (ev->key == 'w' || ev->key == 'q'))) {
        wipe_secret_fields(st);
        sync_text_focus(st, FIELD_NONE);
        return 1;
    }
    if (ev->type == TIKU_EVENT_RESIZE) {
        st->w = ev->width;
        st->h = ev->height;
        request_redraw(st);
        return 0;
    }
    if (ev->type == TIKU_EVENT_DEACTIVATED) {
        st->ap_drag = 0;
        sync_text_focus(st, FIELD_NONE);
        request_redraw(st);
        return 0;
    }

    compute_layout(st, &L);

    if (ev->type == TIKU_EVENT_POINTER_DOWN && ev->button == 1) {
        int hit_field = FIELD_NONE;
        const surface_net_transport_view_t *tv = cur_transport(st);
        int cfg_ok = tv != NULL && !is_transport_active(st, tv->id) &&
                     !is_transitioning(&st->snap);
        for (int f = 0; f < FIELD_COUNT; f++) {
            if (rect_has(L.field_rect[f], ev->x, ev->y)) {
                if ((f == FIELD_ADDR || f == FIELD_MASK ||
                     f == FIELD_GW || f == FIELD_DNS) && !cfg_ok) {
                    continue;
                }
                hit_field = f;
                break;
            }
        }
        if (hit_field != FIELD_NONE) {
            sync_text_focus(st, hit_field);
            (void)tiku_field_event(&st->fields[hit_field], &st->finputs[hit_field],
                                   ev, L.field_rect[hit_field], 1);
            request_redraw(st);
            return 0;
        }
    }

    if (st->focus_field != FIELD_NONE &&
        (ev->type == TIKU_EVENT_KEY_DOWN || ev->type == TIKU_EVENT_TEXT_INPUT)) {
        int f = st->focus_field;
        tiku_field_result_t r = tiku_field_event(&st->fields[f], &st->finputs[f],
                                                 ev, L.field_rect[f], 1);
        if (r == TIKU_FIELD_HANDLED) {
            if (f == FIELD_ADDR || f == FIELD_MASK || f == FIELD_GW || f == FIELD_DNS) {
                st->cfg_dirty = 1;
            }
            request_redraw(st);
            return 0;
        }
        if (r == TIKU_FIELD_COMMITTED) {
            if (st->modal == MODAL_JOIN) {
                handle_activation(st, CTL_MODAL_OK, ev->time_us);
            } else if (st->modal == MODAL_VAULT) {
                int locked = (strcmp(st->snap.vault_state, "locked") == 0);
                handle_activation(st, locked ? CTL_VAULT_UNLOCK : CTL_VAULT_SAVE,
                                  ev->time_us);
            } else if (f == FIELD_DNS_OVR) {
                handle_activation(st, CTL_DNS_SET, ev->time_us);
            } else if (f == FIELD_NTP_SRV) {
                handle_activation(st, CTL_NTP_SET, ev->time_us);
            } else {
                handle_activation(st, CTL_CFG_APPLY, ev->time_us);
            }
            request_redraw(st);
            return 0;
        }
        if (r == TIKU_FIELD_CANCELLED) {
            if (st->modal != MODAL_NONE) handle_activation(st, CTL_MODAL_CANCEL, ev->time_us);
            else sync_text_focus(st, FIELD_NONE);
            request_redraw(st);
            return 0;
        }
    }

    if (handle_ap_list(st, ev, &L)) {
        dirty = 1;
    } else {
        tiku_dialog_result_t res = tiku_dialog_event(&st->dialog, ev);
        if (res.taken) dirty = 1;
        if (res.activated != TIKU_DIALOG_NONE) {
            if (ev->type == TIKU_EVENT_POINTER_UP && st->modal == MODAL_NONE) {
                sync_text_focus(st, FIELD_NONE);
            }
            handle_activation(st, res.activated, ev->time_us);
            dirty = 1;
        }
    }

    if (dirty) request_redraw(st);
    return 0;
}

static void net_tick(void *state, int64_t now_us)
{
    net_prefs_t *st = state;
    int changed = 0;

    if (now_us - st->last_poll_us < NET_POLL_US && now_us >= st->last_poll_us) {
        return;
    }
    st->last_poll_us = now_us;
    surface_net_snapshot_t before = st->snap;
    refresh_snapshot(st, 0);
    if (st->auto_scan) {
        const surface_net_transport_view_t *tv = cur_transport(st);
        if (tv != NULL && is_transport_active(st, tv->id) &&
            (strcmp(st->snap.state, "idle") == 0 ||
             strcmp(st->snap.state, "ready") == 0)) {
            st->auto_scan = 0;
            if (net_write_and_refresh(st, "/sys/net/wifi/scan",
                                      "start", "Scan") == 0) {
                st->scan_pending = 1;
                st->scan_started_us = now_us;
                set_notice(st, "Scanning for networks...", 0);
            } else {
                st->scan_pending = 0;
            }
            changed = 1;
        }
    }
    if (st->scan_pending && st->scan_started_us > 0 &&
        now_us > st->scan_started_us &&
        now_us - st->scan_started_us >= NET_SCAN_TMO_US) {
        st->scan_pending = 0;
        st->auto_scan = 0;
        st->scan_started_us = 0;
        set_notice(st, "Scan timed out. Tap Scan to retry.", 1);
        changed = 1;
    }
    if (changed || memcmp(&before, &st->snap, sizeof before) != 0) {
        request_redraw(st);
    }
}

static int net_start(void **state, const tiku_app_services_t *services)
{
    net_prefs_t *st = calloc(1u, sizeof *st);
    if (st == NULL) return -1;

    surface_net_icons_init();
    st->services = services;
    st->w = NET_WIN_W;
    st->h = NET_WIN_H;
    st->focus_field = FIELD_NONE;
    st->ap_last_row = -1;
    tiku_dialog_init(&st->dialog);
    tiku_list_init(&st->ap_list, 1);
    tiku_list_set_row_h(&st->ap_list, NET_ROW_H);
    tiku_scroll_init(&st->ap_scroll, 1);
    for (int f = 0; f < FIELD_COUNT; f++) {
        tiku_field_start(&st->fields[f], "");
        tiku_field_input_init(&st->finputs[f]);
    }

    refresh_snapshot(st, 1);

    if (services && services->open_drawn && services->redraw) {
        st->id = services->open_drawn(services->ctx, "Network",
                                      st->w, st->h, net_paint, st);
    } else if (services && services->open) {
        st->id = services->open(services->ctx, "Network", st->w, st->h);
    }
    if (!st->id) {
        wipe_secret_fields(st);
        free(st);
        return -1;
    }
    if (services->sizeable) services->sizeable(services->ctx, st->id);
    request_redraw(st);
    *state = st;
    return 0;
}

static void net_stop(void *state)
{
    net_prefs_t *st = state;
    if (st == NULL) return;
    wipe_secret_fields(st);
    sync_text_focus(st, FIELD_NONE);
    free(st);
}

const tiku_app_descriptor_t surface_network_prefs_app = {
    .id = "org.tikuos.network-prefs",
    .name = "Network",
    .start = net_start,
    .stop = net_stop,
    .event = net_event,
    .tick = net_tick
};
