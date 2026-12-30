/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * presentation.c - Frame conversion and damage tracking
 *
 * Converts changed regions in chunks and accumulates damage separately for
 * each scanout buffer. A plane's picture goes into the buffers in place of
 * the frame's pixels.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "../../system/product/surface_panel.h"
#include "presentation.h"
#include "../../desktop/mouse.h"
#include <string.h>

/*---------------------------------------------------------------------------*/
/* PRIVATE TYPES                                                             */
/*---------------------------------------------------------------------------*/

enum { IDLE, CONVERT, SUBMIT, WAIT };

/* Where a step's pixels come from: the frame, the buffer submitted last, the
 * plane's picture, or the frame's pixels that show above the picture. */
enum { FROM_FRAME, FROM_BUFFER, PICTURE, ABOVE };

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/** @brief Test complete pointer spans without overflowing their end addresses. */
static int disjoint(const void *a, size_t an, const void *b, size_t bn)
{
    uintptr_t x = (uintptr_t)a, y = (uintptr_t)b;
    return x <= UINTPTR_MAX - an && y <= UINTPTR_MAX - bn &&
        (x + an <= y || y + bn <= x);
}

/** @brief Union two valid on-screen rectangles; zero width denotes empty. */
static tiku_rect_t unite(tiku_rect_t a, tiku_rect_t b)
{
    if (!a.w) return b;
    if (!b.w) return a;
    int x = a.x < b.x ? a.x : b.x, y = a.y < b.y ? a.y : b.y;
    int right = a.x + a.w > b.x + b.w ? a.x + a.w : b.x + b.w;
    int bottom = a.y + a.h > b.y + b.h ? a.y + a.h : b.y + b.h;
    return (tiku_rect_t){x, y, right - x, bottom - y};
}

/** @brief Pixels in a rectangle; zero width denotes empty. */
static uint32_t area(tiku_rect_t r)
{
    return r.w > 0 ? (uint32_t)r.w * (uint32_t)r.h : 0u;
}

/**
 * @brief Add @p r to one buffer's parts.
 * @note Two parts merge while their union is at most twice their area; past
 * SURFACE_PRESENT_PARTS the pair whose union adds the least area merges.
 */
static void add_part(tiku_rect_t *parts, tiku_rect_t r)
{
    tiku_rect_t all[SURFACE_PRESENT_PARTS + 1];
    unsigned n = 0;
    for (unsigned i = 0; i < SURFACE_PRESENT_PARTS; ++i)
        if (parts[i].w) all[n++] = parts[i];
    all[n++] = r;
    for (;;) {
        unsigned a = 0, b = 0, near = 0;
        uint32_t least = UINT32_MAX;
        for (unsigned i = 0; i < n && !near; ++i)
            for (unsigned j = i + 1; j < n && !near; ++j) {
                uint32_t joined = area(unite(all[i], all[j]));
                uint32_t apart = area(all[i]) + area(all[j]);
                uint32_t growth = joined > apart ? joined - apart : 0u;
                near = joined <= 2u * apart;
                if (near || growth < least) { a = i; b = j; least = growth; }
            }
        if (!near && n <= SURFACE_PRESENT_PARTS) break;
        all[a] = unite(all[a], all[b]);
        all[b] = all[--n];
    }
    for (unsigned i = 0; i < SURFACE_PRESENT_PARTS; ++i)
        parts[i] = i < n ? all[i] : (tiku_rect_t){0};
}

/* The touch mark: a disc of radius MARK_R, a one-pixel dark edge, a white
 * ring two pixels wide and a half-tone selection blue inside, so it reads on
 * the white lists and on the blue desk alike. */
#define MARK_R 14
#define MARK_EDGE 0x2104u
#define MARK_RING 0xffffu
#define MARK_FILL 0x3333u

/** @brief The part of the screen a mark centred on (@p x, @p y) covers. */
static tiku_rect_t mark_rect(int x, int y, int size, int hotspot)
{
    int x0 = x - hotspot, y0 = y - hotspot;
    int x1 = x0 + size, y1 = y0 + size;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > SURFACE_DESKTOP_W) x1 = SURFACE_DESKTOP_W;
    if (y1 > SURFACE_DESKTOP_H) y1 = SURFACE_DESKTOP_H;
    return x1 > x0 && y1 > y0 ? (tiku_rect_t){x0, y0, x1 - x0, y1 - y0} : (tiku_rect_t){0};
}

/** @brief Put back the pixels buffer @p b's mark covers. */
static void unmark(surface_presentation_t *p, unsigned b)
{
    tiku_rect_t r = p->marked[b];
    for (int row = 0; row < r.h; ++row)
        memcpy(p->buffers[b] + (r.y + row) * SURFACE_DESKTOP_W + r.x, p->under[b] + row * r.w,
            (size_t)r.w * sizeof(uint16_t));
    p->marked[b] = (tiku_rect_t){0};
}

/* Each row runs from bit 0 at the left to bit 15 at the right. Shapes
 * follow tiku_host_set_cursor: arrow, text, horizontal, vertical and
 * diagonal resize, and hand. */
static const uint16_t cursors[][16] = {
    {1,3,7,15,31,63,127,255,511,1023,2047,127,123,241,240,96},
    {0,0x0770,0x03e0,0x01c0,0x01c0,0x01c0,0x01c0,0x01c0,
     0x01c0,0x01c0,0x01c0,0x01c0,0x03e0,0x0770},
    {0,0,0,0,0x1008,0x300c,0x7ffe,0xffff,0x7ffe,0x300c,0x1008},
    {0x0080,0x01c0,0x03e0,0x07f0,0x01c0,0x01c0,0x01c0,0x01c0,
     0x01c0,0x01c0,0x01c0,0x07f0,0x03e0,0x01c0,0x0080},
    {0,0x007e,0x003e,0x001e,0x003e,0x0076,0x00e2,0x01c0,
     0x0380,0x4700,0x6e00,0x7c00,0x7800,0x7c00,0x7e00},
    {0x0030,0x0078,0x0078,0x0078,0x03f8,0x0ff8,0x1ff8,0x1ffb,
     0x1fff,0x1ffe,0x1ffc,0x0ff8,0x0ff0,0x07f0,0x07f0}
};

int surface_cursor_pixel(int shape, int size, int x, int y)
{
    if (shape < 0 || shape >= (int)(sizeof cursors / sizeof cursors[0]) ||
        x < 0 || y < 0 || x >= size || y >= size) return -1;
    x = x * 16 / size;
    y = y * 16 / size;
    const uint16_t *rows = cursors[shape];
    unsigned bit = 1u << x;
    if (!(rows[y] & bit)) return -1;
    if (x == 0 || y == 0 || y == 15 || !(rows[y-1] & rows[y+1] & bit) ||
        !(rows[y] & (bit >> 1)) || !(rows[y] & (bit << 1))) return 0;
    return 0xffff;
}

/** @brief Draw the wanted mark into buffer @p b, keeping the pixels it covers. */
static void mark(surface_presentation_t *p, unsigned b)
{
    unmark(p, b);
    p->drawn[b] = p->mark_seq;
    if (!p->mark_on) return;
    int cursor = p->mark_on == 2;
    int size = cursor ? p->cursor_size : SURFACE_MARK_SIZE;
    int hotspot = cursor ? (p->cursor_shape == 0 ? 0 : 7 * size / 16) : size / 2;
    tiku_rect_t r = mark_rect(p->mark_x, p->mark_y, size, hotspot);
    for (int row = 0; row < r.h; ++row) {
        uint16_t *line = p->buffers[b] + (r.y + row) * SURFACE_DESKTOP_W + r.x;
        int dy = r.y + row - p->mark_y;
        memcpy(p->under[b] + row * r.w, line, (size_t)r.w * sizeof(uint16_t));
        for (int i = 0; i < r.w; ++i) {
            int dx = r.x + i - p->mark_x, d = dx * dx + dy * dy;
            if (cursor) {
                int color = surface_cursor_pixel(p->cursor_shape, size, dx + hotspot, dy + hotspot);
                if (color >= 0) line[i] = (uint16_t)color;
                continue;
            }
            if (d > MARK_R * MARK_R) continue;
            if (d > (MARK_R - 1) * (MARK_R - 1)) line[i] = MARK_EDGE;
            else if (d > (MARK_R - 3) * (MARK_R - 3)) line[i] = MARK_RING;
            else line[i] = (uint16_t)(((line[i] & 0xf7deu) >> 1) + ((MARK_FILL & 0xf7deu) >> 1));
        }
    }
    p->marked[b] = r;
}

/** @brief Bring the buffer on show to the wanted mark and make the change visible. */
static void mark_front(surface_presentation_t *p)
{
    unsigned f = p->front;
    if (p->drawn[f] == p->mark_seq) return;
    tiku_rect_t was = p->marked[f];
    mark(p, f);
    tiku_rect_t changed = unite(was, p->marked[f]);
    if (p->mark_on == 2 && was.w && p->marked[f].w &&
        area(changed) > 2 * (area(was) + area(p->marked[f]))) {
        (void)p->ops->amend(p->context, f, was);
        changed = p->marked[f];
    }
    if (changed.w) (void)p->ops->amend(p->context, f, changed);
}

/** @brief Whether the buffer on show may change in place: none is on its
 *  way to the panel, none is being submitted and no step reads the front. */
static int settled(const surface_presentation_t *p)
{
    return !p->flying && p->phase != SUBMIT && !(p->phase == CONVERT && p->copies);
}

/** @brief Draw a mark that waited for the panel, once the front may change. */
static void follow(surface_presentation_t *p)
{
    if (!p->failed && p->ops->amend && settled(p)) mark_front(p);
}

/**
 * @brief Ask the panel once after the flight.
 * @return OK when no buffer is on its way or the flight is on show from now,
 * BUSY while it is on its way, ERROR when the transport retired it.
 */
static tiku_present_result_t look(surface_presentation_t *p)
{
    tiku_present_result_t result;

    if (!p->flying) return TIKU_PRESENT_OK;
    result = p->ops->poll(p->context, p->flight_ticket);
    if (result == TIKU_PRESENT_OK) {
        p->front = p->flight;
        p->flying = 0;
    } else if (result == TIKU_PRESENT_ERROR) {
        p->flying = 0;
        p->failed = 1;
    } else {
        result = TIKU_PRESENT_BUSY;
    }
    return result;
}

static void set_mark(surface_presentation_t *p, int on, int shape, int size, int x, int y)
{
    if (!p || !p->ops || !p->ops->amend || p->failed) return;
    if (p->phase != WAIT && p->phase != SUBMIT) (void)look(p);
    if (!(on == p->mark_on && (!on || (shape == p->cursor_shape && size == p->cursor_size &&
        x == p->mark_x && y == p->mark_y)))) {
        p->cursor_shape = shape; p->cursor_size = size;
        p->mark_on = on; p->mark_x = x; p->mark_y = y; ++p->mark_seq;
    }
    /* A buffer on its way to the panel keeps the front as it is until it lands. */
    follow(p);
}

void surface_presentation_mark(surface_presentation_t *p, int on, int x, int y)
{
    set_mark(p, on != 0, 0, SURFACE_MARK_SIZE, x, y);
}

void surface_presentation_cursor(surface_presentation_t *p, int shape, int size, int x, int y)
{
    if (shape >= (int)(sizeof cursors / sizeof cursors[0])) shape = 0;
    if (size < 1 || size > SURFACE_MARK_SIZE) size = SURFACE_CURSOR_NORMAL;
    set_mark(p, shape < 0 ? 0 : 2, shape, size, x, y);
}

static int same_rect(tiku_rect_t a, tiku_rect_t b)
{
    return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h;
}

static int overlap(tiku_rect_t a, tiku_rect_t b)
{
    return a.w > 0 && b.w > 0 && a.x < b.x + b.w && b.x < a.x + a.w &&
        a.y < b.y + b.h && b.y < a.y + a.h;
}

/** @brief The pieces of @p a outside @p b: the bands above and below @p b
 *  across @p a, then what lies left and right of @p b between them.
 *  @return How many of @p out are set, 0 when @p b covers @p a. */
static unsigned outside(tiku_rect_t a, tiku_rect_t b, tiku_rect_t out[4])
{
    int ax = a.x + a.w, ay = a.y + a.h, bx = b.x + b.w, by = b.y + b.h;
    int top = b.y > a.y ? b.y : a.y, bottom = by < ay ? by : ay;
    unsigned n = 0;

    if (!overlap(a, b)) {
        out[0] = a;
        return 1;
    }
    if (b.y > a.y) out[n++] = (tiku_rect_t){a.x, a.y, a.w, b.y - a.y};
    if (by < ay) out[n++] = (tiku_rect_t){a.x, by, a.w, ay - by};
    if (b.x > a.x) out[n++] = (tiku_rect_t){a.x, top, b.x - a.x, bottom - top};
    if (bx < ax) out[n++] = (tiku_rect_t){bx, top, ax - bx, bottom - top};
    return n;
}

/** @brief A copy takes the mark of the buffer it reads with it: put the
 *  pixels under that mark in its place inside @p r. */
static void lift(surface_presentation_t *p, unsigned to, unsigned from, tiku_rect_t r)
{
    tiku_rect_t m = p->marked[from];
    int x0 = r.x > m.x ? r.x : m.x, y0 = r.y > m.y ? r.y : m.y;
    int x1 = r.x + r.w < m.x + m.w ? r.x + r.w : m.x + m.w;
    int y1 = r.y + r.h < m.y + m.h ? r.y + r.h : m.y + m.h;

    if (!m.w) return;
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x)
            p->buffers[to][y * SURFACE_DESKTOP_W + x] = p->under[from][(y - m.y) * m.w + (x - m.x)];
}

/** @brief Step past the steps that are done; zero once none remains. */
static int next_step(surface_presentation_t *p)
{
    while (p->step < p->steps_n) {
        const surface_step_t *s = &p->steps[p->step];

        if (p->y < (unsigned)(s->rect.y + s->rect.h)) return 1;
        if (s->kind == FROM_BUFFER) lift(p, p->back, p->from, s->rect);
        if (s->kind == PICTURE) p->shown[p->back] = p->plane_seq;
        if (++p->step < p->steps_n) {
            p->x = (unsigned)p->steps[p->step].rect.x;
            p->y = (unsigned)p->steps[p->step].rect.y;
        }
    }
    return 0;
}

static uint16_t rgb565(uint32_t color)
{
    return (uint16_t)(((color >> 8) & 0xf800u) | ((color >> 5) & 0x07e0u) | ((color >> 3) & 0x001fu));
}

/** @brief Do at most @p remaining pixels of the step's current row on the CPU. */
static void row(surface_presentation_t *p, unsigned *remaining)
{
    const surface_step_t *s = &p->steps[p->step];
    unsigned right = (unsigned)(s->rect.x + s->rect.w), count = right - p->x;
    uint16_t *to = p->buffers[p->back] + p->y * SURFACE_DESKTOP_W + p->x;
    const uint32_t *source = NULL;

    if (count > *remaining) count = *remaining;
    if (s->kind == FROM_FRAME || s->kind == ABOVE)
        source = (const uint32_t *)((const unsigned char *)p->source.pixels + p->y * p->source.stride) + p->x;
    if (s->kind == FROM_FRAME) {
        for (unsigned i = 0; i < count; ++i) to[i] = rgb565(source[i]);
    } else if (s->kind == FROM_BUFFER) {
        memcpy(to, p->buffers[p->from] + p->y * SURFACE_DESKTOP_W + p->x, count * sizeof *to);
    } else if (s->kind == PICTURE) {
        const surface_plane_t *plane = &p->plane;
        const uint16_t *from = plane->pixels +
            (size_t)((p->y - (unsigned)plane->at.y) * 16u / plane->scale) * plane->stride;

        for (unsigned i = 0; i < count; ++i)
            to[i] = from[(p->x + i - (unsigned)plane->at.x) * 16u / plane->scale];
    } else {
        for (unsigned i = 0; i < count; ++i)
            if ((source[i] & 0xffffffu) != SURFACE_PLANE_KEY) to[i] = rgb565(source[i]);
    }
    p->x += count;
    *remaining -= count;
    if (p->x == right) { p->x = (unsigned)s->rect.x; ++p->y; }
}

/** @brief Start the step at its corner in hardware.
 *  @return 0 started, 1 ask again, -1 refused, -2 without hardware for it. */
static int start(surface_presentation_t *p)
{
    const surface_step_t *s = &p->steps[p->step];

    if (s->kind == FROM_FRAME && p->ops->convert)
        return p->ops->convert(p->context, p->back, &p->source, s->rect);
    if (s->kind == FROM_BUFFER && p->ops->copy)
        return p->ops->copy(p->context, p->back, p->from, s->rect);
    if (s->kind == PICTURE && p->ops->picture)
        return p->ops->picture(p->context, p->back, &p->plane);
    return -2;
}

static void add_step(surface_presentation_t *p, unsigned kind, tiku_rect_t r)
{
    if (r.w <= 0 || r.h <= 0 || p->steps_n == SURFACE_PRESENT_STEPS) return;
    p->steps[p->steps_n++] = (surface_step_t){r, kind};
    p->region = unite(p->region, r);
    p->convert_px += area(r);
}

/** @brief Choose the buffer to work on and list what it lacks. */
static void begin(surface_presentation_t *p)
{
    int framed = p->source.owner != NULL;
    int due;

    p->back = p->front ^ 1u;
    if (p->count > 2u) {
        /* Of the buffers neither on show nor on their way, the one that lacks least. */
        uint32_t least = UINT32_MAX;

        for (unsigned b = 0; b < p->count; ++b) {
            uint32_t lacks = 0;

            if (b == p->front || (p->flying && b == p->flight)) continue;
            for (unsigned i = 0; i < SURFACE_PRESENT_PARTS; ++i) lacks += area(p->pending[b][i]);
            if (lacks < least) { least = lacks; p->back = b; }
        }
    }
    p->from = p->newest;
    p->region = (tiku_rect_t){0};
    p->convert_px = 0;
    p->steps_n = p->step = 0;
    p->copies = 0;
    due = p->plane.pixels && p->shown[p->back] != p->plane_seq;
    for (unsigned i = 0; i < SURFACE_PRESENT_PARTS; ++i) {
        tiku_rect_t part = p->pending[p->back][i], pieces[4];
        unsigned n;

        if (!part.w) continue;
        n = outside(part, p->plane.pixels ? p->plane.at : (tiku_rect_t){0}, pieces);
        /* A part of the frame that changed under the picture puts it again. */
        if (p->plane.pixels && overlap(part, p->plane.at)) due = 1;
        for (unsigned k = 0; k < n; ++k) add_step(p, framed ? FROM_FRAME : FROM_BUFFER, pieces[k]);
        if (!framed && n) p->copies = 1;
    }
    if (due) {
        add_step(p, PICTURE, p->plane.at);
        if (framed) add_step(p, ABOVE, p->plane.over);
    }
    p->cpu = 0;
    p->x = (unsigned)p->steps[0].rect.x; p->y = (unsigned)p->steps[0].rect.y;
    /* The back buffer is brought up to date without the mark it held when shown. */
    unmark(p, p->back);
    p->phase = CONVERT;
}

int surface_presentation_init(surface_presentation_t *p, uint16_t *a, size_t an,
    uint16_t *b, size_t bn, unsigned front, unsigned budget, uint64_t *sequence,
    const surface_scanout_ops_t *ops, void *context)
{
    if (!p || !a || !b || an < SURFACE_SCANOUT_BYTES || bn < SURFACE_SCANOUT_BYTES ||
        ((uintptr_t)a & 63u) || ((uintptr_t)b & 63u) ||
        !disjoint(a, SURFACE_SCANOUT_BYTES, b, SURFACE_SCANOUT_BYTES) || front > 1 || !budget || budget > 4096 ||
        !sequence || !ops || !ops->submit || !ops->poll) return 0;
    *p = (surface_presentation_t){.buffers = {a, b}, .count = 2, .front = front,
        .pixel_budget = budget, .sequence = sequence, .ops = ops, .context = context,
        .pending = {{{0, 0, SURFACE_DESKTOP_W, SURFACE_DESKTOP_H}}, {{0, 0, SURFACE_DESKTOP_W, SURFACE_DESKTOP_H}}}};
    return 1;
}

int surface_presentation_third(surface_presentation_t *p, uint16_t *c, size_t cn)
{
    if (!p || !p->ops || !p->ops->queued || p->count != 2u || p->phase || p->flying || p->failed ||
        !c || cn < SURFACE_SCANOUT_BYTES || ((uintptr_t)c & 63u) ||
        !disjoint(c, SURFACE_SCANOUT_BYTES, p->buffers[0], SURFACE_SCANOUT_BYTES) ||
        !disjoint(c, SURFACE_SCANOUT_BYTES, p->buffers[1], SURFACE_SCANOUT_BYTES)) return 0;
    p->buffers[2] = c;
    p->pending[2][0] = (tiku_rect_t){0, 0, SURFACE_DESKTOP_W, SURFACE_DESKTOP_H};
    p->count = 3;
    return 1;
}

int surface_presentation_plane(surface_presentation_t *p, const surface_plane_t *plane)
{
    static const surface_plane_t none;

    if (!p || !p->ops || p->phase || p->failed) return 0;
    if (!plane || !plane->pixels) {
        plane = &none;
    } else {
        tiku_rect_t at = plane->at, over = plane->over;

        if (((uintptr_t)plane->pixels & 1u) || !plane->w || !plane->h || plane->stride < plane->w ||
            !plane->scale || plane->scale > 0xfffu || plane->w > 16383u || plane->h > 16383u ||
            at.x < 0 || at.y < 0 || at.w <= 0 || at.h <= 0 || at.w > SURFACE_DESKTOP_W - at.x ||
            at.h > SURFACE_DESKTOP_H - at.y || (unsigned)at.w != plane->w * plane->scale / 16u ||
            (unsigned)at.h != plane->h * plane->scale / 16u ||
            (over.w && (over.w < 0 || over.h <= 0 || over.x < at.x || over.y < at.y ||
                        over.x + over.w > at.x + at.w || over.y + over.h > at.y + at.h))) return 0;
        for (unsigned i = 0; i < p->count; ++i)
            if (!disjoint(plane->pixels, (size_t)plane->stride * plane->h * sizeof(uint16_t),
                          p->buffers[i], SURFACE_SCANOUT_BYTES)) return 0;
    }
    if (plane->pixels == p->plane.pixels && plane->stride == p->plane.stride && plane->w == p->plane.w &&
        plane->h == p->plane.h && plane->scale == p->plane.scale && plane->serial == p->plane.serial &&
        same_rect(plane->at, p->plane.at) && same_rect(plane->over, p->plane.over)) return 1;
    if (p->plane.pixels && !same_rect(plane->at, p->plane.at)) {
        /* Where the picture was, every buffer lacks the frame. */
        for (unsigned i = 0; i < p->count; ++i) add_part(p->pending[i], p->plane.at);
        p->needs_frame = 1;
    }
    p->plane = *plane;
    if (++p->plane_seq == 0u) ++p->plane_seq;
    return 1;
}

int surface_presentation_stale(const surface_presentation_t *p)
{
    return p && p->plane.pixels && p->valid && p->shown[p->newest] != p->plane_seq;
}

tiku_present_result_t surface_presentation_submit(void *context, const tiku_present_view_t *v)
{
    surface_presentation_t *p = context;
    if (!p || !p->ops || p->failed) return TIKU_PRESENT_ERROR;
    if (p->phase) return TIKU_PRESENT_BUSY;
    if (!v || !v->owner || !v->token || !v->pixels ||
        ((uintptr_t)v->pixels & 3u) || v->format != TIKU_PIXELS_XRGB8888 ||
        v->width != SURFACE_DESKTOP_W || v->height != SURFACE_DESKTOP_H || v->stride < SURFACE_DESKTOP_W * sizeof(uint32_t) ||
        (v->stride & 3u) || v->stride > SIZE_MAX / SURFACE_DESKTOP_H || v->bytes < v->stride * SURFACE_DESKTOP_H ||
        v->damage.x < 0 || v->damage.y < 0 || v->damage.x >= SURFACE_DESKTOP_W || v->damage.y >= SURFACE_DESKTOP_H ||
        v->damage.w <= 0 || v->damage.h <= 0 || v->damage.w > SURFACE_DESKTOP_W - v->damage.x ||
        v->damage.h > SURFACE_DESKTOP_H - v->damage.y) return TIKU_PRESENT_ERROR;
    for (unsigned i = 0; i < p->count; ++i)
        if (!disjoint(v->pixels, v->bytes, p->buffers[i], SURFACE_SCANOUT_BYTES)) return TIKU_PRESENT_ERROR;
    if (look(p) == TIKU_PRESENT_ERROR) return TIKU_PRESENT_ERROR;
    p->source = *v;
    for (unsigned i = 0; i < p->count; ++i) add_part(p->pending[i], v->damage);
    p->needs_frame = 0;
    begin(p);
    return TIKU_PRESENT_OK;
}

tiku_present_result_t surface_presentation_refresh(surface_presentation_t *p)
{
    if (!p || !p->ops || p->failed) return TIKU_PRESENT_ERROR;
    if (p->phase) return TIKU_PRESENT_BUSY;
    if (look(p) == TIKU_PRESENT_ERROR || !surface_presentation_stale(p) || p->plane.over.w ||
        p->needs_frame) return TIKU_PRESENT_ERROR;
    p->source = (tiku_present_view_t){0};
    begin(p);
    return TIKU_PRESENT_OK;
}

/** @brief End the frame, completing the source lease if conversion
 *  has not; a rejected completion retains provider state. */
static tiku_present_result_t complete(surface_presentation_t *p, tiku_present_result_t result)
{
    if (result == TIKU_PRESENT_ERROR) p->failed = 1;
    if (p->source.owner && !tiku_framebuffer_complete(p->source.owner, p->source.token, result)) {
        p->failed = 1;
        return TIKU_PRESENT_BUSY;
    }
    p->source = (tiku_present_view_t){0};
    p->phase = IDLE; p->ticket = 0; p->submitted = 0; p->copies = 0;
    return result;
}

tiku_present_result_t surface_presentation_poll(surface_presentation_t *p)
{
    tiku_present_result_t result;

    if (!p || !p->ops) return TIKU_PRESENT_ERROR;
    if (!p->phase) {
        /* A buffer on its way with no frame in work is looked after here. */
        if (!p->failed && look(p) == TIKU_PRESENT_OK) follow(p);
        return p->failed ? TIKU_PRESENT_ERROR : TIKU_PRESENT_OK;
    }
    if (p->failed) return TIKU_PRESENT_BUSY;
    if (p->phase == CONVERT) {
        unsigned remaining = p->pixel_budget;

        if (p->flying) {
            result = look(p);
            if (result == TIKU_PRESENT_ERROR) return complete(p, result);
            /* Landed: a mark that waited for it is drawn on the new front. */
            if (result == TIKU_PRESENT_OK) follow(p);
        }
        if (p->hw) {
            int state = p->ops->convert_poll(p->context);
            if (state > 0) return TIKU_PRESENT_BUSY;
            p->hw = 0;
            /* A step done moves on; a failed one the CPU does again. */
            if (state == 0) p->y = (unsigned)(p->steps[p->step].rect.y + p->steps[p->step].rect.h);
            else p->cpu = 1;
        }
        while (remaining && next_step(p)) {
            const tiku_rect_t r = p->steps[p->step].rect;

            /* Each step starts at its corner here: the hardware takes it whole. */
            if (!p->cpu && p->x == (unsigned)r.x && p->y == (unsigned)r.y) {
                int started = start(p);

                if (started == 0) p->hw = 1;
                if (started == 0 || started == 1) return TIKU_PRESENT_BUSY;
                if (started == -1) p->cpu = 1;
            }
            row(p, &remaining);
        }
        if (!next_step(p)) {
            /* The frame goes out with the mark, so a flip never hides it. */
            if (p->ops->amend) {
                mark(p, p->back);
                p->region = unite(p->region, p->marked[p->back]);
            }
            p->copies = 0;
            /* The source is not read again.  An early lease ends here, and
             * its owner draws the next frame while this one goes to the panel. */
            if (p->early && p->source.owner) {
                if (!tiku_framebuffer_complete(p->source.owner, p->source.token, TIKU_PRESENT_OK)) {
                    p->failed = 1;
                    return TIKU_PRESENT_BUSY;
                }
                p->source = (tiku_present_view_t){0};
            }
            /* The panel takes one buffer at a time: a flight lands first. */
            p->phase = p->flying ? WAIT : SUBMIT;
        }
        return TIKU_PRESENT_BUSY;
    }
    if (p->phase == WAIT) {
        result = look(p);
        if (result == TIKU_PRESENT_BUSY) return result;
        if (p->submitted || result == TIKU_PRESENT_ERROR) {
            result = complete(p, result);
            /* A mark moved or lifted while the buffer was on its way follows now. */
            if (result == TIKU_PRESENT_OK) follow(p);
            return result;
        }
        follow(p);
        p->phase = SUBMIT;
        return TIKU_PRESENT_BUSY;
    }
    if (!p->submitted) {
        if (!p->ticket) {
            if (*p->sequence == UINT64_MAX) return complete(p, TIKU_PRESENT_ERROR);
            p->ticket = ++*p->sequence;
        }
        result = p->ops->submit(p->context, p->back, p->region, p->ticket);
        if (result == TIKU_PRESENT_ERROR) return complete(p, result);
        if (result == TIKU_PRESENT_OK) {
            p->submitted = 1;
            p->flying = 1; p->flight = p->back; p->flight_ticket = p->ticket;
            p->newest = p->back; p->valid = 1;
            for (unsigned i = 0; i < SURFACE_PRESENT_PARTS; ++i) p->pending[p->back][i] = (tiku_rect_t){0};
            if (p->count == 2u) p->phase = WAIT;
        }
        return TIKU_PRESENT_BUSY;
    }
    /* With a third buffer the frame ends when the panel has this one. */
    result = look(p);
    if (result == TIKU_PRESENT_ERROR) return complete(p, result);
    if (result == TIKU_PRESENT_BUSY && !p->ops->queued(p->context, p->flight_ticket)) return result;
    result = complete(p, TIKU_PRESENT_OK);
    if (result == TIKU_PRESENT_OK) follow(p);
    return result;
}

int surface_presentation_closed(surface_presentation_t *p)
{
    if (!p) return 0;
    p->failed = 1;
    /* A hardware step still writing the back buffer ends first. */
    while (p->hw && p->ops->convert_poll(p->context) > 0) {
    }
    p->hw = 0;
    p->flying = 0;
    if (!p->phase) return 1;
    return complete(p, TIKU_PRESENT_ERROR) == TIKU_PRESENT_ERROR;
}
