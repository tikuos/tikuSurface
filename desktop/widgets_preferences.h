/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * widgets_preferences.h - Widget settings window
 *
 * Declares the Settings entry for choosing and configuring desktop widgets.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_WIDGETS_PREFERENCES_H_
#define SURFACE_WIDGETS_PREFERENCES_H_

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "tiku_app.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Embedded application descriptor for Settings -> Widgets. */
extern const tiku_app_descriptor_t surface_widgets_prefs_app;

#ifdef __cplusplus
}
#endif

#endif /* SURFACE_WIDGETS_PREFERENCES_H_ */
