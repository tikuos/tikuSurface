/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * SPDX-License-Identifier: Apache-2.0
 */
#include "p4x_services.h"
#include <tiku.h>

#include "terminal.h"
#include "settings_io.h"
#include "display.h"
#include "bridge.h"
#include "runtime.h"
#include <kernel/fs/tiku_tfs.h>
#include <kernel/process/tiku_process.h>
#include <kernel/process/tiku_process_resources.h>

#include <kernel/vfs/tree/tiku_vfs_tree_data.h>
#include <stdio.h>
#include <string.h>

/* The image builder fills this section from the final ELF and link map. */
_Static_assert(sizeof(tiku_process_image_owner_t) == 16 &&
               sizeof(tiku_process_image_t) == 12 + 16 * TIKU_PROCESS_MAX,
               "P4X process image table requires RV32 words");
static const uint8_t image_storage[sizeof(tiku_process_image_t)]
    __attribute__((used, section(".process_image"))) = {0};

/* The file store is a separate span of volatile PSRAM after the desktop image. */
static tiku_tfs_t files;
static int ram_write(tiku_nvm_backend_t *be, size_t offset, const void *data, size_t n)
{
    if (offset > be->size || n > be->size - offset) return -1;
    memmove(be->base + offset, data, n);
    return 0;
}
static tiku_nvm_backend_t ram_files = {
    .base = (uint8_t *)0x49d00000u, .size = 3u * 1024u * 1024u, .write = ram_write
};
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
    if (tiku_tfs_init(&files, &ram_files)) return 0;
    if (!tiku_process_observer_add(owner_exit, NULL)) return 0;
    started = 1;
    return 1;
}
