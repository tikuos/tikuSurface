/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_app_file.c - Module file ownership tests
 *
 * Checks that a TFS snapshot stays valid while the loader reads the native
 * image.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "app_module.h"
#include <kernel/fs/tiku_tfs.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* STATIC DATA                                                               */
/*---------------------------------------------------------------------------*/

static tiku_tfs_t store;
static int elf_result, calls;
static const char original[] = "original";

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

static int write_bytes(tiku_nvm_backend_t *be, size_t offset, const void *src, size_t n)
{
    assert(offset <= be->size && n <= be->size - offset);
    memcpy(be->base + offset, src, n);
    return 0;
}

int surface_app_module_load(surface_app_module_t *module, const tiku_elf_reader_t *reader,
                            uint32_t limit, uint8_t arena_id)
{
    char bytes[sizeof original];
    (void)module;
    assert(limit == 4096 && arena_id == 17);
    ++calls;
    assert(reader->size == sizeof original);
    assert(!reader->read(reader->ctx, 0, bytes, sizeof bytes));
    assert(tiku_tfs_write(&store, "app", "next", 5) == TFS_ERR_BUSY);
    assert(tiku_tfs_delete(&store, "app") == TFS_ERR_BUSY);
    assert(!reader->read(reader->ctx, 3, bytes + 3, sizeof bytes - 3));
    assert(!memcmp(original, bytes, sizeof bytes));
    assert(reader->read(reader->ctx, UINT32_MAX, bytes, 2));
    assert(reader->read(reader->ctx, 1, bytes, sizeof bytes));
    return elf_result;
}

/*---------------------------------------------------------------------------*/
/* TEST CASES                                                                */
/*---------------------------------------------------------------------------*/

int main(void)
{
    static uint8_t memory[TIKU_TFS_EXTENT_FOR_SLOTS(16)];
    tiku_nvm_backend_t backend = {.base = memory, .size = sizeof memory, .write = write_bytes};
    surface_app_module_t module = {0};
    tiku_tfs_wr_t writer = {0};
    int fs_result;
    assert(!tiku_tfs_init(&store, &backend));
    assert(surface_app_module_load_file(&module, &store, "absent", 4096, 17, &fs_result) == TIKU_ELF_IO);
    assert(fs_result == TFS_ERR_NOTFOUND && calls == 0);
    assert(!tiku_tfs_write(&store, "app", original, sizeof original));
    assert(!tiku_tfs_open_w(&store, &writer, "other", 32));
    assert(surface_app_module_load_file(&module, &store, "app", 4096, 17, &fs_result) == TIKU_ELF_IO);
    assert(fs_result == TFS_ERR_BUSY && calls == 0);
    tiku_tfs_abort(&writer);
    elf_result = TIKU_ELF_IDENTITY;
    assert(surface_app_module_load_file(&module, &store, "app", 4096, 17, &fs_result) == elf_result);
    assert(fs_result == TFS_OK && calls == 1);
    assert(!tiku_tfs_write(&store, "app", original, sizeof original));
    elf_result = TIKU_ELF_OK;
    assert(!surface_app_module_load_file(&module, &store, "app", 4096, 17, NULL));
    assert(!tiku_tfs_delete(&store, "app") && calls == 2);
    puts("Held file survived mutation attempts, released after ELF success and failure");
    return 0;
}
