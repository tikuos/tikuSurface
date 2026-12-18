/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * app_file.c - Native module files
 *
 * Holds a TikuOS file snapshot while the loader reads a native application
 * image.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "app_module.h"
#include <kernel/fs/tiku_tfs.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* PRIVATE TYPES                                                             */
/*---------------------------------------------------------------------------*/

typedef struct {
    const uint8_t *data;
    size_t length;
} mapped_file_t;

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

static int read_file(void *context, uint32_t offset, void *out, uint32_t bytes)
{
    const mapped_file_t *file = context;
    if (offset > file->length || bytes > file->length - offset) return -1;
    memcpy(out, file->data + offset, bytes);
    return 0;
}

int surface_app_module_load_file(surface_app_module_t *module, tiku_tfs_t *store,
                                 const char *name, uint32_t max_image_bytes,
                                 uint8_t arena_id, int *file_status)
{
    tiku_tfs_hold_t hold = {0};
    int result = TIKU_ELF_IO;
    int status = tiku_tfs_hold(store, &hold);
    if (status == TFS_OK) {
        const void *data;
        size_t length;
        status = tiku_tfs_map(store, name, &data, &length);
#if SIZE_MAX > UINT32_MAX
        if (status == TFS_OK && length > UINT32_MAX) status = TFS_ERR_TOOBIG;
#endif
        if (status == TFS_OK) {
            mapped_file_t file = {data, length};
            tiku_elf_reader_t reader = {&file, (uint32_t)length, read_file};
            result = surface_app_module_load(module, &reader, max_image_bytes, arena_id);
        }
        (void)tiku_tfs_release(&hold);
    }
    if (file_status) *file_status = status;
    return result;
}
