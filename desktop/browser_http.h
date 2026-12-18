/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * browser_http.h - HTTP parser and fetch interface
 *
 * Defines URL components, streaming parser state and the asynchronous
 * operations available to web clients.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_BROWSER_HTTP_H_
#define SURFACE_BROWSER_HTTP_H_

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include <stddef.h>
#include <stdint.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS AND MACROS                                                      */
/*---------------------------------------------------------------------------*/

#define SURFACE_BROWSER_URL_MAX      320u
#define SURFACE_BROWSER_HOST_MAX     64u
#define SURFACE_BROWSER_PATH_MAX     256u
#define SURFACE_BROWSER_FRAG_MAX     64u
#define SURFACE_BROWSER_CTYPE_MAX    48u
#define SURFACE_BROWSER_ERR_MAX      80u
#define SURFACE_BROWSER_BODY_MAX     65536u
#define SURFACE_BROWSER_MAX_HOPS     4u

/*---------------------------------------------------------------------------*/
/* TYPES                                                                     */
/*---------------------------------------------------------------------------*/

typedef enum {
    SURFACE_BROWSER_SCHEME_NONE = 0,
    SURFACE_BROWSER_SCHEME_HTTP,
    SURFACE_BROWSER_SCHEME_HTTPS,
    SURFACE_BROWSER_SCHEME_ABOUT
} surface_browser_scheme_t;

typedef struct {
    surface_browser_scheme_t scheme;
    uint16_t                 port;
    char                     host[SURFACE_BROWSER_HOST_MAX];
    char                     path[SURFACE_BROWSER_PATH_MAX];
    char                     fragment[SURFACE_BROWSER_FRAG_MAX];
} surface_browser_url_t;

typedef enum {
    SURFACE_BROWSER_HTTP_STATUS = 0,
    SURFACE_BROWSER_HTTP_HEADERS,
    SURFACE_BROWSER_HTTP_BODY_RAW,
    SURFACE_BROWSER_HTTP_CHUNK_SIZE,
    SURFACE_BROWSER_HTTP_CHUNK_DATA,
    SURFACE_BROWSER_HTTP_CHUNK_CRLF,
    SURFACE_BROWSER_HTTP_DONE,
    SURFACE_BROWSER_HTTP_ERROR
} surface_browser_http_state_t;

/** @brief Incremental zero-heap HTTP/1.x response parser (status, headers, chunked). */
typedef struct {
    surface_browser_http_state_t state;
    uint16_t status_code;
    uint8_t  chunked;
    uint8_t  gzip;
    uint8_t  truncated;
    uint8_t  has_clen;
    uint32_t content_length;
    uint32_t chunk_rem;
    char     location[SURFACE_BROWSER_URL_MAX];
    char     content_type[SURFACE_BROWSER_CTYPE_MAX];
    char     line_buf[SURFACE_BROWSER_URL_MAX + 32u];
    uint16_t line_len;
    uint8_t *body;
    uint32_t body_cap;
    uint32_t body_len;
    int    (*body_sink)(void *ctx, const uint8_t *data, size_t len);
    void    *body_sink_ctx;
} surface_browser_http_t;

typedef enum {
    SURFACE_BROWSER_FETCH_IDLE = 0,
    SURFACE_BROWSER_FETCH_DNS,
    SURFACE_BROWSER_FETCH_CONNECT,
    SURFACE_BROWSER_FETCH_TLS,
    SURFACE_BROWSER_FETCH_READING,
    SURFACE_BROWSER_FETCH_DONE,
    SURFACE_BROWSER_FETCH_ERROR
} surface_browser_fetch_state_t;

typedef struct {
    uint32_t                      req_id;
    surface_browser_fetch_state_t state;
    uint16_t                      status_code;
    uint8_t                       truncated;
    uint8_t                       is_tls;
    uint32_t                      body_len;
    const char                   *body;
    char                          final_url[SURFACE_BROWSER_URL_MAX];
    char                          content_type[SURFACE_BROWSER_CTYPE_MAX];
    char                          error[SURFACE_BROWSER_ERR_MAX];
} surface_browser_fetch_status_t;

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/** @brief Parse @p input into @p out; bare hostnames default to https://. */
int surface_browser_url_parse(const char *input, surface_browser_url_t *out);

/** @brief Format normalized URL @p u into @p out (including fragment if set). */
int surface_browser_url_format(const surface_browser_url_t *u,
                               char *out, size_t cap);

/** @brief Resolve link/redirect @p href against @p base into @p out. */
int surface_browser_url_resolve(const surface_browser_url_t *base,
                                const char *href,
                                surface_browser_url_t *out);

/** @brief Parse an IPv4 dotted-quad literal; return 1 if valid, else 0. */
int surface_browser_parse_ipv4(const char *host, uint8_t ip_out[4]);

/** @brief Initialize streaming HTTP response parser with caller buffer @p buf. */
void surface_browser_http_init(surface_browser_http_t *p,
                               uint8_t *buf, uint32_t cap);

/** @brief Direct decoded body chunks to @p sink instead of the fixed buffer. */
void surface_browser_http_set_sink(surface_browser_http_t *p,
                                   int (*sink)(void *ctx, const uint8_t *data,
                                               size_t len),
                                   void *ctx);

/** @brief Feed @p len raw HTTP bytes; return 1 to continue, 0 when done/full. */
int surface_browser_http_feed(surface_browser_http_t *p,
                              const uint8_t *data, size_t len);

/** @brief Return 1 if @p code is a 3xx redirect status. */
int surface_browser_http_is_redirect(uint16_t code);

/** @brief Escape plain text into a minimal HTML <pre> document in @p out. */
size_t surface_browser_wrap_text(const char *title, const char *text,
                                 size_t text_len, char *out, size_t cap);

/** @brief Optional host test / platform transport hooks. */
typedef struct {
    uint32_t (*start)(void *ctx, const surface_browser_url_t *url);
    void     (*poll)(void *ctx, uint32_t req_id,
                     surface_browser_fetch_status_t *out);
    void     (*cancel)(void *ctx, uint32_t req_id);
} surface_browser_fetch_ops_t;

/** @brief Install a test or custom fetch backend (NULL restores default). */
void surface_browser_set_fetch_ops(const surface_browser_fetch_ops_t *ops,
                                   void *ctx);

/** @brief Start an async page fetch; returns non-zero request id or 0 on error. */
uint32_t surface_browser_fetch_start(const surface_browser_url_t *url);

/** @brief Poll status of request @p req_id into @p out. */
void surface_browser_fetch_poll(uint32_t req_id,
                                surface_browser_fetch_status_t *out);

/** @brief Cancel an in-flight request @p req_id. */
void surface_browser_fetch_cancel(uint32_t req_id);

/* Platform hook implemented by platform/tikuos/sync_service.c when linked. */
uint32_t surface_sync_browser_start(const surface_browser_url_t *url)
    __attribute__((weak));
void surface_sync_browser_poll(uint32_t req_id,
                               surface_browser_fetch_status_t *out)
    __attribute__((weak));
void surface_sync_browser_cancel(uint32_t req_id)
    __attribute__((weak));

#endif /* SURFACE_BROWSER_HTTP_H_ */
