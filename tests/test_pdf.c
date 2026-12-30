/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_pdf.c - TikuPDF window tests
 *
 * Opens the PDF reader over documents the test writes, with the board's
 * limits and a worker, and uses it by finger; counts the memory it takes,
 * and refuses it some.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "../desktop/pdf.c"
#include "tiku_pdfview.c"
#include "../foundation/tests/kits/pdf_fixture.h"
#include "tiku_fontdir.h"
#include "tiku_iconpaint.h"
#include "tiku_inflate.h"
#include <assert.h>
#include <malloc.h>
#include <unistd.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

#define SCREEN_W 1024
#define SCREEN_H 600
#define PAGES 40                /* of the long document */
#define PICTURES 4              /* of them show a picture */
#define PICTURE_W 1600          /* this wide, in dots */
#define PICTURE_H 1200
#define WINDOW_RESERVE 1048576

/*---------------------------------------------------------------------------*/
/* MEMORY                                                                    */
/*---------------------------------------------------------------------------*/

static atomic_long held, peak;  /* bytes allocated now, and at most */
static atomic_long refused_from, refused_to; /* no request of so many bytes is met */
static atomic_long room_for;    /* bytes that may be held, 0 for no bound */

void *__real_malloc(size_t bytes);
void *__real_calloc(size_t count, size_t bytes);
void *__real_realloc(void *p, size_t bytes);
void __real_free(void *p);

static int refused(size_t bytes)
{
    long most = atomic_load(&room_for);

    return ((long)bytes >= atomic_load(&refused_from) && (long)bytes < atomic_load(&refused_to)) ||
           (most != 0 && atomic_load(&held) + (long)bytes > most);
}

static void *counted(void *p)
{
    if (p != NULL) {
        long now = atomic_fetch_add(&held, (long)malloc_usable_size(p)) + (long)malloc_usable_size(p);
        long most = atomic_load(&peak);

        while (now > most && !atomic_compare_exchange_weak(&peak, &most, now)) { }
    }
    return p;
}

void *__wrap_malloc(size_t bytes)
{
    return refused(bytes) ? NULL : counted(__real_malloc(bytes));
}

void *__wrap_calloc(size_t count, size_t bytes)
{
    return refused(count * bytes) ? NULL : counted(__real_calloc(count, bytes));
}

void *__wrap_realloc(void *p, size_t bytes)
{
    long was = p != NULL ? (long)malloc_usable_size(p) : 0;
    void *q;

    if (refused(bytes)) return NULL;
    if ((q = __real_realloc(p, bytes)) != NULL) {
        atomic_fetch_sub(&held, was);
        counted(q);
    }
    return q;
}

void __wrap_free(void *p)
{
    if (p != NULL) atomic_fetch_sub(&held, (long)malloc_usable_size(p));
    __real_free(p);
}

/*---------------------------------------------------------------------------*/
/* THE DESKTOP AROUND THE READER                                             */
/*---------------------------------------------------------------------------*/

static void (*panel_picked)(void *ctx, const char *path);   /* the file panel, up */
static void *panel_ctx;

void tiku_trk_builtin_pick_file(const char *start, void (*picked_fn)(void *ctx, const char *path),
                                void *ctx)
{
    (void)start;
    panel_picked = picked_fn;
    panel_ctx = ctx;
}

/* The status line is read from the reader itself. */
void tiku_text_line_draw(tiku_surface_t *s, tiku_rect_t r, int face, const char *text,
                         tiku_rgb_t ink)
{ (void)s; (void)r; (void)face; (void)text; (void)ink; }
void tiku_text_block_draw(tiku_surface_t *s, tiku_rect_t r, int face, const char *text,
                          tiku_rgb_t ink, int gap)
{ (void)s; (void)r; (void)face; (void)text; (void)ink; (void)gap; }

/* A board has no files of fonts. */
int tiku_fontdir_scan(tiku_fontdir_t *out, const char *dir) { (void)out; (void)dir; return 0; }
int __wrap_tiku_ttf_is_font(const char *path) { (void)path; return 0; }

/* The toolbar's pictures come with the applications; none of the documents
 * has a password. */
int tiku_icon_paint_dim(tiku_surface_t *s, const char *name, int x, int y, int size, float mix,
                        tiku_rgb_t over)
{ (void)s; (void)name; (void)x; (void)y; (void)size; (void)mix; (void)over; return 0; }
long tiku_saslprep(const char *in, char *out, size_t cap)
{ (void)in; (void)out; (void)cap; return -1; }

int tiku_clipboard_import(const char *text, size_t length) { (void)text; (void)length; return 1; }
void tiku_trail(const char *fmt, ...) { (void)fmt; }

/* What the workspace keeps of windows, made as in the ESP32-P4X's desktop:
 * only while a block of WINDOW_RESERVE is free after it. */
static tiku_surface_t *keep(void *ctx, int w, int h, int scale, tiku_rgb_t bg)
{
    tiku_surface_t *s = malloc(sizeof *s + (size_t)w * (size_t)h * sizeof *s->px);

    (void)ctx; (void)bg;
    assert(scale == 1);
    if (refused(WINDOW_RESERVE)) {
        free(s);
        return NULL;
    }
    if (s != NULL) {
        *s = (tiku_surface_t){.w = w, .h = h, .scale = 1, .px = (uint32_t *)(s + 1),
                              .clip = {0, 0, w, h}};
    }
    return s;
}
static void let_go(void *ctx, tiku_surface_t *s) { (void)ctx; free(s); }

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

static const tiku_rect_t area = {0, 0, SCREEN_W, SCREEN_H};
static uint32_t pixels[SCREEN_W * SCREEN_H];
static tiku_surface_t screen = {.w = SCREEN_W, .h = SCREEN_H, .scale = 1, .px = pixels,
                                .clip = {0, 0, SCREEN_W, SCREEN_H}};
static tiku_workspace_t *workspace;
static int dirty;
static char home[] = "/tmp/test-pdf-XXXXXX";
static char long_path[64], short_path[64], damaged_path[64];

/** @brief Draw and collect until the reader asks for nothing more. */
static void settle(void)
{
    int quiet = 0;

    for (int i = 0; i < 20000 && quiet < 4; i++) {
        int done;

        dirty = 0;
        tiku_workspace_draw(workspace);
        done = tiku_work_collect();
        if (done != 0 || dirty || tiku_work_busy()) {
            quiet = 0;
            usleep(500);
        } else {
            quiet++;
        }
    }
    assert(quiet == 4);
    tiku_workspace_draw(workspace);
}

static void save(const pdfw_t *b, char path[64], const char *name)
{
    FILE *f;

    snprintf(path, 64, "%s/%s", home, name);
    f = fopen(path, "wb");
    assert(f != NULL && fwrite(b->p, 1, (size_t)b->n, f) == (size_t)b->n && fclose(f) == 0);
}

/** @brief @p pages pages of text in Helvetica, a font it does not hold, but
 *  the first @p pictures: they show a grey picture, a packed ramp whose
 *  rows differ, and the file has as many bytes again as the picture has,
 *  which no page uses. */
static void write_document(char path[64], const char *name, int pages, int pictures)
{
    pdfw_t b = {0};
    char s[2048];
    int n;

    ws(&b, "%PDF-1.4\n");
    obj(&b, 1, "<< /Type /Catalog /Pages 2 0 R >>");
    n = snprintf(s, sizeof s, "<< /Type /Pages /Count %d /MediaBox [0 0 400 300] /Resources "
                 "<< /Font << /F 3 0 R >> /XObject << /I 5 0 R >> >> /Kids [", pages);
    for (int i = 0; i < pages; i++) n += snprintf(s + n, sizeof s - (size_t)n, "%d 0 R ", 10 + i);
    snprintf(s + n, sizeof s - (size_t)n, "] >>");
    obj(&b, 2, s);
    obj(&b, 3, "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>");
    snprintf(s, sizeof s, "BT /F 24 Tf 40 200 Td (Hamburgefonstiv) Tj ET");
    stream(&b, 4, "", s, (long)strlen(s));
    if (pictures > 0) {
        size_t size = (size_t)PICTURE_W * PICTURE_H;
        char *px = calloc(size, 1);
        unsigned char *packed;
        size_t n_packed;

        assert(px != NULL);
        stream(&b, 7, "", px, (long)size);
        for (size_t i = 0; i < size; i++) {
            px[i] = (char)(i % PICTURE_W * 255 / PICTURE_W + i / PICTURE_W);
        }
        snprintf(s, sizeof s, "/Type /XObject /Subtype /Image /Width %d /Height %d "
                 "/ColorSpace /DeviceGray /BitsPerComponent 8 /Filter /FlateDecode",
                 PICTURE_W, PICTURE_H);
        packed = tiku_deflate_zlib((const unsigned char *)px, size, &n_packed);
        assert(packed != NULL);
        stream(&b, 5, s, (const char *)packed, (long)n_packed);
        free(packed);
        free(px);
        snprintf(s, sizeof s, "400 0 0 300 0 0 cm /I Do");
        stream(&b, 6, "", s, (long)strlen(s));
    }
    for (int i = 0; i < pages; i++) {
        snprintf(s, sizeof s, "<< /Type /Page /Parent 2 0 R /Contents %d 0 R >>",
                 i < pictures ? 6 : 4);
        obj(&b, 10 + i, s);
    }
    for (int i = 5; i < 10; i++) if (b.off[i] == 0) obj(&b, i, "null");
    xref(&b, 1, 0);
    save(&b, path, name);
    free(b.p);
}

/** @brief The reader's canvas as it is on the screen. */
static tiku_rect_t canvas(void)
{
    return pv_layout(viewer, tiku_window_content(viewer->window)).canvas;
}

/** @brief How many of the canvas's pixels are darker than @p level. */
static int dark(int level)
{
    tiku_rect_t r = canvas();
    int n = 0;

    for (int y = r.y; y < r.y + r.h; y++)
        for (int x = r.x; x < r.x + r.w; x++)
            n += (int)(pixels[y * SCREEN_W + x] & 255u) < level;
    return n;
}

static void finger(int type, int x, int y)
{
    tiku_event_t e = {.type = type, .x = x, .y = y, .button = 1};

    (void)viewer->window->event(viewer->window, &e, viewer);
}

/** @brief Whether the status line begins with @p text. */
static int says(const char *text)
{
    return strncmp(viewer->status, text, strlen(text)) == 0;
}

/*---------------------------------------------------------------------------*/
/* TESTS                                                                     */
/*---------------------------------------------------------------------------*/

/** @brief The window fills the area, opens once, and asks the desktop's file
 *  panel for a document. */
static void test_open(void)
{
    tiku_window_t *w;

    assert(surface_pdf_window() == NULL);
    w = surface_pdf_open(workspace, area, &dirty, NULL);
    assert(w != NULL && surface_pdf_window() == w);
    assert(w->frame.w == SCREEN_W - 4 && w->frame.h == SCREEN_H - 4 && w->zoom_valid);
    assert(w->saved_zoom.w == SCREEN_W - 2 * MARGIN);
    w->frame.w = 700;
    assert(surface_pdf_open(workspace, area, &dirty, NULL) == w && w->frame.w == 700);
    w->frame.w = SCREEN_W - 4;
    settle();

    pv_action(viewer, PV_OPEN);
    assert(panel_picked != NULL && !choosing_key);
    panel_picked(panel_ctx, NULL);              /* cancelled */
    settle();
    assert(viewer->npage == 0);
    panel_picked(panel_ctx, short_path);
    settle();
    assert(viewer->npage == 2 && strcmp(tiku_pdfview_path(viewer), short_path) == 0);
}

/** @brief Text in a font the document does not hold is drawn. */
static void test_faces(void)
{
    assert(dark(16) > 1000);
}

/** @brief A file that is no PDF leaves the document that is shown. */
static void test_damaged(void)
{
    assert(surface_pdf_open(workspace, area, &dirty, damaged_path) != NULL);
    settle();
    assert(viewer->npage == 2 && viewer->status[0] != '\0');
}

/** @brief A finger's drag moves the page, one after a hold selects text, and
 *  a tap does neither. */
static void test_touch(void)
{
    tiku_rect_t r = canvas();
    pv_page_t *pg = &viewer->pages[0];
    int x, y, at = viewer->vbar.value;

    assert(pg->nch == 15);
    finger(TIKU_EVENT_POINTER_DOWN, r.x + 200, r.y + 300);
    finger(TIKU_EVENT_POINTER_MOVE, r.x + 200, r.y + 250);
    finger(TIKU_EVENT_POINTER_MOVE, r.x + 200, r.y + 180);
    finger(TIKU_EVENT_POINTER_UP, r.x + 200, r.y + 180);
    assert(viewer->vbar.value == at + 120 && !viewer->selected);
    finger(TIKU_EVENT_POINTER_DOWN, r.x + 200, r.y + 200);
    finger(TIKU_EVENT_POINTER_MOVE, r.x + 200, r.y + 320);
    finger(TIKU_EVENT_POINTER_UP, r.x + 200, r.y + 320);
    assert(viewer->vbar.value == at && !viewer->selected);
    finger(TIKU_EVENT_POINTER_DOWN, r.x + 200, r.y + 200);
    finger(TIKU_EVENT_POINTER_UP, r.x + 200, r.y + 200);
    assert(viewer->vbar.value == at && !viewer->selected);

    x = pv_page_x(viewer, r, 0) +
        (int)((pg->ch[2].x0 + pg->ch[2].x1) / 2 * viewer->laid_scale);
    y = r.y + (int)(viewer->top[0] - at +
                    (pg->ch[2].y0 + pg->ch[2].y1) / 2 * viewer->laid_scale);
    finger(TIKU_EVENT_POINTER_DOWN, x, y);
    usleep((PV_HOLD_MS + 50) * 1000);
    finger(TIKU_EVENT_POINTER_MOVE, x + 120, y);
    finger(TIKU_EVENT_POINTER_UP, x + 120, y);
    assert(viewer->selected && viewer->vbar.value == at);
    assert(viewer->focus.at > viewer->anchor.at);
    viewer->selected = 0;
}

/** @brief A long document takes the bands kept drawn and less than 768 KiB
 *  beside them, what drawing one takes included: its file and its picture,
 *  1.8 MiB each, are read a part at a time. */
static void test_memory(void)
{
    long before = atomic_load(&held), most;

    atomic_store(&peak, before);
    assert(surface_pdf_open(workspace, area, &dirty, long_path) != NULL);
    settle();
    assert(viewer->npage == PAGES && dark(96) > 1000);
    for (int i = 0; i < 12; i++) {
        pv_scroll(viewer, 0, 330);
        settle();
    }
    pv_action(viewer, PV_LAST);
    settle();
    assert(pv_current(viewer) == PAGES - 1 && dark(96) > 1000);
    most = atomic_load(&peak) - before;
    printf("test_pdf: %ld KiB at most\n", most / 1024);
    assert(most < PV_BYTES + (3L << 18));
    assert(!viewer->pages[0].poor && !viewer->pages[0].failed);
}

/** @brief Every band kept given back but the first page's from row @p y. */
static void drop_bands(int y)
{
    for (int i = 0; i < PV_TILES; i++) {
        pv_tile_t *t = &viewer->tile[i];

        if (t->page == 0 && t->y == y) continue;
        free(t->px);
        memset(t, 0, sizeof *t);
        t->page = -1;
    }
}

/** @brief The first page drawn afresh with no request met from @p from
 *  bytes up to @p to.  @return its dark pixels. */
static int first_page(long from, long to)
{
    pv_go(viewer, PAGES - 1, 0, 0);
    settle();
    pv_set_scale(viewer, PV_BY_WIDTH, 1);
    drop_bands(-1);
    pv_action(viewer, PV_FIRST);
    atomic_store(&refused_to, to);
    atomic_store(&refused_from, from);
    settle();
    atomic_store(&refused_to, 0);
    return dark(96);
}

/** @brief Memory refused: the reader says that a page misses its picture, or
 *  that it could not be drawn, and draws it whole when asked again. */
static void test_shortage(void)
{
    int whole = first_page(0, 0);

    assert(whole > 1000 && !pv_enabled(viewer, PV_RETRY));
    assert(first_page(2 * PV_BAND_PIXELS, 3 * PV_BAND_PIXELS) < whole);
    assert(viewer->pages[0].poor && !viewer->pages[0].failed);
    assert(says("Page 1 is shown without"));
    assert(pv_enabled(viewer, PV_RETRY));
    pv_action(viewer, PV_RETRY);
    settle();
    assert(dark(96) == whole && !pv_enabled(viewer, PV_RETRY));

    assert(first_page(1200, LONG_MAX) < whole);
    assert(viewer->pages[0].failed && says("A page could not be drawn"));
    pv_action(viewer, PV_RETRY);
    settle();
    assert(dark(96) == whole && !pv_enabled(viewer, PV_RETRY));
}

/** @brief A heap in pieces, with no block for a band: the page is drawn whole
 *  in smaller ones, of as many rows as the slots there are need, and in
 *  larger ones again at a new scale. */
static void test_pieces(void)
{
    int whole = first_page(0, 0);
    long least = pv_cut(viewer, 0).w * 32L * 4;

    assert(first_page(least + 64, LONG_MAX) == whole);
    assert(!viewer->pages[0].failed && !viewer->pages[0].poor);
    assert(viewer->band < PV_BAND_PIXELS && pv_cut(viewer, 0).rows == 32);
    pv_set_scale(viewer, PV_BY_WIDTH, 1);
    drop_bands(0);
    settle();
    assert(dark(96) == whole && pv_cut(viewer, 0).rows > 100);
}

/** @brief A heap full but for what the workspace keeps of windows: that is
 *  given back, and the page is drawn. */
static void test_crowded(void)
{
    int whole = first_page(0, 0);
    size_t bytes;

    tiku_workspace_cache_mode(workspace, TIKU_CACHE_REFRESH);
    tiku_workspace_draw(workspace);
    tiku_workspace_cache_stats(workspace, NULL, NULL, &bytes);
    assert(bytes > 4 * PV_BAND_PIXELS);
    pv_go(viewer, PAGES - 1, 0, 0);
    settle();
    drop_bands(-1);
    pv_action(viewer, PV_FIRST);
    atomic_store(&room_for, atomic_load(&held) + 65536);
    settle();
    atomic_store(&room_for, 0);
    assert(dark(96) == whole && !viewer->pages[0].failed && !viewer->pages[0].poor);
    tiku_workspace_cache_mode(workspace, TIKU_CACHE_OFF);
}

/** @brief The window closes and gives its memory back; the document opens
 *  again where it was left. */
static void test_reopen(void)
{
    long open;
    int page;

    pv_go(viewer, 17, 0, 0);
    settle();
    page = pv_current(viewer);
    open = atomic_load(&held);
    tiku_workspace_close(workspace, viewer->window);
    settle();
    assert(surface_pdf_window() == NULL);
    assert(atomic_load(&held) < open - 256 * 1024);
    assert(surface_pdf_open(workspace, area, &dirty, long_path) != NULL);
    settle();
    assert(viewer->npage == PAGES && page == 17 && pv_current(viewer) == page);
}

/*---------------------------------------------------------------------------*/
/* MAIN                                                                      */
/*---------------------------------------------------------------------------*/

int main(void)
{
    char recent[64], marks[64];
    const tiku_workspace_surfaces_t kept = {.create = keep, .release = let_go};
    pdfw_t b = {0};
    void *room;

    setvbuf(stdout, NULL, _IOLBF, 0);
    assert(mkdtemp(home) != NULL);
    snprintf(recent, sizeof recent, "%s/recent", home);
    snprintf(marks, sizeof marks, "%s/marks", home);
    setenv("TIKU_PDF_RECENT", recent, 1);
    setenv("TIKU_PDF_BOOKMARKS", marks, 1);
    write_document(short_path, "short.pdf", 2, 0);
    write_document(long_path, "long.pdf", PAGES, PICTURES);
    ws(&b, "no PDF at all, only some words in a file with its name");
    save(&b, damaged_path, "damaged.pdf");
    free(b.p);
    room = aligned_alloc(tiku_workspace_align(), tiku_workspace_size());
    assert(room != NULL);
    workspace = tiku_workspace_init(room, tiku_workspace_size(), &screen, &kept);
    assert(workspace != NULL);

    test_open();
    test_faces();
    test_damaged();
    test_touch();
    test_memory();
    test_shortage();
    test_pieces();
    test_crowded();
    test_reopen();

    tiku_pdfview_destroy(viewer);
    settle();
    tiku_workspace_deinit(workspace);
    free(room);
    unlink(short_path); unlink(long_path); unlink(damaged_path); unlink(recent); unlink(marks);
    rmdir(home);
    puts("test_pdf: OK");
    return 0;
}
