#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# states.py - The states tikusurface-screens captures
#
# Puts the desktop of a board in each state of the suite, captures the panel
# and compares it with the state's reference.
#
# SPDX-License-Identifier: Apache-2.0

"""The states of tikusurface-screens and their comparison.

Each state starts from one scene: fixed settings, Forecast filled from the
fixture, Weather at a fixed place, the other widgets parked under the
Deskbar and the program windows minimized.  A guard puts the desktop back.
"""
import hashlib
import json
from pathlib import Path

from . import driver, programs, run, screens, timing
from .programs import CheckFailed, windows

SUITE = 'tikusurface-screens'
REFERENCES = Path(__file__).resolve().parent / 'references'

DESKBAR_CLOCK = '/surface/deskbar/clock'
DESKBAR_EDGE = '/surface/deskbar/edge'
WALLPAPER = '/surface/wallpaper'
MOTION = '/surface/prefs/reduce_motion'
TIMEZONE = '/surface/settings/timezone'
MOUSE_SPEED = '/surface/mouse/speed'
CURSOR_SIZE = '/surface/mouse/cursor_size'
TOUCH_MAGNIFIER = '/surface/touch_magnifier'
GLOBAL_MENU = '/surface/prefs/global_menubar'
ICON_SIZE = '/surface/prefs/icon_size'
CALENDAR_OPEN = '/surface/widgets/calendar/open'
CALENDAR_DATE = '/surface/widgets/calendar/date'
KEYBOARD = '/surface/keyboard'
PAIRED = '/sys/keyboard-paired'
TIMING = '/surface/timing'

# What a guard saves for a state, and the values every state runs under.
# The wallpaper is restored last: the settings before it repaint the desktop.
SETTINGS = (run.WEATHER_LOCATION, run.WEATHER_OPEN, run.HOURLY_OPEN, run.FONT_SIZE,
            run.AUTO_SNAP, run.SNAP_ON_RELEASE, run.THEME, DESKBAR_EDGE, DESKBAR_CLOCK,
            MOTION, TIMEZONE, run.WEATHER_UNIT, MOUSE_SPEED, CURSOR_SIZE, TOUCH_MAGNIFIER,
            GLOBAL_MENU, ICON_SIZE, programs.CLOCK_MODE, programs.CLOCK_SECONDS,
            programs.CLOCK_OPEN, CALENDAR_DATE, CALENDAR_OPEN, WALLPAPER)
PRIVATE = (*run.PRIVATE, TIMEZONE)
FIXED = ((run.THEME, 'light'), (run.FONT_SIZE, '16'), (run.HOURLY_OPEN, '1'),
         (run.AUTO_SNAP, '0'), (run.SNAP_ON_RELEASE, '0'), (DESKBAR_EDGE, 'right'),
         (DESKBAR_CLOCK, '0'), (MOTION, '1'), (TIMEZONE, 'UTC'), (run.WEATHER_UNIT, 'C'),
         (MOUSE_SPEED, '100'), (CURSOR_SIZE, '16'), (TOUCH_MAGNIFIER, '1'),
         (GLOBAL_MENU, '1'), (ICON_SIZE, '32'))
# The wallpaper value that leaves the desktop one colour.
PLAIN = 'none'
WALLPAPER_DEADLINE = 10.0

# Seconds a widget may take to show, in the node, a setting written to it.
WIDGET_DEADLINE = 3.0

# Seconds without a new frame before a capture, and the longest wait for
# them: a caret that blinks never leaves the desktop that long without one.
QUIET, SETTLE = 0.5, 4.0
# Seconds a widget may keep the focus a press gave it.
FOCUS_DEADLINE = 6.0
READER_DEADLINE = 15.0
KEYBOARD_DEADLINE = 2.0

EDITOR, EDITOR_TITLE = 'org.tikuos.edit', 'Edit'
# The held drag of run.snap_drags(): Weather starts DRAG_START right of the
# left margin and is held DRAG_TRAVEL from there, within the reach of the
# margin's guide.
DRAG_START, DRAG_TRAVEL = 47, (-40, 0)

# The colour of the left-out pixels in a reference picture.
BLANK = 0xf81f

# Where each state puts things on a board's panel, and what it leaves out.
#   wallpaper  the picture of the ``rest`` state
#   deskbar    the corner and the width of the Deskbar at the right edge
#   strip      left out of every state: the Deskbar's tray and window list,
#              which show the network and the programs of the board's user,
#              and the parked widgets
#   shadow     the columns left of the strip the shadow of a parked widget
#              reaches; left out with the strip
#   trash      left out of every state: the Trash icon, which shows whether
#              the Trash holds files
#   empty      a point of the desktop no window of a state covers; a tap
#              there clears a selection and closes a menu
#   weather    the corner of the Weather widget
#   updated    the time of the last fetch, from the corner of Weather in
#              Forecast
#   program, reader   the corners of two of the program windows
#   editor     the frame the desktop fits the editor to above the touch
#              keyboard, from a window put at its corner
#   caret      the caret of the editor, from the corner of its window
#   apps       for each program of APPS, the corner its window is put at and
#              the rectangles its state leaves out, from that corner
#   widget     the corner a widget of WIDGETS is put at
#   widgets    for each of them, the rectangles its state leaves out, from
#              that corner
LAYOUTS = {
    'p4x_function_ev': {
        'wallpaper': '/system/wallpapers/dune.jpg',
        'deskbar': (856, 21, 168),
        'strip': (834, 62, 190, 538),
        'shadow': 10,
        'trash': (147, 21, 49, 54),
        'empty': (700, 560),
        'weather': (159, 96),
        'updated': (147, 84, 120, 14),
        'program': (290, 140),
        'reader': (2, 40),
        'editor': (240, 21, 570, 379),
        'caret': (36, 56, 12, 30),
        'apps': {
            # The list of programs, which holds the files of the board's
            # user, and its count.
            'basic-launcher': ((200, 30), ((16, 67, 400, 166), (296, 40, 122, 24))),
            'browser': ((2, 78), ()),
            # The time and the date, the map with its day and night, the
            # time in the zone's row.
            'datetime-prefs': ((200, 30), ((18, 43, 576, 27), (18, 70, 470, 36),
                                          (16, 118, 580, 231), (396, 364, 92, 24))),
            # The count and the list of the widgets its user has open.
            'widgets-prefs': ((200, 30), ((498, 42, 96, 24), (16, 174, 196, 268))),
            'mouse-prefs': ((200, 30), ()),
            'touch-prefs': ((200, 30), ()),
            'image': ((2, 23), ()),
            # The counts of the heading, the state of each process, the
            # figures of the selected one.
            'task-manager': ((200, 30), ((12, 36, 300, 24), (170, 92, 75, 254),
                                        (254, 66, 360, 250))),
            # The ID of the node and the counts of the tree.
            'vfs-explorer': ((2, 78), ((306, 183, 430, 22), (8, 448, 300, 20))),
            # The moving bodies and the frame rate.
            'orbit': ((200, 30), ((12, 37, 292, 123), (144, 166, 80, 22))),
            'magnify': ((200, 30), ()),
        },
        'widget': (300, 120),
        'widgets': {
            # The time and the date.
            'clock': ((12, 37, 206, 66),),
            'calendar': (),
            'pomodoro': (),
            'timer': (),
            'stopwatch': (),
            'sketch': (),
        },
    },
}
# The EK-RA8P1 has the P4X's panel size, Deskbar and program windows.  Its
# image has no fixture source to fill Weather from and no wallpaper file:
# ``weather`` and ``wallpaper`` are None, and a scene parks Weather with the
# other widgets.
LAYOUTS['ra8p1'] = {
    **LAYOUTS['p4x_function_ev'], 'wallpaper': None, 'weather': None,
    'apps': {
        **LAYOUTS['p4x_function_ev']['apps'],
        # The count, and the list of the widgets with the pane of the
        # selected one, whose fields hold the settings of the board's user:
        # as far as the window's edge, which a line of the pane reaches.
        'widgets-prefs': ((200, 30), ((498, 42, 96, 24), (16, 174, 586, 268))),
        # The counts of the heading, the rows of the processes, which name
        # the package program that ran last, the figures of the selected one.
        'task-manager': ((200, 30), ((12, 36, 300, 24), (16, 92, 229, 254),
                                    (254, 66, 360, 250))),
    },
}
# The S31 Korvo-1's panel is 800 by 480 and its Deskbar 134 wide.  Its image
# has no fixture source and no wallpaper file, and lists neither TikuBrowser
# nor the Task Manager.  A program whose window fits between the Trash and
# the Deskbar is at the P4X's corner.  Date & Time and the Widgets settings
# are too wide for that and start left of the Trash, whose rectangle is left
# out of their title bars.  TikuImage and the VFS Explorer are wider than the
# room left of the Deskbar, and the Widgets settings and the VFS Explorer
# taller than the panel below the menu bar: the capture has the part of each
# the panel shows.  The Deskbar's menu opens from 466,62, 188 wide: the
# empty point is left of it and of each window that is open when the point
# is tapped.
_S31_CORNERS = {'datetime-prefs': (20, 21), 'widgets-prefs': (20, 21), 'image': (2, 23),
                'vfs-explorer': (2, 21)}
LAYOUTS['esp32s31_korvo1'] = {
    'wallpaper': None, 'weather': None,
    'deskbar': (666, 21, 134),
    'strip': (644, 62, 156, 418),
    'shadow': 10,
    'trash': (147, 21, 49, 54),
    'empty': (100, 300),
    'apps': {
        name: (_S31_CORNERS.get(name, (200, 30)),
               LAYOUTS['ra8p1' if name == 'widgets-prefs' else 'p4x_function_ev']['apps'][name][1])
        for name in ('basic-launcher', 'datetime-prefs', 'widgets-prefs', 'mouse-prefs',
                     'touch-prefs', 'image', 'vfs-explorer', 'orbit', 'magnify')},
    'widget': (200, 100),
    'widgets': {name: LAYOUTS['p4x_function_ev']['widgets'][name]
                for name in ('clock', 'calendar')},
}
# The programs with a state of their own, ``app-<name>``, in the order of
# the states.
APPS = ('basic-launcher', 'browser', 'datetime-prefs', 'widgets-prefs', 'mouse-prefs',
        'touch-prefs', 'image', 'task-manager', 'vfs-explorer', 'orbit', 'magnify')
# The other programs of programs.PROGRAMS, and why each has none.
UNPICTURED = {
    'calculator': 'the state window shows it',
    'org.tikuos.edit': 'the state keyboard shows it',
    'news': 'the state news shows it',
    'network-prefs': 'it lists the Wi-Fi networks in range of the board',
    'bluetooth-prefs': 'it lists the devices in range of the board',
    'data-sources-prefs': 'it shows the place of the weather of the board\'s user',
}
# The Deskbar's menu button, from the Deskbar's corner.
MENU_BUTTON = (84, 22)


class NotTaken(CheckFailed):
    """The board cannot show a state, for a reason outside the image."""


class Scene:
    """What a state starts from: the board's layout, its screen size, its
    profile and the Weather widget's row, None where the layout has no
    Weather."""

    def __init__(self, layout, screen, profile, weather):
        self.layout, self.screen, self.profile, self.weather = layout, screen, profile, weather

    def masks(self, *more):
        """The rectangles every state leaves out, then those of ``more``
        that are not None."""
        x, y, w, h = self.layout['strip']
        shadow = self.layout['shadow']
        return [[x - shadow, y, w + shadow, h], list(self.layout['trash']),
                *(mask for mask in more if mask is not None)]

    def updated(self, frame=None):
        """The time of the last fetch in Weather at ``frame``, or where the
        scene put it; None in a scene without Weather."""
        if self.weather is None:
            return None
        x, y = (frame or self.weather['frame'])[:2]
        dx, dy, w, h = self.layout['updated']
        return [x + dx, y + dy, w, h]


def _frame(drv, wid):
    rows = [row for row in windows(drv) if row['id'] == wid]
    return rows[0]['frame'] if rows else None


def _place(drv, wid, corner, what):
    """Move window ``wid`` to ``corner`` at its size and return the frame."""
    frame = _frame(drv, wid)
    if frame is None:
        raise CheckFailed(f'{what} is not in {programs.WINDOWS}')
    target = (*corner, *frame[2:])
    drv.write(f'/surface/windows/{wid}/frame', ','.join(str(value) for value in target))
    run._poll(drv, lambda: _frame(drv, wid), lambda now: now == target, run.LIST_DEADLINE,
              f'{what} at {target}')
    return target


def _unfocused(drv):
    """Wait for no window to hold the focus: a focused widget shows its tab."""
    run._poll(drv, lambda: [row['title'] for row in windows(drv) if row['focused']],
              lambda focused: not focused, FOCUS_DEADLINE, 'no focused window')


def _frames(drv):
    fields = run._pairs(drv, TIMING)
    if 'frame_count' not in fields:
        raise driver.RecordError(f'{TIMING} has no frame_count')
    return fields['frame_count']


def settle(drv):
    """Return once the desktop has drawn no frame for QUIET seconds, or
    after SETTLE seconds."""
    end = drv.clock() + SETTLE
    last = _frames(drv)
    while drv.clock() < end:
        drv.sleep(QUIET)
        now = _frames(drv)
        if now == last:
            return
        last = now


def _open(drv, program, title, deadline=programs.LAUNCH_DEADLINE):
    """Launch ``program`` and return the row of its one new window, which
    is focused and titled ``title``.  The guard closes the window."""
    known = {row['id'] for row in windows(drv)}
    drv.write(programs.LAUNCH, program)

    def opened():
        return [row for row in windows(drv) if row['id'] not in known and not row['widget']]
    return run._poll(drv, opened, lambda rows: len(rows) == 1 and rows[0]['focused']
                     and rows[0]['title'] == title, deadline,
                     f'one focused window titled {title!r} for {program}')[0]


def _clear(drv, guard, layout, screen):
    """Park the widgets other than Weather under the Deskbar and minimize
    the program windows; the guard puts the frames back and a deferred
    write shows each window again."""
    strip = layout['strip']
    shown = {row[0]: row[2] == '0' for row in drv.read_list(programs.WINDOWS, 7)}
    parked = []
    for row in windows(drv):
        wid = row['id']
        if row['hidden'] or not shown[wid]:
            continue
        if row['widget'] and (layout['weather'] is None or row['title'] != 'Weather'):
            _x, _y, w, h = row['frame']
            top = (layout['weather'] or layout['widget'])[1]
            drv.write(f'/surface/windows/{wid}/frame', f'{screen[0]},{top},{w},{h}')
            parked.append(wid)
        elif not row['widget']:
            guard.defer(f'show window {wid} again',
                        lambda wid=wid: drv.write(f'/surface/windows/{wid}/minimized', '0'))
            drv.write(f'/surface/windows/{wid}/minimized', '1')

    def left():
        rows = {row[0]: row for row in drv.read_list(programs.WINDOWS, 7)}
        return [wid for wid, was in shown.items() if wid in rows and (
            (wid in parked and int(rows[wid][3].split(',')[0]) < strip[0])
            or (was and rows[wid][5] == '0' and rows[wid][2] == '0'))]
    run._poll(drv, left, lambda ids: not ids, run.LIST_DEADLINE,
              'the other widgets parked under the Deskbar and the program windows minimized')


def scene(drv, guard, bundle, layout, screen, profile, wallpaper=PLAIN, theme='light'):
    """Put the desktop in the state every capture starts from and return
    its Scene.

    ``guard`` saves SETTINGS with PRIVATE private and has the package
    channel.  Fills Forecast from the fixture, writes FIXED with ``theme``
    as the theme, writes ``wallpaper``, clears the desktop as _clear() does, puts Weather at the
    layout's corner in its hourly size, taps the layout's empty point and
    waits for no focus.  Raises CheckFailed when
    the Deskbar is not where the layout has it.
    """
    if layout['weather'] is not None:
        run._fixture_weather(drv, guard, bundle)
    for path, value in FIXED:
        run._set(drv, path, theme if path == run.THEME else value, run.THEME_DEADLINE)
    run._set(drv, WALLPAPER, wallpaper, WALLPAPER_DEADLINE)
    deskbar = run._deskbar(drv)
    if deskbar[:3] != layout['deskbar']:
        raise CheckFailed(f'the Deskbar is at {deskbar}; the states are laid out for one at '
                          f'{layout["deskbar"][:2]}, {layout["deskbar"][2]} wide')
    _clear(drv, guard, layout, screen)
    weather = None
    if layout['weather'] is not None:
        weather = run._weather(drv)
        target = (*layout['weather'], *run.FORECAST_SIZES['1'])
        drv.write(f'/surface/windows/{weather["id"]}/frame', ','.join(str(v) for v in target))
        weather = run._poll(drv, lambda: run._widget(windows(drv), 'Weather'),
                            lambda row: bool(row) and row['frame'] == target, run.SNAP_SETTLE,
                            f'the Weather widget at {target}')
    guard.pointer('tap', *layout['empty'])
    _unfocused(drv)
    return Scene(layout, screen, profile, weather)


# The states.  Each takes the driver, the guard and the Scene, leaves the
# desktop as the state shows it and returns the rectangles to leave out.

def _rest(drv, guard, made):
    return made.masks(made.updated())


def _radar(drv, guard, made):
    guard.release(run.TILE_TAG)
    guard.defer('return Weather to Forecast', lambda: run._return_to_forecast(drv, guard))
    timing._open(drv, guard, made.weather, made.screen)
    _unfocused(drv)
    return made.masks()


def _window(drv, guard, made):
    title = {entry[0]: entry[1] for entry in programs.PROGRAMS[made.profile]}[timing.PROGRAM]
    row = _open(drv, timing.PROGRAM, title)
    frame = _place(drv, row['id'], made.layout['program'], title)
    if not run._overlap(frame, made.weather['frame']):
        raise CheckFailed(f'{title} at {frame} is not over Weather at {made.weather["frame"]}')
    return made.masks()


def _drag(drv, guard, made):
    wid = made.weather['id']
    margin = run._left_margin(drv, made.screen)
    start = _place(drv, wid, (margin + DRAG_START, made.weather['frame'][1]), 'Weather')
    run._set(drv, run.SNAP_ON_RELEASE, '1')
    run._drag(drv, guard, wid, DRAG_TRAVEL, made.screen)
    held = (start[0] + DRAG_TRAVEL[0], start[1] + DRAG_TRAVEL[1], *start[2:])
    run._poll(drv, lambda: _frame(drv, wid), lambda now: now == held, run.LIST_DEADLINE,
              f'Weather held at {held}')
    return made.masks(made.updated(held))


def _menu(drv, guard, made):
    x, y, _w = made.layout['deskbar']
    guard.defer('close the Deskbar menu', lambda: guard.pointer('tap', *made.layout['empty']))
    guard.pointer('tap', x + MENU_BUTTON[0], y + MENU_BUTTON[1])
    return made.masks(made.updated())


def keyboard_points(screen):
    """The centres of the button that opens the touch keyboard and of its
    Hide key on a ``screen``, as desktop/touch_keyboard.c lays them out:
    the button is the bottom right 64 x 48, the panel the bottom third, and
    Hide the last 5 of 58 units of the row below 81 % of the panel.  The
    button's centre lies on the Hide key of a keyboard that shows."""
    w, h = screen
    panel = h // 3
    left, top = w * 53 // 58, h - panel + panel * 81 // 100
    return (w - 32, h - 24), ((left + w) // 2, (top + h) // 2)


def _hide_keyboard(drv, guard, wid, screen):
    """Hide the touch keyboard by its Hide key, which saves the choice,
    with the editor ``wid`` focused so that the keyboard shows."""
    if drv.read_text(KEYBOARD).strip() != '1':
        drv.write(f'/surface/windows/{wid}/focused', '1')
        run._poll(drv, lambda: drv.read_text(KEYBOARD).strip(), lambda text: text == '1',
                  KEYBOARD_DEADLINE, 'the touch keyboard with the editor focused')
    guard.pointer('tap', *keyboard_points(screen)[1])
    run._poll(drv, lambda: drv.read_text(KEYBOARD).strip(), lambda text: text == '0',
              KEYBOARD_DEADLINE, 'the touch keyboard hidden by its Hide key')


def _keyboard(drv, guard, made):
    """The editor above the touch keyboard, at the layout's frame.

    A keyboard that shows by itself within KEYBOARD_DEADLINE of the editor
    opening is left as it is, and the editor moved once the desktop has
    fitted it: the desktop fits a window once.  One that stays closed with
    no keyboard paired was hidden by the user: the editor is placed, a tap
    on its button shows it and a deferred tap on Hide hides it again.
    """
    wid = _open(drv, EDITOR, EDITOR_TITLE)['id']
    fitted = made.layout['editor']
    _text, shown = programs._until(drv, lambda: drv.read_text(KEYBOARD).strip(),
                                   lambda text: text == '1', KEYBOARD_DEADLINE)
    if shown:
        run._poll(drv, lambda: _frame(drv, wid),
                  lambda now: now is not None and now[1:] == fitted[1:], KEYBOARD_DEADLINE,
                  f'{EDITOR_TITLE} fitted above the touch keyboard at {fitted[1:]}')
        _place(drv, wid, fitted[:2], EDITOR_TITLE)
    else:
        if drv.read_text(PAIRED).strip() != '0':
            raise NotTaken('a keyboard is paired with the board: the touch keyboard stays '
                           'closed while it is, and whether the user also hid it cannot be read')
        _place(drv, wid, fitted[:2], EDITOR_TITLE)
        guard.defer('hide the touch keyboard as it was',
                    lambda: _hide_keyboard(drv, guard, wid, made.screen))
        guard.pointer('tap', *keyboard_points(made.screen)[0])
        run._poll(drv, lambda: drv.read_text(KEYBOARD).strip(), lambda text: text == '1',
                  KEYBOARD_DEADLINE, 'the touch keyboard after a tap on its button')
    run._poll(drv, lambda: _frame(drv, wid), lambda now: now == fitted, KEYBOARD_DEADLINE,
              f'{EDITOR_TITLE} at {fitted} above the touch keyboard')
    dx, dy, w, h = made.layout['caret']
    return made.masks([fitted[0] + dx, fitted[1] + dy, w, h])


def _news(drv, guard, made):
    status = drv.read_text(run.NEWS_STATUS)
    guard.defer("fetch the News widget's own feed", lambda: run.own_news(drv, status),
                restored=True)
    known = {row['id'] for row in windows(drv)}
    reader, _point, _record = run._open_reader(drv, known, 'loading', READER_DEADLINE)
    _place(drv, reader['id'], made.layout['reader'], run.NEWS_TITLE)
    guard.release(run.PHOTO_TAG)
    run._poll(drv, lambda: run._reading(drv),
              lambda record: record['photo_state'] == 'ready' and record['photo_h'] > 0,
              READER_DEADLINE, 'the photo of the first article after its release',
              lambda record: 'the photo was not loaded' if record['photo_state'] == 'error'
              else None)
    return made.masks()


def _inside(frame, box, screen):
    """``box``, counted from the corner of ``frame``, as the part of it on
    a ``screen``."""
    left, top = max(frame[0] + box[0], 0), max(frame[1] + box[1], 0)
    right = min(frame[0] + box[0] + box[2], screen[0])
    bottom = min(frame[1] + box[1] + box[3], screen[1])
    return [left, top, right - left, bottom - top]


def _aside(drv, made):
    """Park Weather under the Deskbar with the other widgets; the scene of
    a layout without Weather has parked it."""
    if made.weather is None:
        return
    wid = made.weather['id']
    _x, y, w, h = made.weather['frame']
    drv.write(f'/surface/windows/{wid}/frame', f'{made.screen[0]},{y},{w},{h}')
    run._poll(drv, lambda: _frame(drv, wid),
              lambda now: now is not None and now[0] >= made.layout['strip'][0],
              run.LIST_DEADLINE, 'Weather parked under the Deskbar')


def _app(name):
    """The state of the program ``name``: its window at the corner the
    layout gives it, on a desktop that shows no widget."""
    def state(drv, guard, made):
        corner, out = made.layout['apps'][name]
        _aside(drv, made)
        program = programs.launch_id(name, made.profile)
        title = {entry[0]: entry[1] for entry in programs.PROGRAMS[made.profile]}[program]
        frame = _place(drv, _open(drv, program, title)['id'], corner, title)
        return made.masks(*(_inside(frame, box, made.screen) for box in out))
    return state


# The widgets with a state of their own, ``widget-<name>``: the title of
# its window, the node that opens it or the /surface/launch ID of its
# package, and the settings the state writes once it is open.  A widget
# from a package starts as its package draws it first and keeps what its
# user does with it in memory alone.
WIDGETS = {
    'clock': ('Clock', programs.CLOCK_OPEN,
              ((programs.CLOCK_MODE, 'digital'), (programs.CLOCK_SECONDS, '1'))),
    'calendar': ('Calendar', CALENDAR_OPEN, ((CALENDAR_DATE, '2000-01-15'),)),
    'pomodoro': ('Pomodoro', 'org.tikuos.widget.pomodoro', ()),
    'timer': ('Timers', 'org.tikuos.widget.timer', ()),
    'stopwatch': ('Stopwatch', 'org.tikuos.widget.stopwatch', ()),
    'sketch': ('Sketchpad', 'org.tikuos.widget.sketch', ()),
}


def _titled(drv, title):
    return [row for row in windows(drv) if row['title'] == title and not row['hidden']]


def _widget(name):
    """The state of the widget ``name``: alone on the desktop at the
    layout's corner, without the focus.  NotTaken when the widget is one
    from a package and its user has it open."""
    def state(drv, guard, made):
        title, opener, written = WIDGETS[name]
        _aside(drv, made)
        if opener.startswith('/'):
            run._set(drv, opener, '1', WIDGET_DEADLINE)
        elif _titled(drv, title):
            raise NotTaken(f'{title} is open: it holds what its user did with it, and no '
                           'node puts that back')
        else:
            drv.write(programs.LAUNCH, opener)
        row = run._poll(drv, lambda: _titled(drv, title), lambda rows: len(rows) == 1,
                        programs.LAUNCH_DEADLINE, f'one window titled {title!r}')[0]
        for path, value in written:
            run._set(drv, path, value, WIDGET_DEADLINE)
        frame = _place(drv, row['id'], made.layout['widget'], title)
        guard.pointer('tap', *made.layout['empty'])
        _unfocused(drv)
        return made.masks(*(_inside(frame, box, made.screen)
                            for box in made.layout['widgets'][name]))
    return state


STATES = (
    ('inventory', 'The board is the candidate', None),
    ('rest', 'The desktop at rest on its wallpaper', _rest),
    ('forecast', 'Forecast in Hourly', _rest),
    ('radar', 'Radar with its tile', _radar),
    ('window', 'A program window over Weather', _window),
    ('drag', 'Weather held mid-drag with a snap guide', _drag),
    ('menu', 'The Deskbar menu', _menu),
    ('keyboard', 'The touch keyboard', _keyboard),
    ('news', 'News after the delayed photo', _news),
    *((f'app-{name}', f'The program {name}', _app(name)) for name in APPS),
    *((f'widget-{name}', f'The widget {name}', _widget(name)) for name in WIDGETS),
)
# The states captured a second time in the dark theme, as ``dark-<state>``:
# every one but the wallpaper picture and the held drag.
DARK, DARK_LABEL = 'dark-', ', in the dark theme'
STATES += tuple((DARK + key, label + DARK_LABEL, state)
                for key, label, state in STATES[1:] if key not in ('rest', 'drag'))


def theme_of(key):
    """The theme the state ``key`` is captured in."""
    return 'dark' if key.startswith(DARK) else 'light'


CATEGORIES = tuple((key, label) for key, label, _state in STATES)
# The states of a board other than the P4X, which has each of STATES.  The
# EK-RA8P1 has those that show neither Weather nor News, which its image
# has no fixture for, nor the editor, which it does not list, nor a widget
# that keeps what its user did with it: the menu, the programs, the Clock
# and the Calendar, each in both themes.
_PLAIN_STATES = ('menu', *(f'app-{name}' for name in APPS), 'widget-clock', 'widget-calendar')
BOARD_STATES = {'ra8p1': ('inventory', *_PLAIN_STATES, *(DARK + key for key in _PLAIN_STATES))}
# The S31 Korvo-1 has those of the EK-RA8P1 whose program its layout places.
_S31_STATES = tuple(key for key in _PLAIN_STATES if not key.startswith('app-')
                    or key[len('app-'):] in LAYOUTS['esp32s31_korvo1']['apps'])
BOARD_STATES['esp32s31_korvo1'] = ('inventory', *_S31_STATES,
                                   *(DARK + key for key in _S31_STATES))


def checks(board):
    """Return the keys of CATEGORIES the desktop of ``board`` has, in run order."""
    return [key for key, _label in CATEGORIES if key in BOARD_STATES.get(board, (key,))]


# The state captured on the layout's wallpaper; the others are on PLAIN.
PICTURED = 'rest'


# Comparison

def identity(candidate, bundle):
    """What a reference of this candidate names beside its pixels: the
    foundation revision, the digest of assets.bin and of the fixture
    package, each ``none`` for a candidate without the file.  Raises
    CheckFailed when the manifest names no revision."""
    entry = (candidate.get('repositories') or {}).get('foundation') or {}
    if not isinstance(entry.get('revision'), str) or not entry['revision']:
        raise CheckFailed('the candidate manifest names no foundation revision')
    return {'foundation': entry['revision'],
            'assets': candidate['files'].get('assets.bin', 'none'),
            'fixture': hashlib.sha256(bundle).hexdigest() if bundle is not None else 'none'}


def record_text(record):
    """The text of a reference file: one field a line."""
    lines = [f'  {json.dumps(name)}: {json.dumps(value)}' for name, value in record.items()]
    return '{\n' + ',\n'.join(lines) + '\n}\n'


def propose(state, frame, record, out):
    """Write ``record`` as ``<state>.reference.json`` and ``frame`` with its
    left-out pixels in BLANK as ``<state>.reference.png`` under ``out``:
    the two files that become the state's reference.  Returns the record's
    path."""
    out.mkdir(parents=True, exist_ok=True)
    (out / f'{state}.reference.png').write_bytes(
        screens.png(screens.blank(frame, record['masks'], BLANK)))
    path = out / f'{state}.reference.json'
    path.write_text(record_text(record))
    return str(path)


def compare(state, frame, masks, names, directory, out):
    """Compare a capture of ``state`` with the reference in ``directory``.

    ``masks`` are the rectangles the state leaves out and ``names`` what
    identity() returns.  Returns what screens.judge() returns.  A capture
    that does not match also carries ``proposed``, the record propose()
    wrote under ``out``, and ``reason`` when no pixel was compared: no
    reference in ``directory``, or one that leaves out other rectangles.
    One that differs carries ``recorded``, the names of the reference that
    are not those of ``names``.
    """
    record = screens.reference(frame, masks, names)
    path = directory / f'{state}.json'
    if not path.is_file():
        return {'state': state, 'match': False, 'sha256': record['sha256'],
                'reason': f'no reference at {path}',
                'proposed': propose(state, frame, record, out)}
    held = screens.load_reference(path)
    if held['masks'] != record['masks']:
        return {'state': state, 'match': False, 'sha256': record['sha256'],
                'reason': f'the reference at {path} leaves out {held["masks"]} and the state '
                          f'{record["masks"]}',
                'proposed': propose(state, frame, record, out)}
    picture = directory / f'{state}.png'
    pixels = screens.unpng(picture.read_bytes()) if picture.is_file() else None
    result = screens.judge(state, frame, held, pixels, out)
    if not result['match']:
        result['proposed'] = propose(state, frame, record, out)
        result['recorded'] = {name: held[name] for name in ('foundation', 'assets', 'fixture')
                              if held[name] != names[name]}
    return result


def promote(source, directory, selected=None):
    """Make the records propose() wrote under ``source`` the references in
    ``directory``: ``<state>.json`` and ``<state>.png`` for each state of
    ``selected``, or for each proposed there.  A record is copied once its
    picture hashes as the record says.  Returns the states copied; raises
    ValueError for a state with no proposal or one that fails the check."""
    found = sorted(path.name[:-len('.reference.json')]
                   for path in Path(source).glob('*.reference.json'))
    missing = sorted(state for state in selected or () if state not in found)
    if missing or not found:
        raise ValueError(f'{source}: no proposed reference' +
                         (' for ' + ', '.join(missing) if missing else ''))
    chosen = [state for state in found if not selected or state in selected]
    checked = []
    for state in chosen:
        path = Path(source) / f'{state}.reference.json'
        record = screens.load_reference(path)
        picture = (Path(source) / f'{state}.reference.png').read_bytes()
        pixels = screens.unpng(picture)
        if ((pixels.width, pixels.height) != (record['width'], record['height'])
                or screens.digest(pixels, record['masks']) != record['sha256']):
            raise ValueError(f'{path}: the picture beside it does not hash as the record says')
        checked.append((state, path.read_text(), picture))
    Path(directory).mkdir(parents=True, exist_ok=True)
    for state, record, picture in checked:
        (Path(directory) / f'{state}.json').write_text(record)
        (Path(directory) / f'{state}.png').write_bytes(picture)
    return chosen


def sentence(result):
    """Say in one line why the capture of a state did not match."""
    if 'reason' in result:
        text = result['reason']
    elif 'changed' in result:
        x, y, w, h = result['box']
        text = (f'{result["changed"]} pixels differ from the reference, inside {w} x {h} at '
                f'{x},{y}')
    else:
        text = (f'the pixels hash {result["sha256"][:16]} and the reference '
                f'{result["reference"][:16]}; there is no reference picture to show where')
    if result.get('recorded'):
        text += '; the reference was recorded with another ' + ', '.join(result['recorded'])
    for name, label in (('capture', 'capture'), ('difference', 'difference'),
                        ('proposed', 'record to review')):
        if name in result:
            text += f'; {label} {result[name]}'
    return text


def refusal(selected, candidate, bundle, board=None):
    """Return why ``selected`` cannot start with these inputs, or None.
    ``board`` names the board the run is for; the candidate must be for it,
    and each selected state must be among checks() of the candidate's
    board.  A board whose layout has Weather needs the fixture package."""
    keys = [key for key, _label in CATEGORIES]
    unknown = sorted(key for key in selected if key not in keys)
    if unknown:
        return 'unknown state: ' + ', '.join(unknown)
    if candidate is None:
        return 'a screen comparison needs --target-manifest'
    if board is not None and candidate['board'] != board:
        return f'the manifest is for board {candidate["board"]}, and the run is for {board}'
    if candidate['board'] not in LAYOUTS:
        return f'no states are laid out for board {candidate["board"]}'
    absent = [key for key in keys if key in selected and key not in checks(candidate['board'])]
    if absent:
        return ', '.join(absent) + f': not among the states of board {candidate["board"]}'
    if bundle is None and LAYOUTS[candidate['board']]['weather'] is not None:
        return 'a screen comparison needs the fixture package beside the candidate'
    try:
        identity(candidate, bundle)
    except CheckFailed as e:
        return str(e)
    return None


def run_screens(drv, installer, selected, candidate, bundle, out, references=REFERENCES,
                finished=None):
    """Run ``inventory``, then capture and compare the selected states in
    STATES order.

    As run.run() does: no state changes a board that is not the candidate,
    one that fails with the desktop restored lets the next run, and after
    one that leaves a cleanup problem the rest are ``blocked``.  A state is
    ``passed`` when its capture hashes as its reference under
    ``references``/<board>, ``failed`` with what compare() returned or with
    the error's text, and ``blocked`` with the reason when the board cannot
    show it.  A touch on the panel between the scene and the capture fails
    the state.  Captures, difference pictures and proposed references go
    under ``out``.

    On a board of run.SAVE_SECONDS the settings of FIXED are saved once,
    before the first state, and written back after the last one run: a
    state's guard there saves the other settings, so the values the scenes
    write stay from one state to the next and each is saved to the board's
    store once.  The state after which they are written back fails with the
    cleanup text when they do not read as saved.
    Returns ``(results, cleanup_ok)``: one dict per state with ``key``,
    ``status`` and ``detail``.
    """
    results = []

    def done(key, status, detail, check=None):
        results.append({'key': key, 'status': status, 'detail': detail,
                        **({'check': check} if check else {})})
        if finished:
            finished(results[-1])
    states = {key: state for key, _label, state in STATES}
    order = [key for key, _label in CATEGORIES if key in selected and key != 'inventory']
    try:
        drv.resync()
        done('inventory', 'passed', run.inventory(drv, candidate))
    except driver.DriverError as e:
        done('inventory', 'failed', str(e))
        for key in order:
            done(key, 'blocked', 'the board did not pass inventory')
        return results, True
    board = candidate['board']
    layout, screen = LAYOUTS[board], run.SCREENS[board]
    counters = run.SENT_FRAMES.get(board, ())
    names = identity(candidate, bundle)
    settings = run.saved(SETTINGS, candidate)
    hold = None
    if board in run.SAVE_SECONDS and order:
        fixed = tuple(path for path, _value in FIXED)
        settings = tuple(path for path in settings if path not in fixed)
        hold = driver.DesktopGuard(drv, settings=fixed, packages=None, private=PRIVATE,
                                   under=run.SHOWN)
        try:
            hold.__enter__()
        except driver.DriverError as e:
            done(order[0], 'failed', str(e))
            for key in order[1:]:
                done(key, 'blocked', f'the settings of the board were not read for {order[0]}')
            return results, True
    stopped = None
    try:
        stopped = _states(drv, installer, order, states, settings, hold, candidate, bundle,
                          layout, screen, counters, names, Path(references) / board, Path(out),
                          done)
        hold = None
    finally:
        if hold is not None:
            _release(hold)
    return results, stopped is None


def _release(hold):
    """Leave the guard ``hold`` and return its cleanup text, None when it
    restored what it saved."""
    try:
        hold.__exit__(None, None, None)
    except driver.CleanupError as e:
        return str(e)
    return None


def _states(drv, installer, order, states, settings, hold, candidate, bundle, layout, screen,
            counters, names, references, out, done):
    """Run the states of ``order`` for run_screens(), each under a guard
    that saves ``settings``, and return the state the desktop was not
    restored after, or None.  ``hold`` is left after the last state run."""
    stopped = None
    for key in order:
        if stopped:
            done(key, 'blocked', f'the desktop was not restored after {stopped}')
            continue
        guard = driver.DesktopGuard(drv, settings=settings, installer=installer,
                                    packages=run.package_list(candidate), private=PRIVATE,
                                    watch=(run.NET_STATE, run.NET_GENERATION, *counters),
                                    under=run.SHOWN)
        named = None
        try:
            with guard as entered:
                touches = drv.read_text(programs.TOUCHLOG)
                made = scene(drv, entered, bundle, layout, screen, candidate['profile'],
                             layout['wallpaper'] if key == PICTURED else PLAIN,
                             theme_of(key))
                masks = states[key](drv, entered, made)
                settle(drv)
                frame = screens.capture(drv, entered)
                if drv.read_text(programs.TOUCHLOG) != touches:
                    raise CheckFailed(f'the panel was touched during {key}: its capture is void')
            detail = compare(key, frame, masks, names, references, out)
            if guard.refused is not None:
                detail['offline'] = run.offline([guard], counters)
            status = 'passed' if detail['match'] else 'failed'
        except NotTaken as e:
            status, detail = 'blocked', '; '.join([str(e), *getattr(e, '__notes__', [])])
        except (driver.DriverError, ValueError) as e:
            status, detail = 'failed', '; '.join([str(e), *getattr(e, '__notes__', [])])
            named = getattr(e, 'check', None)
        if guard.notes and isinstance(detail, dict):
            detail = {**detail, 'cleanup_notes': list(guard.notes)}
        elif guard.notes:
            detail = '; '.join([str(detail), *guard.notes])
        kept = guard.cleanup_ok is True
        if hold is not None and (key == order[-1] or not kept):
            problem, hold = _release(hold), None
            if problem and status == 'passed':
                status, detail, kept = 'failed', problem, False
            elif problem:
                said = sentence(detail) if isinstance(detail, dict) else str(detail)
                status, detail, kept = 'failed', f'{said}; {problem}', False
        done(key, status, detail, named)
        if not kept:
            stopped = key
    return stopped
