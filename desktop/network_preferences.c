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
#include "tiku_dialog.h"
#include "tiku_field.h"
#include "tiku_field_event.h"
#include "tiku_font.h"
#include "tiku_gfx.h"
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

#define NET_WIN_W          560
#define NET_WIN_H          410
#define NET_PAD            10
#define NET_ROW_H          26
#define NET_BAR_W          16
#define NET_POLL_US        250000
#define NET_TRAY_POLL_US   500000
#define NET_DEBOUNCE_US    200000

/*---------------------------------------------------------------------------*/
/* SHARED SNAPSHOT AND PASSIVE VFS READER                                    */
/*---------------------------------------------------------------------------*/

static surface_net_snapshot_t shared_snap;
static int                    shared_valid;
static int64_t                shared_stamp_us;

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
        char tok[24];
        size_t n = 0u;
        while (*p == ' ' || *p == '\t' || *p == ',' || *p == '\n' || *p == '\r') p++;
        while (*p != '\0' && *p != ' ' && *p != '\t' && *p != ',' &&
               *p != '\n' && *p != '\r') {
            if (n + 1u < sizeof tok) tok[n++] = *p;
            p++;
        }
        tok[n] = '\0';
        if (n == 0u) continue;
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
        /* Kernel VFS format: "<bssid> channel=N rssi_dbm=M [auth=X] ssid=..." */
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
        /* Fallback format: "SSID rssi ch auth" or plain SSID. */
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
        }
        if (vfs_read_str("/sys/net/wifi/vault/state", out->vault_state,
                         sizeof out->vault_state) >= 0) {
            out->has_vault = 1;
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
        return 1; /* changed mid-read: retry */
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

void surface_net_tray_status_at(int64_t now_us, int *available, char *icon,
                                size_t icon_cap, char *tip, size_t tip_cap)
{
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
    if (icon && icon_cap) snprintf(icon, icon_cap, "section_radio");
    if (tip && tip_cap) {
        if (!strcmp(shared_snap.state, "ready")) {
            snprintf(tip, tip_cap, "Network: %s %s",
                     shared_snap.active[0] ? shared_snap.active : "online",
                     shared_snap.ip_addr);
        } else if (!strcmp(shared_snap.state, "failed")) {
            snprintf(tip, tip_cap, "Network: Failed");
        } else if (!strcmp(shared_snap.state, "starting") ||
                   !strcmp(shared_snap.state, "joining") ||
                   !strcmp(shared_snap.state, "acquiring")) {
            snprintf(tip, tip_cap, "Network: Connecting");
        } else if (!strcmp(shared_snap.state, "stopping")) {
            snprintf(tip, tip_cap, "Network: Stopping");
        } else if (!strcmp(shared_snap.state, "idle")) {
            snprintf(tip, tip_cap, "Network: %s idle", shared_snap.active);
        } else {
            snprintf(tip, tip_cap, "Network: Offline");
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
    MODAL_VAULT_SAVE,
    MODAL_VAULT_UNLOCK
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
    CTL_WIFI_SCAN,
    CTL_WIFI_JOIN,
    CTL_WIFI_DISC,
    CTL_VAULT_SAVE,
    CTL_VAULT_UNLOCK,
    CTL_WIFI_FORGET,
    /* Modal controls */
    CTL_AUTH_OPEN,
    CTL_AUTH_WPA2,
    CTL_AUTH_WPA3,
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
    CTL_NTP_SYNC,
    CTL_MAX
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
} net_prefs_t;

typedef struct {
    tiku_rect_t header;
    tiku_rect_t tr_btn[SURFACE_NET_TRANSPORTS_MAX];
    tiku_rect_t enable_btn;
    tiku_rect_t status_box;
    tiku_rect_t retry_btn;
    tiku_rect_t tab_btn[4];
    tiku_rect_t body;
    tiku_rect_t footer;
    /* Wi-Fi sub-rects */
    tiku_rect_t ap_well, ap_rows, ap_bar;
    tiku_rect_t wifi_scan, wifi_join, wifi_disc;
    tiku_rect_t vault_bar, vault_save, vault_unlock, wifi_forget;
    /* Modal sub-rects */
    tiku_rect_t field_rect[FIELD_COUNT];
    tiku_rect_t auth_open, auth_wpa2, auth_wpa3;
    tiku_rect_t modal_ok, modal_cancel;
    /* IPv4 & DNS sub-rects */
    tiku_rect_t mode_static, mode_dhcp, cfg_apply;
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
    /* Match by SSID + auth (+ BSSID when present) across scan updates. */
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
        if (next.wifi_scan_count == 0u) {
            set_notice(st, "Scan complete: no networks found.", 0);
        } else {
            set_notice(st, "Scan complete.", 0);
        }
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

static const char *human_state(const surface_net_snapshot_t *s)
{
    if (!strcmp(s->state, "offline")) return "Offline";
    if (!strcmp(s->state, "starting")) return "Starting...";
    if (!strcmp(s->state, "idle")) return "Idle (not connected)";
    if (!strcmp(s->state, "joining")) return "Joining network...";
    if (!strcmp(s->state, "acquiring")) return "Getting address...";
    if (!strcmp(s->state, "ready")) return "Connected";
    if (!strcmp(s->state, "stopping")) return "Stopping...";
    if (!strcmp(s->state, "failed")) return "Failed";
    return s->state[0] ? s->state : "Offline";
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
    int y = NET_PAD;

    memset(L, 0, sizeof *L);
    tiku_dialog_begin(&st->dialog, TIKU_DIALOG_NONE,
                      st->modal ? CTL_MODAL_CANCEL : TIKU_DIALOG_NONE);

    /* Header row: icon + title + transport buttons + Enable/Disable switch. */
    L->header = (tiku_rect_t){ x, y, w, 30 };
    L->enable_btn = (tiku_rect_t){ x + w - 92, y + 1, 92, 28 };
    int tx = x + 114;
    for (unsigned i = 0u; i < st->snap.transport_count; i++) {
        L->tr_btn[i] = (tiku_rect_t){ tx, y + 2, 68, 26 };
        tx += 72;
        tiku_dialog_add(&st->dialog, (int)(CTL_TR0 + i), L->tr_btn[i],
                        TIKU_DIALOG_BUTTON, st->modal == MODAL_NONE);
    }
    tiku_dialog_add(&st->dialog, CTL_ENABLE, L->enable_btn, TIKU_DIALOG_BUTTON,
                    st->snap.available && tv != NULL &&
                    !is_transitioning(&st->snap) && st->modal == MODAL_NONE);

    /* Status strip. */
    y += 36;
    L->status_box = (tiku_rect_t){ x, y, w, 34 };
    if (strcmp(st->snap.state, "failed") == 0 && tv != NULL) {
        L->retry_btn = (tiku_rect_t){ x + w - 76, y + 4, 70, 26 };
        tiku_dialog_add(&st->dialog, CTL_RETRY, L->retry_btn,
                        TIKU_DIALOG_BUTTON, st->modal == MODAL_NONE);
    }

    /* Capability-driven tabs. */
    y += 40;
    int tab_x = x;
    if (st->snap.available && is_wifi_caps(caps)) {
        L->tab_btn[TAB_WIFI] = (tiku_rect_t){ tab_x, y, 76, 26 };
        tab_x += 80;
        tiku_dialog_add(&st->dialog, CTL_TAB_WIFI, L->tab_btn[TAB_WIFI],
                        TIKU_DIALOG_BUTTON, st->modal == MODAL_NONE);
    }
    if (st->snap.available && (caps & SURFACE_NET_CAP_LINK_COUNTERS)) {
        L->tab_btn[TAB_SLIP] = (tiku_rect_t){ tab_x, y, 76, 26 };
        tab_x += 80;
        tiku_dialog_add(&st->dialog, CTL_TAB_SLIP, L->tab_btn[TAB_SLIP],
                        TIKU_DIALOG_BUTTON, st->modal == MODAL_NONE);
    }
    if (st->snap.available && tv != NULL) {
        L->tab_btn[TAB_IPV4] = (tiku_rect_t){ tab_x, y, 88, 26 };
        tab_x += 92;
        tiku_dialog_add(&st->dialog, CTL_TAB_IPV4, L->tab_btn[TAB_IPV4],
                        TIKU_DIALOG_BUTTON, st->modal == MODAL_NONE);
    }
    if (st->snap.available && st->snap.has_ntp) {
        L->tab_btn[TAB_NTP] = (tiku_rect_t){ tab_x, y, 76, 26 };
        tiku_dialog_add(&st->dialog, CTL_TAB_NTP, L->tab_btn[TAB_NTP],
                        TIKU_DIALOG_BUTTON, st->modal == MODAL_NONE);
    }

    y += 30;
    L->footer = (tiku_rect_t){ x, st->h - 28, w, 20 };
    L->body = (tiku_rect_t){ x, y, w, L->footer.y - y - 6 };

    if (!st->snap.available || tv == NULL) {
        tiku_dialog_end(&st->dialog);
        return;
    }

    int bx = L->body.x + 8;
    int by = L->body.y + 8;
    int bw = L->body.w - 16;

    if (st->modal == MODAL_JOIN) {
        L->field_rect[FIELD_SSID] = (tiku_rect_t){ bx + 90, by + 26, bw - 90, 26 };
        int ax = bx + 90;
        if (caps & SURFACE_NET_CAP_WIFI_OPEN) {
            L->auth_open = (tiku_rect_t){ ax, by + 60, 68, 26 };
            ax += 74;
            tiku_dialog_add(&st->dialog, CTL_AUTH_OPEN, L->auth_open,
                            TIKU_DIALOG_BUTTON, 1);
        }
        if (caps & SURFACE_NET_CAP_WIFI_WPA2) {
            L->auth_wpa2 = (tiku_rect_t){ ax, by + 60, 68, 26 };
            ax += 74;
            tiku_dialog_add(&st->dialog, CTL_AUTH_WPA2, L->auth_wpa2,
                            TIKU_DIALOG_BUTTON, 1);
        }
        if (caps & SURFACE_NET_CAP_WIFI_WPA3) {
            L->auth_wpa3 = (tiku_rect_t){ ax, by + 60, 68, 26 };
            tiku_dialog_add(&st->dialog, CTL_AUTH_WPA3, L->auth_wpa3,
                            TIKU_DIALOG_BUTTON, 1);
        }
        if (st->join_auth != 2) {
            L->field_rect[FIELD_PASS] = (tiku_rect_t){ bx + 90, by + 94, bw - 90, 26 };
        }
        L->modal_cancel = (tiku_rect_t){ bx + bw - 184, L->body.y + L->body.h - 36, 86, 28 };
        L->modal_ok = (tiku_rect_t){ bx + bw - 90, L->body.y + L->body.h - 36, 90, 28 };
        tiku_dialog_add(&st->dialog, CTL_MODAL_CANCEL, L->modal_cancel, TIKU_DIALOG_BUTTON, 1);
        tiku_dialog_add(&st->dialog, CTL_MODAL_OK, L->modal_ok, TIKU_DIALOG_BUTTON, 1);
    } else if (st->modal == MODAL_VAULT_SAVE || st->modal == MODAL_VAULT_UNLOCK) {
        L->field_rect[FIELD_VAULT] = (tiku_rect_t){ bx + 100, by + 56, bw - 100, 26 };
        L->modal_cancel = (tiku_rect_t){ bx + bw - 184, L->body.y + L->body.h - 36, 86, 28 };
        L->modal_ok = (tiku_rect_t){ bx + bw - 90, L->body.y + L->body.h - 36, 90, 28 };
        tiku_dialog_add(&st->dialog, CTL_MODAL_CANCEL, L->modal_cancel, TIKU_DIALOG_BUTTON, 1);
        tiku_dialog_add(&st->dialog, CTL_MODAL_OK, L->modal_ok, TIKU_DIALOG_BUTTON, 1);
    } else if (st->tab == TAB_WIFI) {
        int has_vault = (caps & SURFACE_NET_CAP_WIFI_VAULT) && st->snap.has_vault;
        int bottom_h = has_vault ? 68 : 34;
        int act_y = L->body.y + L->body.h - bottom_h;
        int wifi_on = is_transport_active(st, tv->id);
        int joined = wifi_on && (strcmp(st->snap.wifi_state, "connected") == 0 ||
                                 strcmp(st->snap.wifi_state, "joined") == 0 ||
                                 strcmp(st->snap.state, "ready") == 0 ||
                                 strcmp(st->snap.state, "acquiring") == 0);

        L->ap_well = (tiku_rect_t){ bx, by + 20, bw, act_y - (by + 20) - 8 };
        L->ap_rows = tiku_inset(L->ap_well, 2);
        int visible = tiku_list_visible_rows(&st->ap_list, L->ap_rows);
        tiku_scroll_set_range(&st->ap_scroll, st->ap_list.count, visible);
        tiku_list_scroll_to(&st->ap_list, st->ap_scroll.value, L->ap_rows);
        if (st->ap_list.count > visible) {
            L->ap_rows.w -= NET_BAR_W;
            L->ap_bar = (tiku_rect_t){ L->ap_rows.x + L->ap_rows.w, L->ap_rows.y,
                                       NET_BAR_W, L->ap_rows.h };
        }
        L->wifi_scan = (tiku_rect_t){ bx, act_y, 84, 28 };
        L->wifi_join = (tiku_rect_t){ bx + 90, act_y, 84, 28 };
        L->wifi_disc = (tiku_rect_t){ bx + 180, act_y, 96, 28 };
        tiku_dialog_add(&st->dialog, CTL_WIFI_SCAN, L->wifi_scan, TIKU_DIALOG_BUTTON,
                        wifi_on && (caps & SURFACE_NET_CAP_WIFI_SCAN) &&
                        !st->scan_pending);
        tiku_dialog_add(&st->dialog, CTL_WIFI_JOIN, L->wifi_join, TIKU_DIALOG_BUTTON,
                        wifi_on);
        tiku_dialog_add(&st->dialog, CTL_WIFI_DISC, L->wifi_disc, TIKU_DIALOG_BUTTON,
                        joined);
        if (has_vault) {
            int vy = act_y + 34;
            L->vault_bar = (tiku_rect_t){ bx, vy, bw, 28 };
            L->vault_save = (tiku_rect_t){ bx + bw - 260, vy, 82, 28 };
            L->vault_unlock = (tiku_rect_t){ bx + bw - 172, vy, 82, 28 };
            L->wifi_forget = (tiku_rect_t){ bx + bw - 84, vy, 84, 28 };
            tiku_dialog_add(&st->dialog, CTL_VAULT_SAVE, L->vault_save,
                            TIKU_DIALOG_BUTTON, 1);
            tiku_dialog_add(&st->dialog, CTL_VAULT_UNLOCK, L->vault_unlock,
                            TIKU_DIALOG_BUTTON, 1);
            tiku_dialog_add(&st->dialog, CTL_WIFI_FORGET, L->wifi_forget,
                            TIKU_DIALOG_BUTTON, 1);
        }
    } else if (st->tab == TAB_IPV4) {
        int active_this = is_transport_active(st, tv->id);
        int can_edit = !active_this && !is_transitioning(&st->snap);
        int has_dhcp = (caps & SURFACE_NET_CAP_DHCP) != 0u;
        int dhcp_live = active_this && st->snap.has_dhcp &&
                        strcmp(tv->mode, "dhcp") == 0;

        L->mode_static = (tiku_rect_t){ bx + 70, by, 78, 24 };
        tiku_dialog_add(&st->dialog, CTL_MODE_STATIC, L->mode_static,
                        TIKU_DIALOG_BUTTON, can_edit);
        if (has_dhcp) {
            L->mode_dhcp = (tiku_rect_t){ bx + 154, by, 78, 24 };
            tiku_dialog_add(&st->dialog, CTL_MODE_DHCP, L->mode_dhcp,
                            TIKU_DIALOG_BUTTON, can_edit);
        }
        L->cfg_apply = (tiku_rect_t){ bx + bw - 82, by, 82, 24 };
        tiku_dialog_add(&st->dialog, CTL_CFG_APPLY, L->cfg_apply,
                        TIKU_DIALOG_BUTTON, can_edit);

        int col2 = bx + bw / 2 + 6;
        int fw = bw / 2 - 80;
        L->field_rect[FIELD_ADDR] = (tiku_rect_t){ bx + 70, by + 32, fw, 24 };
        L->field_rect[FIELD_MASK] = (tiku_rect_t){ col2 + 68, by + 32, fw, 24 };
        L->field_rect[FIELD_GW]   = (tiku_rect_t){ bx + 70, by + 62, fw, 24 };
        L->field_rect[FIELD_DNS]  = (tiku_rect_t){ col2 + 68, by + 62, fw, 24 };

        int dy = by + 98;
        if (has_dhcp && st->snap.has_dhcp) {
            int rx = bx + bw - 252;
            if (caps & SURFACE_NET_CAP_DHCP_RENEW) {
                L->dhcp_renew = (tiku_rect_t){ rx, dy, 78, 24 };
                tiku_dialog_add(&st->dialog, CTL_DHCP_RENEW, L->dhcp_renew,
                                TIKU_DIALOG_BUTTON,
                                dhcp_live && !strcmp(st->snap.dhcp_state, "bound"));
            }
            L->dhcp_reconn = (tiku_rect_t){ rx + 82, dy, 88, 24 };
            L->dhcp_rel = (tiku_rect_t){ rx + 174, dy, 78, 24 };
            tiku_dialog_add(&st->dialog, CTL_DHCP_RECONN, L->dhcp_reconn,
                            TIKU_DIALOG_BUTTON, dhcp_live);
            tiku_dialog_add(&st->dialog, CTL_DHCP_REL, L->dhcp_rel,
                            TIKU_DIALOG_BUTTON, dhcp_live);
            dy += 34;
        }
        if (st->snap.has_dns) {
            L->field_rect[FIELD_DNS_OVR] = (tiku_rect_t){ bx + 70, dy + 22, 148, 24 };
            L->dns_set = (tiku_rect_t){ bx + 224, dy + 22, 74, 24 };
            L->dns_auto = (tiku_rect_t){ bx + 304, dy + 22, 66, 24 };
            L->dns_flush = (tiku_rect_t){ bx + 376, dy + 22, 92, 24 };
            tiku_dialog_add(&st->dialog, CTL_DNS_SET, L->dns_set, TIKU_DIALOG_BUTTON, 1);
            tiku_dialog_add(&st->dialog, CTL_DNS_AUTO, L->dns_auto, TIKU_DIALOG_BUTTON, 1);
            tiku_dialog_add(&st->dialog, CTL_DNS_FLUSH, L->dns_flush, TIKU_DIALOG_BUTTON, 1);
        }
    } else if (st->tab == TAB_NTP) {
        L->field_rect[FIELD_NTP_SRV] = (tiku_rect_t){ bx + 84, by + 26, bw - 178, 26 };
        L->ntp_set = (tiku_rect_t){ bx + bw - 88, by + 26, 88, 26 };
        L->ntp_sync = (tiku_rect_t){ bx, by + 66, 108, 28 };
        tiku_dialog_add(&st->dialog, CTL_NTP_SET, L->ntp_set, TIKU_DIALOG_BUTTON, 1);
        tiku_dialog_add(&st->dialog, CTL_NTP_SYNC, L->ntp_sync, TIKU_DIALOG_BUTTON,
                        strcmp(st->snap.state, "ready") == 0 &&
                        strcmp(st->snap.ntp_state, "resolving") != 0 &&
                        strcmp(st->snap.ntp_state, "querying") != 0);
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

static void draw_btn(tiku_surface_t *s, const tiku_dialog_t *d, int id,
                     const char *label, int active_highlight)
{
    const tiku_dialog_control_t *c = find_ctl(d, id);
    if (c == NULL || c->rect.w <= 0) return;
    unsigned flags = (c->enabled ? 0u : TIKU_S_DISABLED) |
                     (active_highlight ? TIKU_S_DEFAULT : 0u) |
                     (tiku_dialog_focused(d, id) ? TIKU_S_FOCUS : 0u) |
                     (tiku_dialog_pressed(d, id) ? TIKU_S_PRESSED : 0u);
    tiku_ui_button(s, c->rect, label, flags);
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

static void net_paint(void *app, uint32_t id, tiku_surface_t *s)
{
    net_prefs_t *st = app;
    net_layout_t L;
    const tiku_font_t *font = tiku_font_plain();
    const tiku_font_t *bold = tiku_font_bold();
    const surface_net_transport_view_t *tv = cur_transport(st);
    char line[128];

    (void)id;
    st->w = s->w;
    st->h = s->h;
    compute_layout(st, &L);
    tiku_ui_panel(s, (tiku_rect_t){ 0, 0, s->w, s->h });

    /* Header */
    (void)tiku_icon_paint(s, "section_radio", L.header.x, L.header.y, 28);
    tiku_text(s, bold, L.header.x + 36,
              L.header.y + (L.header.h - bold->height) / 2 + bold->ascent,
              "Network", TIKU_C_TEXT);
    for (unsigned i = 0u; i < st->snap.transport_count; i++) {
        draw_btn(s, &st->dialog, (int)(CTL_TR0 + i), st->snap.transports[i].id,
                 (int)i == st->selected_tr);
    }
    if (tv != NULL) {
        int on = is_transport_active(st, tv->id);
        draw_btn(s, &st->dialog, CTL_ENABLE, on ? "Disable" : "Enable", on);
    }

    /* Status strip */
    tiku_ui_sunken(s, L.status_box, TIKU_C_DOC);
    if (!st->snap.available) {
        snprintf(line, sizeof line, "Networking is not enabled in this build.");
    } else if (tv == NULL) {
        snprintf(line, sizeof line, "No network transports registered.");
    } else if (!strcmp(st->snap.state, "ready")) {
        snprintf(line, sizeof line, "%s (%s)  IP: %s  GW: %s",
                 human_state(&st->snap), st->snap.active,
                 st->snap.ip_addr, st->snap.ip_gateway);
    } else if (!strcmp(st->snap.state, "failed") && st->snap.last_error[0]) {
        snprintf(line, sizeof line, "Failed: %s", st->snap.last_error);
    } else {
        snprintf(line, sizeof line, "%s%s%s", human_state(&st->snap),
                 st->snap.target[0] && strcmp(st->snap.target, "none") ? " -> " : "",
                 st->snap.target[0] && strcmp(st->snap.target, "none") ? st->snap.target : "");
    }
    tiku_text_line_draw(s, (tiku_rect_t){ L.status_box.x + 8, L.status_box.y + 4,
                                          L.status_box.w - 92, 26 },
                        0, line, TIKU_C_TEXT);
    draw_btn(s, &st->dialog, CTL_RETRY, "Retry", 0);

    /* Tabs */
    draw_btn(s, &st->dialog, CTL_TAB_WIFI, "Wi-Fi", st->tab == TAB_WIFI);
    draw_btn(s, &st->dialog, CTL_TAB_SLIP, "Serial", st->tab == TAB_SLIP);
    draw_btn(s, &st->dialog, CTL_TAB_IPV4, "IP & DNS", st->tab == TAB_IPV4);
    draw_btn(s, &st->dialog, CTL_TAB_NTP, "Time", st->tab == TAB_NTP);

    /* Body container */
    tiku_ui_sunken(s, L.body, TIKU_C_PANEL);
    int bx = L.body.x + 8;
    int by = L.body.y + 8;

    if (!st->snap.available || tv == NULL) {
        tiku_text_line_draw(s, (tiku_rect_t){ bx, by + 12, L.body.w - 16, 24 }, 0,
                            !st->snap.available
                                ? "No /sys/net service detected."
                                : "Waiting for a network driver to register.",
                            TIKU_C_TEXT);
    } else if (st->modal == MODAL_JOIN) {
        tiku_text(s, bold, bx, by + bold->ascent, "Join Wi-Fi Network", TIKU_C_TEXT);
        tiku_text(s, font, bx, by + 30 + font->ascent, "SSID:", TIKU_C_TEXT);
        draw_field(s, st, L.field_rect[FIELD_SSID], FIELD_SSID, 1, 0);
        tiku_text(s, font, bx, by + 64 + font->ascent, "Security:", TIKU_C_TEXT);
        draw_btn(s, &st->dialog, CTL_AUTH_OPEN, "Open", st->join_auth == 2);
        draw_btn(s, &st->dialog, CTL_AUTH_WPA2, "WPA2", st->join_auth == 0);
        draw_btn(s, &st->dialog, CTL_AUTH_WPA3, "WPA3", st->join_auth == 1);
        if (st->join_auth != 2) {
            tiku_text(s, font, bx, by + 98 + font->ascent, "Password:", TIKU_C_TEXT);
            draw_field(s, st, L.field_rect[FIELD_PASS], FIELD_PASS, 1, 1);
        } else {
            tiku_text(s, font, bx, by + 98 + font->ascent,
                      "Open network (no password).", TIKU_C_TEXT);
        }
        draw_btn(s, &st->dialog, CTL_MODAL_CANCEL, "Cancel", 0);
        draw_btn(s, &st->dialog, CTL_MODAL_OK, "Connect", 1);
    } else if (st->modal == MODAL_VAULT_SAVE || st->modal == MODAL_VAULT_UNLOCK) {
        tiku_text(s, bold, bx, by + bold->ascent,
                  st->modal == MODAL_VAULT_SAVE ? "Save Encrypted Profile"
                                                : "Unlock Saved Profile",
                  TIKU_C_TEXT);
        tiku_text(s, font, bx, by + 26 + font->ascent,
                  st->modal == MODAL_VAULT_SAVE
                      ? "Warning: Wi-Fi stops briefly while saving. Passphrase: 12-128 chars."
                      : "Enter vault passphrase (12-128 chars) to restore saved profile.",
                  TIKU_C_TEXT);
        tiku_text(s, font, bx, by + 60 + font->ascent, "Passphrase:", TIKU_C_TEXT);
        draw_field(s, st, L.field_rect[FIELD_VAULT], FIELD_VAULT, 1, 1);
        draw_btn(s, &st->dialog, CTL_MODAL_CANCEL, "Cancel", 0);
        draw_btn(s, &st->dialog, CTL_MODAL_OK,
                 st->modal == MODAL_VAULT_SAVE ? "Save" : "Unlock", 1);
    } else if (st->tab == TAB_WIFI) {
        snprintf(line, sizeof line, "Wi-Fi: %s%s%s  MAC: %s",
                 st->snap.wifi_state[0] ? st->snap.wifi_state : "off",
                 st->snap.wifi_ssid[0] ? "  SSID: " : "",
                 st->snap.wifi_ssid, st->snap.wifi_mac);
        tiku_text_line_draw(s, (tiku_rect_t){ bx, by, L.body.w - 16, 18 }, 0,
                            line, TIKU_C_TEXT);
        tiku_ui_sunken(s, L.ap_well, TIKU_C_DOC);
        if (st->ap_list.count == 0) {
            tiku_text_line_draw(s, tiku_inset(L.ap_rows, 8), 0,
                                st->scan_pending ? "Scanning for networks..."
                                                 : "No networks listed. Tap Scan.",
                                TIKU_C_TEXT);
        }
        int end = st->ap_list.top + tiku_list_visible_rows(&st->ap_list, L.ap_rows);
        for (int i = st->ap_list.top; i < st->ap_list.count && i < end; i++) {
            const surface_net_scan_entry_t *e = &st->snap.wifi_scans[i];
            tiku_rect_t row = tiku_list_row_rect(&st->ap_list, L.ap_rows, i);
            int chosen = tiku_list_selected(&st->ap_list, i);
            tiku_rgb_t col = chosen ? TIKU_C_SELTEXT : TIKU_C_TEXT;
            if (chosen) tiku_fill(s, row, TIKU_C_SELECT);
            snprintf(line, sizeof line, "%s   %s   %d dBm",
                     e->ssid[0] ? e->ssid : "<hidden>",
                     e->auth[0] ? e->auth : "open", e->rssi);
            tiku_text_line_draw(s, (tiku_rect_t){ row.x + 6, row.y, row.w - 12, row.h },
                                0, line, col);
        }
        if (L.ap_bar.w && tiku_scroll_max(&st->ap_scroll) > 0) {
            tiku_ui_scrollbar_held(s, L.ap_bar,
                                   (float)st->ap_scroll.value / tiku_scroll_max(&st->ap_scroll),
                                   (float)st->ap_scroll.visible / st->ap_scroll.total,
                                   0, st->ap_scroll.arrow_dir);
        }
        draw_btn(s, &st->dialog, CTL_WIFI_SCAN,
                 st->scan_pending ? "Scanning" : "Scan", 0);
        draw_btn(s, &st->dialog, CTL_WIFI_JOIN, "Join...", 0);
        draw_btn(s, &st->dialog, CTL_WIFI_DISC, "Disconnect", 0);
        if (L.vault_bar.w > 0) {
            snprintf(line, sizeof line, "Vault: %s",
                     st->snap.vault_state[0] ? st->snap.vault_state : "absent");
            tiku_text(s, font, L.vault_bar.x, L.vault_bar.y + 6 + font->ascent,
                      line, TIKU_C_TEXT);
            draw_btn(s, &st->dialog, CTL_VAULT_SAVE, "Save...", 0);
            draw_btn(s, &st->dialog, CTL_VAULT_UNLOCK, "Unlock...", 0);
            draw_btn(s, &st->dialog, CTL_WIFI_FORGET, "Forget", 0);
        }
    } else if (st->tab == TAB_SLIP) {
        tiku_text(s, bold, bx, by + bold->ascent,
                  "Serial IP (SLIP over Console)", TIKU_C_TEXT);
        snprintf(line, sizeof line, "Local state: %s (serial link has no carrier signal)",
                 st->snap.slip_active ? "Enabled" : "Disabled");
        tiku_text(s, font, bx, by + 28 + font->ascent, line, TIKU_C_TEXT);
        snprintf(line, sizeof line, "Baud: %lu    IPv4: %s    Gateway: %s",
                 (unsigned long)st->snap.slip_baud,
                 st->snap.ip_addr, st->snap.ip_gateway);
        tiku_text(s, font, bx, by + 54 + font->ascent, line, TIKU_C_TEXT);
        snprintf(line, sizeof line, "TX packets: %lu    RX packets: %lu",
                 (unsigned long)st->snap.slip_tx_pkts,
                 (unsigned long)st->snap.slip_rx_pkts);
        tiku_text(s, font, bx, by + 80 + font->ascent, line, TIKU_C_TEXT);
        snprintf(line, sizeof line, "RX errors: %lu    TX drops: %lu",
                 (unsigned long)st->snap.slip_rx_err,
                 (unsigned long)st->snap.slip_tx_drops);
        tiku_text(s, font, bx, by + 106 + font->ascent, line, TIKU_C_TEXT);
    } else if (st->tab == TAB_IPV4) {
        int can_edit = !is_transport_active(st, tv->id) && !is_transitioning(&st->snap);
        int col2 = bx + (L.body.w - 16) / 2 + 6;

        tiku_text(s, font, bx, by + 4 + font->ascent, "Mode:", TIKU_C_TEXT);
        draw_btn(s, &st->dialog, CTL_MODE_STATIC, "Static", !st->cfg_mode_dhcp);
        draw_btn(s, &st->dialog, CTL_MODE_DHCP, "DHCP", st->cfg_mode_dhcp);
        draw_btn(s, &st->dialog, CTL_CFG_APPLY, "Apply", 0);

        tiku_text(s, font, bx, by + 36 + font->ascent, "Address:", TIKU_C_TEXT);
        draw_field(s, st, L.field_rect[FIELD_ADDR], FIELD_ADDR, can_edit, 0);
        tiku_text(s, font, col2, by + 36 + font->ascent, "Netmask:", TIKU_C_TEXT);
        draw_field(s, st, L.field_rect[FIELD_MASK], FIELD_MASK, can_edit, 0);
        tiku_text(s, font, bx, by + 66 + font->ascent, "Gateway:", TIKU_C_TEXT);
        draw_field(s, st, L.field_rect[FIELD_GW], FIELD_GW, can_edit, 0);
        tiku_text(s, font, col2, by + 66 + font->ascent, "DNS:", TIKU_C_TEXT);
        draw_field(s, st, L.field_rect[FIELD_DNS], FIELD_DNS, can_edit, 0);

        int dy = by + 98;
        if ((tv->caps & SURFACE_NET_CAP_DHCP) && st->snap.has_dhcp) {
            snprintf(line, sizeof line, "DHCP: %s (%lus)",
                     st->snap.dhcp_state, (unsigned long)st->snap.dhcp_lease_s);
            tiku_text(s, font, bx, dy + 4 + font->ascent, line, TIKU_C_TEXT);
            draw_btn(s, &st->dialog, CTL_DHCP_RENEW, "Renew", 0);
            draw_btn(s, &st->dialog, CTL_DHCP_RECONN, "Reconnect", 0);
            draw_btn(s, &st->dialog, CTL_DHCP_REL, "Release", 0);
            dy += 34;
        }
        if (st->snap.has_dns) {
            snprintf(line, sizeof line, "Active DNS: %s  (override: %s, state: %s)",
                     st->snap.dns_default, st->snap.dns_override, st->snap.dns_state);
            tiku_text(s, font, bx, dy + font->ascent, line, TIKU_C_TEXT);
            tiku_text(s, font, bx, dy + 26 + font->ascent, "Override:", TIKU_C_TEXT);
            draw_field(s, st, L.field_rect[FIELD_DNS_OVR], FIELD_DNS_OVR, 1, 0);
            draw_btn(s, &st->dialog, CTL_DNS_SET, "Set DNS", 0);
            draw_btn(s, &st->dialog, CTL_DNS_AUTO, "Auto", 0);
            draw_btn(s, &st->dialog, CTL_DNS_FLUSH, "Flush Cache", 0);
        }
    } else if (st->tab == TAB_NTP) {
        tiku_text(s, bold, bx, by + bold->ascent, "Network Time (SNTP)", TIKU_C_TEXT);
        tiku_text(s, font, bx, by + 30 + font->ascent, "Server:", TIKU_C_TEXT);
        draw_field(s, st, L.field_rect[FIELD_NTP_SRV], FIELD_NTP_SRV, 1, 0);
        draw_btn(s, &st->dialog, CTL_NTP_SET, "Save", 0);
        draw_btn(s, &st->dialog, CTL_NTP_SYNC, "Sync Time", 1);
        snprintf(line, sizeof line, "Status: %s",
                 st->snap.ntp_state[0] ? st->snap.ntp_state : "idle");
        tiku_text(s, font, bx, by + 106 + font->ascent, line, TIKU_C_TEXT);
        if (st->snap.ntp_last_sync != 0u) {
            snprintf(line, sizeof line, "Last successful sync (UTC): %lu",
                     (unsigned long)st->snap.ntp_last_sync);
        } else {
            snprintf(line, sizeof line, "Last successful sync: Never");
        }
        tiku_text(s, font, bx, by + 130 + font->ascent, line, TIKU_C_TEXT);
        if (st->snap.ntp_last_error[0] != '\0') {
            snprintf(line, sizeof line, "Last time error: %s", st->snap.ntp_last_error);
            tiku_text(s, font, bx, by + 154 + font->ascent, line, 0x8c2416u);
        }
    }

    /* Footer notice */
    if (st->notice[0] != '\0') {
        tiku_text_line_draw(s, L.footer, 0, st->notice,
                            st->notice_err ? 0x8c2416u : TIKU_C_TEXT);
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
        set_notice(st, "SSID is required.", 1);
        sync_text_focus(st, FIELD_SSID);
        return;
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

static void submit_vault(net_prefs_t *st)
{
    const char *pass = st->fields[FIELD_VAULT].text;
    size_t len = strlen(pass);
    const char *path = (st->modal == MODAL_VAULT_SAVE)
                       ? "/sys/net/wifi/vault/save"
                       : "/sys/net/wifi/vault/unlock";
    const char *label = (st->modal == MODAL_VAULT_SAVE) ? "Vault save" : "Vault unlock";
    int rc;

    if (len < 12u || len > 128u) {
        set_notice(st, "Vault passphrase must be 12 to 128 characters.", 1);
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
        set_notice(st, strcmp(path, "/sys/net/wifi/vault/save") == 0
                       ? "Profile saved to vault." : "Vault unlocked.", 0);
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
    if (id == CTL_MODAL_CANCEL) {
        wipe_secret_fields(st);
        st->modal = MODAL_NONE;
        sync_text_focus(st, FIELD_NONE);
        set_notice(st, "", 0);
        return;
    }
    if (id == CTL_MODE_STATIC) { st->cfg_mode_dhcp = 0; st->cfg_dirty = 1; return; }
    if (id == CTL_MODE_DHCP)   { st->cfg_mode_dhcp = 1; st->cfg_dirty = 1; return; }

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
            set_notice(st, on ? "Disabling link..." : "Enabling link...", 0);
        }
    } else if (id == CTL_RETRY && tv != NULL) {
        if (net_write_and_refresh(st, "/sys/net/active", tv->id, "Retry") == 0) {
            set_notice(st, "Retrying activation...", 0);
        }
    } else if (id == CTL_WIFI_SCAN) {
        if (net_write_and_refresh(st, "/sys/net/wifi/scan", "start", "Scan") == 0) {
            st->scan_pending = 1;
            set_notice(st, "Scanning for Wi-Fi networks...", 0);
        }
    } else if (id == CTL_WIFI_JOIN) {
        open_join_modal(st);
    } else if (id == CTL_WIFI_DISC) {
        if (net_write_and_refresh(st, "/sys/net/wifi/disconnect",
                                  "disconnect", "Disconnect") == 0) {
            set_notice(st, "Disconnected (radio remains on).", 0);
        }
    } else if (id == CTL_VAULT_SAVE) {
        wipe_secret_fields(st);
        st->modal = MODAL_VAULT_SAVE;
        sync_text_focus(st, FIELD_VAULT);
    } else if (id == CTL_VAULT_UNLOCK) {
        wipe_secret_fields(st);
        st->modal = MODAL_VAULT_UNLOCK;
        sync_text_focus(st, FIELD_VAULT);
    } else if (id == CTL_WIFI_FORGET) {
        if (net_write_and_refresh(st, "/sys/net/wifi/saved", "forget", "Forget") == 0) {
            set_notice(st, "Saved profile erased.", 0);
        }
    } else if (id == CTL_MODAL_OK) {
        if (st->modal == MODAL_JOIN) submit_join(st);
        else if (st->modal == MODAL_VAULT_SAVE || st->modal == MODAL_VAULT_UNLOCK) {
            submit_vault(st);
        }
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
            set_notice(st, "DNS server updated.", 0);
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
            set_notice(st, "NTP server saved.", 0);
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
                tiku_list_select_only(&st->ap_list, row);
                st->ap_selected = 1;
                st->ap_scan_gen = st->snap.wifi_scan_gen;
                snprintf(st->ap_ssid, sizeof st->ap_ssid, "%s", e->ssid);
                snprintf(st->ap_auth, sizeof st->ap_auth, "%s", e->auth);
                snprintf(st->ap_bssid, sizeof st->ap_bssid, "%s", e->bssid);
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

    /* Focus a text field on pointer press inside its bounds. */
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

    /* Feed keyboard and text input events to the focused text field. */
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
            if (st->modal != MODAL_NONE) handle_activation(st, CTL_MODAL_OK, ev->time_us);
            else if (f == FIELD_DNS_OVR) handle_activation(st, CTL_DNS_SET, ev->time_us);
            else if (f == FIELD_NTP_SRV) handle_activation(st, CTL_NTP_SET, ev->time_us);
            else if (f >= FIELD_ADDR && f <= FIELD_DNS) handle_activation(st, CTL_CFG_APPLY, ev->time_us);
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

    if (now_us - st->last_poll_us < NET_POLL_US && now_us >= st->last_poll_us) {
        return;
    }
    st->last_poll_us = now_us;
    surface_net_snapshot_t before = st->snap;
    refresh_snapshot(st, 0);
    if (memcmp(&before, &st->snap, sizeof before) != 0) {
        request_redraw(st);
    }
}

static int net_start(void **state, const tiku_app_services_t *services)
{
    net_prefs_t *st = calloc(1u, sizeof *st);
    if (st == NULL) return -1;

    st->services = services;
    st->w = NET_WIN_W;
    st->h = NET_WIN_H;
    st->focus_field = FIELD_NONE;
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
