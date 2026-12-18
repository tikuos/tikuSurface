/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * tiku_app_basic.h - Application BASIC jobs
 *
 * Defines the first version of the SDK interface for starting jobs and
 * collecting BASIC output.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef TIKU_APP_BASIC_H_
#define TIKU_APP_BASIC_H_

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include <stdint.h>

/*---------------------------------------------------------------------------*/
/* TYPES                                                                     */
/*---------------------------------------------------------------------------*/

/** A positive token for a submitted job, valid until close. */
typedef int32_t tiku_app_basic_job_t;
enum {
    TIKU_APP_BASIC_INVALID, TIKU_APP_BASIC_RUNNING, TIKU_APP_BASIC_DONE,
    TIKU_APP_BASIC_FAILED, TIKU_APP_BASIC_STOPPED
};
enum { TIKU_APP_BASIC_AGAIN = -1, TIKU_APP_BASIC_BAD_READ = -2 };

typedef struct {
    uint32_t bytes; /**< Size of this table. */
    /** Start up to 8192 bytes of NUL-terminated BASIC source, consumed before
     * return. Returns a job or zero. A nonempty diagnostic buffer receives a
     * NUL-terminated reason on refusal. A completed job is held until close. */
    tiku_app_basic_job_t (*submit)(const char *source, char *note, uint32_t cap);
    /** Copy at most cap bytes into out. Returns the count, zero at EOF,
     * AGAIN while waiting, or BAD_READ for a stale token or invalid buffer. */
    int32_t (*read)(tiku_app_basic_job_t job, char *out, uint32_t cap);
    /** Return the job state. A released token returns INVALID. */
    int32_t (*status)(tiku_app_basic_job_t job);
    /** Stop a running job and release its output. A stale token has no effect. */
    void (*close)(tiku_app_basic_job_t job);
} tiku_app_basic_service_t;

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/** Get the immutable BASIC job service on a target that exports version 1. */
const tiku_app_basic_service_t *tiku_app_basic_v1(void);
#endif
