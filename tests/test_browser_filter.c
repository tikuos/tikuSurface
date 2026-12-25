/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_browser_filter.c - HTML reduction tests
 *
 * Checks what the filter leaves out and what it copies, that the result
 * does not depend on how the source is split between calls, that it is
 * never longer than the source, and that the page view shows the same
 * text and links for a source and its reduced form.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "browser_filter.h"
#include "tiku_doc.h"
#include "tiku_html_view.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

static int checks, failures;

#define CHECK(c) do { \
    checks++; \
    if (!(c)) { failures++; printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } \
} while (0)

_Static_assert(SURFACE_BROWSER_FILTER_STYLE_MAX == TIKU_DOC_CSS_BYTES_MAX,
               "the filter's style limit is the page view's");

/** @brief Reduce @p n bytes of @p src, fed @p piece bytes at a time, into
 *  a buffer of exactly the source's length.  @return the result,
 *  NUL-terminated, to free; its length in @p out_len. */
static char *reduce_n(const char *src, size_t n, size_t piece, uint32_t *out_len)
{
    surface_browser_filter_t f;
    uint8_t *out = malloc(n + 1u);
    uint32_t len = 0u;
    size_t at = 0u;

    surface_browser_filter_init(&f);
    while (at < n) {
        size_t take = n - at < piece ? n - at : piece;
        /* The source bytes are copied out, so that a read past a piece is
         * a read past its allocation. */
        uint8_t *in = malloc(take);

        memcpy(in, src + at, take);
        CHECK(surface_browser_filter_feed(&f, in, take, out, &len, (uint32_t)n) == take);
        free(in);
        at += take;
    }
    surface_browser_filter_end(&f, out, &len, (uint32_t)n);
    CHECK(len <= n);
    out[len] = '\0';
    if (out_len) *out_len = len;
    return (char *)out;
}

static char *reduce(const char *src)
{
    return reduce_n(src, strlen(src), strlen(src) ? strlen(src) : 1u, NULL);
}

/** @brief Whether @p src reduces to @p want, whole and in pieces of 1, 2,
 *  3, 7 and 64 bytes. */
static int reduces_to(const char *src, const char *want)
{
    static const size_t pieces[] = { 0u, 1u, 2u, 3u, 7u, 64u };
    int ok = 1;

    for (size_t i = 0u; i < sizeof pieces / sizeof pieces[0]; i++) {
        size_t piece = pieces[i] ? pieces[i] : strlen(src) + 1u;
        char *got = reduce_n(src, strlen(src), piece, NULL);

        if (strcmp(got, want) != 0) {
            if (ok) printf("  source  [%s]\n  want    [%s]\n  got     [%s] in pieces of %zu\n",
                           src, want, got, piece);
            ok = 0;
        }
        free(got);
    }
    return ok;
}

static int unchanged(const char *src)
{
    return reduces_to(src, src);
}

/** @brief What the page view shows of @p html: its text, block count and
 *  the addresses of its links, as one string to free. */
static char *shown(const char *html)
{
    tiku_html_view_t view;
    tiku_html_options_t o;
    size_t cap, pos;
    char *out;

    memset(&o, 0, sizeof o);
    tiku_html_view_init(&view, &o);
    if (!tiku_html_view_load(&view, html, NULL)) return strdup("(refused)");
    cap = (size_t)view.length + 64u;
    for (int i = 0; i < tiku_doc_link_count(view.doc); i++) {
        const char *href = tiku_doc_link_href(view.doc, i);

        cap += (href ? strlen(href) : 0u) + 2u;
    }
    out = malloc(cap);
    pos = (size_t)snprintf(out, cap, "%d blocks, %d links\n", view.doc->nblock,
                           tiku_doc_link_count(view.doc));
    memcpy(out + pos, view.text, (size_t)view.length);
    pos += (size_t)view.length;
    for (int i = 0; i < tiku_doc_link_count(view.doc); i++) {
        const char *href = tiku_doc_link_href(view.doc, i);

        pos += (size_t)snprintf(out + pos, cap - pos, "\n%s", href ? href : "");
    }
    out[pos] = '\0';
    tiku_html_view_free(&view);
    return out;
}

/** @brief Whether the page view shows @p src and its reduced form alike. */
static int shows_alike(const char *src)
{
    char *reduced = reduce(src);
    char *a = shown(src), *b = shown(reduced);
    int same = strcmp(a, b) == 0;

    if (!same) printf("  source  [%s]\n  reduced [%s]\n  shows   [%s]\n  against [%s]\n",
                      src, reduced, a, b);
    free(a);
    free(b);
    free(reduced);
    return same;
}

/** @brief A source of @p n bytes of @p unit repeated, to free. */
static char *repeated(const char *before, const char *unit, size_t n, const char *after)
{
    size_t b = strlen(before), u = strlen(unit), a = strlen(after);
    char *s = malloc(b + n + a + 1u);

    memcpy(s, before, b);
    for (size_t i = 0u; i < n; i++) s[b + i] = unit[i % u];
    memcpy(s + b + n, after, a + 1u);
    return s;
}

/*---------------------------------------------------------------------------*/
/* TESTS                                                                     */
/*---------------------------------------------------------------------------*/

static void test_text(void)
{
    CHECK(unchanged(""));
    CHECK(unchanged("plain text, 2 < 3 and 4 > 1"));
    CHECK(unchanged("a <3 b </ c <> d << e <"));
    CHECK(unchanged("<p>one</p>\n<p>two &amp; three</p>"));
    CHECK(unchanged("<pre>  a\n\tb   c\n</pre>"));
    CHECK(unchanged("<!DOCTYPE html><html><body>x</body></html>"));
    CHECK(unchanged("<!-x>y"));
    CHECK(unchanged("<!x \"a>b\" c>y"));
    /* A tag left open at the end of the source is copied as it stands. */
    CHECK(unchanged("text <p"));
    CHECK(unchanged("text </"));
    CHECK(unchanged("text <!-"));
    CHECK(unchanged("text <a href=\"x"));
}

static void test_scripts(void)
{
    CHECK(reduces_to("a<script>var x = \"</p>\"; if (a<b) c();</script>b", "ab"));
    CHECK(reduces_to("a<SCRIPT SRC=x.js></SCRIPT>b", "ab"));
    CHECK(reduces_to("a<script type=\"a>b\">x</script>b", "ab"));
    /* The element ends at its own closing name, followed by its end. */
    CHECK(reduces_to("a<script>x</scriptx>y</script >b", "ab"));
    CHECK(reduces_to("a<script>x</scrip</script\n>b", "ab"));
    CHECK(reduces_to("a<script>x<</script>b", "ab"));
    CHECK(reduces_to("a<script>never closed <p>text</p>", "a"));
    CHECK(reduces_to("a<script src=x/>b</script>c", "ac"));
    /* A script tag that ends at the next '<' opens nothing. */
    CHECK(reduces_to("a<script <b>x</b>", "a<b>x</b>"));
    CHECK(unchanged("a</script>b"));
    CHECK(unchanged("<scripts>x</scripts>"));
}

static void test_comments(void)
{
    CHECK(reduces_to("a<!-- x -->b", "ab"));
    CHECK(reduces_to("a<!---->b", "ab"));
    CHECK(reduces_to("a<!-- <p>x</p> <script> -->b", "ab"));
    CHECK(reduces_to("a<!-- x -- y - > z --->b", "ab"));
    /* The end is looked for after the opening's own dashes. */
    CHECK(reduces_to("a<!-->b-->c", "ac"));
    CHECK(reduces_to("a<!--->b-->c", "ac"));
    CHECK(reduces_to("a<!-- never closed <p>x</p>", "a"));
}

static void test_raw_elements(void)
{
    char *big, *got;

    /* A title's content is not read as markup. */
    CHECK(reduces_to("<title>a <!-- b <script> c</title>d<!-- e -->f",
                     "<title>a <!-- b <script> c</title>df"));
    CHECK(unchanged("<title>t</titlex> <b></title >x"));

    CHECK(unchanged("<style>p { color: red }</style><p>x</p>"));
    CHECK(unchanged("<STYLE media=\"a>b\">p>b{}</STYLE>x"));
    CHECK(unchanged("<style>a</styl b</style\n>x"));
    CHECK(unchanged("<style>never closed p{}"));
    /* A style tag that ends at the next '<' opens nothing. */
    CHECK(reduces_to("<style <b data-x=1>y</b>", "<style <b>y</b>"));

    /* A sheet of the whole limit is copied; one byte more and it is left
     * out with its tags. */
    big = repeated("a<style>", "p{} ", SURFACE_BROWSER_FILTER_STYLE_MAX, "</style>b");
    CHECK(unchanged(big));
    free(big);
    big = repeated("a<style>", "p{} ", SURFACE_BROWSER_FILTER_STYLE_MAX + 1u, "</style>b");
    CHECK(reduces_to(big, "ab"));
    free(big);
    big = repeated("a<style>", "p{} ", SURFACE_BROWSER_FILTER_STYLE_MAX + 1u, "");
    CHECK(reduces_to(big, "a"));
    free(big);

    /* A sheet left out takes none of the limit: the next that fits stays. */
    big = repeated("a<style>", "p{} ", SURFACE_BROWSER_FILTER_STYLE_MAX + 9u,
                   "</style>b<style>i{}</style>c");
    CHECK(reduces_to(big, "ab<style>i{}</style>c"));
    free(big);

    /* A copied sheet takes its length: 20000 bytes leave room for 12768. */
    big = repeated("<style>", "p{} ", 20000u, "</style>");
    {
        char *second = repeated("<style>", "q{} ", 12768u, "</style>z");
        char *both = malloc(strlen(big) + strlen(second) + 1u);

        strcpy(both, big);
        strcat(both, second);
        CHECK(unchanged(both));
        free(both);
        free(second);
        second = repeated("<style>", "q{} ", 12769u, "</style>z");
        both = malloc(strlen(big) + strlen(second) + 1u);
        strcpy(both, big);
        strcat(both, second);
        got = reduce(both);
        CHECK(strlen(got) == strlen(big) + 1u && got[strlen(big)] == 'z');
        CHECK(memcmp(got, big, strlen(big)) == 0);
        free(got);
        free(both);
        free(second);
    }
    free(big);
}

static void test_subtrees(void)
{
    CHECK(reduces_to("a<svg viewBox=\"0 0 1 1\"><path d=\"M0 0\"/><title>x</title>"
                     "<text>t</text></svg>b", "ab"));
    CHECK(reduces_to("a<SVG><g><svg><circle/></svg><text>t</text></g></Svg>b", "ab"));
    CHECK(reduces_to("a<svg width=1 />b<svg/>c", "abc"));
    CHECK(reduces_to("a<svg a=\"1>2\" b='</svg>'><g c=\"</svg>\"/></svg>b", "ab"));
    CHECK(reduces_to("a<svg><svgx></svgx></svg>b", "ab"));
    CHECK(reduces_to("a<svg><verylongelementnameofthirtybytes x=1></svg>b", "ab"));
    CHECK(reduces_to("a<svg><g>never closed", "a"));
    /* An HTML tag ends an svg element left open. */
    CHECK(reduces_to("a<svg><path d=\"M0\"><p data-x=1 id=k>t</p>",
                     "a<p id=k>t</p>"));
    CHECK(reduces_to("a<svg><g><div>t</div><script>x</script>u",
                     "a<div>t</div>u"));
    CHECK(reduces_to("a<svg></p></div>b</svg>c", "ac"));
    /* An svg tag that ends at the next '<' opens nothing. */
    CHECK(reduces_to("a<svg <b>x</b>", "a<b>x</b>"));

    CHECK(reduces_to("a<template><p>x</p><template>y</template>z</template>b", "ab"));
    CHECK(reduces_to("a<template/><p>x</p></template>b", "ab"));
    CHECK(unchanged("a</svg>b</template>c"));
}

static void test_void_tags(void)
{
    CHECK(reduces_to("<meta charset=utf-8><link rel=\"a\" href=\"b>c\">"
                     "<base href=\"/\">t", "t"));
    CHECK(reduces_to("a<META name=x content=\"<y>\"/>b<link>c</link>d", "abc</link>d"));
    CHECK(reduces_to("a<meta <b>x</b>", "a<b>x</b>"));
    CHECK(unchanged("<metadata>x</metadata><links>y</links>"));
}

/** @brief A style sheet link as the filter copies it. */
#define SHEET(href) SURFACE_BROWSER_FILTER_SHEET href SURFACE_BROWSER_FILTER_SHEET_END

static void test_sheet_links(void)
{
    static char tag[1024];
    size_t n;

    CHECK(strcmp(SHEET("a.css"), "<link href=\"a.css\">") == 0);
    /* A link to a style sheet is copied in one form, whatever its own. */
    CHECK(reduces_to("a<link rel=\"stylesheet\" href=\"/a.css\">b", "a" SHEET("/a.css") "b"));
    CHECK(reduces_to("<LINK REL=StyleSheet HREF=a.css>", SHEET("a.css")));
    CHECK(reduces_to("<link href='a.css' type='text/css' rel='stylesheet' />", SHEET("a.css")));
    CHECK(reduces_to("<link rel=stylesheet href=a.css/>", SHEET("a.css/")));
    CHECK(reduces_to("<link\n rel = \"stylesheet\"\n\thref = \"a.css\"\n>", SHEET("a.css")));
    CHECK(reduces_to("<link rel=\"preload stylesheet\" href=\"a.css?v=1&amp;w=2\">",
                     SHEET("a.css?v=1&amp;w=2")));
    CHECK(reduces_to("<link rel=stylesheet href=\"a b.css\">", SHEET("a b.css")));
    CHECK(reduces_to("<link rel=stylesheet integrity=\"sha-x\" crossorigin href=a.css "
                     "onload=\"x('<y>')\">", SHEET("a.css")));
    /* The first of an attribute written twice is the one read. */
    CHECK(reduces_to("<link rel=stylesheet rel=icon href=a.css href=b.css>", SHEET("a.css")));
    CHECK(reduces_to("<link rel=icon rel=stylesheet href=a.css>t", "t"));
    CHECK(reduces_to("<link rel=stylesheet href=\"\" href=b.css>t", "t"));
    CHECK(reduces_to("<link rel=stylesheet media=print media=screen href=a.css>t", "t"));
    CHECK(reduces_to("<link rel=stylesheet media=screen media=print href=a.css>", SHEET("a.css")));

    /* Other links, and sheets for another medium, are left out. */
    CHECK(reduces_to("<link rel=icon href=a.ico>t", "t"));
    CHECK(reduces_to("<link href=a.css>t", "t"));
    CHECK(reduces_to("<link rel=\"alternate stylesheet\" href=a.css>t", "t"));
    CHECK(reduces_to("<link rel=\"preload\" as=\"style\" href=a.css>t", "t"));
    CHECK(reduces_to("<link rel=\"stylesheets\" href=a.css>t", "t"));
    CHECK(reduces_to("<link rel=\"my-stylesheet\" href=a.css>t", "t"));
    CHECK(reduces_to("<link rel=stylesheet>t", "t"));
    CHECK(reduces_to("<link rel=stylesheet href=\"\">t", "t"));
    CHECK(reduces_to("<link rel=stylesheet href>t", "t"));
    CHECK(reduces_to("<link rel=stylesheet media=print href=a.css>t", "t"));
    CHECK(reduces_to("<link rel=stylesheet media=\"screen and (min-width:900px)\" href=a.css>t", "t"));
    CHECK(reduces_to("<link rel=stylesheet media=\"print, screen\" href=a.css>t", "t"));
    CHECK(reduces_to("<link rel=stylesheet media=\"allscreen\" href=a.css>t", "t"));
    CHECK(reduces_to("<link rel=stylesheet media=screen href=a.css>", SHEET("a.css")));
    CHECK(reduces_to("<link rel=stylesheet media=\" ALL \" href=a.css>", SHEET("a.css")));
    CHECK(reduces_to("<link rel=stylesheet media=\"Screen, print\" href=a.css>", SHEET("a.css")));
    CHECK(reduces_to("<link rel=stylesheet media=\"\" href=a.css>", SHEET("a.css")));

    /* An address that could end the copied tag, or hold a control byte,
     * is left out. */
    CHECK(reduces_to("<link rel=stylesheet href='a\".css'>t", "t"));
    CHECK(reduces_to("<link rel=stylesheet href=\"a'.css\">t", "t"));
    CHECK(reduces_to("<link rel=stylesheet href=\"a<b.css\">t", "t"));
    CHECK(reduces_to("<link rel=stylesheet href=\"a>b.css\">t", "t"));
    CHECK(reduces_to("<link rel=stylesheet href=\"a\tb.css\">t", "t"));
    CHECK(reduces_to("<link rel=stylesheet href=\"a\x7f.css\">t", "t"));

    /* A tag with no '>' opens nothing, as the page view reads it. */
    CHECK(reduces_to("a<link rel=stylesheet href=a.css <p>x", "a<p>x"));
    CHECK(reduces_to("a<link rel=stylesheet href=a.css", "a"));
    /* The copy stays apart from what precedes it. */
    CHECK(reduces_to("&am<link rel=stylesheet href=a.css>p;", "&am<!>" SHEET("a.css") "p;"));
    CHECK(reduces_to("<a href=x <link rel=stylesheet href=a.css>t", "<a href=x<!>" SHEET("a.css") "t"));
    CHECK(unchanged("<links href=a.css>"));
    /* The shortest link to a sheet is longer than its copy and a seam. */
    CHECK(strlen("<link rel=stylesheet href=a>") >= strlen("<!>" SHEET("a")));

    /* A link's attributes are read to SURFACE_BROWSER_FILTER_LINK_MAX bytes. */
    n = (size_t)snprintf(tag, sizeof tag, "<link rel=stylesheet href=a.css title=\"");
    while (n < strlen("<link") + SURFACE_BROWSER_FILTER_LINK_MAX - 1u) tag[n++] = 'x';
    memcpy(tag + n, "\">t", 4u);
    CHECK(strlen(tag) == strlen("<link") + SURFACE_BROWSER_FILTER_LINK_MAX + strlen(">t"));
    CHECK(reduces_to(tag, SHEET("a.css") "t"));
    memcpy(tag + n, "x\">t", 5u);
    CHECK(reduces_to(tag, "t"));
    /* The link after one too long is read from its own start. */
    memcpy(tag + n, "x\"><link rel=stylesheet href=b.css>", 36u);
    CHECK(reduces_to(tag, SHEET("b.css")));

    /* Each link is its own: two sheets, a link between them left out. */
    CHECK(reduces_to("<link rel=stylesheet href=a.css><link rel=icon href=i.ico>"
                     "<link href=b.css rel=stylesheet>",
                     SHEET("a.css") SHEET("b.css")));
    /* The page view shows nothing for a link, kept or not. */
    {
        char *kept = reduce("<p>a</p><link rel=stylesheet href=a.css><p>b</p>");
        char *one = shown(kept), *two = shown("<p>a</p><p>b</p>");

        CHECK(strcmp(one, two) == 0);
        free(kept);
        free(one);
        free(two);
    }
}

static void test_attributes(void)
{
    CHECK(reduces_to("<a href=\"x\" data-id=\"5\" class=c onclick=\"f()\" title='t' "
                     "aria-label=\"l\">t</a>", "<a href=\"x\" class=c>t</a>"));
    CHECK(reduces_to("<a DATA-X=1 OnClick=f HREF=x Title=y>", "<a HREF=x>"));
    /* A name longer than the filter holds is judged by its prefix alone. */
    CHECK(unchanged("<p onabcdefghijklmnopqrstuvwxyz-x=1 titleabcdefghijklmnopqrstuvwxyz=2>t</p>"));
    CHECK(reduces_to("<p data-abcdefghijklmnopqrstuvwxyz=1 aria-abcdefghijklmnopqrstuvwxyz=2 id=k>",
                     "<p id=k>"));
    /* What follows a dropped attribute stays apart from what precedes it. */
    CHECK(reduces_to("<a data-x=\"1\"href=\"y\">", "<a href=\"y\">"));
    CHECK(reduces_to("<a id=\"k\"data-x=\"1\"href=\"y\">", "<a id=\"k\" href=\"y\">"));
    CHECK(reduces_to("<div itemscope id=a>", "<div id=a>"));
    CHECK(reduces_to("<div id=a itemscope>", "<div id=a>"));
    CHECK(reduces_to("<div itemscope>", "<div>"));
    CHECK(reduces_to("<a title = \"t\" href = 'x' rel\n=\ty>", "<a href='x'>"));
    CHECK(reduces_to("<a title= href=x>", "<a>"));
    CHECK(reduces_to("<a href= title=x>", "<a href=title=x>"));
    CHECK(reduces_to("<a title=\"a>b<c\" href=\"d>e<f\">t", "<a href=\"d>e<f\">t"));
    CHECK(reduces_to("<img src=a.png srcset=\"a 1x, b 2x\" sizes=10 loading=lazy "
                     "alt='x' width=3 height=4>",
                     "<img src=a.png alt='x' width=3 height=4>"));
    /* Blanks between attributes become one space; none stays before '>'. */
    CHECK(reduces_to("<a\n   href=\"x\"\n\t id=k  >", "<a href=\"x\" id=k>"));
    CHECK(reduces_to("<br />a<br/>b<img src=a />", "<br />a<br/>b<img src=a />"));
    CHECK(reduces_to("<a href=x/y/ id=k/>", "<a href=x/y/ id=k/>"));
    /* Names the table does not hold are copied. */
    CHECK(unchanged("<a on=1 one=2 only=3 data=4 aria=5 titles=6 name=n value=v type=t>"));
    CHECK(reduces_to("<a online=1 onmouseover=2 on-x=3 on2=4>", "<a on-x=3 on2=4>"));
    CHECK(unchanged("<input type=text name=q value=\"a b\"><td colspan=2 rowspan=3>"));
    /* A name longer than the hold is judged by its prefix. */
    CHECK(reduces_to("<a data-aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa=\"1\" href=x>",
                     "<a href=x>"));
    CHECK(reduces_to("<a aria-aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa href=x>",
                     "<a href=x>"));
    CHECK(unchanged("<a an-attribute-name-of-more-than-the-hold=\"1\" href=x>"));
    CHECK(unchanged("<a-custom-element-name-longer-than-the-hold id=k>"));
    CHECK(reduces_to("<a-custom-element-name-longer-than-the-hold title=t id=k>",
                     "<a-custom-element-name-longer-than-the-hold id=k>"));
    /* Closing tags are read the same way. */
    CHECK(reduces_to("</a data-x=1 >", "</a>"));

    /* A quote where no value starts: the rest of the tag is copied, and
     * the tag ends where it ended in the source. */
    CHECK(unchanged("<a \"x\" data-y=1>z"));
    CHECK(unchanged("<a id\"x\" data-y=1>z"));
    CHECK(unchanged("<a =x data-y=1>z"));
    CHECK(unchanged("<a href=it's data-x=1>z' q>"));
    CHECK(reduces_to("<a title=t href=it's data-x=1>z' q>",
                     "<a href=it's data-x=1>z' q>"));
    CHECK(reduces_to("<a data-x=it's y=1>more' z>w", "<a 's y=1>more' z>w"));
    CHECK(reduces_to("<a data-aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\"b c>d\" e>w",
                     "<a \"b c>d\" e>w"));
    /* A tag that ends at the next '<' keeps ending there. */
    CHECK(reduces_to("<a href=x <b>t</b>", "<a href=x<b>t</b>"));
    CHECK(reduces_to("<a title=y <b>t</b>", "<a<b>t</b>"));
    CHECK(reduces_to("<a title=\"y\" <b>t</b>", "<a<b>t</b>"));
    /* A dropped attribute the source ends in leaves nothing behind. */
    CHECK(reduces_to("<a id=k data-x", "<a id=k"));
    CHECK(reduces_to("<a id=k hre", "<a id=k hre"));
}

/** @brief "<!>" stands where a dropped construct kept two things apart
 *  that the page view would read as one. */
static void test_seams(void)
{
    char *big;

    /* A tag with no '>' ends at the next '<'. */
    CHECK(reduces_to("<a href=x <meta c=1>text<b>", "<a href=x<!>text<b>"));
    CHECK(reduces_to("<a href=x <!-- c -->text<b>", "<a href=x<!>text<b>"));
    CHECK(reduces_to("<!x <script>s</script>y>z", "<!x <!>y>z"));
    CHECK(reduces_to("<b<svg><g/></svg> id=k>", "<b<!> id=k>"));
    /* The tag after it is whole: a construct dropped later joins nothing. */
    CHECK(reduces_to("<p <b>t</b><script>s</script>u<!-- c -->v", "<p<b>t</b>uv"));
    /* A '<' or "</" that was text does not open a tag. */
    CHECK(reduces_to("a <<meta>p>", "a <<!>p>"));
    CHECK(reduces_to("a </<script></script>b>", "a </<!>b>"));
    CHECK(reduces_to("a <<!-- c -->/b>", "a <<!>/b>"));
    /* A character reference is not completed across the drop. */
    CHECK(reduces_to("&am<!-- c -->p; &#3<meta>3; &<link>lt;", "&am<!>p; &#3<!>3; &<!>lt;"));
    /* Elsewhere nothing is put in. */
    CHECK(reduces_to("a<meta>b &amp;<meta>c 1 <<b>x</b><meta>y -<!-- c -->- z/<meta>w",
                     "ab &amp;c 1 <<b>x</b>y -- z/w"));
    CHECK(reduces_to("<p>x</p> <script>s</script> <p>y</p>", "<p>x</p>  <p>y</p>"));

    /* A style sheet left out after it was copied is a drop like another. */
    big = repeated("&am<style>", "p{} ", SURFACE_BROWSER_FILTER_STYLE_MAX + 1u, "</style>p;");
    CHECK(reduces_to(big, "&am<!>p;"));
    free(big);
    big = repeated("<a href=x <style>", "p{} ", SURFACE_BROWSER_FILTER_STYLE_MAX + 1u,
                   "</style>t<b>");
    CHECK(reduces_to(big, "<a href=x<!>t<b>"));
    free(big);
    big = repeated("am <style>", "p{} ", SURFACE_BROWSER_FILTER_STYLE_MAX + 1u, "</style>p;");
    CHECK(reduces_to(big, "am p;"));
    free(big);
}

static void test_output_limit(void)
{
    static const char src[] = "<p data-x=1>0123456789</p><script>x</script>tail";
    surface_browser_filter_t f;
    uint8_t *out;
    uint32_t len;
    size_t used;

    /* The whole result is 21 bytes: a room of 21 takes it, a room of 20
     * stops the feed short of the source and marks the filter full. */
    for (uint32_t room = 0u; room <= 22u; room++) {
        out = malloc(room ? room : 1u);
        len = 0u;
        surface_browser_filter_init(&f);
        used = surface_browser_filter_feed(&f, (const uint8_t *)src, sizeof src - 1u,
                                           out, &len, room);
        surface_browser_filter_end(&f, out, &len, room);
        CHECK(len <= room);
        if (room >= 21u) {
            CHECK(used == sizeof src - 1u && len == 21u && !f.full);
            CHECK(memcmp(out, "<p>0123456789</p>tail", 21u) == 0);
        } else {
            CHECK(used <= sizeof src - 1u && f.full && len == room);
            CHECK(memcmp(out, "<p>0123456789</p>tail", len) == 0);
        }
        free(out);
    }

    /* Null arguments read nothing. */
    surface_browser_filter_init(&f);
    len = 0u;
    out = malloc(8u);
    CHECK(surface_browser_filter_feed(NULL, (const uint8_t *)"a", 1u, out, &len, 8u) == 0u);
    CHECK(surface_browser_filter_feed(&f, NULL, 1u, out, &len, 8u) == 0u);
    CHECK(surface_browser_filter_feed(&f, (const uint8_t *)"a", 1u, NULL, &len, 8u) == 0u);
    CHECK(surface_browser_filter_feed(&f, (const uint8_t *)"a", 1u, out, NULL, 8u) == 0u);
    CHECK(len == 0u);
    free(out);
}

/* What a page is made of, for the generated sources below. */
static const char *const pieces[] = {
    "<p>", "</p>", "text ", "more", "\n", " ", "<a href=\"/x?a=1&amp;b=2\" title='t'>",
    "</a>", "<a href=y data-k=v>", "<!--", "-->", "--", "<script>", "</script>",
    "<script src=\"a>b\">", "<style>", "p{color:red}", ".c{display:none}", "</style>",
    "<b", "<i ", ">", "\"", "'", "=", "/", "<", "</", "<!", " data-x=1", " class=c",
    " id=k", " onclick=\"f('x')\"", " aria-hidden=true", " title=q", " style=\"color:blue\"",
    "&amp;", "&lt;", "&am", "p;", "<div id=a>", "</div>", "<title>", "</title>",
    "<meta charset=u>", "<link rel=x href=y>", "<br/>", "<br />", "<h2>", "</h2>",
    "<ul><li>", "</li></ul>", "<table><tr><td colspan=2>", "</td></tr></table>",
    "<img src=i alt=\"a\" srcset='i 2x'>", "<span class=c>", "</span>", "<pre>", "</pre>",
    "<noscript>", "</noscript>", "<!DOCTYPE html>", "<body>", "</body>", "<html>"
};

static uint32_t rng_state;

static uint32_t rng(void)
{
    rng_state = rng_state * 1664525u + 1013904223u;
    return rng_state >> 8;
}

/** @brief Sources assembled at random from the pieces of a page, tags left
 *  open and quotes left unbalanced among them: each reduces alike however
 *  it is split, to no more than its length, and shows alike.  No piece is
 *  a head tag: the page view ends a head element at the first "</head" in
 *  the source, inside a script too, where the filter reads the script. */
static void test_generated(void)
{
    const size_t count = sizeof pieces / sizeof pieces[0];
    int alike = 0, split_same = 0;

    for (uint32_t round = 0u; round < 1500u; round++) {
        char src[1024];
        size_t len = 0u;
        int parts = 2 + (int)(rng() % 30u);
        char *whole, *split;
        uint32_t whole_len, split_len;

        rng_state = round * 2654435761u + 12345u;
        for (int i = 0; i < parts; i++) {
            const char *piece = pieces[rng() % count];

            if (len + strlen(piece) >= sizeof src) break;
            memcpy(src + len, piece, strlen(piece));
            len += strlen(piece);
        }
        src[len] = '\0';

        whole = reduce_n(src, len, len + 1u, &whole_len);
        split = reduce_n(src, len, 1u + rng() % 5u, &split_len);
        if (whole_len == split_len && memcmp(whole, split, whole_len) == 0) split_same++;
        else printf("  split differs for [%s]\n", src);
        free(split);
        free(whole);
        if (shows_alike(src)) alike++;
    }
    CHECK(split_same == 1500);
    CHECK(alike == 1500);
}

/** @brief Pages as sites send them show alike reduced. */
static void test_pages_show_alike(void)
{
    CHECK(shows_alike(
        "<!DOCTYPE html><html lang=en><head><meta charset=\"utf-8\">"
        "<title>News &amp; notes</title>"
        "<link rel=\"stylesheet\" href=\"/a.css\"><style>.hidden{display:none}"
        "h1{color:#036}</style><script>window.dataLayer=[];</script></head>"
        "<body class=\"home\" data-page=\"1\"><!-- header -->"
        "<nav role=\"navigation\" aria-label=\"Main\"><a href=\"/\" title=\"Home\">Home</a> "
        "<a href=\"/world\" data-track=\"nav\">World</a></nav>"
        "<h1 id=\"top\">Headlines</h1><p class=\"hidden\">not shown</p>"
        "<p>First <b>story</b> with a <a href=\"/s/1\" rel=\"nofollow\" "
        "onclick=\"t(1)\">link</a>.</p>"
        "<ul><li><a href=\"/s/2\" target=\"_blank\">Second</a></li>"
        "<li><a href='/s/3'>Third</a></li></ul>"
        "<table><tr><th colspan=\"2\">Table</th></tr><tr><td>a</td><td>b</td></tr></table>"
        "<img src=\"/i.png\" srcset=\"/i2.png 2x\" alt=\"picture\" width=\"40\" height=\"30\" "
        "loading=\"lazy\">"
        "<pre>  keep   these\n   blanks</pre>"
        "<noscript><p>Shown without scripts.</p></noscript>"
        "<script type=\"application/ld+json\">{\"a\":\"</p><p>no\"}</script>"
        "<p style=\"text-align:center\">Last.</p></body></html>"));
    CHECK(shows_alike("<p>a<!-- <p>hidden</p> -->b</p><script>document.write('<p>x</p>')"
                      "</script><p>c</p>"));
    CHECK(shows_alike("<head><title>t</title><style>p{color:red}</style></head>"
                      "<body><p>styled</p></body>"));
}

int main(void)
{
    test_text();
    test_scripts();
    test_comments();
    test_raw_elements();
    test_subtrees();
    test_void_tags();
    test_sheet_links();
    test_attributes();
    test_seams();
    test_output_limit();
    test_pages_show_alike();
    test_generated();
    printf("test_browser_filter: %d checks, %d failed\n", checks, failures);
    return failures != 0;
}
