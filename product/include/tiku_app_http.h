/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * tiku_app_http.h - asynchronous HTTP/HTTPS fetch and streaming service
 * for loadable applications and widgets.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef TIKU_APP_HTTP_H
#define TIKU_APP_HTTP_H

#include <stddef.h>
#include <stdint.h>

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
    uint32_t              req_id;
    tiku_app_http_state_t state;
    uint16_t              status_code;
    uint8_t               is_tls;
    uint8_t               truncated;
    uint32_t              body_len;
    uint32_t              avail_bytes;
    char                  final_url[256];
    char                  content_type[64];
    char                  error[64];
} tiku_app_http_status_t;

/** Start a buffered HTTP/HTTPS GET whose body is read via tiku_app_http_read().
 *  Returns a non-zero request ID, or 0 if the URL is invalid. */
uint32_t tiku_app_http_start(const char *url);

/** Start a streaming HTTP/HTTPS GET for arbitrarily large responses.
 *  Callers drain decrypted body chunks with tiku_app_http_read() until
 *  status.state == TIKU_APP_HTTP_DONE and status.avail_bytes == 0.
 *  Returns a non-zero request ID, or 0 if the URL is invalid. */
uint32_t tiku_app_http_start_stream(const char *url);

/** Copy up to @p cap unread body bytes for @p req_id into @p buf.
 *  Returns the number of bytes copied. */
size_t tiku_app_http_read(uint32_t req_id, void *buf, size_t cap);

/** Snapshot transfer status for @p req_id into @p out. */
void tiku_app_http_poll(uint32_t req_id, tiku_app_http_status_t *out);

/** Cancel an active or pending request @p req_id. */
void tiku_app_http_cancel(uint32_t req_id);

#endif /* TIKU_APP_HTTP_H */
