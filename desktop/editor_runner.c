/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * editor_runner.c - the desktop Editor's owned TikuOS BASIC job.
 * SPDX-License-Identifier: Apache-2.0
 */
#if defined(TIKU_BOARD_ESP32_P4X_FUNCTION_EV_BOARD) || SURFACE_APP_JOBS
#include "tiku_editor_private.h"
#if SURFACE_APP_JOBS
#include <tiku_app_basic.h>
_Static_assert(sizeof(((edit_state_t *)0)->child) >= sizeof(tiku_app_basic_job_t),
               "Editor must hold a BASIC job token");
#else
#include "editor_basic.h"
#endif

int tiku_editor_runner_start(edit_state_t *st, const char *file)
{
    FILE *f = fopen(file, "rb");
    char *source = f ? malloc(8193) : NULL;
    size_t n = source ? fread(source, 1, 8193, f) : 0;
    int ok = n && n <= 8192 && !ferror(f) && !memchr(source, 0, n);
    if (f) fclose(f);
    if (!ok) {
        free(source);
        snprintf(st->note, sizeof st->note, "Run requires 1 to 8192 bytes of BASIC text.");
        return 0;
    }
    source[n] = 0;
#if SURFACE_APP_JOBS
    st->child = tiku_app_basic_v1()->submit(source, st->note, sizeof st->note);
    int started = st->child > 0;
#else
    int started = surface_editor_basic_start(st, source, st->note, sizeof st->note);
#endif
    free(source);
    return started;
}

ssize_t tiku_editor_runner_read(edit_state_t *st, char *out, size_t cap)
{
#if SURFACE_APP_JOBS
    int32_t n = tiku_app_basic_v1()->read(st->child, out, cap);
    return n == TIKU_APP_BASIC_BAD_READ ? 0 : n;
#else
    return surface_editor_basic_read(st, out, cap);
#endif
}

int tiku_editor_runner_result(edit_state_t *st)
{
#if SURFACE_APP_JOBS
    int32_t state = tiku_app_basic_v1()->status(st->child);
    if (state == TIKU_APP_BASIC_RUNNING) return 0;
    tiku_editor_runner_close(st);
    return state == TIKU_APP_BASIC_DONE ? 1 : -1;
#else
    return surface_editor_basic_result(st);
#endif
}

void tiku_editor_runner_close(edit_state_t *st)
{
#if SURFACE_APP_JOBS
    if (st->child > 0) tiku_app_basic_v1()->close(st->child);
    st->child = 0;
#else
    surface_editor_basic_close(st);
#endif
}
#endif
