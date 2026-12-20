/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * app_module.c - Native module loader
 *
 * Places the application image in memory, resolves imports and publishes the
 * bound module.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "app_module.h"
#include "app_descriptor.h"
#include "app_import.h"
#include <hal/tiku_cpu.h>

/*---------------------------------------------------------------------------*/
/* PRIVATE FUNCTIONS                                                         */
/*---------------------------------------------------------------------------*/

static int reserve(void *ctx, uint32_t bytes, uint32_t align, uint8_t **map, uint32_t *address)
{
    surface_app_module_t *module = ctx;
    if (align > 4096 || bytes > UINT32_MAX-align+1 ||
        tiku_tier_arena_create_span(&module->arena, TIKU_MEM_PSRAM, 0, bytes+align-1, 64, module->arena_id)) return -1;
    *address = ((uintptr_t)module->arena.buf+align-1) & ~(align-1);
    *map = (uint8_t *)(uintptr_t)*address;
    return 0;
}

static int publish(void *ctx, uint8_t *map, uint32_t bytes)
{
    (void)ctx;
    tiku_cpu_dcache_clean(map,bytes);
    tiku_cpu_icache_invalidate();
    return 0;
}

static void release(void *ctx, uint8_t *map)
{
    (void)map;
    surface_app_module_t *module = ctx;
    (void)tiku_arena_destroy(&module->arena);
}

static tiku_elf_target_t target_for(surface_app_module_t *module)
{
    return (tiku_elf_target_t){module, reserve, surface_app_import, publish, release};
}

/*---------------------------------------------------------------------------*/
/* PUBLIC FUNCTIONS                                                          */
/*---------------------------------------------------------------------------*/

int surface_app_module_load(surface_app_module_t *module, const tiku_elf_reader_t *reader,
                            uint32_t max_image_bytes, uint8_t arena_id)
{
    if (!module || module->arena.active || module->image.write_map) return TIKU_ELF_FORMAT;
    const tiku_elf_contract_t contract = {SURFACE_APP_ABI_SECTION, tiku_surface_app_exports.fingerprint,
                                          TIKU_APP_EXPORT, sizeof(tiku_app_export_t), max_image_bytes};
    tiku_elf_target_t target = target_for(module);
    module->arena_id = arena_id;
    module->closing = 0;
    int status = tiku_elf32_load(reader, &contract, &target, &module->image);
    if (!status && !surface_app_descriptor(&module->image)) {
        tiku_elf32_unload(&target, &module->image);
        return TIKU_ELF_FORMAT;
    }
    return status;
}

const tiku_elf_image_t *surface_app_module_acquire(surface_app_module_t *module,
                                                   surface_app_lease_t *lease)
{
    if (!module || !lease || lease->module || module->closing || !module->image.write_map)
        return NULL;
    lease->module = module;
    lease->next = module->leases;
    module->leases = lease;
    return &module->image;
}

void surface_app_module_unload(surface_app_module_t *module)
{
    if (!module || !module->image.write_map) return;
    module->closing = 1;
    if (!module->leases) {
        tiku_elf_target_t target = target_for(module);
        tiku_elf32_unload(&target, &module->image);
    }
}

void surface_app_module_release(surface_app_lease_t *lease)
{
    if (!lease || !lease->module) return;
    surface_app_module_t *module = lease->module;
    surface_app_lease_t **link = &module->leases;
    while (*link && *link != lease) link = &(*link)->next;
    if (*link == lease) {
        *link = lease->next;
        *lease = (surface_app_lease_t){0};
        if (module->closing && !module->leases) surface_app_module_unload(module);
    }
}
