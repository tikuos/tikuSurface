/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * rss_feed.c - RSS and Atom feeds
 *
 * Parses RSS 2.0 and Atom 1.0 entries, selects image URLs and extracts text
 * from HTML.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "rss_feed.h"
#include "browser_http.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* ASCII / UTF-8 / XML HELPERS                                               */
/*---------------------------------------------------------------------------*/

static int ci_eq_n(const char *a, size_t alen, const char *lit)
{
    size_t i = 0u;
    while (i < alen && lit[i] != '\0') {
        if (tolower((unsigned char)a[i]) != tolower((unsigned char)lit[i])) {
            return 0;
        }
        i++;
    }
    return (i == alen && lit[i] == '\0') ? 1 : 0;
}

static int ci_contains_n(const char *hay, size_t hlen, const char *needle)
{
    size_t nlen = strlen(needle);
    if (nlen == 0u || nlen > hlen) return 0;
    for (size_t i = 0u; i + nlen <= hlen; i++) {
        size_t j = 0u;
        while (j < nlen &&
               tolower((unsigned char)hay[i + j]) ==
               tolower((unsigned char)needle[j])) {
            j++;
        }
        if (j == nlen) return 1;
    }
    return 0;
}

static int ci_contains(const char *hay, const char *needle)
{
    if (!hay || !needle) return 0;
    return ci_contains_n(hay, strlen(hay), needle);
}

static size_t encode_utf8(uint32_t cp, char out[4])
{
    if (cp == 0u || cp > 0x10FFFFu) return 0u;
    if (cp < 0x80u) {
        out[0] = (char)cp;
        return 1u;
    }
    if (cp < 0x800u) {
        out[0] = (char)(0xC0u | (cp >> 6));
        out[1] = (char)(0x80u | (cp & 0x3Fu));
        return 2u;
    }
    if (cp < 0x10000u) {
        out[0] = (char)(0xE0u | (cp >> 12));
        out[1] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        out[2] = (char)(0x80u | (cp & 0x3Fu));
        return 3u;
    }
    out[0] = (char)(0xF0u | (cp >> 18));
    out[1] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
    out[2] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
    out[3] = (char)(0x80u | (cp & 0x3Fu));
    return 4u;
}

/** @brief Decode one XML/HTML entity starting at @p p ('&').
 *  @return Bytes consumed from @p p, or 0 if not a recognized entity. */
static size_t decode_entity(const char *p, const char *end,
                            char out[4], size_t *out_len)
{
    const char *semi;
    size_t n;

    if (p >= end || *p != '&') return 0u;
    semi = memchr(p + 1, ';', (size_t)(end - (p + 1)));
    if (!semi || (size_t)(semi - p) > 12u) return 0u;
    n = (size_t)(semi - (p + 1));
    if (n == 0u) return 0u;

    if (p[1] == '#') {
        uint32_t cp = 0u;
        const char *q = p + 2;
        if (q < semi && (*q == 'x' || *q == 'X')) {
            q++;
            if (q >= semi) return 0u;
            while (q < semi) {
                char c = *q++;
                uint32_t d;
                if (c >= '0' && c <= '9') d = (uint32_t)(c - '0');
                else if (c >= 'a' && c <= 'f') d = (uint32_t)(c - 'a' + 10);
                else if (c >= 'A' && c <= 'F') d = (uint32_t)(c - 'A' + 10);
                else return 0u;
                if (cp > 0x10FFFFu) return 0u;
                cp = (cp << 4) | d;
            }
        } else {
            if (q >= semi) return 0u;
            while (q < semi) {
                if (*q < '0' || *q > '9') return 0u;
                cp = cp * 10u + (uint32_t)(*q - '0');
                if (cp > 0x10FFFFu) return 0u;
                q++;
            }
        }
        /* Map common Windows-1252 smart punctuation code points. */
        if (cp == 0x91u || cp == 0x92u) cp = '\'';
        else if (cp == 0x93u || cp == 0x94u) cp = '"';
        else if (cp == 0x96u || cp == 0x97u) cp = '-';
        else if (cp == 0xA0u) cp = ' ';
        else if (cp == 0x2018u || cp == 0x2019u) cp = '\'';
        else if (cp == 0x201Cu || cp == 0x201Du) cp = '"';
        else if (cp == 0x2013u || cp == 0x2014u) cp = '-';
        *out_len = encode_utf8(cp, out);
        return (*out_len > 0u) ? (size_t)(semi - p + 1) : 0u;
    }

    if (ci_eq_n(p + 1, n, "amp"))         { out[0] = '&';  *out_len = 1u; return n + 2u; }
    if (ci_eq_n(p + 1, n, "lt"))          { out[0] = '<';  *out_len = 1u; return n + 2u; }
    if (ci_eq_n(p + 1, n, "gt"))          { out[0] = '>';  *out_len = 1u; return n + 2u; }
    if (ci_eq_n(p + 1, n, "quot"))        { out[0] = '"';  *out_len = 1u; return n + 2u; }
    if (ci_eq_n(p + 1, n, "apos"))        { out[0] = '\''; *out_len = 1u; return n + 2u; }
    if (ci_eq_n(p + 1, n, "nbsp"))        { out[0] = ' ';  *out_len = 1u; return n + 2u; }
    if (ci_eq_n(p + 1, n, "lsquo") ||
        ci_eq_n(p + 1, n, "rsquo"))       { out[0] = '\''; *out_len = 1u; return n + 2u; }
    if (ci_eq_n(p + 1, n, "ldquo") ||
        ci_eq_n(p + 1, n, "rdquo"))       { out[0] = '"';  *out_len = 1u; return n + 2u; }
    if (ci_eq_n(p + 1, n, "ndash") ||
        ci_eq_n(p + 1, n, "mdash"))       { out[0] = '-';  *out_len = 1u; return n + 2u; }
    if (ci_eq_n(p + 1, n, "hellip")) {
        out[0] = '.'; out[1] = '.'; out[2] = '.';
        *out_len = 3u;
        return n + 2u;
    }
    return 0u;
}

/** @brief Unescape XML entities and unwrap CDATA blocks from [@p src, @p end). */
static size_t xml_decode_text(const char *src, const char *end,
                              char *out, size_t cap, int collapse_ws)
{
    const char *p = src;
    size_t pos = 0u;
    int prev_ws = 1;

    if (!out || cap == 0u) return 0u;
    while (p < end && pos + 1u < cap) {
        if ((size_t)(end - p) >= 9u && memcmp(p, "<![CDATA[", 9u) == 0) {
            const char *cs = p + 9;
            const char *ce = cs;
            while (ce + 2 < end && !(ce[0] == ']' && ce[1] == ']' && ce[2] == '>')) {
                ce++;
            }
            for (const char *q = cs; q < ce && pos + 1u < cap; ) {
                if (collapse_ws && *q == '&') {
                    char tmp[4];
                    size_t tlen = 0u;
                    size_t used = decode_entity(q, ce, tmp, &tlen);
                    if (used > 0u) {
                        for (size_t k = 0u; k < tlen && pos + 1u < cap; k++) {
                            unsigned char c = (unsigned char)tmp[k];
                            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                                if (!prev_ws) { out[pos++] = ' '; prev_ws = 1; }
                            } else if (c >= 0x20u) {
                                out[pos++] = (char)c;
                                prev_ws = 0;
                            }
                        }
                        q += used;
                        continue;
                    }
                }
                {
                    unsigned char c = (unsigned char)*q++;
                    if (collapse_ws && (c == ' ' || c == '\t' || c == '\r' || c == '\n')) {
                        if (!prev_ws) { out[pos++] = ' '; prev_ws = 1; }
                    } else if (c >= 0x20u || c == '\n' || c == '\t') {
                        out[pos++] = (char)c;
                        prev_ws = 0;
                    }
                }
            }
            p = (ce + 2 < end) ? (ce + 3) : end;
            continue;
        }
        if (*p == '&') {
            char tmp[4];
            size_t tlen = 0u;
            size_t used = decode_entity(p, end, tmp, &tlen);
            if (used > 0u) {
                for (size_t k = 0u; k < tlen && pos + 1u < cap; k++) {
                    unsigned char c = (unsigned char)tmp[k];
                    if (collapse_ws && (c == ' ' || c == '\t' || c == '\r' || c == '\n')) {
                        if (!prev_ws) { out[pos++] = ' '; prev_ws = 1; }
                    } else if (c >= 0x20u || c == '\n' || c == '\t') {
                        out[pos++] = (char)c;
                        prev_ws = 0;
                    }
                }
                p += used;
                continue;
            }
        }
        {
            unsigned char c = (unsigned char)*p++;
            if (collapse_ws && (c == ' ' || c == '\t' || c == '\r' || c == '\n')) {
                if (!prev_ws) { out[pos++] = ' '; prev_ws = 1; }
            } else if (c >= 0x20u || c == '\n' || c == '\t') {
                out[pos++] = (char)c;
                prev_ws = 0;
            }
        }
    }
    if (collapse_ws) {
        while (pos > 0u && out[pos - 1u] == ' ') pos--;
    }
    out[pos] = '\0';
    return pos;
}

/** @brief Strip HTML tags and decode entities into a single-line plain excerpt. */
static size_t html_to_plain(const char *src, size_t len, char *out, size_t cap)
{
    const char *p = src;
    const char *end = src + len;
    size_t pos = 0u;
    int prev_ws = 1;

    if (!out || cap == 0u) return 0u;
    while (p < end && pos + 1u < cap) {
        if (*p == '<') {
            const char *gt = memchr(p + 1, '>', (size_t)(end - (p + 1)));
            if (!gt) break;
            /* Skip script/style contents entirely. */
            if ((size_t)(gt - p) >= 7u && ci_eq_n(p + 1, 6u, "script")) {
                const char *q = gt + 1;
                while (q + 8 <= end && !ci_eq_n(q, 9u, "</script>")) q++;
                p = (q + 9 <= end) ? (q + 9) : end;
                continue;
            }
            if ((size_t)(gt - p) >= 6u && ci_eq_n(p + 1, 5u, "style")) {
                const char *q = gt + 1;
                while (q + 7 <= end && !ci_eq_n(q, 8u, "</style>")) q++;
                p = (q + 8 <= end) ? (q + 8) : end;
                continue;
            }
            if (!prev_ws && pos + 1u < cap) {
                out[pos++] = ' ';
                prev_ws = 1;
            }
            p = gt + 1;
            continue;
        }
        if (*p == '&') {
            char tmp[4];
            size_t tlen = 0u;
            size_t used = decode_entity(p, end, tmp, &tlen);
            if (used > 0u) {
                for (size_t k = 0u; k < tlen && pos + 1u < cap; k++) {
                    unsigned char c = (unsigned char)tmp[k];
                    if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                        if (!prev_ws) { out[pos++] = ' '; prev_ws = 1; }
                    } else if (c >= 0x20u) {
                        out[pos++] = (char)c;
                        prev_ws = 0;
                    }
                }
                p += used;
                continue;
            }
        }
        {
            unsigned char c = (unsigned char)*p++;
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                if (!prev_ws) { out[pos++] = ' '; prev_ws = 1; }
            } else if (c >= 0x20u) {
                out[pos++] = (char)c;
                prev_ws = 0;
            }
        }
    }
    while (pos > 0u && out[pos - 1u] == ' ') pos--;
    out[pos] = '\0';
    return pos;
}

/** @brief Parse an XML attribute @p attr from tag slice [@p s, @p e). */
static int xml_get_attr(const char *s, const char *e, const char *attr,
                        char *out, size_t cap)
{
    size_t alen = strlen(attr);
    const char *p = s;

    /* Advance past tag name. */
    while (p < e && !isspace((unsigned char)*p) && *p != '/' && *p != '>') p++;
    while (p < e) {
        const char *ns, *ne, *vs, *ve;
        char quote;
        while (p < e && isspace((unsigned char)*p)) p++;
        if (p >= e || *p == '/' || *p == '>') break;
        ns = p;
        while (p < e && !isspace((unsigned char)*p) && *p != '=' &&
               *p != '/' && *p != '>') {
            p++;
        }
        ne = p;
        while (p < e && isspace((unsigned char)*p)) p++;
        if (p >= e || *p != '=') continue;
        p++;
        while (p < e && isspace((unsigned char)*p)) p++;
        if (p >= e) break;
        if (*p == '"' || *p == '\'') {
            quote = *p++;
            vs = p;
            while (p < e && *p != quote) p++;
            ve = p;
            if (p < e) p++;
        } else {
            vs = p;
            while (p < e && !isspace((unsigned char)*p) &&
                   *p != '/' && *p != '>') {
                p++;
            }
            ve = p;
        }
        if ((size_t)(ne - ns) == alen && ci_eq_n(ns, alen, attr)) {
            xml_decode_text(vs, ve, out, cap, 0);
            return 1;
        }
    }
    return 0;
}

/** @brief Resolve @p raw URL against @p base into @p out, keeping only http/https. */
static int resolve_http_url(const surface_browser_url_t *base,
                            const char *raw, char *out, size_t cap)
{
    surface_browser_url_t u;
    const char *p = raw;
    size_t len;

    if (!raw || !out || cap < 16u) return 0;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    len = strlen(p);
    while (len > 0u && (p[len - 1u] == ' ' || p[len - 1u] == '\t' ||
                        p[len - 1u] == '\r' || p[len - 1u] == '\n')) {
        len--;
    }
    if (len == 0u) return 0;

    if (len > 8u && (ci_eq_n(p, 8u, "https://") || ci_eq_n(p, 7u, "http://"))) {
        if (len >= cap) return 0;
        memcpy(out, p, len);
        out[len] = '\0';
        return 1;
    }
    if (len > 2u && p[0] == '/' && p[1] == '/') {
        int n = snprintf(out, cap, "https:%.*s", (int)len, p);
        return (n > 0 && (size_t)n < cap) ? 1 : 0;
    }
    if (base != NULL && base->host[0] != '\0') {
        char tmp[SURFACE_RSS_IMG_URL_MAX];
        if (len >= sizeof tmp) return 0;
        memcpy(tmp, p, len);
        tmp[len] = '\0';
        if (surface_browser_url_resolve(base, tmp, &u) &&
            (u.scheme == SURFACE_BROWSER_SCHEME_HTTP ||
             u.scheme == SURFACE_BROWSER_SCHEME_HTTPS)) {
            return surface_browser_url_format(&u, out, cap);
        }
    }
    return 0;
}

/** @brief Score candidate image URL; 0 rejects tracking pixels and unsupported formats. */
static int score_image_candidate(const char *url, int width, int height,
                                 int from_media_tag)
{
    int score;

    if (!url || url[0] == '\0') return 0;
    if ((width > 0 && width <= 16) || (height > 0 && height <= 16)) return 0;
    if (ci_contains(url, "tracking") || ci_contains(url, "pixel") ||
        ci_contains(url, "beacon") || ci_contains(url, "1x1") ||
        ci_contains(url, "doubleclick") || ci_contains(url, "feedburner") ||
        ci_contains(url, ".svg") || ci_contains(url, ".webp") ||
        ci_contains(url, "format=webp") || ci_contains(url, ".ico")) {
        return 0;
    }
    score = from_media_tag ? 100 : 40;
    if (width >= 200 && width <= 640) score += 40;
    else if (width > 640 && width <= 1200) score += 25;
    else if (width > 1200) score += 10;
    else if (width > 16) score += 15;
    else score += 20;
    if (ci_contains(url, ".jpg") || ci_contains(url, ".jpeg") ||
        ci_contains(url, ".png")) {
        score += 10;
    }
    return score;
}

static void consider_image(surface_rss_item_t *item,
                           const surface_browser_url_t *base,
                           const char *raw_url, int w, int h,
                           int from_media_tag)
{
    char resolved[SURFACE_RSS_IMG_URL_MAX];
    int score;

    if (!resolve_http_url(base, raw_url, resolved, sizeof resolved)) return;
    score = score_image_candidate(resolved, w, h, from_media_tag);
    if (score > item->image_score) {
        item->image_score = score;
        snprintf(item->image_url, sizeof item->image_url, "%s", resolved);
    }
}

/** @brief Scan HTML fragment for <img src="..."> candidates. */
static void scan_html_images(surface_rss_item_t *item,
                             const surface_browser_url_t *base,
                             const char *html, size_t len)
{
    const char *p = html;
    const char *end = html + len;

    while (p < end) {
        const char *lt = memchr(p, '<', (size_t)(end - p));
        const char *gt;
        if (!lt || lt + 4 >= end) break;
        gt = memchr(lt + 1, '>', (size_t)(end - (lt + 1)));
        if (!gt) break;
        if (ci_eq_n(lt + 1, 3u, "img") &&
            (isspace((unsigned char)lt[4]) || lt[4] == '/')) {
            char src[SURFACE_RSS_IMG_URL_MAX];
            char ws[16], hs[16];
            int w = 0, h = 0;
            if (xml_get_attr(lt + 1, gt, "src", src, sizeof src)) {
                if (xml_get_attr(lt + 1, gt, "width", ws, sizeof ws)) w = atoi(ws);
                if (xml_get_attr(lt + 1, gt, "height", hs, sizeof hs)) h = atoi(hs);
                consider_image(item, base, src, w, h, 0);
            }
        }
        p = gt + 1;
    }
}

/** @brief Sanitize HTML snippet for safe rendering inside tiku_html_view. */
static size_t sanitize_item_html(const char *src, size_t len,
                                 char *out, size_t cap)
{
    const char *p = src;
    const char *end = src + len;
    size_t pos = 0u;

    if (!out || cap == 0u) return 0u;
    while (p < end && pos + 1u < cap) {
        if (*p == '<') {
            const char *gt = memchr(p + 1, '>', (size_t)(end - (p + 1)));
            const char *ts = p + 1;
            const char *te;
            int closing = 0;
            size_t tlen;

            if (!gt) break;
            while (ts < gt && isspace((unsigned char)*ts)) ts++;
            if (ts < gt && *ts == '/') { closing = 1; ts++; }
            te = ts;
            while (te < gt && !isspace((unsigned char)*te) && *te != '/') te++;
            tlen = (size_t)(te - ts);

            /* Drop dangerous or non-visual blocks completely. */
            if (!closing &&
                (ci_eq_n(ts, tlen, "script") || ci_eq_n(ts, tlen, "style") ||
                 ci_eq_n(ts, tlen, "iframe") || ci_eq_n(ts, tlen, "svg") ||
                 ci_eq_n(ts, tlen, "noscript"))) {
                const char *q = gt + 1;
                while (q < end) {
                    const char *cl = memchr(q, '<', (size_t)(end - q));
                    if (!cl) { q = end; break; }
                    if (cl + 2 + tlen < end && cl[1] == '/' &&
                        ci_eq_n(cl + 2, tlen, ts)) {
                        const char *cg = memchr(cl + 2 + tlen, '>',
                                                (size_t)(end - (cl + 2 + tlen)));
                        q = cg ? (cg + 1) : end;
                        break;
                    }
                    q = cl + 1;
                }
                p = q;
                continue;
            }

            /* Strip <img> inside summary HTML because hero photo renders cleanly above. */
            if (ci_eq_n(ts, tlen, "img") || ci_eq_n(ts, tlen, "figure") ||
                ci_eq_n(ts, tlen, "figcaption")) {
                p = gt + 1;
                continue;
            }

            /* Keep clean structural & typography tags. */
            if (ci_eq_n(ts, tlen, "p") || ci_eq_n(ts, tlen, "br") ||
                ci_eq_n(ts, tlen, "b") || ci_eq_n(ts, tlen, "strong") ||
                ci_eq_n(ts, tlen, "i") || ci_eq_n(ts, tlen, "em") ||
                ci_eq_n(ts, tlen, "ul") || ci_eq_n(ts, tlen, "ol") ||
                ci_eq_n(ts, tlen, "li") || ci_eq_n(ts, tlen, "blockquote") ||
                ci_eq_n(ts, tlen, "h2") || ci_eq_n(ts, tlen, "h3") ||
                ci_eq_n(ts, tlen, "h4") || ci_eq_n(ts, tlen, "code") ||
                ci_eq_n(ts, tlen, "pre") || ci_eq_n(ts, tlen, "hr")) {
                int w = snprintf(out + pos, cap - pos, "<%s%.*s>",
                                 closing ? "/" : "", (int)tlen, ts);
                if (w > 0 && pos + (size_t)w < cap) pos += (size_t)w;
            } else if (ci_eq_n(ts, tlen, "a")) {
                if (closing) {
                    int w = snprintf(out + pos, cap - pos, "</a>");
                    if (w > 0 && pos + (size_t)w < cap) pos += (size_t)w;
                } else {
                    char href[SURFACE_RSS_LINK_MAX];
                    if (xml_get_attr(p + 1, gt, "href", href, sizeof href) &&
                        (ci_eq_n(href, 7u, "http://") ||
                         ci_eq_n(href, 8u, "https://"))) {
                        int w = snprintf(out + pos, cap - pos, "<a href='%s'>", href);
                        if (w > 0 && pos + (size_t)w < cap) pos += (size_t)w;
                    }
                }
            }
            p = gt + 1;
            continue;
        }
        out[pos++] = *p++;
    }
    out[pos] = '\0';
    return pos;
}

/** @brief Format RFC-2822 or ISO-8601 date string into concise "DD Mon HH:MM". */
static void format_pub_date(const char *raw, char *out, size_t cap)
{
    static const char *const months[12] = {
        "Jan", "Feb", "Mar", "Apr", "May", "Jun",
        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
    };
    const char *p = raw;

    if (!out || cap == 0u) return;
    out[0] = '\0';
    if (!raw || raw[0] == '\0') return;
    while (*p == ' ' || *p == '\t') p++;

    /* ISO-8601: 2026-12-17T12:30:00Z */
    if (strlen(p) >= 10u && isdigit((unsigned char)p[0]) &&
        p[4] == '-' && p[7] == '-') {
        int mo = atoi(p + 5);
        int dy = atoi(p + 8);
        const char *mname = (mo >= 1 && mo <= 12) ? months[mo - 1] : "???";
        if (strlen(p) >= 16u && (p[10] == 'T' || p[10] == ' ')) {
            snprintf(out, cap, "%d %s %.5s", dy, mname, p + 11);
        } else {
            snprintf(out, cap, "%d %s", dy, mname);
        }
        return;
    }

    /* RFC-2822: Thu, 17 Dec 2026 12:30:00 GMT */
    {
        const char *comma = strchr(p, ',');
        const char *q = comma ? (comma + 1) : p;
        char mon[8] = "";
        int dy = 0, yr = 0, hh = -1, mm = -1;
        while (*q == ' ' || *q == '\t') q++;
        if (sscanf(q, "%d %3s %d %d:%d", &dy, mon, &yr, &hh, &mm) >= 4 &&
            dy >= 1 && dy <= 31) {
            if (hh >= 0 && hh <= 23 && mm >= 0 && mm <= 59) {
                snprintf(out, cap, "%d %s %02d:%02d", dy, mon, hh, mm);
            } else {
                snprintf(out, cap, "%d %s", dy, mon);
            }
            return;
        }
    }

    snprintf(out, cap, "%.20s", p);
}

/*---------------------------------------------------------------------------*/
/* RSS / ATOM STREAMING PARSER                                               */
/*---------------------------------------------------------------------------*/

int surface_rss_is_feed(const char *content_type,
                        const char *body, size_t body_len)
{
    size_t probe_len;

    if (content_type != NULL && content_type[0] != '\0') {
        if (ci_contains(content_type, "rss") ||
            ci_contains(content_type, "atom")) {
            return 1;
        }
    }
    if (body == NULL || body_len < 12u) return 0;
    probe_len = body_len < 512u ? body_len : 512u;
    if (ci_contains_n(body, probe_len, "<rss") ||
        ci_contains_n(body, probe_len, "<feed") ||
        ci_contains_n(body, probe_len, "<rdf:rdf") ||
        ci_contains_n(body, probe_len, "<channel>")) {
        return 1;
    }
    return 0;
}

static void store_item_content(surface_rss_item_t *item,
                               const surface_browser_url_t *base,
                               const char *raw_s, const char *raw_e,
                               int is_full_content)
{
    char decoded[SURFACE_RSS_BODY_MAX];
    size_t dlen;

    if (raw_s >= raw_e) return;
    /* Keep full <content:encoded> over shorter <description>. */
    if (!is_full_content && item->body_html[0] != '\0' &&
        item->summary[0] != '\0') {
        return;
    }
    dlen = xml_decode_text(raw_s, raw_e, decoded, sizeof decoded, 0);
    if (dlen == 0u) return;

    scan_html_images(item, base, decoded, dlen);

    if (is_full_content || item->body_html[0] == '\0') {
        sanitize_item_html(decoded, dlen, item->body_html,
                           sizeof item->body_html);
    }
    if (item->summary[0] == '\0' || !is_full_content) {
        char plain[SURFACE_RSS_SUMMARY_MAX];
        if (html_to_plain(decoded, dlen, plain, sizeof plain) > 0u) {
            snprintf(item->summary, sizeof item->summary, "%s", plain);
        }
    }
}

int surface_rss_parse(const char *xml, size_t xml_len,
                      const char *base_url, surface_rss_feed_t *out)
{
    surface_browser_url_t base;
    int has_base = 0;
    const char *p, *end;
    int in_item = 0;
    int in_author = 0;
    int in_image_block = 0;
    surface_rss_item_t *cur = NULL;
    char open_tag[32] = "";
    const char *text_start = NULL;

    if (!out) return 0;
    memset(out, 0, sizeof *out);
    if (!xml || xml_len < 12u) return 0;

    if (base_url && base_url[0] != '\0' &&
        surface_browser_url_parse(base_url, &base)) {
        has_base = 1;
    }

    p = xml;
    end = xml + xml_len;

    while (p < end) {
        const char *lt = memchr(p, '<', (size_t)(end - p));
        const char *gt, *ts, *te;
        int closing = 0, self_close = 0;
        size_t tlen;

        if (!lt) break;

        /* Skip XML comments <!-- ... -->. */
        if ((size_t)(end - lt) >= 4u && memcmp(lt, "<!--", 4u) == 0) {
            const char *q = lt + 4;
            while (q + 2 < end && !(q[0] == '-' && q[1] == '-' && q[2] == '>')) q++;
            p = (q + 2 < end) ? (q + 3) : end;
            continue;
        }
        /* Keep CDATA inside current open tag's text capture. */
        if ((size_t)(end - lt) >= 9u && memcmp(lt, "<![CDATA[", 9u) == 0) {
            const char *q = lt + 9;
            while (q + 2 < end && !(q[0] == ']' && q[1] == ']' && q[2] == '>')) q++;
            p = (q + 2 < end) ? (q + 3) : end;
            continue;
        }
        /* Skip processing instructions <?...?> and <!DOCTYPE ...>. */
        if (lt + 1 < end && (lt[1] == '?' || lt[1] == '!')) {
            gt = memchr(lt + 2, '>', (size_t)(end - (lt + 2)));
            p = gt ? (gt + 1) : end;
            continue;
        }

        gt = memchr(lt + 1, '>', (size_t)(end - (lt + 1)));
        if (!gt) break;

        ts = lt + 1;
        while (ts < gt && isspace((unsigned char)*ts)) ts++;
        if (ts < gt && *ts == '/') { closing = 1; ts++; }
        te = ts;
        while (te < gt && !isspace((unsigned char)*te) && *te != '/') te++;
        tlen = (size_t)(te - ts);
        if (!closing && gt > ts && *(gt - 1) == '/') self_close = 1;

        if (!closing) {
            if (ci_eq_n(ts, tlen, "feed")) {
                out->is_atom = 1;
            } else if (!in_item && ci_eq_n(ts, tlen, "image")) {
                in_image_block = 1;
            } else if (ci_eq_n(ts, tlen, "item") || ci_eq_n(ts, tlen, "entry")) {
                if (out->item_count < SURFACE_RSS_ITEMS_MAX) {
                    cur = &out->items[out->item_count];
                    memset(cur, 0, sizeof *cur);
                    in_item = 1;
                    in_author = 0;
                    open_tag[0] = '\0';
                    text_start = NULL;
                } else {
                    break;
                }
            } else if (in_item && cur != NULL) {
                if (ci_eq_n(ts, tlen, "author") && !self_close) {
                    in_author = 1;
                }
                /* Self-closing or attribute-bearing media / link tags. */
                if (ci_eq_n(ts, tlen, "media:thumbnail") ||
                    ci_eq_n(ts, tlen, "media:content")) {
                    char u[SURFACE_RSS_IMG_URL_MAX];
                    char med[32] = "", typ[48] = "", ws[16] = "", hs[16] = "";
                    int w = 0, h = 0;
                    int ok = 1;
                    if (xml_get_attr(ts, gt, "medium", med, sizeof med) &&
                        med[0] && !ci_eq_n(med, strlen(med), "image")) {
                        ok = 0;
                    }
                    if (xml_get_attr(ts, gt, "type", typ, sizeof typ) &&
                        typ[0] && !ci_contains(typ, "image")) {
                        ok = 0;
                    }
                    if (ok && xml_get_attr(ts, gt, "url", u, sizeof u)) {
                        if (xml_get_attr(ts, gt, "width", ws, sizeof ws)) w = atoi(ws);
                        if (xml_get_attr(ts, gt, "height", hs, sizeof hs)) h = atoi(hs);
                        consider_image(cur, has_base ? &base : NULL, u, w, h, 1);
                    }
                } else if (ci_eq_n(ts, tlen, "enclosure")) {
                    char u[SURFACE_RSS_IMG_URL_MAX];
                    char typ[48] = "";
                    if (xml_get_attr(ts, gt, "url", u, sizeof u)) {
                        (void)xml_get_attr(ts, gt, "type", typ, sizeof typ);
                        if (typ[0] == '\0' || ci_contains(typ, "image")) {
                            consider_image(cur, has_base ? &base : NULL, u, 0, 0, 1);
                        }
                    }
                } else if (ci_eq_n(ts, tlen, "link")) {
                    char href[SURFACE_RSS_IMG_URL_MAX];
                    char rel[32] = "", typ[48] = "";
                    if (xml_get_attr(ts, gt, "href", href, sizeof href)) {
                        (void)xml_get_attr(ts, gt, "rel", rel, sizeof rel);
                        (void)xml_get_attr(ts, gt, "type", typ, sizeof typ);
                        if (ci_eq_n(rel, strlen(rel), "enclosure") &&
                            (typ[0] == '\0' || ci_contains(typ, "image"))) {
                            consider_image(cur, has_base ? &base : NULL, href, 0, 0, 1);
                        } else if ((rel[0] == '\0' ||
                                    ci_eq_n(rel, strlen(rel), "alternate")) &&
                                   cur->link[0] == '\0') {
                            (void)resolve_http_url(has_base ? &base : NULL,
                                                   href, cur->link, sizeof cur->link);
                        }
                    }
                }

                if (!self_close &&
                    (ci_eq_n(ts, tlen, "title") || ci_eq_n(ts, tlen, "link") ||
                     ci_eq_n(ts, tlen, "guid") || ci_eq_n(ts, tlen, "description") ||
                     ci_eq_n(ts, tlen, "summary") || ci_eq_n(ts, tlen, "content") ||
                     ci_eq_n(ts, tlen, "content:encoded") ||
                     ci_eq_n(ts, tlen, "pubdate") || ci_eq_n(ts, tlen, "published") ||
                     ci_eq_n(ts, tlen, "updated") || ci_eq_n(ts, tlen, "dc:date") ||
                     ci_eq_n(ts, tlen, "dc:creator") || ci_eq_n(ts, tlen, "author") ||
                     (in_author && ci_eq_n(ts, tlen, "name")))) {
                    size_t copy = tlen < sizeof open_tag - 1u ? tlen : sizeof open_tag - 1u;
                    memcpy(open_tag, ts, copy);
                    open_tag[copy] = '\0';
                    text_start = gt + 1;
                }
            } else if (!in_item && !in_image_block) {
                /* Feed/channel level metadata. */
                if (ci_eq_n(ts, tlen, "link")) {
                    char href[SURFACE_RSS_LINK_MAX];
                    char rel[32] = "";
                    if (xml_get_attr(ts, gt, "href", href, sizeof href)) {
                        (void)xml_get_attr(ts, gt, "rel", rel, sizeof rel);
                        if ((rel[0] == '\0' || ci_eq_n(rel, strlen(rel), "alternate")) &&
                            out->link[0] == '\0') {
                            (void)resolve_http_url(has_base ? &base : NULL,
                                                   href, out->link, sizeof out->link);
                        }
                    }
                }
                if (!self_close &&
                    (ci_eq_n(ts, tlen, "title") || ci_eq_n(ts, tlen, "link") ||
                     ci_eq_n(ts, tlen, "description") || ci_eq_n(ts, tlen, "subtitle"))) {
                    size_t copy = tlen < sizeof open_tag - 1u ? tlen : sizeof open_tag - 1u;
                    memcpy(open_tag, ts, copy);
                    open_tag[copy] = '\0';
                    text_start = gt + 1;
                }
            }
        } else {
            /* Closing tag. */
            if (!in_item && ci_eq_n(ts, tlen, "image")) {
                in_image_block = 0;
            } else if (in_item && (ci_eq_n(ts, tlen, "item") ||
                                   ci_eq_n(ts, tlen, "entry"))) {
                if (cur != NULL && cur->title[0] != '\0') {
                    out->item_count++;
                }
                in_item = 0;
                in_author = 0;
                cur = NULL;
                open_tag[0] = '\0';
                text_start = NULL;
            } else if (open_tag[0] != '\0' && text_start != NULL &&
                       ci_eq_n(ts, tlen, open_tag)) {
                const char *text_end = lt;
                if (in_item && cur != NULL) {
                    if (ci_eq_n(open_tag, strlen(open_tag), "title")) {
                        if (cur->title[0] == '\0') {
                            xml_decode_text(text_start, text_end,
                                            cur->title, sizeof cur->title, 1);
                        }
                    } else if (ci_eq_n(open_tag, strlen(open_tag), "link")) {
                        if (cur->link[0] == '\0') {
                            char tmp[SURFACE_RSS_LINK_MAX];
                            xml_decode_text(text_start, text_end,
                                            tmp, sizeof tmp, 1);
                            (void)resolve_http_url(has_base ? &base : NULL,
                                                   tmp, cur->link, sizeof cur->link);
                        }
                    } else if (ci_eq_n(open_tag, strlen(open_tag), "guid")) {
                        if (cur->link[0] == '\0') {
                            char tmp[SURFACE_RSS_LINK_MAX];
                            xml_decode_text(text_start, text_end,
                                            tmp, sizeof tmp, 1);
                            if (ci_eq_n(tmp, 7u, "http://") ||
                                ci_eq_n(tmp, 8u, "https://")) {
                                (void)resolve_http_url(NULL, tmp,
                                                       cur->link, sizeof cur->link);
                            }
                        }
                    } else if (ci_eq_n(open_tag, strlen(open_tag), "content:encoded") ||
                               ci_eq_n(open_tag, strlen(open_tag), "content")) {
                        store_item_content(cur, has_base ? &base : NULL,
                                           text_start, text_end, 1);
                    } else if (ci_eq_n(open_tag, strlen(open_tag), "description") ||
                               ci_eq_n(open_tag, strlen(open_tag), "summary")) {
                        store_item_content(cur, has_base ? &base : NULL,
                                           text_start, text_end, 0);
                    } else if (ci_eq_n(open_tag, strlen(open_tag), "pubdate") ||
                               ci_eq_n(open_tag, strlen(open_tag), "published") ||
                               ci_eq_n(open_tag, strlen(open_tag), "updated") ||
                               ci_eq_n(open_tag, strlen(open_tag), "dc:date")) {
                        if (cur->published[0] == '\0') {
                            char tmp[64];
                            xml_decode_text(text_start, text_end,
                                            tmp, sizeof tmp, 1);
                            format_pub_date(tmp, cur->published,
                                            sizeof cur->published);
                        }
                    } else if (ci_eq_n(open_tag, strlen(open_tag), "dc:creator") ||
                               ci_eq_n(open_tag, strlen(open_tag), "name") ||
                               ci_eq_n(open_tag, strlen(open_tag), "author")) {
                        if (cur->author[0] == '\0') {
                            xml_decode_text(text_start, text_end,
                                            cur->author, sizeof cur->author, 1);
                        }
                    }
                } else if (!in_item && !in_image_block) {
                    if (ci_eq_n(open_tag, strlen(open_tag), "title") &&
                        out->title[0] == '\0') {
                        xml_decode_text(text_start, text_end,
                                        out->title, sizeof out->title, 1);
                    } else if (ci_eq_n(open_tag, strlen(open_tag), "link") &&
                               out->link[0] == '\0') {
                        char tmp[SURFACE_RSS_LINK_MAX];
                        xml_decode_text(text_start, text_end,
                                        tmp, sizeof tmp, 1);
                        (void)resolve_http_url(has_base ? &base : NULL,
                                               tmp, out->link, sizeof out->link);
                    } else if ((ci_eq_n(open_tag, strlen(open_tag), "description") ||
                                ci_eq_n(open_tag, strlen(open_tag), "subtitle")) &&
                               out->description[0] == '\0') {
                        char tmp[256];
                        size_t n = xml_decode_text(text_start, text_end,
                                                   tmp, sizeof tmp, 1);
                        html_to_plain(tmp, n, out->description,
                                      sizeof out->description);
                    }
                }
                if (ci_eq_n(ts, tlen, "author")) in_author = 0;
                open_tag[0] = '\0';
                text_start = NULL;
            } else if (in_item && ci_eq_n(ts, tlen, "author")) {
                in_author = 0;
            }
        }
        p = gt + 1;
    }

    /* Commit a truncated trailing item if it already has a title. */
    if (in_item && cur != NULL && cur->title[0] != '\0' &&
        out->item_count < SURFACE_RSS_ITEMS_MAX) {
        out->item_count++;
    }
    return (out->item_count > 0 || out->title[0] != '\0') ? 1 : 0;
}

/*---------------------------------------------------------------------------*/
/* HTML FORMATTERS FOR TIKUNEWS AND TIKUBROWSER                              */
/*---------------------------------------------------------------------------*/

static size_t append_str(char *out, size_t cap, size_t pos, const char *s)
{
    size_t n;
    if (!s || pos + 1u >= cap) return pos;
    n = strlen(s);
    if (n > cap - 1u - pos) n = cap - 1u - pos;
    memcpy(out + pos, s, n);
    pos += n;
    out[pos] = '\0';
    return pos;
}

static size_t append_escaped(char *out, size_t cap, size_t pos, const char *s)
{
    if (!s) return pos;
    for (; *s != '\0' && pos + 1u < cap; s++) {
        if (*s == '&') pos = append_str(out, cap, pos, "&amp;");
        else if (*s == '<') pos = append_str(out, cap, pos, "&lt;");
        else if (*s == '>') pos = append_str(out, cap, pos, "&gt;");
        else if (*s == '"') pos = append_str(out, cap, pos, "&quot;");
        else if (*s == '\'') pos = append_str(out, cap, pos, "&#39;");
        else { out[pos++] = *s; out[pos] = '\0'; }
    }
    return pos;
}

size_t surface_rss_render_item_html(const surface_rss_feed_t *feed, int idx,
                                    int has_hero_image,
                                    char *out, size_t cap)
{
    const surface_rss_item_t *it;
    size_t pos = 0u;
    int has_meta = 0;

    if (!out || cap == 0u) return 0u;
    out[0] = '\0';
    if (!feed || idx < 0 || idx >= feed->item_count) return 0u;
    it = &feed->items[idx];

    if (has_hero_image) {
        pos = append_str(out, cap, pos, "<p><img src='news-hero' alt=''></p>");
    }

    pos = append_str(out, cap, pos, "<h2>");
    pos = append_escaped(out, cap, pos, it->title);
    pos = append_str(out, cap, pos, "</h2>");

    pos = append_str(out, cap, pos, "<p><i>");
    if (feed->title[0] != '\0') {
        pos = append_escaped(out, cap, pos, feed->title);
        has_meta = 1;
    }
    if (it->author[0] != '\0') {
        if (has_meta) pos = append_str(out, cap, pos, " \xC2\xB7 ");
        pos = append_escaped(out, cap, pos, it->author);
        has_meta = 1;
    }
    if (it->published[0] != '\0') {
        if (has_meta) pos = append_str(out, cap, pos, " \xC2\xB7 ");
        pos = append_escaped(out, cap, pos, it->published);
        has_meta = 1;
    }
    pos = append_str(out, cap, pos, "</i></p><hr>");

    if (it->body_html[0] != '\0') {
        pos = append_str(out, cap, pos, it->body_html);
    } else if (it->summary[0] != '\0') {
        pos = append_str(out, cap, pos, "<p>");
        pos = append_escaped(out, cap, pos, it->summary);
        pos = append_str(out, cap, pos, "</p>");
    } else {
        pos = append_str(out, cap, pos,
                         "<p><i>No article summary was provided by this feed.</i></p>");
    }
    return pos;
}

size_t surface_rss_render_feed_html(const surface_rss_feed_t *feed,
                                    char *out, size_t cap)
{
    size_t pos = 0u;

    if (!out || cap == 0u) return 0u;
    out[0] = '\0';
    if (!feed) return 0u;

    pos = append_str(out, cap, pos, "<h1>");
    pos = append_escaped(out, cap, pos,
                         feed->title[0] ? feed->title : "News Feed");
    pos = append_str(out, cap, pos, "</h1>");
    if (feed->description[0] != '\0') {
        pos = append_str(out, cap, pos, "<p><i>");
        pos = append_escaped(out, cap, pos, feed->description);
        pos = append_str(out, cap, pos, "</i></p>");
    }
    pos = append_str(out, cap, pos, "<hr>");

    for (int i = 0; i < feed->item_count && pos + 128u < cap; i++) {
        const surface_rss_item_t *it = &feed->items[i];
        pos = append_str(out, cap, pos, "<h3>");
        if (it->link[0] != '\0') {
            pos = append_str(out, cap, pos, "<a href='");
            pos = append_escaped(out, cap, pos, it->link);
            pos = append_str(out, cap, pos, "'>");
            pos = append_escaped(out, cap, pos, it->title);
            pos = append_str(out, cap, pos, "</a>");
        } else {
            pos = append_escaped(out, cap, pos, it->title);
        }
        pos = append_str(out, cap, pos, "</h3>");
        if (it->published[0] != '\0' || it->author[0] != '\0') {
            pos = append_str(out, cap, pos, "<p><i>");
            if (it->author[0] != '\0') {
                pos = append_escaped(out, cap, pos, it->author);
                if (it->published[0] != '\0') {
                    pos = append_str(out, cap, pos, " \xC2\xB7 ");
                }
            }
            if (it->published[0] != '\0') {
                pos = append_escaped(out, cap, pos, it->published);
            }
            pos = append_str(out, cap, pos, "</i></p>");
        }
        if (it->summary[0] != '\0') {
            pos = append_str(out, cap, pos, "<p>");
            pos = append_escaped(out, cap, pos, it->summary);
            pos = append_str(out, cap, pos, "</p>");
        }
        pos = append_str(out, cap, pos, "<hr>");
    }
    return pos;
}
