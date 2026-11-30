/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * task_manager.h - the native desktop's process monitor.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef SURFACE_TASK_MANAGER_H
#define SURFACE_TASK_MANAGER_H
#include "tiku_window.h"

tiku_window_t *surface_task_manager_open(tiku_workspace_t *workspace, tiku_rect_t area,
                                         int *dirty, const char *path);
void surface_task_manager_tick(int64_t now);
#endif
