/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_basic_launcher.c - BASIC launcher tests
 *
 * Runs the desktop program selector with host substitutes for the board
 * services.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "basic_launcher.h"
#include "terminal.h"
#include "tiku_font.h"
#include "tiku_gfx.h"
#include "tiku_posix.h"
#include "tiku_trk_builtin.h"
#include "tiku_ui.h"
#include <assert.h>
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

static char loaded_source[1024];
static int load_calls;
static int load_refuse;
static char term_cmd[64];
static int term_calls;
static void (*pick_cb)(void *, const char *);
static void *pick_ctx;
static char pick_start[128];
static int pick_calls;

static const char *kernel_bas = "10 PRINT \"SENSOR\"\n20 END\n";
static struct dirent kernel_entries[2];
static int kernel_dir_idx;
static int kernel_fd_open;
static size_t kernel_read_off;

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

int surface_basic_load_program(const char *source, size_t length, char *note, size_t cap)
{
    load_calls++;
    if (load_refuse) {
        if (note && cap) snprintf(note, cap, "BASIC is already running.");
        return 0;
    }
    assert(source != NULL && length > 0u && length < sizeof loaded_source);
    memcpy(loaded_source, source, length);
    loaded_source[length] = '\0';
    return 1;
}

int surface_terminal_run(const char *command)
{
    term_calls++;
    snprintf(term_cmd, sizeof term_cmd, "%s", command ? command : "");
    return 1;
}

void tiku_trk_builtin_damage(tiku_window_t *window, tiku_rect_t rect)
{
    (void)window;
    (void)rect;
}

void tiku_trk_builtin_pick_file(const char *start,
                                void (*picked)(void *ctx, const char *path),
                                void *ctx)
{
    pick_calls++;
    snprintf(pick_start, sizeof pick_start, "%s", start ? start : "");
    pick_cb = picked;
    pick_ctx = ctx;
}

DIR *tiku_posix_opendir(const char *path)
{
    if (!path || strcmp(path, "/data") != 0) return NULL;
    memset(kernel_entries, 0, sizeof kernel_entries);
    snprintf(kernel_entries[0].d_name, sizeof kernel_entries[0].d_name, "prog.bas");
    snprintf(kernel_entries[1].d_name, sizeof kernel_entries[1].d_name, "sensor.bas");
    kernel_dir_idx = 0;
    return (DIR *)&kernel_dir_idx;
}

struct dirent *tiku_posix_readdir(DIR *dir)
{
    if (dir != (DIR *)&kernel_dir_idx || kernel_dir_idx >= 2) return NULL;
    return &kernel_entries[kernel_dir_idx++];
}

int tiku_posix_closedir(DIR *dir)
{
    (void)dir;
    return 0;
}

int tiku_posix_open(const char *path, int flags)
{
    (void)flags;
    if (path && strcmp(path, "/data/sensor.bas") == 0) {
        kernel_fd_open = 1;
        kernel_read_off = 0u;
        return 7;
    }
    return -1;
}

ssize_t tiku_posix_read(int fd, void *buf, size_t n)
{
    size_t len = strlen(kernel_bas);

    if (fd != 7 || !kernel_fd_open || kernel_read_off >= len) return 0;
    size_t take = len - kernel_read_off;
    if (take > n) take = n;
    memcpy(buf, kernel_bas + kernel_read_off, take);
    kernel_read_off += take;
    return (ssize_t)take;
}

int tiku_posix_close(int fd)
{
    if (fd == 7) kernel_fd_open = 0;
    return 0;
}

static void click_pt(tiku_window_t *w, int x, int y, int64_t time_us)
{
    tiku_event_t down = { .type = TIKU_EVENT_POINTER_DOWN, .button = 1u,
                          .x = x, .y = y, .time_us = time_us };
    tiku_event_t up = { .type = TIKU_EVENT_POINTER_UP, .button = 1u,
                        .x = x, .y = y, .time_us = time_us + 20000 };

    assert(w->event != NULL);
    (void)w->event(w, &down, NULL);
    (void)w->event(w, &up, NULL);
}

static void write_file_text(const char *path, const char *text)
{
    FILE *f = fopen(path, "wb");

    assert(f != NULL);
    assert(fwrite(text, 1u, strlen(text), f) == strlen(text));
    assert(fclose(f) == 0);
}

static void save_ppm(const tiku_surface_t *s, const char *path)
{
    FILE *f = fopen(path, "wb");

    assert(f != NULL);
    fprintf(f, "P6\n%d %d\n255\n", s->w, s->h);
    for (int i = 0; i < s->w * s->h; i++) {
        uint32_t c = s->px[i];
        unsigned char rgb[3] = {
            (unsigned char)((c >> 16) & 0xffu),
            (unsigned char)((c >> 8) & 0xffu),
            (unsigned char)(c & 0xffu)
        };
        fwrite(rgb, 1u, 3u, f);
    }
    fclose(f);
}

/*---------------------------------------------------------------------------*/
/* TEST CASES                                                                */
/*---------------------------------------------------------------------------*/

int main(int argc, char **argv)
{
    char home[] = "/tmp/basic-launcher-XXXXXX";
    char docs[160], blink[200], ignored[200], prog[200], custom[200];
    int dirty = 0;
    tiku_surface_t *surf;
    tiku_workspace_t *ws;
    tiku_window_t *w;
    tiku_rect_t c;

    assert(mkdtemp(home) != NULL);
    assert(setenv("HOME", home, 1) == 0);
    snprintf(docs, sizeof docs, "%s/Documents", home);
    assert(mkdir(docs, 0755) == 0);
    snprintf(blink, sizeof blink, "%s/blink.bas", docs);
    snprintf(ignored, sizeof ignored, "%s/notes.txt", docs);
    snprintf(prog, sizeof prog, "%s/prog.bas", docs);
    snprintf(custom, sizeof custom, "%s/custom.bas", home);
    write_file_text(blink, "10 PRINT \"BLINK\"\r\n20 END\r\n");
    write_file_text(ignored, "plain text\n");
    write_file_text(prog, "10 PRINT \"INTERNAL\"\n");
    write_file_text(custom, "10 PRINT \"CUSTOM\"\n20 END\n");

    surf = tiku_surface_new(640, 440, TIKU_C_BACKDROP);
    ws = tiku_workspace_new(surf);
    assert(surf && ws);

    w = surface_basic_launcher_open(ws, (tiku_rect_t){ 0, 0, 640, 440 }, &dirty, NULL);
    assert(w != NULL && w->open);
    tiku_workspace_draw(ws);
    c = tiku_window_content(w);

    /* Optionally capture light, dark, and monochrome previews. */
    if (argc >= 3 && strcmp(argv[1], "--preview") == 0) {
        char out[256];
        const tiku_theme_t *themes[3] = { NULL, tiku_theme_dark(), tiku_theme_mono() };
        const char *names[3] = { "light", "dark", "mono" };

        for (int t = 0; t < 3; t++) {
            tiku_theme_set(themes[t]);
            tiku_workspace_cache_forget(ws, w);
            tiku_workspace_draw(ws);
            snprintf(out, sizeof out, "%s/basic-launcher-%s.ppm", argv[2], names[t]);
            save_ppm(surf, out);
        }
        tiku_theme_set(NULL);
    }

    /* Click Run: loads blink.bas with CR stripped and runs basic in Terminal. */
    int bh = tiku_ui_button_h();
    int btn_y = c.y + c.h - 12 - bh + bh / 2;
    click_pt(w, c.x + c.w - 12 - 48, btn_y, 100000);
    assert(load_calls == 1);
    assert(strcmp(loaded_source, "10 PRINT \"BLINK\"\n20 END\n") == 0);
    assert(term_calls == 1 && strcmp(term_cmd, "basic run\r") == 0);

    /* Click REPL: launches interactive BASIC in Terminal. */
    click_pt(w, c.x + c.w - 12 - 96 - 8 - 40, btn_y, 200000);
    assert(term_calls == 2 && strcmp(term_cmd, "basic\r") == 0);

    /* Click Open...: invokes file picker and loads chosen custom.bas. */
    click_pt(w, c.x + 12 + 44, btn_y, 300000);
    assert(pick_calls == 1 && strcmp(pick_start, "/home/Documents") == 0);
    assert(pick_cb != NULL);
    pick_cb(pick_ctx, custom);
    click_pt(w, c.x + c.w - 12 - 48, btn_y, 400000);
    assert(load_calls == 2);
    assert(strcmp(loaded_source, "10 PRINT \"CUSTOM\"\n20 END\n") == 0);
    assert(term_calls == 3 && strcmp(term_cmd, "basic run\r") == 0);

    /* Double-click row 2 (slot 2 = /data/sensor.bas after custom inserted at 0). */
    int hdr_h = tiku_font_bold()->height + 6;
    int list_x = c.x + 12 + 40;
    int list_y = c.y + 12 + hdr_h + 2;
    click_pt(w, list_x, list_y + 2 * 36 + 18, 1000000);
    click_pt(w, list_x, list_y + 2 * 36 + 18, 1100000);
    assert(load_calls == 3);
    assert(strcmp(loaded_source, kernel_bas) == 0);
    assert(term_calls == 4 && strcmp(term_cmd, "basic run\r") == 0);

    /* Scroll down via wheel to reach the last built-in item (Primes) and click it. */
    const tiku_font_t *sub = tiku_font_at(10);
    assert(sub != NULL && sub->height < tiku_font_plain()->height);
    int status_y = c.y + c.h - 12 - bh - 6 - (sub->height + 4);
    int list_h = status_y - 6 - (c.y + 12 + hdr_h);
    tiku_event_t wheel = { .type = TIKU_EVENT_WHEEL, .x = list_x, .y = list_y + 40,
                           .dy = 6, .time_us = 1500000 };
    (void)w->event(w, &wheel, NULL);
    /* Bottom visible row is now the last entry (Primes). */
    click_pt(w, list_x, list_y + list_h - 4 - 18, 1600000);
    click_pt(w, c.x + c.w - 12 - 48, btn_y, 1700000);
    assert(load_calls == 4 && strstr(loaded_source, "Primes up to 100") != NULL);
    assert(term_calls == 5 && strcmp(term_cmd, "basic run\r") == 0);

    /* Keyboard Home returns to slot 0 (custom.bas). */
    tiku_event_t home_key = { .type = TIKU_EVENT_KEY_DOWN, .key = TIKU_KEY_HOME,
                              .time_us = 1800000 };
    (void)w->event(w, &home_key, NULL);
    click_pt(w, c.x + c.w - 12 - 48, btn_y, 1900000);
    assert(load_calls == 5 && strcmp(loaded_source, "10 PRINT \"CUSTOM\"\n20 END\n") == 0);
    assert(term_calls == 6);

    /* Refused BASIC load does not launch Terminal. */
    load_refuse = 1;
    click_pt(w, c.x + c.w - 12 - 48, btn_y, 2000000);
    assert(load_calls == 6 && term_calls == 6);

    tiku_workspace_close(ws, w);
    tiku_workspace_free(ws);
    tiku_surface_free(surf);
    unlink(blink);
    unlink(ignored);
    unlink(prog);
    unlink(custom);
    rmdir(docs);
    rmdir(home);
    puts("PASS basic_launcher: discovery, Open picker, double-click, REPL, and Terminal launch");
    return 0;
}
