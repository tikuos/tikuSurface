/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * app_descriptor.c - Application descriptor checks
 *
 * Validates the data exported by a loaded application before the desktop calls
 * its entry points.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "app_descriptor.h"
#include <string.h>

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/** @brief Initialized bytes remaining in the containing segment. */
static size_t available(const tiku_elf_image_t *image, const void *ptr)
{
    uintptr_t p = (uintptr_t)ptr;
    if (p < image->address) return 0;
    uintptr_t offset = p-image->address;
    if (offset >= image->code_offset && offset-image->code_offset < image->code_bytes)
        return image->code_bytes-(offset-image->code_offset);
    if (offset >= image->data_offset && offset-image->data_offset < image->data_bytes)
        return image->data_bytes-(offset-image->data_offset);
    return 0;
}

static int label(const tiku_elf_image_t *image, const char *s)
{
    size_t n = available(image,s);
    return n && *s && memchr(s,0,n);
}

const tiku_app_descriptor_t *surface_app_descriptor(const tiku_elf_image_t *image)
{
    if (!image || !image->write_map || (uintptr_t)image->write_map != image->address)
        return NULL;
    const tiku_app_export_t *entry = (const void *)(image->write_map+image->entry_offset);
    if (available(image,entry) < sizeof *entry || entry->abi != TIKU_APP_ABI ||
        entry->size != sizeof(tiku_app_descriptor_t)) return NULL;
    const tiku_app_descriptor_t *app = entry->app;
    if ((uintptr_t)app % _Alignof(tiku_app_descriptor_t) || available(image,app) < sizeof *app ||
        !label(image,app->id) || !label(image,app->name)) return NULL;
    const uintptr_t callbacks[] = {(uintptr_t)app->start,(uintptr_t)app->stop,
        (uintptr_t)app->event,(uintptr_t)app->tick,(uintptr_t)app->pick,(uintptr_t)app->run,
        (uintptr_t)app->picked,(uintptr_t)app->event_in,(uintptr_t)app->closed,
        (uintptr_t)app->board_said,(uintptr_t)app->message};
    uintptr_t code = image->address+image->code_offset;
    for (unsigned i = 0; i < sizeof callbacks/sizeof callbacks[0]; ++i) {
        uintptr_t fn = callbacks[i];
#if defined(__arm__)
        if (fn && (!(fn & 1u) || (fn & ~1u) < code || (fn & ~1u) - code >= image->code_bytes))
            return NULL;
#else
        if (fn && (fn % 2 || fn < code || fn-code >= image->code_bytes)) return NULL;
#endif
    }
    return app;
}
