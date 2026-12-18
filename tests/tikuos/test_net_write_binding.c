/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_net_write_binding.c - Network write authority tests
 *
 * Exercises the checks applied by surface_os_net_write before a setting
 * reaches the kernel.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "bridge_os.h"
#include <kernel/cpu/tiku_rtc.h>
#include <kernel/memory/tiku_mem.h>
#include <kernel/process/tiku_process.h>
#include <kernel/threads/tiku_thread.h>
#include <kernel/vfs/tiku_vfs.h>
#include <compat/posix/tiku_posix.h>
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* MODELLED KERNEL THREAD, VFS CALLER CAP, AND POSIX AUTHORITY               */
/*---------------------------------------------------------------------------*/

static int in_kernel = 1;
static int desktop_calls;
static tiku_vfs_cap_t caller_cap = TIKU_VFS_CAP_SYS;
static tiku_vfs_cap_t observed_write_cap;
static tiku_vfs_cap_t posix_auth_cap;
static int vfs_writes;
static int next_vfs_rc = TIKU_VFS_OK;
static char last_vfs_path[80];
static char last_vfs_val[132];

int tiku_thread_in_kernel(void) { return in_kernel; }
int tiku_thread_call(int (*fn)(void *), void *ctx)
{
    int prev = in_kernel;
    int rc;
    desktop_calls++;
    in_kernel = 1;
    rc = fn(ctx);
    in_kernel = prev;
    return rc;
}
int tiku_thread_start(tiku_thread_t *t, void (*e)(void *), void *a) { (void)t; (void)e; (void)a; return 0; }
int tiku_thread_wait(tiku_waitq_t *q, unsigned long ticks) { (void)q; (void)ticks; return 0; }
void tiku_thread_wake_all(tiku_waitq_t *q) { (void)q; }
void tiku_thread_exit(void) {}
tiku_thread_t *tiku_thread_self(void) { return NULL; }
size_t tiku_thread_sample(const tiku_thread_t *t, uintptr_t *o, size_t c, size_t s) { (void)t; (void)o; (void)c; (void)s; return 0; }
uint16_t tiku_thread_canary_faults(void) { return 0; }
void tiku_atomic_enter(void) {}
void tiku_atomic_exit(void) {}
struct tiku_process surface_process;
void tiku_process_poll(struct tiku_process *p) { (void)p; }
void tiku_console_write(const void *b, size_t l) { (void)b; (void)l; }
int tiku_posix_thread_memory(void *m, size_t b) { (void)m; (void)b; return 0; }
int tiku_posix_store_memory(void *m, size_t b) { (void)m; (void)b; return 0; }
int tiku_posix_heap_memory(void *m, size_t b) { (void)m; (void)b; return 0; }
void tiku_posix_heap_use(size_t *u, size_t *t, uint32_t *r, size_t *l) { (void)u; (void)t; (void)r; (void)l; }
void tiku_posix_thread_use(unsigned *m, unsigned *c, unsigned *r) { (void)m; (void)c; (void)r; }
uint8_t tiku_posix_authority_set(uint8_t cap)
{
    uint8_t prev = posix_auth_cap;
    posix_auth_cap = cap;
    return prev;
}
tiku_mem_err_t tiku_tier_span_stats(tiku_mem_tier_t tier, uint8_t idx, const uint8_t **base, tiku_mem_stats_t *st)
{
    (void)tier; (void)idx; (void)base; (void)st;
    return TIKU_MEM_ERR_INVALID;
}
size_t tiku_s31_psram_size(void) { return 0; }
int tiku_media_card_mount(const uint32_t *c, const uint8_t *u, uint32_t hz) { (void)c; (void)u; (void)hz; return -1; }
tiku_rtc_state_t tiku_rtc_state(void) { return TIKU_RTC_UNSET; }

tiku_vfs_cap_t tiku_vfs_caller_cap_set(tiku_vfs_cap_t cap)
{
    tiku_vfs_cap_t prev = caller_cap;
    caller_cap = cap;
    return prev;
}

int tiku_vfs_write(const char *path, const char *buf, size_t len)
{
    vfs_writes++;
    observed_write_cap = caller_cap;
    snprintf(last_vfs_path, sizeof last_vfs_path, "%s", path);
    size_t n = len < sizeof last_vfs_val - 1u ? len : sizeof last_vfs_val - 1u;
    memcpy(last_vfs_val, buf, n);
    last_vfs_val[n] = '\0';
    return next_vfs_rc;
}

/*---------------------------------------------------------------------------*/
/* TEST CASES                                                                */
/*---------------------------------------------------------------------------*/

int main(void)
{
    /* The desktop lacks TIKU_VFS_CAP_NET even with TIKU_S31_WIFI_ENABLE=1. */
    in_kernel = 1;
    assert(surface_os_desktop_authority() == 0);
    assert((posix_auth_cap & TIKU_VFS_CAP_SYS) != 0u);
    assert((posix_auth_cap & TIKU_VFS_CAP_FS) != 0u);
    assert((posix_auth_cap & TIKU_VFS_CAP_NET) == 0u);

    /* 2. Desktop worker calls surface_os_net_write() -> runs on kernel thread,
     *    elevates strictly to CAP_NET for non-FS controls, and restores prior cap. */
    in_kernel = 0;
    caller_cap = TIKU_VFS_CAP_SYS;
    assert(surface_os_net_write("/sys/net/active", "wifi", 4u) == 0);
    assert(desktop_calls == 1 && vfs_writes == 1);
    assert(observed_write_cap == TIKU_VFS_CAP_NET);
    assert(caller_cap == TIKU_VFS_CAP_SYS);

    assert(surface_os_net_write("/sys/net/config/wifi/apply", "apply", 5u) == 0);
    assert(observed_write_cap == TIKU_VFS_CAP_NET);
    assert(caller_cap == TIKU_VFS_CAP_SYS);

    /* 3. Connect, forget, and vault operations receive NET|FS and restore cap. */
    assert(surface_os_net_write("/sys/net/wifi/profiles/0/connect", "connect", 7u) == 0);
    assert(observed_write_cap == (TIKU_VFS_CAP_NET | TIKU_VFS_CAP_FS));
    assert(caller_cap == TIKU_VFS_CAP_SYS);

    assert(surface_os_net_write("/sys/net/wifi/saved", "forget", 6u) == 0);
    assert(observed_write_cap == (TIKU_VFS_CAP_NET | TIKU_VFS_CAP_FS));
    assert(caller_cap == TIKU_VFS_CAP_SYS);

    assert(surface_os_net_write("/sys/net/wifi/vault/save", "passphrase12", 12u) == 0);
    assert(observed_write_cap == (TIKU_VFS_CAP_NET | TIKU_VFS_CAP_FS));
    assert(caller_cap == TIKU_VFS_CAP_SYS);

    /* 4. Kernel errors propagate cleanly AND still restore caller_cap! */
    next_vfs_rc = TIKU_VFS_EPERM;
    assert(surface_os_net_write("/sys/net/wifi/scan", "start", 5u) == -EPERM);
    assert(caller_cap == TIKU_VFS_CAP_SYS);
    next_vfs_rc = TIKU_VFS_EBUSY;
    assert(surface_os_net_write("/sys/net/ntp/sync", "sync", 4u) == -EBUSY);
    assert(caller_cap == TIKU_VFS_CAP_SYS);
    next_vfs_rc = TIKU_VFS_OK;

    /* Reject unsupported, malformed and non-network paths before VFS dispatch. */
    int writes_before = vfs_writes;
    assert(surface_os_net_write("/sys/device/name", "hack", 4u) == -EPERM);
    assert(surface_os_net_write("/data/secret", "x", 1u) == -EPERM);
    assert(surface_os_net_write("/sys/net/wifi/profiles/2/connect", "connect", 7u) == -EPERM);
    assert(surface_os_net_write("/sys/net/config/../active", "wifi", 4u) == -EPERM);
    assert(surface_os_net_write("/sys/net/config/bad.id/mode", "static", 6u) == -EPERM);
    assert(surface_os_net_write("/sys/net/active", "", 0u) == -EINVAL);
    {
        char big[130];
        memset(big, 'a', sizeof big);
        assert(surface_os_net_write("/sys/net/active", big, 129u) == -EINVAL);
    }
    assert(vfs_writes == writes_before);
    assert(caller_cap == TIKU_VFS_CAP_SYS);

    puts("net_write_binding: scoped authority, allow-list, and capability restoration passed");
    return 0;
}
