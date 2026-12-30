/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * pdf.c - TikuPDF
 *
 * Runs Stomme's PDF reader in the desktop's workspace, with the faces that
 * stand in for fonts a document does not carry.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "pdf.h"
#include "surface_pdf_faces.h"
#include "tiku_pdf.h"
#include "tiku_pdfview.h"
#include "tiku_trk_builtin.h"

/*---------------------------------------------------------------------------*/
/* CONFIGURATION                                                             */
/*---------------------------------------------------------------------------*/

/** @brief The longest document held in memory; of a longer one the reader
 *  holds the part it reads. */
#ifndef SURFACE_PDF_HOLD
#define SURFACE_PDF_HOLD (256L * 1024L)
#endif

/** @brief What the window leaves of the area each way once it is unzoomed. */
#define MARGIN 40

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

/* The viewer, made at the first open and kept while its window closes and
 * opens again; and where it was opened last, for a file chosen since. */
static tiku_pdfview_t *viewer;
static tiku_workspace_t *last_workspace;
static tiku_rect_t last_area;
static int *last_dirty;
static int choosing_key;        /* the file panel is up for a key, not a PDF */

/*---------------------------------------------------------------------------*/
/* PRIVATE FUNCTIONS                                                         */
/*---------------------------------------------------------------------------*/

/** @brief The file panel's choice: a document, or the key of a sealed one. */
static void picked(void *ctx, const char *path)
{
    (void)ctx;
    if (path == NULL || last_workspace == NULL) return;
    if (choosing_key) (void)tiku_pdfview_key(viewer, path);
    else (void)surface_pdf_open(last_workspace, last_area, last_dirty, path);
}

/** @brief Ask the desktop's file panel for a document, or with @p key for
 *  the key file of the one waiting. */
static void choose(void *ctx, int key)
{
    choosing_key = key;
    tiku_trk_builtin_pick_file(NULL, picked, ctx);
}

/*---------------------------------------------------------------------------*/
/* PUBLIC FUNCTIONS                                                          */
/*---------------------------------------------------------------------------*/

tiku_window_t *surface_pdf_open(tiku_workspace_t *workspace, tiku_rect_t area, int *dirty,
                                const char *path)
{
    tiku_window_t *w;

    last_workspace = workspace;
    last_area = area;
    last_dirty = dirty;
    if (viewer == NULL) {
        tiku_pdf_hold_max(SURFACE_PDF_HOLD);
        tiku_pdf_faces(surface_pdf_faces);
        viewer = tiku_pdfview_new(workspace, dirty, choose, NULL);
        if (viewer == NULL) return NULL;
        tiku_pdfview_touch(viewer, SURFACE_TOUCH_MODE);
    }
    w = tiku_pdfview_handle(viewer);
    tiku_pdfview_open(viewer);
    if (w == NULL && (w = tiku_pdfview_handle(viewer)) != NULL) {
        w->saved_zoom = tiku_inset(area, MARGIN);
        w->frame = tiku_inset(area, 2);
        w->zoom_valid = 1;
    }
    if (w != NULL && path != NULL && path[0] != '\0') (void)tiku_pdfview_file(viewer, path);
    return w;
}

tiku_window_t *surface_pdf_window(void)
{
    return viewer != NULL ? tiku_pdfview_handle(viewer) : NULL;
}
