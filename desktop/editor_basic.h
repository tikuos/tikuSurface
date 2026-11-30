/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * editor_basic.h - a desktop document's owned interpreter job.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef SURFACE_EDITOR_BASIC_H
#define SURFACE_EDITOR_BASIC_H
#include <stddef.h>
#include <sys/types.h>
int surface_editor_basic_start(void *owner, const char *source, char *note, size_t cap);
ssize_t surface_editor_basic_read(void *owner, char *out, size_t cap);
int surface_editor_basic_result(void *owner);
void surface_editor_basic_close(void *owner);
#endif
