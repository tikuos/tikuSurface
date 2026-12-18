/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * documents.h - P4X document names
 *
 * Maps desktop document names to entries in the flat file store on the board.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_DOCUMENTS_H
#define SURFACE_DOCUMENTS_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include <stddef.h>
typedef char surface_document_name_t[64];
#if defined(TIKU_BOARD_ESP32_P4X_FUNCTION_EV_BOARD)
int surface_os_documents_ready(void);
int surface_os_documents_list(surface_document_name_t *names, size_t capacity);
#else
static inline int surface_os_documents_ready(void) { return 0; }
static inline int surface_os_documents_list(surface_document_name_t *names, size_t capacity)
{ (void)names; (void)capacity; return 0; }
#endif
#endif
