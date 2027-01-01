/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_music.c - Music window tests
 *
 * Opens the window over two folders of fixtures and uses it by pointer and
 * keys, with a speaker and a job runner the test steps.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#define CARD_ROOT "card"        /* in the test's folder, where it works */
#include "../desktop/music.c"
#include "audio_fixture.h"

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

static unsigned card_changes, bar_damages, time_damages, list_damages;
unsigned surface_desktop_card_foreign(void) { return card_changes; }

static void damage(tiku_window_t *w, tiku_rect_t r)
{
    assert(w == mus->window);
    if (!memcmp(&r, &mus->bars, sizeof r)) bar_damages++;
    else if (!memcmp(&r, &mus->well, sizeof r)) list_damages++;
    else time_damages++;
}

/** @brief @p ms of desktop turns, with the speaker playing as long. */
static void turns(unsigned ms)
{
    for (unsigned i = 0; i < ms; i += 20) {
        now += 20000;
        spk_play(spk.rate / 50u);
        surface_music_tick(now);
        jobs();
    }
}

/* The songs of the test in the list's order. */
enum { BROKEN, DEEP, THREE, SIDE, LAST, CARD, SONGS };

static void file_copy(const char *from, const char *to)
{
    static char bytes[65536];
    FILE *in = fopen(from, "rb"), *out = fopen(to, "wb");
    size_t n;

    assert(in && out);
    n = fread(bytes, 1, sizeof bytes, in);
    assert(n && fwrite(bytes, 1, n, out) == n);
    fclose(in);
    fclose(out);
}

static void song(const char *from, const char *to)
{
    char path[512];

    snprintf(path, sizeof path, "%s/%s", AUDIO_DATA, from);
    file_copy(path, to);
}

/** @brief A WAV file of three seconds. */
static void wav_song(const char *to)
{
    static const uint32_t head[11] = {0x46464952, 48036, 0x45564157, 0x20746D66, 16, 0x00010001, 8000,
                                      16000, 0x00100002, 0x61746164, 48000};
    FILE *f = fopen(to, "wb");

    assert(f && fwrite(head, 4, 11, f) == 11);
    for (int i = 0; i < 24000; i++) assert(fputc(0, f) == 0 && fputc(i % 20 < 10 ? 20 : -20, f) != EOF);
    fclose(f);
}

static void tap_row(int i)
{
    tiku_rect_t rows, bar, r;

    layout(tiku_window_content(mus->window));
    tiku_scrollview_layout(&mus->list, mus->well, &rows, &bar);
    r = tiku_list_row_rect(&mus->list.list, rows, i);
    assert(r.y >= rows.y && r.y + r.h <= rows.y + rows.h);
    tap(mus->window, r.x + 60, r.y + r.h / 2);
}

static void open_window(const char *path)
{
    assert(surface_music_open(desk, (tiku_rect_t){20, 20, 700, 480}, &dirty, damage, path) == mus->window);
    assert(mus->window);
}

/*---------------------------------------------------------------------------*/
/* TESTS                                                                     */
/*---------------------------------------------------------------------------*/

/** @brief The songs of both folders and of those in them, named by their
 *         files and then by their tags. */
static void test_list(void)
{
    open_window(NULL);
    assert(mus->listing && shows("Looking for songs..."));
    jobs();
    assert(mus->songs == SONGS && !mus->listing);
    assert(!strcmp(mus->song[BROKEN].title, "a broken one") && !strcmp(mus->song[DEEP].title, "02 deep") &&
           !strcmp(mus->song[THREE].title, "03") && !strcmp(mus->song[SIDE].title, "b side") &&
           !strcmp(mus->song[LAST].title, "z last") && !strcmp(mus->song[CARD].title, "card one"));
    assert(shows("a broken one\n") && !shows("Six steps"));
    turns(2000);
    assert(mus->song[BROKEN].state == UNPLAYABLE && shows("a broken one\nDoes not play\n\n"));
    assert(shows("Six steps\nTiku tests\n0:03\n") && shows("card one\n\n0:03\n"));
    assert(!mus->reader && list_damages == SONGS && spk.starts == 0);
    assert(shows("Choose a song."));
    /* With no song there is no place in it to go to. */
    point(mus->window, TIKU_EVENT_POINTER_DOWN, mus->line.x + mus->line.w / 2, mus->line.y + 4);
    assert(!mus->track.tracking);
    point(mus->window, TIKU_EVENT_POINTER_UP, mus->line.x + mus->line.w / 2, mus->line.y + 4);
}

/** @brief A song from the list to its end, then those after it. */
static void test_play(void)
{
    unsigned bars, times;

    tap_row(CARD);
    turns(60);
    assert(mus->current == CARD && is_playing() && spk.running && spk.volume == SURFACE_AUDIO_VOLUME);
    assert(shows("WAV, 8 kHz, 128 kbit/s\n"));
    bars = bar_damages; times = time_damages;
    turns(1000);
    assert(bar_damages - bars >= 11 && bar_damages - bars <= 14 && time_damages - times == 1);
    assert(shows("0:01\n"));
    turns(2400);                                /* the last song: silence after it */
    assert(mus->st.state == SURFACE_AUDIO_ENDED && !spk.running && mus->current == CARD);
    /* With "Repeat" it goes on with the first, which does not play: that
     * is shown a moment, then comes the second. */
    press(mus->window, &mus->dialog, MUS_REPEAT);
    turns(100);
    assert(mus->repeat && mus->current == BROKEN && mus->st.state == SURFACE_AUDIO_BROKEN);
    assert(shows(mus->st.why) && !spk.running);
    turns(FAILED_US / 1000 + 200);
    assert(mus->current == DEEP && is_playing());
    press(mus->window, &mus->dialog, MUS_REPEAT);
    turns(3200);
    assert(!mus->repeat && mus->current == THREE && is_playing());
    press(mus->window, &mus->dialog, MUS_NEXT);
    turns(100);
    assert(mus->current == SIDE && is_playing());
}

/** @brief Pause, the track, the volume and the keys. */
static void test_controls(void)
{
    uint32_t at;
    unsigned before;
    char text[64], path[256];

    press(mus->window, &mus->dialog, MUS_PLAY);
    turns(60);
    assert(mus->st.state == SURFACE_AUDIO_PAUSED && !spk.running);
    tap(mus->window, mus->line.x + mus->line.w / 2, mus->line.y + 4);
    turns(60);
    at = mus->st.position;
    assert(at > 1400 && at < 1600 && !spk.running);
    type_key(mus->window, ' ');
    turns(100);
    assert(is_playing() && mus->st.position >= at);
    /* The track under a finger is not moved by the song. */
    point(mus->window, TIKU_EVENT_POINTER_DOWN, mus->line.x + mus->line.w / 4, mus->line.y + 4);
    turns(100);
    assert(mus->track.tracking && mus->track.value < 1000 && mus->st.position >= at);
    point(mus->window, TIKU_EVENT_POINTER_MOVE, mus->line.x, mus->line.y + 4);
    point(mus->window, TIKU_EVENT_POINTER_UP, mus->line.x, mus->line.y + 4);
    turns(60);
    assert(!mus->track.tracking && mus->st.position < 200);

    before = keeps;                             /* written where it is let go */
    point(mus->window, TIKU_EVENT_POINTER_DOWN, mus->loud_line.x + mus->loud_line.w / 2, mus->loud_line.y + 4);
    assert(spk.volume >= 48 && spk.volume <= 52);
    point(mus->window, TIKU_EVENT_POINTER_MOVE, mus->loud_line.x - 90, mus->loud_line.y);
    assert(spk.volume == 0);
    point(mus->window, TIKU_EVENT_POINTER_UP, mus->loud_line.x + mus->loud_line.w + 90, mus->loud_line.y);
    assert(spk.volume == 100 && keeps == before + 1);
    type_key(mus->window, '-');
    assert(spk.volume == 95);
    jobs();
    surface_audio_home(path, sizeof path, KEPT_NAME);
    file_text(path, text, sizeof text);
    assert(!strcmp(text, "95 0 0\n"));
    type_key(mus->window, TIKU_KEY_RIGHT);       /* past the end */
    turns(200);
    assert(mus->current == LAST && is_playing());
}

/** @brief Back: to the start of a song, then to the one before. */
static void test_previous(void)
{
    tap_row(DEEP);
    turns(60);
    assert(mus->current == DEEP);
    type_key(mus->window, 'p');                  /* the one played before it */
    turns(60);
    assert(mus->current == LAST);
    mus->st.position = AGAIN_MS;
    press(mus->window, &mus->dialog, MUS_PREVIOUS);
    turns(60);
    assert(mus->current == LAST && mus->st.position < 200);
    mus->pasts = 0;
    press(mus->window, &mus->dialog, MUS_PREVIOUS);
    assert(mus->current == SIDE);                /* nothing was played before: the list's order */
}

/** @brief Shuffled, each song comes once before any comes again. */
static void test_shuffle(void)
{
    int seen[SONGS], orders[SONGS] = {0}, differs = 0;

    press(mus->window, &mus->dialog, MUS_SHUFFLE);
    assert(mus->shuffle);
    for (int round = 0; round < 8; round++) {
        for (int i = 0; i < SONGS; i++) mus->song[i].heard = i == mus->current;
        memset(seen, 0, sizeof seen);
        seen[mus->current] = 1;
        for (int i = 0; i < SONGS - 1; i++) {
            int next = following(0);

            assert(next >= 0 && !seen[next]);
            seen[next] = 1;
            mus->song[next].heard = 1;
            differs += round && orders[i] != next;
            orders[i] = next;
        }
        assert(following(0) == -1);             /* all were heard */
    }
    assert(differs > 5);
    assert(following(1) >= 0);
    press(mus->window, &mus->dialog, MUS_SHUFFLE);
}

/** @brief A card that changes: the list follows, what plays goes on. */
static void test_card(void)
{
    char path[PATH_BYTES], wanted[PATH_BYTES];
    int i;

    surface_audio_home(wanted, sizeof wanted, "b new.wav");
    tap_row(LAST);
    turns(200);
    strcpy(mus->song[DEEP].artist, "As read before");
    assert(unlink("card/Music/card one.wav") == 0);
    card_changes++;
    turns(100);
    assert(mus->songs == SONGS - 1 && mus->current == LAST && is_playing());
    assert(mus->song[DEEP].state == READ && !strcmp(mus->song[DEEP].title, "Six steps"));
    assert(!strcmp(mus->song[DEEP].artist, "As read before"));  /* not read again */
    assert(!mus->pasts);                        /* they were places in the old list */
    /* A list that changes while a song's tags are read: they are not put
     * down for the song that took its place. */
    song("ladder.ogg", "Music/y one.ogg");
    card_changes++;
    turns(40);
    assert(mus->reader);
    wav_song("Music/b new.wav");
    card_changes++;
    turns(300);
    i = find(wanted);
    assert(i >= 0 && mus->song[i].state == READ && !strcmp(mus->song[i].title, "b new"));
    assert(unlink("Music/b new.wav") == 0 && unlink("Music/y one.ogg") == 0);
    memcpy(path, mus->now.path, sizeof path);
    assert(unlink(path) == 0);                  /* an open file plays to its end */
    card_changes++;
    turns(100);
    assert(mus->songs == SONGS - 2 && mus->current == -1 && is_playing());
}

/** @brief When no song plays, each is tried once and not for ever. */
static void test_all_broken(void)
{
    for (int i = 0; i < mus->songs; i++) {
        FILE *f = fopen(mus->song[i].path, "w");

        assert(f && fputs("no sound", f) >= 0);
        fclose(f);
    }
    press(mus->window, &mus->dialog, MUS_REPEAT);
    tap_row(0);
    turns(60000);
    assert(mus->st.state == SURFACE_AUDIO_BROKEN && mus->failures >= mus->songs && mus->current == mus->songs - 1);
    press(mus->window, &mus->dialog, MUS_REPEAT);
}

/** @brief A file opened from elsewhere, and a window opened again. */
static void test_again(void)
{
    char path[256];

    tiku_workspace_close(desk, mus->window);
    assert(!mus->window && !mus->player && !mus->reader && !mus->song);
    jobs();
    song("ladder.ogg", "elsewhere.ogg");
    snprintf(path, sizeof path, "%s/elsewhere.ogg", home);
    open_window(path);
    turns(100);
    assert(is_playing() && mus->current == -1 && shows("Six steps") && mus->volume.value == 95);
    press(mus->window, &mus->dialog, MUS_NEXT);
    assert(mus->current == 0);
    tiku_workspace_close(desk, mus->window);     /* with jobs on the way */
    jobs();
    assert(!mus->song && !mus->listing);

    for (int i = 0; i < 2; i++) {               /* as after a restart */
        FILE *kept = fopen("Music/.player", "w");

        assert(kept && fputs(i ? "35 0 1\n" : "60 1 0\n", kept) >= 0 && !fclose(kept));
        free(mus);
        mus = NULL;
        open_window(NULL);
        jobs();
        assert(mus->volume.value == (i ? 35 : 60) && mus->shuffle == !i && mus->repeat == i);
        tiku_workspace_close(desk, mus->window);
        jobs();
    }
}

int main(void)
{
    FILE *broken;

    begin();
    assert(!mkdir("Music", 0755) && !mkdir("Music/Album", 0755) && !mkdir("card", 0755) &&
           !mkdir("card/Music", 0755));
    song("ladder.mp3", "Music/Album/02 deep.mp3");
    song("ladder.ogg", "Music/Album/03.OGG");
    song("ladder.opus", "Music/b side.opus");
    song("ladder.flac", "Music/z last.flac");
    song("ladder.mp3", "Music/.hidden.mp3");
    wav_song("card/Music/card one.wav");
    broken = fopen("Music/a broken one.mp3", "w");
    assert(broken && fputs("no sound", broken) >= 0 && !fclose(broken));
    broken = fopen("Music/notes.txt", "w");
    assert(broken && !fclose(broken));
    test_list();
    test_play();
    test_controls();
    test_previous();
    test_shuffle();
    test_card();
    test_all_broken();
    test_again();
    free(mus);
    finish();
    puts("Music: PASS");
    return 0;
}
