/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_radio.c - Radio window tests
 *
 * Opens the window and uses it by pointer and keys, over made-up servers, a
 * speaker and a job runner the test steps.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "../desktop/radio_tuner.c"
#include "../desktop/radio.c"
#include "audio_fixture.h"
#include "radio_fixture.h"
#include "tiku_text_input.h"
#include <sys/stat.h>

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

static unsigned bar_damages, text_damages, whole_damages;

static void damage(tiku_window_t *w, tiku_rect_t r)
{
    tiku_rect_t all = tiku_window_content(w);

    assert(w == rad->window);
    if (!memcmp(&r, &rad->bars, sizeof r)) bar_damages++;
    else if (!memcmp(&r, &rad->text, sizeof r)) text_damages++;
    else if (!memcmp(&r, &all, sizeof r)) whole_damages++;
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

/** @brief The station @p i of those the radio comes with. */
static surface_tuner_station_t came(int i) { return surface_tuner_station(tuner->owns + i); }

#define GIVEN (surface_tuner_count() - tuner->owns)

/** @brief Whether the strip has the groups @p names, each before a space. */
static int strip(const char *names)
{
    char text[100] = "";

    layout(tiku_window_content(rad->window));
    for (int i = 0; i < rad->dialog.count; i++)
        if (rad->dialog.control[i].id >= RAD_GROUP) {
            strcat(text, surface_tuner_group(rad->dialog.control[i].id - RAD_GROUP).name);
            strcat(text, " ");
        }
    return !strcmp(text, names);
}

/** @brief Whether anything is written in the empty list. */
static int list_speaks(void)
{
    const uint32_t *row = pixels + (rad->well.y + 4) * surface.w, paper = row[rad->well.x + 4];
    int ink = 0;

    paint();
    for (int y = 4; y < rad->well.h - 4; y++, row += surface.w)
        for (int x = rad->well.x + 4; x < rad->well.x + rad->well.w - 24; x++) ink += row[x] != paper;
    return ink > 200;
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

    turns(KEEP_US / 1000 + 100);
    surface_audio_home(path, sizeof path, name);
    file_text(path, out, max);
}

/** @brief Nothing is left of the program but its files. */
static void restart(void)
{
    free(tuner->others);
    free(tuner);
    free(rad);
    tuner = NULL;
    rad = NULL;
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
    assert(GIVEN > 150 && tuner->shown.ready && tuner->owns == 0);
    for (int i = 0; i < GIVEN; i++) {
        surface_browser_url_t url;

        assert(surface_browser_url_parse(came(i).url, &url) && url.scheme == SURFACE_BROWSER_SCHEME_HTTP);
        assert(surface_tuner_find(came(i).url) == i && strlen(came(i).name) < sizeof rad->radio->name &&
               strlen(came(i).note) < sizeof rad->radio->note && strlen(came(i).url) < sizeof rad->radio->url);
        for (int k = 0; k < i; k++) assert(strcasecmp(came(i).name, came(k).name));
    }
    assert(shows("Choose a station.") && shows("Kiss92\nPop\n") && !spk.starts);
}

/** @brief From a tap to the sound, its title, and silence. */
static void test_play(void)
{
    char text[400], expected[400];
    unsigned bars;

    fresh();
    station(&answer[0], "Somebody - A song", 12);
    tap_row(1);
    assert(tuner->player && shows("ONE FM 91.3\n\nConnecting...\n"));
    turns(1000);
    assert(rad->radio->sound.state == SURFACE_AUDIO_PLAYING && spk.running && spk.volume == SURFACE_AUDIO_VOLUME);
    assert(shows("ONE FM 91.3\nSomebody - A song\nMP3, "));
    bars = bar_damages;
    assert(text_damages == 0 || text_damages == 1);
    turns(1000);
    assert(bar_damages - bars >= 11 && bar_damages - bars <= 14);
    kept(KEPT_NAME, text, sizeof text);
    snprintf(expected, sizeof expected, "%d %s\n", SURFACE_AUDIO_VOLUME, came(1).url);
    assert(!strcmp(text, expected));
    press(rad->window, &rad->dialog, RAD_PLAY);
    turns(100);
    assert(!tuner->player && !spk.running && !world.open && shows("Choose a station."));
    type_key(rad->window, ' ');                  /* the same one again */
    assert(tuner->player && !strcmp(rad->radio->name, "ONE FM 91.3"));
    turns(100);
    /* Another station ends this one. */
    fresh();
    station(&answer[0], NULL, 12);
    world.open = 0;
    tap_row(3);
    turns(1500);
    assert(!strcmp(rad->radio->name, came(3).name) && rad->radio->sound.state == SURFACE_AUDIO_PLAYING);
    assert(!rad->radio->air.title[0]);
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
    for (int i = 0; i < 500 && strcmp(rad->radio->air.title, "Second"); i++) turns(20);
    assert(!strcmp(rad->radio->air.title, "Second"));
    now_at = rad->radio->sound.position;                  /* 64000 bytes at 64 to 73 kbit/s */
    assert(now_at > 6500 && now_at < 8600 && rad->radio->sound.ahead > 500);
    for (int i = 0; i < 1000 && rad->radio->sound.state != SURFACE_AUDIO_STARVED; i++) turns(20);
    assert(rad->radio->sound.state == SURFACE_AUDIO_STARVED);
    turns(500);
    answer[0].n += 12000;                       /* over a second, and not enough */
    turns(1000);
    assert(rad->radio->sound.state == SURFACE_AUDIO_STARVED);
    answer[0].n = all;
    turns(1000);
    assert(rad->radio->sound.state == SURFACE_AUDIO_PLAYING);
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
    assert(rad->radio->sound.state == SURFACE_AUDIO_PLAYING);
    turns(7000);                                /* longer than the first sent sound for */
    assert(world.connections == 2 && rad->radio->sound.state == SURFACE_AUDIO_PLAYING);

    fresh();
    answers(&answer[0], "HTTP/1.0 404 Not Found\r\n\r\n");
    tap_row(5);
    turns(1000);
    assert(rad->radio->air.state == SURFACE_RADIO_ERROR && !spk.running && shows(rad->radio->air.why));
    assert(rad->radio->air.why[0] && failed());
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
    assert(rad->radio->sound.state == SURFACE_AUDIO_BROKEN && shows(rad->radio->sound.why) && !world.open);

    fresh();
    world.offline = 1;
    tap_row(6);
    turns(30000);
    assert(rad->radio->air.state == SURFACE_RADIO_ERROR && shows(rad->radio->air.why) && failed());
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
    assert(rad->radio->sound.state == SURFACE_AUDIO_PLAYING && world.open);
    song = surface_audio_player_file(AUDIO_DATA "/ladder.ogg", 1, 50);
    for (int i = 0; i < 20; i++) {
        surface_audio_player_tick(song, now);
        turns(20);
    }
    assert(!tuner->player && !world.open && spk.running && spk.volume == 50);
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
    assert(tuner->player && spk.volume == 95);
    type_key(rad->window, TIKU_KEY_TAB);
    assert(rad->dialog.focus == RAD_ADDRESS);
    type_key(rad->window, TIKU_KEY_RETURN);      /* only "http://" */
    assert(rad->adding && shows("no address"));
    type("radio.example/live.mp3");
    assert(!shows("no address") && shows("begins with http://"));
    type_key(rad->window, TIKU_KEY_RETURN);
    assert(!rad->adding && tuner->owns == 1 && surface_tuner_count() == GIVEN + 1);
    assert(!strcmp(surface_tuner_station(0).name, "My p+y") && !strcmp(surface_tuner_station(0).url, "http://radio.example/live.mp3"));
    assert(rad->group == SURFACE_TUNER_YOURS && strip("Yours Singapore Sweden India World "));
    assert(shows("My p+y\nAdded by you\n") && !strcmp(surface_tuner_station(1).url, came(0).url));
    kept(LIST_NAME, text, sizeof text);
    assert(!strcmp(text, "http://radio.example/live.mp3 My p+y\n"));

    press(rad->window, &rad->dialog, RAD_ADD);    /* twice the same, then a secure one */
    (void)tiku_dialog_focus(&rad->dialog, RAD_ADDRESS);
    type("radio.example/live.mp3");
    press(rad->window, &rad->dialog, RAD_SAVE);
    assert(rad->adding && shows("in the list already, under Yours"));
    tiku_field_start(&rad->address, "https://radio.example/live.mp3");
    press(rad->window, &rad->dialog, RAD_SAVE);
    assert(rad->adding && shows("not https://"));
    press(rad->window, &rad->dialog, RAD_CANCEL);
    assert(!rad->adding && tuner->owns == 1);

    fresh();
    station(&answer[0], NULL, 12);
    tap_row(0);
    turns(1500);
    assert(!strcmp(world.host, "radio.example") && strstr(world.request, "GET /live.mp3 "));
    assert(rad->radio->sound.state == SURFACE_AUDIO_PLAYING);
    press(rad->window, &rad->dialog, RAD_REMOVE);
    assert(tuner->owns == 0);
    turns(20);
    assert(rad->group == SURFACE_TUNER_SINGAPORE && strip("Singapore Sweden India World ") && shows("Kiss92\nPop\n"));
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
    assert(!rad->window && !tuner->player && !world.open && !spk.running);
    surface_audio_home(path, sizeof path, LIST_NAME);
    assert((f = fopen(path, "w")) != NULL);
    fputs("# my stations\nhttp://a.example/one\tThe first\r\n\nhttps://b.example/two Secure\n"
          "http://c.example:8000/three\nhttp://d.example/four Caf\xc3\xa9", f);
    fclose(f);
    surface_audio_home(path, sizeof path, KEPT_NAME);
    assert((f = fopen(path, "w")) != NULL && fputs("35 http://c.example:8000/three\n", f) >= 0 && !fclose(f));
    restart();
    open_window();
    turns(40);
    assert(tuner->owns == 3 && rad->volume.value == 35 && tiku_scrollview_chosen(&rad->list) == 1);
    assert(!strcmp(tuner->own[0].name, "The first") && !strcmp(tuner->own[0].url, "http://a.example/one"));
    assert(!strcmp(tuner->own[1].name, "c.example") && !strcmp(tuner->own[2].name, "Caf\xc3\xa9"));
    press(rad->window, &rad->dialog, RAD_REMOVE);
    kept(LIST_NAME, text, sizeof text);
    assert(!strcmp(text, "http://a.example/one The first\nhttp://d.example/four Caf\xc3\xa9\n"
                         "# my stations\n\nhttps://b.example/two Secure\n"));
    surface_audio_home(path, sizeof path, LIST_NAME ".new");
    assert(stat(path, &st) != 0);

    /* One too long to be read whole is played from and never written. */
    tiku_workspace_close(desk, rad->window);
    surface_audio_home(path, sizeof path, LIST_NAME);
    assert((f = fopen(path, "w")) != NULL);
    for (unsigned i = 0; i < LIST_TEXT / 20u; i++) fprintf(f, "http://e.example/%05u Station\n", i);
    fclose(f);
    restart();
    open_window();
    turns(40);
    assert(tuner->owns == MAX_OWN && !tuner->whole);
    layout(tiku_window_content(rad->window));
    for (int i = 0; i < rad->dialog.count; i++)
        if (rad->dialog.control[i].id == RAD_ADD || rad->dialog.control[i].id == RAD_REMOVE)
            assert(!rad->dialog.control[i].enabled);

    /* Nor is one that is full of other lines. */
    tiku_workspace_close(desk, rad->window);
    assert((f = fopen(path, "w")) != NULL);
    for (unsigned i = 0; i < LIST_TEXT / 8u; i++) fputs("# a line\n", f);
    fclose(f);
    restart();
    open_window();
    turns(40);
    assert(tuner->owns == 0 && !surface_tuner_edits() && !surface_tuner_room());
    assert(!surface_tuner_add("Mine", "http://mine.example/live") && tuner->owns == 0);
}

/** @brief The stations by their groups, which the strip changes. */
static void test_groups(void)
{
    static const char *const name[] = {"Singapore", "Sweden", "India", "World"};
    int at = 0;

    for (int g = 1; g < SURFACE_TUNER_GROUPS; g++) {
        surface_tuner_group_t group = surface_tuner_group(g);

        assert(!strcmp(group.name, name[g - 1]) && group.shown && group.first == at && group.count >= 10);
        for (int i = 0; i < group.count; i++) assert(surface_tuner_group_of(at++) == g);
        assert(surface_tuner_listed(g - 1) == g);
        layout(tiku_window_content(rad->window));       /* at the P4X's text size, 4/3 of this one */
        assert(tiku_text_width(tiku_font_plain(), group.name) * 4 / 3 + 4 <= rad->groups.w / 5);
    }
    assert(at == surface_tuner_count() && surface_tuner_group_of(-1) == -1 && surface_tuner_group_of(at) == -1);
    assert(surface_tuner_listed(4) == -1);

    assert(rad->group == SURFACE_TUNER_SINGAPORE && strip("Singapore Sweden India World ") && shows("Kiss92\nPop\n"));
    press(rad->window, &rad->dialog, RAD_GROUP + SURFACE_TUNER_SWEDEN);
    assert(rad->group == SURFACE_TUNER_SWEDEN && shows("P4 Uppland\nUppsala, news and music\n"));
    assert(!surface_tuner_plays() && tiku_scrollview_chosen(&rad->list) == -1);
    fresh();
    station(&answer[0], NULL, 12);
    tap_row(2);
    turns(1500);
    assert(!strcmp(rad->radio->name, "Sveriges Radio P1") && spk.running && rad->group == SURFACE_TUNER_SWEDEN);
    press(rad->window, &rad->dialog, RAD_GROUP + SURFACE_TUNER_INDIA);
    turns(100);                                 /* looking elsewhere leaves it playing */
    assert(rad->group == SURFACE_TUNER_INDIA && spk.running && tiku_scrollview_chosen(&rad->list) == -1);
    press(rad->window, &rad->dialog, RAD_GROUP + SURFACE_TUNER_SWEDEN);
    assert(tiku_scrollview_chosen(&rad->list) == 2);
    fresh();                                    /* another station: its group is listed */
    world.open = 0;
    surface_tuner_play(surface_tuner_find("http://stream.radioparadise.com/mp3-128"), SURFACE_TUNER_WIDGET);
    turns(40);
    assert(rad->group == SURFACE_TUNER_WORLD && shows("Radio Paradise\nRock and more\n"));
    surface_tuner_stop();
    turns(100);
}

/** @brief Groups that are switched off: not listed, kept over a restart, and
 *         the radio's station stays. */
static void test_hidden(void)
{
    char text[400], expected[400], path[256];
    unsigned changes = tuner->shown.changes;
    FILE *f;

    surface_tuner_show(SURFACE_TUNER_YOURS, 0);          /* no given group */
    surface_tuner_show(SURFACE_TUNER_GROUPS, 0);
    assert(tuner->shown.changes == changes);
    surface_tuner_show(SURFACE_TUNER_WORLD, 0);
    turns(40);
    assert(rad->group == SURFACE_TUNER_SINGAPORE && strip("Singapore Sweden India ") && shows("Kiss92\nPop\n"));
    assert(!strcmp(rad->radio->name, "Radio Paradise") && tiku_scrollview_chosen(&rad->list) == -1);
    surface_tuner_show(SURFACE_TUNER_SINGAPORE, 0);
    surface_tuner_show(SURFACE_TUNER_SINGAPORE, 0);
    kept(KEPT_NAME, text, sizeof text);
    snprintf(expected, sizeof expected, "%d %s\nhide Singapore World", rad->radio->volume, rad->radio->url);
    assert(!strcmp(text, expected) && rad->group == SURFACE_TUNER_SWEDEN);

    tiku_workspace_close(desk, rad->window);
    restart();
    open_window();
    surface_tuner_show(SURFACE_TUNER_WORLD, 1);          /* before the kept ones are read */
    turns(40);
    assert(rad->group == SURFACE_TUNER_WORLD && !strcmp(rad->radio->name, "Radio Paradise"));
    assert(!surface_tuner_group(SURFACE_TUNER_SINGAPORE).shown && surface_tuner_group(SURFACE_TUNER_INDIA).shown);
    kept(KEPT_NAME, text, sizeof text);
    assert(strstr(text, "\nhide Singapore") && !strstr(text, "World"));

    /* One group has no strip; none has a hint. */
    surface_tuner_show(SURFACE_TUNER_SWEDEN, 0);
    surface_tuner_show(SURFACE_TUNER_INDIA, 0);
    turns(40);
    assert(strip("") && !rad->groups.h && rad->group == SURFACE_TUNER_WORLD && shows("Radio Paradise\nRock and more\n"));
    surface_tuner_show(SURFACE_TUNER_WORLD, 0);
    turns(40);
    assert(rad->group == -1 && surface_tuner_at() == -1 && list_speaks());
    surface_tuner_move(1, SURFACE_TUNER_WIDGET);
    assert(!strcmp(rad->radio->name, "Radio Paradise") && !surface_tuner_plays());
    press(rad->window, &rad->dialog, RAD_ADD);           /* refused for a group that is off */
    tiku_field_start(&rad->address, came(0).url);
    press(rad->window, &rad->dialog, RAD_SAVE);
    assert(rad->adding && shows("in the list already, under Singapore"));
    press(rad->window, &rad->dialog, RAD_CANCEL);
    for (int g = 1; g < SURFACE_TUNER_GROUPS; g++) surface_tuner_show(g, 1);
    kept(KEPT_NAME, text, sizeof text);
    assert(!strstr(text, "hide") && rad->groups.h);

    /* A radio that is set to none begins with a station that is shown. */
    tiku_workspace_close(desk, rad->window);
    surface_audio_home(path, sizeof path, KEPT_NAME);
    assert((f = fopen(path, "w")) != NULL && fputs("60 \nhide Singapore Nowhere\n", f) >= 0 && !fclose(f));
    restart();
    open_window();
    turns(40);
    assert(rad->group == SURFACE_TUNER_SWEDEN && !strcmp(rad->radio->name, "P4 Uppland"));
    surface_tuner_show(SURFACE_TUNER_SINGAPORE, 1);
    surface_tuner_tune(0, SURFACE_TUNER_WINDOW);
    turns(40);
}

int main(void)
{
    begin();
    test_given();
    test_groups();
    test_hidden();
    test_play();
    test_late();
    test_trouble();
    test_other_player();
    test_volume();
    test_own();
    test_file();
    tiku_workspace_close(desk, rad->window);
    turns(100);
    assert(!rad->window && !tuner->player && !world.open);
    restart();
    finish();
    puts("Radio: PASS");
    return 0;
}
