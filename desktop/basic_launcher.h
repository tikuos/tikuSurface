/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * basic_launcher.h - BASIC launcher descriptor
 *
 * Declares the application entry for browsing and running stored BASIC
 * programs.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_BASIC_LAUNCHER_H_
#define SURFACE_BASIC_LAUNCHER_H_

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "tiku_window.h"
#include <stddef.h>

/** @brief Open or raise the Basic Launcher window in @p workspace. */
tiku_window_t *surface_basic_launcher_open(tiku_workspace_t *workspace,
                                           tiku_rect_t area, int *dirty,
                                           const char *path);

/** @brief Load @p source (@p length bytes) into TikuOS BASIC's program store. */
int surface_basic_load_program(const char *source, size_t length,
                               char *note, size_t cap);

#endif /* SURFACE_BASIC_LAUNCHER_H_ */
