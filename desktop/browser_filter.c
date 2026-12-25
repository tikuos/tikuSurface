/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * browser_filter.c - HTML reduction for fetched pages
 *
 * Reads an HTML source one byte at a time and copies it without the parts
 * the page view does not read.  Tags are bounded as the page view bounds
 * them: a tag opens at '<' followed by a letter, or by '/' and a letter,
 * and ends at the first '>' outside quotes or before the next '<'.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "browser_filter.h"

#include <string.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS AND MACROS                                                      */
/*---------------------------------------------------------------------------*/

/* Positions in the source. */
enum {
    S_TEXT = 0,      /* between tags */
    S_LT,            /* after '<' */
    S_LT_SLASH,      /* after "</" */
    S_BANG,          /* after "<!" */
    S_BANG_DASH,     /* after "<!-" */
    S_NAME,          /* in a tag name held for classification */
    S_NAME_LONG,     /* in a tag name longer than the hold */
    S_GAP,           /* in a copied tag, between attributes */
    S_ATTR_NAME,     /* in an attribute name held for classification */
    S_ATTR_LONG,     /* in an attribute name longer than the hold */
    S_ATTR_AFTER,    /* in blanks after an attribute name */
    S_ATTR_EQ,       /* after an attribute's '=' */
    S_ATTR_QUOTED,   /* in a quoted attribute value */
    S_ATTR_BARE,     /* in an unquoted attribute value */
    S_VERBATIM,      /* in a tag copied byte for byte */
    S_DROP_TAG,      /* in a tag left out */
    S_COMMENT,       /* in a comment */
    S_RAW,           /* in the content of a script, style or title element */
    S_SUB_TEXT,      /* in a dropped subtree, between tags */
    S_SUB_LT,        /* in a dropped subtree, after '<' or "</" */
    S_SUB_NAME       /* in a dropped subtree, in a tag name */
};

/* What follows the '>' of the tag being read. */
enum {
    AFTER_TEXT = 0,
    AFTER_SCRIPT,
    AFTER_STYLE,
    AFTER_TITLE,
    AFTER_SUBTREE,   /* the subtree's own opening tag */
    AFTER_SUB_TEXT   /* a tag inside the subtree */
};

enum { RAW_SCRIPT = 0, RAW_STYLE, RAW_STYLE_DROP, RAW_TITLE };
enum { SUB_NONE = 0, SUB_SVG, SUB_TEMPLATE };

/*---------------------------------------------------------------------------*/
/* TYPES                                                                     */
/*---------------------------------------------------------------------------*/

/** @brief The output of one surface_browser_filter_feed() call. */
typedef struct {
    uint8_t  *out;
    uint32_t *len;
    uint32_t  cap;
} sink_t;

/*---------------------------------------------------------------------------*/
/* TABLES                                                                    */
/*---------------------------------------------------------------------------*/

/* Attributes the page view does not read, by whole name.  The view reads
 * id, class, style, href, src, alt, width, height, start, colspan and
 * rowspan; a name outside both lists is copied. */
static const char *const dropped_attributes[] = {
    "title", "rel", "target", "srcset", "sizes", "loading", "decoding",
    "fetchpriority", "tabindex", "role", "integrity", "crossorigin",
    "referrerpolicy", "nonce", "itemprop", "itemscope", "itemtype", "itemid",
    "typeof", "property", "about", "resource", "datetime", "hreflang",
    "ping", "accesskey", "draggable", "spellcheck", "autocomplete",
    "jsaction", "jscontroller", "jsname", "jsmodel", "jslog"
};

/* HTML start tags that end an svg element left open. */
static const char *const svg_breakers[] = {
    "div", "p", "span", "ul", "ol", "li", "table", "h1", "h2", "h3", "h4",
    "h5", "h6", "br", "img", "body", "pre", "blockquote"
};

/*---------------------------------------------------------------------------*/
/* BYTE CLASSES AND NAMES                                                    */
/*---------------------------------------------------------------------------*/

static int is_space(uint8_t c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

static int is_letter(uint8_t c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static int is_quote(uint8_t c)
{
    return c == '"' || c == '\'';
}

/** @brief Whether @p c ends a tag name. */
static int ends_name(uint8_t c)
{
    return is_space(c) || c == '>' || c == '/' || c == '<';
}

/** @brief Whether @p c ends an attribute name. */
static int ends_attribute(uint8_t c)
{
    return ends_name(c) || c == '=';
}

static uint8_t lower(uint8_t c)
{
    return (c >= 'A' && c <= 'Z') ? (uint8_t)(c + ('a' - 'A')) : c;
}

/** @brief Whether the first @p n bytes of @p name spell @p word, any case. */
static int starts_with(const char *name, size_t n, const char *word)
{
    size_t w = strlen(word);

    if (n < w) return 0;
    for (size_t i = 0u; i < w; i++) {
        if (lower((uint8_t)name[i]) != (uint8_t)word[i]) return 0;
    }
    return 1;
}

static int is_name(const char *name, size_t n, const char *word)
{
    return n == strlen(word) && starts_with(name, n, word);
}

static int in_table(const char *name, size_t n, const char *const *table,
                    size_t count)
{
    for (size_t i = 0u; i < count; i++) {
        if (is_name(name, n, table[i])) return 1;
    }
    return 0;
}

/**
 * @brief Whether an attribute is left out of the copy.
 *
 * @param whole  @p name is the whole name; 0 when it is the first
 *               SURFACE_BROWSER_FILTER_HOLD bytes of a longer one, which is
 *               then judged by the data- and aria- prefixes alone
 */
static int attribute_dropped(const char *name, size_t n, int whole)
{
    if (starts_with(name, n, "data-") || starts_with(name, n, "aria-")) return 1;
    if (!whole) return 0;
    if (n >= 5u && starts_with(name, n, "on")) {
        size_t i = 2u;

        while (i < n && is_letter((uint8_t)name[i])) i++;
        if (i == n) return 1;
    }
    return in_table(name, n, dropped_attributes,
                    sizeof dropped_attributes / sizeof dropped_attributes[0]);
}

/*---------------------------------------------------------------------------*/
/* OUTPUT                                                                    */
/*---------------------------------------------------------------------------*/

static void emit(surface_browser_filter_t *f, sink_t *o, uint8_t c)
{
    if (*o->len < o->cap) o->out[(*o->len)++] = c;
    else f->full = 1u;
    f->tail2 = f->tail;
    f->tail = c;
    /* The page view ends a tag it found no '>' for at the next '<'. */
    if (c == '<') f->unended = 0u;
    if (c == '&') f->entity = 1u;
    else if (!is_letter(c) && !(c >= '0' && c <= '9') && c != '#') f->entity = 0u;
}

/**
 * @brief Keep what precedes a dropped construct apart from what follows.
 *
 * The copy before the drop may end in the middle of something the page
 * view reads on into the next bytes: a tag with no '>', a '<' or "</"
 * that was text, a character reference.  There "<!>" takes the dropped
 * construct's place: the view reads it as an empty declaration, which
 * shows nothing and ends whatever came before.
 */
static void seam(surface_browser_filter_t *f, sink_t *o)
{
    if (!f->unended && !f->entity && f->tail != '<' &&
        !(f->tail == '/' && f->tail2 == '<')) {
        return;
    }
    emit(f, o, '<');
    emit(f, o, '!');
    emit(f, o, '>');
}

static void hold(surface_browser_filter_t *f, uint8_t c)
{
    f->held[f->held_len++] = (char)c;
}

static void flush_held(surface_browser_filter_t *f, sink_t *o)
{
    for (uint8_t i = 0u; i < f->held_len; i++) emit(f, o, (uint8_t)f->held[i]);
    f->held_len = 0u;
}

/** @brief Copy the blank run seen inside a tag as one space. */
static void put_gap(surface_browser_filter_t *f, sink_t *o)
{
    if (f->gap) emit(f, o, ' ');
    f->gap = 0u;
}

/*---------------------------------------------------------------------------*/
/* TAGS                                                                      */
/*---------------------------------------------------------------------------*/

static void enter_verbatim(surface_browser_filter_t *f, uint8_t after)
{
    f->state = S_VERBATIM;
    f->after = after;
    f->quote = 0u;
}

static void enter_drop(surface_browser_filter_t *f, uint8_t after)
{
    f->held_len = 0u;
    f->state = S_DROP_TAG;
    f->after = after;
    f->quote = 0u;
    f->slash = 0u;
    f->link = 0u;
    f->link_len = 0u;
}

/*---------------------------------------------------------------------------*/
/* STYLE SHEET LINKS                                                         */
/*---------------------------------------------------------------------------*/

/** @brief Whether @p word is one of the blank-separated words of
 *         @p value, whatever its case. */
static int has_word(const char *value, size_t n, const char *word)
{
    size_t w = strlen(word);

    for (size_t i = 0u; i < n;) {
        size_t start;

        while (i < n && is_space((uint8_t)value[i])) i++;
        start = i;
        while (i < n && !is_space((uint8_t)value[i])) i++;
        if (i - start == w) {
            size_t k = 0u;

            while (k < w && lower((uint8_t)value[start + k]) == (uint8_t)word[k]) k++;
            if (k == w) return 1;
        }
    }
    return 0;
}

/** @brief Whether a media attribute's first item, up to a comma, is
 *         empty, "screen" or "all" and nothing more. */
static int media_is_screen(const char *value, size_t n)
{
    size_t end = 0u;

    while (n > 0u && is_space((uint8_t)value[0])) { value++; n--; }
    while (end < n && value[end] != ',') end++;
    while (end > 0u && is_space((uint8_t)value[end - 1u])) end--;
    return end == 0u || (end == 6u && has_word(value, end, "screen")) ||
           (end == 3u && has_word(value, end, "all"));
}

/**
 * @brief Copy the link element held in link_tag when it names a style
 *        sheet for the screen.
 *
 * Kept: a link whose rel has the word stylesheet and not alternate, whose
 * media, when it has one, is the screen's, and whose href is not empty
 * and has no quote, angle bracket or control byte.  It is copied as
 * SURFACE_BROWSER_FILTER_SHEET, the href, SURFACE_BROWSER_FILTER_SHEET_END.
 */
static void link_done(surface_browser_filter_t *f, sink_t *o)
{
    const char *t = f->link_tag;
    size_t n = f->link_len, i = 0u;
    const char *href = NULL;
    size_t href_len = 0u;
    int sheet = 0, screen = 1, seen_rel = 0, seen_media = 0;

    if (f->link != 1u) return;
    while (i < n) {
        size_t name, name_len, value = 0u, value_len = 0u;

        while (i < n && (is_space((uint8_t)t[i]) || t[i] == '/')) i++;
        name = i;
        while (i < n && !is_space((uint8_t)t[i]) && t[i] != '=' && t[i] != '/') i++;
        name_len = i - name;
        if (name_len == 0u) { i++; continue; }
        while (i < n && is_space((uint8_t)t[i])) i++;
        if (i < n && t[i] == '=') {
            i++;
            while (i < n && is_space((uint8_t)t[i])) i++;
            if (i < n && is_quote((uint8_t)t[i])) {
                char quote = t[i++];

                value = i;
                while (i < n && t[i] != quote) i++;
                value_len = i - value;
                if (i < n) i++;
            } else {
                value = i;
                while (i < n && !is_space((uint8_t)t[i])) i++;
                value_len = i - value;
            }
        }
        /* The first of an attribute written twice is the one a tag has. */
        if (is_name(t + name, name_len, "rel")) {
            if (!seen_rel) {
                sheet = has_word(t + value, value_len, "stylesheet") &&
                        !has_word(t + value, value_len, "alternate");
            }
            seen_rel = 1;
        } else if (is_name(t + name, name_len, "href")) {
            if (href == NULL) {
                href = t + value;
                href_len = value_len;
            }
        } else if (is_name(t + name, name_len, "media")) {
            if (!seen_media) screen = media_is_screen(t + value, value_len);
            seen_media = 1;
        }
    }
    if (!sheet || !screen || href_len == 0u) return;
    for (i = 0u; i < href_len; i++) {
        uint8_t c = (uint8_t)href[i];

        if (c < 0x20u || c == 0x7fu || c == '"' || c == '\'' || c == '<' || c == '>') return;
    }
    for (const char *p = SURFACE_BROWSER_FILTER_SHEET; *p != '\0'; p++) emit(f, o, (uint8_t)*p);
    for (i = 0u; i < href_len; i++) emit(f, o, (uint8_t)href[i]);
    for (const char *p = SURFACE_BROWSER_FILTER_SHEET_END; *p != '\0'; p++) emit(f, o, (uint8_t)*p);
}

/** @brief Continue after the '>' of a tag, by what the tag opened. */
static void tag_done(surface_browser_filter_t *f)
{
    f->match = 0u;
    f->held_len = 0u;
    switch (f->after) {
    case AFTER_SCRIPT:
        f->raw = RAW_SCRIPT;
        f->state = S_RAW;
        break;
    case AFTER_STYLE:
        f->raw = RAW_STYLE;
        f->style_len = 0u;
        f->state = S_RAW;
        break;
    case AFTER_TITLE:
        f->raw = RAW_TITLE;
        f->state = S_RAW;
        break;
    case AFTER_SUBTREE:
        /* <svg ... /> has no content. */
        if (f->subtree == SUB_SVG && f->slash) {
            f->subtree = SUB_NONE;
            f->state = S_TEXT;
        } else {
            f->depth = 1u;
            f->state = S_SUB_TEXT;
        }
        break;
    case AFTER_SUB_TEXT:
        f->state = S_SUB_TEXT;
        break;
    default:
        f->state = S_TEXT;
        break;
    }
}

/** @brief Continue at a '<' that ended the tag being read before its '>'.
 *  The page view ignores such a tag, so it opens nothing. */
static void tag_broken(surface_browser_filter_t *f)
{
    if (f->after == AFTER_SUB_TEXT) {
        f->state = S_SUB_TEXT;
    } else {
        if (f->after == AFTER_SUBTREE) f->subtree = SUB_NONE;
        if (f->state != S_DROP_TAG) f->unended = 1u;
        f->state = S_TEXT;
    }
    f->quote = 0u;
}

/** @brief Choose how the tag whose opening is held is read; the byte that
 *  ended its name is read next in the chosen state. */
static void classify_tag(surface_browser_filter_t *f, sink_t *o)
{
    int close = f->held[1] == '/';
    const char *name = f->held + 1 + close;
    size_t n = (size_t)f->held_len - 1u - (size_t)close;

    if (!close) {
        if (is_name(name, n, "script")) {
            seam(f, o);
            enter_drop(f, AFTER_SCRIPT);
            return;
        }
        if (is_name(name, n, "svg") || is_name(name, n, "template")) {
            seam(f, o);
            f->subtree = is_name(name, n, "svg") ? SUB_SVG : SUB_TEMPLATE;
            enter_drop(f, AFTER_SUBTREE);
            return;
        }
        if (is_name(name, n, "meta") || is_name(name, n, "link") ||
            is_name(name, n, "base")) {
            int link = is_name(name, n, "link");

            seam(f, o);
            enter_drop(f, AFTER_TEXT);
            f->link = (uint8_t)link;
            return;
        }
        if (is_name(name, n, "style")) {
            f->style_mark = *o->len;
            f->style_tail[0] = f->tail;
            f->style_tail[1] = f->tail2;
            f->style_tail[2] = f->entity;
            f->style_tail[3] = f->unended;
            flush_held(f, o);
            enter_verbatim(f, AFTER_STYLE);
            return;
        }
        if (is_name(name, n, "title")) {
            flush_held(f, o);
            enter_verbatim(f, AFTER_TITLE);
            return;
        }
    }
    flush_held(f, o);
    f->state = S_GAP;
    f->after = AFTER_TEXT;
    f->gap = 0u;
    f->quote = 0u;
}

/** @brief Continue after an attribute name ended at @p c.
 *  @return 1 when @p c is consumed. */
static int attribute_named(surface_browser_filter_t *f, sink_t *o, uint8_t c)
{
    if (c == '=') {
        if (!f->drop) emit(f, o, c);
        f->state = S_ATTR_EQ;
        return 1;
    }
    if (is_space(c)) {
        f->state = S_ATTR_AFTER;
        return 1;
    }
    f->state = S_GAP;
    return 0;
}

/*---------------------------------------------------------------------------*/
/* RAW ELEMENTS                                                              */
/*---------------------------------------------------------------------------*/

/** @brief Take @p n content bytes of the raw element being read. */
static void raw_content(surface_browser_filter_t *f, sink_t *o,
                        const char *bytes, size_t n)
{
    for (size_t i = 0u; i < n; i++) {
        if (f->raw == RAW_TITLE) {
            emit(f, o, (uint8_t)bytes[i]);
        } else if (f->raw == RAW_STYLE) {
            f->style_len++;
            if (f->style_len > SURFACE_BROWSER_FILTER_STYLE_MAX - f->style_used) {
                /* The page view leaves this sheet out: so does the copy. */
                *o->len = f->style_mark;
                f->tail = f->style_tail[0];
                f->tail2 = f->style_tail[1];
                f->entity = f->style_tail[2];
                f->unended = f->style_tail[3];
                f->raw = RAW_STYLE_DROP;
                seam(f, o);
            } else {
                emit(f, o, (uint8_t)bytes[i]);
            }
        }
    }
}

/** @return 1 when @p c is consumed. */
static int raw_step(surface_browser_filter_t *f, sink_t *o, uint8_t c)
{
    const char *end = f->raw == RAW_SCRIPT ? "</script"
                    : f->raw == RAW_TITLE ? "</title" : "</style";
    size_t end_len = strlen(end);

    if (f->match == end_len && ends_name(c)) {
        if (f->raw == RAW_SCRIPT || f->raw == RAW_STYLE_DROP) {
            enter_drop(f, AFTER_TEXT);
        } else {
            if (f->raw == RAW_STYLE) f->style_used += f->style_len;
            f->held_len = f->match;
            flush_held(f, o);
            enter_verbatim(f, AFTER_TEXT);
        }
        f->match = 0u;
        return 0;
    }
    if (f->match < end_len && lower(c) == (uint8_t)end[f->match]) {
        f->held[f->match++] = (char)c;
        return 1;
    }
    if (f->match) {
        size_t n = f->match;

        f->match = 0u;
        raw_content(f, o, f->held, n);
    }
    if (c == '<') {
        f->held[0] = (char)c;
        f->match = 1u;
    } else {
        char one = (char)c;

        raw_content(f, o, &one, 1u);
    }
    return 1;
}

/*---------------------------------------------------------------------------*/
/* DROPPED SUBTREES                                                          */
/*---------------------------------------------------------------------------*/

/** @brief Act on a tag name read inside a dropped subtree; the byte that
 *  ended the name is read next in the chosen state. */
static void subtree_tag(surface_browser_filter_t *f)
{
    int close = f->held[1] == '/';
    const char *name = f->held + 1 + close;
    size_t n = (size_t)f->held_len - 1u - (size_t)close;
    const char *own = f->subtree == SUB_SVG ? "svg" : "template";

    if (is_name(name, n, own)) {
        if (!close) {
            if (f->depth < UINT16_MAX) f->depth++;
        } else if (--f->depth == 0u) {
            f->subtree = SUB_NONE;
            enter_drop(f, AFTER_TEXT);
            return;
        }
    } else if (!close && f->subtree == SUB_SVG &&
               in_table(name, n, svg_breakers,
                        sizeof svg_breakers / sizeof svg_breakers[0])) {
        /* An HTML tag: the svg element was left open, and the page goes on. */
        f->subtree = SUB_NONE;
        f->depth = 0u;
        f->state = S_NAME;
        return;
    }
    enter_drop(f, AFTER_SUB_TEXT);
}

/*---------------------------------------------------------------------------*/
/* THE READER                                                                */
/*---------------------------------------------------------------------------*/

/** @brief Read one source byte.  @return 1 when @p c is consumed; 0 when
 *  the state changed and @p c is to be read again. */
static int step(surface_browser_filter_t *f, sink_t *o, uint8_t c)
{
    switch (f->state) {
    case S_TEXT:
        if (c == '<') {
            f->held_len = 0u;
            hold(f, c);
            f->state = S_LT;
        } else {
            emit(f, o, c);
        }
        return 1;

    case S_LT:
        if (is_letter(c)) { hold(f, c); f->state = S_NAME; return 1; }
        if (c == '/') { hold(f, c); f->state = S_LT_SLASH; return 1; }
        if (c == '!') { hold(f, c); f->state = S_BANG; return 1; }
        flush_held(f, o);
        f->state = S_TEXT;
        return 0;

    case S_LT_SLASH:
        if (is_letter(c)) { hold(f, c); f->state = S_NAME; return 1; }
        flush_held(f, o);
        f->state = S_TEXT;
        return 0;

    case S_BANG:
        if (c == '-') { hold(f, c); f->state = S_BANG_DASH; return 1; }
        flush_held(f, o);
        enter_verbatim(f, AFTER_TEXT);
        return 0;

    case S_BANG_DASH:
        if (c == '-') {
            f->held_len = 0u;
            f->match = 0u;
            seam(f, o);
            f->state = S_COMMENT;
            return 1;
        }
        flush_held(f, o);
        enter_verbatim(f, AFTER_TEXT);
        return 0;

    case S_NAME:
        if (ends_name(c)) {
            classify_tag(f, o);
            return 0;
        }
        if (f->held_len < SURFACE_BROWSER_FILTER_HOLD) {
            hold(f, c);
            return 1;
        }
        /* No tag read specially has a name this long. */
        flush_held(f, o);
        emit(f, o, c);
        f->state = S_NAME_LONG;
        return 1;

    case S_NAME_LONG:
        if (!ends_name(c)) { emit(f, o, c); return 1; }
        f->state = S_GAP;
        f->after = AFTER_TEXT;
        f->gap = 0u;
        return 0;

    case S_GAP:
        if (is_space(c)) { f->gap = 1u; return 1; }
        if (c == '>') {
            emit(f, o, c);
            f->gap = 0u;
            f->state = S_TEXT;
            return 1;
        }
        if (c == '<') {
            f->gap = 0u;
            f->unended = 1u;
            f->state = S_TEXT;
            return 0;
        }
        if (c == '/') { put_gap(f, o); emit(f, o, c); return 1; }
        if (is_quote(c) || c == '=') {
            /* Not where an attribute starts: copy the rest of the tag as
             * it is, so that it ends where it ended in the source. */
            put_gap(f, o);
            enter_verbatim(f, AFTER_TEXT);
            return 0;
        }
        f->held_len = 0u;
        hold(f, c);
        f->state = S_ATTR_NAME;
        return 1;

    case S_ATTR_NAME:
        if (is_quote(c)) {
            put_gap(f, o);
            flush_held(f, o);
            enter_verbatim(f, AFTER_TEXT);
            return 0;
        }
        if (!ends_attribute(c)) {
            if (f->held_len < SURFACE_BROWSER_FILTER_HOLD) {
                hold(f, c);
                return 1;
            }
            f->drop = (uint8_t)attribute_dropped(f->held, f->held_len, 0);
            if (!f->drop) {
                put_gap(f, o);
                flush_held(f, o);
                emit(f, o, c);
            } else {
                f->gap = 1u;
            }
            f->held_len = 0u;
            f->state = S_ATTR_LONG;
            return 1;
        }
        f->drop = (uint8_t)attribute_dropped(f->held, f->held_len, 1);
        if (!f->drop) {
            put_gap(f, o);
            flush_held(f, o);
        } else {
            /* What follows a dropped attribute stays apart from what
             * precedes it. */
            f->gap = 1u;
        }
        f->held_len = 0u;
        return attribute_named(f, o, c);

    case S_ATTR_LONG:
        if (is_quote(c)) {
            put_gap(f, o);
            enter_verbatim(f, AFTER_TEXT);
            return 0;
        }
        if (!ends_attribute(c)) {
            if (!f->drop) emit(f, o, c);
            return 1;
        }
        return attribute_named(f, o, c);

    case S_ATTR_AFTER:
        if (is_space(c)) return 1;
        if (c == '=') {
            if (!f->drop) emit(f, o, c);
            f->state = S_ATTR_EQ;
            return 1;
        }
        f->gap = 1u;
        f->state = S_GAP;
        return 0;

    case S_ATTR_EQ:
        if (is_space(c)) return 1;
        if (is_quote(c)) {
            f->quote = c;
            if (!f->drop) emit(f, o, c);
            f->state = S_ATTR_QUOTED;
            return 1;
        }
        f->state = (c == '>' || c == '<') ? S_GAP : S_ATTR_BARE;
        return 0;

    case S_ATTR_QUOTED:
        if (!f->drop) emit(f, o, c);
        if (c == f->quote) {
            f->quote = 0u;
            f->state = S_GAP;
        }
        return 1;

    case S_ATTR_BARE:
        if (is_space(c) || c == '>' || c == '<') {
            f->state = S_GAP;
            return 0;
        }
        if (is_quote(c)) {
            /* The page view opens a quote here when it bounds the tag: the
             * quote is copied, also from a dropped value, and the rest of
             * the tag with it. */
            put_gap(f, o);
            enter_verbatim(f, AFTER_TEXT);
            return 0;
        }
        if (!f->drop) emit(f, o, c);
        return 1;

    case S_VERBATIM:
        if (f->quote) {
            emit(f, o, c);
            if (c == f->quote) f->quote = 0u;
            return 1;
        }
        if (c == '<') { tag_broken(f); return 0; }
        emit(f, o, c);
        if (is_quote(c)) f->quote = c;
        else if (c == '>') tag_done(f);
        return 1;

    case S_DROP_TAG:
        if (f->link == 1u && !(c == '>' && !f->quote) && !(c == '<' && !f->quote)) {
            if (f->link_len < SURFACE_BROWSER_FILTER_LINK_MAX) {
                f->link_tag[f->link_len++] = (char)c;
            } else {
                f->link = 2u;
            }
        }
        if (f->quote) {
            if (c == f->quote) f->quote = 0u;
            f->slash = 0u;
            return 1;
        }
        if (c == '<') { f->link = 0u; tag_broken(f); return 0; }
        if (is_quote(c)) { f->quote = c; f->slash = 0u; }
        else if (c == '>') {
            link_done(f, o);
            f->link = 0u;
            tag_done(f);
        }
        else if (!is_space(c)) f->slash = (uint8_t)(c == '/');
        return 1;

    case S_COMMENT:
        /* The comment ends at the first "-->" after its opening. */
        if (c == '-') {
            if (f->match < 2u) f->match++;
        } else if (c == '>' && f->match == 2u) {
            f->match = 0u;
            f->state = S_TEXT;
        } else {
            f->match = 0u;
        }
        return 1;

    case S_RAW:
        return raw_step(f, o, c);

    case S_SUB_TEXT:
        if (c == '<') {
            f->held_len = 0u;
            hold(f, c);
            f->state = S_SUB_LT;
        }
        return 1;

    case S_SUB_LT:
        if (is_letter(c)) { hold(f, c); f->state = S_SUB_NAME; return 1; }
        if (c == '/' && f->held_len == 1u) { hold(f, c); return 1; }
        f->held_len = 0u;
        f->state = S_SUB_TEXT;
        return 0;

    default: /* S_SUB_NAME */
        if (ends_name(c)) {
            subtree_tag(f);
            return 0;
        }
        if (f->held_len < SURFACE_BROWSER_FILTER_HOLD) {
            hold(f, c);
        } else {
            enter_drop(f, AFTER_SUB_TEXT);
        }
        return 1;
    }
}

/*---------------------------------------------------------------------------*/
/* PUBLIC API                                                                */
/*---------------------------------------------------------------------------*/

void surface_browser_filter_init(surface_browser_filter_t *f)
{
    if (f != NULL) memset(f, 0, sizeof *f);
}

size_t surface_browser_filter_feed(surface_browser_filter_t *f,
                                   const uint8_t *data, size_t len,
                                   uint8_t *out, uint32_t *out_len,
                                   uint32_t out_cap)
{
    sink_t o = { out, out_len, out_cap };
    size_t i = 0u;

    if (f == NULL || data == NULL || out == NULL || out_len == NULL) return 0u;
    while (i < len && !f->full) {
        if (step(f, &o, data[i])) i++;
    }
    return i;
}

void surface_browser_filter_end(surface_browser_filter_t *f,
                                uint8_t *out, uint32_t *out_len,
                                uint32_t out_cap)
{
    sink_t o = { out, out_len, out_cap };

    if (f == NULL || out == NULL || out_len == NULL) return;
    switch (f->state) {
    case S_LT: case S_LT_SLASH: case S_BANG: case S_BANG_DASH: case S_NAME:
        flush_held(f, &o);
        break;
    case S_ATTR_NAME:
        if (!attribute_dropped(f->held, f->held_len, 1)) {
            put_gap(f, &o);
            flush_held(f, &o);
        }
        break;
    case S_RAW:
        if (f->match) {
            size_t n = f->match;

            f->match = 0u;
            raw_content(f, &o, f->held, n);
        }
        break;
    default:
        break;
    }
    f->held_len = 0u;
    f->state = S_TEXT;
}
