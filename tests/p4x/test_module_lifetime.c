/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_module_lifetime.c - Module lifetime tests
 *
 * Exercises loader admission and checks when a module's arena can be released.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "app_module.h"
#include "app_exports.h"
#include "app_descriptor.h"
#include <assert.h>
#include <stdio.h>

const surface_app_exports_t tiku_surface_app_exports = {0};

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

static uint8_t storage;
static tiku_app_descriptor_t descriptor;
static int releases;

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

int tiku_elf32_load(const tiku_elf_reader_t *reader, const tiku_elf_contract_t *contract,
                    const tiku_elf_target_t *target, tiku_elf_image_t *image)
{
    (void)reader;
    (void)contract;
    ((surface_app_module_t *)target->ctx)->arena.active = 1;
    image->write_map = &storage;
    return TIKU_ELF_OK;
}

const tiku_app_descriptor_t *surface_app_descriptor(const tiku_elf_image_t *image)
{
    return image->write_map ? &descriptor : NULL;
}

void tiku_elf32_unload(const tiku_elf_target_t *target, tiku_elf_image_t *image)
{
    if (image->write_map) {
        target->release(target->ctx, image->write_map);
        *image = (tiku_elf_image_t){0};
    }
}

tiku_mem_err_t tiku_tier_arena_create_span(tiku_arena_t *arena, tiku_mem_tier_t tier,
        uint8_t span, tiku_mem_arch_size_t bytes, tiku_mem_arch_size_t alignment, uint8_t id)
{
    (void)arena; (void)tier; (void)span; (void)bytes; (void)alignment; (void)id;
    return TIKU_MEM_ERR_FULL;
}

tiku_mem_err_t tiku_arena_destroy(tiku_arena_t *arena)
{
    assert(arena->active);
    arena->active = 0;
    releases++;
    return TIKU_MEM_OK;
}

void tiku_cpu_dcache_clean(const void *map, unsigned long bytes) { (void)map; (void)bytes; }
void tiku_cpu_icache_invalidate(void) {}

/*---------------------------------------------------------------------------*/
/* TEST CASES                                                                */
/*---------------------------------------------------------------------------*/

int main(void)
{
    surface_app_module_t module = {0}, peer = {0};
    surface_app_lease_t a = {0}, b = {0}, c = {0};
    assert(!surface_app_module_acquire(&module, &a));
    assert(!surface_app_module_load(&module, NULL, 4096, 1));
    assert(!surface_app_module_load(&peer, NULL, 4096, 2));
    assert(surface_app_module_acquire(&module, &a) == &module.image);
    assert(!surface_app_module_acquire(&peer, &a));
    assert(surface_app_module_acquire(&module, &b) == &module.image);
    surface_app_module_unload(&module);
    surface_app_module_unload(&module);
    assert(module.image.write_map && releases == 0);
    assert(!surface_app_module_acquire(&module, &c));
    assert(surface_app_module_load(&module, NULL, 4096, 1) != 0);
    surface_app_module_release(&a);
    surface_app_module_release(&a);
    assert(module.image.write_map && releases == 0);
    surface_app_module_release(&b);
    assert(!module.image.write_map && releases == 1);
    assert(!surface_app_module_load(&module, NULL, 4096, 1));
    assert(surface_app_module_acquire(&module, &a) == &module.image);
    surface_app_module_release(&a);
    assert(module.image.write_map && releases == 1);
    surface_app_module_unload(&module);
    surface_app_module_unload(&module);
    assert(!module.image.write_map && peer.image.write_map && releases == 2);
    surface_app_module_unload(&peer);
    assert(releases == 3);
    puts("Module lease admission, deferred release, peer and reload passed");
    return 0;
}
