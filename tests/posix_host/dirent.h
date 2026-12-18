/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * dirent.h - Directory stream fixture
 *
 * Defines the complete newlib DIR type that desktop/posix.c embeds in its
 * directory stream when built for the host.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_HOST_DIRENT_H
#define SURFACE_HOST_DIRENT_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include <sys/types.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS AND MACROS                                                      */
/*---------------------------------------------------------------------------*/

#define DT_UNKNOWN 0
#define DT_DIR 4
#define DT_REG 8
/** @brief newlib's stream header; the layer leaves it zero. */
typedef struct { int dd_fd; } DIR;
/** @brief One directory entry as readdir() returns it. */
struct dirent { ino_t d_ino; unsigned char d_type; char d_name[256]; };
DIR *opendir(const char *path);
struct dirent *readdir(DIR *dp);
void rewinddir(DIR *dp);
int closedir(DIR *dp);
#endif
