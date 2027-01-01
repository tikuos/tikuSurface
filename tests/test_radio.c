/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_radio.c - TikuRadio window tests
 *
 * Opens the window and uses it by pointer and keys, over made-up servers, a
 * speaker and a job runner the test steps.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "../desktop/radio.c"
#include "audio_fixture.h"
#include "radio_fixture.h"
#include "tiku_text_input.h"
#include <sys/stat.h>

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

static unsigned bar_damages, text_damages;

static void damage(tiku_window_t *w, tiku_rect_t r)
{
    assert(w == rad->window);
    if (!memcmp(&r, &rad->bars, sizeof r)) bar_damages++;
    else if (!memcmp(&r, &rad->text, sizeof r)) text_damages++;
    else assert(0);
}

/** @brief @p ms of desktop turns, with the network and the speaker running. */
static void turns(unsigned ms)
{
    for (unsigned i = 0; i < ms; i += 20) {
        now += 20000;
        world.clock += 20;
        spk_play(spk.rate / 50u);
        (void)surface_radio_step();
        surface_radio_tick(now);
        jobs();
    }
}

/** @brief An answer that sends the test's song @p times, titled when
 *         @p title is not NULL, and "Second" after 64000 bytes. */
static void station(answer_t *a, const char *title, int times)
{
    static uint8_t song[30000];
    FILE *f = fopen(AUDIO_DATA "/ladder.mp3", "rb");
    size_t n = f ? fread(song, 1, sizeof song, f) : 0, sent = 0;

    assert(f && n > 20000 && n < sizeof song);
    fclose(f);
    answers(a, "HTTP/1.0 200 OK\r\nContent-Type: audio/mpeg\r\nicy-br: 64\r\n");
    answers(a, title ? "icy-metaint: 8000\r\n\r\n" : "\r\n");
    while (times--)
        for (size_t i = 0; i < n; i++) {
            a->bytes[a->n++] = song[i];
            if (!title || ++sent % 8000) continue;
            a->bytes[a->n++] = sent == 8000 || sent == 64000 ? 4 : 0;
            if (sent != 8000 && sent != 64000) continue;
            memset(a->bytes + a->n, 0, 64);
            snprintf((char *)a->bytes + a->n, 64, "StreamTitle='%s';", sent == 8000 ? title : "Second");
            a->n += 64;
        }
    assert(a->n < sizeof a->bytes);
}

static void tap_row(int i)
{
    tiku_rect_t rows, bar, r;

    layout(tiku_window_content(rad->window));
    tiku_scrollview_layout(&rad->list, rad->well, &rows, &bar);
    r = tiku_list_row_rect(&rad->list.list, rows, i);
    assert(r.y >= rows.y && r.y + r.h <= rows.y + rows.h);
    tap(rad->window, r.x + 60, r.y + r.h / 2);
}

/** @brief Type @p text as a keyboard does: a key, then its letter. */
static void type(const char *text)
{
    for (; *text; text++) {
        tiku_text_input_t input = {0};
        tiku_event_t ev;

        type_key(rad->window, *text);
        assert(tiku_text_input_set(&input, text, 1));
        while (tiku_text_input_next(&input, &ev)) {
            ev.time_us = now += 1000;
            (void)tiku_window_send(rad->window, &ev);
        }
    }
}

static void kept(const char *name, char *out, size_t max)
{
    char path[256];

    jobs();
    surface_audio_home(path, sizeof path, name);
    file_text(path, out, max);
}

static void open_window(void)
{
    assert(surface_radio_open(desk, (tiku_rect_t){20, 20, 700, 480}, &dirty, damage) && rad->window);
}

/*---------------------------------------------------------------------------*/
/* TESTS                                                                     */
/*---------------------------------------------------------------------------*/

/** @brief Every station given is an address the radio takes, and differs
 *         from the others. */
static void test_given(void)
{
    open_window();
    jobs();
    assert(count() == GIVEN && rad->read && rad->owns == 0);
    for (int i = 0; i < GIVEN; i++) {
        surface_browser_url_t url;

        assert(surface_browser_url_parse(stations[i].url, &url) && url.scheme == SURFACE_BROWSER_SCHEME_HTTP);
        assert(find(stations[i].url) == i && strlen(stations[i].name) < sizeof rad->now.name &&
               strlen(stations[i].url) < sizeof rad->now.url);
    }
    assert(shows("Choose a station.") && shows("Kiss92\nSingapore, pop\n") && !spk.starts);
}

/** @brief From a tap to the sound, its title, and silence. */
static void test_play(void)
{
    char text[400], expected[400];
    unsigned bars;

    fresh();
    station(&answer[0], "Somebody - A song", 12);
    tap_row(1);
    assert(rad->player && shows("ONE FM 91.3\n\nConnecting...\n"));
    turns(1000);
    assert(rad->st.state == SURFACE_AUDIO_PLAYING && spk.running && spk.volume == SURFACE_AUDIO_VOLUME);
    assert(shows("ONE FM 91.3\nSomebody - A song\nMP3, "));
    bars = bar_damages;
    assert(text_damages == 0 || text_damages == 1);
    turns(1000);
    assert(bar_damages - bars >= 11 && bar_damages - bars <= 14);
    kept(KEPT_NAME, text, sizeof text);
    snprintf(expected, sizeof expected, "%d %s\n", SURFACE_AUDIO_VOLUME, stations[1].url);
    assert(!strcmp(text, expected));
    press(rad->window, &rad->dialog, RAD_PLAY);
    turns(100);
    assert(!rad->player && !spk.running && !world.open && shows("Choose a station."));
    type_key(rad->window, ' ');                  /* the same one again */
    assert(rad->player && !strcmp(rad->now.name, "ONE FM 91.3"));
    turns(100);
    /* Another station ends this one. */
    fresh();
    station(&answer[0], NULL, 12);
    world.open = 0;
    tap_row(3);
    turns(1500);
    assert(!strcmp(rad->now.name, "BBC World Service") && rad->st.state == SURFACE_AUDIO_PLAYING);
    assert(!rad->air.title[0]);
}

/** @brief A title shows when its sound is heard, and a radio that ran empty
 *         waits until there is enough to go on. */
static void test_late(void)
{
    uint32_t all, now_at;

    fresh();
    station(&answer[0], "First", 12);
    all = answer[0].n;
    answer[0].n = 90000;
    tap_row(1);
    turns(1000);
    for (int i = 0; i < 500 && strcmp(rad->air.title, "Second"); i++) turns(20);
    assert(!strcmp(rad->air.title, "Second"));
    now_at = rad->st.position;                  /* 64000 bytes at 64 to 73 kbit/s */
    assert(now_at > 6500 && now_at < 8600 && rad->st.ahead > 500);
    for (int i = 0; i < 1000 && rad->st.state != SURFACE_AUDIO_STARVED; i++) turns(20);
    assert(rad->st.state == SURFACE_AUDIO_STARVED);
    turns(500);
    answer[0].n += 12000;                       /* over a second, and not enough */
    turns(1000);
    assert(rad->st.state == SURFACE_AUDIO_STARVED);
    answer[0].n = all;
    turns(1000);
    assert(rad->st.state == SURFACE_AUDIO_PLAYING);
    press(rad->window, &rad->dialog, RAD_PLAY);
    turns(100);
}

/** @brief A connection that ends, and one that cannot be made. */
static void test_trouble(void)
{
    fresh();
    station(&answer[0], NULL, 2);
    answer[0].closes = 1;
    station(&answer[1], NULL, 12);
    tap_row(4);
    turns(1000);
    assert(rad->st.state == SURFACE_AUDIO_PLAYING);
    turns(7000);                                /* longer than the first sent sound for */
    assert(world.connections == 2 && rad->st.state == SURFACE_AUDIO_PLAYING);

    fresh();
    answers(&answer[0], "HTTP/1.0 404 Not Found\r\n\r\n");
    tap_row(5);
    turns(1000);
    assert(rad->air.state == SURFACE_RADIO_ERROR && !spk.running && shows(rad->air.why));
    assert(rad->air.why[0] && failed());
    press(rad->window, &rad->dialog, RAD_PLAY);   /* "Play" tries again */
    assert(world.connections == 1);
    turns(1000);
    assert(world.connections == 2);

    fresh();                                    /* sound that is none ends the connection */
    answers(&answer[0], "HTTP/1.0 200 OK\r\nContent-Type: audio/mpeg\r\n\r\n");
    memset(answer[0].bytes + answer[0].n, 'x', 390000);
    answer[0].n += 390000;
    tap_row(5);
    turns(3000);
    assert(rad->st.state == SURFACE_AUDIO_BROKEN && shows(rad->st.why) && !world.open);

    fresh();
    world.offline = 1;
    tap_row(6);
    turns(30000);
    assert(rad->air.state == SURFACE_RADIO_ERROR && shows(rad->air.why) && failed());
    world.offline = 0;
}

/** @brief Another program that plays ends the radio, and its connection. */
static void test_other_player(void)
{
    surface_audio_player_t *song;

    fresh();
    station(&answer[0], NULL, 12);
    tap_row(2);
    turns(1500);
    assert(rad->st.state == SURFACE_AUDIO_PLAYING && world.open);
    song = surface_audio_player_file(AUDIO_DATA "/ladder.ogg", 1, 50);
    for (int i = 0; i < 20; i++) {
        surface_audio_player_tick(song, now);
        turns(20);
    }
    assert(!rad->player && !world.open && spk.running && spk.volume == 50);
    surface_audio_player_close(song);
    jobs();
}

static void test_volume(void)
{
    char text[400];

    fresh();
    station(&answer[0], NULL, 12);
    tap_row(0);
    turns(1500);
    point(rad->window, TIKU_EVENT_POINTER_DOWN, rad->loud_line.x + rad->loud_line.w / 2, rad->loud_line.y + 4);
    assert(spk.volume >= 48 && spk.volume <= 52);
    point(rad->window, TIKU_EVENT_POINTER_UP, rad->loud_line.x + rad->loud_line.w + 90, rad->loud_line.y);
    assert(spk.volume == 100);
    type_key(rad->window, '-');
    assert(spk.volume == 95);
    kept(KEPT_NAME, text, sizeof text);
    assert(!strncmp(text, "95 http", 7));
}

/** @brief A station of the user's: typed, refused, kept, played, removed. */
static void test_own(void)
{
    char text[2000];

    press(rad->window, &rad->dialog, RAD_ADD);
    assert(rad->adding && rad->dialog.focus == RAD_NAME && shows("begins with http://"));
    type("My p+y");                             /* a letter is no command here */
    assert(rad->player && spk.volume == 95);
    type_key(rad->window, TIKU_KEY_TAB);
    assert(rad->dialog.focus == RAD_ADDRESS);
    type_key(rad->window, TIKU_KEY_RETURN);      /* only "http://" */
    assert(rad->adding && shows("no address"));
    type("radio.example/live.mp3");
    assert(!shows("no address") && shows("begins with http://"));
    type_key(rad->window, TIKU_KEY_RETURN);
    assert(!rad->adding && rad->owns == 1 && count() == GIVEN + 1);
    assert(!strcmp(name_at(0), "My p+y") && !strcmp(url_at(0), "http://radio.example/live.mp3"));
    assert(shows("My p+y\nAdded by you\n") && !strcmp(url_at(1), stations[0].url));
    kept(LIST_NAME, text, sizeof text);
    assert(!strcmp(text, "http://radio.example/live.mp3 My p+y\n"));

    press(rad->window, &rad->dialog, RAD_ADD);    /* twice the same, then a secure one */
    (void)tiku_dialog_focus(&rad->dialog, RAD_ADDRESS);
    type("radio.example/live.mp3");
    press(rad->window, &rad->dialog, RAD_SAVE);
    assert(rad->adding && shows("in the list already"));
    tiku_field_start(&rad->address, "https://radio.example/live.mp3");
    press(rad->window, &rad->dialog, RAD_SAVE);
    assert(rad->adding && shows("not https://"));
    press(rad->window, &rad->dialog, RAD_CANCEL);
    assert(!rad->adding && rad->owns == 1);

    fresh();
    station(&answer[0], NULL, 12);
    tap_row(0);
    turns(1500);
    assert(!strcmp(world.host, "radio.example") && strstr(world.request, "GET /live.mp3 "));
    assert(rad->st.state == SURFACE_AUDIO_PLAYING);
    press(rad->window, &rad->dialog, RAD_REMOVE);
    assert(rad->owns == 0 && count() == GIVEN);
    kept(LIST_NAME, text, sizeof text);
    assert(!text[0]);
}

/** @brief A file typed by hand: its stations come first, and what is none
 *         stays in it. */
static void test_file(void)
{
    char text[2000], path[256];
    FILE *f;
    struct stat st;

    tiku_workspace_close(desk, rad->window);
    turns(100);
    assert(!rad->window && !rad->player && !world.open && !spk.running);
    surface_audio_home(path, sizeof path, LIST_NAME);
    assert((f = fopen(path, "w")) != NULL);
    fputs("# my stations\nhttp://a.example/one\tThe first\r\n\nhttps://b.example/two Secure\n"
          "http://c.example:8000/three\nhttp://d.example/four Caf\xc3\xa9", f);
    fclose(f);
    surface_audio_home(path, sizeof path, KEPT_NAME);
    assert((f = fopen(path, "w")) != NULL && fputs("35 http://c.example:8000/three\n", f) >= 0 && !fclose(f));
    free(rad->others);
    free(rad);
    rad = NULL;                                 /* as after a restart */
    open_window();
    jobs();
    assert(rad->owns == 3 && rad->volume.value == 35 && tiku_scrollview_chosen(&rad->list) == 1);
    assert(!strcmp(rad->own[0].name, "The first") && !strcmp(rad->own[0].url, "http://a.example/one"));
    assert(!strcmp(rad->own[1].name, "c.example") && !strcmp(rad->own[2].name, "Caf\xc3\xa9"));
    press(rad->window, &rad->dialog, RAD_REMOVE);
    kept(LIST_NAME, text, sizeof text);
    assert(!strcmp(text, "http://a.example/one The first\nhttp://d.example/four Caf\xc3\xa9\n"
                         "# my stations\n\nhttps://b.example/two Secure\n"));
    surface_audio_home(path, sizeof path, LIST_NAME ".part");
    assert(stat(path, &st) != 0);

    /* One too long to be read whole is played from and never written. */
    tiku_workspace_close(desk, rad->window);
    surface_audio_home(path, sizeof path, LIST_NAME);
    assert((f = fopen(path, "w")) != NULL);
    for (unsigned i = 0; i < LIST_TEXT / 20u; i++) fprintf(f, "http://e.example/%05u Station\n", i);
    fclose(f);
    free(rad->others);
    free(rad);
    rad = NULL;
    open_window();
    jobs();
    assert(rad->owns == MAX_OWN && count() == MAX_OWN + GIVEN && !rad->whole);
    layout(tiku_window_content(rad->window));
    for (int i = 0; i < rad->dialog.count; i++)
        if (rad->dialog.control[i].id == RAD_ADD || rad->dialog.control[i].id == RAD_REMOVE)
            assert(!rad->dialog.control[i].enabled);
}

int main(void)
{
    begin();
    test_given();
    test_play();
    test_late();
    test_trouble();
    test_other_player();
    test_volume();
    test_own();
    test_file();
    tiku_workspace_close(desk, rad->window);
    turns(100);
    assert(!rad->window && !rad->player && !world.open);
    free(rad->others);
    free(rad);
    finish();
    puts("TikuRadio: PASS");
    return 0;
}
