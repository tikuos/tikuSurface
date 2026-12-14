/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * app_files.h - file handles held by a scheduled application.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef SURFACE_APP_FILES_H
#define SURFACE_APP_FILES_H

#include <stdio.h>

FILE *surface_app_fopen(const char *path, const char *mode);
FILE *surface_app_fdopen(int fd, const char *mode);
int surface_app_fclose(FILE *stream);
/** Close the current worker's streams, then its remaining descriptors and directories. */
void surface_app_retire_files(void);
int surface_desktop_owns_fd(int fd);
void surface_desktop_retire_handles(void);

#endif
