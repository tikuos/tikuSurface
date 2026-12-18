/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * basic_launcher.c - BASIC program launcher
 *
 * Lists stored programs in a scrollable window and opens the selected program
 * in Terminal.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "basic_launcher.h"
#include "terminal.h"
#include "tiku_dialog.h"
#include "tiku_font.h"
#include "tiku_gfx.h"
#include "tiku_iconpaint.h"
#include "tiku_posix.h"
#include "tiku_scroll.h"
#include "tiku_text_layout.h"
#include "tiku_trk_builtin.h"
#include "tiku_ui.h"
#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

#define LAUNCHER_W       432
#define LAUNCHER_H       312
#define PAD              12
#define ROW_H            36
#define LIST_H           (5 * ROW_H + 4)
#define SCROLL_W         18
#define ICON_SZ          24
#define MAX_ENTRIES      64
#define LOAD_BUF_MAX     8192u
#define DOUBLE_CLICK_US  450000

/*---------------------------------------------------------------------------*/
/* PRIVATE TYPES                                                             */
/*---------------------------------------------------------------------------*/

enum {
    CTL_OPEN = 1,
    CTL_REPL,
    CTL_RUN
};

typedef struct {
    char name[48];
    char subtitle[48];
    char path[256];
    const char *source;
    size_t bytes;
    int kernel_fs;
} basic_entry_t;

typedef struct {
    const char *name;
    const char *subtitle;
    const char *source;
} builtin_prog_t;

static const builtin_prog_t builtins[] = {
    {
        "Hello TikuOS",
        "Built-in \xC2\xB7 System greeting",
        "10 PRINT \"Hello from TikuOS BASIC!\"\n"
        "20 PRINT \"OS:     \"; VFSREAD$(\"/sys/version\")\n"
        "30 PRINT \"MCU:    \"; VFSREAD$(\"/sys/device/mcu\")\n"
        "40 PRINT \"CPU Hz: \"; VFSREAD$(\"/sys/cpu/freq\")\n"
        "50 END\n"
    },
    {
        "System Monitor",
        "Built-in \xC2\xB7 Live VFS status",
        "10 PRINT \"=== TikuOS System Info ===\"\n"
        "20 PRINT \"MCU:    \"; VFSREAD$(\"/sys/device/mcu\")\n"
        "30 PRINT \"Boots:  \"; VFSREAD$(\"/sys/boot/count\")\n"
        "40 PRINT \"Uptime: \"; VFSREAD$(\"/sys/uptime\"); \" s\"\n"
        "50 PRINT \"Clock:  \"; VFSREAD$(\"/sys/cpu/freq\"); \" Hz\"\n"
        "60 END\n"
    },
    {
        "Fibonacci",
        "Built-in \xC2\xB7 First 15 terms",
        "10 LET A = 0\n"
        "20 LET B = 1\n"
        "30 PRINT \"Fibonacci sequence:\"\n"
        "40 FOR I = 1 TO 15\n"
        "50 PRINT I; \": \"; A\n"
        "60 LET C = A + B\n"
        "70 LET A = B\n"
        "80 LET B = C\n"
        "90 NEXT I\n"
        "100 END\n"
    },
    {
        "Primes",
        "Built-in \xC2\xB7 Primes up to 100",
        "10 PRINT \"Primes up to 100:\"\n"
        "20 FOR N = 2 TO 100\n"
        "30 LET P = 1\n"
        "40 FOR D = 2 TO N - 1\n"
        "50 IF D * D > N THEN EXIT FOR\n"
        "60 IF N MOD D = 0 THEN LET P = 0\n"
        "70 IF P = 0 THEN EXIT FOR\n"
        "80 NEXT D\n"
        "90 IF P = 1 THEN PRINT N; \" \";\n"
        "100 NEXT N\n"
        "110 PRINT \"\"\n"
        "120 END\n"
    }
};

static tiku_window_t *window;
static int *redraw;
static tiku_dialog_t dialog;
static tiku_scroll_t scroll;
static basic_entry_t entries[MAX_ENTRIES];
static int entry_count;
static int selected;
static int last_clicked = -1;
static int64_t last_click_us;
static char status_msg[96];
static char load_buf[LOAD_BUF_MAX + 1u];

typedef struct {
    tiku_rect_t header;
    tiku_rect_t list;
    tiku_rect_t list_inner;
    tiku_rect_t scrollbar;
    int has_scroll;
    tiku_rect_t status;
    tiku_rect_t open_btn;
    tiku_rect_t repl_btn;
    tiku_rect_t run_btn;
} launcher_layout_t;

/*---------------------------------------------------------------------------*/
/* PRIVATE FUNCTIONS                                                         */
/*---------------------------------------------------------------------------*/

/** @brief Intersection of rectangles @p a and @p b (empty if disjoint). */
static tiku_rect_t clip_intersect(tiku_rect_t a, tiku_rect_t b)
{
    return tiku_rect_intersect(a, b);
}

/** @brief Whether point (@p x, @p y) falls inside @p r. */
static int pt_in(tiku_rect_t r, int x, int y)
{
    return tiku_rect_contains(r, x, y);
}

/** @brief Whether @p name ends with ".bas" (case-insensitive). */
static int has_bas_ext(const char *name)
{
    size_t len = strlen(name);

    if (len < 5u) return 0;
    return tolower((unsigned char)name[len - 4u]) == '.' &&
           tolower((unsigned char)name[len - 3u]) == 'b' &&
           tolower((unsigned char)name[len - 2u]) == 'a' &&
           tolower((unsigned char)name[len - 1u]) == 's';
}

/** @brief Strip a trailing ".bas" suffix from @p name into @p out. */
static void display_name(const char *name, char *out, size_t max)
{
    size_t len = strlen(name);

    if (has_bas_ext(name) && len > 4u) len -= 4u;
    if (len >= max) len = max - 1u;
    memcpy(out, name, len);
    out[len] = '\0';
}

/** @brief Format byte size @p bytes alongside @p tag into @p out. */
static void format_sub(const char *tag, size_t bytes, char *out, size_t max)
{
    if (bytes >= 1024u) {
        snprintf(out, max, "%s \xC2\xB7 %lu.%lu KB", tag,
                 (unsigned long)(bytes / 1024u),
                 (unsigned long)(((bytes % 1024u) * 10u) / 1024u));
    } else if (bytes > 0u) {
        snprintf(out, max, "%s \xC2\xB7 %lu B", tag, (unsigned long)bytes);
    } else {
        snprintf(out, max, "%s", tag);
    }
}

/** @brief Find an existing entry for @p path, or -1 if absent. */
static int find_path(const char *path)
{
    for (int i = 0; i < entry_count; i++) {
        if (entries[i].path[0] && strcmp(entries[i].path, path) == 0)
            return i;
    }
    return -1;
}

/** @brief Read @p entry's source into @p out, stripping CR bytes. @return length, or -1. */
static ssize_t read_entry_source(const basic_entry_t *entry, char *out, size_t cap)
{
    size_t raw = 0u, dst = 0u;

    if (!entry || !out || cap < 2u) return -1;
    if (entry->source != NULL) {
        size_t len = strlen(entry->source);

        if (len >= cap) len = cap - 1u;
        memcpy(out, entry->source, len);
        out[len] = '\0';
        return (ssize_t)len;
    }
    if (!entry->path[0]) return -1;
    if (entry->kernel_fs) {
        int fd = tiku_posix_open(entry->path, O_RDONLY);
        ssize_t n;

        if (fd < 0) return -1;
        while (raw < cap - 1u &&
               (n = tiku_posix_read(fd, out + raw, cap - 1u - raw)) > 0) {
            raw += (size_t)n;
        }
        (void)tiku_posix_close(fd);
    } else {
        FILE *f = fopen(entry->path, "rb");

        if (!f) return -1;
        raw = fread(out, 1u, cap - 1u, f);
        if (ferror(f)) {
            fclose(f);
            return -1;
        }
        fclose(f);
    }
    for (size_t i = 0; i < raw; i++) {
        if (out[i] == '\0') return -1;
        if (out[i] != '\r') out[dst++] = out[i];
    }
    out[dst] = '\0';
    return (ssize_t)dst;
}

/** @brief Update the scrollbar range and keep @p selected visible. */
static void sync_scroll(int visible_h, int reveal_selected)
{
    (void)tiku_scroll_set_range(&scroll, entry_count * ROW_H, visible_h);
    if (reveal_selected && selected >= 0 && selected < entry_count) {
        int top = selected * ROW_H;
        int bottom = top + ROW_H;

        if (top < scroll.value) {
            (void)tiku_scroll_to(&scroll, top);
        } else if (bottom > scroll.value + visible_h) {
            (void)tiku_scroll_to(&scroll, bottom - visible_h);
        }
    }
}

/** @brief Append one file-backed entry when space remains and it is not listed. */
static int add_file_entry(const char *path, const char *tag, int kernel_fs,
                          size_t bytes)
{
    int existing = find_path(path);
    const char *base;

    if (existing >= 0) return existing;
    if (entry_count >= MAX_ENTRIES) return -1;
    base = strrchr(path, '/');
    base = base ? base + 1 : path;
    basic_entry_t *e = &entries[entry_count];
    memset(e, 0, sizeof *e);
    display_name(base, e->name, sizeof e->name);
    format_sub(tag, bytes, e->subtitle, sizeof e->subtitle);
    snprintf(e->path, sizeof e->path, "%s", path);
    e->bytes = bytes;
    e->kernel_fs = kernel_fs;
    return entry_count++;
}

/** @brief Scan a desktop POSIX directory @p dir for .bas files. */
static void scan_posix_dir(const char *dir, const char *tag)
{
    DIR *d = opendir(dir);
    struct dirent *de;

    if (!d) return;
    while ((de = readdir(d)) != NULL && entry_count < MAX_ENTRIES) {
        char full[256];
        struct stat st;

        if (de->d_name[0] == '.' || !has_bas_ext(de->d_name)) continue;
        if (strcmp(de->d_name, "prog.bas") == 0) continue;
        if (snprintf(full, sizeof full, "%s/%s", dir, de->d_name) >= (int)sizeof full)
            continue;
        if (stat(full, &st) != 0 || !S_ISREG(st.st_mode)) continue;
        (void)add_file_entry(full, tag, 0, (size_t)st.st_size);
    }
    (void)closedir(d);
}

/** @brief Scan kernel /data store for top-level .bas files. */
static void scan_kernel_data(void)
{
    DIR *d = tiku_posix_opendir("/data");
    struct dirent *de;

    if (!d) return;
    while ((de = tiku_posix_readdir(d)) != NULL && entry_count < MAX_ENTRIES) {
        char full[256];

        if (de->d_name[0] == '.' || !has_bas_ext(de->d_name)) continue;
        if (strcmp(de->d_name, "prog.bas") == 0) continue;
        if (snprintf(full, sizeof full, "/data/%s", de->d_name) >= (int)sizeof full)
            continue;
        (void)add_file_entry(full, "/data", 1, 0u);
    }
    (void)tiku_posix_closedir(d);
}

/** @brief Discover .bas files across local folders and append built-in samples. */
static void refresh_entries(void)
{
    const char *home = getenv("HOME");
    char dir[256];

    entry_count = 0;
    if (home && home[0]) {
        if (snprintf(dir, sizeof dir, "%s/Documents", home) < (int)sizeof dir)
            scan_posix_dir(dir, "Documents");
        if (snprintf(dir, sizeof dir, "%s/Desktop", home) < (int)sizeof dir)
            scan_posix_dir(dir, "Desktop");
    } else {
        scan_posix_dir("/home/Documents", "Documents");
        scan_posix_dir("/home/Desktop", "Desktop");
    }
    scan_posix_dir("/Card", "Card");
    scan_kernel_data();

    for (size_t i = 0; i < sizeof builtins / sizeof builtins[0] &&
                       entry_count < MAX_ENTRIES; i++) {
        basic_entry_t *e = &entries[entry_count++];

        memset(e, 0, sizeof *e);
        snprintf(e->name, sizeof e->name, "%s", builtins[i].name);
        snprintf(e->subtitle, sizeof e->subtitle, "%s", builtins[i].subtitle);
        e->source = builtins[i].source;
        e->bytes = strlen(builtins[i].source);
    }
    if (selected >= entry_count) selected = entry_count > 0 ? 0 : -1;
    if (selected < 0 && entry_count > 0) selected = 0;
    sync_scroll(LIST_H - 4, 1);
}

/** @brief Select (and add if absent) a file chosen via Open or launch path. */
static void select_file_path(const char *path)
{
    struct stat st;
    int kernel_fs;
    size_t bytes = 0u;
    int idx;
    const char *tag = "File";

    if (!path || !path[0]) return;
    kernel_fs = strncmp(path, "/data/", 6) == 0;
    if (!kernel_fs && stat(path, &st) == 0 && S_ISREG(st.st_mode))
        bytes = (size_t)st.st_size;
    if (kernel_fs) tag = "/data";
    else if (strstr(path, "/Documents/")) tag = "Documents";
    else if (strstr(path, "/Desktop/")) tag = "Desktop";
    else if (strncmp(path, "/Card/", 6) == 0) tag = "Card";

    idx = find_path(path);
    if (idx < 0) {
        if (entry_count >= MAX_ENTRIES) {
            entry_count = MAX_ENTRIES - 1;
        }
        memmove(&entries[1], &entries[0],
                (size_t)entry_count * sizeof entries[0]);
        entry_count++;
        basic_entry_t *e = &entries[0];
        const char *base = strrchr(path, '/');

        base = base ? base + 1 : path;
        memset(e, 0, sizeof *e);
        display_name(base, e->name, sizeof e->name);
        format_sub(tag, bytes, e->subtitle, sizeof e->subtitle);
        snprintf(e->path, sizeof e->path, "%s", path);
        e->bytes = bytes;
        e->kernel_fs = kernel_fs;
        idx = 0;
    }
    selected = idx;
    status_msg[0] = '\0';
    sync_scroll(LIST_H - 4, 1);
}

/** @brief Load the selected BASIC program and launch it in Terminal. */
static void run_selected(void)
{
    char note[80];
    ssize_t len;

    if (selected < 0 || selected >= entry_count) {
        snprintf(status_msg, sizeof status_msg, "Select a BASIC program first.");
        return;
    }
    len = read_entry_source(&entries[selected], load_buf, sizeof load_buf);
    if (len <= 0) {
        snprintf(status_msg, sizeof status_msg, "Could not read %s.",
                 entries[selected].name);
        return;
    }
    note[0] = '\0';
    if (!surface_basic_load_program(load_buf, (size_t)len, note, sizeof note)) {
        snprintf(status_msg, sizeof status_msg, "%s",
                 note[0] ? note : "Could not load program into BASIC.");
        return;
    }
    if (!surface_terminal_run("basic run\r")) {
        snprintf(status_msg, sizeof status_msg, "Could not open Terminal.");
        return;
    }
    snprintf(status_msg, sizeof status_msg, "Running %s in Terminal.",
             entries[selected].name);
}

/** @brief Open Terminal and enter the interactive BASIC REPL. */
static void open_repl(void)
{
    if (!surface_terminal_run("basic\r")) {
        snprintf(status_msg, sizeof status_msg, "Could not open Terminal.");
        return;
    }
    snprintf(status_msg, sizeof status_msg, "Opened BASIC REPL in Terminal.");
}

/** @brief Mark the launcher window for repaint. */
static void request_redraw(void)
{
    if (window) tiku_trk_builtin_damage(window, window->frame);
    if (redraw) *redraw = 1;
}

/** @brief File-panel callback after the user chooses a .bas file. */
static void file_picked(void *ctx, const char *path)
{
    (void)ctx;
    if (path && path[0]) {
        select_file_path(path);
        request_redraw();
    }
}

/** @brief Pixel size for secondary captions, one rung below the UI face. */
static int small_font_px(void)
{
    int px = tiku_font_size() - 2;

    return px < 10 ? 10 : px;
}

/** @brief Smaller plain face for row subtitles and captions. */
static const tiku_font_t *small_font(void)
{
    return tiku_font_small();
}

/** @brief Draw one elided line in @p font clipped to @p r. */
static void draw_line(tiku_surface_t *s, tiku_rect_t r,
                      const tiku_font_t *font, int measure_face,
                      const char *text, tiku_rgb_t ink)
{
    char line[96];
    tiku_rect_t saved;

    if (!s || !font || !text || r.w <= 0 || r.h <= 0) return;
    tiku_text_elide(measure_face, text, r.w, line, sizeof line);
    saved = s->clip;
    tiku_clip_set(s, clip_intersect(saved, r));
    if (s->clip.w > 0 && s->clip.h > 0) {
        tiku_text(s, font, r.x,
                  r.y + (r.h - font->height) / 2 + font->ascent, line, ink);
    }
    tiku_clip_set(s, saved);
}

/** @brief Compute the list, scrollbar, status and button rectangles. */
static launcher_layout_t compute_layout(tiku_rect_t c)
{
    const tiku_font_t *sub = small_font();
    const tiku_font_t *bold = tiku_font_bold();
    int bh = tiku_ui_button_h();
    int inner_w = c.w - 2 * PAD;
    int hdr_h = bold->height + 6;
    int btn_y = c.y + c.h - PAD - bh;
    int status_h = sub->height + 4;
    int status_y = btn_y - 6 - status_h;
    int list_y = c.y + PAD + hdr_h;
    int list_h = status_y - 6 - list_y;
    launcher_layout_t l;

    if (list_h < ROW_H * 2 + 4) list_h = ROW_H * 2 + 4;
    l.header = (tiku_rect_t){ c.x + PAD, c.y + PAD, inner_w, hdr_h };
    l.list = (tiku_rect_t){ c.x + PAD, list_y, inner_w, list_h };
    l.has_scroll = entry_count * ROW_H > list_h - 4;
    l.scrollbar = (tiku_rect_t){
        l.list.x + l.list.w - SCROLL_W - 1, l.list.y + 1,
        SCROLL_W, l.list.h - 2
    };
    l.list_inner = (tiku_rect_t){
        l.list.x + 2, l.list.y + 2,
        l.list.w - 4 - (l.has_scroll ? SCROLL_W : 0), l.list.h - 4
    };
    l.status = (tiku_rect_t){ c.x + PAD, status_y, inner_w, status_h };
    l.open_btn = (tiku_rect_t){ c.x + PAD, btn_y, 88, bh };
    l.run_btn = (tiku_rect_t){ c.x + c.w - PAD - 96, btn_y, 96, bh };
    l.repl_btn = (tiku_rect_t){ l.run_btn.x - 8 - 80, btn_y, 80, bh };
    return l;
}

/** @brief Register bottom-bar buttons with the dialog router. */
static void register_controls(launcher_layout_t l)
{
    tiku_dialog_begin(&dialog, CTL_RUN, -1);
    tiku_dialog_add(&dialog, CTL_OPEN, l.open_btn, TIKU_DIALOG_BUTTON, 1);
    tiku_dialog_add(&dialog, CTL_REPL, l.repl_btn, TIKU_DIALOG_BUTTON, 1);
    tiku_dialog_add(&dialog, CTL_RUN, l.run_btn, TIKU_DIALOG_BUTTON,
                    selected >= 0 && selected < entry_count);
    tiku_dialog_end(&dialog);
}

/** @brief Fallback icon when the desktop icon sheet does not provide app_basic. */
static void paint_fallback_icon(tiku_surface_t *s, int x, int y, int sz,
                                int active)
{
    tiku_rgb_t bg = active ? TIKU_C_SELTEXT
                           : tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_2);
    tiku_rgb_t fg = active ? TIKU_C_SELECT : TIKU_C_TEXT;
    const tiku_font_t *bold = tiku_font_bold();

    tiku_fill_round(s, (tiku_rect_t){ x, y, sz, sz }, 4, TIKU_CORNER_ALL, bg);
    tiku_text(s, bold, x + 4, y + (sz - bold->height) / 2 + bold->ascent,
              ">_", fg);
}

/** @brief Paint one list row at @p r inside the clipped list viewport. */
static void paint_row(tiku_surface_t *s, tiku_rect_t r, const basic_entry_t *e,
                      int is_selected, int draw_sep)
{
    const tiku_font_t *bold = tiku_font_bold();
    const tiku_font_t *sub = small_font();
    int sub_face = small_font_px();
    tiku_rgb_t title_ink = is_selected ? TIKU_C_SELTEXT : TIKU_C_TEXT;
    tiku_rgb_t sel_sub = tiku_dim(TIKU_C_SELTEXT,
                                  tiku_dim(TIKU_C_SELTEXT, TIKU_C_SELECT));
    tiku_rgb_t sub_ink = is_selected ? sel_sub
                                     : tiku_dim(TIKU_C_TEXT, TIKU_C_DOC);
    int ix = r.x + 8;
    int iy = r.y + (r.h - ICON_SZ) / 2;
    int tx = ix + ICON_SZ + 10;
    int tw = r.x + r.w - tx - 8;
    int ty = r.y + (r.h - (bold->height + sub->height + 1)) / 2;

    if (is_selected) {
        tiku_fill_round(s, (tiku_rect_t){ r.x + 2, r.y + 1, r.w - 4, r.h - 2 },
                        3, TIKU_CORNER_ALL, TIKU_C_SELECT);
    } else if (draw_sep) {
        tiku_hline(s, r.x + 8, r.y + r.h - 1, r.w - 16,
                   tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_1));
    }
    if (!tiku_icon_paint(s, "app_basic", ix, iy, ICON_SZ)) {
        paint_fallback_icon(s, ix, iy, ICON_SZ, is_selected);
    }
    draw_line(s, (tiku_rect_t){ tx, ty, tw, bold->height },
              bold, TIKU_MEASURE_BOLD, e->name, title_ink);
    draw_line(s, (tiku_rect_t){ tx, ty + bold->height + 1, tw, sub->height },
              sub, sub_face, e->subtitle, sub_ink);
}

/** @brief Paint the scrollable BASIC launcher window contents. */
static void paint(tiku_window_t *w, tiku_surface_t *s, tiku_rect_t r, void *ctx)
{
    const tiku_font_t *sub = small_font();
    const tiku_font_t *bold = tiku_font_bold();
    int sub_face = small_font_px();
    tiku_rgb_t quiet = tiku_dim(TIKU_C_TEXT, TIKU_C_PANEL);
    tiku_rgb_t border = tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_2);
    launcher_layout_t l = compute_layout(r);
    char count_s[24];
    tiku_rect_t saved_clip;

    (void)w;
    (void)ctx;
    sync_scroll(l.list_inner.h, 0);

    tiku_ui_panel(s, r);
    tiku_text(s, bold, l.header.x, l.header.y + bold->ascent,
              "BASIC Programs", TIKU_C_TEXT);
    snprintf(count_s, sizeof count_s, "%d %s", entry_count,
             entry_count == 1 ? "program" : "programs");
    tiku_text(s, sub, l.header.x + l.header.w - tiku_text_width(sub, count_s),
              l.header.y + bold->ascent, count_s, quiet);

    /* Scrollable list container. */
    tiku_fill_round(s, l.list, 4, TIKU_CORNER_ALL, TIKU_C_DOC);
    saved_clip = s->clip;
    tiku_clip_set(s, clip_intersect(saved_clip, l.list_inner));
    if (s->clip.w > 0 && s->clip.h > 0) {
        int first = scroll.value / ROW_H;
        int last = (scroll.value + l.list_inner.h + ROW_H - 1) / ROW_H;

        if (first < 0) first = 0;
        if (last > entry_count) last = entry_count;
        for (int i = first; i < last; i++) {
            tiku_rect_t row = {
                l.list_inner.x,
                l.list_inner.y + i * ROW_H - scroll.value,
                l.list_inner.w, ROW_H
            };
            int sep = (i + 1 < entry_count) && (i + 1 != selected);

            paint_row(s, row, &entries[i], i == selected, sep);
        }
    }
    tiku_clip_set(s, saved_clip);
    if (l.has_scroll) {
        int maxv = tiku_scroll_max(&scroll);
        float pos = maxv > 0 ? (float)scroll.value / (float)maxv : 0.0f;
        float frac = scroll.total > 0
                         ? (float)scroll.visible / (float)scroll.total : 1.0f;

        tiku_ui_scrollbar(s, l.scrollbar, pos, frac, 0);
    }
    tiku_frame_round(s, l.list, 4, TIKU_CORNER_ALL, border);

    if (status_msg[0]) {
        draw_line(s, l.status, sub, sub_face, status_msg, quiet);
    }

    tiku_ui_dialog_button(s, &dialog, CTL_OPEN, l.open_btn, "Open...", 1);
    tiku_ui_dialog_button(s, &dialog, CTL_REPL, l.repl_btn, "REPL", 1);
    tiku_ui_dialog_button(s, &dialog, CTL_RUN, l.run_btn, "Run",
                          selected >= 0 && selected < entry_count);
}

/** @brief Consume scrollbar drag/click and wheel events on the list. */
static int handle_scroll(launcher_layout_t l, const tiku_event_t *ev)
{
    int track_len = l.scrollbar.h - 2 * SCROLL_W;

    if (!l.has_scroll || track_len <= 0) return 0;
    if (ev->type == TIKU_EVENT_POINTER_DOWN && ev->button == 1u &&
        pt_in(l.scrollbar, ev->x, ev->y)) {
        int rel = ev->y - l.scrollbar.y;

        if (rel < SCROLL_W) {
            (void)tiku_scroll_to(&scroll, scroll.value - ROW_H);
        } else if (rel >= l.scrollbar.h - SCROLL_W) {
            (void)tiku_scroll_to(&scroll, scroll.value + ROW_H);
        } else {
            (void)tiku_scroll_press(&scroll, track_len, rel - SCROLL_W);
        }
        return 1;
    }
    if (scroll.tracking && ev->type == TIKU_EVENT_POINTER_MOVE) {
        (void)tiku_scroll_drag(&scroll, track_len,
                               ev->y - l.scrollbar.y - SCROLL_W);
        return 1;
    }
    if (scroll.tracking && ev->type == TIKU_EVENT_POINTER_UP) {
        tiku_scroll_release(&scroll);
        return 1;
    }
    if (ev->type == TIKU_EVENT_WHEEL && pt_in(l.list, ev->x, ev->y)) {
        (void)tiku_scroll_to(&scroll, scroll.value + ev->dy * ROW_H);
        return 1;
    }
    return 0;
}

/** @brief Select @p idx and reveal it in the list. */
static void move_selection(int idx, int visible_h)
{
    if (entry_count <= 0) return;
    if (idx < 0) idx = 0;
    if (idx >= entry_count) idx = entry_count - 1;
    selected = idx;
    status_msg[0] = '\0';
    sync_scroll(visible_h, 1);
}

/** @brief Handle pointer and keyboard events for the launcher window. */
static int on_event(tiku_window_t *w, const tiku_event_t *ev, void *ctx)
{
    launcher_layout_t l = compute_layout(tiku_window_content(w));
    int id;

    (void)ctx;
    sync_scroll(l.list_inner.h, 0);
    if (handle_scroll(l, ev)) {
        request_redraw();
        return 0;
    }
    if (ev->type == TIKU_EVENT_POINTER_DOWN && ev->button == 1u &&
        pt_in(l.list_inner, ev->x, ev->y)) {
        int idx = (ev->y - l.list_inner.y + scroll.value) / ROW_H;

        if (idx >= 0 && idx < entry_count) {
            int double_click = (idx == last_clicked && ev->time_us > 0 &&
                                last_click_us > 0 &&
                                ev->time_us - last_click_us <= DOUBLE_CLICK_US);

            move_selection(idx, l.list_inner.h);
            last_clicked = idx;
            last_click_us = ev->time_us;
            if (double_click) {
                last_clicked = -1;
                run_selected();
            }
            request_redraw();
            return 0;
        }
    }
    if (ev->type == TIKU_EVENT_KEY_DOWN) {
        if (ev->key == TIKU_KEY_ESCAPE) return 1;
        if ((ev->modifiers & TIKU_MOD_CMD) &&
            (ev->key == 'o' || ev->key == 'O')) {
            tiku_trk_builtin_pick_file("/home/Documents", file_picked, NULL);
            return 0;
        }
        if (ev->key == TIKU_KEY_UP) {
            move_selection(selected - 1, l.list_inner.h);
            request_redraw();
            return 0;
        }
        if (ev->key == TIKU_KEY_DOWN) {
            move_selection(selected + 1, l.list_inner.h);
            request_redraw();
            return 0;
        }
        if (ev->key == TIKU_KEY_PAGE_UP) {
            move_selection(selected - 4, l.list_inner.h);
            request_redraw();
            return 0;
        }
        if (ev->key == TIKU_KEY_PAGE_DOWN) {
            move_selection(selected + 4, l.list_inner.h);
            request_redraw();
            return 0;
        }
        if (ev->key == TIKU_KEY_HOME) {
            move_selection(0, l.list_inner.h);
            request_redraw();
            return 0;
        }
        if (ev->key == TIKU_KEY_END) {
            move_selection(entry_count - 1, l.list_inner.h);
            request_redraw();
            return 0;
        }
    }

    register_controls(l);
    id = tiku_dialog_event(&dialog, ev).activated;
    if (id == CTL_OPEN) {
        tiku_trk_builtin_pick_file("/home/Documents", file_picked, NULL);
    } else if (id == CTL_REPL) {
        open_repl();
    } else if (id == CTL_RUN) {
        run_selected();
    }
    request_redraw();
    return 0;
}

/** @brief Allow closing and clear the cached window handle. */
static int on_close(tiku_window_t *w, void *ctx)
{
    (void)w;
    (void)ctx;
    window = NULL;
    last_clicked = -1;
    return 1;
}

/*---------------------------------------------------------------------------*/
/* PUBLIC FUNCTIONS                                                          */
/*---------------------------------------------------------------------------*/

tiku_window_t *surface_basic_launcher_open(tiku_workspace_t *workspace,
                                           tiku_rect_t area, int *dirty,
                                           const char *path)
{
    redraw = dirty;
    if (window && window->open) {
        refresh_entries();
        if (path && path[0]) select_file_path(path);
        tiku_workspace_activate(workspace, window);
        request_redraw();
        return window;
    }

    tiku_dialog_init(&dialog);
    tiku_scroll_init(&scroll, ROW_H);
    status_msg[0] = '\0';
    last_clicked = -1;
    last_click_us = 0;
    refresh_entries();
    if (path && path[0]) select_file_path(path);

    int w = LAUNCHER_W < area.w - 16 ? LAUNCHER_W : area.w - 16;
    int h = LAUNCHER_H < area.h - 16 ? LAUNCHER_H : area.h - 16;
    tiku_rect_t frame = {
        area.x + (area.w - w) / 2,
        area.y + (area.h - h) / 2,
        w, h
    };

    window = tiku_workspace_open(workspace, "Basic Launcher", frame, paint, NULL,
                                 NULL);
    if (window) {
        tiku_window_set_size_controls(window, 0, 0);
        tiku_window_set_handlers(window, on_event, on_close, NULL);
        request_redraw();
    }
    return window;
}
