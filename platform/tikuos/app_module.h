/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * app_module.h - Module image lifetime
 *
 * Tracks the storage owned by a loaded native application and the references
 * that delay its release.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_APP_MODULE_H
#define SURFACE_APP_MODULE_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include <kernel/memory/tiku_mem.h>
#include <kernel/module/tiku_elf32.h>

/** The section holding the 32-byte SDK fingerprint a module was built for. */
#define SURFACE_APP_ABI_SECTION ".tiku.abi"

/*---------------------------------------------------------------------------*/
/* TYPES                                                                     */
/*---------------------------------------------------------------------------*/

typedef struct surface_app_lease surface_app_lease_t;
typedef struct {
    tiku_arena_t arena;
    tiku_elf_image_t image;
    surface_app_lease_t *leases;   /**< Outstanding references to the loaded image */
    uint8_t arena_id;
    uint8_t closing;   /**< Reject new leases until the image is released */
} surface_app_module_t;

/** A caller-owned, zero-initialized lease at a fixed address until release. */
struct surface_app_lease {
    surface_app_module_t *module;
    surface_app_lease_t *next;
};

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/** Acquire on the kernel thread before dispatch or queuing a callback.
 * The returned image remains live until this lease is released. */
const tiku_elf_image_t *surface_app_module_acquire(surface_app_module_t *module,
                                                   surface_app_lease_t *lease);
/** Release on the kernel thread after the borrower returns from module code. */
void surface_app_module_release(surface_app_lease_t *lease);

/** Load a trusted SDK module on the kernel thread from one stable snapshot.
 * Initialize module to zero. The caller selects the arena ID and image budget. */
int surface_app_module_load(surface_app_module_t *module, const tiku_elf_reader_t *reader,
                            uint32_t max_image_bytes, uint8_t arena_id);
struct tiku_tfs;
/** Hold a TFS file for loading on the kernel thread. Return the ELF status.
 * Optional file_status receives the TFS lookup or admission result. */
int surface_app_module_load_file(surface_app_module_t *module, struct tiku_tfs *store,
                                 const char *name, uint32_t max_image_bytes,
                                 uint8_t arena_id, int *file_status);
/** Close admission on the kernel thread. The final lease releases the image.
 * Keep the module handle alive until its arena is inactive. */
void surface_app_module_unload(surface_app_module_t *module);
#endif
