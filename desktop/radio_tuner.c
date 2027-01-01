/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * radio_tuner.c - The radio's stations and what it plays
 *
 * Holds a list of stations that comes with the program and those the user
 * adds, which are kept in ~/Music/Stations.txt, and plays one of them.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "radio_tuner.h"
#include "audio_controls.h"
#include "browser_http.h"
#include "tiku_work.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

#define MAX_OWN 40              /* stations the user adds */
#define KEPT_NAME ".radio"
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
    char kept[SURFACE_TUNER_URL_MAX + 8];
} listing_t;

/** @brief The radio's state; only the desktop's loop touches it. */
typedef struct {
    surface_tuner_t shown;      /* first: what its users get */
    own_t own[MAX_OWN];
    char *others;               /* the lines of the file that are no stations */
    int owns, listing, read;    /* read: the user's stations are known */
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

#define WORLD "http://playerservices.streamtheworld.com/api/livestream-redirect/"
#define SVERIGES "http://live1.sr.se/"

/* Each offers MP3 over plain HTTP to any player. */
static const surface_tuner_station_t given[] = {
    {"Kiss92", "Singapore, pop", WORLD "KISS_92.mp3"},
    {"ONE FM 91.3", "Singapore, classic hits", WORLD "ONE_FM_913.mp3"},
    {"Money FM 89.3", "Singapore, business talk", WORLD "MONEY_893.mp3"},
    {"P4 Uppland", "Uppsala, news and music", SVERIGES "p4uppl-mp3-96"},
    {"Studentradion 98,9", "Uppsala, student radio", "http://130.238.166.189:8004/stream"},
    {"Sveriges Radio P1", "Sweden, news and talk", SVERIGES "p1-mp3-96"},
    {"Sveriges Radio P2", "Sweden, classical, jazz", SVERIGES "p2-mp3-96"},
    {"Sveriges Radio P3", "Sweden, new music", SVERIGES "p3-mp3-96"},
    {"P4 Plus", "Sweden, older hits", SVERIGES "p4plus-mp3-96"},
    {"BBC World Service", "News", "http://stream.live.vc.bbcmedia.co.uk/bbc_world_service"},
    {"NPR", "News from the United States", "http://npr-ice.streamguys1.com/live.mp3"},
    {"WNYC", "New York, talk", "http://fm939.wnyc.org/wnycfm"},
    {"Deutschlandfunk", "News in German", "http://st01.sslstream.dlf.de/dlf/01/128/mp3/stream.mp3"},
    {"Radio Paradise", "Rock and more", "http://stream.radioparadise.com/mp3-128"},
    {"FIP", "Paris, every kind of music", "http://icecast.radiofrance.fr/fip-midfi.mp3"},
    {"FIP Jazz", "Jazz", "http://icecast.radiofrance.fr/fipjazz-midfi.mp3"},
    {"Radio Swiss Jazz", "Jazz", "http://stream.srg-ssr.ch/m/rsj/mp3_128"},
    {"Radio Swiss Classic", "Classical", "http://stream.srg-ssr.ch/m/rsc_de/mp3_128"},
    {"France Musique", "Classical", "http://icecast.radiofrance.fr/francemusique-midfi.mp3"},
    {"Classic FM", "Classical", "http://media-ice.musicradio.com/ClassicFMMP3"},
    {"WQXR", "New York, classical", "http://stream.wqxr.org/wqxr"},
    {"SomaFM Groove Salad", "Ambient", "http://ice1.somafm.com/groovesalad-128-mp3"},
    {"SomaFM Drone Zone", "Ambient space", "http://ice1.somafm.com/dronezone-128-mp3"},
    {"SomaFM Secret Agent", "Lounge", "http://ice1.somafm.com/secretagent-128-mp3"},
};
#define GIVEN ((int)(sizeof given / sizeof *given))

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
    char text[sizeof tuner->shown.url + 16];

    if (!tuner->unkept || !tuner->read) return;
    if (!tuner->rest) tuner->rest = now + KEEP_US;
    if (now < tuner->rest) return;
    tuner->unkept = 0;
    snprintf(text, sizeof text, "%d %s\n", tuner->shown.volume, tuner->shown.url);
    surface_audio_keep(KEPT_NAME, text);
}

/*---------------------------------------------------------------------------*/
/* THE STATIONS                                                              */
/*---------------------------------------------------------------------------*/

int surface_tuner_count(void) { return tuner->owns + GIVEN; }
int surface_tuner_own(void) { return tuner->owns; }

surface_tuner_station_t surface_tuner_station(int i)
{
    if (i >= tuner->owns) return given[i - tuner->owns];
    return (surface_tuner_station_t){tuner->own[i].name, "Added by you", tuner->own[i].url};
}

int surface_tuner_find(const char *url)
{
    for (int i = 0; i < surface_tuner_count(); i++)
        if (!strcmp(surface_tuner_station(i).url, url)) return i;
    return -1;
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

/** @brief A station or a volume chosen meanwhile stands before the kept one. */
static void list_done(void *ctx)
{
    listing_t *job = ctx;
    char *url;
    long volume;
    int i = -1;

    tuner->read = 1;
    take_list(job->stations);
    volume = strtol(job->kept, &url, 10);
    if (url != job->kept) {
        if (!tuner->loud) set_volume(volume);
        url += strspn(url, " ");
        url[strcspn(url, "\n")] = '\0';
        i = surface_tuner_find(url);
    }
    if (!tuner->shown.url[0]) set_to(i >= 0 ? i : 0);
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

    if (tuner->listing || tuner->read || (job = calloc(1, sizeof *job)) == NULL) return;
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
    int n = surface_tuner_count(), i = surface_tuner_find(tuner->shown.url);

    surface_tuner_tune(i < 0 ? 0 : (i + way + n) % n, by);
}

void surface_tuner_start(int by)
{
    if (tuner->shown.url[0]) {
        play(by);
    } else if (!tuner->listing) {
        surface_tuner_play(0, by);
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
