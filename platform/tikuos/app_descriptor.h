/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * app_descriptor.h - Native application descriptors
 *
 * Describes the checks on the Stomme application descriptor exported by a
 * loaded module.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_APP_DESCRIPTOR_H
#define SURFACE_APP_DESCRIPTOR_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include <kernel/module/tiku_elf32.h>
#include "tiku_app.h"

/** Return the descriptor if its labels and callback pointers belong to the image. */
const tiku_app_descriptor_t *surface_app_descriptor(const tiku_elf_image_t *image);
#endif
