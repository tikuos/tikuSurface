/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * notes.h - Sticky Notes desktop application descriptor.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef SURFACE_NOTES_H_
#define SURFACE_NOTES_H_

#include "tiku_app.h"

/** @brief Embedded Sticky Notes application descriptor for the desktop. */
extern const tiku_app_descriptor_t surface_notes_app;

/** @brief Copy live Sticky Notes open state and note count on the desktop thread. */
void surface_notes_status(int *open, int *count);

/** @brief Post a new Sticky Note with @p text on the active desktop instance. */
int surface_notes_post(const char *text);

/** @brief Save and close all open Sticky Notes windows on the desktop thread. */
void surface_notes_close_all(void);

#endif /* SURFACE_NOTES_H_ */
