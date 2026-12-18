/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * notes.c - Sticky Notes
 *
 * Displays editable notes on coloured paper and saves changes when editing
 * pauses.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "notes.h"
#include "tiku_atomic_file.h"
#include "tiku_font.h"
#include "tiku_gfx.h"
#include "tiku_remote.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

#define NOTES_MAX        8
#define NOTE_W           240
#define NOTE_H           196
#define BAR_H            24
#define MARGIN           8
#define NOTE_TEXT_MAX    4096u
#define UNDO_MAX         16
#define SAVE_AFTER_US    500000
#define DOUBLE_CLICK_US  450000
#define NPAPERS          4
#define INSTANCES_MAX    8

/*---------------------------------------------------------------------------*/
/* PRIVATE TYPES                                                             */
/*---------------------------------------------------------------------------*/

enum {
    CMD_NEW = 1, CMD_SAVE, CMD_IMPORTANT, CMD_DELETE, CMD_QUIT,
    CMD_COLOUR = 10,
    CMD_UNDO = 20, CMD_REDO, CMD_CUT, CMD_COPY, CMD_PASTE, CMD_SELECT_ALL,
    CMD_SHOW = 100
};

typedef struct {
    const char *name;
    tiku_rgb_t face;
} note_paper_t;

static const note_paper_t PAPERS[NPAPERS] = {
    { "Yellow", 0xffee8c },
    { "Green",  0xc8f5aa },
    { "Blue",   0xb4dcff },
    { "Pink",   0xffc8dc }
};

typedef struct {
    char *text;
    size_t len;
    size_t caret;
} undo_step_t;

typedef struct {
    size_t start;
    size_t end;
    int hard_break;
} wrap_line_t;

typedef struct {
    int used;
    uint32_t id;
    int w, h;
    int paper;
    int important;
    int dirty;
    int confirm_delete;
    int active;
    int dragging;
    int scroll_y;
    int64_t edited_at;
    int64_t last_click_us;
    int click_x, click_y, clicks;
    char path[256];
    char text[NOTE_TEXT_MAX];
    size_t len;
    size_t caret;
    size_t anchor;
    undo_step_t undo[UNDO_MAX];
    int undo_count;
    int undo_pos;
    char error[64];
} note_t;

typedef struct notes_app {
    const tiku_app_services_t *services;
    char dir[224];
    note_t note[NOTES_MAX];
    unsigned next_number;
    int64_t last_now;
} notes_app_t;

static notes_app_t *live_instances[INSTANCES_MAX];

/*---------------------------------------------------------------------------*/
/* PRIVATE FUNCTIONS                                                         */
/*---------------------------------------------------------------------------*/

/** @brief Blend @p fg over @p bg by alpha @p a in 0..255. */
static tiku_rgb_t mix_rgb(tiku_rgb_t bg, tiku_rgb_t fg, unsigned a)
{
    return tiku_rgb_mix(bg, fg, a);
}

/** @brief Smaller font for the note micro-bar and status hints. */
static const tiku_font_t *bar_font(void)
{
    return tiku_font_small();
}

/** @brief Intersect two rectangles, returning an empty rect when disjoint. */
static tiku_rect_t clip_intersect(tiku_rect_t a, tiku_rect_t b)
{
    return tiku_rect_intersect(a, b);
}

/** @brief Whether point (@p x, @p y) lies inside @p r. */
static int pt_in(tiku_rect_t r, int x, int y)
{
    return tiku_rect_contains(r, x, y);
}

/** @brief Decode one UTF-8 codepoint starting at @p s and advance @p *pos. */
static unsigned utf8_step(const char *s, size_t len, size_t *pos)
{
    unsigned char c;
    unsigned cp;
    size_t i = *pos;

    if (i >= len) return 0u;
    c = (unsigned char)s[i++];
    if (c < 0x80u) {
        *pos = i;
        return c;
    }
    if ((c & 0xe0u) == 0xc0u && i < len && ((unsigned char)s[i] & 0xc0u) == 0x80u) {
        cp = ((unsigned)(c & 0x1fu) << 6) | ((unsigned)s[i++] & 0x3fu);
        *pos = i;
        return cp;
    }
    if ((c & 0xf0u) == 0xe0u && i + 1u < len &&
        ((unsigned char)s[i] & 0xc0u) == 0x80u &&
        ((unsigned char)s[i + 1u] & 0xc0u) == 0x80u) {
        cp = ((unsigned)(c & 0x0fu) << 12) |
             (((unsigned)s[i] & 0x3fu) << 6) |
             ((unsigned)s[i + 1u] & 0x3fu);
        *pos = i + 2u;
        return cp;
    }
    if ((c & 0xf8u) == 0xf0u && i + 2u < len &&
        ((unsigned char)s[i] & 0xc0u) == 0x80u &&
        ((unsigned char)s[i + 1u] & 0xc0u) == 0x80u &&
        ((unsigned char)s[i + 2u] & 0xc0u) == 0x80u) {
        cp = ((unsigned)(c & 0x07u) << 18) |
             (((unsigned)s[i] & 0x3fu) << 12) |
             (((unsigned)s[i + 1u] & 0x3fu) << 6) |
             ((unsigned)s[i + 2u] & 0x3fu);
        *pos = i + 3u;
        return cp;
    }
    *pos = i;
    return '?';
}

/** @brief Move @p pos backward by one UTF-8 codepoint in @p s. */
static size_t utf8_prev(const char *s, size_t pos)
{
    if (pos == 0u) return 0u;
    pos--;
    while (pos > 0u && ((unsigned char)s[pos] & 0xc0u) == 0x80u) pos--;
    return pos;
}

/** @brief Move @p pos forward by one UTF-8 codepoint in @p s. */
static size_t utf8_next_pos(const char *s, size_t len, size_t pos)
{
    if (pos >= len) return len;
    (void)utf8_step(s, len, &pos);
    return pos;
}

/** @brief Measure pixel width of byte slice @p s[@p a..@p b). */
static int slice_width(const tiku_font_t *f, const char *s, size_t a, size_t b)
{
    int w = 0;
    size_t i = a;

    while (i < b) {
        unsigned cp = utf8_step(s, b, &i);

        w += (cp == '\t') ? tiku_text_advance(f, ' ') * 4 : tiku_text_advance(f, cp);
    }
    return w;
}

/** @brief Compute the next visual wrapped line starting at @p *cursor. */
static int next_wrap_line(const tiku_font_t *f, const char *s, size_t len,
                          int max_w, size_t *cursor, wrap_line_t *out)
{
    size_t i = *cursor;
    size_t start = i;
    size_t last_break = SIZE_MAX;
    int w = 0;

    if (max_w < 16) max_w = 16;
    if (i > len) return 0;
    out->start = start;
    out->hard_break = 0;
    while (i < len) {
        size_t before = i;
        unsigned cp = utf8_step(s, len, &i);
        int adv;

        if (cp == '\n') {
            out->end = before;
            out->hard_break = 1;
            *cursor = i;
            return 1;
        }
        adv = (cp == '\t') ? tiku_text_advance(f, ' ') * 4 : tiku_text_advance(f, cp);
        if (w > 0 && w + adv > max_w) {
            if (last_break != SIZE_MAX && last_break > start) {
                out->end = last_break;
                *cursor = last_break;
                if (*cursor < len && (s[*cursor] == ' ' || s[*cursor] == '\t'))
                    (*cursor)++;
            } else {
                out->end = before;
                *cursor = before;
            }
            return 1;
        }
        w += adv;
        if (cp == ' ' || cp == '\t') last_break = before;
    }
    out->end = len;
    *cursor = len + 1u;
    return 1;
}

/** @brief Whether any live Sticky Notes instance already holds @p path. */
static int path_is_open(const char *path)
{
    for (int i = 0; i < INSTANCES_MAX; i++) {
        notes_app_t *inst = live_instances[i];

        if (!inst) continue;
        for (int j = 0; j < NOTES_MAX; j++) {
            if (inst->note[j].used && strcmp(inst->note[j].path, path) == 0)
                return 1;
        }
    }
    return 0;
}

/** @brief Register @p st in the active Sticky Notes table. */
static void instance_register(notes_app_t *st)
{
    for (int i = 0; i < INSTANCES_MAX; i++) {
        if (!live_instances[i]) {
            live_instances[i] = st;
            return;
        }
    }
}

/** @brief Remove @p st from the active Sticky Notes table. */
static void instance_unregister(notes_app_t *st)
{
    for (int i = 0; i < INSTANCES_MAX; i++) {
        if (live_instances[i] == st) live_instances[i] = NULL;
    }
}

/** @brief Resolve or create the notes directory into @p out. */
static int resolve_notes_dir(char *out, size_t cap)
{
    const char *given = getenv("TIKU_NOTES");
    const char *home = getenv("HOME");
    struct stat info;
    char parent[224];
    int n;

    if (given && *given) {
        n = snprintf(out, cap, "%s", given);
    } else if (home && *home) {
        n = snprintf(parent, sizeof parent, "%s/.local", home);
        if (n < 0 || (size_t)n >= sizeof parent) return -1;
        if (mkdir(parent, 0755) && errno != EEXIST) return -1;
        n = snprintf(parent, sizeof parent, "%s/.local/share", home);
        if (n < 0 || (size_t)n >= sizeof parent) return -1;
        if (mkdir(parent, 0755) && errno != EEXIST) return -1;
        n = snprintf(out, cap, "%s/notes", parent);
    } else {
        return -1;
    }
    if (n < 0 || (size_t)n >= cap) return -1;
    if (stat(out, &info) != 0) return mkdir(out, 0755) == 0 ? 0 : -1;
    return S_ISDIR(info.st_mode) ? 0 : -1;
}

/** @brief Parse note-NNN.txt numeric suffix, returning 1 on match. */
static int parse_note_filename(const char *name, unsigned *num)
{
    size_t len = strlen(name);
    unsigned val = 0u;

    if (len < 10u || strncmp(name, "note-", 5u) != 0 ||
        strcmp(name + len - 4u, ".txt") != 0) {
        return 0;
    }
    for (size_t i = 5u; i < len - 4u; i++) {
        if (name[i] < '0' || name[i] > '9') return 0;
        if (val > (UINT_MAX - (unsigned)(name[i] - '0')) / 10u) return 0;
        val = val * 10u + (unsigned)(name[i] - '0');
    }
    if (num) *num = val;
    return 1;
}

/** @brief Release every undo snapshot stored on @p n. */
static void undo_clear(note_t *n)
{
    for (int i = 0; i < UNDO_MAX; i++) {
        free(n->undo[i].text);
        n->undo[i].text = NULL;
        n->undo[i].len = 0u;
        n->undo[i].caret = 0u;
    }
    n->undo_count = 0;
    n->undo_pos = 0;
}

/** @brief Record the current text of @p n as the latest undo checkpoint. */
static void undo_push(note_t *n)
{
    char *copy;

    if (n->undo_pos > 0 && n->undo_pos <= n->undo_count) {
        undo_step_t *cur = &n->undo[n->undo_pos - 1];

        if (cur->len == n->len && cur->text &&
            memcmp(cur->text, n->text, n->len) == 0) {
            cur->caret = n->caret;
            return;
        }
    }
    while (n->undo_count > n->undo_pos) {
        n->undo_count--;
        free(n->undo[n->undo_count].text);
        n->undo[n->undo_count].text = NULL;
    }
    if (n->undo_count == UNDO_MAX) {
        free(n->undo[0].text);
        memmove(&n->undo[0], &n->undo[1], (UNDO_MAX - 1) * sizeof n->undo[0]);
        n->undo_count--;
        n->undo_pos = n->undo_count;
    }
    copy = malloc(n->len + 1u);
    if (!copy) return;
    memcpy(copy, n->text, n->len);
    copy[n->len] = '\0';
    n->undo[n->undo_count].text = copy;
    n->undo[n->undo_count].len = n->len;
    n->undo[n->undo_count].caret = n->caret;
    n->undo_count++;
    n->undo_pos = n->undo_count;
}

/** @brief Restore undo snapshot at index @p idx into @p n. */
static void undo_apply(note_t *n, int idx)
{
    undo_step_t *step;

    if (idx < 0 || idx >= n->undo_count || !n->undo[idx].text) return;
    step = &n->undo[idx];
    memcpy(n->text, step->text, step->len);
    n->len = step->len;
    n->text[n->len] = '\0';
    n->caret = step->caret <= n->len ? step->caret : n->len;
    n->anchor = n->caret;
    n->undo_pos = idx + 1;
}

/** @brief Build window tab title from the first line of @p n. */
static void note_title(const note_t *n, char *out, size_t cap)
{
    const char *s = n->text;
    size_t len = 0u;
    size_t prefix = (n->important && cap > 2u) ? 2u : 0u;
    size_t room;

    if (!out || cap == 0u) return;
    while (len < n->len && s[len] != '\n') len++;
    while (len > 0u && (*s == ' ' || *s == '\t')) {
        s++;
        len--;
    }
    if (len == 0u) {
        s = "Note";
        len = 4u;
    }
    room = cap - 1u - prefix;
    if (len > room) {
        len = room;
        while (len > 0u && ((unsigned char)s[len] & 0xc0u) == 0x80u) len--;
    }
    if (prefix) memcpy(out, "! ", 2u);
    memcpy(out + prefix, s, len);
    out[prefix + len] = '\0';
}

/** @brief Atomic file writer callback serializing the header and UTF-8 body. */
static int note_write_cb(FILE *f, void *ctx)
{
    const note_t *n = ctx;

    if (fprintf(f, "# tiku-note paper=%s important=%d\n",
                PAPERS[n->paper].name, n->important) < 0) {
        return -1;
    }
    if (n->len > 0u && fwrite(n->text, 1u, n->len, f) != n->len) return -1;
    if (n->len == 0u || n->text[n->len - 1u] != '\n') {
        if (fputc('\n', f) == EOF) return -1;
    }
    return ferror(f) ? -1 : 0;
}

/** @brief Persist @p n atomically to its file, clearing dirty on success. */
static int note_save(note_t *n)
{
    if (!n->used || !n->dirty || !n->path[0]) return 0;
    if (tiku_atomic_file(n->path, note_write_cb, n) != 0) {
        snprintf(n->error, sizeof n->error, "Save failed; edits kept.");
        return -1;
    }
    n->dirty = 0;
    n->error[0] = '\0';
    return 1;
}

/** @brief Load paper header, important flag and UTF-8 body from @p path. */
static int note_load(note_t *n, const char *path)
{
    FILE *f = fopen(path, "rb");
    char *raw;
    size_t got;
    const char *body;
    size_t body_len;

    if (!f) return -1;
    raw = malloc(NOTE_TEXT_MAX + 128u);
    if (!raw) {
        fclose(f);
        return -1;
    }
    got = fread(raw, 1u, NOTE_TEXT_MAX + 127u, f);
    fclose(f);
    raw[got] = '\0';
    n->paper = 0;
    n->important = 0;
    body = raw;
    body_len = got;
    if (strncmp(raw, "# tiku-note ", 12u) == 0) {
        char *nl = memchr(raw, '\n', got);

        if (nl) {
            *nl = '\0';
            for (int i = 0; i < NPAPERS; i++) {
                char key[32];

                snprintf(key, sizeof key, "paper=%s", PAPERS[i].name);
                if (strstr(raw, key)) n->paper = i;
            }
            if (strstr(raw, "important=1")) n->important = 1;
            body = nl + 1;
            body_len = got - (size_t)(body - raw);
        }
    }
    while (body_len > 0u && (body[body_len - 1u] == '\n' ||
                             body[body_len - 1u] == '\r')) {
        body_len--;
    }
    n->len = 0u;
    for (size_t i = 0u; i < body_len && n->len + 1u < NOTE_TEXT_MAX; i++) {
        if (body[i] == '\r' || body[i] == '\0') continue;
        n->text[n->len++] = body[i];
    }
    free(raw);
    n->text[n->len] = '\0';
    n->caret = n->len;
    n->anchor = n->len;
    snprintf(n->path, sizeof n->path, "%s", path);
    n->dirty = 0;
    undo_clear(n);
    undo_push(n);
    return 0;
}

/** @brief Look up a live note by its window identifier @p id. */
static note_t *note_by_id(notes_app_t *st, uint32_t id)
{
    for (int i = 0; id && i < NOTES_MAX; i++) {
        if (st->note[i].used && st->note[i].id == id) return &st->note[i];
    }
    return NULL;
}

/** @brief Selected byte range [@p *lo, @p *hi) on @p n. */
static void note_sel_range(const note_t *n, size_t *lo, size_t *hi)
{
    if (n->anchor <= n->caret) {
        *lo = n->anchor;
        *hi = n->caret;
    } else {
        *lo = n->caret;
        *hi = n->anchor;
    }
}

/** @brief Micro-bar hit-test rectangles for a note of width @p w. */
typedef struct {
    tiku_rect_t add_btn;
    tiku_rect_t swatch[NPAPERS];
    tiku_rect_t imp_btn;
    tiku_rect_t del_btn;
    tiku_rect_t yes_btn;
    tiku_rect_t no_btn;
} bar_layout_t;

/** @brief Compute micro-bar button positions for note width @p w. */
static bar_layout_t bar_layout(int w)
{
    bar_layout_t b;
    int y = 3;
    int x = 6;

    b.add_btn = (tiku_rect_t){ x, y, 20, 18 };
    x += 26;
    for (int i = 0; i < NPAPERS; i++) {
        b.swatch[i] = (tiku_rect_t){ x + i * 18, 5, 14, 14 };
    }
    b.del_btn = (tiku_rect_t){ w - 38, y, 20, 18 };
    b.imp_btn = (tiku_rect_t){ w - 62, y, 20, 18 };
    b.no_btn = (tiku_rect_t){ w - 58, y, 48, 18 };
    b.yes_btn = (tiku_rect_t){ w - 110, y, 48, 18 };
    return b;
}

/** @brief Text viewport rectangle inside a note of size @p w by @p h. */
static tiku_rect_t text_viewport(int w, int h)
{
    int vh = h - BAR_H - 2 * MARGIN;

    return (tiku_rect_t){ MARGIN, BAR_H + MARGIN,
                          w > 2 * MARGIN ? w - 2 * MARGIN : 1,
                          vh > 16 ? vh : 16 };
}

/** @brief Line height in pixels for the note body text. */
static int note_line_h(void)
{
    return tiku_font_plain()->height + 2;
}

/** @brief Find caret pixel coordinates (@p *cx, @p *cy) relative to text top-left. */
static void caret_xy(const note_t *n, int *cx, int *cy, int *total_h)
{
    const tiku_font_t *f = tiku_font_plain();
    int lh = note_line_h();
    tiku_rect_t vp = text_viewport(n->w, n->h);
    size_t cur = 0u;
    wrap_line_t ln;
    int y = 0;
    int found = 0;

    *cx = 0;
    *cy = 0;
    while (next_wrap_line(f, n->text, n->len, vp.w, &cur, &ln)) {
        if (!found && n->caret >= ln.start &&
            (n->caret < ln.end ||
             (n->caret == ln.end && (ln.hard_break || cur > n->len)))) {
            *cx = slice_width(f, n->text, ln.start, n->caret);
            *cy = y;
            found = 1;
        }
        y += lh;
    }
    if (!found) {
        *cy = y > lh ? y - lh : 0;
    }
    if (total_h) *total_h = y;
}

/** @brief Scroll @p n vertically so the caret remains inside its viewport. */
static void ensure_caret_visible(note_t *n)
{
    tiku_rect_t vp = text_viewport(n->w, n->h);
    int lh = note_line_h();
    int cx, cy, total_h;

    caret_xy(n, &cx, &cy, &total_h);
    if (cy < n->scroll_y) n->scroll_y = cy;
    if (cy + lh > n->scroll_y + vp.h) n->scroll_y = cy + lh - vp.h;
    if (n->scroll_y > total_h - vp.h) n->scroll_y = total_h - vp.h;
    if (n->scroll_y < 0) n->scroll_y = 0;
}

/** @brief Hit-test content point (@p x, @p y) to a UTF-8 byte index in @p n. */
static size_t pos_from_point(const note_t *n, int x, int y)
{
    const tiku_font_t *f = tiku_font_plain();
    tiku_rect_t vp = text_viewport(n->w, n->h);
    int lh = note_line_h();
    int target_line = (y - vp.y + n->scroll_y) / lh;
    int target_x = x - vp.x;
    size_t cur = 0u;
    wrap_line_t ln;
    int line_idx = 0;
    wrap_line_t hit = { 0u, 0u, 0 };

    if (target_line < 0) target_line = 0;
    if (target_x < 0) target_x = 0;
    while (next_wrap_line(f, n->text, n->len, vp.w, &cur, &ln)) {
        hit = ln;
        if (line_idx == target_line) break;
        line_idx++;
    }
    int acc = 0;
    size_t i = hit.start;
    while (i < hit.end) {
        size_t next = i;
        unsigned cp = utf8_step(n->text, hit.end, &next);
        int adv = (cp == '\t') ? tiku_text_advance(f, ' ') * 4
                               : tiku_text_advance(f, cp);

        if (target_x < acc + adv / 2) return i;
        acc += adv;
        i = next;
    }
    return hit.end;
}

/** @brief Append one menu row; empty label inserts a separator. */
static void menu_row(tiku_menu_list_t *m, const char *label, int cmd, int sc,
                     int enabled)
{
    if (m->nitem >= TIKU_MENUSET_ITEMS) return;
    int i = m->nitem++;

    snprintf(m->item[i].label, sizeof m->item[i].label, "%s", label);
    m->item[i].command = cmd;
    m->item[i].sc = sc;
    m->item[i].mods = sc ? TIKU_MOD_CMD : 0u;
    m->item[i].enabled = !!enabled;
}

/** @brief Publish Note, Edit and Notes menus for @p n. */
static void note_publish_menus(notes_app_t *st, note_t *n)
{
    tiku_menuset_t menus;
    tiku_menu_list_t *m;
    size_t lo, hi;
    const char *clip;

    if (!n || !n->id || !st->services || !st->services->menus) return;
    memset(&menus, 0, sizeof menus);
    menus.nmenu = 3;

    m = &menus.menu[0];
    snprintf(m->title, sizeof m->title, "Note");
    menu_row(m, "New note", CMD_NEW, 'n', 1);
    menu_row(m, "Save", CMD_SAVE, 's', n->dirty);
    menu_row(m, n->important ? "Not important" : "Important", CMD_IMPORTANT, 0, 1);
    menu_row(m, "", 0, 0, 0);
    for (int i = 0; i < NPAPERS; i++) {
        menu_row(m, PAPERS[i].name, CMD_COLOUR + i, 0, i != n->paper);
    }
    menu_row(m, "", 0, 0, 0);
    menu_row(m, "Delete note", CMD_DELETE, 0, 1);
    menu_row(m, "Quit", CMD_QUIT, 'q', 1);

    note_sel_range(n, &lo, &hi);
    clip = st->services->clip_text ? st->services->clip_text(st->services->ctx, NULL)
                                   : NULL;
    m = &menus.menu[1];
    snprintf(m->title, sizeof m->title, "Edit");
    menu_row(m, "Undo", CMD_UNDO, 'z', n->undo_pos > 1);
    menu_row(m, "Redo", CMD_REDO, 'y', n->undo_pos < n->undo_count);
    menu_row(m, "", 0, 0, 0);
    menu_row(m, "Cut", CMD_CUT, 'x', hi > lo && st->services->clip_set);
    menu_row(m, "Copy", CMD_COPY, 'c', hi > lo && st->services->clip_set);
    menu_row(m, "Paste", CMD_PASTE, 'v', clip && *clip);
    menu_row(m, "Select all", CMD_SELECT_ALL, 'a', n->len > 0u);

    m = &menus.menu[2];
    snprintf(m->title, sizeof m->title, "Notes");
    for (int pass = 1; pass >= 0; pass--) {
        for (int i = 0; i < NOTES_MAX; i++) {
            note_t *other = &st->note[i];
            char title[TIKU_MENUSET_LABEL];

            if (!other->used || !other->id || other->important != pass) continue;
            note_title(other, title, sizeof title);
            menu_row(m, title, CMD_SHOW + i, 0, other != n);
        }
    }
    st->services->menus(st->services->ctx, n->id, &menus);
}

/** @brief Refresh window title, menus and pixels for @p n. */
static void note_refresh(notes_app_t *st, note_t *n)
{
    char title[64];

    if (!n || !n->id) return;
    note_title(n, title, sizeof title);
    if (st->services->configure) {
        st->services->configure(st->services->ctx, n->id, title, 0, 0, 1, 1);
    }
    note_publish_menus(st, n);
    if (st->services->redraw) st->services->redraw(st->services->ctx, n->id);
}

/** @brief Mark @p n modified and schedule quiet autosave. */
static void note_touch(notes_app_t *st, note_t *n, int push_undo)
{
    if (push_undo) undo_push(n);
    n->dirty = 1;
    n->edited_at = st->last_now;
    n->error[0] = '\0';
    ensure_caret_visible(n);
    note_refresh(st, n);
}

/** @brief Replace selection on @p n with @p add (@p add_len bytes). */
static void note_replace_sel(notes_app_t *st, note_t *n, const char *add,
                             size_t add_len)
{
    size_t lo, hi, del_len, avail;

    note_sel_range(n, &lo, &hi);
    del_len = hi - lo;
    avail = (NOTE_TEXT_MAX - 1u) - (n->len - del_len);
    if (add_len > avail) {
        add_len = avail;
        while (add_len > 0u && ((unsigned char)add[add_len] & 0xc0u) == 0x80u)
            add_len--;
    }
    if (del_len == 0u && add_len == 0u) return;
    memmove(n->text + lo + add_len, n->text + hi, n->len - hi + 1u);
    if (add_len > 0u) memcpy(n->text + lo, add, add_len);
    n->len = n->len - del_len + add_len;
    n->caret = lo + add_len;
    n->anchor = n->caret;
    note_touch(st, n, 1);
}

/** @brief Paint the compact top tool strip inside @p s. */
static void paint_bar(tiku_surface_t *s, const note_t *n, tiku_rgb_t face,
                      tiku_rgb_t crease, tiku_rgb_t ink)
{
    const tiku_font_t *sf = bar_font();
    tiku_rgb_t bar_bg = tiku_tint(face, TIKU_DARKEN_1);
    tiku_rgb_t btn_bg = mix_rgb(bar_bg, face, 140u);
    bar_layout_t b = bar_layout(s->w);

    tiku_fill(s, (tiku_rect_t){ 1, 0, s->w - 1, BAR_H }, bar_bg);
    tiku_hline(s, 1, BAR_H - 1, s->w - 1, crease);

    if (n->confirm_delete) {
        tiku_text(s, sf, 8, (BAR_H - sf->height) / 2 + sf->ascent,
                  "Delete note?", ink);
        tiku_fill_round(s, b.yes_btn, 3, TIKU_CORNER_ALL, tiku_theme_color(0xc83e32));
        tiku_text_centered(s, sf, b.yes_btn, "Delete", 0xffffff);
        tiku_fill_round(s, b.no_btn, 3, TIKU_CORNER_ALL, btn_bg);
        tiku_frame_round(s, b.no_btn, 3, TIKU_CORNER_ALL, crease);
        tiku_text_centered(s, sf, b.no_btn, "Keep", ink);
        return;
    }

    tiku_fill_round(s, b.add_btn, 3, TIKU_CORNER_ALL, btn_bg);
    tiku_frame_round(s, b.add_btn, 3, TIKU_CORNER_ALL, crease);
    tiku_text_centered(s, sf, b.add_btn, "+", ink);

    for (int i = 0; i < NPAPERS; i++) {
        tiku_rect_t sw = b.swatch[i];
        tiku_rgb_t ring = (i == n->paper) ? ink : crease;

        tiku_fill_round(s, sw, 7, TIKU_CORNER_ALL, tiku_theme_color(PAPERS[i].face));
        tiku_frame_round(s, sw, 7, TIKU_CORNER_ALL, ring);
        if (i == n->paper) {
            tiku_rect_t inner = { sw.x + 1, sw.y + 1, sw.w - 2, sw.h - 2 };

            tiku_frame_round(s, inner, 6, TIKU_CORNER_ALL, ring);
        }
    }

    tiku_fill_round(s, b.imp_btn, 3, TIKU_CORNER_ALL,
                    n->important ? tiku_theme_color(0xc85a17) : btn_bg);
    tiku_frame_round(s, b.imp_btn, 3, TIKU_CORNER_ALL,
                     n->important ? tiku_theme_color(0x8c3a0b) : crease);
    tiku_text_centered(s, sf, b.imp_btn, "!",
                       n->important ? 0xffffff : ink);

    tiku_fill_round(s, b.del_btn, 3, TIKU_CORNER_ALL, btn_bg);
    tiku_frame_round(s, b.del_btn, 3, TIKU_CORNER_ALL, crease);
    tiku_text_centered(s, sf, b.del_btn, "x", ink);
}

/** @brief Direct draw callback painting one Sticky Note into @p s. */
static void note_paint(void *app, uint32_t id, tiku_surface_t *s)
{
    notes_app_t *st = app;
    note_t *n = note_by_id(st, id);
    const tiku_font_t *f = tiku_font_plain();
    const tiku_font_t *sf = bar_font();
    tiku_rgb_t face, crease, ink, sel_bg;
    tiku_rect_t vp, saved;
    size_t lo, hi, cur = 0u;
    wrap_line_t ln;
    int lh = note_line_h();
    int y;

    if (!n || !s) return;
    n->w = s->w;
    n->h = s->h;
    face = tiku_theme_color(PAPERS[n->paper].face);
    crease = tiku_tint(face, TIKU_DARKEN_2);
    ink = 0x1e1b16;
    sel_bg = mix_rgb(face, n->active ? tiku_theme_color(0x3b72c4) : 0x757575,
                     n->active ? 105u : 70u);

    tiku_fill(s, (tiku_rect_t){ 0, 0, s->w, s->h }, face);
    tiku_vline(s, 0, 0, s->h, crease);
    paint_bar(s, n, face, crease, ink);

    if (n->important) {
        for (int i = 0; i < 14; i++) {
            tiku_hline(s, s->w - 14 + i, i, 14 - i, crease);
        }
    }

    vp = text_viewport(s->w, s->h);
    saved = s->clip;
    tiku_clip_set(s, clip_intersect(saved, vp));
    note_sel_range(n, &lo, &hi);
    y = vp.y - n->scroll_y;

    if (n->len == 0u) {
        tiku_text(s, f, vp.x, y + f->ascent, "Write a note...",
                  tiku_dim(ink, face));
    }

    while (next_wrap_line(f, n->text, n->len, vp.w, &cur, &ln)) {
        if (y + lh >= vp.y && y <= vp.y + vp.h) {
            if (hi > lo && hi > ln.start && lo < ln.end) {
                size_t s0 = lo > ln.start ? lo : ln.start;
                size_t s1 = hi < ln.end ? hi : ln.end;
                int x0 = vp.x + slice_width(f, n->text, ln.start, s0);
                int x1 = vp.x + slice_width(f, n->text, ln.start, s1);

                if (x1 > x0) {
                    tiku_fill(s, (tiku_rect_t){ x0, y, x1 - x0, lh }, sel_bg);
                }
            }
            if (ln.end > ln.start) {
                char seg[256];
                size_t seg_len = ln.end - ln.start;

                if (seg_len >= sizeof seg) seg_len = sizeof seg - 1u;
                memcpy(seg, n->text + ln.start, seg_len);
                seg[seg_len] = '\0';
                tiku_text(s, f, vp.x, y + f->ascent, seg, ink);
            }
        }
        y += lh;
    }

    if (n->active) {
        int cx, cy;

        caret_xy(n, &cx, &cy, NULL);
        tiku_fill(s, (tiku_rect_t){ vp.x + cx, vp.y + cy - n->scroll_y,
                                    2, f->height }, ink);
    }
    tiku_clip_set(s, saved);

    if (n->error[0]) {
        int ey = s->h - sf->height - 4;

        tiku_fill(s, (tiku_rect_t){ 1, ey - 1, s->w - 1, sf->height + 5 }, face);
        tiku_text(s, sf, MARGIN, ey + sf->ascent, n->error, 0x8c2416);
    }
}

/** @brief Notify the shell whether note window @p id accepts text input. */
static void note_text_focus_set(const tiku_app_services_t *services,
                                uint32_t id, int active)
{
#ifdef TIKU_MSG_TEXT_FOCUS
    (void)tiku_app_text_focus(services, id, active);
#else
    (void)services;
    (void)id;
    (void)active;
#endif
}

/** @brief Notify the shell that note window @p id accepts text input. */
static void note_text_focus(const tiku_app_services_t *services, uint32_t id)
{
    note_text_focus_set(services, id, 1);
}

/** @brief Open a desktop window for populated note slot @p n. */
static int note_open_window(notes_app_t *st, note_t *n)
{
    char title[64];

    if (n->id) return 0;
    note_title(n, title, sizeof title);
    n->w = NOTE_W;
    n->h = NOTE_H;
    if (!st->services->open_drawn) return -1;
    n->id = st->services->open_drawn(st->services->ctx, title, n->w, n->h,
                                     note_paint, st);
    if (!n->id) return -1;
    if (st->services->sizeable) st->services->sizeable(st->services->ctx, n->id);
    if (st->services->place) {
        st->services->place(st->services->ctx, n->id, TIKU_APP_PLACE_NOTE);
    }
    for (int i = 0; i < NOTES_MAX; i++) {
        if (&st->note[i] != n && st->note[i].used && st->note[i].active) {
            st->note[i].active = 0;
            if (st->services->redraw) {
                st->services->redraw(st->services->ctx, st->note[i].id);
            }
        }
    }
    n->active = 1;
    note_text_focus(st->services, n->id);
    note_publish_menus(st, n);
    if (st->services->redraw) st->services->redraw(st->services->ctx, n->id);
    return 0;
}

/** @brief Allocate a free slot and create a new blank sticky note. */
static note_t *note_create_new(notes_app_t *st, int paper)
{
    note_t *n = NULL;
    struct stat info;

    for (int i = 0; i < NOTES_MAX; i++) {
        if (!st->note[i].used) {
            n = &st->note[i];
            break;
        }
    }
    if (!n) return NULL;
    memset(n, 0, sizeof *n);
    n->paper = (paper >= 0 && paper < NPAPERS) ? paper : 0;
    while (st->next_number < 100000u) {
        char candidate[256];

        snprintf(candidate, sizeof candidate, "%s/note-%03u.txt",
                 st->dir, st->next_number++);
        if (stat(candidate, &info) != 0 && !path_is_open(candidate)) {
            snprintf(n->path, sizeof n->path, "%s", candidate);
            break;
        }
    }
    n->used = 1;
    undo_push(n);
    n->dirty = 1;
    n->edited_at = st->last_now;
    if (note_open_window(st, n) != 0) {
        undo_clear(n);
        memset(n, 0, sizeof *n);
        return NULL;
    }
    for (int i = 0; i < NOTES_MAX; i++) {
        if (st->note[i].used && st->note[i].id) {
            note_publish_menus(st, &st->note[i]);
        }
    }
    return n;
}

/** @brief Release slot @p n, optionally unlinking its backing file. */
static void note_release(notes_app_t *st, note_t *n, int delete_file)
{
    uint32_t id = n->id;

    if (!n->used) return;
    if (delete_file && n->path[0]) {
        (void)unlink(n->path);
    } else {
        (void)note_save(n);
    }
    n->id = 0u;
    n->used = 0;
    undo_clear(n);
    if (id && st->services && st->services->close) {
        st->services->close(st->services->ctx, id);
    }
    memset(n, 0, sizeof *n);
    for (int i = 0; i < NOTES_MAX; i++) {
        if (st->note[i].used && st->note[i].id) {
            note_publish_menus(st, &st->note[i]);
        }
    }
}

/** @brief Count live open note windows in @p st. */
static int open_count(const notes_app_t *st)
{
    int count = 0;

    for (int i = 0; i < NOTES_MAX; i++) {
        if (st->note[i].used && st->note[i].id) count++;
    }
    return count;
}

/** @brief Execute a menu or shortcut command on note @p n. */
static int note_command(notes_app_t *st, note_t *n, int cmd)
{
    size_t lo, hi;

    if (cmd == CMD_QUIT) {
        for (int i = 0; i < NOTES_MAX; i++) {
            if (st->note[i].used) (void)note_save(&st->note[i]);
        }
        return 1;
    }
    if (!n) return 0;
    if (cmd == CMD_NEW) {
        (void)note_create_new(st, n->paper);
        return 0;
    }
    if (cmd == CMD_SAVE) {
        (void)note_save(n);
        note_refresh(st, n);
        return 0;
    }
    if (cmd == CMD_IMPORTANT) {
        n->important = !n->important;
        note_touch(st, n, 0);
        return 0;
    }
    if (cmd >= CMD_COLOUR && cmd < CMD_COLOUR + NPAPERS) {
        n->paper = cmd - CMD_COLOUR;
        note_touch(st, n, 0);
        return 0;
    }
    if (cmd == CMD_DELETE) {
        note_release(st, n, 1);
        return open_count(st) == 0;
    }
    if (cmd == CMD_UNDO) {
        if (n->undo_pos > 1) {
            undo_apply(n, n->undo_pos - 2);
            note_touch(st, n, 0);
        }
        return 0;
    }
    if (cmd == CMD_REDO) {
        if (n->undo_pos < n->undo_count) {
            undo_apply(n, n->undo_pos);
            note_touch(st, n, 0);
        }
        return 0;
    }
    if (cmd == CMD_COPY || cmd == CMD_CUT) {
        note_sel_range(n, &lo, &hi);
        if (hi > lo && st->services->clip_set) {
            char *buf = malloc(hi - lo + 1u);

            if (buf) {
                memcpy(buf, n->text + lo, hi - lo);
                buf[hi - lo] = '\0';
                (void)st->services->clip_set(st->services->ctx, buf);
                free(buf);
            }
            if (cmd == CMD_CUT) note_replace_sel(st, n, "", 0u);
        }
        return 0;
    }
    if (cmd == CMD_PASTE) {
        const char *clip = st->services->clip_text
                               ? st->services->clip_text(st->services->ctx, NULL)
                               : NULL;

        if (clip && *clip) {
            size_t clen = strlen(clip);
            char *clean = malloc(clen + 1u);

            if (clean) {
                size_t out = 0u;

                for (size_t i = 0u; i < clen; i++) {
                    if (clip[i] == '\r') continue;
                    clean[out++] = clip[i];
                }
                note_replace_sel(st, n, clean, out);
                free(clean);
            }
        }
        return 0;
    }
    if (cmd == CMD_SELECT_ALL) {
        n->anchor = 0u;
        n->caret = n->len;
        note_refresh(st, n);
        return 0;
    }
    if (cmd >= CMD_SHOW && cmd < CMD_SHOW + NOTES_MAX) {
        note_t *target = &st->note[cmd - CMD_SHOW];

        if (target->used && target->id && st->services->raise_window) {
            st->services->raise_window(st->services->ctx, target->id);
        }
        return 0;
    }
    return 0;
}

/** @brief Whether byte @p c is part of a word for double-click selection. */
static int is_word_byte(unsigned char c)
{
    return isalnum(c) || c == '_' || c >= 0x80u;
}

/** @brief Move caret vertically by @p delta_lines wrapped visual lines. */
static void move_vertical(note_t *n, int delta_lines, int extend)
{
    tiku_rect_t vp = text_viewport(n->w, n->h);
    int lh = note_line_h();
    int cx, cy;

    caret_xy(n, &cx, &cy, NULL);
    n->caret = pos_from_point(n, vp.x + cx,
                              vp.y + cy + delta_lines * lh + lh / 2 - n->scroll_y);
    if (!extend) n->anchor = n->caret;
    ensure_caret_visible(n);
}

/** @brief Handle micro-bar pointer press, returning 1 if consumed. */
static int handle_bar_press(notes_app_t *st, note_t *n, int x, int y, int *quit)
{
    bar_layout_t b = bar_layout(n->w);

    if (y >= BAR_H) return 0;
    if (n->confirm_delete) {
        if (pt_in(b.yes_btn, x, y)) {
            n->confirm_delete = 0;
            *quit = note_command(st, n, CMD_DELETE);
            return 1;
        }
        if (pt_in(b.no_btn, x, y)) {
            n->confirm_delete = 0;
            note_refresh(st, n);
            return 1;
        }
        return 1;
    }
    if (pt_in(b.add_btn, x, y)) {
        (void)note_command(st, n, CMD_NEW);
        return 1;
    }
    for (int i = 0; i < NPAPERS; i++) {
        if (pt_in(b.swatch[i], x, y)) {
            (void)note_command(st, n, CMD_COLOUR + i);
            return 1;
        }
    }
    if (pt_in(b.imp_btn, x, y)) {
        (void)note_command(st, n, CMD_IMPORTANT);
        return 1;
    }
    if (pt_in(b.del_btn, x, y)) {
        n->confirm_delete = 1;
        note_refresh(st, n);
        return 1;
    }
    return 1;
}

/** @brief Handle keyboard and committed text input on @p n. */
static int handle_key(notes_app_t *st, note_t *n, const tiku_event_t *ev)
{
    int shift = !!(ev->modifiers & TIKU_MOD_SHIFT);
    int cmd = !!(ev->modifiers & TIKU_MOD_CMD);
    size_t lo, hi;

    if (ev->type == TIKU_EVENT_TEXT_INPUT) {
        if (ev->text[0] && (unsigned char)ev->text[0] >= 0x20u) {
            note_replace_sel(st, n, ev->text, strlen(ev->text));
        }
        return 0;
    }
    if (cmd) {
        switch (tolower((int)(ev->key & 0xffu))) {
        case 'n': return note_command(st, n, CMD_NEW);
        case 's': return note_command(st, n, CMD_SAVE);
        case 'z': return note_command(st, n, CMD_UNDO);
        case 'y': return note_command(st, n, CMD_REDO);
        case 'x': return note_command(st, n, CMD_CUT);
        case 'c': return note_command(st, n, CMD_COPY);
        case 'v': return note_command(st, n, CMD_PASTE);
        case 'a': return note_command(st, n, CMD_SELECT_ALL);
        case 'q': return note_command(st, n, CMD_QUIT);
        case 'w':
            note_release(st, n, 0);
            return open_count(st) == 0;
        default:
            return 0;
        }
    }
    switch (ev->key) {
    case TIKU_KEY_RETURN:
        note_replace_sel(st, n, "\n", 1u);
        return 0;
    case TIKU_KEY_BACKSPACE:
        note_sel_range(n, &lo, &hi);
        if (hi > lo) {
            note_replace_sel(st, n, "", 0u);
        } else if (n->caret > 0u) {
            n->anchor = utf8_prev(n->text, n->caret);
            note_replace_sel(st, n, "", 0u);
        }
        return 0;
    case TIKU_KEY_DELETE:
        note_sel_range(n, &lo, &hi);
        if (hi > lo) {
            note_replace_sel(st, n, "", 0u);
        } else if (n->caret < n->len) {
            n->anchor = utf8_next_pos(n->text, n->len, n->caret);
            note_replace_sel(st, n, "", 0u);
        }
        return 0;
    case TIKU_KEY_LEFT:
        note_sel_range(n, &lo, &hi);
        if (!shift && hi > lo) n->caret = lo;
        else n->caret = utf8_prev(n->text, n->caret);
        if (!shift) n->anchor = n->caret;
        ensure_caret_visible(n);
        note_refresh(st, n);
        return 0;
    case TIKU_KEY_RIGHT:
        note_sel_range(n, &lo, &hi);
        if (!shift && hi > lo) n->caret = hi;
        else n->caret = utf8_next_pos(n->text, n->len, n->caret);
        if (!shift) n->anchor = n->caret;
        ensure_caret_visible(n);
        note_refresh(st, n);
        return 0;
    case TIKU_KEY_UP:
        move_vertical(n, -1, shift);
        note_refresh(st, n);
        return 0;
    case TIKU_KEY_DOWN:
        move_vertical(n, 1, shift);
        note_refresh(st, n);
        return 0;
    case TIKU_KEY_HOME:
        while (n->caret > 0u && n->text[n->caret - 1u] != '\n') n->caret--;
        if (!shift) n->anchor = n->caret;
        ensure_caret_visible(n);
        note_refresh(st, n);
        return 0;
    case TIKU_KEY_END:
        while (n->caret < n->len && n->text[n->caret] != '\n') n->caret++;
        if (!shift) n->anchor = n->caret;
        ensure_caret_visible(n);
        note_refresh(st, n);
        return 0;
    case TIKU_KEY_ESCAPE:
        if (n->confirm_delete) {
            n->confirm_delete = 0;
            note_refresh(st, n);
        }
        return 0;
    default:
        if (ev->text[0] && (unsigned char)ev->text[0] >= 0x20u) {
            note_replace_sel(st, n, ev->text, strlen(ev->text));
        } else if (ev->key >= 0x20u && ev->key < 0x7fu) {
            char ch = (char)ev->key;

            note_replace_sel(st, n, &ch, 1u);
        }
        return 0;
    }
}

/** @brief Application event handler for one Sticky Note window. */
static int notes_event_in(void *state, uint32_t id, const tiku_event_t *ev)
{
    notes_app_t *st = state;
    note_t *n = note_by_id(st, id);
    int quit = 0;

    if (!st || !n || !ev) return 0;
    if (ev->time_us > 0) st->last_now = ev->time_us;

    switch (ev->type) {
    case TIKU_EVENT_RESIZE:
        n->w = ev->width;
        n->h = ev->height;
        ensure_caret_visible(n);
        if (st->services->redraw) st->services->redraw(st->services->ctx, n->id);
        return 0;
    case TIKU_EVENT_ACTIVATED:
        n->active = 1;
        note_text_focus(st->services, n->id);
        note_publish_menus(st, n);
        if (st->services->redraw) st->services->redraw(st->services->ctx, n->id);
        return 0;
    case TIKU_EVENT_DEACTIVATED:
        n->active = 0;
        n->dragging = 0;
        n->confirm_delete = 0;
        note_text_focus_set(st->services, n->id, 0);
        (void)note_save(n);
        if (st->services->redraw) st->services->redraw(st->services->ctx, n->id);
        return 0;
    case TIKU_EVENT_POINTER_DOWN:
        if (ev->button != 1u) return 0;
        n->active = 1;
        if (handle_bar_press(st, n, ev->x, ev->y, &quit)) return quit;
        n->confirm_delete = 0;
        note_text_focus(st->services, n->id);
        if (ev->time_us > 0 && n->last_click_us > 0 &&
            ev->time_us - n->last_click_us <= DOUBLE_CLICK_US &&
            abs(ev->x - n->click_x) <= 6 && abs(ev->y - n->click_y) <= 6) {
            n->clicks++;
        } else {
            n->clicks = 1;
        }
        n->last_click_us = ev->time_us;
        n->click_x = ev->x;
        n->click_y = ev->y;
        if (n->clicks >= 3) {
            n->anchor = 0u;
            n->caret = n->len;
            n->dragging = 0;
        } else if (n->clicks == 2) {
            size_t p = pos_from_point(n, ev->x, ev->y);
            size_t a = p, b = p;

            while (a > 0u && is_word_byte((unsigned char)n->text[a - 1u])) a--;
            while (b < n->len && is_word_byte((unsigned char)n->text[b])) b++;
            n->anchor = a;
            n->caret = b;
            n->dragging = 0;
        } else {
            n->caret = pos_from_point(n, ev->x, ev->y);
            if (!(ev->modifiers & TIKU_MOD_SHIFT)) n->anchor = n->caret;
            n->dragging = 1;
        }
        note_refresh(st, n);
        return 0;
    case TIKU_EVENT_POINTER_MOVE:
        if (!n->dragging) return 0;
        n->caret = pos_from_point(n, ev->x, ev->y);
        ensure_caret_visible(n);
        note_refresh(st, n);
        return 0;
    case TIKU_EVENT_POINTER_UP:
        n->dragging = 0;
        return 0;
    case TIKU_EVENT_WHEEL: {
        int cx, cy, total_h;
        tiku_rect_t vp = text_viewport(n->w, n->h);

        caret_xy(n, &cx, &cy, &total_h);
        n->scroll_y += ev->dy * note_line_h();
        if (n->scroll_y > total_h - vp.h) n->scroll_y = total_h - vp.h;
        if (n->scroll_y < 0) n->scroll_y = 0;
        if (st->services->redraw) st->services->redraw(st->services->ctx, n->id);
        return 0;
    }
    case TIKU_EVENT_KEY_DOWN:
    case TIKU_EVENT_TEXT_INPUT:
        return handle_key(st, n, ev);
    default:
        return 0;
    }
}

/** @brief Quiet autosave tick for dirty Sticky Notes. */
static void notes_tick(void *state, int64_t now_us)
{
    notes_app_t *st = state;

    if (!st) return;
    st->last_now = now_us;
    for (int i = 0; i < NOTES_MAX; i++) {
        note_t *n = &st->note[i];

        if (n->used && n->dirty && now_us - n->edited_at >= SAVE_AFTER_US) {
            if (note_save(n) != 0) note_refresh(st, n);
        }
    }
}

/** @brief Menu pick callback forwarding to note_command(). */
static int notes_pick(void *state, uint32_t window, int command)
{
    notes_app_t *st = state;

    return note_command(st, note_by_id(st, window), command);
}

/** @brief Handle host-initiated close of one Sticky Note window. */
static void notes_closed(void *state, uint32_t window)
{
    notes_app_t *st = state;
    note_t *n = note_by_id(st, window);

    if (!n) return;
    (void)note_save(n);
    n->id = 0u;
    n->used = 0;
    undo_clear(n);
    memset(n, 0, sizeof *n);
    for (int i = 0; i < NOTES_MAX; i++) {
        if (st->note[i].used && st->note[i].id) {
            note_publish_menus(st, &st->note[i]);
        }
    }
}

/** @brief Scan the notes directory and restore unopened saved notes. */
static int load_saved_notes(notes_app_t *st)
{
    DIR *dir = opendir(st->dir);
    struct dirent *de;
    char (*paths)[256];
    int count = 0;
    int opened = 0;

    if (!dir) return 0;
    paths = calloc(NOTES_MAX, sizeof *paths);
    if (!paths) {
        closedir(dir);
        return 0;
    }
    while ((de = readdir(dir)) != NULL) {
        unsigned num = 0u;
        char full[256];
        int len;

        if (!parse_note_filename(de->d_name, &num)) continue;
        if (num >= st->next_number) st->next_number = num + 1u;
        len = snprintf(full, sizeof full, "%s/%s", st->dir, de->d_name);
        if (len < 0 || (size_t)len >= sizeof full) continue;
        if (path_is_open(full)) continue;
        if (count < NOTES_MAX) {
            snprintf(paths[count], sizeof paths[count], "%s", full);
            count++;
        }
    }
    closedir(dir);

    for (int i = 0; i < count; i++) {
        for (int j = i + 1; j < count; j++) {
            if (strcmp(paths[i], paths[j]) > 0) {
                char tmp[256];

                memcpy(tmp, paths[i], sizeof tmp);
                memcpy(paths[i], paths[j], sizeof tmp);
                memcpy(paths[j], tmp, sizeof tmp);
            }
        }
    }

    for (int i = 0; i < count; i++) {
        note_t *n = &st->note[opened];

        memset(n, 0, sizeof *n);
        if (note_load(n, paths[i]) != 0) continue;
        n->used = 1;
        if (note_open_window(st, n) == 0) {
            opened++;
        } else {
            undo_clear(n);
            memset(n, 0, sizeof *n);
        }
    }
    free(paths);
    return opened;
}

/** @brief Start Sticky Notes, restoring saved notes or posting a new note. */
static int notes_start(void **state, const tiku_app_services_t *services)
{
    notes_app_t *st = calloc(1u, sizeof *st);
    int opened;

    if (!st) return -1;
    st->services = services;
    st->next_number = 1u;
    if (resolve_notes_dir(st->dir, sizeof st->dir) != 0) {
        free(st);
        return -1;
    }
    instance_register(st);
    opened = load_saved_notes(st);
    if (opened == 0 && !note_create_new(st, 0)) {
        instance_unregister(st);
        free(st);
        return -1;
    }
    *state = st;
    return 0;
}

/** @brief Flush dirty notes and free Sticky Notes state. */
static void notes_stop(void *state)
{
    notes_app_t *st = state;

    if (!st) return;
    for (int i = 0; i < NOTES_MAX; i++) {
        if (st->note[i].used) {
            (void)note_save(&st->note[i]);
            undo_clear(&st->note[i]);
        }
    }
    instance_unregister(st);
    free(st);
}

/*---------------------------------------------------------------------------*/
/* PUBLIC FUNCTIONS                                                          */
/*---------------------------------------------------------------------------*/

void surface_notes_status(int *open, int *count)
{
    int total = 0;

    for (int i = 0; i < INSTANCES_MAX; i++) {
        notes_app_t *st = live_instances[i];

        if (!st) continue;
        for (int j = 0; j < NOTES_MAX; j++) {
            if (st->note[j].used && st->note[j].id) total++;
        }
    }
    if (open) *open = total > 0;
    if (count) *count = total;
}

int surface_notes_post(const char *text)
{
    notes_app_t *st = NULL;
    note_t *n;
    size_t len;

    for (int i = 0; i < INSTANCES_MAX; i++) {
        if (live_instances[i]) {
            st = live_instances[i];
            break;
        }
    }
    if (!st || !text) return 0;
    n = note_create_new(st, 0);
    if (!n) return 0;
    len = strlen(text);
    if (len >= NOTE_TEXT_MAX) len = NOTE_TEXT_MAX - 1u;
    memcpy(n->text, text, len);
    n->text[len] = '\0';
    n->len = len;
    n->caret = len;
    n->anchor = len;
    n->dirty = 1;
    undo_push(n);
    (void)note_save(n);
    note_refresh(st, n);
    return 1;
}

void surface_notes_close_all(void)
{
    for (int i = 0; i < INSTANCES_MAX; i++) {
        notes_app_t *st = live_instances[i];

        if (!st) continue;
        for (int j = 0; j < NOTES_MAX; j++) {
            if (st->note[j].used) {
                note_release(st, &st->note[j], 0);
            }
        }
    }
}

/*---------------------------------------------------------------------------*/
/* APPLICATION DESCRIPTOR                                                    */
/*---------------------------------------------------------------------------*/

const tiku_app_descriptor_t surface_notes_app = {
    .id = "notes",
    .name = "Sticky Notes",
    .start = notes_start,
    .stop = notes_stop,
    .tick = notes_tick,
    .pick = notes_pick,
    .event_in = notes_event_in,
    .closed = notes_closed
};
