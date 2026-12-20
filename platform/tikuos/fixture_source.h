/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * fixture_source.h - Bench fixtures in place of HTTP
 *
 * While a fixture package is armed, an app HTTP request for a URL the
 * package's fixture.map names is answered from the package's resources, and
 * a request for any other URL is refused.  The sync service asks for the
 * Weather feed's URL in the same way and starts no other feed.  Nothing is
 * armed at boot.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_FIXTURE_SOURCE_H
#define SURFACE_FIXTURE_SOURCE_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "tiku_app_http.h"
#include <stddef.h>
#include <stdint.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

/** The resource that maps URLs: one line per URL, its fields separated by
 *  tabs: the URL, the resource that answers it, its content type and an
 *  optional tag.  A tagged answer is held until its tag is released. */
#define SURFACE_FIXTURE_MAP     "fixture.map"
/** The largest map read, in bytes. */
#define SURFACE_FIXTURE_MAP_MAX 2048u
/** The tags one arming can release. */
#define SURFACE_FIXTURE_TAGS    8u

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/** @brief Apply a /surface/control fixture command on the kernel thread:
 *         "arm:<package>", "release:<tag>" or "off".  Arming ends the app
 *         HTTP request in progress through surface_app_http_drop().
 *  @return TIKU_VFS_OK; TIKU_VFS_EBUSY to arm while armed; TIKU_VFS_EIO when
 *          the package cannot be held; TIKU_VFS_EINVAL for a package without
 *          a map of at most SURFACE_FIXTURE_MAP_MAX bytes, a release while
 *          off or past SURFACE_FIXTURE_TAGS, or any other text. */
int surface_fixture_control(const char *text, size_t length);
/** @brief Print the /surface/fixture record: schema=1, the state, the armed
 *         package or "none", the requests answered and refused since the last
 *         arming, and the tags released. */
int surface_fixture_read(char *out, size_t capacity);
/** @brief Copy the armed package's ID to @p out.
 *  @return 1, or 0 with nothing armed or when @p capacity cannot hold the ID
 *          and its NUL. */
int surface_fixture_package(char *out, size_t capacity);
/** @brief Return 1 while a package is armed. */
int surface_fixture_armed(void);
/** @brief Return 1 while the request answered waits for its tag. */
int surface_fixture_busy(void);
/** @brief Answer request @p id for @p url from the armed package, or refuse
 *         it; a later start replaces it.  A body longer than @p limit is cut
 *         to @p limit bytes and reported as truncated.  A request whose start
 *         a new arming overtakes is neither answered nor counted. */
void surface_fixture_start(uint32_t id, const char *url, uint8_t tls, uint32_t limit);
/** @brief Fill @p out for request @p id while the fixture answers it.
 *  @return 1, or 0 when the fixture does not answer @p id. */
int surface_fixture_status(uint32_t id, tiku_app_http_status_t *out);
/** @brief Copy up to @p capacity unread body bytes of request @p id to @p out
 *         and store their count in @p *copied: 0 while its tag is held, at
 *         its end and after an error.
 *  @return 1, or 0 when the fixture does not answer @p id. */
int surface_fixture_body(uint32_t id, void *out, size_t capacity, size_t *copied);
/** @brief Copy the whole resource that the armed package's map names for
 *         https://@p host@p path to @p out and store its size in @p *length;
 *         called on the kernel thread with a package armed.  The answer is
 *         counted as served.  A URL the map does not name, a line with a
 *         tag, a resource of more than @p capacity bytes, an unreadable one
 *         and a @p capacity of SURFACE_FIXTURE_MAP_MAX or less are counted
 *         as refused, and @p out may then hold other bytes.
 *  @return 1 when answered, else 0. */
int surface_fixture_feed(const char *host, const char *path, void *out, size_t capacity,
                         size_t *length);
/** @brief Forget request @p id, or the current request when @p id is 0. */
void surface_fixture_cancel(uint32_t id);

/** @brief Hold the installed package @p id open, so that it can be neither
 *         replaced nor removed, or close the held package when @p id is NULL;
 *         the package store provides it, callable on any thread.
 *  @return 0, or a TFS error. */
int surface_package_hold(const char *id);
/** @brief Copy at most @p capacity bytes of the held package's resource
 *         @p name from @p offset, as surface_catalog_resource_range() does;
 *         callable on any thread.
 *  @return 0, or a TFS error. */
int surface_package_range(const char *name, size_t offset, void *out, size_t capacity,
                          size_t *copied, size_t *total);
/** @brief End the app HTTP request in progress with an error and leave its
 *         body unreadable; the app HTTP service provides it, called on the
 *         kernel thread with a package armed. */
void surface_app_http_drop(void);
#endif
