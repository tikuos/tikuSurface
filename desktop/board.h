/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * board.h - Board namespace interface
 *
 * Exposes the kernel namespace and file store as a device in Tracker.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_BOARD_H
#define SURFACE_BOARD_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include <stddef.h>

/*---------------------------------------------------------------------------*/
/* TYPES                                                                     */
/*---------------------------------------------------------------------------*/

struct tiku_backend;

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/** @brief Write an editable local form row under the desktop's VFS authority. */
int surface_os_form_access(const char *path);
int surface_os_form_write(const char *path, const void *buf, size_t len);

/** @brief A backend over the kernel's VFS, and in @p name the board's name
 *  (/sys/device/name, else "board") for its mount.  NULL when the manifest
 *  cannot be read. */
struct tiku_backend *surface_board_open(char *name, size_t max);

/** @brief Print to stderr, one "board:" line each, whether a backend opens,
 *  reads /sys/uptime within the monotonic clock, lists /sys and the root
 *  with distinct identities, and refuses a write to /sys/uptime. */
void surface_board_selftest(void);

/** @brief Change records the desktop's board readers missed since the start,
 *  because the kernel's ring overwrote them first; any thread. */
unsigned long surface_board_lost(void);
#endif
