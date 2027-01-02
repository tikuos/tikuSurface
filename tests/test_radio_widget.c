/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_radio_widget.c - Radio widget tests
 *
 * Uses the widget by pointer and keys, alone and beside the program's window,
 * over made-up servers, a speaker and a job runner the test steps.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "../desktop/radio_tuner.c"
#include "../desktop/radio.c"
#include "../desktop/radio_widget.c"
#include "audio_fixture.h"
#include "radio_fixture.h"
#include <sys/stat.h>

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

static unsigned bar_damages, text_damages, whole_damages, window_damages;

void tiku_trk_builtin_damage(tiku_window_t *w, tiku_rect_t r)
{
    tiku_rect_t all = tiku_window_content(w);

    assert(w == rwg->window);
    if (!memcmp(&r, &rwg->bars, sizeof r)) bar_damages++;
    else if (!memcmp(&r, &rwg->text, sizeof r)) text_damages++;
    else if (!memcmp(&r, &all, sizeof r)) whole_damages++;
    else assert(0);
}

static void window_damage(tiku_window_t *w, tiku_rect_t r)
{
    (void)r;
    assert(w == rad->window);
    window_damages++;
}

/** @brief @p ms of desktop turns, with the network and the speaker running. */
static void turns(unsigned ms)
{
    for (unsigned i = 0; i < ms; i += 20) {
        now += 20000;
        world.clock += 20;
        spk_play(spk.rate / 50u);
        (void)surface_radio_step();
        surface_radio_widget_tick(now);
        surface_radio_tick(now);
        jobs();
    }
}

/** @brief The station @p i of those the radio comes with. */
static surface_tuner_station_t came(int i) { return surface_tuner_station(tuner->owns + i); }

#define GIVEN (surface_tuner_count() - tuner->owns)

/** @brief The place of the given station @p name among the given ones. */
static int place(const char *name)
{
    int i = 0;

    while (strcmp(came(i).name, name)) assert(++i < GIVEN);
    return i;
}

/** @brief The station in the row @p i of the list. */
static surface_tuner_station_t in_row(int i)
{
    return surface_tuner_station(surface_tuner_group(rwg->group).first + i);
}

static void open_widget(void)
{
    assert(surface_radio_widget_open(desk, (tiku_rect_t){0, 0, 1024, 560}, &dirty, NULL) == rwg->window);
    assert(rwg->window);
    paint();
}

static void open_window(void)
{
    assert(surface_radio_open(desk, (tiku_rect_t){400, 20, 600, 500}, &dirty, window_damage) && rad->window);
}

static int plays(void) { return rwg->radio->sound.state == SURFACE_AUDIO_PLAYING && spk.running; }

static void press_button(int id) { press(rwg->window, &rwg->dialog, id); }

/** @brief The next answers each send sound. */
static void stations(int n)
{
    fresh();
    for (int i = 0; i < n; i++) station(&answer[i], NULL, 12);
}

static void kept(char *out, size_t max)
{
    char path[256];

    turns(KEEP_US / 1000 + 100);
    surface_audio_home(path, sizeof path, KEPT_NAME);
    file_text(path, out, max);
}

static tiku_rect_t row(int i)
{
    tiku_rect_t rows, bar, r;

    tiku_scrollview_layout(&rwg->list, rwg->well, &rows, &bar);
    r = tiku_list_row_rect(&rwg->list.list, rows, i);
    assert(r.y >= rows.y && r.y + r.h <= rows.y + rows.h);
    return r;
}

/*---------------------------------------------------------------------------*/
/* TESTS                                                                     */
/*---------------------------------------------------------------------------*/

/** @brief Nothing of the radio is there before its first use, and Play goes
 *         to the kept station even before that was read. */
static void test_begin(void)
{
    surface_radio_widget_status_t st;
    char path[256];
    FILE *f;

    surface_radio_widget_tick(now);
    surface_radio_tick(now);
    surface_radio_widget_close();
    surface_radio_widget_status(&st);
    assert(!st.open && !st.playing && st.volume == -1 && !st.station[0] && !st.countries[0] && !tuner);

    surface_audio_home(path, sizeof path, "");
    assert(!mkdir(path, 0755));
    surface_audio_home(path, sizeof path, KEPT_NAME);
    assert((f = fopen(path, "w")) != NULL && fputs("35 http://stream.live.vc.bbcmedia.co.uk/bbc_world_service\n", f) >= 0 && !fclose(f));
    stations(1);
    open_widget();
    assert(shows("Radio\n") && !rwg->radio->name[0]);
    press_button(RWG_PLAY);
    assert(surface_tuner_plays() && !world.connections && shows("Radio\nConnecting...\n"));
    surface_radio_widget_status(&st);
    assert(!st.countries[0]);                   /* not known yet */
    turns(1500);
    assert(plays() && spk.volume == 35 && shows("BBC World Service\nNews\n"));
    surface_radio_widget_status(&st);
    assert(st.open && st.playing && st.volume == 35 && !strcmp(st.station, "BBC World Service"));
    assert(!strncmp(st.status, "MP3, ", 5) && !st.title[0]);
    assert(!strcmp(st.countries, "Singapore=1 Sweden=1 India=1 World=1"));
    press_button(RWG_PLAY);
    turns(100);
    assert(!plays() && !world.open && !rwg->radio->player);
    surface_radio_widget_status(&st);
    assert(!st.playing && !strcmp(st.status, "Off") && !keeps);
}

/** @brief The title and the bars are drawn alone; while the widget is
 *         hidden the sound goes on and the bars are not drawn. */
static void test_drawing(void)
{
    unsigned bars, whole;

    fresh();
    station(&answer[0], "Somebody - A song", 12);
    press_button(RWG_PLAY);
    turns(1500);
    assert(plays() && shows("BBC World Service\nSomebody - A song\n"));
    turns(300);
    bars = bar_damages;
    whole = whole_damages;
    turns(1000);
    assert(bar_damages - bars >= 11 && bar_damages - bars <= 14 && whole_damages == whole);
    rwg->window->hidden = 1;
    bars = bar_damages;
    turns(500);
    assert(plays() && bar_damages == bars);
    rwg->window->hidden = 0;
    for (int i = 0; i < 500 && strcmp(rwg->radio->air.title, "Second"); i++) turns(20);
    turns(40);
    assert(shows("BBC World Service\nSecond\n") && text_damages >= 1);
}

/** @brief The stations before and after, while the radio plays and while it
 *         is off; what is kept is written once the presses end. */
static void test_steps(void)
{
    char text[400], expected[400];
    unsigned before = keeps;

    stations(14);
    press_button(RWG_NEXT);
    assert(!strcmp(rwg->radio->name, "NPR") && rwg->lit == RWG_NEXT);
    turns(100);
    assert(rwg->lit == RWG_NEXT);
    turns(200);
    assert(!rwg->lit);
    turns(1200);
    assert(plays() && shows("NPR\n") && !strcmp(world.host, "npr-ice.streamguys1.com"));
    press_button(RWG_PREVIOUS);
    assert(!strcmp(rwg->radio->name, "BBC World Service"));
    press_button(RWG_PREVIOUS);                 /* the group's last comes before its first */
    assert(!strcmp(rwg->radio->name, came(GIVEN - 1).name));
    turns(1500);
    assert(plays() && world.open && strstr(world.request, "GET /asp-s "));
    press_button(RWG_PLAY);
    turns(1200);
    before = keeps;
    for (int i = 0; i < 3; i++) press_button(RWG_NEXT);
    assert(!strcmp(rwg->radio->name, "WNYC") && shows("WNYC\nNew York, talk\n"));
    turns(100);
    assert(!surface_tuner_plays() && !world.open && keeps == before);
    kept(text, sizeof text);
    snprintf(expected, sizeof expected, "35 %s\n", came(place("WNYC")).url);
    assert(!strcmp(text, expected) && keeps == before + 1);
}

/** @brief The list: shown by a tap on the station or its button, with the
 *         group of the radio's station, scrolled by a drag, and left by a
 *         choice. */
static void test_list(void)
{
    tiku_rect_t r;
    int top;

    stations(2);
    tap(rwg->window, rwg->text.x + 20, rwg->text.y + 10);
    assert(rwg->choosing && shows("World\n") && tiku_scrollview_chosen(&rwg->list) == 2);
    press_button(RWG_STATIONS);
    assert(!rwg->choosing && !surface_tuner_plays());
    press_button(RWG_STATIONS);
    assert(rwg->choosing && shows("BBC World Service\nNPR\n"));
    top = rwg->list.list.top;
    r = row(top + 3);
    point(rwg->window, TIKU_EVENT_POINTER_DOWN, r.x + 60, r.y + 10);
    point(rwg->window, TIKU_EVENT_POINTER_MOVE, r.x + 60, r.y - 40);
    point(rwg->window, TIKU_EVENT_POINTER_MOVE, r.x + 60, r.y - 60);
    point(rwg->window, TIKU_EVENT_POINTER_UP, r.x + 60, r.y - 60);
    assert(rwg->choosing && !surface_tuner_plays() && rwg->list.list.top > top);
    top = rwg->list.list.top;
    tap(rwg->window, rwg->text.x + 20, rwg->text.y + 10);
    assert(rwg->choosing && rwg->group == -1);  /* the title, which leads to the groups */
    rwg_list(SURFACE_TUNER_WORLD);
    top = rwg->list.list.top;
    r = row(top + 1);                           /* ends on the next row, and plays none */
    point(rwg->window, TIKU_EVENT_POINTER_DOWN, r.x + 60, r.y + r.h - 2);
    point(rwg->window, TIKU_EVENT_POINTER_UP, r.x + 60, r.y + r.h + 2);
    assert(rwg->choosing && !surface_tuner_plays());
    r = row(rwg->list.list.top + 1);
    tap(rwg->window, r.x + 60, r.y + r.h / 2);
    assert(!rwg->choosing && surface_tuner_plays());
    assert(!strcmp(rwg->radio->url, in_row(rwg->list.list.top + 1).url));
    turns(1500);
    assert(plays());
    press_button(RWG_STATIONS);
    r = row(tiku_scrollview_chosen(&rwg->list));    /* the one that plays is in view */
    assert(!strcmp(in_row(tiku_scrollview_chosen(&rwg->list)).url, rwg->radio->url));
    press_button(RWG_STATIONS);
    assert(plays());
}

static void tap_row(int i)
{
    tiku_rect_t r = row(i);

    tap(rwg->window, r.x + 60, r.y + r.h / 2);
}

/** @brief Whether the widget shows the groups @p names and their counts. */
static int groups(const char *names)
{
    char text[200] = "Stations\n", name[20];
    int n;

    for (; sscanf(names, "%19s%n", name, &n) == 1; names += n)
        for (int g = 0; g < SURFACE_TUNER_GROUPS; g++)
            if (!strcmp(surface_tuner_group(g).name, name))
                sprintf(text + strlen(text), "%s\n%d\n", name, surface_tuner_group(g).count);
    return shows(text);
}

/** @brief The list's title leads to the groups, and a group to its stations;
 *         the buttons stay in the group. */
static void test_groups(void)
{
    surface_radio_widget_status_t st;

    surface_tuner_stop();
    stations(3);
    press_button(RWG_STATIONS);
    assert(rwg->group == SURFACE_TUNER_WORLD);
    press_button(RWG_GROUPS);
    assert(rwg->choosing && rwg->group == -1 && !surface_tuner_plays());
    assert(groups("Singapore Sweden India World") && tiku_scrollview_chosen(&rwg->list) == 3);
    for (int i = 0; i < rwg->dialog.count; i++) assert(rwg->dialog.control[i].id != RWG_GROUPS);
    tap_row(1);
    assert(rwg->choosing && rwg->group == SURFACE_TUNER_SWEDEN && !surface_tuner_plays());
    assert(shows("Sweden\nP4 Uppland\nStudentradion 98,9\n") && tiku_scrollview_chosen(&rwg->list) == -1);
    tap_row(0);
    turns(1500);
    assert(!rwg->choosing && plays() && shows("P4 Uppland\nUppsala, news and music\n"));
    press_button(RWG_PREVIOUS);
    assert(!strcmp(rwg->radio->name, "Radio Gällivare"));
    press_button(RWG_NEXT);
    assert(!strcmp(rwg->radio->name, "P4 Uppland"));
    turns(1500);

    /* A group that is switched off while its stations are listed. */
    press_button(RWG_STATIONS);
    assert(rwg->group == SURFACE_TUNER_SWEDEN);
    surface_radio_widget_country("sweden=0");
    turns(40);
    assert(rwg->choosing && rwg->group == SURFACE_TUNER_SINGAPORE && shows("Singapore\nKiss92\n") && plays());
    surface_radio_widget_status(&st);
    assert(!strcmp(st.countries, "Singapore=1 Sweden=0 India=1 World=1") && !strcmp(st.station, "P4 Uppland"));
    press_button(RWG_GROUPS);
    assert(groups("Singapore India World") && rwg->list.list.count == 3);
    tap_row(1);
    assert(rwg->group == SURFACE_TUNER_INDIA);
    press_button(RWG_GROUPS);
    surface_radio_widget_country("India=0");
    turns(40);
    assert(rwg->list.list.count == 2 && groups("Singapore World"));
    surface_radio_widget_country("Norway=0");
    surface_radio_widget_country("World");
    surface_radio_widget_country("Worl=0");
    surface_radio_widget_country("=0");
    surface_radio_widget_country("World=0");
    press_button(RWG_STATIONS);
    press_button(RWG_NEXT);                      /* to the first that is shown */
    assert(!strcmp(rwg->radio->name, "Kiss92"));
    press_button(RWG_STATIONS);                  /* one group needs no way back */
    assert(shows("Singapore\nKiss92\n"));
    for (int i = 0; i < rwg->dialog.count; i++) assert(rwg->dialog.control[i].id != RWG_GROUPS);
    surface_radio_widget_country("Singapore=0");
    turns(40);
    assert(rwg->choosing && shows("Stations\n") && !rwg->list.list.count);
    for (int g = 1; g < SURFACE_TUNER_GROUPS; g++) surface_tuner_show(g, 1);
    turns(40);
    assert(rwg->list.list.count == 4);
    press_button(RWG_STATIONS);
    surface_tuner_stop();
    turns(100);
    stations(1);
    surface_radio_widget_station("BBC World Service");
    press_button(RWG_PLAY);
    turns(1500);
    assert(plays());
}

/** @brief A drag on the track is the volume's, in both windows; any other
 *         moves the widget. */
static void test_volume(void)
{
    tiku_rect_t frame = rwg->window->frame, line = rwg->loud_line;
    char text[400];

    open_window();
    turns(40);
    point(rwg->window, TIKU_EVENT_POINTER_DOWN, line.x + line.w / 2, line.y + 4);
    assert(spk.volume >= 48 && spk.volume <= 52);
    point(rwg->window, TIKU_EVENT_POINTER_MOVE, line.x + line.w + 90, line.y + 90);
    point(rwg->window, TIKU_EVENT_POINTER_UP, line.x + line.w + 90, line.y + 90);
    assert(spk.volume == 100 && !memcmp(&frame, &rwg->window->frame, sizeof frame));
    turns(40);
    assert(rad->volume.value == 100);
    type_key(rad->window, '-');
    turns(40);
    assert(spk.volume == 95 && rwg->volume.value == 95);
    type_key(rwg->window, '-');
    assert(spk.volume == 90);
    /* A drag ends with the window's focus, too. */
    point(rwg->window, TIKU_EVENT_POINTER_DOWN, line.x + line.w / 2, line.y + 4);
    point(rwg->window, TIKU_EVENT_DEACTIVATED, 0, 0);
    surface_tuner_volume(90);
    point(rwg->window, TIKU_EVENT_POINTER_MOVE, line.x + 20, line.y + 4);
    assert(spk.volume == 90);
    kept(text, sizeof text);
    assert(!strncmp(text, "90 http", 7));

    point(rwg->window, TIKU_EVENT_POINTER_DOWN, rwg->text.x + 20, rwg->text.y + 10);
    point(rwg->window, TIKU_EVENT_POINTER_MOVE, rwg->text.x + 60, rwg->text.y + 30);
    point(rwg->window, TIKU_EVENT_POINTER_MOVE, rwg->text.x + 70, rwg->text.y + 40);
    point(rwg->window, TIKU_EVENT_POINTER_UP, rwg->text.x + 70, rwg->text.y + 40);
    assert(rwg->window->frame.x > frame.x && rwg->window->frame.y > frame.y && !rwg->choosing && plays());
}

/** @brief One radio in two windows: what one started goes on when the other
 *         closes, and ends with its own. */
static void test_together(void)
{
    stations(6);
    press_button(RWG_NEXT);                      /* the widget's from here on */
    turns(1500);
    assert(plays() && chosen() == surface_tuner_find(rwg->radio->url));
    tiku_workspace_close(desk, rad->window);
    turns(200);
    assert(!rad->window && plays());
    open_window();
    turns(40);
    assert(plays() && shows(rwg->radio->name));
    surface_tuner_play(place("Radio Paradise"), SURFACE_TUNER_WINDOW);
    turns(1500);
    assert(plays() && shows("Radio Paradise\nRock and more\n"));
    surface_radio_widget_close();
    turns(200);
    assert(!rwg->window && plays());
    open_widget();
    tiku_workspace_close(desk, rad->window);
    turns(200);
    assert(!plays() && !world.open && shows("Radio Paradise\nRock and more\n"));
    press_button(RWG_PLAY);
    turns(1500);
    assert(plays());
    surface_radio_widget_close();
    turns(200);
    assert(!world.open && !spk.running && !surface_tuner_plays());
    open_widget();
}

/** @brief A station that answers with an error says so, and the next one is
 *         played; another program's sound ends the radio. */
static void test_trouble(void)
{
    surface_audio_player_t *song;

    stations(2);
    answer[0].n = 0;
    answers(&answer[0], "HTTP/1.0 404 Not Found\r\n\r\n");
    press_button(RWG_PLAY);
    turns(1000);
    assert(!surface_tuner_plays() && rwg->radio->air.why[0] && shows(rwg->radio->air.why));
    press_button(RWG_NEXT);
    turns(1500);
    assert(plays() && !strcmp(rwg->radio->name, "FIP"));
    song = surface_audio_player_file(AUDIO_DATA "/ladder.ogg", 1, 50);
    for (int i = 0; i < 20; i++) {
        surface_audio_player_tick(song, now);
        turns(20);
    }
    assert(!surface_tuner_plays() && !world.open && spk.running && shows("FIP\nParis"));
    surface_audio_player_close(song);
    jobs();
}

/** @brief What the widget's files write. */
static void test_files(void)
{
    stations(4);
    surface_radio_widget_station("radio swiss JAZZ");
    assert(!strcmp(rwg->radio->name, "Radio Swiss Jazz") && !surface_tuner_plays());
    surface_radio_widget_station("No such station");
    surface_radio_widget_station("0");
    surface_radio_widget_station("999");
    assert(!strcmp(rwg->radio->name, "Radio Swiss Jazz"));
    surface_radio_widget_play(1);
    turns(1500);
    assert(plays() && world.connections == 1);
    surface_radio_widget_play(1);
    turns(100);
    assert(world.connections == 1);
    surface_radio_widget_station("4");
    assert(surface_tuner_plays() && !strcmp(rwg->radio->name, came(3).name));
    surface_radio_widget_volume(20);
    assert(rwg->radio->volume == 20);
    surface_radio_widget_play(0);
    assert(!surface_tuner_plays());
}

/** @brief The names of the radio's own stations fit at the P4X's text size,
 *         which is 4/3 of this one; a name is bold where that fits. */
static void test_names(void)
{
    unsigned bold, wide = 0;

    assert(rwg->bars.x + rwg->bars.w < rwg->text.x);
    for (int i = 0; i < GIVEN; i++)
        if (tiku_text_width(tiku_font_plain(), came(i).name) * 4 > rwg->text.w * 3) {
            fprintf(stderr, "Too wide: %s\n", came(i).name);
            wide++;
        }
    assert(!wide);
    surface_radio_widget_station("BBC World Service");
    paint();
    bold = bold_lines;
    assert(surface_tuner_add("The long name of a station far away", "http://long.example/live"));
    surface_radio_widget_station("The long name of a station far away");
    assert(shows("The long name of a station far away\n") && bold_lines + 1 == bold);
    surface_tuner_remove(0);
    surface_radio_widget_station("BBC World Service");
}

/** @brief Keys of the widget, and a list of the user's that is longer than
 *         the one the radio comes with. */
static void test_keys(void)
{
    stations(3);
    type_key(rwg->window, ' ');
    assert(surface_tuner_plays());
    type_key(rwg->window, 'n');
    assert(!strcmp(rwg->radio->name, "NPR"));
    type_key(rwg->window, 'p');
    assert(!strcmp(rwg->radio->name, "BBC World Service"));
    type_key(rwg->window, ' ');
    assert(!surface_tuner_plays());
    press_button(RWG_STATIONS);
    type_key(rwg->window, TIKU_KEY_ESCAPE);
    assert(!rwg->choosing);
    press_button(RWG_STATIONS);
    type_key(rwg->window, TIKU_KEY_DOWN);
    assert(rwg->choosing && !surface_tuner_plays() && !strcmp(in_row(tiku_scrollview_chosen(&rwg->list)).name, "NPR"));
    type_key(rwg->window, TIKU_KEY_RETURN);
    assert(!rwg->choosing && surface_tuner_plays() && !strcmp(rwg->radio->name, "NPR"));
    surface_tuner_stop();
    press_button(RWG_STATIONS);
    assert(surface_tuner_add("Mine", "http://mine.example/live"));
    turns(40);
    press_button(RWG_GROUPS);
    assert(rwg->list.list.count == 5 && groups("Singapore Sweden India World"));    /* scrolled to World */
    type_key(rwg->window, TIKU_KEY_HOME);
    assert(groups("Yours Singapore Sweden India"));
    surface_tuner_tune(0, SURFACE_TUNER_WIDGET);
    surface_tuner_remove(0);                     /* the station the radio is set to */
    press_button(RWG_STATIONS);
    assert(shows("Mine\nAdded by you\n"));
    press_button(RWG_NEXT);
    assert(!strcmp(rwg->radio->name, "Kiss92"));
}

static void restart(void)
{
    surface_radio_widget_close();
    turns(1200);
    assert(!rwg->window && !tuner->player && !world.open);
    free(tuner->others);
    free(tuner);
    tuner = NULL;
}

/** @brief What is chosen before the kept settings were read stands, the
 *         rest is taken from them, and nothing is written over them. */
static void test_early(void)
{
    char text[400], expected[400];
    unsigned before;

    surface_tuner_tune(place("FIP"), SURFACE_TUNER_WIDGET);
    surface_tuner_volume(44);
    surface_tuner_show(SURFACE_TUNER_INDIA, 0);
    kept(text, sizeof text);
    for (int choice = 0; choice < 2; choice++) {
        restart();
        before = keeps;
        open_widget();
        if (choice) surface_radio_widget_station("5");
        else surface_radio_widget_volume(70);
        for (int i = 0; i < 100; i++) surface_tuner_tick(now += 20000);
        assert(keeps == before);
        jobs();
        assert(rwg->radio->volume == 70 && !strcmp(rwg->radio->name, choice ? came(4).name : "FIP"));
        kept(text, sizeof text);
        snprintf(expected, sizeof expected, "70 %s\nhide India", came(choice ? 4 : place("FIP")).url);
        assert(!strcmp(text, expected) && keeps == before + 1);
    }
}

int main(void)
{
    begin();
    test_begin();
    test_drawing();
    test_steps();
    test_list();
    test_groups();
    test_volume();
    test_together();
    test_trouble();
    test_files();
    test_names();
    test_keys();
    tiku_workspace_close(desk, rad->window);
    test_early();
    restart();
    free(rad);
    free(rwg);
    finish();
    puts("Radio widget: PASS");
    return 0;
}
