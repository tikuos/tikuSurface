/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_video.c - TikuVideo window tests
 *
 * Opens the window over two folders of made-up videos and uses it by
 * pointer and keys, with a job runner the test steps.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#define CARD_ROOT "card"        /* in the test's folder, where it works */
#include "../desktop/video.c"
#include "video_fixture.h"
#include <unistd.h>

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

static tiku_work_job_t queue[16];
static int queued, dirty;
static int64_t now = 1000000;
static unsigned view_damages, bar_damages;
static char home[] = "/tmp/test-video-XXXXXX";
static char said[128];          /* the last block of text drawn */
static uint32_t pixels[1024 * 600];
static tiku_surface_t surface = {.w = 1024, .h = 600, .scale = 1, .px = pixels,
                                 .clip = {0, 0, 1024, 600}};

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

int tiku_work_post(const tiku_work_job_t *j)
{
    assert(queued < 16);
    queue[queued++] = *j;
    return 0;
}
int tiku_work_post_slow(const tiku_work_job_t *j) { return tiku_work_post(j); }

void tiku_text_line_draw(tiku_surface_t *s, tiku_rect_t r, int face, const char *text,
                         tiku_rgb_t ink)
{ (void)s; (void)r; (void)face; (void)text; (void)ink; }
void tiku_text_block_draw(tiku_surface_t *s, tiku_rect_t r, int face, const char *text,
                          tiku_rgb_t ink, int gap)
{ (void)s; (void)r; (void)face; (void)ink; (void)gap; snprintf(said, sizeof said, "%s", text); }

/* The pixel engine: it draws only the first pixel, or refuses. */
static int engine_on;
static struct { unsigned calls; int x, y; uint32_t w, h, pitch, size; } engine;

int surface_desktop_picture(tiku_surface_t *to, int x, int y, const uint16_t *px, uint32_t w,
                            uint32_t h, uint32_t pitch, uint32_t sixteenths)
{
    int right = x + (int)(w * sixteenths / 16u), foot = y + (int)(h * sixteenths / 16u);

    assert(x >= to->clip.x && y >= to->clip.y && right <= to->clip.x + to->clip.w &&
           foot <= to->clip.y + to->clip.h);
    engine.calls++;
    if (!engine_on) return 0;
    engine.x = x;
    engine.y = y;
    engine.w = w;
    engine.h = h;
    engine.pitch = pitch;
    engine.size = sixteenths;
    to->px[y * to->w + x] = px[0];
    return 1;
}

static unsigned card_changes;
unsigned surface_desktop_card_foreign(void) { return card_changes; }

static void turn(int ms)
{
    int n = queued;

    now += ms * 1000;
    while (n--) {               /* as the pool: in order, one at a time */
        tiku_work_job_t j = queue[0];

        memmove(queue, queue + 1, sizeof queue[0] * (size_t)--queued);
        j.run(j.ctx);
        if (j.done) j.done(j.ctx);
        if (j.free) j.free(j.ctx);
    }
    surface_video_app_tick(now);
}

static void turns(int n) { while (n--) turn(1); }

static void damage(tiku_window_t *w, tiku_rect_t r)
{
    assert(w == vid.window);
    if (r.y == vid.view.y && r.h == vid.view.h) view_damages++;
    else bar_damages++;
}

static void pointer(tiku_event_type_t type, int x, int y)
{
    tiku_event_t ev = {.type = type, .time_us = now, .x = x, .y = y, .button = 1};

    (void)event(vid.window, &ev, NULL);
}

static void tap(tiku_rect_t r)
{
    pointer(TIKU_EVENT_POINTER_DOWN, r.x + r.w / 2, r.y + r.h / 2);
    pointer(TIKU_EVENT_POINTER_UP, r.x + r.w / 2, r.y + r.h / 2);
}

static void press(int button)
{
    for (int i = 0; i < vid.dialog.count; i++)
        if (vid.dialog.control[i].id == button) {
            tap(vid.dialog.control[i].rect);
            return;
        }
    assert(0);
}

static void key(unsigned k)
{
    tiku_event_t ev = {.type = TIKU_EVENT_KEY_DOWN, .time_us = now, .key = k};

    (void)event(vid.window, &ev, NULL);
}

static surface_video_status_t playing(void)
{
    surface_video_status_t st;

    assert(vid.player);
    surface_video_player_status(vid.player, &st);
    return st;
}

static void video(const char *name, unsigned frames, unsigned w, unsigned h, int codec)
{
    char path[TIKU_PATH_MAX];

    in_folder(path, sizeof path, AT_HOME, name);
    fix_video(path, frames, 25, 40, w, h, codec);
}

/** @brief What the window looks like: the colour at a point. */
static tiku_rgb_t at(tiku_workspace_t *ws, int x, int y)
{
    tiku_workspace_draw(ws);
    return pixels[y * 1024 + x];
}

static int places(const char *want)
{
    char path[TIKU_PATH_MAX], text[256] = {0};
    FILE *f;

    in_folder(path, sizeof path, AT_HOME, ".places");
    if ((f = fopen(path, "r")) == NULL) return want == NULL;
    (void)!fread(text, 1, sizeof text - 1, f);
    fclose(f);
    return want != NULL && !strcmp(text, want);
}

/*---------------------------------------------------------------------------*/
/* THE TESTS                                                                 */
/*---------------------------------------------------------------------------*/

static void test_library(tiku_workspace_t *ws)
{
    tiku_rect_t r;

    assert(vid.files == 0 && vid.listing);
    (void)at(ws, 1, 1);
    assert(!strcmp(said, "Reading the videos..."));
    turns(40);
    assert(!vid.listing && vid.files == 4 && !vid.reader && fix_open == 0);
    assert(!strcmp(vid.file[0].name, "a long one.mp4") && !strcmp(vid.file[1].name, "Broken.MOV") &&
           !strcmp(vid.file[2].name, "clip.avi") && !strcmp(vid.file[3].name, "odd.m4v"));
    assert(vid.file[0].state == SURFACE_VIDEO_READY && vid.file[0].width == 312 &&
           vid.file[0].height == 180 && vid.file[0].duration == 40000);
    /* A picture smaller than the card's place is copied row by row. */
    assert(vid.file[2].thumb && vid.file[2].thumb_w == 60 && vid.file[2].thumb_h == 44);
    for (int i = 0; i < 60 * 44; i++) assert(vid.file[2].thumb[i] == vid.file[2].thumb[0]);
    /* The key picture a tenth of the way in: frame 100. */
    assert(vid.file[0].thumb && vid.file[0].thumb_w == 156 && vid.file[0].thumb[5] == 100);
    assert(vid.file[1].state == SURFACE_VIDEO_FAILED && !vid.file[1].thumb && vid.file[1].why[0]);
    assert(vid.file[3].state == SURFACE_VIDEO_FAILED);
    (void)at(ws, 1, 1);         /* the last card drawn says why */
    assert(!strcmp(said, vid.file[3].why));
    r = tiku_window_content(vid.window);
    assert(at(ws, card(r, 0).x + 8 + 80, card(r, 0).y + 8 + 45) == 0xFF000C21u);
    assert(at(ws, card(r, 1).x + 8 + 80, card(r, 1).y + 8 + 45) == 0xFF000000u);
    /* A press that leaves its card opens nothing. */
    pointer(TIKU_EVENT_POINTER_DOWN, card(r, 0).x + 20, card(r, 0).y + 20);
    pointer(TIKU_EVENT_POINTER_UP, card(r, 2).x + 20, card(r, 2).y + 20);
    assert(!vid.player && vid.pressed == -1);
}

/** @brief The entry of @p name in @p folder, which must be listed. */
static int entry_of(int folder, const char *name)
{
    for (int i = 0; i < vid.files; i++)
        if (vid.file[i].folder == folder && !strcmp(vid.file[i].name, name)) return i;
    assert(!"listed");
    return -1;
}

/** @brief A card put in while the library shows: its videos join the list,
 *  one of them with the name of a file in ~/Videos, and leave with it. */
static void test_card(tiku_workspace_t *ws)
{
    char want[64];
    int i, own;

    assert(mkdir("card", 0755) == 0 && mkdir("card/Videos", 0755) == 0);
    fix_video("card/Videos/clip.avi", 500, 25, 40, 32, 16, SURFACE_VIDEO_JPEG);
    fix_video("card/Videos/on the card.mp4", 50, 25, 40, 64, 48, SURFACE_VIDEO_H264);
    turns(5);
    assert(vid.files == 4);     /* nothing said that the card changed */
    card_changes++;
    turns(20);
    assert(vid.files == 6 && !vid.reader && !vid.listing && fix_open == 0);
    i = entry_of(AT_CARD, "clip.avi");
    own = entry_of(AT_HOME, "clip.avi");
    assert(vid.file[i].width == 32 && vid.file[own].width == 60 && vid.file[own].thumb);
    /* The place in a card's file is kept in ~/Videos under the card's name. */
    (void)at(ws, 1, 1);
    tap(card(tiku_window_content(vid.window), i));
    turns(4);
    assert(vid.playing_entry == i && playing().state == SURFACE_VIDEO_READY && playing().duration == 20000);
    surface_video_player_seek(vid.player, 10000, 1);
    turns(4);
    key(' ');
    turns(2);
    snprintf(want, sizeof want, "%lu card/clip.avi\n", (unsigned long)playing().position);
    press(VID_BACK);
    turns(12);
    assert(places(want) && vid.file[entry_of(AT_CARD, "clip.avi")].resume / 1000u == 10u &&
           vid.file[entry_of(AT_HOME, "clip.avi")].resume == 0);
    /* One of the two files goes: the other keeps its own picture. */
    assert(rename("Videos/clip.avi", "clip.avi") == 0);
    card_changes++;
    turns(3);
    assert(vid.files == 5 && vid.file[entry_of(AT_CARD, "clip.avi")].width == 32);
    assert(rename("clip.avi", "Videos/clip.avi") == 0);
    /* Taken out while the library reads a file of it. */
    vid.file[entry_of(AT_CARD, "on the card.mp4")].state = SURFACE_VIDEO_OPENING;
    turn(1);
    assert(vid.reader);
    assert(rename("card", "drawer") == 0);
    card_changes++;
    turns(20);
    assert(vid.files == 4 && !vid.reader && fix_open == 0 && places(want));
    assert(vid.file[entry_of(AT_HOME, "clip.avi")].width == 60);
    /* A minimized window waits with the new list. */
    vid.window->minimized = 1;
    assert(rename("drawer", "card") == 0);
    card_changes++;
    turns(5);
    assert(vid.files == 4 && !vid.listing);
    vid.window->minimized = 0;
    turns(20);
    assert(vid.files == 6 && vid.file[entry_of(AT_CARD, "clip.avi")].resume / 1000u == 10u);
    assert(rename("card", "drawer") == 0);
    card_changes++;
    turns(12);
    assert(vid.files == 4 && unlink("drawer/Videos/clip.avi") == 0 &&
           unlink("drawer/Videos/on the card.mp4") == 0 && rmdir("drawer/Videos") == 0 && rmdir("drawer") == 0);
}

static void test_playing(tiku_workspace_t *ws)
{
    tiku_rect_t before, r = tiku_window_content(vid.window);
    unsigned views, bars;

    tap(card(r, 0));
    assert(vid.player && vid.playing_entry == 0);
    assert(at(ws, r.x + 4, r.y + 4) == 0xFF000000u);
    turns(4);
    assert(playing().state == SURFACE_VIDEO_READY && playing().playing);
    views = view_damages;
    bars = bar_damages;
    for (int i = 0; i < 50; i++) turn(40);
    assert(playing().position >= 1900 && playing().position <= 2100);
    assert(view_damages - views >= 45 && bar_damages - bars == 2);
    assert(at(ws, vid.view.x + vid.view.w / 2, vid.view.y + vid.view.h / 2) ==
           wide(playing().position / 40u));
    for (int x = vid.view.x + vid.view.w / 2 - 300; x < vid.view.x + vid.view.w / 2 + 300; x++)
        assert(pixels[(vid.view.y + vid.view.h / 2) * 1024 + x] == wide(playing().position / 40u));
    press(VID_PLAY);
    turn(40);
    assert(!playing().playing);
    key(' ');
    assert(playing().playing);
    key(TIKU_KEY_RIGHT);
    turns(4);
    assert(playing().position >= 11900 && playing().position <= 12200);
    key(TIKU_KEY_LEFT);
    turns(4);
    assert(playing().position >= 1900 && playing().position <= 2300);
    /* The pixel engine takes a whole picture, in sixteenths of its size,
     * in the middle of the view; one behind a clip is drawn here. */
    engine_on = 1;
    tiku_workspace_draw(ws);
    assert(engine.w == 312 && engine.h == 180 && engine.pitch == 320);
    assert(312u * engine.size / 16u <= (uint32_t)vid.view.w &&
           180u * engine.size / 16u <= (uint32_t)vid.view.h &&
           (312u * (engine.size + 1u) / 16u > (uint32_t)vid.view.w ||
            180u * (engine.size + 1u) / 16u > (uint32_t)vid.view.h));
    assert(engine.x - vid.view.x == (vid.view.w - (int)(312u * engine.size / 16u)) / 2 &&
           engine.y - vid.view.y == (vid.view.h - (int)(180u * engine.size / 16u)) / 2);
    views = engine.calls;
    surface.clip = (tiku_rect_t){engine.x + 1, engine.y, 40, 40};
    pixels[(engine.y + 8) * 1024 + engine.x + 8] = 0;
    draw_player(&surface);
    surface.clip = (tiku_rect_t){0, 0, 1024, 600};
    assert(engine.calls == views && pixels[(engine.y + 8) * 1024 + engine.x + 8] != 0);
    engine_on = 0;
    press(VID_LOOP);
    assert(vid.looping);
    press(VID_LOOP);
    assert(!vid.looping);
    /* A tap on the picture: the largest window, and back. */
    before = tiku_window_content(vid.window);
    tap(vid.view);
    r = tiku_window_content(vid.window);
    assert(vid.window->frame.x == 0 && vid.window->frame.y == 0 && r.w > 1000 && r.h > 520);
    assert(vid.window->frame.h == 600 - STRIP_H && !strcmp(label(VID_FULL), "Window"));
    turns(6);
    tap(vid.view);
    r = tiku_window_content(vid.window);
    assert(!memcmp(&r, &before, sizeof r) && !strcmp(label(VID_FULL), "Full size"));
    turns(6);
}

static void test_track(tiku_workspace_t *ws)
{
    int y = vid.track.y + vid.track.h / 2, x = vid.track.x + vid.track.w / 2;

    (void)ws;
    assert(playing().playing);
    pointer(TIKU_EVENT_POINTER_DOWN, vid.track.x + vid.track.w / 4, y);
    turns(4);
    assert(!playing().playing && vid.slider.tracking);
    assert(playing().position % 1000u == 0);            /* a key picture */
    pointer(TIKU_EVENT_POINTER_MOVE, x, y);
    turns(4);
    assert(playing().position >= 18000 && playing().position <= 21000);
    x += 3;
    pointer(TIKU_EVENT_POINTER_UP, x, y);
    x = vid.slider.value;       /* the exact picture there, then on */
    assert(x % 1000 > 100 && x % 1000 < 900);
    turns(4);
    assert(!vid.slider.tracking && playing().playing);
    assert((int)playing().position >= x - 40 && (int)playing().position <= x + 10);
}

static void test_places(tiku_workspace_t *ws)
{
    char want[64];
    tiku_rect_t r;

    key(' ');
    turns(3);
    snprintf(want, sizeof want, "%lu a long one.mp4\n", (unsigned long)playing().position);
    press(VID_BACK);
    assert(!vid.player);
    turns(12);
    assert(places(want) && fix_open == 0);
    assert(vid.file[0].resume && vid.file[0].thumb);    /* kept over a new list */
    r = tiku_window_content(vid.window);
    (void)at(ws, 1, 1);
    tap(card(r, 0));                                    /* on from there */
    turns(4);
    assert(playing().position / 1000u == vid.file[0].resume / 1000u);
    surface_video_player_seek(vid.player, 39000, 1);    /* near the end */
    turns(4);
    press(VID_BACK);
    turns(12);
    assert(places("") && !vid.file[0].resume);
}

static void test_refused(tiku_workspace_t *ws)
{
    tiku_rect_t r = tiku_window_content(vid.window);

    tap(card(r, 1));
    turns(3);
    assert(playing().state == SURFACE_VIDEO_FAILED && !playing().playing);
    (void)at(ws, 1, 1);
    assert(!strcmp(said, "This is no video."));
    press(VID_PLAY);            /* not enabled */
    key(' ');
    assert(!playing().playing);
    press(VID_BACK);
    turns(12);
    assert(places(""));
}

/** @brief A video that fails part of the way says why, over its picture. */
static void test_failing(tiku_workspace_t *ws)
{
    tap(card(tiku_window_content(vid.window), 0));
    turns(4);
    fix_bad_from = 60;
    for (int i = 0; i < 80 && playing().state != SURFACE_VIDEO_FAILED; i++) turn(40);
    fix_bad_from = ~0u;
    said[0] = 0;
    (void)at(ws, 1, 1);
    assert(playing().state == SURFACE_VIDEO_FAILED && strstr(said, "decoded"));
    press(VID_BACK);
    turns(12);
}

/** @brief The window closed and opened again: the place comes from its
 *  file, and closing while the library is read leaves nothing behind. */
static void test_again(tiku_workspace_t *ws)
{
    int foot;

    tap(card(tiku_window_content(vid.window), 0));
    turns(4);
    surface_video_player_seek(vid.player, 20000, 1);
    turns(4);
    tiku_workspace_close(ws, vid.window);
    assert(!vid.window && !vid.player);
    turns(3);
    assert(surface_video_app_open(ws, (tiku_rect_t){20, 20, 700, 480}, &dirty, damage, NULL));
    assert(vid.files == 0);
    turns(3);
    assert(vid.files == 4 && vid.file[0].resume / 100u == 200u && vid.reader);
    tiku_workspace_close(ws, vid.window);
    turns(3);
    assert(!vid.reader && fix_open == 0 && fix_taken == 0 && queued == 0);
    /* Opened as large as the screen, it leaves the shell's strip free. */
    assert(surface_video_app_open(ws, (tiku_rect_t){0, 0, 1024, 600}, &dirty, damage, NULL));
    foot = vid.window->frame.y + vid.window->frame.h;
    assert(foot > 500 && foot <= 600 - STRIP_H);
    tiku_workspace_close(ws, vid.window);
    turns(3);
    /* A file that arrives while the library was not read yet: each entry
     * still gets its own file's picture. */
    assert(surface_video_app_open(ws, (tiku_rect_t){20, 20, 700, 480}, &dirty, damage, NULL));
    turn(1);
    assert(vid.files == 4 && vid.file[0].state == SURFACE_VIDEO_OPENING);
    tap(card(tiku_window_content(vid.window), 2));
    turns(3);
    video("0 new.mp4", 25, 32, 16, SURFACE_VIDEO_H264);
    press(VID_BACK);
    surface_video_app_tick(now);        /* the list is still being read */
    turns(50);
    assert(vid.files == 5 && vid.file[0].duration == 1000 && vid.file[1].duration == 40000 &&
           vid.file[3].duration == 2000 && vid.file[2].state == SURFACE_VIDEO_FAILED);
}

/** @brief A picture drawn through a clip inside it: as it is, three times as
 *  large. */
static void test_put(void)
{
    uint16_t px[14 * 8];        /* rows 14 apart */

    for (unsigned i = 0; i < 14 * 8; i++) px[i] = (uint16_t)(i * 653u);
    for (int k = 1; k <= 3; k += 2) {
        memset(pixels, 0, sizeof pixels);
        surface.clip = (tiku_rect_t){103, 52, 5 * k, 3 * k};
        put(&surface, (tiku_rect_t){100, 50, 12 * k, 8 * k}, px, 12, 8, 14);
        for (int y = 48; y < 80; y++)
            for (int x = 98; x < 140; x++) {
                int in = x >= 103 && x < 103 + 5 * k && y >= 52 && y < 52 + 3 * k;

                assert(pixels[y * 1024 + x] ==
                       (in ? wide(px[(y - 50) / k * 14 + (x - 100) / k]) : 0u));
            }
    }
    /* On a surface with two pixels to a point, longer than one piece. */
    memset(pixels, 0, sizeof pixels);
    surface.scale = 2;
    surface.w = 512;
    surface.h = 300;
    surface.clip = (tiku_rect_t){0, 0, 512, 300};
    put(&surface, (tiku_rect_t){10, 10, 240, 8}, px, 12, 8, 14);
    for (int x = 0; x < 480; x++)
        assert(pixels[24 * 1024 + 20 + x] == (wide(px[2 * 14 + x / 40]) & 0xFFFFFFu));
    surface.scale = 1;
    surface.w = 1024;
    surface.h = 600;
    surface.clip = (tiku_rect_t){0, 0, 1024, 600};
}

int main(void)
{
    void *storage = calloc(1, tiku_workspace_size());
    tiku_workspace_t *ws = tiku_workspace_init(storage, tiku_workspace_size(), &surface, NULL);
    char path[TIKU_PATH_MAX];
    uint32_t w, h, pitch;
    FILE *f;

    assert(ws && mkdtemp(home) && !setenv("HOME", home, 1) && !chdir(home));
    in_folder(path, sizeof path, AT_HOME, "");
    assert(mkdir(path, 0755) == 0);
    video("clip.avi", 50, 60, 44, SURFACE_VIDEO_JPEG);
    video("a long one.mp4", 1000, 312, 180, SURFACE_VIDEO_H264);
    video("odd.m4v", 10, 64, 48, 9);
    video("notes.txt", 10, 900, 500, SURFACE_VIDEO_JPEG);
    video(".hidden.mp4", 10, 64, 48, SURFACE_VIDEO_JPEG);
    in_folder(path, sizeof path, AT_HOME, "Broken.MOV");
    assert((f = fopen(path, "wb")) != NULL && fputs("x", f) >= 0 && fclose(f) == 0);
    assert(surface_video_app_open(ws, (tiku_rect_t){20, 20, 700, 480}, &dirty, damage, NULL));
    test_library(ws);
    test_card(ws);
    test_playing(ws);
    test_track(ws);
    test_places(ws);
    test_refused(ws);
    test_failing(ws);
    test_again(ws);
    test_put();
    /* A file from elsewhere, then the window closes while it plays. */
    in_folder(path, sizeof path, AT_HOME, "notes.txt");
    assert(surface_video_app_open(ws, (tiku_rect_t){0}, &dirty, damage, path) == vid.window);
    turns(3);
    assert(vid.playing_entry == -1 && playing().state == SURFACE_VIDEO_READY);
    /* Larger than the window, not than the screen: kept at its own size. */
    assert(surface_video_player_picture(vid.player, &w, &h, &pitch) && w == 900 && h == 500);
    tiku_workspace_close(ws, vid.window);
    assert(!vid.window && !vid.player);
    turns(3);
    assert(fix_open == 0 && fix_taken == 0 && queued == 0 && vid.files == 0);
    /* Closed while the list is read. */
    assert(surface_video_app_open(ws, (tiku_rect_t){20, 20, 700, 480}, &dirty, damage, NULL));
    tiku_workspace_close(ws, vid.window);
    turns(3);
    assert(vid.files == 0 && !vid.listing);
    tiku_workspace_deinit(ws);
    free(storage);
    puts("TikuVideo: PASS");
    return 0;
}
