/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * browser_styles.c - style sheets the page TikuBrowser shows links to
 *
 * Fetches the sheets a page links to, one at a time, and joins them into
 * the style sheet the page is laid out with.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "browser_styles.h"

#include "browser_filter.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* LINKS                                                                     */
/*---------------------------------------------------------------------------*/

/** @brief Resolve the page's link @p href to an address this file fetches.
 *  @return 1 with @p out set; 0 for a link that is no http or https
 *          address */
static int sheet_address(const surface_browser_styles_t *ss, const char *href,
                         surface_browser_url_t *out)
{
    if (!surface_browser_url_resolve(&ss->base, href, out)) return 0;
    return out->scheme == SURFACE_BROWSER_SCHEME_HTTP ||
           out->scheme == SURFACE_BROWSER_SCHEME_HTTPS;
}

static int listed(const surface_browser_styles_t *ss, const char *href)
{
    for (int i = 0; i < ss->count; i++) {
        if (strcmp(ss->href[i], href) == 0) return 1;
    }
    return 0;
}

/**
 * @brief Copy an address as a tag writes it, with each "&amp;" as '&'.
 *
 * @return 1 when it fits @p cap with its terminator and is not empty
 */
static int copy_href(const char *from, size_t n, char *out, size_t cap)
{
    size_t at = 0u;

    for (size_t i = 0u; i < n; i++) {
        if (at + 1u >= cap) return 0;
        out[at++] = from[i];
        if (from[i] == '&' && n - i >= 5u && memcmp(from + i, "&amp;", 5u) == 0) {
            i += 4u;
        }
    }
    out[at] = '\0';
    return at > 0u;
}

/*---------------------------------------------------------------------------*/
/* SHEETS                                                                    */
/*---------------------------------------------------------------------------*/

/** @brief Whether @p text can stand inside a style element: it has no NUL
 *         byte and no "</style" of any case. */
static int sheet_is_text(const uint8_t *text, uint32_t len)
{
    static const char end[] = "</style";

    for (uint32_t i = 0u; i < len; i++) {
        size_t k = 0u;

        if (text[i] == 0u) return 0;
        if (text[i] != '<') continue;
        while (k < sizeof end - 1u && i + k < len &&
               tolower(text[i + k]) == end[k]) {
            k++;
        }
        if (k == sizeof end - 1u) return 0;
    }
    return 1;
}

/** @brief Whether @p type is a style sheet's: text/css, or none stated. */
static int type_is_css(const char *type)
{
    static const char css[] = "text/css";

    if (type[0] == '\0') return 1;
    for (size_t i = 0u; i < sizeof css - 1u; i++) {
        if (tolower((unsigned char)type[i]) != css[i]) return 0;
    }
    return 1;
}

/** @brief Join @p text to the kept sheets when it fits what is left. */
static void keep(surface_browser_styles_t *ss, const uint8_t *text, uint32_t len)
{
    if (len == 0u || len + 1u > SURFACE_BROWSER_STYLES_BYTES - ss->css_len ||
        !sheet_is_text(text, len)) {
        return;
    }
    if (ss->css == NULL) ss->css = malloc(SURFACE_BROWSER_STYLES_BYTES + 1u);
    if (ss->css == NULL) return;
    memcpy(ss->css + ss->css_len, text, len);
    ss->css_len += len;
    /* A sheet whose last rule has no ';' or '}' does not run into the next. */
    ss->css[ss->css_len++] = '\n';
    ss->css[ss->css_len] = '\0';
    ss->kept++;
}

/*---------------------------------------------------------------------------*/
/* THE SET                                                                   */
/*---------------------------------------------------------------------------*/

void surface_browser_styles_clear(surface_browser_styles_t *ss)
{
    if (ss == NULL) return;
    if (ss->req_id != 0u) surface_browser_fetch_cancel(ss->req_id);
    free(ss->page);
    free(ss->css);
    memset(ss, 0, sizeof *ss);
}

int surface_browser_styles_page(surface_browser_styles_t *ss, const char *page,
                                uint32_t len,
                                const surface_browser_url_t *base)
{
    static const char open[] = SURFACE_BROWSER_FILTER_SHEET;
    static const char shut[] = SURFACE_BROWSER_FILTER_SHEET_END;
    const char *at = page;

    if (ss == NULL) return 0;
    surface_browser_styles_clear(ss);
    if (page == NULL || base == NULL) return 0;
    ss->base = *base;
    while (ss->count < SURFACE_BROWSER_STYLES_MAX &&
           (at = strstr(at, open)) != NULL) {
        const char *href = at + sizeof open - 1u;
        const char *end = strstr(href, shut);
        surface_browser_url_t address;
        char *slot = ss->href[ss->count];

        if (end == NULL) break;
        at = end + sizeof shut - 1u;
        if (!copy_href(href, (size_t)(end - href), slot, sizeof ss->href[0]) ||
            listed(ss, slot) || !sheet_address(ss, slot, &address)) {
            slot[0] = '\0';
            continue;
        }
        ss->count++;
    }
    if (ss->count == 0) return 0;
    ss->page = malloc((size_t)len + 1u);
    if (ss->page == NULL) {
        surface_browser_styles_clear(ss);
        return 0;
    }
    memcpy(ss->page, page, len);
    ss->page[len] = '\0';
    return ss->count;
}

int surface_browser_styles_busy(const surface_browser_styles_t *ss)
{
    return ss != NULL && (ss->req_id != 0u || ss->next < ss->count);
}

int surface_browser_styles_tick(surface_browser_styles_t *ss)
{
    if (ss == NULL || !surface_browser_styles_busy(ss)) return 0;
    if (ss->req_id != 0u) {
        surface_browser_fetch_status_t fs;
        uint32_t id = ss->req_id;

        surface_browser_fetch_poll(id, &fs);
        if (fs.state == SURFACE_BROWSER_FETCH_DONE) {
            uint32_t len = 0u;
            uint8_t *text = (fs.status_code == 200u && !fs.truncated &&
                             type_is_css(fs.content_type))
                                ? surface_browser_fetch_take(id, &len) : NULL;

            ss->req_id = 0u;
            if (text != NULL) {
                keep(ss, text, len);
                free(text);
            } else {
                surface_browser_fetch_release(id);
            }
        } else if (fs.state == SURFACE_BROWSER_FETCH_ERROR ||
                   fs.state == SURFACE_BROWSER_FETCH_IDLE) {
            /* IDLE: the transport no longer knows the request, which
             * another fetch replaced. */
            surface_browser_fetch_release(id);
            ss->req_id = 0u;
        }
    }
    while (ss->req_id == 0u && ss->next < ss->count) {
        surface_browser_url_t address;

        if (sheet_address(ss, ss->href[ss->next++], &address)) {
            ss->req_id = surface_browser_fetch_start_binary(&address);
        }
    }
    return !surface_browser_styles_busy(ss) && ss->kept > 0;
}
