/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * tiku_app_http.h - Application HTTP client
 *
 * Declares asynchronous HTTP and HTTPS requests and the streaming interface
 * for reading response data.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef TIKU_APP_HTTP_H
#define TIKU_APP_HTTP_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include <stddef.h>
#include <stdint.h>

/*---------------------------------------------------------------------------*/
/* TYPES                                                                     */
/*---------------------------------------------------------------------------*/

typedef enum {
    TIKU_APP_HTTP_IDLE = 0,
    TIKU_APP_HTTP_DNS,
    TIKU_APP_HTTP_CONNECT,
    TIKU_APP_HTTP_TLS,
    TIKU_APP_HTTP_READING,
    TIKU_APP_HTTP_DONE,
    TIKU_APP_HTTP_ERROR
} tiku_app_http_state_t;

typedef struct {
    uint32_t              req_id;        /**< Handle returned by start */
    tiku_app_http_state_t state;
    uint16_t              status_code;
    uint8_t               is_tls;
    uint8_t               truncated;
    uint32_t              body_len;
    uint32_t              avail_bytes;   /**< Body bytes ready to read */
    char                  final_url[256];
    char                  content_type[64];
    char                  error[64];
} tiku_app_http_status_t;

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/** Start a buffered HTTP/HTTPS GET whose body is read via tiku_app_http_read().
 *  Returns a non-zero request ID, or 0 if the URL is invalid. */
uint32_t tiku_app_http_start(const char *url);

/**
 * @brief Start a streaming HTTP or HTTPS GET.
 * @note Drain the body with tiku_app_http_read() until the request reaches
 *       TIKU_APP_HTTP_DONE and avail_bytes is zero.
 * @return A nonzero request ID or zero for an invalid URL.
 */
uint32_t tiku_app_http_start_stream(const char *url);

/** Copy up to @p cap unread body bytes for @p req_id into @p buf.
 *  Returns the number of bytes copied. */
size_t tiku_app_http_read(uint32_t req_id, void *buf, size_t cap);

/** Snapshot transfer status for @p req_id into @p out. */
void tiku_app_http_poll(uint32_t req_id, tiku_app_http_status_t *out);

/** Cancel an active or pending request @p req_id. */
void tiku_app_http_cancel(uint32_t req_id);

#endif /* TIKU_APP_HTTP_H */
