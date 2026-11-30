/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * app_descriptor.h - the descriptor exported by a loaded Stomme application.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef SURFACE_APP_DESCRIPTOR_H
#define SURFACE_APP_DESCRIPTOR_H
#include <kernel/module/tiku_elf32.h>
#include "tiku_app.h"

/** Return the descriptor if its labels and callback pointers belong to the image. */
const tiku_app_descriptor_t *surface_app_descriptor(const tiku_elf_image_t *image);
#endif
