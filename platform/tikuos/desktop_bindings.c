/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * desktop_bindings.c - TikuOS calls for the desktop thread and its runtime.
 *
 * The desktop runs on one preemptible TikuOS worker whose stack lies in the
 * runtime's PSRAM span.  It blocks on one wait queue, which the kernel
 * runtime wakes when touch input arrives or a frame reaches the panel.  The
 * desktop's zero-initialized statics live in a PSRAM section the linker
 * script places at the top of PSRAM.
 * SPDX-License-Identifier: Apache-2.0
 */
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
#include <string.h>

extern struct tiku_process surface_process;
extern char __surface_psram_bss_start[] __attribute__((weak));
extern char __surface_psram_bss_end[] __attribute__((weak));

#if TIKU_P4X_PSRAM_BOOT
#include "p4x_services.h"
tiku_thread_t surface_desktop_worker;
#else
static tiku_thread_t surface_desktop_worker;
#endif
static tiku_waitq_t desktop_queue;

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
#if TIKU_S31_WIFI_ENABLE
    cap |= TIKU_VFS_CAP_NET;
#endif
#if TIKU_MIC_ENABLE || defined(TIKU_BOARD_EK_RA8P1)
    /* Sound Recorder and VFS Explorer actuate hardware nodes (LEDs, GPIO, mic). */
    cap |= TIKU_VFS_CAP_HW;
#endif
    (void)tiku_posix_authority_set(cap);
    return 0;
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

int surface_os_card_mount(void)
{
    /* Mounting discovers the volume's UUID and writes nothing. */
    return tiku_media_card_mount(NULL, NULL, SURFACE_CARD_HZ);
}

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
