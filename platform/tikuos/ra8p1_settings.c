/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * ra8p1_settings.c - RA8P1 calibration storage
 *
 * Reads and writes the desktop's touch calibration records in the board data
 * store.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "settings_io.h"
#include "runtime.h"
#include <kernel/fs/tiku_tfs.h>
#include <kernel/vfs/tree/tiku_vfs_tree_data.h>

static const char calibration_key[] = "surface-ra8p1-cal";

int surface_os_settings_read(unsigned char *out, size_t capacity, size_t *length)
{
    if (!out || !length || !surface_os_in_owner()) {
        return -1;
    }
    tiku_tfs_t *fs = tiku_vfs_tree_data_store();
    if (!fs) {
        return -1;
    }
    int rc = tiku_tfs_read(fs, calibration_key, out, capacity, length);
    return rc == TFS_OK ? 0 : rc == TFS_ERR_NOTFOUND ? 1 : -1;
}

int surface_os_settings_write(const unsigned char *data, size_t length)
{
    if (!data || length != SURFACE_SETTINGS_BYTES || !surface_os_in_owner()) return -1;
    tiku_tfs_t *fs = tiku_vfs_tree_data_store();
    return fs && tiku_tfs_write(fs, calibration_key, data, length) == TFS_OK ? 0 : -1;
}
