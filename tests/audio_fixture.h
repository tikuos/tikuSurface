/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * audio_fixture.h - A desktop for the tests of the sound programs
 *
 * A screen, the speaker of speaker_fixture.h, a job runner the test steps
 * and the events of a pointer.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef SURFACE_AUDIO_FIXTURE_H_
#define SURFACE_AUDIO_FIXTURE_H_

#include "speaker_fixture.h"
#include "tiku_dialog.h"
#include "tiku_text_layout_paint.h"
#include "tiku_window.h"
#include "tiku_work.h"
#include <unistd.h>

static tiku_work_job_t queue[16];
static int queued, dirty;
static unsigned keeps;          /* files given to a worker to write */
static int64_t now = 1000000;
static char said[2048];         /* the text of the last drawing, a line each */
static uint32_t pixels[1024 * 600];
static tiku_surface_t surface = {.w = 1024, .h = 600, .scale = 1, .px = pixels,
                                 .clip = {0, 0, 1024, 600}};
static tiku_workspace_t *desk;

/* A record of the store, whatever its name under /data/ts. */
#define RECORD_FD 200
static struct {
    char text[64];
    int there;
    unsigned writes;
} record;

int tiku_posix_open(const char *path, int flags)
{
    if (strncmp(path, "/data/ts/", 9)) return spk_open(path, flags);
    if (!record.there && !(flags & O_CREAT)) return spk_refuse(ENOENT);
    record.there = 1;
    return RECORD_FD;
}

ssize_t tiku_posix_read(int fd, void *buf, size_t n)
{
    if (fd != RECORD_FD) return spk_read(fd, buf, n);
    if (n > strlen(record.text)) n = strlen(record.text);
    memcpy(buf, record.text, n);
    return (ssize_t)n;
}

ssize_t tiku_posix_write(int fd, const void *buf, size_t n)
{
    if (fd != RECORD_FD) return spk_write(fd, buf, n);
    assert(n < sizeof record.text);
    memcpy(record.text, buf, n);
    record.text[n] = '\0';
    record.writes++;
    return (ssize_t)n;
}

int tiku_posix_close(int fd)
{
    if (fd != RECORD_FD) spk_close(fd);
    return 0;
}

int tiku_work_post(const tiku_work_job_t *j)
{
    assert(queued < 16);
    queue[queued++] = *j;
    if (!strcmp(j->key, "audio-keep")) keeps++;
    return 0;
}

static void jobs(void)
{
    while (queued) {
        tiku_work_job_t j = queue[0];

        memmove(queue, queue + 1, sizeof queue - sizeof *queue);
        queued--;
        j.run(j.ctx);
        if (j.done) j.done(j.ctx);
        if (j.free) j.free(j.ctx);
    }
}

static unsigned bold_lines;     /* of the last painting */

#ifndef AUDIO_FIXTURE_TEXT
static void say(const char *text)
{
    size_t n = strlen(said);

    snprintf(said + n, sizeof said - n, "%s\n", text);
}

void tiku_text_line_draw(tiku_surface_t *s, tiku_rect_t r, int face, const char *text,
                         tiku_rgb_t ink)
{ (void)s; (void)r; (void)ink; say(text); bold_lines += face == TIKU_FONT_BOLD; }
void tiku_text_block_draw(tiku_surface_t *s, tiku_rect_t r, int face, const char *text,
                          tiku_rgb_t ink, int gap)
{ (void)s; (void)r; (void)face; (void)ink; (void)gap; say(text); }
#endif

static void paint(void)
{
    said[0] = '\0';
    bold_lines = 0;
    tiku_clip_set(&surface, (tiku_rect_t){0, 0, 1024, 600});
    tiku_workspace_draw(desk);
}

/** @brief Whether the window shows @p text now. */
static int shows(const char *text) { paint(); return strstr(said, text) != NULL; }

/** @brief Send an event to @p w. */
static void point(tiku_window_t *w, int type, int x, int y)
{
    tiku_event_t ev = {.type = type, .x = x, .y = y, .button = 1, .time_us = now += 1000};

    (void)tiku_window_send(w, &ev);
}

static void tap(tiku_window_t *w, int x, int y)
{
    point(w, TIKU_EVENT_POINTER_DOWN, x, y);
    point(w, TIKU_EVENT_POINTER_UP, x, y);
}

static void type_key(tiku_window_t *w, int key)
{
    tiku_event_t ev = {.type = TIKU_EVENT_KEY_DOWN, .key = key, .time_us = now += 1000};

    (void)tiku_window_send(w, &ev);
}

/** @brief The middle of control @p id of @p d, which is enabled. */
static tiku_rect_t control(const tiku_dialog_t *d, int id)
{
    for (int i = 0; i < d->count; i++)
        if (d->control[i].id == id) {
            assert(d->control[i].enabled);
            return d->control[i].rect;
        }
    assert(0);
    return (tiku_rect_t){0, 0, 0, 0};
}

static void press(tiku_window_t *w, const tiku_dialog_t *d, int id)
{
    tiku_rect_t r;

    paint();
    r = control(d, id);
    tap(w, r.x + r.w / 2, r.y + r.h / 2);
}

static char home[] = "/tmp/test-audio-XXXXXX";

/** @brief A screen, and a home folder of its own where the test works. */
static void begin(void)
{
    void *storage = calloc(1, tiku_workspace_size());

    desk = tiku_workspace_init(storage, tiku_workspace_size(), &surface, NULL);
    assert(desk && mkdtemp(home) && !setenv("HOME", home, 1) && !chdir(home));
}

static void finish(void)
{
    jobs();
    tiku_workspace_deinit(desk);
    free(desk);
    assert(spk.fds == 0 && !spk.running && spk.volume == 70);
}

static inline void file_text(const char *path, char *out, size_t max)
{
    FILE *f = fopen(path, "r");
    size_t n = f ? fread(out, 1, max - 1, f) : 0;

    if (f) fclose(f);
    out[n] = '\0';
}

#endif
