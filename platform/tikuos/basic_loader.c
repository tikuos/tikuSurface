/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * basic_loader.c - BASIC program import
 *
 * Reads program text into the kernel BASIC store for execution by the
 * interpreter.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "basic_launcher.h"
#include <stdio.h>
#if defined(TIKU_SHELL_BASIC_ENABLE) && TIKU_SHELL_BASIC_ENABLE
#include <basic/tiku_basic.h>
#include <kernel/threads/tiku_thread.h>

/*---------------------------------------------------------------------------*/
/* PRIVATE TYPES                                                             */
/*---------------------------------------------------------------------------*/

struct basic_load_request {
    const char *source;
    size_t length;
    int rc;
};

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/** @brief Write @p arg into TikuOS BASIC's program store on the kernel thread. */
static int load_program(void *arg)
{
    struct basic_load_request *req = arg;

    if (tiku_basic_mode_active()) {
        req->rc = -2;
        return -1;
    }
    req->rc = tiku_basic_vfs_write(req->source, (unsigned int)req->length);
    return req->rc;
}

int surface_basic_load_program(const char *source, size_t length,
                               char *note, size_t cap)
{
    struct basic_load_request req = { source, length, -1 };

    if (!source || length == 0u) {
        if (note && cap) snprintf(note, cap, "Empty BASIC program.");
        return 0;
    }
    if (tiku_thread_call(load_program, &req) != 0) {
        if (note && cap) {
            snprintf(note, cap, req.rc == -2
                                    ? "BASIC is already running."
                                    : "Could not load BASIC program.");
        }
        return 0;
    }
    return 1;
}
#else
int surface_basic_load_program(const char *source, size_t length,
                               char *note, size_t cap)
{
    (void)source;
    (void)length;
    if (note && cap) snprintf(note, cap, "BASIC interpreter is not enabled.");
    return 0;
}
#endif
