/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * app_session.h - Desktop peers for installed applications
 *
 * Connects each application worker to the local window listener for the
 * lifetime of its session.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_APP_SESSION_H
#define SURFACE_APP_SESSION_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "tiku_remote.h"

void surface_app_sessions_bind(tiku_remote_listener_t *listener);
int surface_app_sessions_poll(void);
#endif
