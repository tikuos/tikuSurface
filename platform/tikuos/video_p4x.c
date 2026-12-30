/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * video_p4x.c - Video decoders of the ESP32-P4X
 *
 * JPEG pictures go through the chip's codec into RGB565. H.264 constrained
 * baseline runs in Espressif's software decoder on the player's worker.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "../../desktop/video_decoder.h"
#include "../../desktop/bridge_os.h"
#include <arch/esp32p4/tiku_jpeg_arch.h>
#include <kernel/memory/tiku_mem.h>
#include <kernel/threads/tiku_thread.h>
#include <basetype.h>
#include <h264bsd_decoder.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

#define LINE 64u                /* a cache line */
#define ENGINE_TRIES 100u       /* milliseconds to wait for the 2D-DMA */
#define BLOCKS 12u              /* pieces borrowed from external memory */
#define BLOCK_MIN 65536u        /* smaller ones come from the heap */
#define BLOCK_ID 0xE0u
#define HELPER_STACK 8192u
#define CHROMA_BYTES 96u        /* of colour terms for 16 columns */
#define INSIDE 0x800u           /* the library's flag for memory inside the chip */

/*---------------------------------------------------------------------------*/
/* VECTOR ROWS                                                               */
/*---------------------------------------------------------------------------*/

/** @brief The colour terms of @p n times 8 chroma samples, for
 *  surface_yuv_luma(); @p terms on a 16-byte line. */
void surface_yuv_chroma(const uint8_t *u, const uint8_t *v, int16_t *terms, unsigned n);

/** @brief @p n times 16 pixels of RGB565 from luma at @p y and the terms;
 *  every pointer on a 16-byte line. */
void surface_yuv_luma(const uint8_t *y, const int16_t *terms, uint16_t *out, unsigned n);

/*---------------------------------------------------------------------------*/
/* PICTURE MEMORY                                                            */
/*---------------------------------------------------------------------------*/

/* Pictures are borrowed from the external memory outside the desktop's heap
 * while a video is open.  The kernel thread owns the table. */
static tiku_arena_t blocks[BLOCKS];

typedef struct {
    size_t bytes;
    void *memory;
} borrow_t;

static int borrow(void *arg)
{
    borrow_t *b = arg;

    for (unsigned i = 0; i < BLOCKS; i++) {
        if (blocks[i].active) continue;
        if (tiku_tier_arena_create_span(&blocks[i], TIKU_MEM_PSRAM, 0, b->bytes, LINE,
                                        (uint8_t)(BLOCK_ID + i)) != TIKU_MEM_OK) return -1;
        b->memory = blocks[i].buf;
        return 0;
    }
    return -1;
}

static int give_back(void *arg)
{
    for (unsigned i = 0; i < BLOCKS; i++)
        if (blocks[i].active && blocks[i].buf == arg)
            return tiku_arena_destroy(&blocks[i]) == TIKU_MEM_OK ? 0 : -1;
    return -1;
}

void *surface_video_take(size_t bytes)
{
    borrow_t b = {(bytes + LINE - 1u) & ~(size_t)(LINE - 1u), NULL};

    if (b.bytes >= BLOCK_MIN && surface_os_desktop_call(borrow, &b) == 0) return b.memory;
    return aligned_alloc(LINE, b.bytes);
}

void surface_video_give(void *memory)
{
    if (memory && surface_os_desktop_call(give_back, memory) != 0) free(memory);
}

/* The H.264 library asks for part of its memory inside the chip.  p4x.ld
 * leaves a span of HP SRAM for it, handed out in order and taken back whole
 * when the last piece returns.  The kernel thread owns the arena. */
extern uint8_t __video_pool_start[], __video_pool_end[];
static tiku_arena_t inside;
static uint32_t inside_held;

static int inside_take(void *arg)
{
    borrow_t *b = arg;

    if (!inside.active &&
        tiku_arena_create_raw(&inside, __video_pool_start,
                              (tiku_mem_arch_size_t)(__video_pool_end - __video_pool_start)) != TIKU_MEM_OK)
        return -1;
    if (!(b->memory = tiku_arena_alloc(&inside, (tiku_mem_arch_size_t)b->bytes))) return -1;
    inside_held++;
    return 0;
}

static int inside_give(void *arg)
{
    (void)arg;
    if (inside_held && --inside_held == 0u) (void)tiku_arena_reset(&inside);
    return 0;
}

static int is_inside(const void *memory)
{
    return (const uint8_t *)memory >= __video_pool_start && (const uint8_t *)memory < __video_pool_end;
}

/*---------------------------------------------------------------------------*/
/* JPEG                                                                      */
/*---------------------------------------------------------------------------*/

typedef struct {
    uint16_t *px;
    size_t room;
} jpeg_t;

static int jpeg_open(void **state, const surface_video_file_t *file, surface_video_done_t done,
                     void *context, char *why, size_t why_bytes)
{
    (void)file;
    (void)done;
    (void)context;
    *state = calloc(1, sizeof(jpeg_t));
    if (*state) return 0;
    snprintf(why, why_bytes, "There is not enough memory for the decoder.");
    return -1;
}

static int jpeg_decode(void *state, uint8_t *frame, uint32_t frame_bytes, uint16_t *room,
                       size_t bytes, surface_video_picture_t *out)
{
    static const struct timespec pause = {.tv_nsec = 1000000};
    jpeg_t *j = state;
    tiku_p4_jpeg_info_t info;
    tiku_p4_picture_t picture;
    size_t need;
    uint16_t *px;
    int rc = TIKU_P4_JPEG_ERR_BUSY;

    if (tiku_p4_jpeg_info(frame, frame_bytes, &info) != TIKU_P4_JPEG_OK || info.components != 3u)
        return -1;
    if (!out) return 0;         /* no picture depends on this one */
    need = (size_t)info.pad_width * info.pad_height * sizeof *px;
    if (need > bytes && j->room < need) {
        surface_video_give(j->px);
        j->px = surface_video_take(need);
        j->room = j->px ? need : 0;
        if (!j->px) return -1;
    }
    px = need <= bytes ? room : j->px;
    picture = (tiku_p4_picture_t){px, info.pad_width, info.pad_height, 2};
    /* The desktop's drawing takes turns with the codec on the 2D-DMA. */
    for (unsigned n = 0; n < ENGINE_TRIES && rc == TIKU_P4_JPEG_ERR_BUSY; n++) {
        if (n) (void)nanosleep(&pause, NULL);
        rc = tiku_p4_jpeg_decode(frame, frame_bytes, &picture);
    }
    if (rc != TIKU_P4_JPEG_OK) return -1;
    *out = (surface_video_picture_t){.rgb = px, .rgb_stride = info.pad_width,
                                     .width = info.width, .height = info.height};
    return 0;
}

static void jpeg_close(void *state)
{
    jpeg_t *j = state;

    surface_video_give(j->px);
    free(j);
}

/*---------------------------------------------------------------------------*/
/* H.264                                                                     */
/*---------------------------------------------------------------------------*/

typedef struct {
    h264bsd_hd_t decoder;
    int16_t *chroma;            /* one row's colour terms */
    uint32_t coded_w, coded_h, crop_x, crop_y, width, height;
    int kept;                   /* later pictures refer to the last one */
    /* The helper on core 0 converts a picture while the next is decoded;
     * the words below change in atomic sections. */
    tiku_thread_t helper;
    void *stack;                /* NULL without a helper */
    tiku_waitq_t more, idle;
    int busy, quit;
    surface_video_done_t done;
    void *context;
    surface_video_picture_t in;
    uint16_t *room;
} h264_t;

/** @brief Convert the shown rows of @p in, whole blocks of 16 columns, to
 *  RGB565 at @p room. */
static void to_rgb(const h264_t *h, const surface_video_picture_t *in, uint16_t *room)
{
    for (uint32_t row = 0; row < in->height; row++) {
        if (row % 2u == 0)
            surface_yuv_chroma(in->u + row / 2u * in->c_stride, in->v + row / 2u * in->c_stride,
                               h->chroma, h->coded_w / 16u);
        surface_yuv_luma(in->y + row * in->y_stride, h->chroma, room + row * h->coded_w,
                         h->coded_w / 16u);
    }
}

static void help(void *arg)
{
    h264_t *h = arg;

    for (;;) {
        tiku_atomic_enter();
        while (!h->busy && !h->quit) (void)tiku_thread_wait(&h->more, 0);
        tiku_atomic_exit();
        if (!h->busy) tiku_thread_exit();
        to_rgb(h, &h->in, h->room);
        h->done(h->context);
        tiku_atomic_enter();
        h->busy = 0;
        tiku_thread_wake_all(&h->idle);
        tiku_atomic_exit();
    }
}

static int start_helper(void *arg)
{
    h264_t *h = arg;

    h->helper = (tiku_thread_t){.stack_base = h->stack, .stack_size = HELPER_STACK, .name = "video"};
    tiku_thread_pin_kernel(&h->helper);
    return tiku_thread_start(&h->helper, help, h);
}

static int forget_helper(void *arg) { return tiku_thread_forget(arg); }

static void h264_finish(void *state)
{
    h264_t *h = state;

    tiku_atomic_enter();
    while (h->busy) (void)tiku_thread_wait(&h->idle, 0);
    tiku_atomic_exit();
}

/** @brief Decode @p bytes with start codes; the last picture they complete
 *  goes to *@p picture. @return 0, or -1. */
static int h264_feed(h264_t *h, uint8_t *at, uint32_t bytes, uint8_t **picture)
{
    u32 left = bytes;

    while (left) {
        u32 before = left, w = 0, ht = 0, rc;
        u8 *out = NULL;

        rc = h264bsdDecode(h->decoder, at, &left, &out, &w, &ht);
        if (rc >= H264BSD_ERROR || left > before) return -1;
        /* The size comes with a picture whose settings are new, else 0. */
        if (w && ht && (w != h->coded_w || ht != h->coded_h)) return -1;
        if (rc == H264BSD_PIC_RDY && out) {
            *picture = out;
        } else if (left == before) {
            break;
        }
        at += before - left;
    }
    return 0;
}

static void h264_close(void *state)
{
    static const struct timespec pause = {.tv_nsec = 1000000};
    h264_t *h = state;

    if (h->stack) {
        tiku_atomic_enter();
        h->quit = 1;
        tiku_thread_wake_all(&h->more);
        tiku_atomic_exit();
        while (surface_os_desktop_call(forget_helper, &h->helper) != 0) (void)nanosleep(&pause, NULL);
        free(h->stack);
    }
    h264bsdShutdown(h->decoder);
    h264bsdFree(h->decoder);
    free(h->chroma);
    free(h);
}

static int h264_open(void **state, const surface_video_file_t *file, surface_video_done_t done,
                     void *context, char *why, size_t why_bytes)
{
    h264bsd_cfg_t one_task = {0};
    uint8_t config[SURFACE_VIDEO_CONFIG], *picture = NULL;
    h264_t *h = calloc(1, sizeof *h);

    if (h && !(h->decoder = h264bsdAlloc(&one_task))) {
        free(h);
        h = NULL;
    }
    if (!h) {
        snprintf(why, why_bytes, "There is not enough memory for the decoder.");
        return -1;
    }
    h->done = done;
    h->context = context;
    h->coded_w = file->coded_w;
    h->coded_h = file->coded_h;
    h->crop_x = file->crop_x;
    h->crop_y = file->crop_y;
    h->width = file->width;
    h->height = file->height;
    h->chroma = aligned_alloc(LINE, (h->coded_w / 16u * CHROMA_BYTES + LINE - 1u) & ~(size_t)(LINE - 1u));
    memcpy(config, file->config, file->config_bytes);
    if (h264_feed(h, config, file->config_bytes, &picture) != 0) {
        h264_close(h);
        snprintf(why, why_bytes, "The video's settings could not be read.");
        return -1;
    }
    h->stack = aligned_alloc(LINE, HELPER_STACK);
    if (h->stack && surface_os_desktop_call(start_helper, h) != 0) {
        free(h->stack);
        h->stack = NULL;
    }
    *state = h;
    return 0;
}

static int h264_decode(void *state, uint8_t *frame, uint32_t frame_bytes, uint16_t *room,
                       size_t bytes, surface_video_picture_t *out)
{
    h264_t *h = state;
    uint32_t half = h->coded_w / 2u, size = h->coded_w * h->coded_h;
    uint32_t corner = h->crop_y / 2u * half + h->crop_x / 2u;
    uint8_t *picture = NULL;
    int kept = surface_video_kept(frame, frame_bytes), rc;

    /* The library writes the next picture over one that is not kept. */
    if (!h->kept) h264_finish(h);
    rc = h264_feed(h, frame, frame_bytes, &picture);
    h264_finish(h);
    if (rc != 0) return -1;
    if (!picture) return 1;
    h->kept = kept;
    if (!out) return 0;
    *out = (surface_video_picture_t){
        .y = picture + h->crop_y * h->coded_w + h->crop_x,
        .u = picture + size + corner, .v = picture + size + size / 4u + corner,
        .y_stride = h->coded_w, .c_stride = half,
        .width = h->width, .height = h->height, .half_w = 1, .half_h = 1};
    /* The vector rows start on 16-byte lines and on an even row. */
    if (h->chroma && !h->crop_x && h->crop_y % 2u == 0 && ((uintptr_t)picture & 15u) == 0 &&
        (size_t)h->coded_w * h->height * sizeof *room <= bytes) {
        out->rgb = room;
        out->rgb_stride = h->coded_w;
        if (h->stack) {
            tiku_atomic_enter();
            h->in = *out;
            h->room = room;
            h->busy = 1;
            tiku_thread_wake_all(&h->more);
            tiku_atomic_exit();
            return 2;
        }
        to_rgb(h, out, room);
    }
    return 0;
}

/*---------------------------------------------------------------------------*/
/* WHAT THE H.264 LIBRARY ASKS OF ITS SYSTEM                                 */
/*---------------------------------------------------------------------------*/

/* Its memory comes from the span inside the chip when it asks for that and
 * the span has room, else from surface_video_take(). With one task it starts
 * no other and waits for none; it still makes an event group. */
void *heap_caps_malloc_prefer(size_t bytes, size_t count, ...);
void *heap_caps_calloc_prefer(size_t n, size_t bytes, size_t count, ...);
void heap_caps_free(void *p);
uint32_t esp_log_timestamp(void);
void esp_log_write(int level, const char *tag, const char *format, ...);
int xTaskCreatePinnedToCore(void (*fn)(void *), const char *name, uint32_t stack, void *arg,
                            unsigned priority, void **handle, int core);
int xTaskGenericNotify(void *task, unsigned index, uint32_t value, int action, uint32_t *before);
int xTaskGenericNotifyWait(unsigned index, uint32_t entry, uint32_t leave, uint32_t *value,
                           uint32_t ticks);
void vTaskDelete(void *task);
void *xEventGroupCreate(void);
void vEventGroupDelete(void *group);
uint32_t xEventGroupSetBits(void *group, uint32_t bits);
uint32_t xEventGroupClearBits(void *group, uint32_t bits);
uint32_t xEventGroupWaitBits(void *group, uint32_t bits, int clear, int all, uint32_t ticks);

/* The first of the count kinds of memory the caller listed is its choice. */
static void *library_take(size_t bytes, uint32_t kind)
{
    borrow_t b = {(bytes + LINE - 1u) & ~(size_t)(LINE - 1u), NULL};

    if ((kind & INSIDE) && surface_os_desktop_call(inside_take, &b) == 0) return b.memory;
    return surface_video_take(bytes);
}

void *heap_caps_malloc_prefer(size_t bytes, size_t count, ...)
{
    va_list kinds;
    uint32_t kind;

    va_start(kinds, count);
    kind = count ? va_arg(kinds, uint32_t) : 0u;
    va_end(kinds);
    return library_take(bytes, kind);
}

void *heap_caps_calloc_prefer(size_t n, size_t bytes, size_t count, ...)
{
    va_list kinds;
    uint32_t kind;
    void *p;

    va_start(kinds, count);
    kind = count ? va_arg(kinds, uint32_t) : 0u;
    va_end(kinds);
    if ((p = library_take(n * bytes, kind))) memset(p, 0, n * bytes);
    return p;
}

void heap_caps_free(void *p)
{
    if (is_inside(p)) (void)surface_os_desktop_call(inside_give, NULL);
    else surface_video_give(p);
}
uint32_t esp_log_timestamp(void) { return 0; }
void esp_log_write(int level, const char *tag, const char *format, ...)
{ (void)level; (void)tag; (void)format; }
int xTaskCreatePinnedToCore(void (*fn)(void *), const char *name, uint32_t stack, void *arg,
                            unsigned priority, void **handle, int core)
{ (void)fn; (void)name; (void)stack; (void)arg; (void)priority; (void)handle; (void)core; return 0; }
int xTaskGenericNotify(void *task, unsigned index, uint32_t value, int action, uint32_t *before)
{ (void)task; (void)index; (void)value; (void)action; (void)before; return 0; }
int xTaskGenericNotifyWait(unsigned index, uint32_t entry, uint32_t leave, uint32_t *value,
                           uint32_t ticks)
{ (void)index; (void)entry; (void)leave; (void)value; (void)ticks; return 0; }
void vTaskDelete(void *task) { (void)task; }
void *xEventGroupCreate(void) { return calloc(1, sizeof(uint32_t)); }
void vEventGroupDelete(void *group) { free(group); }
uint32_t xEventGroupSetBits(void *group, uint32_t bits) { return *(uint32_t *)group |= bits; }
uint32_t xEventGroupClearBits(void *group, uint32_t bits)
{
    uint32_t before = *(uint32_t *)group;

    *(uint32_t *)group = before & ~bits;
    return before;
}
uint32_t xEventGroupWaitBits(void *group, uint32_t bits, int clear, int all, uint32_t ticks)
{
    uint32_t now = *(uint32_t *)group;

    (void)all; (void)ticks;
    if (clear) (void)xEventGroupClearBits(group, bits);
    return now;
}

/*---------------------------------------------------------------------------*/
/* THE CODECS                                                                */
/*---------------------------------------------------------------------------*/

const surface_video_decoder_t *surface_video_decoder(int codec)
{
    static const surface_video_decoder_t jpeg = {jpeg_open, jpeg_decode, NULL, jpeg_close},
                                         h264 = {h264_open, h264_decode, h264_finish, h264_close};

    return codec == SURFACE_VIDEO_JPEG ? &jpeg : codec == SURFACE_VIDEO_H264 ? &h264 : NULL;
}
