/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * app_files.c - Application file cleanup
 *
 * Closes newlib streams while the scheduled application still owns the
 * underlying files.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "app_files.h"
#include "../platform/tikuos/app_worker.h"
#include <stdlib.h>
#include <errno.h>

#undef fopen
#undef fdopen
#undef fclose

/*---------------------------------------------------------------------------*/
/* PRIVATE TYPES                                                             */
/*---------------------------------------------------------------------------*/

typedef struct stream_ref {
    FILE *stream;
    struct stream_ref *next;
} stream_ref_t;

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

/* Each list is accessed on its application worker. The slot survives cleanup. */
static stream_ref_t *streams[SURFACE_APP_WORKERS];

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

static FILE *open_stream(int fd, const char *path, const char *mode, int use_fd)
{
    unsigned id = surface_app_worker_id();
    stream_ref_t *ref = NULL;
    if (id) {
        if (use_fd && !surface_desktop_owns_fd(fd)) return NULL;
        ref = surface_app_malloc(sizeof *ref);
        if (!ref) return NULL;
    }
    FILE *stream = use_fd ? fdopen(fd, mode) : fopen(path, mode);
    if (ref) {
        if (stream) {
            ref->stream = stream;
            ref->next = streams[id-1];
            streams[id-1] = ref;
        } else {
            int saved = errno;
            free(ref);
            errno = saved;
        }
    }
    return stream;
}

FILE *surface_app_fopen(const char *path, const char *mode)
{
    return open_stream(-1, path, mode, 0);
}

FILE *surface_app_fdopen(int fd, const char *mode)
{
    return open_stream(fd, NULL, mode, 1);
}

int surface_app_fclose(FILE *stream)
{
    unsigned id = surface_app_worker_id();
    if (id) {
        stream_ref_t **link = &streams[id-1];
        while (*link && (*link)->stream != stream) link = &(*link)->next;
        if (!*link) {
            errno = EBADF;
            return EOF;
        }
        stream_ref_t *ref = *link;
        *link = ref->next;
        free(ref);
    }
    return fclose(stream);
}

void surface_app_retire_files(void)
{
    unsigned id = surface_app_worker_id();
    if (!id) return;
    while (streams[id-1]) (void)surface_app_fclose(streams[id-1]->stream);
    surface_desktop_retire_handles();
}
