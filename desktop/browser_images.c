/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * browser_images.c - pictures of the page TikuBrowser shows
 *
 * One picture at a time is fetched through the browser's fetch layer and
 * decoded on a worker; the loop thread keeps the pixels and answers the
 * page view's size and draw calls from them.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "browser_images.h"

#include "tiku_work.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* TYPES                                                                     */
/*---------------------------------------------------------------------------*/

/* One decode, from the loop thread to a worker and back. */
typedef struct {
    surface_browser_images_t *set;
    int          index;
    uint32_t     number;    /* wanted_decode when the job was posted */
    uint8_t     *raw;       /* the picture's bytes, freed by the worker */
    uint32_t     raw_len;
    int          max_w;
    tiku_rgb_t   paper;     /* colour a transparent pixel shows */
    tiku_image_t image;     /* the result; px is NULL when there is none */
} decode_job_t;

/*---------------------------------------------------------------------------*/
/* STATE                                                                     */
/*---------------------------------------------------------------------------*/

/* The decode whose result is still wanted: 0 when there is none.  A job
 * that finishes under another number belongs to a set that was given up,
 * and its set is not touched. */
static uint32_t wanted_decode;
static uint32_t decode_counter;

/*---------------------------------------------------------------------------*/
/* NAMES                                                                     */
/*---------------------------------------------------------------------------*/

/** @return 1 when @p path, up to its query, ends in ".@p ext" in any case. */
static int path_ends_in(const char *path, const char *ext)
{
    size_t n = strcspn(path, "?");
    size_t e = strlen(ext);

    if (n < e + 1u || path[n - e - 1u] != '.') return 0;
    for (size_t i = 0u; i < e; i++) {
        if (tolower((unsigned char)path[n - e + i]) != ext[i]) return 0;
    }
    return 1;
}

/** @brief Resolve the page's name @p src to an address this file fetches.
 *  @return 1 with @p out set; 0 for a name that is no http or https
 *          address or names a format the decoder does not read */
static int picture_address(const surface_browser_images_t *im, const char *src,
                           surface_browser_url_t *out)
{
    static const char *const unread[] = { "svg", "gif", "webp", "avif", "ico" };

    if (!surface_browser_url_resolve(&im->base, src, out)) return 0;
    if (out->scheme != SURFACE_BROWSER_SCHEME_HTTP &&
        out->scheme != SURFACE_BROWSER_SCHEME_HTTPS) {
        return 0;
    }
    for (size_t i = 0u; i < sizeof unread / sizeof unread[0]; i++) {
        if (path_ends_in(out->path, unread[i])) return 0;
    }
    return 1;
}

static int find(const surface_browser_images_t *im, const char *src)
{
    for (int i = 0; i < im->count; i++) {
        if (strcmp(im->item[i].src, src) == 0) return i;
    }
    return -1;
}

/*---------------------------------------------------------------------------*/
/* DECODING                                                                  */
/*---------------------------------------------------------------------------*/

static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

/** @return 1 when @p raw is a PNG of more pixels than
 *          SURFACE_BROWSER_IMAGE_WHOLE_PIXELS, by its header: a PNG is
 *          decoded whole, so it is refused before it is decoded.  A BMP
 *          of SURFACE_BROWSER_PAGE_MAX bytes holds fewer pixels than that. */
static int whole_decode_too_large(const uint8_t *raw, uint32_t len)
{
    static const uint8_t png[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n' };

    if (len < 24u || memcmp(raw, png, sizeof png) != 0) return 0;
    return (uint64_t)be32(raw + 16) * be32(raw + 20) >
           SURFACE_BROWSER_IMAGE_WHOLE_PIXELS;
}

/** @brief Worker: decode the job's bytes, reduced to fit, onto its paper. */
static void decode_run(void *ctx)
{
    decode_job_t *job = ctx;
    tiku_image_t dec;
    unsigned pr = (job->paper >> 16) & 255u, pg = (job->paper >> 8) & 255u;
    unsigned pb = job->paper & 255u;
    int usable = !whole_decode_too_large(job->raw, job->raw_len) &&
                 !tiku_work_cancelled(ctx);

    memset(&dec, 0, sizeof dec);
    if (usable && tiku_image_decode_fit(job->raw, job->raw_len, job->max_w,
                                        SURFACE_BROWSER_IMAGE_H_MAX,
                                        &dec) != TIKU_IMG_OK) {
        usable = 0;
    }
    free(job->raw);
    job->raw = NULL;
    if (!usable) return;
    if (dec.w < SURFACE_BROWSER_IMAGE_SIDE_MIN ||
        dec.h < SURFACE_BROWSER_IMAGE_SIDE_MIN) {
        tiku_image_free(&dec);
        return;
    }
    for (size_t i = 0u; i < (size_t)dec.w * (size_t)dec.h; i++) {
        uint32_t p = dec.px[i];
        unsigned a = p >> 24;
        unsigned r = (((p >> 16) & 255u) * a + pr * (255u - a) + 127u) / 255u;
        unsigned g = (((p >> 8) & 255u) * a + pg * (255u - a) + 127u) / 255u;
        unsigned b = ((p & 255u) * a + pb * (255u - a) + 127u) / 255u;

        dec.px[i] = (r << 16) | (g << 8) | b;
    }
    job->image = dec;
}

/** @brief Loop thread: keep the decoded picture when the page has room. */
static void decode_done(void *ctx)
{
    decode_job_t *job = ctx;
    surface_browser_images_t *im = job->set;
    surface_browser_image_t *it;
    uint32_t pixels = (uint32_t)job->image.w * (uint32_t)job->image.h;

    if (job->number != wanted_decode) return;
    wanted_decode = 0u;
    it = &im->item[job->index];
    im->current = -1;
    if (job->image.px != NULL &&
        pixels <= SURFACE_BROWSER_IMAGES_PIXELS - im->pixels) {
        it->image = job->image;
        job->image.px = NULL;
        it->state = SURFACE_BROWSER_IMAGE_READY;
        im->pixels += pixels;
        im->changed = 1;
    } else {
        it->state = SURFACE_BROWSER_IMAGE_FAILED;
    }
}

static void decode_free(void *ctx)
{
    decode_job_t *job = ctx;

    free(job->raw);
    tiku_image_free(&job->image);
    free(job);
}

/** @brief Hand @p raw, the bytes of item @p index, to a worker.  The bytes
 *         are the job's from here. */
static void decode_post(surface_browser_images_t *im, int index,
                        uint8_t *raw, uint32_t raw_len)
{
    decode_job_t *job = calloc(1u, sizeof *job);
    tiku_work_job_t work;

    if (job == NULL) {
        free(raw);
        im->item[index].state = SURFACE_BROWSER_IMAGE_FAILED;
        im->current = -1;
        return;
    }
    job->set = im;
    job->index = index;
    job->raw = raw;
    job->raw_len = raw_len;
    job->max_w = im->max_w;
    job->paper = TIKU_C_DOC;
    if (++decode_counter == 0u) decode_counter = 1u;
    job->number = decode_counter;

    memset(&work, 0, sizeof work);
    work.run = decode_run;
    work.done = decode_done;
    work.free = decode_free;
    work.ctx = job;
    snprintf(work.key, sizeof work.key, "%s", SURFACE_BROWSER_IMAGES_WORK_KEY);
    if (tiku_work_post_slow(&work) != 0) {
        decode_free(job);
        im->item[index].state = SURFACE_BROWSER_IMAGE_FAILED;
        im->current = -1;
        return;
    }
    wanted_decode = decode_counter;
    im->item[index].state = SURFACE_BROWSER_IMAGE_DECODING;
}

/*---------------------------------------------------------------------------*/
/* THE SET                                                                   */
/*---------------------------------------------------------------------------*/

void surface_browser_images_clear(surface_browser_images_t *im)
{
    if (im == NULL) return;
    if (im->req_id != 0u) surface_browser_fetch_cancel(im->req_id);
    if (im->current >= 0 && im->current < im->count &&
        im->item[im->current].state == SURFACE_BROWSER_IMAGE_DECODING) {
        (void)tiku_work_cancel(SURFACE_BROWSER_IMAGES_WORK_KEY);
        wanted_decode = 0u;
    }
    for (int i = 0; i < im->count; i++) tiku_image_free(&im->item[i].image);
    memset(im, 0, sizeof *im);
    im->current = -1;
}

void surface_browser_images_page(surface_browser_images_t *im,
                                 const tiku_doc_t *doc,
                                 const surface_browser_url_t *base, int max_w)
{
    if (im == NULL) return;
    surface_browser_images_clear(im);
    if (doc == NULL || base == NULL) return;
    im->base = *base;
    im->max_w = max_w < SURFACE_BROWSER_IMAGE_W_MAX ? max_w
                                                    : SURFACE_BROWSER_IMAGE_W_MAX;
    if (im->max_w < SURFACE_BROWSER_IMAGE_SIDE_MIN) {
        im->max_w = SURFACE_BROWSER_IMAGE_SIDE_MIN;
    }
    for (int i = 0; i < doc->nimage &&
                    im->count < SURFACE_BROWSER_IMAGES_MAX; i++) {
        const char *src = doc->image[i].src == TIKU_DOC_NONE
                              ? "" : tiku_doc_text(doc, doc->image[i].src);
        surface_browser_url_t address;

        if (src[0] == '\0' || strlen(src) >= sizeof im->item[0].src ||
            find(im, src) >= 0 || !picture_address(im, src, &address)) {
            continue;
        }
        snprintf(im->item[im->count].src, sizeof im->item[0].src, "%s", src);
        im->item[im->count].state = SURFACE_BROWSER_IMAGE_WAITING;
        im->count++;
    }
}

int surface_browser_images_busy(const surface_browser_images_t *im)
{
    if (im == NULL) return 0;
    for (int i = 0; i < im->count; i++) {
        if (im->item[i].state != SURFACE_BROWSER_IMAGE_READY &&
            im->item[i].state != SURFACE_BROWSER_IMAGE_FAILED) {
            return 1;
        }
    }
    return 0;
}

/** @brief Start the fetch of the first WAITING picture. */
static void start_next(surface_browser_images_t *im)
{
    for (int i = 0; i < im->count; i++) {
        surface_browser_url_t address;

        if (im->item[i].state != SURFACE_BROWSER_IMAGE_WAITING) continue;
        im->req_id = picture_address(im, im->item[i].src, &address)
                         ? surface_browser_fetch_start_binary(&address) : 0u;
        if (im->req_id == 0u) {
            im->item[i].state = SURFACE_BROWSER_IMAGE_FAILED;
            continue;
        }
        im->item[i].state = SURFACE_BROWSER_IMAGE_LOADING;
        im->current = i;
        return;
    }
}

int surface_browser_images_tick(surface_browser_images_t *im)
{
    int changed;

    if (im == NULL) return 0;
    if (im->req_id != 0u) {
        surface_browser_fetch_status_t fs;
        uint32_t id = im->req_id;

        surface_browser_fetch_poll(id, &fs);
        if (fs.state == SURFACE_BROWSER_FETCH_DONE) {
            uint32_t len = 0u;
            uint8_t *raw = (fs.status_code == 200u && !fs.truncated)
                               ? surface_browser_fetch_take(id, &len) : NULL;

            im->req_id = 0u;
            if (raw != NULL) {
                decode_post(im, im->current, raw, len);
            } else {
                surface_browser_fetch_release(id);
                im->item[im->current].state = SURFACE_BROWSER_IMAGE_FAILED;
                im->current = -1;
            }
        } else if (fs.state == SURFACE_BROWSER_FETCH_ERROR ||
                   fs.state == SURFACE_BROWSER_FETCH_IDLE) {
            /* IDLE: the transport no longer knows the request, which
             * another fetch replaced. */
            surface_browser_fetch_release(id);
            im->req_id = 0u;
            im->item[im->current].state = SURFACE_BROWSER_IMAGE_FAILED;
            im->current = -1;
        }
    }
    if (im->current < 0) start_next(im);
    changed = im->changed;
    im->changed = 0;
    return changed;
}

int surface_browser_images_size(void *ctx, const char *src, int *w, int *h)
{
    const surface_browser_images_t *im = ctx;
    int i = (im != NULL && src != NULL) ? find(im, src) : -1;

    if (i < 0 || im->item[i].state != SURFACE_BROWSER_IMAGE_READY) return 0;
    *w = im->item[i].image.w;
    *h = im->item[i].image.h;
    return 1;
}

void surface_browser_images_draw(const surface_browser_images_t *im,
                                 tiku_surface_t *s, const char *src,
                                 tiku_rect_t where)
{
    int i = (im != NULL && s != NULL && src != NULL) ? find(im, src) : -1;
    tiku_surface_t picture;

    if (i < 0 || im->item[i].state != SURFACE_BROWSER_IMAGE_READY) return;
    memset(&picture, 0, sizeof picture);
    picture.px = im->item[i].image.px;
    picture.w = im->item[i].image.w;
    picture.h = im->item[i].image.h;
    picture.scale = 1;
    tiku_blend_scaled(s, where, &picture, 1.0f);
}

int surface_browser_images_ready(const surface_browser_images_t *im)
{
    int n = 0;

    for (int i = 0; im != NULL && i < im->count; i++) {
        if (im->item[i].state == SURFACE_BROWSER_IMAGE_READY) n++;
    }
    return n;
}
