/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * widget_session.h - Widget session interface
 *
 * Tracks open widgets and the window positions saved between desktop sessions.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_WIDGET_SESSION_H_
#define SURFACE_WIDGET_SESSION_H_

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "tiku_trk_builtin.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Step widget session restore and debounced layout persistence. */
void surface_widget_session_sync(const tiku_trk_builtin_shell_snapshot_t *shell);

/** @brief Step widget session logic using an explicit monotonic timestamp. */
void surface_widget_session_sync_at(const tiku_trk_builtin_shell_snapshot_t *shell,
                                    int64_t now_us);

/** @brief Snap all open widgets into optimal non-overlapping placement now.
 *         Laid out for Widgets mode, a widget keeps its screen while it fits
 *         there; the layout is for the Desktop when that is up and shows
 *         widgets.
 *  @return nonzero if at least one widget is open to arrange. */
int surface_widget_session_snap(const tiku_trk_builtin_shell_snapshot_t *shell);

/** @brief Queue a best-placement snap on the next desktop turn. */
void surface_widget_session_request_snap(void);

/** @brief Nonzero when automatic layout of the widget group is enabled. */
int surface_widget_session_auto_snap(void);

/** @brief Save the automatic layout preference and arrange the group when enabled. */
void surface_widget_session_set_auto_snap(int enabled);

/** @brief Read the alignment preference used by the shell during a drag. */
int tiku_trk_builtin_widget_snap_on_release(void);

/** @brief Save the alignment preference without moving any widgets. */
void surface_widget_session_set_snap_on_release(int enabled);

/** @brief Nonzero when the open widgets are arranged each time the desktop
 *         enters Widgets mode. */
int surface_widget_session_snap_on_enter(void);

/** @brief Save the preference for arranging on entering Widgets mode without
 *         moving any widgets. */
void surface_widget_session_set_snap_on_enter(int enabled);

/** @brief Nonzero when the Desktop shows the widgets behind the programs;
 *         off, it shows none and they are laid out for Widgets mode. */
int tiku_trk_builtin_widgets_on_desktop(void);

/** @brief Save whether the Desktop shows the widgets. */
void surface_widget_session_set_on_desktop(int enabled);

/** @brief Reset in-memory widget session tracking state. */
void surface_widget_session_reset(void);

/** @brief Shell hook invoked by Deskbar and Widget Mode Snap buttons. */
int tiku_trk_builtin_arrange_widgets(void);

#ifdef __cplusplus
}
#endif

#endif /* SURFACE_WIDGET_SESSION_H_ */
