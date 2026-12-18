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
 *  @return nonzero if at least one widget is open to arrange. */
int surface_widget_session_snap(const tiku_trk_builtin_shell_snapshot_t *shell);

/** @brief Queue a best-placement snap on the next desktop turn. */
void surface_widget_session_request_snap(void);

/** @brief Nonzero when automatic widget snapping is enabled. */
int surface_widget_session_auto_snap(void);

/** @brief Enable or disable automatic widget snapping and persist the setting. */
void surface_widget_session_set_auto_snap(int enabled);

/** @brief Reset in-memory widget session tracking state. */
void surface_widget_session_reset(void);

/** @brief Shell hook invoked by Deskbar and Widget Mode Snap buttons. */
int tiku_trk_builtin_arrange_widgets(void);

#ifdef __cplusplus
}
#endif

#endif /* SURFACE_WIDGET_SESSION_H_ */
