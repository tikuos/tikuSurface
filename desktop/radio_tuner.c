/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * radio_tuner.c - The radio's stations and what it plays
 *
 * Holds the stations that come with the program, by country, and those the
 * user adds, which are kept in ~/Music/Stations.txt, and plays one of them.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "radio_tuner.h"
#include "audio_controls.h"
#include "browser_http.h"
#include "radio_stations.h"
#include "tiku_work.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

#define MAX_OWN 40              /* stations the user adds */
#define KEPT_NAME ".radio"
#define KEPT_HIDE "hide"        /* before the names of the groups that are off */
#define KEPT_TEXT (SURFACE_TUNER_URL_MAX + 80u)
#define LIST_NAME "Stations.txt"
#define LIST_TEXT (MAX_OWN * (SURFACE_BROWSER_URL_MAX + 50u))
#define KEEP_US 1000000         /* the settings rest this long before they are written */

/*---------------------------------------------------------------------------*/
/* PRIVATE TYPES                                                             */
/*---------------------------------------------------------------------------*/

typedef struct {
    char name[SURFACE_TUNER_NAME_MAX];
    char url[SURFACE_TUNER_URL_MAX];
} own_t;

/** @brief The user's stations and the settings, read on a worker. */
typedef struct {
    char stations[LIST_TEXT];
    char kept[KEPT_TEXT];
} listing_t;

/** @brief The radio's state; only the desktop's loop touches it. */
typedef struct {
    surface_tuner_t shown;      /* first: what its users get */
    own_t own[MAX_OWN];
    char *others;               /* the lines of the file that are no stations */
    int owns, listing;
    unsigned hidden, switched;  /* groups that are off, and that the user switched; a bit for each */
    int whole;                  /* all of the file was read: it may be written */
    surface_audio_player_t *player;
    uint32_t stream;            /* its number, for what it says of itself */
    int by;                     /* who had it play, or 0 */
    int waiting;                /* who has it play once the settings are read */
    int loud;                   /* the user set the volume */
    char why[96];               /* why it did not begin */
    int unkept;                 /* the settings changed and are to be written */
    int64_t rest;               /* when they are, or 0 until the next turn */
} tuner_t;

/*---------------------------------------------------------------------------*/
/* STATIC DATA                                                               */
/*---------------------------------------------------------------------------*/

/** @brief The groups after the user's own, in their order. */
static const struct {
    const char *name;
    const surface_tuner_station_t *station;
    int count;
} given[] = {
#define GROUP(name, list) {name, list, (int)(sizeof list / sizeof *list)}
    GROUP("Singapore", in_singapore), GROUP("Sweden", in_sweden), GROUP("India", in_india), GROUP("World", elsewhere)
#undef GROUP
};

_Static_assert(sizeof given / sizeof *given == SURFACE_TUNER_GROUPS - 1, "each group has its stations");

static tuner_t *tuner;                  /* from the first use on */

static void changed(void) { tuner->shown.changes++; }

static void set_volume(long percent)
{
    tuner->shown.volume = percent < 0 ? 0 : percent > 100 ? 100 : (int)percent;
    if (tuner->player) surface_audio_player_volume(tuner->player, (unsigned)tuner->shown.volume);
    changed();
}

/*---------------------------------------------------------------------------*/
/* THE SETTINGS                                                              */
/*---------------------------------------------------------------------------*/

/** @brief Have the settings written after they rested. */
static void keep_soon(void)
{
    tuner->unkept = 1;
    tuner->rest = 0;
}

/** @brief Write them when they have; not before the kept ones were read. */
static void keep_due(int64_t now)
{
    char text[KEPT_TEXT];
    int n;

    if (!tuner->unkept || !tuner->shown.ready) return;
    if (!tuner->rest) tuner->rest = now + KEEP_US;
    if (now < tuner->rest) return;
    tuner->unkept = 0;
    n = snprintf(text, sizeof text, "%d %s\n", tuner->shown.volume, tuner->shown.url);
    if (tuner->hidden) n += snprintf(text + n, sizeof text - (size_t)n, KEPT_HIDE);
    for (int g = 1; g < SURFACE_TUNER_GROUPS; g++)
        if (tuner->hidden & 1u << g) n += snprintf(text + n, sizeof text - (size_t)n, " %s", given[g - 1].name);
    surface_audio_keep(KEPT_NAME, text);
}

/*---------------------------------------------------------------------------*/
/* THE STATIONS                                                              */
/*---------------------------------------------------------------------------*/

surface_tuner_group_t surface_tuner_group(int g)
{
    surface_tuner_group_t group = {"Yours", 0, tuner->owns, tuner->owns > 0};

    for (int k = 1; k <= g; k++) {
        group.first += group.count;
        group.count = given[k - 1].count;
        group.name = given[k - 1].name;
        group.shown = !(tuner->hidden & 1u << k);
    }
    return group;
}

int surface_tuner_count(void)
{
    surface_tuner_group_t last = surface_tuner_group(SURFACE_TUNER_GROUPS - 1);

    return last.first + last.count;
}

int surface_tuner_own(void) { return tuner->owns; }

int surface_tuner_group_of(int i)
{
    for (int g = 0; i >= 0 && g < SURFACE_TUNER_GROUPS; g++) {
        surface_tuner_group_t group = surface_tuner_group(g);

        if (i < group.first + group.count) return g;
    }
    return -1;
}

surface_tuner_station_t surface_tuner_station(int i)
{
    int g = surface_tuner_group_of(i);

    if (g > 0) return given[g - 1].station[i - surface_tuner_group(g).first];
    return (surface_tuner_station_t){tuner->own[i].name, "Added by you", tuner->own[i].url};
}

int surface_tuner_find(const char *url)
{
    for (int i = 0; i < surface_tuner_count(); i++)
        if (!strcmp(surface_tuner_station(i).url, url)) return i;
    return -1;
}

int surface_tuner_listed(int n)
{
    for (int g = 0; g < SURFACE_TUNER_GROUPS; g++)
        if (surface_tuner_group(g).shown && n-- == 0) return g;
    return -1;
}

int surface_tuner_at(void)
{
    int g = surface_tuner_group_of(surface_tuner_find(tuner->shown.url));

    return g >= 0 && surface_tuner_group(g).shown ? g : surface_tuner_listed(0);
}

void surface_tuner_show(int g, int on)
{
    unsigned bit = 1u << g;

    if (g < 1 || g >= SURFACE_TUNER_GROUPS) return;
    if (tuner->shown.ready && !(tuner->hidden & bit) == !!on) return;
    tuner->switched |= bit;
    tuner->hidden = on ? tuner->hidden & ~bit : tuner->hidden | bit;
    keep_soon();
    changed();
}

/** @brief The station a radio that is set to none begins with. */
static int first_station(void)
{
    int g = surface_tuner_at();

    return g < 0 ? 0 : surface_tuner_group(g).first;
}

/** @brief Set the radio to the station @p i, without playing it. */
static void set_to(int i)
{
    surface_tuner_station_t s = surface_tuner_station(i);
    surface_tuner_t *t = &tuner->shown;

    snprintf(t->name, sizeof t->name, "%s", s.name);
    snprintf(t->note, sizeof t->note, "%s", s.note);
    snprintf(t->url, sizeof t->url, "%s", s.url);
    changed();
}

int surface_tuner_edits(void) { return tuner->whole; }
int surface_tuner_room(void) { return tuner->whole && tuner->owns < MAX_OWN; }

static int take(const char *name, const char *url)
{
    surface_browser_url_t parsed;
    own_t *to = &tuner->own[tuner->owns];

    if (tuner->owns >= MAX_OWN || !surface_browser_url_parse(url, &parsed) ||
        parsed.scheme != SURFACE_BROWSER_SCHEME_HTTP) return 0;
    snprintf(to->url, sizeof to->url, "%s", url);
    surface_audio_text(to->name, sizeof to->name, name[0] ? name : parsed.host,
                       strlen(name[0] ? name : parsed.host));
    tuner->owns++;
    return 1;
}

/** @brief Take the file's lines: an address, a space and a name. Other
 *         lines are put aside, for when the file is written again. */
static void take_list(char *text)
{
    size_t length = strlen(text), n = 0;
    char *line = text, *end;

    tuner->others = malloc(length + 2u);
    tuner->whole = tuner->others && length < LIST_TEXT - 1u;
    if (tuner->others) tuner->others[0] = '\0';
    while (line && *line) {
        char url[SURFACE_TUNER_URL_MAX];
        size_t run;

        if ((end = strchr(line, '\n')) != NULL) *end++ = '\0';
        line[strcspn(line, "\r")] = '\0';
        run = strcspn(line, " \t");
        snprintf(url, sizeof url, "%.*s", (int)run, line);
        if ((run >= sizeof url || !take(line + run + strspn(line + run, " \t"), url)) && tuner->others)
            n += (size_t)sprintf(tuner->others + n, "%s\n", line);
        line = end;
    }
}

static void keep_list(void)
{
    size_t max = LIST_TEXT + strlen(tuner->others), n = 0;
    char *text = malloc(max);

    if (!text) return;
    text[0] = '\0';
    for (int i = 0; i < tuner->owns; i++)
        n += (size_t)snprintf(text + n, max - n, "%s %s\n", tuner->own[i].url, tuner->own[i].name);
    snprintf(text + n, max - n, "%s", tuner->others);
    surface_audio_keep(LIST_NAME, text);
    free(text);
}

int surface_tuner_add(const char *name, const char *url)
{
    if (!tuner->whole || !take(name, url)) return 0;
    keep_list();
    changed();
    return 1;
}

void surface_tuner_remove(int i)
{
    if (!tuner->whole || i < 0 || i >= tuner->owns) return;
    memmove(&tuner->own[i], &tuner->own[i + 1], (size_t)(tuner->owns - i - 1) * sizeof tuner->own[0]);
    tuner->owns--;
    keep_list();
    changed();
}

/*---------------------------------------------------------------------------*/
/* READING WHAT WAS KEPT                                                     */
/*---------------------------------------------------------------------------*/

static void list_run(void *ctx)
{
    listing_t *job = ctx;

    (void)surface_audio_kept(LIST_NAME, job->stations, sizeof job->stations);
    (void)surface_audio_kept(KEPT_NAME, job->kept, sizeof job->kept);
}

/** @brief Switch off the groups @p names, apart from those the user switched
 *         meanwhile. */
static void take_hidden(char *names)
{
    for (char *name = strtok(names, " \n"); name; name = strtok(NULL, " \n"))
        for (int g = 1; g < SURFACE_TUNER_GROUPS; g++)
            if (!strcmp(name, given[g - 1].name) && !(tuner->switched & 1u << g)) tuner->hidden |= 1u << g;
}

/** @brief What was chosen meanwhile stands before what was kept. */
static void list_done(void *ctx)
{
    listing_t *job = ctx;
    char *url, *hide = strstr(job->kept, "\n" KEPT_HIDE " ");
    long volume;
    int i = -1;

    tuner->shown.ready = 1;
    take_list(job->stations);
    if (hide) take_hidden(hide + sizeof "\n" KEPT_HIDE);
    volume = strtol(job->kept, &url, 10);
    if (url != job->kept) {
        if (!tuner->loud) set_volume(volume);
        url += strspn(url, " ");
        url[strcspn(url, "\n")] = '\0';
        i = surface_tuner_find(url);
    }
    if (!tuner->shown.url[0]) set_to(i >= 0 ? i : first_station());
    changed();
    if (tuner->waiting) surface_tuner_start(tuner->waiting);
}

static void list_free(void *ctx)
{
    free(ctx);
    tuner->listing = 0;
}

static void read_list(void)
{
    listing_t *job;
    tiku_work_job_t work = {list_run, list_done, list_free, NULL, "radio"};

    if (tuner->listing || tuner->shown.ready || (job = calloc(1, sizeof *job)) == NULL) return;
    work.ctx = job;
    if (tiku_work_post(&work) != 0) {
        free(job);
        return;
    }
    tuner->listing = 1;
}

const surface_tuner_t *surface_tuner_there(void) { return tuner ? &tuner->shown : NULL; }

const surface_tuner_t *surface_tuner_use(void)
{
    if (!tuner) {
        if ((tuner = calloc(1, sizeof *tuner)) == NULL) return NULL;
        tuner->shown.volume = SURFACE_AUDIO_VOLUME;
    }
    read_list();
    return &tuner->shown;
}

/*---------------------------------------------------------------------------*/
/* PLAYING                                                                   */
/*---------------------------------------------------------------------------*/

static int32_t air_read(void *ctx, void *out, uint32_t max)
{
    return surface_radio_read(*(const uint32_t *)ctx, out, max);    /* -1 is SURFACE_AUDIO_WAIT */
}

static void air_starved(void *ctx) { surface_radio_starved(*(const uint32_t *)ctx); }

static int air_open(void *ctx, surface_audio_source_t *source, char *why, size_t max)
{
    (void)why; (void)max;
    *source = (surface_audio_source_t){air_read, NULL, ctx, 0, air_starved};
    return 0;
}

static void air_close(void *ctx)
{
    surface_radio_stop(*(const uint32_t *)ctx);
    free(ctx);
}

void surface_tuner_stop(void)
{
    surface_radio_stop(tuner->stream);
    surface_audio_player_close(tuner->player);
    tuner->player = NULL;
    tuner->shown.player = NULL;
    tuner->stream = 0;
    tuner->by = tuner->waiting = 0;
    memset(&tuner->shown.sound, 0, sizeof tuner->shown.sound);
    memset(&tuner->shown.air, 0, sizeof tuner->shown.air);
    tuner->why[0] = '\0';
    changed();
}

/** @brief Play the station the radio is set to. */
static void play(int by)
{
    uint32_t *id = malloc(sizeof *id);
    surface_audio_input_t input = {air_open, air_close, id};

    surface_tuner_stop();
    if (!id) return;
    tuner->by = by;
    *id = tuner->stream = surface_radio_start(tuner->shown.url, tuner->why, sizeof tuner->why);
    if (!*id) {
        free(id);
        return;
    }
    tuner->player = surface_audio_player_open(&input, 1, (unsigned)tuner->shown.volume);
    tuner->shown.player = tuner->player;
    if (!tuner->player) snprintf(tuner->why, sizeof tuner->why, "There is not enough memory for the radio.");
}

void surface_tuner_play(int i, int by)
{
    if (i < 0 || i >= surface_tuner_count()) return;
    set_to(i);
    keep_soon();
    play(by);
}

/** @brief Nothing more comes of what was started. */
static int failed(void)
{
    int state = tuner->shown.sound.state;

    return tuner->player && (state == SURFACE_AUDIO_BROKEN || state == SURFACE_AUDIO_ENDED);
}

int surface_tuner_plays(void) { return tuner->waiting || (tuner->player && !failed()); }

void surface_tuner_tune(int i, int by)
{
    if (i < 0 || i >= surface_tuner_count()) return;
    if (tuner->player || tuner->why[0] || tuner->waiting) {
        surface_tuner_play(i, by);
        return;
    }
    set_to(i);
    keep_soon();
}

void surface_tuner_move(int way, int by)
{
    int g = surface_tuner_at(), i = surface_tuner_find(tuner->shown.url);
    surface_tuner_group_t in;

    if (g < 0) return;
    in = surface_tuner_group(g);
    i -= in.first;
    surface_tuner_tune(in.first + (i < 0 || i >= in.count ? 0 : (i + way + in.count) % in.count), by);
}

void surface_tuner_start(int by)
{
    if (tuner->shown.url[0]) {
        play(by);
    } else if (!tuner->listing) {
        surface_tuner_play(first_station(), by);
    } else {
        tuner->waiting = by;
        changed();
    }
}

void surface_tuner_left(int by)
{
    if (tuner && (tuner->by == by || tuner->waiting == by)) surface_tuner_stop();
}

void surface_tuner_volume(int percent)
{
    tuner->loud = 1;
    if (percent == tuner->shown.volume) return;
    set_volume(percent);
    keep_soon();
}

int surface_tuner_says(char *out, size_t max)
{
    const surface_tuner_t *t = &tuner->shown;
    const char *why = NULL;

    if (tuner->why[0]) why = tuner->why;
    else if (t->air.state == SURFACE_RADIO_ERROR && t->sound.state != SURFACE_AUDIO_PLAYING) why = t->air.why;
    else if (t->sound.state == SURFACE_AUDIO_BROKEN) why = t->sound.why;
    if (why) snprintf(out, max, "%s", why);
    else if (!surface_tuner_plays()) snprintf(out, max, "Off");
    else if (t->sound.state == SURFACE_AUDIO_PLAYING) surface_audio_kind(out, max, &t->sound.info);
    else if (t->air.state == SURFACE_RADIO_ON) snprintf(out, max, "Buffering...");
    else if (t->air.state == SURFACE_RADIO_LOST) snprintf(out, max, "Connection lost, trying again...");
    else snprintf(out, max, "Connecting...");
    return why != NULL;
}

void surface_tuner_tick(int64_t now)
{
    surface_tuner_t *t;
    int sound, air;

    if (!tuner) return;
    keep_due(now);
    if (!tuner->player) return;
    t = &tuner->shown;
    sound = t->sound.state;
    air = t->air.state;
    surface_audio_player_tick(tuner->player, now);
    surface_audio_player_status(tuner->player, &t->sound);
    if (tuner->stream) surface_radio_status(tuner->stream, t->sound.ahead, &t->air);
    if (failed()) {             /* what the stream said last stays on show */
        surface_radio_stop(tuner->stream);
        tuner->stream = 0;
    }
    if (t->sound.state == SURFACE_AUDIO_PAUSED) surface_tuner_stop();   /* another player took the speaker */
    else if (t->sound.state != sound || t->air.state != air) changed();
}
