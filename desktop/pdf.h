/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * pdf.h - TikuPDF descriptor
 *
 * Declares the desktop entry for the PDF reader.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_DESKTOP_PDF_H
#define SURFACE_DESKTOP_PDF_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "tiku_window.h"

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/** @brief Open TikuPDF in @p workspace, its window filling @p area when it
 *  opens anew, or bring it forward, and read @p path unless it is NULL.
 *  @return the window, or NULL. */
tiku_window_t *surface_pdf_open(tiku_workspace_t *workspace, tiku_rect_t area, int *dirty,
                                const char *path);

/** @brief TikuPDF's window, or NULL while it is closed. */
tiku_window_t *surface_pdf_window(void);

#endif
