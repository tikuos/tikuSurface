/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * reent.h - Newlib reentrancy fixture
 *
 * Supplies the reentrancy declarations required by desktop/posix.c in the host
 * tests.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_HOST_REENT_H
#define SURFACE_HOST_REENT_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include <sys/types.h>
/** @brief The layer reads only the error field of a reentrancy structure. */
struct _reent { int _errno; };
/** @brief newlib's signed size, which the layer's system calls return. */
typedef ssize_t _ssize_t;
#endif
