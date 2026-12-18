/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * basic_job_consumer.c - BASIC job SDK consumer
 *
 * Exercises the installed application interface for submitting and collecting
 * BASIC jobs.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include <tiku_app_basic.h>
#include <string.h>

/** @brief Return zero after cancellation, stale-token checks and a completed run. */
int basic_consumer_check(void)
{
    const tiku_app_basic_service_t *api = tiku_app_basic_v1();
    char note[96], output[128] = {0};
    if (!api || api->bytes != sizeof *api) return 1;
    if (api->submit("invalid", note, sizeof note) || !*note) return 2;
    int a = api->submit("10 GOTO 10", note, sizeof note);
    if (a <= 0 || api->status(a) != TIKU_APP_BASIC_RUNNING) return 3;
    note[0] = 0;
    if (api->submit("10 END", note, sizeof note) || !*note) return 4;
    api->close(a);
    int b = api->submit("10 PRINT 6*7\n20 END", note, sizeof note);
    if (b <= 0 || a == b) return 5;
    api->close(a);
    if (api->status(a) != TIKU_APP_BASIC_INVALID ||
        api->read(a, output, 1) != TIKU_APP_BASIC_BAD_READ) return 6;
    unsigned used = 0;
    int eof = 0;
    for (unsigned turn = 0; turn < 50; ++turn) {
        int n = api->read(b, output + used, 1);
        if (n == TIKU_APP_BASIC_AGAIN) continue;
        if (n == 0) { eof = 1; break; }
        if (n != 1 || ++used == sizeof output - 1) return 7;
    }
    if (!eof || api->status(b) != TIKU_APP_BASIC_DONE || !strstr(output, "42")) return 8;
    if (api->status(b) != TIKU_APP_BASIC_DONE) return 9;
    api->close(b);
    return api->status(b) == TIKU_APP_BASIC_INVALID ? 0 : 10;
}
