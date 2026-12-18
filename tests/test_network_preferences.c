/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_network_preferences.c - Network preferences tests
 *
 * Supplies board network observations to the host build of the Settings
 * window.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "network_preferences.h"
#include "bridge_os.h"
#include "tiku_gfx.h"
#include "tiku_msg.h"
#include "tiku_posix.h"
#include "tiku_remote.h"
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* NETWORK VFS FIXTURE                                                       */
/*---------------------------------------------------------------------------*/

typedef struct {
    int  enabled;
    int  gen_bump_once;
    uint32_t generation;
    char transports[64];
    char caps_wifi[160];
    char caps_slip[160];
    char active[16];
    char target[16];
    char state[16];
    char last_error[64];
    char ip_addr[20];
    char ip_mask[20];
    char ip_gw[20];
    char ip_link[20];
    int  has_dns;
    char dns_state[16];
    char dns_default[20];
    char dns_override[20];
    int  has_dhcp;
    char dhcp_state[16];
    uint32_t dhcp_lease;
    int  has_wifi;
    int  wifi_power;
    char wifi_state[20];
    char wifi_ssid[33];
    char wifi_mac[20];
    char wifi_saved[32];
    uint32_t scan_gen;
    unsigned scan_count;
    char scan_rows[4][80];
    int  has_vault;
    char vault_state[16];
    int  has_slip;
    int  slip_active;
    uint32_t slip_baud, slip_tx, slip_rx, slip_err, slip_drops;
    int  has_ntp;
    char ntp_state[16];
    char ntp_server[48];
    uint32_t ntp_last_sync;
    char ntp_last_error[48];
    char cfg_mode[12], cfg_addr[20], cfg_mask[20], cfg_gw[20], cfg_dns[20];
    int  has_saved_store;
    char saved_wifi[128];
} fixture_t;

static fixture_t fx;
static int posix_write_opens;
static int net_write_count;
static int force_write_rc;
static char last_write_path[80];
static char last_write_val[128];
static char write_log[32][256];
static int write_log_n;
static int text_focus_state;
static int redraw_count;

typedef struct {
    int    used;
    char   data[256];
    size_t len;
    size_t off;
} mock_fd_t;

static mock_fd_t fds[8];

static const char *lookup_file(const char *path, char *tmp, size_t tmp_cap)
{
    if (!strcmp(path, "/sys/net/enabled")) return fx.enabled ? "1\n" : "0\n";
    if (!fx.enabled) return NULL;
    if (!strcmp(path, "/sys/net/generation")) {
        if (fx.gen_bump_once > 0) {
            fx.gen_bump_once--;
            fx.generation++;
        }
        snprintf(tmp, tmp_cap, "%u\n", fx.generation);
        return tmp;
    }
    if (!strcmp(path, "/sys/net/transports")) return fx.transports;
    if (!strcmp(path, "/sys/net/capabilities/wifi")) return fx.caps_wifi[0] ? fx.caps_wifi : NULL;
    if (!strcmp(path, "/sys/net/capabilities/slip")) return fx.caps_slip[0] ? fx.caps_slip : NULL;
    if (!strcmp(path, "/sys/net/active")) return fx.active;
    if (!strcmp(path, "/sys/net/target")) return fx.target;
    if (!strcmp(path, "/sys/net/state")) return fx.state;
    if (!strcmp(path, "/sys/net/last_error")) return fx.last_error;
    if (!strcmp(path, "/sys/net/ipv4/address")) return fx.ip_addr;
    if (!strcmp(path, "/sys/net/ipv4/netmask")) return fx.ip_mask;
    if (!strcmp(path, "/sys/net/ipv4/gateway")) return fx.ip_gw;
    if (!strcmp(path, "/sys/net/ipv4/link")) return fx.ip_link;
    if (fx.has_dns) {
        if (!strcmp(path, "/sys/net/dns/state")) return fx.dns_state;
        if (!strcmp(path, "/sys/net/dns/default_server")) return fx.dns_default;
        if (!strcmp(path, "/sys/net/dns/override")) return fx.dns_override;
    }
    if (fx.has_dhcp) {
        if (!strcmp(path, "/sys/net/dhcp/state")) return fx.dhcp_state;
        if (!strcmp(path, "/sys/net/dhcp/lease_seconds")) {
            snprintf(tmp, tmp_cap, "%u\n", fx.dhcp_lease);
            return tmp;
        }
    }
    if (fx.has_wifi) {
        if (!strcmp(path, "/sys/net/wifi/state")) return fx.wifi_state;
        if (!strcmp(path, "/sys/net/wifi/power")) return fx.wifi_power ? "1\n" : "0\n";
        if (!strcmp(path, "/sys/net/wifi/ssid")) return fx.wifi_ssid;
        if (!strcmp(path, "/sys/net/wifi/rssi_dbm")) return "-52\n";
        if (!strcmp(path, "/sys/net/wifi/mac")) return fx.wifi_mac;
        if (!strcmp(path, "/sys/net/wifi/saved")) return fx.wifi_saved;
        if (!strcmp(path, "/sys/net/wifi/profile_lifetime")) return "profiles=ram\n";
        if (!strcmp(path, "/sys/net/wifi/scan_generation")) {
            snprintf(tmp, tmp_cap, "%u\n", fx.scan_gen);
            return tmp;
        }
        if (!strcmp(path, "/sys/net/wifi/scan_count")) {
            snprintf(tmp, tmp_cap, "%u\n", fx.scan_count);
            return tmp;
        }
        if (!strncmp(path, "/sys/net/wifi/scan_results/", 27)) {
            unsigned idx = (unsigned)atoi(path + 27);
            if (idx < fx.scan_count) return fx.scan_rows[idx];
            return NULL;
        }
        if (fx.has_vault && !strcmp(path, "/sys/net/wifi/vault/state")) {
            return fx.vault_state;
        }
        if (fx.has_saved_store && !strcmp(path, "/surface/net/saved_wifi")) {
            return fx.saved_wifi;
        }
    }
    if (fx.has_slip) {
        if (!strcmp(path, "/sys/net/slip/active")) return fx.slip_active ? "1\n" : "0\n";
        if (!strcmp(path, "/sys/net/slip/baud")) { snprintf(tmp, tmp_cap, "%u\n", fx.slip_baud); return tmp; }
        if (!strcmp(path, "/sys/net/slip/tx_pkts")) { snprintf(tmp, tmp_cap, "%u\n", fx.slip_tx); return tmp; }
        if (!strcmp(path, "/sys/net/slip/rx_pkts")) { snprintf(tmp, tmp_cap, "%u\n", fx.slip_rx); return tmp; }
        if (!strcmp(path, "/sys/net/slip/rx_err")) { snprintf(tmp, tmp_cap, "%u\n", fx.slip_err); return tmp; }
        if (!strcmp(path, "/sys/net/slip/tx_drops")) { snprintf(tmp, tmp_cap, "%u\n", fx.slip_drops); return tmp; }
    }
    if (fx.has_ntp) {
        if (!strcmp(path, "/sys/net/ntp/state")) return fx.ntp_state;
        if (!strcmp(path, "/sys/net/ntp/server")) return fx.ntp_server;
        if (!strcmp(path, "/sys/net/ntp/last_sync")) { snprintf(tmp, tmp_cap, "%u\n", fx.ntp_last_sync); return tmp; }
        if (!strcmp(path, "/sys/net/ntp/last_error")) return fx.ntp_last_error;
    }
    if (!strncmp(path, "/sys/net/config/", 16)) {
        const char *leaf = strrchr(path, '/');
        if (leaf) {
            if (!strcmp(leaf, "/mode")) return fx.cfg_mode;
            if (!strcmp(leaf, "/address")) return fx.cfg_addr;
            if (!strcmp(leaf, "/netmask")) return fx.cfg_mask;
            if (!strcmp(leaf, "/gateway")) return fx.cfg_gw;
            if (!strcmp(leaf, "/dns")) return fx.cfg_dns;
        }
    }
    return NULL;
}

int tiku_posix_open(const char *path, int flags)
{
    char tmp[128];
    const char *val;

    if ((flags & O_ACCMODE) != O_RDONLY) {
        posix_write_opens++;
        errno = EPERM;
        return -1;
    }
    val = lookup_file(path, tmp, sizeof tmp);
    if (val == NULL) {
        errno = ENOENT;
        return -1;
    }
    for (int i = 0; i < 8; i++) {
        if (!fds[i].used) {
            fds[i].used = 1;
            fds[i].off = 0u;
            fds[i].len = strlen(val);
            if (fds[i].len >= sizeof fds[i].data) fds[i].len = sizeof fds[i].data - 1u;
            memcpy(fds[i].data, val, fds[i].len);
            fds[i].data[fds[i].len] = '\0';
            return i + 1;
        }
    }
    errno = EMFILE;
    return -1;
}

ssize_t tiku_posix_read(int fd, void *buf, size_t n)
{
    if (fd <= 0 || fd > 8 || !fds[fd - 1].used) return -1;
    mock_fd_t *f = &fds[fd - 1];
    size_t rem = f->len - f->off;
    if (rem == 0u) return 0;
    if (n > rem) n = rem;
    memcpy(buf, f->data + f->off, n);
    f->off += n;
    return (ssize_t)n;
}

int tiku_posix_close(int fd)
{
    if (fd <= 0 || fd > 8 || !fds[fd - 1].used) return -1;
    fds[fd - 1].used = 0;
    return 0;
}

int surface_os_net_write(const char *path, const void *value, size_t bytes)
{
    net_write_count++;
    snprintf(last_write_path, sizeof last_write_path, "%s", path);
    size_t n = bytes < sizeof last_write_val - 1u ? bytes : sizeof last_write_val - 1u;
    memcpy(last_write_val, value, n);
    last_write_val[n] = '\0';
    if (write_log_n < 32) {
        snprintf(write_log[write_log_n++], sizeof write_log[0], "%s=%s", path, last_write_val);
    }
    if (force_write_rc != 0) return force_write_rc;

    if (!strcmp(path, "/sys/net/active")) {
        snprintf(fx.active, sizeof fx.active, "%.*s", (int)(sizeof fx.active - 1u), last_write_val);
        if (!strcmp(last_write_val, "none")) {
            snprintf(fx.state, sizeof fx.state, "offline");
            fx.slip_active = 0;
            fx.wifi_power = 0;
        } else if (!strcmp(last_write_val, "slip")) {
            snprintf(fx.state, sizeof fx.state, "ready");
            snprintf(fx.ip_addr, sizeof fx.ip_addr, "%s", fx.cfg_addr[0] ? fx.cfg_addr : "172.16.7.2");
            fx.slip_active = 1;
            fx.wifi_power = 0;
        } else if (!strcmp(last_write_val, "wifi")) {
            snprintf(fx.state, sizeof fx.state, "idle");
            fx.wifi_power = 1;
            fx.slip_active = 0;
        }
        fx.generation++;
    } else if (!strcmp(path, "/sys/net/wifi/profiles/0/connect")) {
        snprintf(fx.state, sizeof fx.state, "joining");
        fx.generation++;
    } else if (!strcmp(path, "/sys/net/wifi/disconnect")) {
        snprintf(fx.state, sizeof fx.state, "idle");
        snprintf(fx.wifi_state, sizeof fx.wifi_state, "idle");
        fx.generation++;
    } else if (!strcmp(path, "/sys/net/dns/override")) {
        snprintf(fx.dns_override, sizeof fx.dns_override, "%.*s", (int)(sizeof fx.dns_override - 1u), last_write_val);
        snprintf(fx.dns_default, sizeof fx.dns_default, "%.*s", (int)(sizeof fx.dns_default - 1u),
                 !strcmp(last_write_val, "auto") ? "8.8.8.8" : last_write_val);
        fx.generation++;
    } else if (!strcmp(path, "/sys/net/ntp/server")) {
        snprintf(fx.ntp_server, sizeof fx.ntp_server, "%.*s", (int)(sizeof fx.ntp_server - 1u), last_write_val);
        fx.generation++;
    } else if (!strcmp(path, "/sys/net/ntp/sync")) {
        snprintf(fx.ntp_state, sizeof fx.ntp_state, "querying");
        fx.generation++;
    } else if (!strcmp(path, "/sys/net/wifi/vault/save")) {
        snprintf(fx.vault_state, sizeof fx.vault_state, "unlocked");
        fx.generation++;
    }
    return 0;
}

/* Host app service stubs. */
static int icon_add_count;
static char icon_add_names[8][32];

int tiku_icons_add(const char *name, const void *data, size_t len)
{
    assert(name != NULL && data != NULL && len >= 8u);
    assert(memcmp(data, "ncif", 4u) == 0);
    if (icon_add_count < 8) {
        snprintf(icon_add_names[icon_add_count++], sizeof icon_add_names[0], "%s", name);
    }
    return 1;
}

int tiku_icon_paint(tiku_surface_t *s, const char *name, int x, int y, int size)
{
    (void)s; (void)name; (void)x; (void)y; (void)size;
    return 1;
}

static void (*draw_fn)(void *, uint32_t, tiku_surface_t *);
static void *draw_app;
static tiku_surface_t surf;
static uint32_t *surf_px;

static uint32_t svc_open_drawn(void *ctx, const char *title, int w, int h,
                               void (*draw)(void *, uint32_t, tiku_surface_t *), void *app)
{
    (void)ctx; (void)title;
    draw_fn = draw;
    draw_app = app;
    free(surf_px);
    surf_px = calloc((size_t)w * (size_t)h, sizeof(uint32_t));
    assert(surf_px != NULL);
    surf.w = w;
    surf.h = h;
    surf.stride = w;
    surf.px = surf_px;
    return 1u;
}
static void svc_redraw(void *ctx, uint32_t id)
{
    (void)ctx;
    redraw_count++;
    if (draw_fn && surf.px) draw_fn(draw_app, id, &surf);
}
static int svc_send_msg(void *ctx, const tiku_msg_t *m)
{
    int32_t active = 0;
    (void)ctx;
    if (tiku_msg_what(m) == TIKU_MSG_TEXT_FOCUS &&
        tiku_msg_find_int32(m, "active", 0, &active)) {
        text_focus_state = active;
    }
    return 1;
}

static tiku_app_services_t svcs = {
    .open_drawn = svc_open_drawn,
    .redraw = svc_redraw,
    .send_message = svc_send_msg
};

static void click(void *st, int x, int y, int64_t t)
{
    tiku_event_t dn = { .type = TIKU_EVENT_POINTER_DOWN, .x = x, .y = y, .button = 1, .time_us = t };
    tiku_event_t up = { .type = TIKU_EVENT_POINTER_UP,   .x = x, .y = y, .button = 1, .time_us = t + 10000 };
    assert(surface_network_prefs_app.event(st, &dn) == 0);
    assert(surface_network_prefs_app.event(st, &up) == 0);
}

static void type_text(void *st, const char *s, int64_t t)
{
    for (; *s; s++) {
        tiku_event_t ev = { .type = TIKU_EVENT_KEY_DOWN, .key = (unsigned char)*s, .time_us = t };
        ev.text[0] = *s;
        ev.text[1] = '\0';
        assert(surface_network_prefs_app.event(st, &ev) == 0);
    }
}

static void reset_counts(void)
{
    net_write_count = 0;
    write_log_n = 0;
    force_write_rc = 0;
    last_write_path[0] = '\0';
    last_write_val[0] = '\0';
}

static int log_contains(const char *needle)
{
    for (int i = 0; i < write_log_n; i++) {
        if (strcmp(write_log[i], needle) == 0) return 1;
    }
    return 0;
}

/*---------------------------------------------------------------------------*/
/* TEST CASES                                                                */
/*---------------------------------------------------------------------------*/

int main(void)
{
    void *st = NULL;
    int avail = -1;
    char icon[32], tip[64];
    surface_net_snapshot_t snap;

    /* 1. No-network fixture: tray hidden, passive read sends zero writes. */
    memset(&fx, 0, sizeof fx);
    surface_net_snapshot_invalidate();
    surface_net_tray_status_at(1000000, &avail, icon, sizeof icon, tip, sizeof tip);
    assert(avail == 0 && icon[0] == '\0' && tip[0] == '\0');
    assert(surface_network_prefs_app.start(&st, &svcs) == 0);
    surface_network_prefs_app.tick(st, 2000000);
    assert(net_write_count == 0 && posix_write_opens == 0);
    surface_network_prefs_app.stop(st);

    /* 2. SLIP-only fixture: enable, static apply, DNS, NTP; no Wi-Fi/DHCP. */
    memset(&fx, 0, sizeof fx);
    fx.enabled = 1;
    fx.generation = 1u;
    snprintf(fx.transports, sizeof fx.transports, "slip\n");
    snprintf(fx.caps_slip, sizeof fx.caps_slip, "static link_counters\n");
    snprintf(fx.active, sizeof fx.active, "none");
    snprintf(fx.state, sizeof fx.state, "offline");
    snprintf(fx.cfg_mode, sizeof fx.cfg_mode, "static");
    snprintf(fx.cfg_addr, sizeof fx.cfg_addr, "172.16.7.2");
    snprintf(fx.cfg_mask, sizeof fx.cfg_mask, "255.255.255.0");
    snprintf(fx.cfg_gw, sizeof fx.cfg_gw, "172.16.7.1");
    fx.has_slip = 1; fx.slip_baud = 115200u;
    fx.has_dns = 1; snprintf(fx.dns_default, sizeof fx.dns_default, "8.8.8.8");
    snprintf(fx.dns_override, sizeof fx.dns_override, "auto");
    fx.has_ntp = 1; snprintf(fx.ntp_state, sizeof fx.ntp_state, "idle");
    snprintf(fx.ntp_server, sizeof fx.ntp_server, "216.239.35.0");

    surface_net_snapshot_invalidate();
    surface_net_tray_status_at(3000000, &avail, icon, sizeof icon, tip, sizeof tip);
    assert(avail == 1 && strcmp(tip, "Network: Offline") == 0);

    reset_counts();
    assert(surface_network_prefs_app.start(&st, &svcs) == 0);
    /* Click Apply on IP & DNS tab (bottom-right: 406..508, y=352..386). */
    click(st, 457, 369, 3100000);
    assert(log_contains("/sys/net/config/slip/apply=apply"));
    /* Toggle header Enable switch (top-right on IP & DNS: x=486, y=25). */
    reset_counts();
    click(st, 486, 25, 3500000);
    assert(log_contains("/sys/net/active=slip"));
    /* Rapid double click within 200ms debounce window is ignored. */
    click(st, 486, 25, 3550000);
    assert(net_write_count == 1);
    surface_net_tray_status_at(4500000, &avail, icon, sizeof icon, tip, sizeof tip);
    assert(avail == 1 && strstr(tip, "172.16.7.2") != NULL);
    /* Switch to Time tab (Serial=12..88, IP&DNS=88..176, Time=176..244, y=65). */
    click(st, 210, 65, 4600000);
    reset_counts();
    /* Click Sync Time (bottom-right: x=400..508, y=352..386). */
    click(st, 454, 369, 4900000);
    assert(log_contains("/sys/net/ntp/sync=sync"));
    surface_network_prefs_app.stop(st);

    /* 3. Dual-link Wi-Fi + SLIP + generation retry + stale scan guard + vault. */
    memset(&fx, 0, sizeof fx);
    fx.enabled = 1;
    fx.generation = 10u;
    fx.gen_bump_once = 1; /* force mid-read retry! */
    snprintf(fx.transports, sizeof fx.transports, "wifi\nslip\n");
    snprintf(fx.caps_wifi, sizeof fx.caps_wifi,
             "static dhcp wifi_scan wifi_open wifi_wpa2 wifi_wpa3 wifi_vault dhcp_renew\n");
    snprintf(fx.caps_slip, sizeof fx.caps_slip, "static link_counters\n");
    snprintf(fx.active, sizeof fx.active, "wifi");
    snprintf(fx.state, sizeof fx.state, "idle");
    snprintf(fx.cfg_mode, sizeof fx.cfg_mode, "dhcp");
    fx.has_wifi = 1; fx.wifi_power = 1; snprintf(fx.wifi_state, sizeof fx.wifi_state, "idle");
    snprintf(fx.wifi_mac, sizeof fx.wifi_mac, "02:11:22:33:44:55");
    fx.has_vault = 1; snprintf(fx.vault_state, sizeof fx.vault_state, "locked");
    fx.has_dhcp = 1; snprintf(fx.dhcp_state, sizeof fx.dhcp_state, "idle");
    fx.has_dns = 1; snprintf(fx.dns_default, sizeof fx.dns_default, "8.8.8.8");
    fx.has_slip = 1; fx.has_ntp = 1;
    fx.scan_gen = 1u; fx.scan_count = 2u;
    snprintf(fx.scan_rows[0], sizeof fx.scan_rows[0], "CafeOpen\t-45\t1\topen\tAA:BB");
    snprintf(fx.scan_rows[1], sizeof fx.scan_rows[1], "LabWPA2\t-60\t6\twpa2\tCC:DD");

    assert(surface_net_snapshot_read(&snap) == 0);
    assert(snap.generation == 11u && snap.transport_count == 2u);
    assert((snap.transports[0].caps & SURFACE_NET_CAP_WIFI_VAULT) != 0u);
    assert((snap.transports[1].caps & SURFACE_NET_CAP_DHCP) == 0u);

    reset_counts();
    assert(surface_network_prefs_app.start(&st, &svcs) == 0);
    /* Select Wi-Fi tab (12..88, y=65). */
    click(st, 50, 65, 5000000);
    /* Select row 1 ("LabWPA2": ap_rows.y=79, row 1 = 111..143, center y=127). */
    click(st, 100, 127, 5300000);
    /* External scan arrives replacing row 1 with a different SSID -> stale guard! */
    fx.scan_gen = 2u;
    snprintf(fx.scan_rows[1], sizeof fx.scan_rows[1], "EvilTwin\t-40\t6\topen\tEE:FF");
    surface_network_prefs_app.tick(st, 5600000);
    /* Click Join... (bottom-right: x=406..508, y=352..386). */
    click(st, 457, 369, 5900000);
    assert(text_focus_state == 1); /* touch keyboard requested */
    /* A rescan clears the selection. Connect must leave the new SSID alone. */
    reset_counts();
    click(st, 457, 369, 6200000);
    assert(net_write_count == 0);
    /* Wrong password error on WPA2 join + retry with Open auth. */
    type_text(st, "CafeOpen", 6300000);
    click(st, 226, 117, 6400000); /* WPA2 radio -> focuses PASS */
    type_text(st, "badpw", 6450000);
    reset_counts();
    force_write_rc = -EINVAL;
    click(st, 457, 369, 6500000); /* Connect fails -> password wiped */
    force_write_rc = 0;
    /* Switch to Open radio and connect cleanly -> no password written. */
    click(st, 148, 117, 6800000); /* Open radio */
    reset_counts();
    click(st, 457, 369, 7100000); /* Connect */
    assert(log_contains("/sys/net/wifi/profiles/0/ssid=CafeOpen"));
    assert(log_contains("/sys/net/wifi/profiles/0/auth=open"));
    assert(log_contains("/sys/net/wifi/profiles/0/connect=connect"));
    assert(!strcmp(fx.state, "joining"));
    assert(text_focus_state == 0);

    /* Vault modal: open via Vault... (x=12..104, y=369), reject <12 chars, save >=12 chars. */
    click(st, 58, 369, 7400000); /* Vault... */
    assert(text_focus_state == 1);
    type_text(st, "short", 7450000);
    reset_counts();
    click(st, 462, 369, 7700000); /* Save fails local length check */
    assert(net_write_count == 0);
    /* Cancel and reopen cleanly to type a 12-char vault passphrase. */
    click(st, 268, 369, 7750000); /* Cancel */
    click(st, 58, 369, 8000000); /* Vault... */
    type_text(st, "vault-secret-12", 8050000);
    reset_counts();
    click(st, 462, 369, 8300000); /* Save */
    assert(log_contains("/sys/net/wifi/vault/save=vault-secret-12"));
    assert(text_focus_state == 0);

    /* Close while joining -> clean stop, zero teardown writes! */
    reset_counts();
    {
        tiku_event_t close_ev = { .type = TIKU_EVENT_CLOSE };
        assert(surface_network_prefs_app.event(st, &close_ev) == 1);
    }
    surface_network_prefs_app.stop(st);
    assert(net_write_count == 0 && !strcmp(fx.state, "joining"));

    /* 4. Limited-capability fixture: no vault, no WPA3, no open, no DHCP renew. */
    snprintf(fx.caps_wifi, sizeof fx.caps_wifi, "static dhcp wifi_scan wifi_wpa2\n");
    fx.has_vault = 0;
    snprintf(fx.state, sizeof fx.state, "failed");
    snprintf(fx.last_error, sizeof fx.last_error, "dhcp timeout");
    surface_net_snapshot_invalidate();
    assert(surface_network_prefs_app.start(&st, &svcs) == 0);
    /* Retry button in header (x=420..508, y=8..42 -> center 464, 25) works! */
    reset_counts();
    click(st, 464, 25, 8600000);
    assert(log_contains("/sys/net/active=wifi"));
    /* Passive ticks perform zero network writes and zero POSIX write opens. */
    reset_counts();
    surface_network_prefs_app.tick(st, 9100000);
    surface_network_prefs_app.tick(st, 9600000);
    assert(net_write_count == 0 && posix_write_opens == 0);
    surface_network_prefs_app.stop(st);

    /* 5. Real kernel VFS key=value scan row parsing (open / wpa2 / wpa3). */
    fx.scan_count = 3u;
    snprintf(fx.scan_rows[0], sizeof fx.scan_rows[0],
             "aa:bb:cc:01:02:03 channel=6 rssi_dbm=-48 auth=open ssid=CafeOpen\n");
    snprintf(fx.scan_rows[1], sizeof fx.scan_rows[1],
             "aa:bb:cc:04:05:06 channel=1 rssi_dbm=-55 auth=wpa2 ssid=HomeWPA\n");
    snprintf(fx.scan_rows[2], sizeof fx.scan_rows[2],
             "aa:bb:cc:07:08:09 channel=11 rssi_dbm=-62 auth=wpa3 ssid=CorpS3\n");
    surface_net_snapshot_invalidate();
    assert(surface_net_snapshot_read(&snap) == 0);
    assert(snap.wifi_scan_count == 3u);
    assert(!strcmp(snap.wifi_scans[0].ssid, "CafeOpen") &&
           snap.wifi_scans[0].rssi == -48 && snap.wifi_scans[0].channel == 6 &&
           !strcmp(snap.wifi_scans[0].auth, "open") &&
           !strcmp(snap.wifi_scans[0].bssid, "aa:bb:cc:01:02:03"));
    assert(!strcmp(snap.wifi_scans[1].ssid, "HomeWPA") &&
           !strcmp(snap.wifi_scans[1].auth, "wpa2"));
    assert(!strcmp(snap.wifi_scans[2].ssid, "CorpS3") &&
           !strcmp(snap.wifi_scans[2].auth, "wpa3"));

    /* 6. Kernel key=value capabilities format (services/net/tiku_net_vfs.c). */
    memset(&fx, 0, sizeof fx);
    fx.enabled = 1;
    fx.generation = 20u;
    snprintf(fx.transports, sizeof fx.transports, "wifi\nslip\n");
    snprintf(fx.caps_wifi, sizeof fx.caps_wifi,
             "kind=wifi static=1 dhcp=1 dhcp_renew=1 scan=1 open=1 wpa2=1 wpa3=1 vault=1 ap=0 counters=0\n");
    snprintf(fx.caps_slip, sizeof fx.caps_slip,
             "kind=slip static=1 dhcp=0 dhcp_renew=0 scan=0 open=0 wpa2=0 wpa3=0 vault=0 ap=0 counters=1\n");
    snprintf(fx.active, sizeof fx.active, "none");
    snprintf(fx.state, sizeof fx.state, "offline");
    fx.has_wifi = 1;
    fx.has_vault = 1;
    fx.has_dhcp = 1;
    fx.has_slip = 1;
    surface_net_snapshot_invalidate();
    assert(surface_net_snapshot_read(&snap) == 0);
    assert(snap.transport_count == 2u);
    assert((snap.transports[0].caps & SURFACE_NET_CAP_STATIC) != 0u);
    assert((snap.transports[0].caps & SURFACE_NET_CAP_DHCP) != 0u);
    assert((snap.transports[0].caps & SURFACE_NET_CAP_DHCP_RENEW) != 0u);
    assert((snap.transports[0].caps & SURFACE_NET_CAP_WIFI_SCAN) != 0u);
    assert((snap.transports[0].caps & SURFACE_NET_CAP_WIFI_OPEN) != 0u);
    assert((snap.transports[0].caps & SURFACE_NET_CAP_WIFI_WPA2) != 0u);
    assert((snap.transports[0].caps & SURFACE_NET_CAP_WIFI_WPA3) != 0u);
    assert((snap.transports[0].caps & SURFACE_NET_CAP_WIFI_VAULT) != 0u);
    assert((snap.transports[0].caps & SURFACE_NET_CAP_WIFI_AP) == 0u);
    assert((snap.transports[0].caps & SURFACE_NET_CAP_LINK_COUNTERS) == 0u);
    assert((snap.transports[1].caps & SURFACE_NET_CAP_STATIC) != 0u);
    assert((snap.transports[1].caps & SURFACE_NET_CAP_LINK_COUNTERS) != 0u);
    assert((snap.transports[1].caps & SURFACE_NET_CAP_DHCP) == 0u);
    assert((snap.transports[1].caps & SURFACE_NET_CAP_WIFI_SCAN) == 0u);

    /* HVIF Wi-Fi icons registered and icon-only Deskbar tray reports state. */
    surface_net_tray_status_at(10000000, &avail, icon, sizeof icon, tip, sizeof tip);
    assert(avail == 1 && strcmp(icon, "wifi_off") == 0 && strstr(tip, "Wi-Fi") != NULL);
    assert(icon_add_count == 3);
    assert(strcmp(icon_add_names[0], "wifi_connected") == 0 &&
           strcmp(icon_add_names[1], "wifi_idle") == 0 &&
           strcmp(icon_add_names[2], "wifi_off") == 0);

    /* One-tap Scan in header (x=457, y=25) activates Wi-Fi and starts scanning. */
    reset_counts();
    assert(surface_network_prefs_app.start(&st, &svcs) == 0);
    click(st, 457, 25, 10500000);
    assert(log_contains("/sys/net/active=wifi"));
    assert(log_contains("/sys/net/wifi/scan=start"));
    /* Scan timeout guard re-enables Scan after 15s when scan_gen stalls. */
    surface_network_prefs_app.tick(st, 26000000);
    reset_counts();
    click(st, 457, 25, 26500000);
    assert(log_contains("/sys/net/wifi/scan=start"));

    /* Unsorted scan results are sorted strongest RSSI first; double-tap opens Join. */
    fx.scan_gen = 5u;
    fx.scan_count = 2u;
    snprintf(fx.scan_rows[0], sizeof fx.scan_rows[0],
             "aa:bb:cc:01:02:03 channel=11 rssi_dbm=-82 auth=wpa3 ssid=FarAP\n");
    snprintf(fx.scan_rows[1], sizeof fx.scan_rows[1],
             "aa:bb:cc:04:05:06 channel=6 rssi_dbm=-51 auth=wpa2 ssid=NearAP\n");
    surface_network_prefs_app.tick(st, 27000000);
    assert(surface_net_snapshot_read(&snap) == 0);
    assert(strcmp(snap.wifi_scans[0].ssid, "NearAP") == 0 && snap.wifi_scans[0].rssi == -51);
    assert(strcmp(snap.wifi_scans[1].ssid, "FarAP") == 0 && snap.wifi_scans[1].rssi == -82);
    /* Double-tap row 0 ("NearAP": y=79..111, center y=95) opens Join modal. */
    click(st, 100, 95, 27200000);
    click(st, 100, 95, 27350000);
    assert(text_focus_state == 1);
    /* Toggle Show password checkbox (x=160, y=191), type password, and Connect. */
    click(st, 160, 191, 27380000);
    type_text(st, "supersecret", 27400000);
    reset_counts();
    click(st, 457, 369, 27600000);
    assert(log_contains("/sys/net/wifi/profiles/0/ssid=NearAP"));
    assert(log_contains("/sys/net/wifi/profiles/0/auth=wpa2"));
    assert(log_contains("/sys/net/wifi/profiles/0/password=supersecret"));
    assert(log_contains("/sys/net/wifi/profiles/0/connect=connect"));
    surface_network_prefs_app.stop(st);

    /* Connected Wi-Fi tray shows wifi_connected icon and SSID/IP in tooltip. */
    snprintf(fx.state, sizeof fx.state, "ready");
    snprintf(fx.wifi_state, sizeof fx.wifi_state, "connected");
    snprintf(fx.wifi_ssid, sizeof fx.wifi_ssid, "NearAP");
    snprintf(fx.ip_addr, sizeof fx.ip_addr, "192.168.1.42");
    surface_net_snapshot_invalidate();
    surface_net_tray_status_at(28500000, &avail, icon, sizeof icon, tip, sizeof tip);
    assert(avail == 1 && strcmp(icon, "wifi_connected") == 0 &&
           strstr(tip, "NearAP") != NULL && strstr(tip, "192.168.1.42") != NULL);

    /* 7. Remembered Wi-Fi networks: one-tap connect without password, stage on join, forget. */
    fx.has_saved_store = 1;
    snprintf(fx.state, sizeof fx.state, "idle");
    snprintf(fx.wifi_state, sizeof fx.wifi_state, "idle");
    fx.wifi_ssid[0] = '\0';
    snprintf(fx.saved_wifi, sizeof fx.saved_wifi, "NearAP\twpa2\n");
    surface_net_snapshot_invalidate();
    assert(surface_net_snapshot_read(&snap) == 0);
    assert(snap.has_saved_store == 1 && snap.wifi_saved_count == 1u &&
           strcmp(snap.wifi_saved_ssids[0], "NearAP") == 0);
    assert(surface_network_prefs_app.start(&st, &svcs) == 0);
    /* Double-tapping saved "NearAP" connects via /surface/net/connect_saved with no modal! */
    reset_counts();
    click(st, 100, 95, 29000000);
    click(st, 100, 95, 29150000);
    assert(text_focus_state == 0);
    assert(log_contains("/surface/net/connect_saved=NearAP"));
    /* Clicking Forget button (x=110..192, y=369) forgets "NearAP". */
    reset_counts();
    click(st, 150, 369, 29500000);
    assert(log_contains("/surface/net/forget_wifi=NearAP"));
    /* Double-tapping unsaved row 1 ("FarAP", y=111..143, center y=127) opens Join and stages! */
    reset_counts();
    click(st, 100, 127, 29800000);
    click(st, 100, 127, 29950000);
    assert(text_focus_state == 1);
    type_text(st, "rememberme1", 30000000);
    reset_counts();
    click(st, 457, 369, 30300000);
    assert(log_contains("/surface/net/stage_wifi=FarAP\twpa3\trememberme1"));
    assert(log_contains("/sys/net/wifi/profiles/0/connect=connect"));
    surface_network_prefs_app.stop(st);

    free(surf_px);
    puts("network_preferences: all 7 fixtures, saved Wi-Fi, kernel caps, Wi-Fi icons, one-tap scan, double-tap join, and passive-read checks passed");
    return 0;
}
