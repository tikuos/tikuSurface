/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * desktop_bindings.c - Desktop firmware bindings
 *
 * Implements the kernel operations requested by the desktop worker and its
 * runtime.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "../../desktop/bridge_os.h"
#include <hal/tiku_cpu.h>
#include <kernel/cpu/tiku_rtc.h>
#include <kernel/process/tiku_process.h>
#include <kernel/threads/tiku_thread.h>
#include <kernel/timers/tiku_clock.h>
#include <kernel/vfs/tiku_vfs.h>
#include <services/console/tiku_console.h>
#if defined(TIKU_BOARD_ESP32_P4X_FUNCTION_EV_BOARD)
#include <arch/esp32p4/tiku_psram_arch.h>
#include <kernel/vfs/tree/tiku_vfs_tree_data.h>
#elif defined(TIKU_BOARD_EK_RA8P1)
#include <arch/ra8p1/tiku_sdram_arch.h>
#else
#include <arch/esp32s31/tiku_psram_arch.h>
#endif
#include <kernel/memory/tiku_mem.h>
#include <malloc.h>
#include <services/storage/tiku_media_card.h>
#include <compat/posix/tiku_posix.h>
#include <errno.h>
#include <string.h>

extern struct tiku_process surface_process;
extern char __surface_psram_bss_start[] __attribute__((weak));
extern char __surface_psram_bss_end[] __attribute__((weak));

#if TIKU_P4X_PSRAM_BOOT
#include "p4x_services.h"
#endif

#if TIKU_SPEAKER_ENABLE
#include <services/audio/tiku_speaker.h>
#include "../../desktop/speaker.h"
_Static_assert(TIKU_SPEAKER_RING_SAMPLES >= SURFACE_SPEAKER_RING, "the kernel's ring takes the reserve");
#endif

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

/*
 * The preemptible desktop worker waits on a single queue for touch reports
 * and frame completion. Its stack lies in the runtime's PSRAM span. The
 * linker places its zero-initialized statics at the top of PSRAM.
 */

#if TIKU_P4X_PSRAM_BOOT || (defined(TIKU_BOARD_EK_RA8P1) && TIKU_PROCESS_RESOURCES_ENABLE)
tiku_thread_t surface_desktop_worker;
#else
static tiku_thread_t surface_desktop_worker;
#endif
static tiku_waitq_t desktop_queue;

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

int surface_os_desktop_start(void (*entry)(void *), void *arg, void *stack, size_t bytes)
{
    if (!tiku_thread_in_kernel() || stack == NULL || ((uintptr_t)stack & 15u) ||
        bytes < TIKU_THREAD_STACK_MIN) {
        return -1;
    }
    memset(&surface_desktop_worker, 0, sizeof surface_desktop_worker);
    surface_desktop_worker.stack_base = stack;
    surface_desktop_worker.stack_size = bytes;
    surface_desktop_worker.name = "desktop";
    tiku_thread_pin_kernel(&surface_desktop_worker);
    return tiku_thread_start(&surface_desktop_worker, entry, arg);
}

int surface_os_desktop_call(int (*fn)(void *), void *context)
{
    return tiku_thread_call(fn, context);
}

void surface_os_desktop_wait(int (*ready)(void *), void *context, uint64_t timeout_us)
{
    unsigned long ticks = 0;

    if (timeout_us != 0u) {
        uint64_t t = (timeout_us * TIKU_CLOCK_SECOND + 999999u) / 1000000u;

        ticks = t == 0u ? 1u : t > 0x7fffffffu ? 0x7fffffffu : (unsigned long)t;
    }
    tiku_atomic_enter();
    if (ready == NULL || !ready(context)) {
        (void)tiku_thread_wait(&desktop_queue, ticks);
    }
    tiku_atomic_exit();
}

void surface_os_desktop_wake(void)
{
    tiku_thread_wake_all(&desktop_queue);
}

void surface_os_desktop_kick(void)
{
    tiku_process_poll(&surface_process);
}

void surface_os_desktop_exit(void)
{
    tiku_thread_exit();
}

void surface_os_desktop_print(const void *bytes, size_t length)
{
#if TIKU_P4X_PSRAM_BOOT
    (void)bytes;
    (void)length;
#else
    if (tiku_thread_in_kernel()) tiku_console_write(bytes, length);
#endif
}

void surface_os_desktop_statics(void **base, size_t *bytes)
{
    uintptr_t start = (uintptr_t)__surface_psram_bss_start;
    uintptr_t end = (uintptr_t)__surface_psram_bss_end;

    *base = (void *)start;
    *bytes = (start != 0u && end > start) ? (size_t)(end - start) : 0u;
}

void surface_os_desktop_lock(void) { tiku_atomic_enter(); }
void surface_os_desktop_unlock(void) { tiku_atomic_exit(); }

size_t surface_os_desktop_sample(uintptr_t *out, size_t capacity, size_t scan_words)
{
    return tiku_thread_sample(&surface_desktop_worker, out, capacity, scan_words);
}

int surface_os_desktop_jobs_memory(void *memory, size_t bytes)
{
    if (!tiku_thread_in_kernel()) return -1;
    return tiku_posix_thread_memory(memory, bytes) == 0 ? 0 : -1;
}

int surface_os_desktop_store_memory(void *memory, size_t bytes)
{
    if (!tiku_thread_in_kernel()) return -1;
    return tiku_posix_store_memory(memory, bytes) == 0 ? 0 : -1;
}

int surface_os_desktop_authority(void)
{
    if (!tiku_thread_in_kernel()) return -1;
    uint8_t cap = TIKU_VFS_CAP_SYS | TIKU_VFS_CAP_FS;
#if TIKU_MIC_ENABLE || TIKU_SPEAKER_ENABLE || defined(TIKU_BOARD_EK_RA8P1)
    /* Sound Recorder and VFS Explorer actuate hardware nodes (LEDs, GPIO, mic). */
    cap |= TIKU_VFS_CAP_HW;
#endif
    (void)tiku_posix_authority_set(cap);
    return 0;
}

/* Allow-listed network control paths and their minimum required capabilities. */
static int net_control_cap(const char *path, tiku_vfs_cap_t *out_cap)
{
    static const char *const net_only[] = {
        "/sys/net/active",
        "/sys/net/ipv4/address",
        "/sys/net/dns/override",
        "/sys/net/dns/cache_flush",
        "/sys/net/dhcp/action",
        "/sys/net/slip/active",
        "/sys/net/ntp/server",
        "/sys/net/ntp/sync",
        "/sys/net/wifi/power",
        "/sys/net/wifi/scan",
        "/sys/net/wifi/disconnect",
    };
    static const char *const net_fs[] = {
        "/sys/net/wifi/saved",
        "/sys/net/wifi/vault/save",
        "/sys/net/wifi/vault/unlock",
        "/surface/net/stage_wifi",
        "/surface/net/forget_wifi",
        "/surface/net/connect_saved",
    };
    static const char prof_pfx[] = "/sys/net/wifi/profiles/";
    static const char cfg_pfx[] = "/sys/net/config/";

    if (path == NULL || out_cap == NULL) return 0;
    for (unsigned i = 0u; i < sizeof net_only / sizeof net_only[0]; i++) {
        if (strcmp(path, net_only[i]) == 0) {
            *out_cap = TIKU_VFS_CAP_NET;
            return 1;
        }
    }
    for (unsigned i = 0u; i < sizeof net_fs / sizeof net_fs[0]; i++) {
        if (strcmp(path, net_fs[i]) == 0) {
            *out_cap = (tiku_vfs_cap_t)(TIKU_VFS_CAP_NET | TIKU_VFS_CAP_FS);
            return 1;
        }
    }
    if (strncmp(path, prof_pfx, sizeof prof_pfx - 1u) == 0) {
        const char *row = path + sizeof prof_pfx - 1u;
        if (row[0] != '0' && row[0] != '1') return 0;
        if (strcmp(row + 1, "/connect") == 0) {
            *out_cap = (tiku_vfs_cap_t)(TIKU_VFS_CAP_NET | TIKU_VFS_CAP_FS);
            return 1;
        }
        if (strcmp(row + 1, "/ssid") == 0 || strcmp(row + 1, "/auth") == 0 ||
            strcmp(row + 1, "/password") == 0 || strcmp(row + 1, "/clear") == 0) {
            *out_cap = TIKU_VFS_CAP_NET;
            return 1;
        }
        return 0;
    }
    if (strncmp(path, cfg_pfx, sizeof cfg_pfx - 1u) == 0) {
        const char *id = path + sizeof cfg_pfx - 1u;
        const char *slash = strchr(id, '/');
        size_t id_len;
        if (slash == NULL) return 0;
        id_len = (size_t)(slash - id);
        if (id_len == 0u || id_len > 15u) return 0;
        for (size_t i = 0u; i < id_len; i++) {
            char c = id[i];
            int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                     (c >= '0' && c <= '9') || c == '-' || c == '_';
            if (!ok) return 0;
        }
        if (strcmp(slash, "/mode") == 0 || strcmp(slash, "/address") == 0 ||
            strcmp(slash, "/netmask") == 0 || strcmp(slash, "/gateway") == 0 ||
            strcmp(slash, "/dns") == 0 || strcmp(slash, "/apply") == 0) {
            *out_cap = TIKU_VFS_CAP_NET;
            return 1;
        }
    }
    return 0;
}

typedef struct {
    const char    *path;
    const void    *value;
    size_t         bytes;
    tiku_vfs_cap_t cap;
    int            vfs_rc;
} net_write_req_t;

static int net_write_kernel(void *arg)
{
    net_write_req_t *req = arg;
    tiku_vfs_cap_t saved = tiku_vfs_caller_cap_set(req->cap);
    req->vfs_rc = tiku_vfs_write(req->path, req->value, req->bytes);
    (void)tiku_vfs_caller_cap_set(saved);
    return 0;
}

static int vfs_rc_to_neg_errno(int rc)
{
    switch (rc) {
    case TIKU_VFS_OK:      return 0;
    case TIKU_VFS_ENOENT:  return -ENOENT;
    case TIKU_VFS_EACCES:  return -EACCES;
    case TIKU_VFS_EPERM:   return -EPERM;
    case TIKU_VFS_EINVAL:  return -EINVAL;
    case TIKU_VFS_EBUSY:   return -EBUSY;
    case TIKU_VFS_ENOTSUP: return -ENOTSUP;
    case TIKU_VFS_E2BIG:   return -E2BIG;
    default:               return -EIO;
    }
}

int surface_os_net_write(const char *path, const void *value, size_t bytes)
{
    net_write_req_t req;

    if (path == NULL || value == NULL || bytes == 0u || bytes > 128u) {
        return -EINVAL;
    }
    if (!net_control_cap(path, &req.cap)) {
        return -EPERM;
    }
    req.path = path;
    req.value = value;
    req.bytes = bytes;
    req.vfs_rc = TIKU_VFS_EIO;
    if (surface_os_desktop_call(net_write_kernel, &req) != 0) {
        return -EIO;
    }
    return vfs_rc_to_neg_errno(req.vfs_rc);
}

int surface_os_desktop_heap_memory(void *memory, size_t bytes)
{
    if (!tiku_thread_in_kernel()) return -1;
    return tiku_posix_heap_memory(memory, bytes) == 0 ? 0 : -1;
}

void surface_os_desktop_heap_use(size_t *used, size_t *total, uint32_t *refused, size_t *largest)
{
    tiku_posix_heap_use(used, total, refused, largest);
}

size_t surface_os_desktop_heap_live(void)
{
    struct mallinfo info = mallinfo();

    return (size_t)info.uordblks;
}

int surface_os_psram_extent(size_t *size, size_t *below, size_t *tier, size_t *spare)
{
    const uint8_t *base;
    tiku_mem_stats_t stats;

    if (!tiku_thread_in_kernel() ||
        tiku_tier_span_stats(TIKU_MEM_PSRAM, 0, &base, &stats) != TIKU_MEM_OK) return -1;
#if defined(TIKU_BOARD_ESP32_P4X_FUNCTION_EV_BOARD)
    *size = tiku_p4_psram_size();
    *below = (size_t)((uintptr_t)base - TIKU_P4_PSRAM_BASE);
#elif defined(TIKU_BOARD_EK_RA8P1)
    *size = TIKU_RA8P1_SDRAM_BYTES;
    *below = (size_t)((uintptr_t)base - TIKU_RA8P1_SDRAM_ADDR);
#else
    *size = tiku_s31_psram_size();
    *below = (size_t)((uintptr_t)base - TIKU_S31_PSRAM_BASE);
#endif
    *tier = stats.total_bytes;
    *spare = stats.total_bytes > stats.used_bytes ? stats.total_bytes - stats.used_bytes : 0u;
    return 0;
}

size_t surface_os_psram_top_store(void)
{
#if defined(TIKU_BOARD_ESP32_P4X_FUNCTION_EV_BOARD)
    const tiku_tfs_t *store = tiku_vfs_tree_data_store();
    uintptr_t end = TIKU_P4_PSRAM_BASE + tiku_p4_psram_size();
    if (store && store->mounted && store->be && store->be->size <= end - TIKU_P4_PSRAM_BASE &&
        (uintptr_t)store->be->base == end - store->be->size)
        return store->be->size;
#endif
    return 0;
}

void surface_os_desktop_lock_use(unsigned *mutexes, unsigned *conds, unsigned *refused)
{
    tiku_posix_thread_use(mutexes, conds, refused);
}

unsigned surface_os_desktop_canary_faults(void)
{
    return tiku_thread_canary_faults();
}

int surface_os_in_desktop(void)
{
    return tiku_thread_self() == &surface_desktop_worker;
}

int surface_os_desktop_blocked(void)
{
    return surface_desktop_worker.state == TIKU_THREAD_BLOCKED;
}

/* The SD clock the card is mounted at; the media service accepts up to
 * 20 MHz. */
#ifndef SURFACE_CARD_HZ
#define SURFACE_CARD_HZ 20000000u
#endif

#if !SURFACE_CARD_FAT
int surface_os_card_mount(void)
{
    /* Mounting discovers the volume's UUID and writes nothing. */
    return tiku_media_card_mount(NULL, NULL, SURFACE_CARD_HZ);
}
#endif

int surface_os_clock_state(void)
{
    switch (tiku_rtc_state()) {
    case TIKU_RTC_SET:
        return SURFACE_CLOCK_SET;
    case TIKU_RTC_RESUMED:
        return SURFACE_CLOCK_RESUMED;
    default:
        return SURFACE_CLOCK_UNSET;
    }
}

#if TIKU_USB_MOUSE_ENABLE
#include <interfaces/input/tiku_mouse.h>
#endif

int surface_os_mouse_read(uint32_t *sequence, int *dx, int *dy, unsigned *buttons, int *connected)
{
#if TIKU_USB_MOUSE_ENABLE
    tiku_mouse_report_t sample;
    if (!tiku_mouse_read(sequence, &sample)) return 0;
    *dx = sample.dx;
    *dy = sample.dy;
    *buttons = sample.buttons;
    *connected = sample.connected;
    return 1;
#else
    (void)sequence; (void)dx; (void)dy; (void)buttons; (void)connected;
    return 0;
#endif
}

#if defined(TIKU_BOARD_ESP32_P4X_FUNCTION_EV_BOARD)
#include "../../desktop/bluetooth.h"
#include <interfaces/bluetooth/tiku_hog.h>
#include <interfaces/bluetooth/tiku_bt.h>
#include <stdio.h>
#include <string.h>

int surface_os_bt_report(surface_bt_report_t *out)
{
    tiku_hog_input_t r;
    if (!tiku_hog_read(&r))
        return 0;
    memcpy(out->keys, r.keys, sizeof out->keys);
    out->dx = r.dx;
    out->dy = r.dy;
    out->wheel = r.wheel;
    out->buttons = r.buttons;
    out->connected = r.connected;
    return 1;
}

static int peer_order(const surface_bt_peer_t *a, const surface_bt_peer_t *b)
{
    int x = a->handle >= 0 ? 0 : a->bond >= 0 ? 1 : a->input ? 2 : a->name[0] ? 3 : 4;
    int y = b->handle >= 0 ? 0 : b->bond >= 0 ? 1 : b->input ? 2 : b->name[0] ? 3 : 4;
    if (x != y)
        return x - y;
    int cmp = strcmp(a->name, b->name);
    return cmp ? cmp : memcmp(a->address, b->address, 6);
}

int surface_os_bt_view(void *context)
{
    surface_bt_view_t *v = context;
    surface_bt_peer_t p = v->selected;
    int rc = 0;
    switch (v->op) {
    case SURFACE_BT_SCAN:
        rc = tiku_hog_scan();
        break;
    case SURFACE_BT_CONNECT:
        rc = tiku_hog_connect(p.type, p.address);
        break;
    case SURFACE_BT_FORGET:
        rc = p.bond >= 0 && tiku_bt_peer_bond(p.type, p.address) == p.bond ? tiku_hog_forget(p.bond)
                                                                           : -1;
        break;
    case SURFACE_BT_DISCONNECT: {
        tiku_bt_connection_t active[2];
        unsigned n = tiku_bt_connections(active, 2);
        rc = -1;
        for (unsigned i = 0; i < n; i++)
            if (active[i].handle == p.handle && active[i].peer_addr_type == p.type &&
                !memcmp(active[i].peer_addr, p.address, 6))
                rc = tiku_hog_disconnect(p.handle);
        break;
    }
    case SURFACE_BT_ACCEPT:
    case SURFACE_BT_REJECT:
        rc = tiku_bt_auth_confirm(v->op == SURFACE_BT_ACCEPT);
        break;
    }
    memset(v, 0, sizeof *v);
    v->scanning = tiku_bt_is_scanning();
    snprintf(v->status, sizeof v->status, "%s", tiku_hog_status());
    uint32_t number = 0;
    v->auth = tiku_bt_auth_pending(&number);
    v->passkey = number;
    tiku_bt_scan_entry_t results[TIKU_BT_SCAN_MAX];
    unsigned n = tiku_bt_scan_results(results, TIKU_BT_SCAN_MAX);
    for (unsigned i = 0; i < n; i++) {
        tiku_bt_scan_entry_t *e = &results[i];
        if (e->evt_type != 0 && e->evt_type != 1 && e->evt_type != 4)
            continue;
        surface_bt_peer_t *row = &v->peers[v->count++];
        memcpy(row->address, e->addr, 6);
        row->type = e->addr_type;
        row->input = e->hid;
        row->bond = tiku_bt_peer_bond(row->type, row->address);
        row->handle = -1;
        snprintf(row->name, sizeof row->name, "%.*s", (int)e->name_len, e->name);
    }
    for (unsigned slot = 0; slot < TIKU_BT_BOND_MAX; slot++) {
        unsigned i = 0;
        while (i < v->count && v->peers[i].bond != (int)slot)
            i++;
        if (i < v->count || v->count == SURFACE_BT_ROWS)
            continue;
        tiku_bt_bond_record_t b;
        if (tiku_bt_bond_load(slot, &b) || b.magic != TIKU_BT_BOND_MAGIC)
            continue;
        surface_bt_peer_t *row = &v->peers[v->count++];
        memcpy(row->address, b.peer_addr, 6);
        row->type = b.peer_addr_type;
        row->bond = slot;
        row->handle = -1;
    }
    tiku_bt_connection_t active[2];
    n = tiku_bt_connections(active, 2);
    for (unsigned j = 0; j < n; j++) {
        int bond = tiku_bt_peer_bond(active[j].peer_addr_type, active[j].peer_addr);
        for (unsigned i = 0; i < v->count; i++) {
            surface_bt_peer_t *row = &v->peers[i];
            if ((row->type == active[j].peer_addr_type &&
                 !memcmp(row->address, active[j].peer_addr, 6)) ||
                (bond >= 0 && row->bond == bond)) {
                row->handle = active[j].handle;
                row->type = active[j].peer_addr_type;
                memcpy(row->address, active[j].peer_addr, 6);
            }
        }
    }
    for (unsigned i = 0; i < v->count; i++) {
        surface_bt_peer_t *row = &v->peers[i];
        if (row->bond >= 0 && !row->name[0])
            snprintf(row->name, sizeof row->name, "%s", tiku_hog_bond_name(row->bond));
    }
    for (unsigned i = 1; i < v->count; i++) {
        surface_bt_peer_t row = v->peers[i];
        unsigned j = i;
        while (j && peer_order(&row, &v->peers[j - 1]) < 0) {
            v->peers[j] = v->peers[j - 1];
            j--;
        }
        v->peers[j] = row;
    }
    return rc;
}
#endif
