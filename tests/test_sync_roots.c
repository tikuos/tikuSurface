/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_sync_roots.c - HTTPS trust root tests
 *
 * Checks that the root table describes the certificate array it points
 * into and that the store holds the root of each service a network widget
 * package reads by default.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "sync_roots.h"
#include <stdio.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

static int checks, failures;

#define CHECK(c) do { \
    checks++; \
    if (!(c)) { failures++; printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } \
} while (0)

/** @brief Length of the DER element at @p p, header included, or 0. */
static size_t element_size(const unsigned char *p, size_t room)
{
    size_t len;

    if (room < 2u || p[0] != 0x30u) return 0u;
    if (p[1] < 0x80u) return 2u + p[1];
    if (p[1] == 0x81u && room >= 3u) return 3u + p[2];
    if (p[1] == 0x82u && room >= 4u) {
        len = ((size_t)p[2] << 8) | p[3];
        return 4u + len;
    }
    return 0u;
}

/** @brief Whether the subject of a root in the store contains @p name. */
static int has_root(const char *name)
{
    size_t n = strlen(name);

    for (unsigned i = 0u; i < TIKU_HTTPS_NROOTS; i++) {
        const tiku_kits_crypto_x509_root_t *r = &tiku_https_roots[i];

        for (size_t at = 0u; at + n <= r->subject_len; at++) {
            if (memcmp(r->subject + at, name, n) == 0) return 1;
        }
    }
    return 0;
}

/*---------------------------------------------------------------------------*/
/* TESTS                                                                     */
/*---------------------------------------------------------------------------*/

int main(void)
{
    const unsigned char *end = tiku_https_roots_der + sizeof tiku_https_roots_der;
    const unsigned char *next = tiku_https_roots_der;

    CHECK(sizeof tiku_https_roots / sizeof tiku_https_roots[0] == TIKU_HTTPS_NROOTS);

    /* The entries follow one another through the whole array; each is one
     * certificate, and its subject is one element inside it. */
    for (unsigned i = 0u; i < TIKU_HTTPS_NROOTS; i++) {
        const tiku_kits_crypto_x509_root_t *r = &tiku_https_roots[i];

        CHECK(r->der == next);
        CHECK(element_size(r->der, (size_t)(end - r->der)) == r->der_len);
        CHECK(r->subject > r->der && r->subject + r->subject_len <= r->der + r->der_len);
        CHECK(element_size(r->subject, r->subject_len) == r->subject_len);
        next = r->der + r->der_len;
    }
    CHECK(next == end);

    /* The roots of the hosts the network widgets read by default: the ECB
     * and GitHub, arXiv, Open-Meteo and two of the status pages, the third
     * status page, USGS, and the podcast host. */
    CHECK(has_root("Sectigo Public Server Authentication Root E46"));
    CHECK(has_root("Starfield Root Certificate Authority - G2"));
    CHECK(has_root("ISRG Root X1"));
    CHECK(has_root("GTS Root R1"));
    CHECK(has_root("DigiCert Global Root G2"));
    CHECK(has_root("GlobalSign Root E46"));
    CHECK(!has_root("No Such Root"));

    printf("sync_roots: %d checks, %d failed\n", checks, failures);
    return failures != 0;
}
