/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * tikuos_libc.h - C library declarations for the desktop
 *
 * Supplies declarations missing from newlib before the desktop sources include
 * the system headers.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_TIKUOS_LIBC_H
#define SURFACE_TIKUOS_LIBC_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <time.h>
#if defined(TIKU_BOARD_EK_RA8P1)
#include <signal.h>
#ifndef PATH_MAX
#define PATH_MAX 1024
#endif
#endif
#if SURFACE_APP_PROCESSES
#include "app_files.h"
#define fopen surface_app_fopen
#define fdopen surface_app_fdopen
#define fclose surface_app_fclose
#endif

/*---------------------------------------------------------------------------*/
/* TYPES                                                                     */
/*---------------------------------------------------------------------------*/

struct stat;

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

int lstat(const char *path, struct stat *st);
char *strcasestr(const char *haystack, const char *needle);
int getloadavg(double loadavg[], int count);
char *realpath(const char *path, char *resolved);
int clock_gettime(clockid_t clock, struct timespec *now);
int nanosleep(const struct timespec *request, struct timespec *remain);
#endif
