/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * test_vfs_explorer.c - host tests for VFS Explorer navigation, read policy
 * and value writes with keyboard focus.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "vfs_explorer.h"
#include "tiku_gfx.h"
#include "tiku_msg.h"
#include "tiku_posix.h"
#include "tiku_remote.h"
#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/*---------------------------------------------------------------------------*/
/* MOCK KERNEL VFS                                                           */
/*---------------------------------------------------------------------------*/

static const char mock_manifest[] =
    "# path\ttype\tperms\tmeta(vtype,unit,fresh,cost[,lo..hi])\tcap\tid\n"
    "/sys\td\t--\t-\t-\t00000001\n"
    "/sys/uptime\tf\tr-\tu32,s,live,free;read=safe\t-\t00000002\n"
    "/sys/device\td\t--\t-\t-\t00000003\n"
    "/sys/device/name\tf\trw\tstr,-,cached,free;read=safe\tsys\t00000004\n"
    "/sys/wifi\td\t--\t-\t-\t00000005\n"
    "/sys/wifi/pass\tf\trw\tstr,-,cached,free;read=safe;secret\tnet\t00000006\n"
    "/sys/radio\td\t--\t-\t-\t00000007\n"
    "/sys/radio/txpower\tf\trw\ti32,count,cached,free,-20..10;read=safe\thw\t00000008\n"
    "/dev\td\t--\t-\t-\t00000009\n"
    "/dev/led0\tf\trw\tbool,bool,cached,free,0..1;read=safe\thw\t0000000a\n"
    "/dev/random\tf\tr-\tu32,-,live,periph;read=consumes\t-\t0000000b\n"
    "/data\td\t--\t-\t-\t0000000c\n";

static unsigned uptime_val = 42u;
static char dev_name[64] = "ek-ra8p1\n";
static char wifi_pass[64] = "secret-pw";
static char led0_val[8] = "0\n";
static int txpower_val = 9;
static char data_note[64] = "hello data";
static int random_reads = 0;
static int secret_reads = 0;
static int deny_hw = 0;

typedef struct {
    int used;
    int write;
    char path[96];
    char buf[2048];
    size_t len;
    size_t off;
} mock_fd_t;

static mock_fd_t mfds[8];

typedef struct {
    int used;
    int pos;
    char path[96];
    struct dirent ent;
} mock_dir_t;

static mock_dir_t mdirs[4];

int tiku_posix_open(const char *path, int flags)
{
    int acc = flags & O_ACCMODE;
    int slot = -1;

    for (int i = 0; i < 8; i++) {
        if (!mfds[i].used) {
            slot = i;
            break;
        }
    }
    assert(slot >= 0);
    memset(&mfds[slot], 0, sizeof mfds[slot]);
    mfds[slot].used = 1;
    mfds[slot].write = (acc != O_RDONLY);
    snprintf(mfds[slot].path, sizeof mfds[slot].path, "%s", path);

    if (!mfds[slot].write) {
        if (strcmp(path, "/sys/vfs/manifest") == 0) {
            snprintf(mfds[slot].buf, sizeof mfds[slot].buf, "%s", mock_manifest);
        } else if (strcmp(path, "/sys/uptime") == 0) {
            snprintf(mfds[slot].buf, sizeof mfds[slot].buf, "%u\n", uptime_val);
        } else if (strcmp(path, "/sys/device/name") == 0) {
            snprintf(mfds[slot].buf, sizeof mfds[slot].buf, "%s", dev_name);
        } else if (strcmp(path, "/sys/wifi/pass") == 0) {
            secret_reads++;
            errno = EACCES;
            mfds[slot].used = 0;
            return -1;
        } else if (strcmp(path, "/sys/radio/txpower") == 0) {
            snprintf(mfds[slot].buf, sizeof mfds[slot].buf, "%d\n", txpower_val);
        } else if (strcmp(path, "/dev/led0") == 0) {
            snprintf(mfds[slot].buf, sizeof mfds[slot].buf, "%s", led0_val);
        } else if (strcmp(path, "/dev/random") == 0) {
            random_reads++;
            snprintf(mfds[slot].buf, sizeof mfds[slot].buf, "0xdeadbeef\n");
        } else if (strcmp(path, "/data/note.txt") == 0) {
            snprintf(mfds[slot].buf, sizeof mfds[slot].buf, "%s", data_note);
        } else {
            errno = ENOENT;
            mfds[slot].used = 0;
            return -1;
        }
        mfds[slot].len = strlen(mfds[slot].buf);
    }
    return slot + 3;
}

ssize_t tiku_posix_read(int fd, void *buf, size_t n)
{
    int i = fd - 3;
    size_t rem, take;

    assert(i >= 0 && i < 8 && mfds[i].used && !mfds[i].write);
    rem = mfds[i].len - mfds[i].off;
    take = rem < n ? rem : n;
    if (take > 0u) {
        memcpy(buf, mfds[i].buf + mfds[i].off, take);
        mfds[i].off += take;
    }
    return (ssize_t)take;
}

ssize_t tiku_posix_write(int fd, const void *buf, size_t n)
{
    int i = fd - 3;
    char tmp[64];

    assert(i >= 0 && i < 8 && mfds[i].used && mfds[i].write);
    if (n >= sizeof tmp) {
        errno = EINVAL;
        return -1;
    }
    memcpy(tmp, buf, n);
    tmp[n] = '\0';

    if (strcmp(mfds[i].path, "/dev/led0") == 0) {
        if (deny_hw) {
            errno = EPERM;
            return -1;
        }
        if (strcmp(tmp, "0") != 0 && strcmp(tmp, "1") != 0) {
            errno = EINVAL;
            return -1;
        }
        snprintf(led0_val, sizeof led0_val, "%.6s\n", tmp);
        return (ssize_t)n;
    }
    if (strcmp(mfds[i].path, "/sys/radio/txpower") == 0) {
        char *end = NULL;
        long v = strtol(tmp, &end, 10);
        if (end == tmp || *end != '\0') {
            errno = EINVAL;
            return -1;
        }
        if (v < -20 || v > 10) {
            errno = ERANGE;
            return -1;
        }
        txpower_val = (int)v;
        return (ssize_t)n;
    }
    if (strcmp(mfds[i].path, "/sys/device/name") == 0) {
        snprintf(dev_name, sizeof dev_name, "%.60s\n", tmp);
        return (ssize_t)n;
    }
    if (strcmp(mfds[i].path, "/sys/wifi/pass") == 0) {
        snprintf(wifi_pass, sizeof wifi_pass, "%s", tmp);
        return (ssize_t)n;
    }
    if (strcmp(mfds[i].path, "/data/note.txt") == 0) {
        snprintf(data_note, sizeof data_note, "%s", tmp);
        return (ssize_t)n;
    }
    errno = EACCES;
    return -1;
}

int tiku_posix_close(int fd)
{
    int i = fd - 3;
    assert(i >= 0 && i < 8 && mfds[i].used);
    mfds[i].used = 0;
    return 0;
}

DIR *tiku_posix_opendir(const char *path)
{
    for (int i = 0; i < 4; i++) {
        if (!mdirs[i].used) {
            mdirs[i].used = 1;
            mdirs[i].pos = 0;
            snprintf(mdirs[i].path, sizeof mdirs[i].path, "%s", path);
            return (DIR *)&mdirs[i];
        }
    }
    return NULL;
}

struct dirent *tiku_posix_readdir(DIR *dir)
{
    mock_dir_t *d = (mock_dir_t *)dir;
    assert(d != NULL && d->used);
    if (strcmp(d->path, "/data") == 0 && d->pos == 0) {
        d->pos++;
        memset(&d->ent, 0, sizeof d->ent);
        snprintf(d->ent.d_name, sizeof d->ent.d_name, "note.txt");
        d->ent.d_type = DT_REG;
        return &d->ent;
    }
    return NULL;
}

int tiku_posix_closedir(DIR *dir)
{
    mock_dir_t *d = (mock_dir_t *)dir;
    assert(d != NULL && d->used);
    d->used = 0;
    return 0;
}

int tiku_posix_stat(const char *path, struct stat *st)
{
    memset(st, 0, sizeof *st);
    if (strcmp(path, "/data/note.txt") == 0) {
        st->st_mode = S_IFREG | 0644;
        return 0;
    }
    errno = ENOENT;
    return -1;
}

/*---------------------------------------------------------------------------*/
/* MOCK APP HOST                                                             */
/*---------------------------------------------------------------------------*/

static void (*draw_cb)(void *, uint32_t, tiku_surface_t *);
static void *draw_app;
static int win_w, win_h;
static int sizeable_called, menus_called, redraws;
static int text_focus_state, text_focus_events;
static tiku_surface_t *surf;

static uint32_t host_open_drawn(void *ctx, const char *title, int w, int h,
                                void (*draw)(void *, uint32_t, tiku_surface_t *),
                                void *app)
{
    (void)ctx;
    assert(strcmp(title, "VFS Explorer") == 0);
    win_w = w;
    win_h = h;
    draw_cb = draw;
    draw_app = app;
    surf = tiku_surface_new(w, h, TIKU_C_PANEL);
    assert(surf != NULL);
    return 1u;
}

static void host_redraw(void *ctx, uint32_t id)
{
    (void)ctx;
    assert(id == 1u);
    redraws++;
    if (draw_cb && surf) draw_cb(draw_app, id, surf);
}

static int host_sizeable(void *ctx, uint32_t id)
{
    (void)ctx;
    assert(id == 1u);
    sizeable_called++;
    return 1;
}

static int host_menus(void *ctx, uint32_t id, const tiku_menuset_t *set)
{
    (void)ctx;
    assert(id == 1u && set->nmenu == 1 && set->menu[0].nitem >= 5);
    menus_called++;
    return 1;
}

static int host_send_message(void *ctx, const tiku_msg_t *m)
{
    (void)ctx;
    if (tiku_msg_what(m) == TIKU_MSG_TEXT_FOCUS) {
        int32_t win = 0, active = 0;
        assert(tiku_msg_find_int32(m, "window", 0, &win) && win == 1);
        assert(tiku_msg_find_int32(m, "active", 0, &active));
        text_focus_state = active;
        text_focus_events++;
        return 1;
    }
    return 0;
}

static void tap(void *app, int x, int y)
{
    tiku_event_t d = { .type = TIKU_EVENT_POINTER_DOWN, .button = 1, .x = x, .y = y };
    tiku_event_t u = { .type = TIKU_EVENT_POINTER_UP, .button = 1, .x = x, .y = y };
    assert(surface_vfs_explorer_app.event(app, &d) == 0);
    assert(surface_vfs_explorer_app.event(app, &u) == 0);
}

static void drag(void *app, int x0, int y0, int x1, int y1)
{
    tiku_event_t d = { .type = TIKU_EVENT_POINTER_DOWN, .button = 1, .x = x0, .y = y0 };
    tiku_event_t m = { .type = TIKU_EVENT_POINTER_MOVE, .button = 1, .x = x1, .y = y1 };
    tiku_event_t u = { .type = TIKU_EVENT_POINTER_UP, .button = 1, .x = x1, .y = y1 };
    assert(surface_vfs_explorer_app.event(app, &d) == 0);
    assert(surface_vfs_explorer_app.event(app, &m) == 0);
    assert(surface_vfs_explorer_app.event(app, &u) == 0);
}

static void press_key(void *app, unsigned key, char ch)
{
    tiku_event_t e = { .type = TIKU_EVENT_KEY_DOWN, .key = key };
    if (ch) e.text[0] = ch;
    assert(surface_vfs_explorer_app.event(app, &e) == 0);
}

int main(void)
{
    static const tiku_app_services_t services = {
        .open_drawn = host_open_drawn,
        .redraw = host_redraw,
        .sizeable = host_sizeable,
        .menus = host_menus,
        .send_message = host_send_message
    };
    void *app = NULL;

    assert(surface_vfs_explorer_app.start(&app, &services) == 0);
    assert(app != NULL && sizeable_called == 1 && menus_called == 1 && redraws >= 1);
    assert(secret_reads == 0 && random_reads == 0);

    /* Expand /sys (row 0) and navigate to /sys/uptime, then tick Live mode. */
    press_key(app, TIKU_KEY_RIGHT, 0);
    press_key(app, TIKU_KEY_DOWN, 0); /* /sys/uptime */
    /* Enable Live via menu command 2 and advance tick. */
    assert(surface_vfs_explorer_app.pick(app, 1, 2) == 0);
    uptime_val = 99u;
    surface_vfs_explorer_app.tick(app, 1000000);
    assert(secret_reads == 0 && random_reads == 0);

    /* Expand All (menu command 4), verify /sys/wifi/pass is NOT passively read,
     * and /dev/random is NOT passively read until explicit Read Now tap. */
    assert(surface_vfs_explorer_app.pick(app, 1, 4) == 0);
    /* Walk through every node using Down key; secret & consumes stay unread. */
    for (int i = 0; i < 16; i++) {
        press_key(app, TIKU_KEY_DOWN, 0);
    }
    assert(secret_reads == 0);
    assert(random_reads == 0);

    /* Move back up to /dev/random (2nd from bottom before /data and /data/note.txt). */
    /* Switch to Writable Only filter (menu command 3): shows
     * 0: /sys/device/name
     * 1: /sys/wifi/pass
     * 2: /sys/radio/txpower
     * 3: /dev/led0
     * 4: /data/note.txt */
    assert(surface_vfs_explorer_app.pick(app, 1, 3) == 0);
    /* Select /sys/device/name (row 0) by tapping first list row. */
    tap(app, 60, 56);
    /* Press Return to enter edit mode -> triggers on-screen keyboard focus. */
    press_key(app, TIKU_KEY_RETURN, 0);
    assert(text_focus_state == 1 && text_focus_events >= 1);
    /* Replace value with "board1" and commit with Return. */
    press_key(app, 'b', 'b');
    press_key(app, 'o', 'o');
    press_key(app, 'a', 'a');
    press_key(app, 'r', 'r');
    press_key(app, 'd', 'd');
    press_key(app, '1', '1');
    press_key(app, TIKU_KEY_RETURN, 0);
    assert(text_focus_state == 0);
    assert(strcmp(dev_name, "board1\n") == 0);

    /* Select /sys/radio/txpower (row 2) and tap +1 twice (9 -> 10, clamped at 10). */
    tap(app, 60, 56 + 2 * 26);
    int avail_w = win_w - 16 - 12;
    int vsplit_x = 8 + avail_w * 390 / 1000;
    int detail_x = vsplit_x + 12;
    int body_bottom = win_h - 22 - 8;
    tap(app, detail_x + 130, body_bottom - 48);
    assert(txpower_val == 10);
    tap(app, detail_x + 130, body_bottom - 48);
    assert(txpower_val == 10);
    /* Tap -1 (10 -> 9). */
    tap(app, detail_x + 30, body_bottom - 48);
    assert(txpower_val == 9);

    /* Select /dev/led0 (row 3) and toggle 1 (On) then 0 (Off). */
    tap(app, 60, 56 + 3 * 26);
    tap(app, detail_x + 130, body_bottom - 48);
    assert(strcmp(led0_val, "1\n") == 0);
    tap(app, detail_x + 30, body_bottom - 48);
    assert(strcmp(led0_val, "0\n") == 0);

    /* Drag vertical splitter right by 90px and verify inspector controls shift. */
    drag(app, vsplit_x + 6, 200, vsplit_x + 96, 200);
    /* Old quick_right X now lands on quick_left (0), while shifted X sets 1. */
    tap(app, detail_x + 90 + 130, body_bottom - 48);
    assert(strcmp(led0_val, "1\n") == 0);
    tap(app, detail_x + 90 + 30, body_bottom - 48);
    assert(strcmp(led0_val, "0\n") == 0);

    /* Reset layout via menu command 7 and confirm original X works again. */
    assert(surface_vfs_explorer_app.pick(app, 1, 7) == 0);
    tap(app, detail_x + 130, body_bottom - 48);
    assert(strcmp(led0_val, "1\n") == 0);
    tap(app, detail_x + 30, body_bottom - 48);
    assert(strcmp(led0_val, "0\n") == 0);

    /* Test EPERM refusal leaves led0 unchanged. */
    deny_hw = 1;
    tap(app, detail_x + 130, body_bottom - 48);
    assert(strcmp(led0_val, "0\n") == 0);
    deny_hw = 0;

    /* Select /data/note.txt (row 4) and edit dynamic store file. */
    tap(app, 60, 56 + 4 * 26);
    press_key(app, TIKU_KEY_RETURN, 0);
    assert(text_focus_state == 1);
    press_key(app, 'o', 'o');
    press_key(app, 'k', 'k');
    press_key(app, TIKU_KEY_RETURN, 0);
    assert(strcmp(data_note, "ok") == 0);

    /* Switch back to All, expand all, select /dev/random and tap Read Now. */
    assert(surface_vfs_explorer_app.pick(app, 1, 3) == 0);
    assert(surface_vfs_explorer_app.pick(app, 1, 4) == 0);
    /* Tap /dev/random (row 10: sys, uptime, device, name, wifi, pass, radio, txpower, dev, led0, random). */
    tap(app, 60, 56 + 10 * 26);
    assert(random_reads == 0);
    /* Compute default horizontal splitter Y for a read-only node. */
    int split_y0 = 46 + 26;
    int split_h = body_bottom - split_y0;
    int both_h = split_h - 12 - 26;
    int meta_h = both_h * 520 / 1000;
    int hsplit_y = split_y0 + meta_h;
    int read_y = hsplit_y + 12 + 12;
    tap(app, win_w - 8 - 40, read_y);
    assert(random_reads == 1);
    assert(secret_reads == 0);

    /* Drag horizontal splitter down by 60px -> Read Now shifts down by 60px. */
    drag(app, detail_x + 100, hsplit_y + 6, detail_x + 100, hsplit_y + 66);
    /* Tapping old Read Now Y hits Descriptor card, NOT Read Now. */
    tap(app, win_w - 8 - 40, read_y);
    assert(random_reads == 1);
    /* Tapping moved Read Now Y triggers a fresh sample. */
    tap(app, win_w - 8 - 40, read_y + 60);
    assert(random_reads == 2);

    /* Touch-drag inside Descriptor card and Value box without error. */
    drag(app, detail_x + 40, split_y0 + 30, detail_x + 40, split_y0 + 10);
    drag(app, detail_x + 40, body_bottom - 20, detail_x + 40, body_bottom - 45);

    /* Resize down to compact height (simulating touch keyboard fit) and repaint. */
    tiku_event_t rsz = { .type = TIKU_EVENT_RESIZE, .width = 640, .height = 280 };
    tiku_surface_free(surf);
    surf = tiku_surface_new(640, 280, TIKU_C_PANEL);
    assert(surf != NULL);
    assert(surface_vfs_explorer_app.event(app, &rsz) == 0);

    /* Close via menu returns 1. */
    assert(surface_vfs_explorer_app.pick(app, 1, 6) == 1);
    surface_vfs_explorer_app.stop(app);
    tiku_surface_free(surf);
    puts("PASS VFS Explorer: manifest tree, dynamic /data, splitters, read policy, quick controls, keyboard focus and writes");
    return 0;
}
