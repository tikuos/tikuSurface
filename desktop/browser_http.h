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
/** Bytes of the ring a response's body passes through; a power of two. */
#define SURFACE_BROWSER_BODY_MAX     65536u
/** Bytes of one page handed to its reader: of an HTML page, the bytes left
 *  by browser_filter.h; of another type, the bytes received. */
#define SURFACE_BROWSER_PAGE_MAX     262144u
/** Bytes of one response body read from the network before the page is
 *  cut, whatever the filter left of them. */
#define SURFACE_BROWSER_RAW_MAX      (2u * 1024u * 1024u)
/** Bytes at the start of a body that decide whether it is a feed. */
#define SURFACE_BROWSER_SNIFF_BYTES  512u
#define SURFACE_BROWSER_MAX_HOPS     4u
/** Address a search is sent to; the words follow, form-encoded. */
#define SURFACE_BROWSER_SEARCH_URL   "https://html.duckduckgo.com/html/?q="
/** Host and path of the search service's link to a result; the result's
 *  address is the value of its uddg parameter. */
#define SURFACE_BROWSER_SEARCH_LINK  "duckduckgo.com/l/?"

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

/**
 * @brief State of one fetch, as surface_browser_fetch_poll() reports it.
 *
 * While the state is READING, body is NULL and body_len counts the body
 * bytes received.  At DONE, body is the page (NUL-terminated, body_len
 * bytes, NULL when the response had no body), raw_len the body bytes
 * received for it and truncated whether the page was cut; body stays valid
 * until surface_browser_fetch_release(), a cancel of the request or the
 * next surface_browser_fetch_start().
 */
typedef struct {
    uint32_t                      req_id;
    surface_browser_fetch_state_t state;
    uint16_t                      status_code;
    uint8_t                       truncated;
    uint8_t                       is_tls;
    uint32_t                      body_len;
    uint32_t                      raw_len;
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

/**
 * @brief Whether address-bar input is words to search for, and the address
 *        of that search.
 *
 * Input is an address when it starts with http://, https:// or about:, or
 * when it has no blank and its host part has a dot or is localhost.
 * Anything else is searched for, as is input after a leading '?'.  The
 * words are form-encoded after SURFACE_BROWSER_SEARCH_URL and cut where
 * the address would pass SURFACE_BROWSER_PATH_MAX.
 *
 * @return 1 with the search address in @p out; 0 for an address, for
 *         empty input or when @p out is too small
 */
int surface_browser_search_url(const char *input, char *out, size_t cap);

/**
 * @brief The address a search result link leads to.
 *
 * @p href is a link to SURFACE_BROWSER_SEARCH_LINK, with or without a
 * scheme; the percent-decoded value of its uddg parameter is copied to
 * @p out when it is an http:// or https:// address that fits.
 *
 * @return 1 with the address in @p out, else 0
 */
int surface_browser_search_target(const char *href, char *out, size_t cap);

/** @brief Whether the first bytes of a body are an RSS, Atom or RDF feed. */
int surface_browser_looks_like_feed(const char *body, size_t body_len);

/**
 * @brief Transport of a fetch: the platform's, or a test's.
 *
 * poll() reports the state with body NULL and body_len the body bytes the
 * transport has received; the status code, content type and final address
 * are set once body_len is not 0 or the state is DONE.  read() hands over
 * the next body bytes of @p req_id, each byte once, and returns how many
 * it copied; after DONE it returns what is left, then 0.
 */
typedef struct {
    uint32_t (*start)(void *ctx, const surface_browser_url_t *url);
    void     (*poll)(void *ctx, uint32_t req_id,
                     surface_browser_fetch_status_t *out);
    void     (*cancel)(void *ctx, uint32_t req_id);
    size_t   (*read)(void *ctx, uint32_t req_id, uint8_t *buf, size_t cap);
} surface_browser_fetch_ops_t;

/** @brief Install a test or custom fetch backend (NULL restores default). */
void surface_browser_set_fetch_ops(const surface_browser_fetch_ops_t *ops,
                                   void *ctx);

/**
 * @brief Start an async page fetch; returns non-zero request id or 0 on error.
 *
 * One page is collected at a time: a start gives up the page of the
 * request before it.
 */
uint32_t surface_browser_fetch_start(const surface_browser_url_t *url);

/**
 * @brief Start a fetch whose body is kept byte for byte, such as a
 *        picture's, whatever its content type.
 *
 * The body is collected as a page is, to SURFACE_BROWSER_PAGE_MAX bytes,
 * with no reduction and its NUL bytes kept.
 */
uint32_t surface_browser_fetch_start_binary(const surface_browser_url_t *url);

/**
 * @brief Take the body bytes that have arrived for @p req_id and report
 *        its state into @p out.
 *
 * The body is collected in a buffer of SURFACE_BROWSER_PAGE_MAX bytes from
 * the caller's heap, allocated with the first body bytes.  An HTML body
 * (content type text/html, application/xhtml or none, and not a feed) is
 * reduced by browser_filter.h on the way in; a NUL byte becomes a space.
 * A page that fills the buffer, or a body past SURFACE_BROWSER_RAW_MAX,
 * ends the request: the state is then DONE with truncated set.
 */
void surface_browser_fetch_poll(uint32_t req_id,
                                surface_browser_fetch_status_t *out);

/** @brief Cancel an in-flight request @p req_id and give up its page. */
void surface_browser_fetch_cancel(uint32_t req_id);

/** @brief Give up the page of finished request @p req_id and its memory. */
void surface_browser_fetch_release(uint32_t req_id);

/** @brief Shorten the page of finished request @p req_id to @p len bytes
 *         and mark it truncated; a longer @p len changes nothing. */
void surface_browser_fetch_cut(uint32_t req_id, uint32_t len);

/**
 * @brief Take the body of finished request @p req_id from the fetch layer.
 *
 * @param len  set to the body's bytes
 * @return the body, which the caller frees with free(); NULL when the
 *         request is not finished, is not @p req_id or had no body
 */
uint8_t *surface_browser_fetch_take(uint32_t req_id, uint32_t *len);

/* Platform hook implemented by platform/tikuos/sync_service.c when linked. */
uint32_t surface_sync_browser_start(const surface_browser_url_t *url)
    __attribute__((weak));
void surface_sync_browser_poll(uint32_t req_id,
                               surface_browser_fetch_status_t *out)
    __attribute__((weak));
void surface_sync_browser_cancel(uint32_t req_id)
    __attribute__((weak));
size_t surface_sync_browser_read(uint32_t req_id, uint8_t *buf, size_t cap)
    __attribute__((weak));

#endif /* SURFACE_BROWSER_HTTP_H_ */
