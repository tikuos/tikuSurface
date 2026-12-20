/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_fixture_source.c - Bench fixture source tests
 *
 * Arms the fixture source with packages held in memory and checks the
 * control commands, the record, the requests it answers, holds and refuses,
 * and the feeds it answers and refuses.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "fixture_source.h"
#include <kernel/vfs/tiku_vfs.h>
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

typedef struct {
    const char *name;
    const char *data;
} resource_t;

/* Content types of 63 and 64 bytes: the status holds 63 and a NUL. */
#define TYPE63 "application/x-sixty-three-byte-content-type-name-for-a-fixtures"
#define TYPE64 "application/x-sixty-four-byte-content-type-name-for-the-fixtures"

/* A resource two bytes longer than the map may be, filled by feeds(). */
static char wide_text[SURFACE_FIXTURE_MAP_MAX + 3u];

/* The fixture package: a map, an index, a tagged tile, a long body and a
 * resource whose name the map may not use. */
static const resource_t fixtures[] = {
    {SURFACE_FIXTURE_MAP,
     "https://api.example/index.json\tindex.json\tapplication/json\n"
     "https://api.example/bad\tbad name.txt\ttext/plain\n"
     "https://api.example/short\tindex.json\n"
     "https://tiles.example/t.png\ttile.png\timage/png\ttile\n"
     "https://api.example/type63\tindex.json\t" TYPE63 "\n"
     "https://api.example/type64\tindex.json\t" TYPE64 "\n"
     "https://api.example/tag16\tindex.json\ttext/plain\tsixteen-char-tag\n"
     "https://api.example/notag\tindex.json\ttext/plain\t\n"
     "https://api.example/absent\tabsent.bin\ttext/plain\n"
     "https://api.example/wide\twide.txt\ttext/plain\n"
     "https://api.example/long\tlong.txt\ttext/plain"},
    {"index.json", "{\"radar\":{\"past\":[{\"time\":1}]}}"},
    {"tile.png", "\x89PNG tile bytes"},
    {"long.txt", "0123456789abcdefghijklmnopqrstuvwxyz"},
    {"bad name.txt", "refused"},
    {"wide.txt", wide_text},
    {NULL, NULL}
};
static const resource_t no_map[] = {{"index.json", "{}"}, {NULL, NULL}};
/* A second package: its map answers one URL, which the first does not. */
static const resource_t others[] = {
    {SURFACE_FIXTURE_MAP, "https://api.example/other\tother.txt\ttext/plain\n"},
    {"other.txt", "other body"},
    {NULL, NULL}
};
static char big_text[SURFACE_FIXTURE_MAP_MAX + 2u];
static const resource_t big_map[] = {{SURFACE_FIXTURE_MAP, big_text}, {NULL, NULL}};

static const resource_t *held;
static int fail_reads;
/* Run once, as the package read numbered hook_reads from here returns. */
static void (*hook)(void);
static unsigned hook_reads;
static unsigned drops;

void tiku_atomic_enter(void) {}
void tiku_atomic_exit(void) {}

/* The service ends its request after the package is armed and held. */
void surface_app_http_drop(void)
{
    assert(surface_fixture_armed() && held);
    drops++;
}

int surface_package_hold(const char *id)
{
    if (!id) {
        held = NULL;
        return 0;
    }
    assert(!held);
    held = !strcmp(id, "tsb-fixtures") ? fixtures : !strcmp(id, "no-map") ? no_map :
           !strcmp(id, "big-map") ? big_map : !strcmp(id, "others") ? others : NULL;
    return held ? 0 : -2;
}

/** @brief Run the hook when this read is the one it waits for. */
static void read_done(void)
{
    void (*run)(void) = hook;

    if (!run || --hook_reads) return;
    hook = NULL;
    run();
}

/* A failed read writes a count, which the fixture source must not report, and
 * a read leaves the buffer past the bytes it copied filled with 'x'. */
int surface_package_range(const char *name, size_t offset, void *out, size_t capacity,
                          size_t *copied, size_t *total)
{
    int rc = -2;

    *copied = 1;
    if (!held || fail_reads) return -1;
    for (const resource_t *r = held; r->name; ++r) {
        if (strcmp(r->name, name)) continue;
        size_t length = strlen(r->data);
        *total = length;
        *copied = offset < length ? length - offset : 0;
        if (*copied > capacity) *copied = capacity;
        if (*copied) memcpy(out, r->data + offset, *copied);
        if (capacity > *copied) memset((char *)out + *copied, 'x', capacity - *copied);
        rc = 0;
        break;
    }
    read_done();
    return rc;
}

/** @brief Run @p run as the package read numbered @p reads from here returns. */
static void after_read(unsigned reads, void (*run)(void))
{
    hook = run;
    hook_reads = reads;
}

static int control(const char *text)
{
    return surface_fixture_control(text, strlen(text));
}

static void record_is(const char *want)
{
    char text[160];
    assert(surface_fixture_read(text, sizeof text) == (int)strlen(want));
    assert(!strcmp(text, want));
}

static tiku_app_http_status_t status(uint32_t id)
{
    tiku_app_http_status_t st;
    memset(&st, 0xa5, sizeof st);
    assert(surface_fixture_status(id, &st));
    return st;
}

/** @brief The body bytes of request id the fixture copies into out, or
 *         SIZE_MAX when it does not answer id. */
static size_t read_body(uint32_t id, void *out, size_t capacity)
{
    size_t copied = 77;
    int ours = surface_fixture_body(id, out, capacity, &copied);
    assert(ours ? copied <= capacity : copied == 0);
    return ours ? copied : SIZE_MAX;
}

/** @brief Read the whole body of request id in pieces of piece bytes. */
static size_t body(uint32_t id, char *out, size_t capacity, size_t piece)
{
    size_t length = 0, n;
    while (length < capacity &&
           (n = read_body(id, out + length, capacity - length < piece ? capacity - length : piece)) &&
           n != SIZE_MAX)
        length += n;
    out[length] = 0;
    return length;
}

/*---------------------------------------------------------------------------*/
/* TESTS                                                                     */
/*---------------------------------------------------------------------------*/

/** @brief Nothing is armed at boot, a package without a usable map is not
 *         armed, a package ID holds at most 63 bytes, and only an arming that
 *         succeeds ends the service's request. */
static void arming(void)
{
    char id[80];
    tiku_app_http_status_t st;

    record_is("schema=1 state=off package=none served=0 refused=0 released=0\n");
    assert(!surface_fixture_armed() && !surface_fixture_package(id, sizeof id));
    assert(!surface_fixture_status(1, &st) && read_body(1, id, sizeof id) == SIZE_MAX);
    assert(control("release:tile") == TIKU_VFS_EINVAL);
    assert(control("arm:absent") == TIKU_VFS_EIO && !held);
    assert(control("arm:no-map") == TIKU_VFS_EINVAL && !held);
    memset(big_text, 'x', SURFACE_FIXTURE_MAP_MAX + 1u);
    assert(control("arm:big-map") == TIKU_VFS_EINVAL && !held);
    big_text[SURFACE_FIXTURE_MAP_MAX] = 0;
    assert(control("arm:big-map") == TIKU_VFS_OK && held == big_map && control("off") == TIKU_VFS_OK && !held);
    snprintf(id, sizeof id, "arm:%063d", 0);
    assert(control(id) == TIKU_VFS_EIO);
    snprintf(id, sizeof id, "arm:%064d", 0);
    assert(control(id) == TIKU_VFS_EINVAL);
    assert(control("arm:tsb fixtures") == TIKU_VFS_EINVAL && control("arm:") == TIKU_VFS_EINVAL);
    assert(control("arming") == TIKU_VFS_EINVAL && control("off") == TIKU_VFS_OK);
    assert(drops == 1 && !surface_fixture_busy());
    assert(control("arm:tsb-fixtures") == TIKU_VFS_OK && held == fixtures && drops == 2);
    assert(control("arm:tsb-fixtures") == TIKU_VFS_EBUSY && drops == 2);
    assert(surface_fixture_armed() && surface_fixture_package(id, 13) && !strcmp(id, "tsb-fixtures"));
    assert(!surface_fixture_package(id, 12));
    record_is("schema=1 state=armed package=tsb-fixtures served=0 refused=0 released=0\n");
}

/** @brief A mapped URL is answered whole, a tagged one after its release, and
 *         any other URL, a line whose fields do not fit, or one that names a
 *         resource the package lacks, is refused; the source is busy while an
 *         answer waits for its tag. */
static void answers(void)
{
    char text[64];
    tiku_app_http_status_t st;

    surface_fixture_start(7, "https://api.example/index.json", 1, 4096);
    st = status(7);
    assert(st.req_id == 7 && st.state == TIKU_APP_HTTP_DONE && st.status_code == 200 && st.is_tls == 1);
    assert(st.body_len == strlen(fixtures[1].data) && st.avail_bytes == st.body_len && !st.truncated);
    assert(!strcmp(st.content_type, "application/json") && !strcmp(st.final_url, "https://api.example/index.json"));
    assert(read_body(7, text, 0) == 0 && read_body(6, text, sizeof text) == SIZE_MAX);
    assert(read_body(7, text, 5) == 5 && status(7).avail_bytes == st.body_len - 5);
    assert(body(7, text + 5, sizeof text - 6, 7) == st.body_len - 5 && !memcmp(text, fixtures[1].data, st.body_len));
    fail_reads = 1;
    assert(read_body(7, text, sizeof text) == 0);
    fail_reads = 0;
    st = status(7);
    assert(st.state == TIKU_APP_HTTP_DONE && st.avail_bytes == 0 && !surface_fixture_busy());

    surface_fixture_start(8, "https://tiles.example/t.png", 1, 4096);
    st = status(8);
    assert(st.state == TIKU_APP_HTTP_READING && st.avail_bytes == 0 && read_body(8, text, sizeof text) == 0);
    assert(surface_fixture_busy());
    assert(!surface_fixture_status(7, &st) && read_body(7, text, sizeof text) == SIZE_MAX);
    assert(control("release:tile") == TIKU_VFS_OK && control("release:tile") == TIKU_VFS_OK);
    assert(!surface_fixture_busy());
    assert(control("release:fifteen-chartag") == TIKU_VFS_OK);
    assert(control("release:sixteen-char-tag") == TIKU_VFS_EINVAL);
    st = status(8);
    assert(st.state == TIKU_APP_HTTP_DONE && st.avail_bytes == strlen(fixtures[2].data) && !strcmp(st.content_type, "image/png"));
    assert(body(8, text, sizeof text - 1, 4) == st.body_len && !strcmp(text, fixtures[2].data));

    surface_fixture_start(9, "https://api.example/index.json?x=1", 0, 4096);
    st = status(9);
    assert(st.state == TIKU_APP_HTTP_ERROR && st.status_code == 0 && st.is_tls == 0 && strstr(st.error, "fixture"));
    assert(read_body(9, text, sizeof text) == 0);
    surface_fixture_start(10, "https://api.example/bad", 0, 4096);
    assert(status(10).state == TIKU_APP_HTTP_ERROR);
    surface_fixture_start(11, "https://api.example/short", 0, 4096);
    assert(status(11).state == TIKU_APP_HTTP_ERROR);
    surface_fixture_start(12, "https://api.example/type64", 0, 4096);
    assert(status(12).state == TIKU_APP_HTTP_ERROR);
    surface_fixture_start(13, "https://api.example/tag16", 0, 4096);
    assert(status(13).state == TIKU_APP_HTTP_ERROR);
    surface_fixture_start(15, "https://api.example/notag", 0, 4096);
    assert(status(15).state == TIKU_APP_HTTP_ERROR);
    surface_fixture_start(16, "https://api.example/absent", 0, 4096);
    assert(status(16).state == TIKU_APP_HTTP_ERROR && !surface_fixture_busy());
    surface_fixture_start(14, "https://api.example/type63", 0, 4096);
    st = status(14);
    assert(st.state == TIKU_APP_HTTP_DONE && !strcmp(st.content_type, TYPE63));
    record_is("schema=1 state=armed package=tsb-fixtures served=3 refused=7 released=2\n");
}

/** @brief A buffered request stops at its limit; cancel, a later start, a
 *         failed read and off each end the request, and a new arming starts
 *         clean. */
static void endings(void)
{
    char text[64];
    tiku_app_http_status_t st;

    surface_fixture_start(20, "https://api.example/long", 0, 10);
    st = status(20);
    assert(st.body_len == 10 && st.truncated && st.avail_bytes == 10 && !strcmp(st.content_type, "text/plain"));
    assert(body(20, text, sizeof text - 1, 64) == 10 && !strcmp(text, "0123456789"));
    surface_fixture_start(21, "https://api.example/long", 0, (uint32_t)strlen(fixtures[3].data));
    st = status(21);
    assert(st.body_len == strlen(fixtures[3].data) && !st.truncated);
    surface_fixture_cancel(21);
    assert(!surface_fixture_status(21, &st) && read_body(21, text, sizeof text) == SIZE_MAX);
    assert(!surface_fixture_status(0, &st));

    surface_fixture_start(22, "https://api.example/long", 1, 4096);
    surface_fixture_cancel(21);
    assert(read_body(22, text, 3) == 3);
    fail_reads = 1;
    assert(read_body(22, text, 3) == 0);
    fail_reads = 0;
    st = status(22);
    assert(st.state == TIKU_APP_HTTP_ERROR && strstr(st.error, "unreadable") && read_body(22, text, 3) == 0);
    surface_fixture_start(23, "https://api.example/long", 1, 4096);
    surface_fixture_cancel(0);
    assert(!surface_fixture_status(23, &st));

    surface_fixture_start(24, "https://api.example/long", 1, 4096);
    for (unsigned i = 2; i < SURFACE_FIXTURE_TAGS; ++i) {
        snprintf(text, sizeof text, "release:t%u", i);
        assert(control(text) == TIKU_VFS_OK);
    }
    assert(control("release:one-more") == TIKU_VFS_EINVAL);
    assert(control("off") == TIKU_VFS_OK && !held && !surface_fixture_armed());
    assert(!surface_fixture_status(24, &st) && read_body(24, text, sizeof text) == SIZE_MAX);
    record_is("schema=1 state=off package=none served=8 refused=7 released=0\n");
    surface_fixture_start(25, "https://api.example/index.json", 1, 4096);
    record_is("schema=1 state=off package=none served=8 refused=7 released=0\n");

    assert(control("arm:tsb-fixtures") == TIKU_VFS_OK);
    record_is("schema=1 state=armed package=tsb-fixtures served=0 refused=0 released=0\n");
    assert(!surface_fixture_status(24, &st) && !surface_fixture_status(25, &st));
    surface_fixture_start(26, "https://tiles.example/t.png", 1, 4096);
    assert(status(26).state == TIKU_APP_HTTP_READING);
    /* An answer without a tag is not held by the tag of the request before it. */
    surface_fixture_start(27, "https://tiles.example/t.png", 1, 4096);
    surface_fixture_start(28, "https://api.example/index.json", 1, 4096);
    st = status(28);
    assert(st.state == TIKU_APP_HTTP_DONE && st.avail_bytes == st.body_len && !surface_fixture_busy());
    surface_fixture_start(29, "https://tiles.example/t.png", 1, 4096);
    assert(surface_fixture_busy());
    surface_fixture_start(31, "https://api.example/none", 1, 4096);
    assert(status(31).state == TIKU_APP_HTTP_ERROR && !surface_fixture_busy());
    surface_fixture_start(29, "https://tiles.example/t.png", 1, 4096);
    assert(surface_fixture_busy());
    surface_fixture_cancel(29);
    assert(!surface_fixture_busy());
    surface_fixture_start(30, "https://tiles.example/t.png", 1, 4096);
    assert(surface_fixture_busy() && control("off") == TIKU_VFS_OK && !surface_fixture_busy());
}

static void turn_off(void)
{
    assert(control("off") == TIKU_VFS_OK);
}

static void cancel_40(void)
{
    surface_fixture_cancel(40);
}

static void start_41(void)
{
    surface_fixture_start(41, "https://api.example/index.json", 1, 4096);
}

static void switch_package(void)
{
    assert(control("off") == TIKU_VFS_OK && control("arm:others") == TIKU_VFS_OK);
}

/** @brief A request whose package read is overtaken is not answered: its body
 *         by off, a cancel or a later start, its start by another arming. */
static void overtaken(void)
{
    static void (*const enders[])(void) = {turn_off, cancel_40, start_41};
    char text[64];
    tiku_app_http_status_t st;

    for (unsigned i = 0; i < 3u; ++i) {
        assert(control("arm:tsb-fixtures") == TIKU_VFS_OK);
        surface_fixture_start(40, "https://api.example/long", 1, 4096);
        assert(read_body(40, text, 3) == 3);
        after_read(1, enders[i]);
        assert(read_body(40, text, 3) == SIZE_MAX && !hook);
        assert(!surface_fixture_status(40, &st));
        if (i) assert(control("off") == TIKU_VFS_OK);
    }

    /* The map and the size are read from the first package, and the second
     * is armed before the request registers. */
    assert(control("arm:tsb-fixtures") == TIKU_VFS_OK);
    after_read(2, switch_package);
    surface_fixture_start(42, "https://api.example/index.json", 1, 4096);
    assert(!hook && held == others && !surface_fixture_status(42, &st));
    assert(read_body(42, text, sizeof text) == SIZE_MAX);
    record_is("schema=1 state=armed package=others served=0 refused=0 released=0\n");
    surface_fixture_start(43, "https://api.example/other", 1, 4096);
    assert(body(43, text, sizeof text - 1, 64) == 10 && !strcmp(text, "other body"));
    record_is("schema=1 state=armed package=others served=1 refused=0 released=0\n");
    assert(control("off") == TIKU_VFS_OK);
}

/** @brief A feed is answered whole from the line its host and path join to,
 *         and refused for another URL, a tagged line, a resource that does
 *         not fit or cannot be read and a buffer the map does not fit; the
 *         app request in progress keeps its answer. */
static void feeds(void)
{
    static char out[4096];
    char text[64];
    const char *index = fixtures[1].data;
    size_t length = 77;

    memset(wide_text, 'y', SURFACE_FIXTURE_MAP_MAX + 2u);
    assert(control("arm:tsb-fixtures") == TIKU_VFS_OK);
    surface_fixture_start(60, "https://api.example/long", 1, 4096);
    assert(read_body(60, text, 10) == 10);

    memset(out, 0x5a, sizeof out);
    assert(surface_fixture_feed("api.example", "/index.json", out, sizeof out - 1u, &length));
    assert(length == strlen(index) && !memcmp(out, index, length));
    assert(surface_fixture_feed("api.example", "/wide", out, SURFACE_FIXTURE_MAP_MAX + 2u, &length));
    assert(length == SURFACE_FIXTURE_MAP_MAX + 2u && out[length - 1u] == 'y');
    record_is("schema=1 state=armed package=tsb-fixtures served=3 refused=0 released=0\n");

    assert(!surface_fixture_feed("api.example", "/wide", out, SURFACE_FIXTURE_MAP_MAX + 1u, &length));
    assert(!surface_fixture_feed("api.example", "/index.json", out, SURFACE_FIXTURE_MAP_MAX, &length));
    assert(!surface_fixture_feed("api.example", "/index", out, sizeof out - 1u, &length));
    assert(!surface_fixture_feed("api.example", "/index.json2", out, sizeof out - 1u, &length));
    assert(!surface_fixture_feed("pi.example", "/index.json", out, sizeof out - 1u, &length));
    assert(!surface_fixture_feed("api.example", "/absent", out, sizeof out - 1u, &length));
    assert(control("release:tile") == TIKU_VFS_OK);
    assert(!surface_fixture_feed("tiles.example", "/t.png", out, sizeof out - 1u, &length));
    fail_reads = 1;
    assert(!surface_fixture_feed("api.example", "/index.json", out, sizeof out - 1u, &length));
    fail_reads = 0;
    record_is("schema=1 state=armed package=tsb-fixtures served=3 refused=8 released=1\n");

    assert(status(60).state == TIKU_APP_HTTP_DONE && status(60).avail_bytes == 26u);
    assert(body(60, text, sizeof text - 1, 64) == 26 && !strcmp(text, "abcdefghijklmnopqrstuvwxyz"));
    assert(control("off") == TIKU_VFS_OK);
}

int main(void)
{
    arming();
    answers();
    endings();
    overtaken();
    feeds();
    puts("Fixture source: arming, answers, holds, refusals, endings, overtaken reads and feeds passed");
    return 0;
}
