/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * browser_http.c - HTTP response processing
 *
 * Resolves URLs, parses HTTP responses as bytes arrive and delivers fetch
 * results to the browser.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "browser_http.h"
#include "browser_filter.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* STATIC DATA                                                               */
/*---------------------------------------------------------------------------*/

static const surface_browser_fetch_ops_t *fetch_ops;
static void                              *fetch_ops_ctx;

/* How the body being collected is taken. */
enum { PAGE_UNDECIDED = 0, PAGE_HTML, PAGE_PLAIN, PAGE_BINARY };

/* The page being collected, or the last one finished and not released. */
static struct {
    uint32_t req_id;      /* its request, 0 when there is none */
    uint8_t *bytes;       /* SURFACE_BROWSER_PAGE_MAX + 1 heap bytes, or NULL */
    uint32_t len;         /* page bytes in it */
    uint32_t raw;         /* body bytes taken from the transport */
    uint8_t  mode;
    uint8_t  cut;         /* the page ended before the response did */
    uint8_t  done;        /* final holds the state reported from here on */
    uint8_t  no_memory;
    uint16_t sniff_len;
    uint8_t  sniff[SURFACE_BROWSER_SNIFF_BYTES];
    surface_browser_filter_t       filter;
    surface_browser_fetch_status_t final;
} page;

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

static int ci_eq_n(const char *a, const char *b, size_t n)
{
    for (size_t i = 0u; i < n; i++) {
        unsigned char ca = (unsigned char)a[i];
        unsigned char cb = (unsigned char)b[i];
        if (tolower(ca) != tolower(cb)) return 0;
        if (ca == '\0') return 1;
    }
    return 1;
}

static int ci_contains(const char *hay, const char *needle)
{
    size_t nl = strlen(needle);
    size_t hl = strlen(hay);
    if (nl == 0u || hl < nl) return 0;
    for (size_t i = 0u; i + nl <= hl; i++) {
        if (ci_eq_n(hay + i, needle, nl)) return 1;
    }
    return 0;
}

static void copy_bounded(char *dst, size_t cap, const char *src, size_t len)
{
    if (cap == 0u) return;
    if (len >= cap) len = cap - 1u;
    if (len > 0u) memcpy(dst, src, len);
    dst[len] = '\0';
}

/* Collapse "." and ".." path segments in-place (RFC 3986 section 5.2.4). */
static void normalize_path(char *path, size_t cap)
{
    char out[SURFACE_BROWSER_PATH_MAX];
    size_t o = 0u;
    const char *p = path;
    const char *q = strchr(path, '?');
    size_t plen = q ? (size_t)(q - path) : strlen(path);
    size_t i = 0u;

    if (plen == 0u || p[0] != '/') {
        out[o++] = '/';
    }
    while (i < plen) {
        while (i < plen && p[i] == '/') i++;
        size_t start = i;
        while (i < plen && p[i] != '/') i++;
        size_t seg = i - start;
        if (seg == 0u) break;
        if (seg == 1u && p[start] == '.') continue;
        if (seg == 2u && p[start] == '.' && p[start + 1u] == '.') {
            if (o > 1u && out[o - 1u] == '/') o--;
            while (o > 0u && out[o - 1u] != '/') o--;
            if (o == 0u) out[o++] = '/';
            continue;
        }
        if (o == 0u || out[o - 1u] != '/') {
            if (o + 1u < sizeof out) out[o++] = '/';
        }
        if (o + seg >= sizeof out) seg = (sizeof out - 1u) - o;
        memcpy(out + o, p + start, seg);
        o += seg;
    }
    if (o == 0u) out[o++] = '/';
    if (plen > 1u && p[plen - 1u] == '/' && out[o - 1u] != '/' &&
        o + 1u < sizeof out) {
        out[o++] = '/';
    }
    if (q != NULL) {
        size_t qlen = strlen(q);
        if (o + qlen >= sizeof out) qlen = (sizeof out - 1u) - o;
        memcpy(out + o, q, qlen);
        o += qlen;
    }
    out[o] = '\0';
    copy_bounded(path, cap, out, o);
}

int surface_browser_url_parse(const char *input, surface_browser_url_t *out)
{
    const char *p, *host_end, *colon, *frag;
    size_t host_len;

    if (input == NULL || out == NULL) return 0;
    memset(out, 0, sizeof *out);

    while (*input == ' ' || *input == '\t' || *input == '\r' || *input == '\n') {
        input++;
    }
    if (*input == '\0') return 0;

    if (ci_eq_n(input, "about:", 6u)) {
        out->scheme = SURFACE_BROWSER_SCHEME_ABOUT;
        p = input + 6;
        while (*p == ' ') p++;
        copy_bounded(out->path, sizeof out->path, p, strlen(p));
        while (out->path[0] != '\0') {
            size_t n = strlen(out->path);
            if (out->path[n - 1u] == ' ' || out->path[n - 1u] == '\r' ||
                out->path[n - 1u] == '\n') {
                out->path[n - 1u] = '\0';
            } else {
                break;
            }
        }
        if (out->path[0] == '\0') {
            copy_bounded(out->path, sizeof out->path, "home", 4u);
        }
        return 1;
    }

    if (ci_eq_n(input, "https://", 8u)) {
        out->scheme = SURFACE_BROWSER_SCHEME_HTTPS;
        out->port = 443u;
        p = input + 8;
    } else if (ci_eq_n(input, "http://", 7u)) {
        out->scheme = SURFACE_BROWSER_SCHEME_HTTP;
        out->port = 80u;
        p = input + 7;
    } else {
        /* Reject unknown schemes like mailto:, javascript:, ftp:. */
        const char *sc = strchr(input, ':');
        const char *sl = strchr(input, '/');
        if (sc != NULL && (sl == NULL || sc < sl)) {
            int digits_only = (sc[1] >= '0' && sc[1] <= '9');
            if (!digits_only) return 0;
        }
        out->scheme = SURFACE_BROWSER_SCHEME_HTTPS;
        out->port = 443u;
        p = input;
    }

    /* Strip trailing whitespace. */
    size_t rem = strlen(p);
    while (rem > 0u && (p[rem - 1u] == ' ' || p[rem - 1u] == '\t' ||
                        p[rem - 1u] == '\r' || p[rem - 1u] == '\n')) {
        rem--;
    }
    if (rem == 0u) return 0;

    /* Separate #fragment if present. */
    frag = memchr(p, '#', rem);
    if (frag != NULL) {
        size_t flen = (size_t)((p + rem) - (frag + 1));
        copy_bounded(out->fragment, sizeof out->fragment, frag + 1, flen);
        rem = (size_t)(frag - p);
    }

    /* Find host end ('/', '?', or end). */
    host_end = p + rem;
    for (const char *s = p; s < p + rem; s++) {
        if (*s == '/' || *s == '?') {
            host_end = s;
            break;
        }
    }
    host_len = (size_t)(host_end - p);
    if (host_len == 0u) return 0;

    /* Parse optional :port in authority. */
    colon = memchr(p, ':', host_len);
    if (colon != NULL) {
        uint32_t port = 0u;
        const char *dp = colon + 1;
        if (dp >= host_end) return 0;
        while (dp < host_end) {
            if (*dp < '0' || *dp > '9') return 0;
            port = port * 10u + (uint32_t)(*dp - '0');
            if (port > 65535u) return 0;
            dp++;
        }
        if (port == 0u) return 0;
        out->port = (uint16_t)port;
        host_len = (size_t)(colon - p);
    }
    if (host_len == 0u || host_len >= sizeof out->host) return 0;
    for (size_t i = 0u; i < host_len; i++) {
        unsigned char c = (unsigned char)p[i];
        if (c <= ' ' || c > 126u || c == '@') return 0;
        out->host[i] = (char)tolower(c);
    }
    out->host[host_len] = '\0';

    /* Path + query. */
    size_t path_rem = (size_t)((p + rem) - host_end);
    if (path_rem == 0u) {
        copy_bounded(out->path, sizeof out->path, "/", 1u);
    } else if (*host_end == '?') {
        out->path[0] = '/';
        copy_bounded(out->path + 1, sizeof out->path - 1u, host_end, path_rem);
    } else {
        copy_bounded(out->path, sizeof out->path, host_end, path_rem);
    }
    return 1;
}

int surface_browser_url_format(const surface_browser_url_t *u,
                               char *out, size_t cap)
{
    int n;
    const char *sch;
    uint16_t def_port;

    if (u == NULL || out == NULL || cap == 0u) return 0;
    if (u->scheme == SURFACE_BROWSER_SCHEME_ABOUT) {
        n = snprintf(out, cap, "about:%s", u->path[0] ? u->path : "home");
        return n > 0 && (size_t)n < cap;
    }
    if (u->scheme == SURFACE_BROWSER_SCHEME_HTTPS) {
        sch = "https";
        def_port = 443u;
    } else if (u->scheme == SURFACE_BROWSER_SCHEME_HTTP) {
        sch = "http";
        def_port = 80u;
    } else {
        return 0;
    }
    if (u->port != 0u && u->port != def_port) {
        n = snprintf(out, cap, "%s://%s:%u%s%s%s",
                     sch, u->host, (unsigned)u->port,
                     u->path[0] ? u->path : "/",
                     u->fragment[0] ? "#" : "", u->fragment);
    } else {
        n = snprintf(out, cap, "%s://%s%s%s%s",
                     sch, u->host,
                     u->path[0] ? u->path : "/",
                     u->fragment[0] ? "#" : "", u->fragment);
    }
    return n > 0 && (size_t)n < cap;
}

static int has_scheme_prefix(const char *s)
{
    if (!isalpha((unsigned char)s[0])) return 0;
    for (const char *p = s + 1; *p != '\0'; p++) {
        if (*p == ':') return 1;
        if (*p == '/' || *p == '?' || *p == '#') return 0;
        if (!isalnum((unsigned char)*p) && *p != '+' && *p != '-' && *p != '.') {
            return 0;
        }
    }
    return 0;
}

int surface_browser_url_resolve(const surface_browser_url_t *base,
                                const char *href,
                                surface_browser_url_t *out)
{
    if (href == NULL || out == NULL) return 0;
    while (*href == ' ' || *href == '\t') href++;
    if (*href == '\0') return 0;

    if (ci_eq_n(href, "http://", 7u) || ci_eq_n(href, "https://", 8u) ||
        ci_eq_n(href, "about:", 6u)) {
        return surface_browser_url_parse(href, out);
    }
    if (has_scheme_prefix(href)) {
        return 0;
    }
    if (base == NULL || base->scheme == SURFACE_BROWSER_SCHEME_NONE ||
        base->scheme == SURFACE_BROWSER_SCHEME_ABOUT) {
        return surface_browser_url_parse(href, out);
    }

    /* Protocol-relative: //host/path */
    if (href[0] == '/' && href[1] == '/') {
        char tmp[SURFACE_BROWSER_URL_MAX];
        const char *sch = (base->scheme == SURFACE_BROWSER_SCHEME_HTTP)
                              ? "http:" : "https:";
        snprintf(tmp, sizeof tmp, "%s%s", sch, href);
        return surface_browser_url_parse(tmp, out);
    }

    *out = *base;
    out->fragment[0] = '\0';

    /* Fragment-only: #section */
    if (href[0] == '#') {
        copy_bounded(out->fragment, sizeof out->fragment,
                     href + 1, strlen(href + 1));
        return 1;
    }

    /* Split optional #fragment on relative ref. */
    const char *frag = strchr(href, '#');
    size_t rlen = frag ? (size_t)(frag - href) : strlen(href);
    if (frag != NULL) {
        copy_bounded(out->fragment, sizeof out->fragment,
                     frag + 1, strlen(frag + 1));
    }

    if (href[0] == '?') {
        const char *bq = strchr(base->path, '?');
        size_t bplen = bq ? (size_t)(bq - base->path) : strlen(base->path);
        char joined[SURFACE_BROWSER_PATH_MAX];
        if (bplen == 0u) {
            joined[0] = '/';
            bplen = 1u;
        } else {
            if (bplen >= sizeof joined - 1u) bplen = sizeof joined - 1u;
            memcpy(joined, base->path, bplen);
        }
        copy_bounded(joined + bplen, sizeof joined - bplen, href, rlen);
        copy_bounded(out->path, sizeof out->path, joined, strlen(joined));
        return 1;
    }

    if (href[0] == '/') {
        copy_bounded(out->path, sizeof out->path, href, rlen);
        normalize_path(out->path, sizeof out->path);
        return 1;
    }

    /* Path-relative: join with directory prefix of base->path. */
    {
        const char *bq = strchr(base->path, '?');
        size_t bplen = bq ? (size_t)(bq - base->path) : strlen(base->path);
        size_t dir_len = 0u;
        char joined[SURFACE_BROWSER_PATH_MAX];

        for (size_t i = 0u; i < bplen; i++) {
            if (base->path[i] == '/') dir_len = i + 1u;
        }
        if (dir_len == 0u) {
            joined[0] = '/';
            dir_len = 1u;
        } else {
            if (dir_len >= sizeof joined - 1u) dir_len = sizeof joined - 1u;
            memcpy(joined, base->path, dir_len);
        }
        copy_bounded(joined + dir_len, sizeof joined - dir_len, href, rlen);
        copy_bounded(out->path, sizeof out->path, joined, strlen(joined));
        normalize_path(out->path, sizeof out->path);
    }
    return 1;
}

int surface_browser_parse_ipv4(const char *host, uint8_t ip_out[4])
{
    unsigned vals[4];
    int part = 0;
    const char *p = host;

    if (host == NULL || *host == '\0') return 0;
    for (part = 0; part < 4; part++) {
        uint32_t v = 0u;
        int digits = 0;
        while (*p >= '0' && *p <= '9') {
            v = v * 10u + (uint32_t)(*p - '0');
            if (v > 255u) return 0;
            digits++;
            p++;
        }
        if (digits == 0) return 0;
        vals[part] = (unsigned)v;
        if (part < 3) {
            if (*p != '.') return 0;
            p++;
        }
    }
    if (*p != '\0') return 0;
    if (ip_out != NULL) {
        for (int i = 0; i < 4; i++) ip_out[i] = (uint8_t)vals[i];
    }
    return 1;
}

/*---------------------------------------------------------------------------*/
/* STREAMING HTTP/1.X RESPONSE PARSER                                        */
/*---------------------------------------------------------------------------*/

void surface_browser_http_init(surface_browser_http_t *p,
                               uint8_t *buf, uint32_t cap)
{
    if (p == NULL) return;
    memset(p, 0, sizeof *p);
    p->state = SURFACE_BROWSER_HTTP_STATUS;
    p->body = buf;
    p->body_cap = (cap > 1u) ? (cap - 1u) : 0u;
    if (p->body != NULL && cap > 0u) p->body[0] = '\0';
}

void surface_browser_http_set_sink(surface_browser_http_t *p,
                                   int (*sink)(void *ctx, const uint8_t *data,
                                               size_t len),
                                   void *ctx)
{
    if (p == NULL) return;
    p->body_sink = sink;
    p->body_sink_ctx = ctx;
}

static void parse_status_line(surface_browser_http_t *p)
{
    const char *sp = strchr(p->line_buf, ' ');
    if (sp == NULL || !ci_eq_n(p->line_buf, "HTTP/", 5u)) {
        p->state = SURFACE_BROWSER_HTTP_ERROR;
        return;
    }
    while (*sp == ' ') sp++;
    if (sp[0] >= '1' && sp[0] <= '9' &&
        sp[1] >= '0' && sp[1] <= '9' &&
        sp[2] >= '0' && sp[2] <= '9') {
        p->status_code = (uint16_t)((sp[0] - '0') * 100 +
                                    (sp[1] - '0') * 10 +
                                    (sp[2] - '0'));
        p->state = SURFACE_BROWSER_HTTP_HEADERS;
    } else {
        p->state = SURFACE_BROWSER_HTTP_ERROR;
    }
}

static void parse_header_line(surface_browser_http_t *p)
{
    const char *col;
    const char *val;
    size_t nlen;

    if (p->line_len == 0u) {
        /* End of HTTP headers. */
        if (surface_browser_http_is_redirect(p->status_code) || p->gzip ||
            (p->has_clen && p->content_length == 0u)) {
            p->state = SURFACE_BROWSER_HTTP_DONE;
        } else if (p->chunked) {
            p->state = SURFACE_BROWSER_HTTP_CHUNK_SIZE;
        } else {
            p->state = SURFACE_BROWSER_HTTP_BODY_RAW;
        }
        return;
    }
    col = strchr(p->line_buf, ':');
    if (col == NULL) return;
    nlen = (size_t)(col - p->line_buf);
    val = col + 1;
    while (*val == ' ' || *val == '\t') val++;

    if (nlen == 8u && ci_eq_n(p->line_buf, "location", 8u)) {
        copy_bounded(p->location, sizeof p->location, val, strlen(val));
    } else if (nlen == 12u && ci_eq_n(p->line_buf, "content-type", 12u)) {
        const char *semi = strchr(val, ';');
        size_t vlen = semi ? (size_t)(semi - val) : strlen(val);
        while (vlen > 0u && val[vlen - 1u] == ' ') vlen--;
        copy_bounded(p->content_type, sizeof p->content_type, val, vlen);
    } else if (nlen == 17u && ci_eq_n(p->line_buf, "transfer-encoding", 17u)) {
        if (ci_contains(val, "chunked")) p->chunked = 1u;
    } else if (nlen == 16u && ci_eq_n(p->line_buf, "content-encoding", 16u)) {
        if (ci_contains(val, "gzip") || ci_contains(val, "deflate") ||
            ci_contains(val, "br")) {
            p->gzip = 1u;
        }
    } else if (nlen == 14u && ci_eq_n(p->line_buf, "content-length", 14u)) {
        uint32_t cl = 0u;
        int ok = 0;
        while (*val >= '0' && *val <= '9') {
            if (cl <= 100000000u) cl = cl * 10u + (uint32_t)(*val - '0');
            ok = 1;
            val++;
        }
        if (ok) {
            p->has_clen = 1u;
            p->content_length = cl;
        }
    }
}

static void parse_chunk_size_line(surface_browser_http_t *p)
{
    const char *s = p->line_buf;
    uint32_t sz = 0u;
    int digits = 0;

    while (*s == ' ' || *s == '\t') s++;
    while (*s != '\0' && *s != ';') {
        int d = -1;
        if (*s >= '0' && *s <= '9') d = *s - '0';
        else if (*s >= 'a' && *s <= 'f') d = 10 + (*s - 'a');
        else if (*s >= 'A' && *s <= 'F') d = 10 + (*s - 'A');
        else break;
        sz = (sz << 4) | (uint32_t)d;
        digits++;
        s++;
    }
    if (digits == 0) {
        p->state = SURFACE_BROWSER_HTTP_ERROR;
        return;
    }
    if (sz == 0u) {
        p->state = SURFACE_BROWSER_HTTP_DONE;
        return;
    }
    p->chunk_rem = sz;
    p->state = SURFACE_BROWSER_HTTP_CHUNK_DATA;
}

static int append_body(surface_browser_http_t *p, const uint8_t *src, size_t n)
{
    if (p->body_sink != NULL) {
        p->body_len += (uint32_t)n;
        return p->body_sink(p->body_sink_ctx, src, n);
    }
    if (p->body == NULL || p->body_cap == 0u) {
        p->truncated = 1u;
        return 0;
    }
    if (p->body_len >= p->body_cap) {
        p->truncated = 1u;
        return 0;
    }
    uint32_t avail = p->body_cap - p->body_len;
    if (n > (size_t)avail) {
        memcpy(p->body + p->body_len, src, (size_t)avail);
        p->body_len += avail;
        p->body[p->body_len] = '\0';
        p->truncated = 1u;
        return 0;
    }
    memcpy(p->body + p->body_len, src, n);
    p->body_len += (uint32_t)n;
    p->body[p->body_len] = '\0';
    return 1;
}

int surface_browser_http_feed(surface_browser_http_t *p,
                              const uint8_t *data, size_t len)
{
    size_t i = 0u;

    if (p == NULL || data == NULL) return 0;
    while (i < len) {
        if (p->state == SURFACE_BROWSER_HTTP_DONE ||
            p->state == SURFACE_BROWSER_HTTP_ERROR) {
            return 0;
        }
        if (p->state == SURFACE_BROWSER_HTTP_BODY_RAW) {
            size_t take = len - i;
            if (p->has_clen) {
                if (p->body_len >= p->content_length) {
                    p->state = SURFACE_BROWSER_HTTP_DONE;
                    return 0;
                }
                uint32_t left = p->content_length - p->body_len;
                if (take > (size_t)left) take = (size_t)left;
            }
            if (!append_body(p, data + i, take)) {
                p->state = SURFACE_BROWSER_HTTP_DONE;
                return 0;
            }
            i += take;
            if (p->has_clen && p->body_len >= p->content_length) {
                p->state = SURFACE_BROWSER_HTTP_DONE;
                return 0;
            }
            continue;
        }
        if (p->state == SURFACE_BROWSER_HTTP_CHUNK_DATA) {
            size_t take = len - i;
            if (take > (size_t)p->chunk_rem) take = (size_t)p->chunk_rem;
            if (!append_body(p, data + i, take)) {
                p->state = SURFACE_BROWSER_HTTP_DONE;
                return 0;
            }
            p->chunk_rem -= (uint32_t)take;
            i += take;
            if (p->chunk_rem == 0u) {
                p->state = SURFACE_BROWSER_HTTP_CHUNK_CRLF;
            }
            continue;
        }
        if (p->state == SURFACE_BROWSER_HTTP_CHUNK_CRLF) {
            uint8_t c = data[i++];
            if (c == '\n') {
                p->line_len = 0u;
                p->state = SURFACE_BROWSER_HTTP_CHUNK_SIZE;
            }
            continue;
        }
        /* Line-oriented states: STATUS, HEADERS, CHUNK_SIZE. */
        {
            uint8_t c = data[i++];
            if (c == '\r') continue;
            if (c == '\n') {
                p->line_buf[p->line_len] = '\0';
                if (p->state == SURFACE_BROWSER_HTTP_STATUS) {
                    parse_status_line(p);
                } else if (p->state == SURFACE_BROWSER_HTTP_HEADERS) {
                    parse_header_line(p);
                } else if (p->state == SURFACE_BROWSER_HTTP_CHUNK_SIZE) {
                    parse_chunk_size_line(p);
                }
                p->line_len = 0u;
                continue;
            }
            if ((size_t)p->line_len + 1u < sizeof p->line_buf) {
                p->line_buf[p->line_len++] = (char)c;
            }
        }
    }
    return (p->state != SURFACE_BROWSER_HTTP_DONE &&
            p->state != SURFACE_BROWSER_HTTP_ERROR) ? 1 : 0;
}

int surface_browser_http_is_redirect(uint16_t code)
{
    return code == 301u || code == 302u || code == 303u ||
           code == 307u || code == 308u;
}

static size_t append_escaped(char *out, size_t pos, size_t cap,
                             const char *src, size_t len)
{
    for (size_t i = 0u; i < len && pos + 8u < cap; i++) {
        char c = src[i];
        if (c == '&') {
            memcpy(out + pos, "&amp;", 5u);
            pos += 5u;
        } else if (c == '<') {
            memcpy(out + pos, "&lt;", 4u);
            pos += 4u;
        } else if (c == '>') {
            memcpy(out + pos, "&gt;", 4u);
            pos += 4u;
        } else {
            out[pos++] = c;
        }
    }
    return pos;
}

size_t surface_browser_wrap_text(const char *title, const char *text,
                                 size_t text_len, char *out, size_t cap)
{
    const char *hdr = (title && title[0]) ? title : "Text Document";
    size_t pos = 0u;

    if (out == NULL || cap < 32u) return 0u;
    memcpy(out, "<h3>", 4u);
    pos = 4u;
    pos = append_escaped(out, pos, cap - 16u, hdr, strlen(hdr));
    if (pos + 10u >= cap) {
        out[0] = '\0';
        return 0u;
    }
    memcpy(out + pos, "</h3><pre>", 10u);
    pos += 10u;
    pos = append_escaped(out, pos, cap - 7u, text, text_len);
    if (pos + 7u < cap) {
        memcpy(out + pos, "</pre>", 6u);
        pos += 6u;
    }
    out[pos] = '\0';
    return pos;
}

/*---------------------------------------------------------------------------*/
/* SEARCH                                                                    */
/*---------------------------------------------------------------------------*/

static int is_blank(char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

int surface_browser_search_url(const char *input, char *out, size_t cap)
{
    static const char hex[] = "0123456789ABCDEF";
    const size_t base = sizeof SURFACE_BROWSER_SEARCH_URL - 1u;
    /* The path of the search address, from its third '/'. */
    const char *path = strchr(strstr(SURFACE_BROWSER_SEARCH_URL, "//") + 2, '/');
    size_t room = SURFACE_BROWSER_PATH_MAX - 1u - strlen(path);
    const char *end;
    size_t pos, used = 0u;
    int words = 0;

    if (input == NULL || out == NULL) return 0;
    while (is_blank(*input)) input++;
    end = input + strlen(input);
    while (end > input && is_blank(end[-1])) end--;
    if (end == input) return 0;

    if (*input == '?') {
        input++;
        while (input < end && is_blank(*input)) input++;
        if (input == end) return 0;
        words = 1;
    } else if (ci_eq_n(input, "http://", 7u) || ci_eq_n(input, "https://", 8u) ||
               ci_eq_n(input, "about:", 6u)) {
        return 0;
    } else {
        const char *host_end = input;
        int dot = 0;

        for (const char *p = input; p < end; p++) {
            if (is_blank(*p)) words = 1;
        }
        while (host_end < end && *host_end != '/' && *host_end != '?' &&
               *host_end != '#' && *host_end != ':') {
            if (*host_end == '.') dot = 1;
            host_end++;
        }
        if (!words && !dot &&
            !((size_t)(host_end - input) == 9u && ci_eq_n(input, "localhost", 9u))) {
            words = 1;
        }
    }
    if (!words || cap < base + 4u) return 0;

    memcpy(out, SURFACE_BROWSER_SEARCH_URL, base);
    pos = base;
    for (const char *p = input; p < end; p++) {
        unsigned char c = (unsigned char)*p;
        int plain = isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~';
        size_t need = (plain || is_blank((char)c)) ? 1u : 3u;

        if (used + need > room || pos + need >= cap) break;
        if (plain) {
            out[pos++] = (char)c;
        } else if (is_blank((char)c)) {
            out[pos++] = '+';
        } else {
            out[pos++] = '%';
            out[pos++] = hex[c >> 4];
            out[pos++] = hex[c & 15u];
        }
        used += need;
    }
    out[pos] = '\0';
    return 1;
}

static int hex_value(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

int surface_browser_search_target(const char *href, char *out, size_t cap)
{
    const size_t link = sizeof SURFACE_BROWSER_SEARCH_LINK - 1u;
    const char *p = href;
    size_t pos = 0u;

    if (href == NULL || out == NULL || cap == 0u) return 0;
    if (ci_eq_n(p, "https:", 6u)) p += 6;
    else if (ci_eq_n(p, "http:", 5u)) p += 5;
    if (p[0] != '/' || p[1] != '/') return 0;
    p += 2;
    if (strlen(p) < link || !ci_eq_n(p, SURFACE_BROWSER_SEARCH_LINK, link)) return 0;
    p += link;

    /* The parameters follow; find uddg at the start of one. */
    while (*p != '\0' && *p != '#') {
        if (strncmp(p, "uddg=", 5u) == 0) break;
        while (*p != '\0' && *p != '&' && *p != '#') p++;
        if (*p == '&') p++;
    }
    if (strncmp(p, "uddg=", 5u) != 0) return 0;
    p += 5;
    while (*p != '\0' && *p != '&' && *p != '#') {
        char c = *p++;

        if (c == '%' && hex_value(p[0]) >= 0 && hex_value(p[1]) >= 0) {
            c = (char)(hex_value(p[0]) * 16 + hex_value(p[1]));
            p += 2;
        }
        /* A control byte is no part of an address. */
        if ((unsigned char)c < 0x20u || pos + 1u >= cap) return 0;
        out[pos++] = c;
    }
    out[pos] = '\0';
    return ci_eq_n(out, "http://", 7u) || ci_eq_n(out, "https://", 8u);
}

/*---------------------------------------------------------------------------*/
/* FETCH BRIDGE                                                              */
/*---------------------------------------------------------------------------*/

static int ci_has(const char *body, size_t len, const char *word)
{
    size_t w = strlen(word);

    for (size_t at = 0u; at + w <= len; at++) {
        size_t i = 0u;

        while (i < w && tolower((unsigned char)body[at + i]) == word[i]) i++;
        if (i == w) return 1;
    }
    return 0;
}

int surface_browser_looks_like_feed(const char *body, size_t body_len)
{
    size_t probe = body_len < SURFACE_BROWSER_SNIFF_BYTES
                       ? body_len : SURFACE_BROWSER_SNIFF_BYTES;

    if (body == NULL || body_len < 12u) return 0;
    return ci_has(body, probe, "<rss") || ci_has(body, probe, "<feed") ||
           ci_has(body, probe, "<rdf:rdf") || ci_has(body, probe, "<channel>");
}

static int type_is_html(const char *content_type)
{
    return content_type[0] == '\0' ||
           ci_eq_n(content_type, "text/html", 9u) ||
           ci_eq_n(content_type, "application/xhtml", 17u);
}

static void page_reset(void)
{
    free(page.bytes);
    memset(&page, 0, sizeof page);
}

/** @brief Append @p n body bytes to the page in the mode chosen for it. */
static void page_append(const uint8_t *bytes, size_t n)
{
    if (page.mode == PAGE_HTML) {
        (void)surface_browser_filter_feed(&page.filter, bytes, n, page.bytes,
                                          &page.len, SURFACE_BROWSER_PAGE_MAX);
        if (page.filter.full) page.cut = 1u;
    } else {
        size_t room = SURFACE_BROWSER_PAGE_MAX - page.len;

        if (n > room) {
            n = room;
            page.cut = 1u;
        }
        memcpy(page.bytes + page.len, bytes, n);
        page.len += (uint32_t)n;
    }
}

/** @brief Choose the page's mode from its type and its first bytes, and
 *  append those bytes. */
static void page_decide(const char *content_type)
{
    page.mode = (type_is_html(content_type) &&
                 !surface_browser_looks_like_feed((const char *)page.sniff,
                                                  page.sniff_len))
                    ? PAGE_HTML : PAGE_PLAIN;
    if (page.mode == PAGE_HTML) surface_browser_filter_init(&page.filter);
    page_append(page.sniff, page.sniff_len);
    page.sniff_len = 0u;
}

/** @brief Take @p n body bytes the transport handed over. */
static void page_take(uint8_t *bytes, size_t n, const char *content_type)
{
    if (page.bytes == NULL) {
        page.bytes = malloc((size_t)SURFACE_BROWSER_PAGE_MAX + 1u);
        if (page.bytes == NULL) {
            page.no_memory = 1u;
            page.cut = 1u;
            return;
        }
    }
    if (n > SURFACE_BROWSER_RAW_MAX - page.raw) {
        n = SURFACE_BROWSER_RAW_MAX - page.raw;
        page.cut = 1u;
    }
    page.raw += (uint32_t)n;
    for (size_t i = 0u; i < n && page.mode != PAGE_BINARY; i++) {
        if (bytes[i] == '\0') bytes[i] = ' ';
    }
    if (page.mode == PAGE_UNDECIDED) {
        size_t room = sizeof page.sniff - page.sniff_len;
        size_t held = n < room ? n : room;

        memcpy(page.sniff + page.sniff_len, bytes, held);
        page.sniff_len = (uint16_t)(page.sniff_len + held);
        if (page.sniff_len < sizeof page.sniff) return;
        page_decide(content_type);
        bytes += held;
        n -= held;
    }
    if (n > 0u) page_append(bytes, n);
}

/** @brief Close the page and record the state reported for it from here on. */
static void page_finish(surface_browser_fetch_status_t *out)
{
    if (page.no_memory) {
        out->state = SURFACE_BROWSER_FETCH_ERROR;
        out->body = NULL;
        out->body_len = 0u;
        snprintf(out->error, sizeof out->error, "No memory for the page");
    } else {
        /* Body bytes the transport received and this reader did not get
         * were given up by the transport. */
        if (out->body_len > page.raw) page.cut = 1u;
        if (page.bytes != NULL) {
            if (page.mode == PAGE_UNDECIDED) page_decide(out->content_type);
            if (page.mode == PAGE_HTML) {
                surface_browser_filter_end(&page.filter, page.bytes, &page.len,
                                           SURFACE_BROWSER_PAGE_MAX);
                if (page.filter.full) page.cut = 1u;
            }
            page.bytes[page.len] = '\0';
        }
        out->state = SURFACE_BROWSER_FETCH_DONE;
        out->body = (const char *)page.bytes;
        out->body_len = page.len;
        out->raw_len = page.raw;
        out->truncated = (uint8_t)(out->truncated || page.cut);
    }
    page.final = *out;
    page.done = 1u;
}

static void transport_poll(uint32_t req_id, surface_browser_fetch_status_t *out)
{
    memset(out, 0, sizeof *out);
    out->req_id = req_id;
    if (fetch_ops != NULL && fetch_ops->poll != NULL) {
        fetch_ops->poll(fetch_ops_ctx, req_id, out);
    } else if ((uintptr_t)surface_sync_browser_poll != 0u) {
        surface_sync_browser_poll(req_id, out);
    } else {
        out->state = SURFACE_BROWSER_FETCH_ERROR;
        snprintf(out->error, sizeof out->error, "Network fetch unavailable");
    }
}

static size_t transport_read(uint32_t req_id, uint8_t *buf, size_t cap)
{
    if (fetch_ops != NULL) {
        return fetch_ops->read != NULL
                   ? fetch_ops->read(fetch_ops_ctx, req_id, buf, cap) : 0u;
    }
    if ((uintptr_t)surface_sync_browser_read != 0u) {
        return surface_sync_browser_read(req_id, buf, cap);
    }
    return 0u;
}

static void transport_cancel(uint32_t req_id)
{
    if (fetch_ops != NULL && fetch_ops->cancel != NULL) {
        fetch_ops->cancel(fetch_ops_ctx, req_id);
    } else if (fetch_ops == NULL && (uintptr_t)surface_sync_browser_cancel != 0u) {
        surface_sync_browser_cancel(req_id);
    }
}

void surface_browser_set_fetch_ops(const surface_browser_fetch_ops_t *ops,
                                   void *ctx)
{
    page_reset();
    fetch_ops = ops;
    fetch_ops_ctx = ctx;
}

uint32_t surface_browser_fetch_start(const surface_browser_url_t *url)
{
    uint32_t id = 0u;

    if (url == NULL) return 0u;
    page_reset();
    if (fetch_ops != NULL && fetch_ops->start != NULL) {
        id = fetch_ops->start(fetch_ops_ctx, url);
    } else if (fetch_ops == NULL && (uintptr_t)surface_sync_browser_start != 0u) {
        id = surface_sync_browser_start(url);
    }
    page.req_id = id;
    return id;
}

uint32_t surface_browser_fetch_start_binary(const surface_browser_url_t *url)
{
    uint32_t id = surface_browser_fetch_start(url);

    if (id != 0u) page.mode = PAGE_BINARY;
    return id;
}

void surface_browser_fetch_poll(uint32_t req_id,
                                surface_browser_fetch_status_t *out)
{
    if (out == NULL) return;
    if (req_id != 0u && req_id == page.req_id && page.done) {
        *out = page.final;
        return;
    }
    transport_poll(req_id, out);
    out->body = NULL;
    if (req_id == 0u || req_id != page.req_id) return;

    /* The state was read before the bytes: at DONE the transport has
     * every byte of the body, and once body_len is not 0 it has published
     * the content type the page's mode is chosen by. */
    if (out->state == SURFACE_BROWSER_FETCH_DONE ||
        (out->state == SURFACE_BROWSER_FETCH_READING && out->body_len > 0u)) {
        uint8_t chunk[2048];
        size_t n;

        while (!page.cut &&
               (n = transport_read(req_id, chunk, sizeof chunk)) > 0u) {
            page_take(chunk, n, out->content_type);
        }
        if (page.cut) {
            /* The rest of the body is not read: the transport gives up
             * the request, or the bytes of it that it still holds. */
            transport_cancel(req_id);
            if (out->state != SURFACE_BROWSER_FETCH_DONE) {
                out->state = SURFACE_BROWSER_FETCH_DONE;
                out->body_len = page.raw;
            }
        }
    }
    if (out->state == SURFACE_BROWSER_FETCH_DONE) page_finish(out);
}

void surface_browser_fetch_cancel(uint32_t req_id)
{
    transport_cancel(req_id);
    if (req_id == 0u || req_id == page.req_id) page_reset();
}

void surface_browser_fetch_release(uint32_t req_id)
{
    if (req_id != 0u && req_id == page.req_id) page_reset();
}

uint8_t *surface_browser_fetch_take(uint32_t req_id, uint32_t *len)
{
    uint8_t *bytes;

    if (req_id == 0u || req_id != page.req_id || !page.done ||
        page.bytes == NULL || len == NULL) {
        return NULL;
    }
    bytes = page.bytes;
    *len = page.len;
    page.bytes = NULL;
    page_reset();
    return bytes;
}

void surface_browser_fetch_cut(uint32_t req_id, uint32_t len)
{
    if (req_id == 0u || req_id != page.req_id || !page.done ||
        page.bytes == NULL || len >= page.len) {
        return;
    }
    page.len = len;
    page.bytes[len] = '\0';
    page.cut = 1u;
    page.final.body_len = len;
    page.final.truncated = 1u;
}
