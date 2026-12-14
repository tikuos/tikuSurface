/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * app_session.h - installed application peers of the local window listener.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef SURFACE_APP_SESSION_H
#define SURFACE_APP_SESSION_H
#include "tiku_remote.h"

void surface_app_sessions_bind(tiku_remote_listener_t *listener);
int surface_app_sessions_poll(void);
#endif
