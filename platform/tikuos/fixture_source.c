/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * fixture_source.c - Bench fixtures in place of HTTP
 *
 * Holds the armed fixture package and the one request it answers, maps URLs
 * through the package's fixture.map and copies answers from its resources.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "fixture_source.h"
#include <hal/tiku_cpu.h>
#include <kernel/vfs/tiku_vfs.h>
#include <stdio.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

/* Bytes of a package ID or resource name, and of a tag, with their NUL. */
#define NAME_BYTES 64u
#define TAG_BYTES  16u

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

/* Written inside tiku_atomic_enter(): the control on the kernel thread, the
 * request by the thread that calls the app HTTP functions.  One thread reads
 * a request's body. */
static struct {
    uint8_t armed;
    uint8_t releases;
    char package[NAME_BYTES];
    char released[SURFACE_FIXTURE_TAGS][TAG_BYTES];
    uint32_t arming;    /**< the armings so far */
    uint32_t served;
    uint32_t refused;
    uint32_t id;        /**< the request answered, 0 for none */
    uint32_t offset;    /**< its body bytes read */
    char resource[NAME_BYTES];
    char tag[TAG_BYTES];
    tiku_app_http_status_t status;
} fx;

/*---------------------------------------------------------------------------*/
/* PRIVATE FUNCTIONS                                                         */
/*---------------------------------------------------------------------------*/

/** @brief Copy @p length bytes of letters, digits, '.', '_' and '-' into a
 *         NUL-terminated @p out of @p capacity bytes.
 *  @return 1, or 0 for an empty, overlong or other name. */
static int copy_name(char *out, size_t capacity, const char *text, size_t length)
{
    if (!length || length >= capacity) return 0;
    for (size_t i = 0; i < length; ++i) {
        char c = text[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '.' || c == '_' || c == '-')) return 0;
    }
    memcpy(out, text, length);
    out[length] = 0;
    return 1;
}

/** @brief Return 1 when @p tag has been released; inside tiku_atomic_enter(). */
static int released(const char *tag)
{
    for (unsigned i = 0; i < fx.releases; ++i)
        if (!strcmp(fx.released[i], tag)) return 1;
    return 0;
}

/** @brief Return 1 while the current request waits for its tag; inside
 *         tiku_atomic_enter(). */
static int held(void)
{
    return fx.tag[0] && !released(fx.tag);
}

/** @brief Return 1 when @p text is the three strings of @p url joined. */
static int url_is(const char *text, const char *const url[3])
{
    for (unsigned i = 0; i < 3u; ++i) {
        size_t length = strlen(url[i]);

        if (strncmp(text, url[i], length)) return 0;
        text += length;
    }
    return !*text;
}

/** @brief Read the armed package's map into @p map, of
 *         SURFACE_FIXTURE_MAP_MAX + 1 bytes, find the URL that the three
 *         strings of @p url join to, and copy the resource, the content type
 *         and the tag of its line; a line whose fields do not fit is skipped.
 *  @return 1 for a line naming the URL exactly, else 0. */
static int map_find(char *map, const char *const url[3], char *resource, char *type, char *tag)
{
    size_t copied, total;

    if (surface_package_range(SURFACE_FIXTURE_MAP, 0, map, SURFACE_FIXTURE_MAP_MAX, &copied, &total))
        return 0;
    map[copied] = 0;
    for (char *line = map, *next; *line; line = next) {
        char *field[4] = {line, NULL, NULL, NULL};
        unsigned count = 1;

        next = strchr(line, '\n');
        if (next) *next++ = 0;
        else next = line + strlen(line);
        for (char *p = line; *p && count < 4u; ++p) {
            if (*p == '\t') {
                *p = 0;
                field[count++] = p + 1;
            }
        }
        if (count < 3u || !url_is(field[0], url) ||
            !copy_name(resource, NAME_BYTES, field[1], strlen(field[1])) ||
            strlen(field[2]) >= sizeof fx.status.content_type) continue;
        tag[0] = 0;
        if (count == 4u && !copy_name(tag, TAG_BYTES, field[3], strlen(field[3]))) continue;
        strcpy(type, field[2]);
        return 1;
    }
    return 0;
}

/*---------------------------------------------------------------------------*/
/* PUBLIC FUNCTIONS                                                          */
/*---------------------------------------------------------------------------*/

int surface_fixture_control(const char *text, size_t length)
{
    char name[NAME_BYTES];
    size_t copied, total;
    int rc = TIKU_VFS_OK;

    if (length == 3u && !memcmp(text, "off", 3)) {
        tiku_atomic_enter();
        fx.armed = 0;
        fx.releases = 0;
        tiku_atomic_exit();
        (void)surface_package_hold(NULL);
        return TIKU_VFS_OK;
    }
    if (length > 4u && !memcmp(text, "arm:", 4)) {
        if (!copy_name(name, sizeof name, text + 4, length - 4u)) return TIKU_VFS_EINVAL;
        if (fx.armed) return TIKU_VFS_EBUSY;
        if (surface_package_hold(name)) return TIKU_VFS_EIO;
        if (surface_package_range(SURFACE_FIXTURE_MAP, 0, NULL, 0, &copied, &total) ||
            total > SURFACE_FIXTURE_MAP_MAX) {
            (void)surface_package_hold(NULL);
            return TIKU_VFS_EINVAL;
        }
        tiku_atomic_enter();
        strcpy(fx.package, name);
        fx.arming++;
        fx.served = 0;
        fx.refused = 0;
        fx.id = 0;
        fx.armed = 1;
        tiku_atomic_exit();
        /* A request that registers with the service from here on finds the
         * package armed; the one in progress ends here. */
        surface_app_http_drop();
        return TIKU_VFS_OK;
    }
    if (length > 8u && !memcmp(text, "release:", 8)) {
        if (!copy_name(name, TAG_BYTES, text + 8, length - 8u)) return TIKU_VFS_EINVAL;
        tiku_atomic_enter();
        if (!fx.armed) rc = TIKU_VFS_EINVAL;
        else if (!released(name)) {
            if (fx.releases < SURFACE_FIXTURE_TAGS) strcpy(fx.released[fx.releases++], name);
            else rc = TIKU_VFS_EINVAL;
        }
        tiku_atomic_exit();
        return rc;
    }
    return TIKU_VFS_EINVAL;
}

int surface_fixture_read(char *out, size_t capacity)
{
    char package[NAME_BYTES] = "none";
    uint32_t served, refused;
    unsigned releases;
    int armed;

    tiku_atomic_enter();
    armed = fx.armed;
    if (armed) strcpy(package, fx.package);
    served = fx.served;
    refused = fx.refused;
    releases = fx.releases;
    tiku_atomic_exit();
    return snprintf(out, capacity, "schema=1 state=%s package=%s served=%lu refused=%lu released=%u\n",
                    armed ? "armed" : "off", package, (unsigned long)served,
                    (unsigned long)refused, releases);
}

int surface_fixture_package(char *out, size_t capacity)
{
    int armed;

    tiku_atomic_enter();
    armed = fx.armed && capacity > strlen(fx.package);
    if (armed) strcpy(out, fx.package);
    tiku_atomic_exit();
    return armed;
}

int surface_fixture_armed(void)
{
    return __atomic_load_n(&fx.armed, __ATOMIC_ACQUIRE);
}

int surface_fixture_busy(void)
{
    int busy;

    tiku_atomic_enter();
    busy = fx.armed && fx.id && fx.status.state == TIKU_APP_HTTP_DONE && held();
    tiku_atomic_exit();
    return busy;
}

void surface_fixture_start(uint32_t id, const char *url, uint8_t tls, uint32_t limit)
{
    char map[SURFACE_FIXTURE_MAP_MAX + 1u];
    char resource[NAME_BYTES], tag[TAG_BYTES], type[sizeof fx.status.content_type];
    const char *const parts[3] = {url, "", ""};
    tiku_app_http_status_t st;
    size_t copied, total = 0;
    uint32_t arming = __atomic_load_n(&fx.arming, __ATOMIC_ACQUIRE);
    int found = map_find(map, parts, resource, type, tag) &&
                !surface_package_range(resource, 0, NULL, 0, &copied, &total);

    memset(&st, 0, sizeof st);
    st.req_id = id;
    st.is_tls = tls;
    snprintf(st.final_url, sizeof st.final_url, "%s", url);
    if (found) {
        st.state = TIKU_APP_HTTP_DONE;
        st.status_code = 200u;
        st.body_len = total > limit ? limit : (uint32_t)total;
        st.truncated = total > limit;
        memcpy(st.content_type, type, sizeof type);
    } else {
        st.state = TIKU_APP_HTTP_ERROR;
        snprintf(st.error, sizeof st.error, "fixture: no answer for this URL");
    }
    /* The map and the size were read outside the section: they describe the
     * armed package only while the arming is the one sampled above. */
    tiku_atomic_enter();
    if (fx.armed && fx.arming == arming) {
        fx.id = id;
        fx.offset = 0;
        fx.status = st;
        if (found) {
            strcpy(fx.resource, resource);
            strcpy(fx.tag, tag);
            fx.served++;
        } else {
            fx.refused++;
        }
    }
    tiku_atomic_exit();
}

int surface_fixture_status(uint32_t id, tiku_app_http_status_t *out)
{
    int ours;

    tiku_atomic_enter();
    ours = fx.armed && id && fx.id == id;
    if (ours) {
        *out = fx.status;
        if (out->state == TIKU_APP_HTTP_DONE) {
            int waiting = held();
            out->state = waiting ? TIKU_APP_HTTP_READING : TIKU_APP_HTTP_DONE;
            out->avail_bytes = waiting ? 0u : out->body_len - fx.offset;
        }
    }
    tiku_atomic_exit();
    return ours;
}

int surface_fixture_body(uint32_t id, void *out, size_t capacity, size_t *copied)
{
    char resource[NAME_BYTES];
    uint32_t offset = 0, end = 0;
    size_t total;
    int ours, ready;

    *copied = 0;
    tiku_atomic_enter();
    ours = fx.armed && id && fx.id == id;
    ready = ours && fx.status.state == TIKU_APP_HTTP_DONE && !held();
    if (ready) {
        strcpy(resource, fx.resource);
        offset = fx.offset;
        end = fx.status.body_len;
    }
    tiku_atomic_exit();
    if (!ready || !out || !capacity || offset >= end) return ours;
    if (capacity > end - offset) capacity = end - offset;
    int failed = surface_package_range(resource, offset, out, capacity, copied, &total);
    tiku_atomic_enter();
    ours = fx.armed && fx.id == id;
    if (!ours) {
        *copied = 0;
    } else if (failed) {
        fx.status.state = TIKU_APP_HTTP_ERROR;
        snprintf(fx.status.error, sizeof fx.status.error, "fixture: resource unreadable");
        *copied = 0;
    } else {
        fx.offset += (uint32_t)*copied;
    }
    tiku_atomic_exit();
    return ours;
}

int surface_fixture_feed(const char *host, const char *path, void *out, size_t capacity,
                         size_t *length)
{
    char resource[NAME_BYTES], tag[TAG_BYTES], type[sizeof fx.status.content_type];
    const char *const parts[3] = {"https://", host, path};
    size_t total = 0;
    int found = capacity > SURFACE_FIXTURE_MAP_MAX && map_find(out, parts, resource, type, tag) &&
                !tag[0] && !surface_package_range(resource, 0, out, capacity, length, &total) &&
                total <= capacity;

    tiku_atomic_enter();
    if (found) fx.served++;
    else fx.refused++;
    tiku_atomic_exit();
    return found;
}

void surface_fixture_cancel(uint32_t id)
{
    tiku_atomic_enter();
    if (!id || fx.id == id) fx.id = 0;
    tiku_atomic_exit();
}
