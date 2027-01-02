/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_volume.c - System volume tests
 *
 * Uses the panel by pointer and keys over a speaker that follows the
 * kernel's rules, with a record of the store and a job runner the test steps.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "../desktop/volume.c"
#include "audio_fixture.h"

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

static unsigned damages;
static int icon_shows = 1;
static char artwork[64];        /* the names of the icons, each once */

int tiku_icons_add(const char *name, const void *data, size_t len)
{
    size_t n = strlen(artwork);

    assert(len > 4 && !memcmp(data, "ncif", 4) && !strstr(artwork, name));
    snprintf(artwork + n, sizeof artwork - n, "%s ", name);
    return 0;
}

void tiku_trk_builtin_damage(tiku_window_t *w, tiku_rect_t r)
{
    tiku_rect_t all = tiku_window_content(w);

    assert(w == panel->window && !memcmp(&r, &all, sizeof r));
    damages++;
}

int tiku_trk_builtin_shell_tray_panel(tiku_window_t *w, const char *id)
{
    assert(w && !strcmp(id, "volume"));
    return icon_shows;
}

static const char *painted;     /* the icon on the panel's button */

int tiku_icon_paint(tiku_surface_t *s, const char *name, int x, int y, int size)
{
    (void)s;
    assert(tiku_rect_contains(panel->dialog.control[0].rect, x, y) && size == VOL_ICON);
    painted = name;
    return 1;
}

static void turns(unsigned ms)
{
    for (unsigned i = 0; i < ms; i += 20) surface_volume_tick(now += 20000);
    jobs();
}

/** @brief The start of the desktop over a record of @p text, NULL for none. */
static void start(const char *text)
{
    memset(&vol, 0, sizeof vol);
    vol.percent = 100;
    spk.master = 100;
    record.there = text != NULL;
    snprintf(record.text, sizeof record.text, "%s", text ? text : "");
    record.writes = 0;
    surface_volume_load();
}

static int icon_is(const char *name, const char *says)
{
    char tip[24] = "";
    const char *icon = surface_volume_icon(tip, sizeof tip);

    return icon && !strcmp(icon, name) && !strcmp(tip, says) && strstr(artwork, name);
}

static tiku_window_t *open_panel(void)
{
    tiku_rect_t none = {0, 0, 0, 0};

    return surface_volume_open(desk, none, &dirty, NULL);
}

static void button(void) { press(panel->window, &panel->dialog, VOL_MUTE); }

/*---------------------------------------------------------------------------*/
/* TESTS                                                                     */
/*---------------------------------------------------------------------------*/

static void loading(void)
{
    static const char *const bad[] = {"", "x", "50", "101 0", "-1 0"};

    spk.absent = 1;
    start("40 0\n");
    turns(1100);
    assert(surface_volume_icon((char[24]){0}, 24) == NULL && !open_panel());
    spk.absent = 0;

    start(NULL);
    assert(spk.master == 100 && icon_is("volume_high", "Volume 100%"));
    start("40 0\n");
    assert(spk.master == 40 && icon_is("volume_low", "Volume 40%"));
    start("50 0\n");
    assert(spk.master == 50 && icon_is("volume_high", "Volume 50%"));
    start("40 1\n");
    assert(spk.master == 0 && icon_is("volume_off", "Volume off"));
    surface_volume_mute(0);
    assert(spk.master == 40);
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        start(bad[i]);
        assert(spk.master == 100 && vol.percent == 100 && !vol.unsaved && icon_is("volume_high", "Volume 100%"));
    }
    turns(3000);
    assert(record.writes == 0);
}

static void by_hand(void)
{
    tiku_rect_t t;
    tiku_window_t *w;

    start("60 0\n");
    icon_shows = 0;
    assert(!open_panel() && !panel && tiku_workspace_count(desk) == 0);
    icon_shows = 1;
    w = open_panel();
    assert(w && open_panel() == w && tiku_workspace_count(desk) == 1 && shows("60%") &&
           panel->slider.value == 60);

    button();
    assert(spk.master == 0 && shows("Off") && panel->slider.value == 0 && !strcmp(painted, "volume_off"));
    button();
    assert(spk.master == 60 && shows("60%") && panel->slider.value == 60);

    /* A drag sets each volume it passes, and ends a mute. */
    button();
    paint();
    t = panel->track;
    point(w, TIKU_EVENT_POINTER_DOWN, t.x + t.w / 2, t.y + 5);
    assert(spk.master == 50);
    point(w, TIKU_EVENT_POINTER_MOVE, t.x + t.w * 3 / 4, t.y - 40);
    assert(spk.master > 70 && spk.master < 90 && !vol.muted);
    point(w, TIKU_EVENT_POINTER_MOVE, t.x - 300, t.y);
    assert(spk.master == 0 && shows("Off"));
    point(w, TIKU_EVENT_POINTER_MOVE, t.x + 900, t.y);
    point(w, TIKU_EVENT_POINTER_UP, t.x + 900, t.y);
    assert(spk.master == 100 && shows("100%"));
    point(w, TIKU_EVENT_POINTER_MOVE, t.x, t.y);
    assert(spk.master == 100);

    /* Sound comes back from a volume of 0 as well. */
    tap(w, t.x, t.y + 5);
    assert(spk.master == 0);
    button();
    assert(spk.master == VOL_AGAIN && shows("30%"));

    type_key(w, TIKU_KEY_RIGHT);
    type_key(w, '+');
    assert(spk.master == 40);
    type_key(w, TIKU_KEY_LEFT);
    assert(spk.master == 35);
    type_key(w, 'm');
    assert(spk.master == 0);
    type_key(w, TIKU_KEY_DOWN);
    assert(spk.master == 0);
    type_key(w, TIKU_KEY_UP);
    assert(spk.master == 5);
    surface_volume_set(98);
    type_key(w, TIKU_KEY_UP);
    assert(spk.master == 100 && shows("100%"));
    tiku_workspace_close(desk, w);
    assert(!panel);
}

static void saving(void)
{
    start("60 0\n");
    for (int i = 0; i < 40; i++) {
        surface_volume_set(20 + i);
        turns(100);
    }
    assert(record.writes == 0);
    turns(1100);
    assert(record.writes == 1 && !strcmp(record.text, "59 0\n"));
    surface_volume_mute(1);
    turns(5000);
    assert(record.writes == 2 && !strcmp(record.text, "59 1\n"));
}

static void from_elsewhere(void)
{
    tiku_window_t *w;

    start("60 0\n");
    w = open_panel();
    damages = 0;
    turns(3000);
    assert(w && damages == 0 && record.writes == 0);
    spk.master = 20;
    turns(1100);
    assert(damages == 1 && shows("20%") && icon_is("volume_low", "Volume 20%"));
    turns(1100);
    assert(record.writes == 1 && !strcmp(record.text, "20 0\n"));
    spk.master = 0;
    turns(1100);
    assert(shows("Off") && icon_is("volume_off", "Volume off"));
    button();
    assert(spk.master == 20);
    tiku_workspace_close(desk, w);

    /* The volume of a program is left alone. */
    assert(spk.volume == 70);
}

int main(void)
{
    begin();
    loading();
    by_hand();
    saving();
    from_elsewhere();
    turns(1100);
    finish();
    printf("System volume: PASS\n");
    return 0;
}
