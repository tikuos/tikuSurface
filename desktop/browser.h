/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * browser.h - Browser interface
 *
 * Declares the browser application and the operations shared with the Web Page
 * widget.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_BROWSER_H_
#define SURFACE_BROWSER_H_

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "tiku_app.h"

extern const tiku_app_descriptor_t surface_browser_app;

/** @brief Queue or immediately open @p url in TikuBrowser. */
void surface_browser_open_url(const char *url);

/** @brief Nonzero while an open TikuBrowser window has a fetch in flight. */
int surface_browser_is_loading(void);

#endif /* SURFACE_BROWSER_H_ */
