/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * p4x_services.c - P4X desktop startup
 *
 * Mounts onboard storage and starts the board services required by the desktop
 * worker.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "p4x_services.h"
#include "boot.h"
#include "sync_service.h"
#if SURFACE_RADIO
#include "radio_link.h"
#endif
#include <tiku.h>
#include "p4x_store.h"
#include "terminal.h"
#include "settings_io.h"
#include "display.h"
#include "bridge.h"
#include "runtime.h"
#include <kernel/fs/tiku_tfs.h>
#include <kernel/process/tiku_process.h>
#include <kernel/process/tiku_process_resources.h>
#include <kernel/vfs/tree/tiku_vfs_tree_data.h>
#if TIKU_DRV_WIFI_HOSTED_ENABLE
#include <arch/esp32p4/tiku_hosted_sdio_arch.h>
#include <tikukits/net/ipv4/tiku_kits_net_tcp.h>
#endif
#include <stdio.h>

#if TIKU_DRV_WIFI_HOSTED_ENABLE
_Static_assert(TIKU_P4_HOSTED_STA_QUEUE > TIKU_KITS_NET_TCP_RX_BUF_SIZE / TIKU_KITS_NET_TCP_MSS,
               "the Wi-Fi queue has no room for a TCP window of full segments");
#endif

/* The image builder fills this section from the final ELF and link map. */
_Static_assert(sizeof(tiku_process_image_owner_t) == 16 &&
               sizeof(tiku_process_image_t) == 12 + 16 * TIKU_PROCESS_MAX,
               "P4X process image table requires RV32 words");
static const uint8_t image_storage[sizeof(tiku_process_image_t)]
    __attribute__((used, section(".process_image"))) = {0};

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

static tiku_tfs_t files;

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

tiku_tfs_t *tiku_vfs_tree_data_store(void) { return &files; }
int surface_os_settings_read(unsigned char *out, size_t cap, size_t *n)
{
    int r = tiku_tfs_read(&files, "tikusurface-cal-v1", out, cap, n);
    return r == TFS_ERR_NOTFOUND ? 1 : r;
}
int surface_os_settings_write(const unsigned char *data, size_t n)
{
    return tiku_tfs_write(&files, "tikusurface-cal-v1", data, n);
}

/** @brief Report completed scanouts through the shell's ordinary VFS path. */
static int desktop_status(char *buf, size_t cap)
{
    surface_frame_stats_t stats;
    if (!surface_runtime_frame_stats(&stats)) return -1;
    return snprintf(buf, cap, "TikuOS %s TikuSurface flash frames=%lu ready=%d\n",
                    TIKU_VERSION, (unsigned long)stats.completed,
                    stats.completed > 0 && surface_desktop_bridge.waits > 0);
}

static const tiku_vfs_node_t desktop_node = {
    .name = "desktop", .type = TIKU_VFS_FILE, .read = desktop_status
};

/** @brief Release the Terminal's console capture when its owner exits. */
static void owner_exit(const tiku_process_observation_t *event, void *ctx)
{
    (void)ctx;
    if (event->transition == TIKU_PROCESS_EXITING) surface_terminal_exited(event->process);
}

int surface_p4x_services_start(void)
{
    static int started;
    if (started) return 1;
    if (tiku_vfs_mount("/sys", &desktop_node)) return 0;
    if (tiku_vfs_mount("/", tiku_application_vfs_get())) return 0;
    if (surface_p4x_store_mount(&files, (void *)0x49d00000u, 3u * 1024u * 1024u)) return 0;
    if (!tiku_process_observer_add(owner_exit, NULL)) return 0;
#if SURFACE_PACKAGES
    surface_p4x_packages_start();
#endif
    surface_sync_service_start();
#if SURFACE_RADIO
    surface_radio_link_start();
#endif
    started = 1;
    return 1;
}
