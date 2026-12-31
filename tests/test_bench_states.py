#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# test_bench_states.py - Tests of the states tikusurface-screens captures
#
# Runs bench/states.py against a scripted desktop that paints its panel from
# its windows and settings and serves it at /surface/capture.
#
# SPDX-License-Identifier: Apache-2.0

"""Tests of bench/states.py: the scene, the states and their comparison."""
import contextlib
import hashlib
import importlib
import importlib.util
import io
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock
import zlib

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('surface_bench_news_tests_states_base',
                                              ROOT / 'tests/test_bench_news.py')
news = importlib.util.module_from_spec(spec)
spec.loader.exec_module(news)
base, run, driver = news.base, news.run, news.driver
states = importlib.import_module(run.__package__ + '.states')
screens, programs = states.screens, states.programs

BOARD = 'p4x_function_ev'
LAYOUT = states.LAYOUTS[BOARD]
W, H = 1024, 600
CANDIDATE = {**base.CANDIDATE, 'repositories': {'foundation': {'revision': 'f0' * 20}}}
NAMES = {'foundation': 'f0' * 20, 'assets': base.ASSETS,
         'fixture': hashlib.sha256(base.BUNDLE).hexdigest()}
KEYS = [key for key, _label in states.CATEGORIES][1:]
# The states of the desktop and of Weather, of the programs, of the widgets,
# and those captured in the dark theme.
FIRST = ['rest', 'forecast', 'radar', 'window', 'drag', 'menu', 'keyboard', 'news']
APP_KEYS = [f'app-{name}' for name in states.APPS]
WIDGET_KEYS = [f'widget-{name}' for name in states.WIDGETS]
DARK_KEYS = [key for key in KEYS if key.startswith('dark-')]
# The sizes the P4X opens the windows at.
APP_SIZES = {'basic-launcher': (432, 312), 'browser': (750, 475), 'datetime-prefs': (612, 455),
             'widgets-prefs': (606, 475), 'mouse-prefs': (380, 238), 'touch-prefs': (360, 173),
             'image': (1020, 575), 'task-manager': (620, 368), 'vfs-explorer': (750, 475),
             'orbit': (316, 200), 'magnify': (374, 379)}
WIDGET_SIZES = {'clock': (228, 146), 'calendar': (246, 244), 'pomodoro': (270, 268),
                'timer': (290, 296), 'stopwatch': (270, 268), 'sketch': (306, 282)}
STRIP, TRASH = [824, 62, 200, 538], [147, 21, 49, 54]
SHADOW = 10
UPDATED = [306, 180, 120, 14]
BUTTON, HIDE = (992, 576), (979, 581)
MENU = (940, 43)
FIXED = {'/surface/theme': 'light', '/surface/font/size': '16',
         '/surface/widgets/weather/hourly_open': '1', '/surface/widgets/auto_snap': '0',
         '/surface/widgets/snap_on_release': '0', '/surface/deskbar/edge': 'right',
         '/surface/deskbar/clock': '0', '/surface/prefs/reduce_motion': '1',
         '/surface/settings/timezone': 'UTC', '/surface/widgets/weather/unit': 'C',
         '/surface/mouse/speed': '100', '/surface/mouse/cursor_size': '16',
         '/surface/touch_magnifier': '1', '/surface/prefs/global_menubar': '1',
         '/surface/prefs/icon_size': '32'}
USER = {run.THEME: 'dark', run.FONT_SIZE: '14', run.HOURLY_OPEN: '0',
        states.DESKBAR_EDGE: 'right', states.DESKBAR_CLOCK: '1', states.MOTION: '0',
        states.TIMEZONE: 'Pacific/Honolulu', states.WALLPAPER: '/system/wallpapers/grove.jpg',
        run.WEATHER_UNIT: 'F', states.MOUSE_SPEED: '140', states.CURSOR_SIZE: '24',
        states.TOUCH_MAGNIFIER: '0', states.GLOBAL_MENU: '0', states.ICON_SIZE: '48',
        programs.CLOCK_MODE: 'analog', programs.CLOCK_SECONDS: '0', programs.CLOCK_OPEN: '0',
        states.CALENDAR_DATE: '2026-12-21', states.CALENDAR_OPEN: '0'}


def colour(*key):
    return zlib.crc32(repr(key).encode()) & 0xffff


class ScreenDesk(news.NewsDesk):
    """The scripted desktop with a panel.

    The user has the Weather widget, the News widget, window 5, and the
    program Notes, window 7, with the settings of USER, and has hidden the
    touch keyboard.  A frame write keeps 190 columns of a window on the
    screen.  A window written minimized leaves the panel; shown again it
    takes the focus.  ``org.tikuos.edit`` opens window 30.  With it focused
    and no keyboard ``paired`` the keyboard shows, ``kb_delay`` seconds
    later, unless hidden; a tap on its button shows a hidden one and a tap
    on its Hide key, which the button's centre lies on, hides it.
    ``kb_lag`` seconds after it shows, and before a frame write to the
    editor, the desktop fits the editor above it as desktop_keyboard_fit()
    does: once.  A tap on the Deskbar's button opens the menu and a tap on
    the layout's empty point closes it; a tap on the close box of the
    focused program closes it.  /surface/timing counts a frame at each read
    within ``dirty_for`` seconds of a write, and at every read while the
    keyboard shows; a frame write shows ``place_lag`` seconds later; a tap
    on Weather gives it the focus for 3 s; the reader's photo reads as not
    laid out for ``flat_reads`` reads after it is ready.
    A launch of a program of states.APPS or of the package of a widget of
    states.WIDGETS opens its window, of the size in APP_SIZES or
    WIDGET_SIZES, with the focus, which a widget keeps for 3 s; a second
    launch gives the window the focus.  The Clock and the Calendar open and
    close with their ``open`` setting, without the focus.
    ``capture=hold`` paints the panel from the windows, the theme and the
    other settings, keeps what was painted in ``shots`` and serves it in
    pages; each widget has a shadow in the SHADOW columns left of its frame;
    the pixels under each mask of a state change from one capture to the
    next, and ``spot`` adds one pixel elsewhere.  The attributes named after a fault
    switch one behaviour to a faulty one.
    ``profile`` names the table the titles of the programs come from,
    ``launched`` the programs of states.APPS it lists under another ID,
    ``layout`` the layout whose rectangles change in the windows and whose
    Deskbar and strip the panel has, ``width`` and ``height`` the size of
    the panel and ``sizes`` the sizes of the program windows.  The programs
    and the widgets the layout places are the ones that open.
    """
    profile, launched, layout = CANDIDATE['profile'], {}, LAYOUT
    width, height, sizes = W, H, APP_SIZES
    # Where the Deskbar's menu opens.  A tap inside it leaves it open.
    menu_box = (648, 62, 186, 450)

    def __init__(self):
        super().__init__()
        self.frames['5'] = (72, 63, 362, 537)
        self.order = ['5', '4', '7']
        self.settings.update(USER)
        self.settings[run.AUTO_SNAP] = '0'
        self.kb_hidden, self.paired = True, False
        self.kb_delay = self.kb_lag = self.kb_from = 0.0
        self.kb_since = self.fitted = None
        self.menu = False
        self.taps = []
        self.touchlog = 'T 1 10 10\n'
        self.frame_count, self.dirty_until, self.dirty_for = 900, 0.0, 0.3
        self.place_lag, self.pending, self.flat_reads = 0.0, [], 0
        self.panel, self.cursor, self.shots, self.noise = None, 0, [], 0
        self.busy = 0
        self.spot = self.touch_at = None
        for name in ('fixed_edge', 'no_park', 'no_minimize', 'no_keyboard', 'no_timing',
                     'sticky_keyboard', 'lose_hold', 'no_fit'):
            setattr(self, name, None)
        nodes = self.board.nodes
        for path in USER:
            nodes[path] = lambda path=path: self.setting(path)
            self.board.on_write[path] = lambda value, path=path: self.set(path, value)
        nodes[programs.DESKBAR_FRAME] = self.deskbar
        nodes[states.KEYBOARD] = lambda: f'{int(self.keyboard())}\n'
        nodes[states.PAIRED] = lambda: f'{int(self.paired)}\n'
        nodes[states.TIMING] = self.timing
        nodes[programs.TOUCHLOG] = lambda: self.touchlog
        nodes[screens.CAPTURE] = self.page
        nodes['/surface/launch'] += 'org.tikuos.edit\tdevelopment\tEdit\n'
        # What opens each window of the program and widget states: its id,
        # its title, its size, whether it is a widget and what changes in it.
        titles = {entry[0]: entry[1] for entry in programs.PROGRAMS[self.profile]}
        ids = map(str, range(40, 80))
        self.opens = {program: (next(ids), titles[program], self.sizes[name], False,
                                self.layout['apps'][name][1])
                      for name in states.APPS if name in self.layout['apps']
                      for program in [self.launched.get(name, name)]}
        self.opens.update({opener: (next(ids), title, WIDGET_SIZES[name], True,
                                    self.layout['widgets'][name])
                           for name, (title, opener, _written) in states.WIDGETS.items()
                           if name in self.layout['widgets']})
        self.opened = {entry[0]: opener for opener, entry in self.opens.items()}
        for wid in self.opened:
            self.board.on_write[f'/surface/windows/{wid}/close'] = (
                lambda value, wid=wid: self.close(wid))
        for wid in ('4', '5', '7', '9', '30', *map(str, range(20, 26)), *self.opened):
            self.board.on_write[f'/surface/windows/{wid}/frame'] = (
                lambda value, wid=wid: self.put(wid, value))
            self.board.on_write[f'/surface/windows/{wid}/minimized'] = (
                lambda value, wid=wid: self.minimize(wid, value))
            self.board.on_write[f'/surface/windows/{wid}/focused'] = (
                lambda value, wid=wid: self.raise_(wid))
        self.board.on_write['/surface/windows/30/close'] = lambda value: self.close('30')
        self.entry = self.saved()

    # Nodes
    def saved(self):
        """What a guard has to put back."""
        return (dict(self.settings), dict(self.frames), self.stack(), set(self.minimized),
                self.focus, self.kb_hidden, self.menu, self.armed, dict(self.installed))

    def deskbar(self):
        x, y, w = self.layout['deskbar']
        return (f'{x},{y},{w},203\n' if self.settings[states.DESKBAR_EDGE] == 'right'
                else f'0,{self.height - 40},{self.width},40\n')

    def reach(self, x):
        """The x a frame write at ``x`` leaves a window at."""
        return min(x, self.layout['strip'][0])

    def keyboard(self):
        return (self.focus == '30' and not self.no_keyboard and not self.kb_hidden
                and not self.paired and self.clock() >= self.kb_from)

    def fit(self, now=False):
        """desktop_keyboard_fit() for the editor under a keyboard that shows."""
        if not self.keyboard() or '30' not in self.frames:
            if self.fitted and self.frames.get('30') == self.fitted[0]:
                self.frames['30'] = self.fitted[1]
            self.fitted = self.kb_since = None
            return
        if self.kb_since is None:
            self.kb_since = self.clock()
        if self.fitted or self.no_fit or not (now or self.clock() >= self.kb_since + self.kb_lag):
            return
        x, y, w, h = self.frames['30']
        if y + h > 400:
            high = min(h, 379)
            self.fitted = ((x, max(400 - high, 21), w, high), self.frames['30'])
            self.frames['30'] = self.fitted[0]

    def timing(self):
        if self.no_timing:
            return 'frame_us=16000 max_frame_us=21000\n'
        if self.clock() < self.dirty_until or self.keyboard():
            self.frame_count += 1
        return f'frame_us=16000 max_frame_us=21000 frame_count={self.frame_count}\n'

    def dirty(self):
        self.dirty_until = max(self.dirty_until, self.clock() + self.dirty_for)

    def apply(self, path, value):
        if path == states.DESKBAR_EDGE and self.fixed_edge:
            return
        self.dirty()
        super().apply(path, value)
        if path in self.opens and value == '1':
            self.present(path, focus=False)
        elif path in self.opens:
            self.close(self.opens[path][0])

    def present(self, opener, focus=True):
        """Open the window of ``opener``, or give the open one the focus."""
        wid, title, size, widget, _changing = self.opens[opener]
        if wid not in self.frames:
            self.frames[wid], self.titles[wid] = (120, 80, *size), title
            self.order.append(wid)
            if widget:
                self.widgets.add(wid)
        if focus:
            self.focus, self.focus_until = wid, self.clock() + 3.0

    def windows(self):
        while self.pending and self.clock() >= self.pending[0][0]:
            _when, wid, frame = self.pending.pop(0)
            self.frames[wid] = frame
        self.fit()
        return super().windows()

    def news_state(self):
        text = super().news_state()
        if self.photo == 'ready' and self.flat_reads:
            self.flat_reads -= 1
            text = text.replace(f'photo_h={self.photo_h}', 'photo_h=0')
        return text

    def put(self, wid, value):
        if wid not in self.frames:
            return 'ENOENT'
        x, y, w, h = (int(part) for part in value.split(','))
        if wid == '30':
            self.fit(now=True)
        if self.place_lag:
            self.pending.append((self.clock() + self.place_lag, wid, (self.reach(x), y, w, h)))
        elif not (self.no_park and wid == '5'):
            self.frames[wid] = (self.reach(x), y, w, h)
        self.dirty()
        return None

    def minimize(self, wid, value):
        if wid not in self.frames:
            return 'ENOENT'
        if value == '1' and not self.no_minimize:
            self.minimized.add(wid)
            if self.focus == wid:
                self.focus = None
        elif value == '0' and wid in self.minimized:
            self.minimized.discard(wid)
            self.raise_(wid)
        self.dirty()
        return None

    def raise_(self, wid):
        if wid == '30' and self.focus != '30':
            self.kb_from = self.clock() + self.kb_delay
        self.dirty()
        return super().raise_(wid)

    def on_launch(self, value):
        self.dirty()
        if value in self.opens and not value.startswith('/'):
            return self.present(value)
        if value != states.EDITOR:
            return super().on_launch(value)
        self.frames['30'], self.titles['30'] = (227, 55, 570, 435), 'Edit'
        self.order.append('30')
        self.focus, self.kb_from = '30', self.clock() + self.kb_delay
        return None

    def close(self, wid):
        self.dirty()
        if wid in ('9', '30', *self.opened) and wid in self.frames:
            self.order.remove(wid)
        result = super().close(wid)
        if wid in self.opened:
            self.widgets.discard(wid)
            self.minimized.discard(wid)
            if self.opened[wid].startswith('/'):
                self.settings[self.opened[wid]] = '0'
        return result

    # The panel
    def paint(self):
        rows = [bytearray(colour('wallpaper', self.settings[states.WALLPAPER],
                                 self.settings[run.THEME]).to_bytes(2, 'big') * self.width)
                for _ in range(self.height)]

        def fill(rect, value):
            x, y, w, h = rect
            x, w = max(x, 0), min(x + w, self.width) - max(x, 0)
            for row in range(max(y, 0), min(y + h, self.height)):
                rows[row][2 * x:2 * (x + w)] = value.to_bytes(2, 'big') * w
        self.noise += 1
        self.fit()
        theme = self.settings[run.THEME]
        fill((0, 0, self.width, 21), colour('menu bar', self.titles.get(self.focus), theme))
        fill(TRASH, colour('trash', self.noise))
        for wid in self.stack():
            if wid in self.minimized or wid in self.hidden:
                continue
            x, y, w, h = self.frames[wid]
            if wid in self.widgets:
                fill((x - SHADOW, y + 8, SHADOW, h), colour('shadow', wid))
            fill((x, y + 24, w, h - 24), colour(self.titles[wid], wid == self.focus, theme,
                                                self.view if wid == '4' else self.photo,
                                                self.state, self.images, self.photo_h,
                                                self.written(wid)))
            for box in self.opens[self.opened[wid]][4] if wid in self.opened else ():
                fill((x + box[0], y + box[1], *box[2:]), colour('changing', self.noise))
            if wid == '4' and self.view == 'forecast':
                fill((x + 147, y + 84, 120, 14), colour('updated', self.noise))
            if wid == '4' and self.drag and self.settings[run.SNAP_ON_RELEASE] == '1':
                fill((12, y, 1, 10), colour('guide'))
            if wid == '30':
                fill((x + 36, y + 56, 12, 30), colour('caret', self.noise))
        bar, strip = self.layout['deskbar'], self.layout['strip']
        fill((bar[0], bar[1], bar[2], 41), colour('button', self.menu, theme))
        if self.menu:
            fill(self.menu_box, colour('menu', theme))
        if self.keyboard():
            fill((0, 400, 834, 200), colour('keys', theme))
        fill(strip, colour('strip', self.noise))
        if self.spot:
            fill((*self.spot, 1, 1), colour('spot'))
        return [bytes(row) for row in rows]

    def written(self, wid):
        """The settings the window ``wid`` draws from."""
        paths = {programs.CLOCK_OPEN: (programs.CLOCK_MODE, programs.CLOCK_SECONDS),
                 states.CALENDAR_OPEN: (states.CALENDAR_DATE,),
                 'mouse-prefs': (states.MOUSE_SPEED, states.CURSOR_SIZE),
                 'touch-prefs': (states.TOUCH_MAGNIFIER,),
                 'widgets-prefs': (run.WEATHER_UNIT,)}.get(self.opened.get(wid), ())
        return tuple(self.settings[path] for path in paths)

    def shot(self):
        """What the panel showed at a hold."""
        return {'settings': dict(self.settings), 'focus': self.focus, 'menu': self.menu,
                'frames': {wid: frame for wid, frame in self.frames.items()
                           if wid not in self.minimized},
                'keyboard': self.keyboard(), 'held': self.drag is not None,
                'radar': (self.view, self.state, self.images), 'armed': self.armed,
                'photo': (self.photo, 0 if self.flat_reads else self.photo_h),
                'drawing': self.clock() < self.dirty_until}

    _runs = {}

    def encode(self, row, number):
        if row not in self._runs:
            out, x = '', 0
            while x < self.width:
                n = 1
                while n < 255 and x + n < self.width and row[2 * (x + n):2 * (x + n) + 2] == \
                        row[2 * x:2 * x + 2]:
                    n += 1
                out += f'{n:02x}{row[2 * x:2 * x + 2].hex()}'
                x += n
            self._runs[row] = out
        return f'F{number:03d} {self._runs[row]}\n'

    def page(self):
        if self.panel is None:
            return f'schema=1 held=0 width={self.width} height={self.height} front=0 row=0\n'
        text = f'schema=1 held=1 width={self.width} height={self.height} front=1 row={self.cursor}\n'
        while self.cursor < self.height:
            line = self.encode(self.panel[self.cursor], self.cursor)
            if len(text) + len(line) > 8000:
                break
            text, self.cursor = text + line, self.cursor + 1
        return text

    def on_control(self, value):
        verb, _, rest = value.partition('=')
        if verb == 'capture':
            self.control.append(value)
            if rest == 'hold':
                if self.busy:
                    self.busy -= 1
                    return 'EBUSY'
                if self.lose_hold:
                    return 'EIO'
                self.shots.append(self.shot())
                self.panel, self.cursor = self.paint(), 0
                self.last = self.panel
                if self.touch_at == len(self.shots):
                    self.touchlog += 'T 2 500 300\n'
            elif rest == 'off':
                if self.panel is None:
                    return 'EIO'
                self.panel = None
            else:
                self.cursor = int(rest[4:])
            return None
        self.dirty()
        if verb == 'tap':
            point = tuple(int(part) for part in rest.split(','))
            self.taps.append(point)
            bar = self.layout['deskbar']
            if point == (bar[0] + states.MENU_BUTTON[0], bar[1] + states.MENU_BUTTON[1]):
                self.control.append(value)
                self.menu = not self.menu
                return None
            if point == self.layout['empty']:
                self.control.append(value)
                x, y, w, h = self.menu_box
                if not (x <= point[0] < x + w and y <= point[1] < y + h):
                    self.menu = False
                return None
            if self.focus == '30' and not self.no_keyboard and not self.paired:
                if self.keyboard() and point[0] >= 935 and point[1] >= 562:
                    self.control.append(value)
                    if not self.sticky_keyboard:
                        self.kb_hidden = True
                    return None
                if self.kb_hidden and point[0] >= 960 and point[1] >= 552:
                    self.control.append(value)
                    self.kb_hidden, self.kb_from = False, self.clock()
                    return None
            if self.focus in self.frames and self.focus not in self.widgets:
                x, y = self.frames[self.focus][:2]
                box = driver.DesktopGuard.CLOSE_BOX
                if point == (x + box[0], y + box[1]):
                    self.control.append(value)
                    self.close(self.focus)
                    return None
            if '4' in self.frames and self.inside('4', point) and not self.covered('4', *point):
                # A tap on a widget gives it the focus, which it keeps for 3 s.
                result = super().on_control(value)
                self.raise_('4')
                return result
        return super().on_control(value)

    def inside(self, wid, point):
        x, y, w, h = self.frames[wid]
        return x <= point[0] < x + w and y <= point[1] < y + h

    def guard(self, settings=states.SETTINGS):
        return driver.DesktopGuard(self.drv, settings=settings, installer=self,
                                   private=states.PRIVATE)


class Case(unittest.TestCase):
    def setUp(self):
        self.d = ScreenDesk()
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)
        self.out = Path(self.dir.name) / 'out'
        self.refs = Path(self.dir.name) / 'references'

    def go(self, *selected, d=None, out=None):
        d = d or self.d
        self.results, self.ok = states.run_screens(
            d.drv, d, list(selected or KEYS), CANDIDATE, base.BUNDLE, out or self.out, self.refs)
        self.by = {result['key']: result for result in self.results}
        return self.by

    def accept(self, *selected):
        """Capture ``selected`` on a first desk and make the captures the references."""
        first = ScreenDesk()
        self.go(*selected, d=first, out=Path(self.dir.name) / 'first')
        states.promote(Path(self.dir.name) / 'first', self.refs / BOARD)
        return first

    def restored(self, d=None):
        d = d or self.d
        self.assertEqual(d.entry, d.saved())
        self.assertIsNone(d.panel)
        self.assertIsNone(d.drag)

    def failed(self, key, pattern):
        result = self.go(key)[key]
        self.assertEqual('failed', result['status'], result)
        detail = result['detail']
        self.assertRegex(detail if isinstance(detail, str) else states.sentence(detail), pattern)
        return result


def plain(key):
    """The state ``key`` names, or the one its dark twin repeats."""
    return key.removeprefix(states.DARK)


# What each state leaves out besides the strip and the Trash.
CARET, DRAGGED = [240 + 36, 21 + 56, 12, 30], [19 + 147, 96 + 84, 120, 14]
LEFT_OUT = {
    'rest': [UPDATED], 'forecast': [UPDATED], 'radar': [], 'window': [], 'drag': [DRAGGED],
    'menu': [UPDATED], 'keyboard': [CARET], 'news': [],
    'app-basic-launcher': [[216, 97, 400, 166], [496, 70, 122, 24]],
    'app-browser': [],
    'app-datetime-prefs': [[218, 73, 576, 27], [218, 100, 470, 36], [216, 148, 580, 231],
                           [596, 394, 92, 24]],
    'app-widgets-prefs': [[698, 72, 96, 24], [216, 204, 196, 268]],
    'app-mouse-prefs': [], 'app-touch-prefs': [], 'app-image': [],
    'app-task-manager': [[212, 66, 300, 24], [370, 122, 75, 254], [454, 96, 360, 250]],
    'app-vfs-explorer': [[308, 261, 430, 22], [10, 526, 300, 20]],
    'app-orbit': [[212, 67, 292, 123], [344, 196, 80, 22]],
    'app-magnify': [],
    'widget-clock': [[312, 157, 206, 66]], 'widget-calendar': [], 'widget-pomodoro': [],
    'widget-timer': [], 'widget-stopwatch': [], 'widget-sketch': [],
}
PARKED = (834, 96, 286, 344)
# The states whose pictures the tests of every state decode.
DECODED = [*FIRST, 'app-datetime-prefs', 'app-image', 'app-vfs-explorer', 'widget-clock',
           'dark-forecast', 'dark-app-orbit']


class EveryStateTests(unittest.TestCase):
    """One run of every state on a desk with no reference, and one on a
    second desk against the references the first proposed."""

    @classmethod
    def setUpClass(cls):
        folder = tempfile.TemporaryDirectory()
        cls.addClassCleanup(folder.cleanup)
        cls.out, cls.refs = Path(folder.name) / 'first', Path(folder.name) / 'references'
        cls.first, cls.second = ScreenDesk(), ScreenDesk()
        cls.results, cls.ok = states.run_screens(cls.first.drv, cls.first, KEYS, CANDIDATE,
                                                 base.BUNDLE, cls.out, cls.refs)
        cls.by = {result['key']: result for result in cls.results}
        cls.shots = dict(zip(KEYS, cls.first.shots))
        states.promote(cls.out, cls.refs / BOARD)
        cls.second.noise = 50
        cls.again, cls.ok_again = states.run_screens(
            cls.second.drv, cls.second, KEYS, CANDIDATE, base.BUNDLE,
            Path(folder.name) / 'second', cls.refs)

    def test_states_are_the_first_eight_the_programs_the_widgets_and_the_dark_twins(self):
        light = [*FIRST, *APP_KEYS, *WIDGET_KEYS]
        self.assertEqual([*light, *(states.DARK + key for key in light
                                    if key not in ('rest', 'drag'))], KEYS)
        self.assertEqual(sorted(LEFT_OUT), sorted(light))
        for key in KEYS:
            self.assertEqual('dark' if key in DARK_KEYS else 'light', states.theme_of(key), key)

    def test_first_run_proposes_a_reference_for_every_state_and_restores_the_desktop(self):
        self.assertEqual(['inventory', *KEYS], [result['key'] for result in self.results])
        self.assertEqual('passed', self.by['inventory']['status'])
        for key in KEYS:
            with self.subTest(key=key):
                detail = self.by[key]['detail']
                self.assertEqual('failed', self.by[key]['status'])
                self.assertEqual(f'no reference at {self.refs / BOARD / (key + ".json")}',
                                 detail['reason'])
                self.assertEqual(str(self.out / f'{key}.reference.json'), detail['proposed'])
                record = screens.load_reference(self.out / f'{key}.reference.json')
                if key in DECODED:
                    picture = screens.unpng((self.out / f'{key}.reference.png').read_bytes())
                    self.assertEqual(record['sha256'], screens.digest(picture, record['masks']))
                self.assertEqual(detail['sha256'], record['sha256'])
                self.assertEqual(NAMES, {name: record[name] for name in NAMES})
                self.assertEqual({'proven': False, 'refused': 0, 'network': 'ready'},
                                 {name: detail['offline'][name]
                                  for name in ('proven', 'refused', 'network')})
        self.assertTrue(self.ok)
        self.assertEqual(len(KEYS), len(self.first.shots))
        self.assertEqual(self.first.entry, self.first.saved())
        self.assertIsNone(self.first.panel)

    def test_second_board_matches_the_references_of_the_first(self):
        self.assertEqual(sorted(f'{key}.{kind}' for key in KEYS for kind in ('json', 'png')),
                         sorted(path.name for path in (self.refs / BOARD).iterdir()))
        by = {result['key']: result for result in self.again}
        for key in KEYS:
            with self.subTest(key=key):
                self.assertEqual('passed', by[key]['status'], by[key]['detail'])
                self.assertEqual({'state', 'match', 'sha256', 'offline'}, set(by[key]['detail']))
        # The two boards painted other pixels under every mask.
        self.assertNotEqual(self.first.last, self.second.last)
        self.assertTrue(self.ok_again)
        self.assertEqual(self.second.entry, self.second.saved())

    def test_dark_twin_is_another_picture_of_the_same_state(self):
        for key in DARK_KEYS:
            with self.subTest(key=key):
                dark, light = self.shots[key], self.shots[plain(key)]
                self.assertNotEqual(self.by[key]['detail']['sha256'],
                                    self.by[plain(key)]['detail']['sha256'])
                self.assertEqual(('dark', 'light'), (dark['settings'][run.THEME],
                                                     light['settings'][run.THEME]))
                # The reader of each launch is another window.
                for name in ('menu', 'keyboard', 'held', 'radar',
                             *(() if plain(key) == 'news' else ('focus',))):
                    self.assertEqual(light[name], dark[name], name)
                self.assertEqual(sorted(light['frames'].values()), sorted(dark['frames'].values()))

    def test_each_state_is_captured_as_it_is_meant_to_show(self):
        shots = self.shots
        weather = (159, 96, 286, 344)
        for key in KEYS:
            with self.subTest(key=key):
                shot, state = shots[key], plain(key)
                for path, value in FIXED.items():
                    if (state, path) != ('drag', run.SNAP_ON_RELEASE):
                        self.assertEqual(states.theme_of(key) if path == run.THEME else value,
                                         shot['settings'][path], path)
                self.assertFalse(shot['drawing'])
                self.assertEqual(LAYOUT['wallpaper'] if key == 'rest' else 'none',
                                 shot['settings'][states.WALLPAPER])
                self.assertEqual(run.LOCATION, shot['settings'][run.WEATHER_LOCATION])
                self.assertEqual(run.FIXTURE_PACKAGE, shot['armed'])
                # The News widget is parked and Notes is off the panel.
                self.assertEqual((834, 96, 362, 537), shot['frames']['5'])
                self.assertNotIn('7', shot['frames'])
                self.assertEqual(state == 'menu', shot['menu'])
                self.assertEqual(state == 'keyboard', shot['keyboard'])
                self.assertEqual(state == 'drag', shot['held'])
                self.assertEqual(PARKED if key[:len(states.DARK) + 4].endswith(('app-', 'dget'))
                                 or state.startswith(('app-', 'widget-')) else None,
                                 shot['frames']['4'] if shot['frames']['4'] == PARKED else None)
        for key in ('rest', 'forecast', 'menu', 'dark-forecast', 'dark-menu'):
            self.assertEqual((weather, None, ('forecast', 'idle', 0)),
                             (shots[key]['frames']['4'], shots[key]['focus'],
                              shots[key]['radar']), key)
        for key in ('radar', 'dark-radar'):
            self.assertEqual(((159, 84, 429, 516), None, ('radar', 'ready', 1)),
                             (shots[key]['frames']['4'], shots[key]['focus'],
                              shots[key]['radar']), key)
        for key in ('window', 'dark-window'):
            self.assertEqual(((290, 140, 420, 320), '9', weather),
                             (shots[key]['frames']['9'], shots[key]['focus'],
                              shots[key]['frames']['4']), key)
        self.assertEqual(((19, 96, 286, 344), '1'),
                         (shots['drag']['frames']['4'],
                          shots['drag']['settings'][run.SNAP_ON_RELEASE]))
        for key in ('keyboard', 'dark-keyboard'):
            self.assertEqual(((240, 21, 570, 379), '30'),
                             (shots[key]['frames']['30'], shots[key]['focus']), key)
        for key in ('news', 'dark-news'):
            self.assertIn((2, 40, 830, 511), shots[key]['frames'].values(), key)
            self.assertEqual(('ready', 225), shots[key]['photo'], key)

    def test_program_state_shows_its_program_alone_with_the_focus(self):
        for key in (key for key in KEYS if plain(key) in APP_KEYS):
            with self.subTest(key=key):
                name = plain(key)[len('app-'):]
                wid = self.first.opens[name][0]
                shot = self.shots[key]
                self.assertEqual((*LAYOUT['apps'][name][0], *APP_SIZES[name]), shot['frames'][wid])
                self.assertEqual(wid, shot['focus'])
                # Weather and News are parked and nothing else is shown.
                self.assertEqual({'4': PARKED, '5': (834, 96, 362, 537)},
                                 {other: frame for other, frame in shot['frames'].items()
                                  if other != wid})

    def test_widget_state_shows_its_widget_alone_without_the_focus(self):
        written = {'widget-clock': {programs.CLOCK_MODE: 'digital', programs.CLOCK_SECONDS: '1',
                                    programs.CLOCK_OPEN: '1'},
                   'widget-calendar': {states.CALENDAR_DATE: '2000-01-15',
                                       states.CALENDAR_OPEN: '1'}}
        for key in (key for key in KEYS if plain(key) in WIDGET_KEYS):
            with self.subTest(key=key):
                name = plain(key)[len('widget-'):]
                wid = self.first.opens[states.WIDGETS[name][1]][0]
                shot = self.shots[key]
                self.assertEqual((300, 120, *WIDGET_SIZES[name]), shot['frames'][wid])
                self.assertIsNone(shot['focus'])
                self.assertEqual({'4': PARKED, '5': (834, 96, 362, 537)},
                                 {other: frame for other, frame in shot['frames'].items()
                                  if other != wid})
                for path, value in written.get(plain(key), {}).items():
                    self.assertEqual(value, shot['settings'][path], path)
        # The Clock and the Calendar are open in their own states alone.
        for key in KEYS:
            self.assertEqual(('1' if plain(key) == 'widget-clock' else '0',
                              '1' if plain(key) == 'widget-calendar' else '0'),
                             (self.shots[key]['settings'][programs.CLOCK_OPEN],
                              self.shots[key]['settings'][states.CALENDAR_OPEN]), key)

    def test_states_leave_out_the_rectangles_of_what_changes(self):
        for key in KEYS:
            with self.subTest(key=key):
                want = [STRIP, TRASH, *LEFT_OUT[plain(key)]]
                record = json.loads((self.out / f'{key}.reference.json').read_text())
                self.assertEqual(want, record['masks'])
                if key not in DECODED:
                    continue
                picture = screens.unpng((self.out / f'{key}.reference.png').read_bytes())
                for x, y, w, h in want:
                    self.assertEqual(states.BLANK.to_bytes(2, 'big') * w,
                                     picture.row(y + h - 1)[2 * x:2 * (x + w)])
        strip = LAYOUT['strip']
        self.assertEqual((STRIP, TRASH),
                         ([strip[0] - SHADOW, strip[1], strip[2] + SHADOW, strip[3]],
                          list(LAYOUT['trash'])))
        self.assertEqual(SHADOW, LAYOUT['shadow'])

    def test_rectangle_of_a_window_is_cut_to_the_screen(self):
        inside = states._inside
        self.assertEqual([210, 130, 30, 40], inside((200, 100, 400, 300), (10, 30, 30, 40),
                                                    (W, H)))
        self.assertEqual([1010, 590, 14, 10], inside((1000, 580, 400, 300), (10, 10, 30, 40),
                                                     (W, H)))
        self.assertEqual([0, 0, 15, 35], inside((-20, -10, 400, 300), (5, 5, 30, 40), (W, H)))


class RunTests(Case):
    def user_opens(self, opener, frame, d=None):
        """Open the window of ``opener`` at ``frame`` as the desk's user had."""
        d = d or self.d
        d.present(opener, focus=False)
        if opener.startswith('/'):
            d.settings[opener] = '1'
        d.frames[d.opens[opener][0]] = frame
        d.entry = d.saved()
        return d.opens[opener][0]

    def test_each_state_has_the_widgets_on_the_desktop_and_puts_them_away(self):
        d = self.d
        d.settings[run.ON_DESKTOP] = '0'
        d.entry = d.saved()
        self.go('menu', 'drag')
        self.assertTrue(self.ok)
        self.assertEqual(['1', '0'] * 2, writes(d, run.ON_DESKTOP))
        self.restored()

    def test_references_do_not_depend_on_the_widgets_of_the_user(self):
        selected = ('forecast', 'app-orbit', 'widget-calendar', 'dark-menu')
        first = self.accept(*selected)
        self.assertNotIn(first.opens[programs.CLOCK_OPEN][0], first.frames)
        # This user has the Clock and a Pomodoro open as well, and News closed.
        clock = self.user_opens(programs.CLOCK_OPEN, (40, 300, 228, 146))
        pomodoro = self.user_opens('org.tikuos.widget.pomodoro', (500, 60, 270, 268))
        by = self.go(*selected)
        for key in selected:
            self.assertEqual('passed', by[key]['status'], by[key]['detail'])
        for shot in self.d.shots:
            self.assertEqual(((834, 96, 228, 146), (834, 96, 270, 268)),
                             (shot['frames'][clock], shot['frames'][pomodoro]))
        self.restored()

    def test_widget_state_taps_the_desktop_after_its_widget_is_placed(self):
        self.go('forecast')
        taps = len(self.d.taps)
        self.go('widget-timer')
        self.assertEqual([LAYOUT['empty']] * (2 * taps + 1), self.d.taps)

    def test_weather_is_parked_once_its_frame_reads_under_the_deskbar(self):
        class Drv:
            now, wrote = 0.0, []

            def write(self, path, value):
                self.wrote.append((path, value))

            def clock(self):
                return self.now

            def sleep(self, seconds):
                self.now += seconds
        made = mock.Mock(weather={'id': '2', 'frame': (168, 96, 286, 344)}, screen=(1024, 600),
                         layout=LAYOUT)
        read = [None, (168, 96, 286, 344), (LAYOUT['strip'][0] - 1, 96, 286, 344),
                (LAYOUT['strip'][0], 96, 286, 344), (LAYOUT['strip'][0] + 10, 96, 286, 344)]
        drv = Drv()
        with mock.patch.object(states, '_frame', side_effect=read) as frame:
            states._aside(drv, made)
        self.assertEqual(4, frame.call_count)
        self.assertEqual([('/surface/windows/2/frame', '1024,96,286,344')], drv.wrote)

    def test_widget_of_a_package_its_user_has_open_is_not_touched(self):
        wid = self.user_opens('org.tikuos.widget.pomodoro', (500, 60, 270, 268))
        by = self.go('widget-pomodoro', 'widget-timer')
        self.assertEqual(('blocked', 'Pomodoro is open: it holds what its user did with it, and '
                          'no node puts that back'),
                         (by['widget-pomodoro']['status'], by['widget-pomodoro']['detail']))
        self.assertEqual('no reference at', by['widget-timer']['detail']['reason'][:15])
        self.assertEqual(1, len(self.d.shots))
        self.assertEqual((500, 60, 270, 268), self.d.frames[wid])
        self.assertTrue(self.ok)
        self.restored()

    def test_clock_and_calendar_of_the_user_are_put_back_as_they_were(self):
        clock = self.user_opens(programs.CLOCK_OPEN, (40, 300, 228, 146))
        calendar = self.user_opens(states.CALENDAR_OPEN, (500, 60, 246, 244))
        self.go('widget-clock', 'widget-calendar')
        shown = dict(zip(('widget-clock', 'widget-calendar'), self.d.shots))
        self.assertEqual(((300, 120, 228, 146), 'digital', '1'),
                         (shown['widget-clock']['frames'][clock],
                          shown['widget-clock']['settings'][programs.CLOCK_MODE],
                          shown['widget-clock']['settings'][programs.CLOCK_SECONDS]))
        self.assertEqual(((300, 120, 246, 244), '2000-01-15'),
                         (shown['widget-calendar']['frames'][calendar],
                          shown['widget-calendar']['settings'][states.CALENDAR_DATE]))
        # The other of the two is parked with the widgets.
        self.assertEqual(((834, 96, 246, 244), (834, 96, 228, 146)),
                         (shown['widget-clock']['frames'][calendar],
                          shown['widget-calendar']['frames'][clock]))
        self.assertEqual(('analog', '0', '1', '2026-12-21', '1'),
                         tuple(self.d.settings[path] for path in (
                             programs.CLOCK_MODE, programs.CLOCK_SECONDS, programs.CLOCK_OPEN,
                             states.CALENDAR_DATE, states.CALENDAR_OPEN)))
        self.restored()

    def test_widget_that_does_not_open_fails_its_state(self):
        self.d.opens['org.tikuos.widget.timer'] = None
        self.d.on_launch = lambda value: None
        self.d.board.on_write[programs.LAUNCH] = self.d.on_launch
        self.failed('widget-timer', r"^one window titled 'Timers'")
        self.restored()

    def late(self, seconds, *paths):
        """Have the desktop take a write to each of ``paths`` ``seconds`` late."""
        d, at_once = self.d, self.d.set

        def take(path, value):
            if path in paths:
                d.queued.append((d.clock() + seconds, path, value))
            else:
                at_once(path, value)
        d.set = take

    def test_widget_may_take_its_deadline_to_show_a_setting_written_to_it(self):
        self.assertEqual(3.0, states.WIDGET_DEADLINE)
        for path in (programs.CLOCK_OPEN, programs.CLOCK_MODE, programs.CLOCK_SECONDS):
            with self.subTest(path=path):
                self.d = ScreenDesk()
                self.late(2.8, path)
                self.failed('widget-clock', '^no reference at ')
                self.restored()
                self.d = ScreenDesk()
                self.late(3.3, path)
                self.failed('widget-clock', f'^{path} does not read the value written 3 s after')

    def test_one_pixel_outside_the_masks_fails_its_state_with_its_box(self):
        self.accept('forecast', 'radar')
        self.d.spot = (600, 300)
        by = self.go('forecast', 'radar')
        for key in ('forecast', 'radar'):
            detail = by[key]['detail']
            self.assertEqual(('failed', False, 1, [600, 300, 1, 1]),
                             (by[key]['status'], detail['match'], detail['changed'],
                              detail['box']))
            self.assertEqual({}, detail['recorded'])
            self.assertEqual(
                f'1 pixels differ from the reference, inside 1 x 1 at 600,300; capture '
                f'{self.out / (key + ".png")}; difference {self.out / (key + "-diff.png")}; '
                f'record to review {self.out / (key + ".reference.json")}',
                states.sentence(detail))
            shown = screens.unpng((self.out / f'{key}-diff.png').read_bytes())
            self.assertEqual(b'\xf8\x00', shown.row(300)[1200:1202])
        self.assertTrue(self.ok)
        self.restored()

    def test_pixel_under_a_mask_passes(self):
        self.accept('forecast')
        for point in ((824, 62), (1023, 599), (147, 21), (195, 74), (306, 180), (425, 193)):
            with self.subTest(point=point):
                self.d = ScreenDesk()
                self.d.spot = point
                self.assertEqual('passed', self.go('forecast')['forecast']['status'])
        for point in ((823, 62), (824, 61), (146, 21), (196, 74), (305, 180), (426, 193),
                      (306, 194)):
            with self.subTest(point=point):
                self.d = ScreenDesk()
                self.d.spot = point
                detail = self.go('forecast')['forecast']['detail']
                self.assertEqual([*point, 1, 1], detail['box'])

    def test_reference_of_another_candidate_is_named_on_a_mismatch(self):
        self.accept('forecast')
        path = self.refs / BOARD / 'forecast.json'
        record = json.loads(path.read_text())
        path.write_text(states.record_text({**record, 'foundation': 'ab' * 20, 'fixture': 'cd'}))
        self.assertEqual('passed', self.go('forecast')['forecast']['status'])
        self.d = ScreenDesk()
        self.d.spot = (10, 300)
        detail = self.go('forecast')['forecast']['detail']
        self.assertEqual({'foundation': 'ab' * 20, 'fixture': 'cd'}, detail['recorded'])
        self.assertIn('; the reference was recorded with another foundation, fixture; capture',
                      states.sentence(detail))

    def test_reference_with_other_masks_or_no_picture_or_a_bad_file(self):
        self.accept('forecast')
        path = self.refs / BOARD / 'forecast.json'
        text = path.read_text()
        record = json.loads(text)
        path.write_text(states.record_text({**record, 'masks': [STRIP, TRASH]}))
        detail = self.failed('forecast', 'leaves out')['detail']
        self.assertEqual(f'the reference at {path} leaves out {[STRIP, TRASH]} and the state '
                         f'{[STRIP, TRASH, UPDATED]}', detail['reason'])
        self.assertTrue((self.out / 'forecast.reference.json').is_file())
        self.assertNotIn('capture', detail)
        # Without the picture a mismatch has no box.
        path.write_text(text)
        (self.refs / BOARD / 'forecast.png').unlink()
        self.d = ScreenDesk()
        self.assertEqual('passed', self.go('forecast')['forecast']['status'])
        self.d = ScreenDesk()
        self.d.spot = (10, 300)
        result = self.failed('forecast', r'^the pixels hash [0-9a-f]{16} and the reference '
                             r'[0-9a-f]{16}; there is no reference picture to show where; '
                             r'capture \S+forecast\.png; record to review \S+$')
        self.assertNotIn('changed', result['detail'])
        # A file that is not a reference fails the state and the next runs.
        path.write_text('{}')
        self.d = ScreenDesk()
        by = self.go('forecast', 'radar')
        self.assertEqual(('failed', f'{path}: the fields are not those of a reference'),
                         (by['forecast']['status'], by['forecast']['detail']))
        self.assertEqual('no reference at', by['radar']['detail']['reason'][:15])
        self.restored()

    def test_picture_that_is_not_the_references_fails_the_state(self):
        self.accept('forecast', 'radar')
        (self.refs / BOARD / 'forecast.png').write_bytes(
            (self.refs / BOARD / 'radar.png').read_bytes())
        self.d.spot = (10, 300)
        self.failed('forecast', 'forecast: the reference pixels are not those the reference '
                    'hashes')

    def test_named_check_of_a_capture_is_in_the_result_of_its_state(self):
        self.accept('forecast', 'radar')
        taken = screens.capture

        calls = []

        def capture(drv, guard):
            calls.append(drv)
            if len(calls) == 1:
                raise screens.CaptureError('/surface/capture: row 3 could not be read',
                                           screens.WHOLE_ROWS)
            return taken(drv, guard)
        with mock.patch.object(screens, 'capture', capture):
            by = self.go('forecast', 'radar')
        self.assertEqual(('failed', '/surface/capture: row 3 could not be read',
                          screens.WHOLE_ROWS),
                         tuple(by['forecast'][name] for name in ('status', 'detail', 'check')))
        self.assertEqual('passed', by['radar']['status'])
        self.assertNotIn('check', by['radar'])
        self.restored()

    def test_touch_on_the_panel_voids_the_capture(self):
        self.accept('forecast', 'radar')
        self.d.touch_at = 1
        by = self.go('forecast', 'radar')
        self.assertEqual(('failed', 'the panel was touched during forecast: its capture is void'),
                         (by['forecast']['status'], by['forecast']['detail']))
        self.assertEqual('passed', by['radar']['status'])
        self.restored()

    def test_states_run_in_their_order_whatever_the_selection(self):
        seen = []
        states.run_screens(self.d.drv, self.d, ['news', 'rest', 'inventory'], CANDIDATE,
                           base.BUNDLE, self.out, self.refs, finished=seen.append)
        self.assertEqual(['inventory', 'rest', 'news'], [result['key'] for result in seen])
        self.assertEqual(2, len(self.d.shots))

    def test_board_that_is_not_the_candidate_is_not_changed(self):
        by = self.go('rest', 'news')
        self.d = ScreenDesk()
        self.d.board.nodes['/surface/build'] = self.d.board.nodes['/surface/build'].replace(
            'input_id=0123', 'input_id=9999')
        by = self.go('rest', 'news')
        self.assertEqual(['failed', 'blocked', 'blocked'],
                         [result['status'] for result in self.results])
        self.assertEqual('the board did not pass inventory', by['news']['detail'])
        self.assertEqual(([], []), (self.d.shots, self.d.control))
        self.assertTrue(self.ok)

    def test_state_that_leaves_a_cleanup_problem_blocks_the_rest(self):
        self.d.fixed_edge = True
        self.d.settings[states.DESKBAR_EDGE] = 'bottom'
        by = self.go('rest', 'forecast')
        self.assertEqual('failed', by['rest']['status'])
        self.assertIn(states.DESKBAR_EDGE, by['rest']['detail'])
        self.assertEqual('passed', by['inventory']['status'])
        # A setting the board keeps is no cleanup problem: the next state runs.
        self.assertEqual('failed', by['forecast']['status'])
        self.assertTrue(self.ok)
        d = self.d = ScreenDesk()
        remove = d.remove
        d.remove = lambda name: (_ for _ in ()).throw(RuntimeError('store busy'))
        by = self.go('rest', 'forecast')
        self.assertEqual(('failed', 'blocked', 'the desktop was not restored after rest'),
                         (by['rest']['status'], by['forecast']['status'],
                          by['forecast']['detail']))
        self.assertIn('store busy', by['rest']['detail'])
        self.assertFalse(self.ok)
        d.remove = remove

    def test_cleanup_notes_are_kept_with_the_result(self):
        self.d.board.on_write['/surface/windows/9/close'] = lambda value: None
        detail = self.go('window')['window']['detail']
        self.assertIn('were closed by the close box', detail['cleanup_notes'][0])
        self.assertEqual('no reference at', detail['reason'][:15])
        self.assertTrue(self.ok)
        self.restored()
        # With a state that fails they follow the error's text.
        d = self.d = ScreenDesk()
        d.board.on_write['/surface/windows/9/close'] = lambda value: None
        with mock.patch.dict(LAYOUT, {'program': (500, 140)}):
            detail = self.go('window')['window']['detail']
        self.assertRegex(detail, r'^Calculator at .* is not over Weather at .*; windows 9 stayed '
                         r'open .* and were closed by the close box$')


# The EK-RA8P1's candidate, the two programs of states.APPS its profile
# lists as packages, and its states.
RA8P1 = {**base.RA8P1, 'repositories': {'foundation': {'revision': 'f0' * 20}}}
RA8P1_IDS = {'vfs-explorer': 'org.tikuos.vfs-explorer', 'magnify': 'org.tikuos.magnify'}
RA8P1_LIGHT = ['menu', *APP_KEYS, 'widget-clock', 'widget-calendar']
RA8P1_KEYS = [*RA8P1_LIGHT, *(states.DARK + key for key in RA8P1_LIGHT)]
RA8P1_LAYOUT = states.LAYOUTS['ra8p1']


class Ra8p1Desk(ScreenDesk):
    """The scripted desktop of the EK-RA8P1's profile: VFS Explorer and
    Magnify open under their package IDs, and ``launch_log`` lists what was
    written to /surface/launch.  The fixture package cannot be installed."""
    profile, launched, layout = RA8P1['profile'], RA8P1_IDS, RA8P1_LAYOUT

    def __init__(self):
        self.launch_log = []
        super().__init__()

    def on_launch(self, value):
        self.launch_log.append(value)
        return super().on_launch(value)

    def install(self, data):
        raise AssertionError('a package was installed on a board without a fixture source')


def ra8p1_desk():
    return base.ra8p1_desktop(Ra8p1Desk)


class Ra8p1Tests(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)
        self.refs = Path(self.dir.name) / 'references'

    def go(self, d, out, *selected):
        results, ok = states.run_screens(d.drv, d, list(selected or RA8P1_KEYS), RA8P1, None,
                                         Path(self.dir.name) / out, self.refs)
        return {result['key']: result for result in results}, ok

    def test_board_has_the_states_that_show_neither_weather_news_nor_the_editor(self):
        self.assertEqual(['inventory', *RA8P1_KEYS], states.checks('ra8p1'))
        self.assertEqual(['inventory', *KEYS], states.checks(BOARD))
        self.assertEqual(['inventory', *KEYS], states.checks('another'))
        # The list of Widgets preferences with the pane beside it, and the
        # rows of the Task Manager with the names of the processes.
        apps = {**LAYOUT['apps'],
                'widgets-prefs': ((200, 30), ((498, 42, 96, 24), (16, 174, 586, 268))),
                'task-manager': ((200, 30), ((12, 36, 300, 24), (16, 92, 229, 254),
                                            (254, 66, 360, 250)))}
        self.assertEqual({**LAYOUT, 'wallpaper': None, 'weather': None, 'apps': apps},
                         RA8P1_LAYOUT)
        self.assertEqual(LAYOUT, states.LAYOUTS[BOARD])

    def test_reference_of_a_candidate_without_the_files_names_none(self):
        self.assertEqual({'foundation': 'f0' * 20, 'assets': 'none', 'fixture': 'none'},
                         states.identity(RA8P1, None))
        self.assertEqual({**NAMES, 'fixture': 'none'}, states.identity(CANDIDATE, None))
        self.assertEqual({**NAMES, 'assets': 'none'}, states.identity(RA8P1, base.BUNDLE))

    def test_selection_of_the_board_needs_no_fixture_package(self):
        refusal = states.refusal
        self.assertIsNone(refusal(RA8P1_KEYS, RA8P1, None, 'ra8p1'))
        self.assertIsNone(refusal(['inventory', 'menu'], RA8P1, None))
        self.assertEqual('rest, news, dark-forecast: not among the states of board ra8p1',
                         refusal(['dark-forecast', 'menu', 'news', 'rest'], RA8P1, None, 'ra8p1'))
        self.assertEqual('widget-sketch: not among the states of board ra8p1',
                         refusal(['widget-sketch'], RA8P1, None))
        self.assertEqual('the manifest is for board ra8p1, and the run is for p4x_function_ev',
                         refusal(['menu'], RA8P1, None, BOARD))
        self.assertEqual('the manifest is for board p4x_function_ev, and the run is for ra8p1',
                         refusal(['menu'], CANDIDATE, base.BUNDLE, 'ra8p1'))
        self.assertIsNone(refusal(['menu'], CANDIDATE, base.BUNDLE, BOARD))
        self.assertEqual('unknown state: zoom', refusal(['zoom', 'rest'], RA8P1, None, 'ra8p1'))

    def test_scene_parks_weather_and_arms_no_fixture(self):
        d = ra8p1_desk()
        guard = d.guard()
        guard.__enter__()
        self.addCleanup(lambda: guard._restore())
        made = states.scene(d.drv, guard, None, RA8P1_LAYOUT, (W, H), RA8P1['profile'])
        self.assertEqual(((834, 120, 286, 344), (834, 120, 362, 537), {'7'}, None),
                         (d.frames['4'], d.frames['5'], d.minimized, d.focus))
        self.assertEqual((None, None, [STRIP, TRASH, [1, 2, 3, 4]]),
                         (made.weather, made.updated(), made.masks(made.updated(), [1, 2, 3, 4])))
        self.assertEqual((None, [RA8P1_LAYOUT['empty']]), (d.armed, d.taps))
        states._aside(d.drv, made)
        self.assertEqual((834, 120, 286, 344), d.frames['4'])
        guard._restore()
        self.assertEqual(([], None), (guard.problems, guard.refused))
        self.assertEqual(d.entry, d.saved())

    def test_every_state_of_the_board_is_proposed_then_matched_and_the_desktop_restored(self):
        first, second = ra8p1_desk(), ra8p1_desk()
        by, ok = self.go(first, 'first')
        self.assertEqual((['inventory', *RA8P1_KEYS], True), (list(by), ok))
        for key in RA8P1_KEYS:
            with self.subTest(key=key):
                detail = by[key]['detail']
                self.assertEqual(('failed', f'no reference at {self.refs / "ra8p1" / (key + ".json")}'),
                                 (by[key]['status'], detail['reason']))
                self.assertNotIn('offline', detail)
                record = screens.load_reference(
                    Path(self.dir.name) / 'first' / f'{key}.reference.json')
                self.assertEqual(('none', 'none'), (record['assets'], record['fixture']))
        programs_launched = [RA8P1_IDS.get(name, name) for name in states.APPS]
        self.assertEqual(programs_launched * 2, first.launch_log)
        self.assertEqual((first.entry, None, None), (first.saved(), first.panel, first.armed))
        states.promote(Path(self.dir.name) / 'first', self.refs / 'ra8p1')
        by, ok = self.go(second, 'second')
        self.assertEqual(({'passed'}, True), ({result['status'] for result in by.values()}, ok))
        self.assertEqual({'state', 'match', 'sha256'}, set(by['dark-app-magnify']['detail']))
        self.assertEqual(second.entry, second.saved())

    def test_program_the_profile_does_not_list_fails_its_state(self):
        d = ra8p1_desk()
        with mock.patch.dict(programs.PROGRAMS, {RA8P1['profile']: tuple(
                entry for entry in programs.PROGRAMS[RA8P1['profile']]
                if entry[0] != 'org.tikuos.magnify')}):
            by, ok = self.go(d, 'out', 'app-magnify', 'app-orbit')
        self.assertEqual(('failed', f'the profile {RA8P1["profile"]} has no program magnify'),
                         (by['app-magnify']['status'], by['app-magnify']['detail']))
        self.assertEqual(('failed', True, ['orbit']),
                         (by['app-orbit']['status'], ok, d.launch_log))
        self.assertEqual(d.entry, d.saved())


# The S31 Korvo-1's candidate, its states and what a run writes.
S31 = {**base.S31, 'repositories': {'foundation': {'revision': 'f0' * 20}}}
S31_LAYOUT = states.LAYOUTS['esp32s31_korvo1']
S31_APPS = ('basic-launcher', 'datetime-prefs', 'widgets-prefs', 'mouse-prefs', 'touch-prefs',
            'image', 'vfs-explorer', 'orbit', 'magnify')
S31_LIGHT = ['menu', *(f'app-{name}' for name in S31_APPS), 'widget-clock', 'widget-calendar']
S31_KEYS = [*S31_LIGHT, *(states.DARK + key for key in S31_LIGHT)]
# The settings of FIXED the user of the scripted desktop has at another
# value: every one but the Deskbar's edge.
CHANGED = sorted(path for path, value in FIXED.items()
                 if {**USER, run.AUTO_SNAP: '0', run.SNAP_ON_RELEASE: '1'}.get(path) != value)


class S31Desk(ScreenDesk):
    """The scripted desktop of the S31 Korvo-1: a panel of 800 by 480 with
    the Deskbar and the programs of its layout, no fixture source, no
    network state, nothing under /surface/sync and no radar record."""
    profile, launched, layout = S31['profile'], {}, S31_LAYOUT
    width, height, sizes = 800, 480, {**APP_SIZES, 'image': (796, 455)}
    menu_box = (466, 62, 188, 402)

    def __init__(self):
        super().__init__()
        # The Weather widget of the user, left of where a frame write stops.
        self.frames['4'] = (340, 40, 286, 344)
        self.entry = self.saved()

    def install(self, data):
        raise AssertionError('a package was installed on a board without a fixture source')


def s31_desk():
    d = base.s31_desktop(S31Desk)
    for path in [path for path in d.board.nodes
                 if path == run.NET_STATE or path == run.RADAR
                 or path.startswith(run.WEATHER_SYNC + '/')]:
        del d.board.nodes[path]
    d.drv.save = run.SAVE_SECONDS['esp32s31_korvo1']
    return d


def writes(d, path):
    """The values written to ``path`` on the scripted board, in order."""
    return [line.split(' ', 2)[2] for line in d.board.executed
            if line.startswith(f'write {path} ')]


class S31Tests(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)
        self.refs = Path(self.dir.name) / 'references'

    def go(self, d, out, *selected, candidate=S31):
        results, ok = states.run_screens(d.drv, d, list(selected or S31_KEYS), candidate, None,
                                         Path(self.dir.name) / out, self.refs)
        return {result['key']: result for result in results}, ok

    def test_widgets_are_put_on_the_desktop_once_for_all_the_states(self):
        d = s31_desk()
        d.settings[run.ON_DESKTOP] = '0'
        d.entry = d.saved()
        _by, ok = self.go(d, 'out', 'menu', 'app-orbit')
        self.assertTrue(ok)
        self.assertEqual(['1', '0'], writes(d, run.ON_DESKTOP))
        self.assertEqual(d.entry, d.saved())

    def test_board_has_the_states_of_the_ek_ra8p1_whose_programs_it_places(self):
        self.assertEqual(['inventory', *S31_KEYS], states.checks('esp32s31_korvo1'))
        self.assertEqual(set(S31_APPS), set(S31_LAYOUT['apps']))
        self.assertEqual((None, None, (666, 21, 134), (644, 62, 156, 418)),
                         (S31_LAYOUT['wallpaper'], S31_LAYOUT['weather'], S31_LAYOUT['deskbar'],
                          S31_LAYOUT['strip']))
        self.assertEqual((800, 480), run.SCREENS['esp32s31_korvo1'])
        for name, (corner, _masks) in S31_LAYOUT['apps'].items():
            with self.subTest(name=name):
                self.assertLess(corner[0] + 190, 644)
        self.assertIsNone(states.refusal(S31_KEYS, S31, None, 'esp32s31_korvo1'))
        self.assertEqual('app-browser, app-task-manager: not among the states of board '
                         'esp32s31_korvo1',
                         states.refusal(['app-task-manager', 'menu', 'app-browser'], S31, None,
                                        'esp32s31_korvo1'))

    def test_every_state_of_the_board_is_proposed_then_matched_and_the_desktop_restored(self):
        first, second = s31_desk(), s31_desk()
        by, ok = self.go(first, 'first')
        self.assertEqual((['inventory', *S31_KEYS], True), (list(by), ok))
        for key in S31_KEYS:
            with self.subTest(key=key):
                self.assertEqual(('failed', f'no reference at '
                                  f'{self.refs / "esp32s31_korvo1" / (key + ".json")}'),
                                 (by[key]['status'], by[key]['detail']['reason']))
                record = screens.load_reference(
                    Path(self.dir.name) / 'first' / f'{key}.reference.json')
                self.assertEqual((800, 480, 'none', 'none'),
                                 (record['width'], record['height'], record['assets'],
                                  record['fixture']))
        self.assertEqual((first.entry, None, None), (first.saved(), first.panel, first.armed))
        states.promote(Path(self.dir.name) / 'first', self.refs / 'esp32s31_korvo1')
        by, ok = self.go(second, 'second')
        self.assertEqual(({'passed'}, True), ({result['status'] for result in by.values()}, ok))
        self.assertEqual(second.entry, second.saved())

    def test_menu_is_closed_by_the_tap_after_its_state(self):
        d = s31_desk()
        _by, ok = self.go(d, 'out', 'menu')
        self.assertEqual((True, False, d.entry), (ok, d.menu, d.saved()))
        # The point tapped is clear of the menu, of the Deskbar, of the
        # Trash, of a widget at its place and of each program's window.
        x, y = S31_LAYOUT['empty']
        boxes = [d.menu_box, (*S31_LAYOUT['deskbar'], 480), S31_LAYOUT['trash'],
                 (*S31_LAYOUT['widget'], 256, 254),
                 *((*corner, *d.sizes[name]) for name, (corner, _masks)
                   in S31_LAYOUT['apps'].items() if d.sizes[name][0] < 600)]
        for bx, by, w, h in boxes:
            with self.subTest(box=(bx, by, w, h)):
                self.assertFalse(bx <= x < bx + w and by <= y < by + h)

    def test_fixed_settings_are_written_once_for_the_run_and_put_back_after_it(self):
        d = s31_desk()
        _by, ok = self.go(d, 'out')
        self.assertTrue(ok)
        # The user has the dark theme, the one of the last states.
        self.assertEqual(['light', 'dark'], writes(d, run.THEME))
        for path in CHANGED:
            if path != run.THEME:
                with self.subTest(path=path):
                    self.assertEqual([FIXED[path], d.entry[0][path]], writes(d, path))
        self.assertEqual([], writes(d, states.DESKBAR_EDGE))
        # A state still puts back the other settings it writes: the Clock's
        # mode, in both themes.
        self.assertEqual(['digital', 'analog'] * 2, writes(d, programs.CLOCK_MODE))

    def test_other_boards_put_the_fixed_settings_back_after_each_state(self):
        d = ra8p1_desk()
        results, ok = states.run_screens(d.drv, d, ['menu', 'app-orbit'], RA8P1, None,
                                         Path(self.dir.name) / 'out', self.refs)
        self.assertTrue(ok)
        self.assertEqual(['0', '1', '0', '1'], writes(d, states.DESKBAR_CLOCK))
        self.assertEqual(['light', 'dark'] * 2, writes(d, run.THEME))

    def test_one_state_run_alone_puts_the_fixed_settings_back(self):
        d = s31_desk()
        by, ok = self.go(d, 'out', 'dark-app-orbit')
        self.assertEqual((['inventory', 'dark-app-orbit'], True), (list(by), ok))
        self.assertEqual(d.entry, d.saved())
        self.assertEqual([], writes(d, run.THEME))

    def test_fixed_setting_that_does_not_come_back_fails_the_last_state(self):
        d = s31_desk()
        take = d.board.on_write[states.DESKBAR_CLOCK]
        d.board.on_write[states.DESKBAR_CLOCK] = lambda value: take(value) if value == '0' else None
        by, ok = self.go(d, 'out', 'menu', 'app-orbit')
        self.assertFalse(ok)
        self.assertEqual('failed', by['menu']['status'])
        self.assertIsInstance(by['menu']['detail'], dict)
        self.assertEqual('failed', by['app-orbit']['status'])
        self.assertRegex(by['app-orbit']['detail'],
                         f"^no reference at {self.refs / 'esp32s31_korvo1' / 'app-orbit.json'}; "
                         f"record to review .*; cleanup: {states.DESKBAR_CLOCK} reads '0' after "
                         "restoring '1'$")
        self.assertEqual({**d.entry[0], states.DESKBAR_CLOCK: '0'}, d.settings)

    def test_timezone_that_does_not_come_back_is_named_without_its_value(self):
        d = s31_desk()
        take = d.board.on_write[states.TIMEZONE]
        d.board.on_write[states.TIMEZONE] = lambda value: take(value) if value == 'UTC' else None
        by, ok = self.go(d, 'out', 'menu')
        self.assertFalse(ok)
        self.assertRegex(by['menu']['detail'], f'; cleanup: {states.TIMEZONE} differs from the '
                         'value saved on entry$')
        self.assertNotIn(USER[states.TIMEZONE], by['menu']['detail'])

    def test_fixed_setting_that_does_not_come_back_fails_a_state_that_matched(self):
        first, d = s31_desk(), s31_desk()
        self.go(first, 'first', 'menu')
        states.promote(Path(self.dir.name) / 'first', self.refs / 'esp32s31_korvo1')
        take = d.board.on_write[states.MOTION]
        d.board.on_write[states.MOTION] = lambda value: take(value) if value == '1' else None
        by, ok = self.go(d, 'out', 'menu')
        self.assertEqual((False, 'failed', f"cleanup: {states.MOTION} reads '1' after "
                          "restoring '0'"),
                         (ok, by['menu']['status'], by['menu']['detail']))

    def test_state_that_leaves_the_desktop_changed_gets_the_fixed_settings_back_at_once(self):
        d = s31_desk()
        take = d.board.on_write[programs.CLOCK_MODE]
        d.board.on_write[programs.CLOCK_MODE] = (
            lambda value: take(value) if value == 'digital' else None)
        by, ok = self.go(d, 'out', 'menu', 'widget-clock', 'widget-calendar')
        self.assertFalse(ok)
        self.assertEqual(('failed', 'blocked', 'the desktop was not restored after widget-clock'),
                         (by['widget-clock']['status'], by['widget-calendar']['status'],
                          by['widget-calendar']['detail']))
        self.assertIn(f"{programs.CLOCK_MODE} reads 'digital' after restoring 'analog'",
                      by['widget-clock']['detail'])
        self.assertEqual({path: d.entry[0][path] for path in FIXED},
                         {path: d.settings[path] for path in FIXED})
        self.assertEqual([], writes(d, states.CALENDAR_OPEN))

    def test_settings_that_cannot_be_read_fail_the_first_state_and_change_nothing(self):
        d = s31_desk()
        d.board.nodes[states.ICON_SIZE] = lambda: (_ for _ in ()).throw(OSError('gone'))
        by, ok = self.go(d, 'out', 'menu', 'app-orbit')
        self.assertTrue(ok)
        self.assertEqual(('failed', 'blocked', 'the settings of the board were not read for menu'),
                         (by['menu']['status'], by['app-orbit']['status'],
                          by['app-orbit']['detail']))
        self.assertEqual([], [line for line in d.board.executed if line.startswith('write ')])

    def test_run_that_ends_by_an_error_of_the_bench_puts_the_fixed_settings_back(self):
        d = s31_desk()
        with mock.patch.object(states, 'compare', side_effect=KeyError('bench')):
            with self.assertRaises(KeyError):
                self.go(d, 'out', 'menu', 'app-orbit')
        self.assertEqual(d.entry[0], d.settings)


class SceneTests(Case):
    def enter(self, wallpaper=states.PLAIN):
        self.guard = self.d.guard()
        self.guard.__enter__()
        self.addCleanup(lambda: self.guard._restore())
        return states.scene(self.d.drv, self.guard, base.BUNDLE, LAYOUT, (W, H),
                            CANDIDATE['profile'], wallpaper)

    def test_scene_fixes_the_settings_and_clears_the_desktop(self):
        d = self.d
        made = self.enter()
        self.assertEqual({**FIXED, states.WALLPAPER: 'none'},
                         {path: d.settings[path] for path in [*FIXED, states.WALLPAPER]})
        self.assertEqual(FIXED, dict(states.FIXED))
        self.assertEqual(((159, 96, 286, 344), (834, 96, 362, 537), {'7'}, None),
                         (d.frames['4'], d.frames['5'], d.minimized, d.focus))
        self.assertEqual([LAYOUT['empty']], d.taps)
        self.assertEqual(((W, H), CANDIDATE['profile'], '4', (159, 96, 286, 344)),
                         (made.screen, made.profile, made.weather['id'], made.weather['frame']))
        self.assertEqual([STRIP, TRASH, [1, 2, 3, 4]], made.masks([1, 2, 3, 4]))
        self.assertEqual((UPDATED, [10 + 147, 20 + 84, 120, 14]),
                         (made.updated(), made.updated((10, 20, 286, 344))))
        self.guard._restore()
        self.assertEqual([], self.guard.problems)
        self.restored()

    def test_scene_takes_the_wallpaper_it_is_given(self):
        self.enter(LAYOUT['wallpaper'])
        self.assertEqual('/system/wallpapers/dune.jpg', self.d.settings[states.WALLPAPER])

    def test_private_settings_stay_out_of_a_failure(self):
        self.assertEqual({run.WEATHER_LOCATION, programs.CLIPBOARD, states.TIMEZONE},
                         set(states.PRIVATE))
        self.assertLess(states.SETTINGS.index(states.TIMEZONE),
                        states.SETTINGS.index(states.WALLPAPER))
        self.assertEqual(states.WALLPAPER, states.SETTINGS[-1])

    def test_deskbar_that_is_not_where_the_states_expect_it_fails(self):
        self.d.fixed_edge = True
        self.d.settings[states.DESKBAR_EDGE] = 'bottom'
        with self.assertRaisesRegex(run.CheckFailed, f'{states.DESKBAR_EDGE} does not read'):
            self.enter()
        self.d = ScreenDesk()
        self.d.board.nodes[programs.DESKBAR_FRAME] = '856,21,200,203\n'
        with self.assertRaisesRegex(run.CheckFailed, r'the Deskbar is at \(856, 21, 200, 203\); '
                                    r'the states are laid out for one at \(856, 21\), 168 wide'):
            self.enter()
        for frame in ('850,21,168,203', '856,22,168,203'):
            self.d = ScreenDesk()
            self.d.board.nodes[programs.DESKBAR_FRAME] = frame + '\n'
            with self.assertRaisesRegex(run.CheckFailed, 'the Deskbar is at'):
                self.enter()
        # Its height follows the windows of the user.
        self.d = ScreenDesk()
        self.d.board.nodes[programs.DESKBAR_FRAME] = '856,21,168,260\n'
        self.enter()

    def test_widget_that_is_not_parked_or_program_that_stays_fails(self):
        self.d.no_park = True
        with self.assertRaisesRegex(run.CheckFailed, 'the other widgets parked under the Deskbar '
                                    r"and the program windows minimized: not seen in 1 s; last "
                                    r"read \['5'\]"):
            self.enter()
        self.d = ScreenDesk()
        self.d.no_minimize = True
        with self.assertRaisesRegex(run.CheckFailed, r"last read \['7'\]"):
            self.enter()

    def test_minimized_and_hidden_windows_are_left_as_they_are(self):
        d = self.d
        d.minimized.add('7')
        d.hidden.add('5')
        d.focus = None
        d.entry = d.saved()
        self.enter()
        self.assertEqual((72, 63, 362, 537), d.frames['5'])
        self.assertEqual([], [line for line in d.board.executed if '/minimized' in line])
        self.guard._restore()
        self.assertEqual({'7'}, d.minimized)
        self.restored()

    def test_each_program_window_is_shown_again(self):
        d = self.d
        d.frames['9'], d.titles['9'] = (500, 190, 420, 320), 'Calculator'
        d.order.append('9')
        d.focus = '9'
        d.entry = d.saved()
        self.enter()
        self.assertEqual({'7', '9'}, d.minimized)
        self.guard._restore()
        self.assertEqual(['write /surface/windows/9/minimized 0',
                          'write /surface/windows/7/minimized 0'],
                         [line for line in d.board.executed if line.endswith('/minimized 0')])
        self.assertEqual([], self.guard.problems)
        self.restored()

    def test_widget_with_the_focus_is_waited_for(self):
        d = self.d
        d.focus, d.focus_until = '4', d.clock() + 3.0
        d.entry = d.saved()
        start = d.clock()
        self.enter()
        self.assertIsNone(d.focus)
        self.assertGreaterEqual(d.clock() - start, 3.0)
        d = self.d = ScreenDesk()
        d.focus, d.focus_until = '4', 10 ** 9
        with self.assertRaisesRegex(run.CheckFailed, "no focused window: not seen in 6 s; last "
                                    r"read \['Weather'\]"):
            self.enter()
        self.assertEqual(6.0, states.FOCUS_DEADLINE)

    def test_settle_waits_for_the_frames_to_stop(self):
        d = self.d
        d.dirty_until = d.clock() + 1.2
        start = d.clock()
        states.settle(d.drv)
        self.assertGreaterEqual(d.clock() - start, 1.5)
        self.assertLess(d.clock() - start, 2.5)
        start = d.clock()
        states.settle(d.drv)
        self.assertEqual(0.5, round(d.clock() - start, 3))
        # A desktop that never stops is waited for no longer than SETTLE.
        d.dirty_until = 10 ** 9
        start = d.clock()
        states.settle(d.drv)
        self.assertEqual((4.0, 0.5, 4.0), (round(d.clock() - start, 3), states.QUIET,
                                           states.SETTLE))
        d.no_timing = True
        with self.assertRaisesRegex(driver.RecordError, '/surface/timing has no frame_count'):
            states.settle(d.drv)

    def test_capture_waits_for_the_frames_a_state_still_draws(self):
        self.d.dirty_for = 1.5
        self.go('forecast', 'window')
        self.assertEqual([False, False], [shot['drawing'] for shot in self.d.shots])

    def test_frame_write_that_shows_late_is_waited_for(self):
        self.accept('forecast', 'window', 'keyboard', 'news')
        d = self.d
        d.place_lag, d.noise = 0.4, 50
        by = self.go('forecast', 'window', 'keyboard', 'news')
        self.assertEqual(['passed'] * 4, [by[key]['status'] for key in by if key != 'inventory'],
                         [by[key]['detail'] for key in by])
        self.restored()

    def test_window_that_is_gone_cannot_be_placed(self):
        with self.assertRaisesRegex(run.CheckFailed, '^the reader is not in '
                                    '/surface/windows/list$'):
            states._place(self.d.drv, '77', (1, 2), 'the reader')

    def test_line_noise_before_the_run_is_passed_by_the_resync(self):
        self.d.board.out += b'half a rep'
        self.assertEqual('passed', self.go('inventory')['inventory']['status'])


class StateTests(Case):
    def test_radar_is_left_for_forecast_and_the_tile_released(self):
        d = self.d
        self.go('radar')
        self.assertIn('fixture=release:tile', d.control)
        self.assertEqual((None, ('radar', 'ready', 1)), (d.shots[0]['focus'], d.shots[0]['radar']))
        self.assertLess(d.control.index('fixture=release:tile'), d.control.index('capture=hold'))
        self.assertEqual(('forecast', 0), (d.view, d.images))
        self.restored()

    def test_radar_that_does_not_get_ready_fails_and_is_left(self):
        self.d.break_tile = True
        self.failed('radar', 'Radar ready on the fixture tile')
        self.assertEqual([], self.d.shots)
        self.assertEqual('forecast', self.d.view)
        self.restored()

    def test_program_that_is_not_over_weather_fails(self):
        with mock.patch.dict(LAYOUT, {'program': (500, 140)}):
            self.failed('window', r'Calculator at \(500, 140, 420, 320\) is not over Weather at '
                        r'\(159, 96, 286, 344\)')
        self.assertEqual([], self.d.shots)
        self.restored()

    def test_program_that_does_not_open_or_is_not_placed_fails(self):
        self.d.break_launch = True
        self.failed('window', "one focused window titled 'Calculator' for calculator: not seen "
                    'in 5 s')
        d = self.d = ScreenDesk()
        d.board.on_write['/surface/windows/9/frame'] = lambda value: None
        self.failed('window', r'Calculator at \(290, 140, 420, 320\): not seen in 1 s')
        self.restored()

    def test_held_drag_is_released_and_weather_put_back(self):
        d = self.d
        self.go('drag')
        downs = [verb for verb in d.control if verb.startswith(('down', 'up'))]
        self.assertEqual(2, len(downs))
        self.assertLess(d.control.index(downs[0]), d.control.index('capture=hold'))
        self.assertLess(d.control.index('capture=off'), d.control.index(downs[1]))
        self.assertEqual((47, (-40, 0)), (states.DRAG_START, states.DRAG_TRAVEL))
        self.restored()

    def test_drag_that_does_not_hold_weather_where_the_guide_shows_fails(self):
        self.d.break_flat = True
        self.d.break_jump = True
        self.failed('drag', r'Weather held at \(19, 96, 286, 344\): not seen in 1 s')
        self.assertEqual([], self.d.shots)
        self.restored()

    def test_menu_is_opened_by_its_button_and_closed_by_a_tap_on_the_desktop(self):
        d = self.d
        self.go('menu')
        self.assertEqual([LAYOUT['empty'], MENU, LAYOUT['empty']], d.taps)
        self.assertEqual((84, 22), states.MENU_BUTTON)
        self.restored()

    def test_menu_is_closed_when_the_capture_fails(self):
        d = self.d
        d.lose_hold = True
        self.failed('menu', 'EIO')
        self.assertEqual([LAYOUT['empty'], MENU, LAYOUT['empty']], d.taps)
        self.assertFalse(d.menu)
        self.restored()

    def test_hidden_keyboard_is_shown_by_its_button_and_hidden_again(self):
        d = self.d
        self.go('keyboard')
        self.assertEqual([LAYOUT['empty'], BUTTON, HIDE], d.taps)
        self.assertTrue(d.kb_hidden)
        self.assertEqual((BUTTON, HIDE), states.keyboard_points((W, H)))
        self.assertEqual(((288, 216), (306, 232)), states.keyboard_points((320, 240)))
        self.restored()

    def test_keyboard_that_shows_by_itself_is_not_touched(self):
        # At once; late, when a tap on the button's place would hide it; and
        # with the editor fitted late, when a frame write would keep its height.
        for delay, lag in ((0.0, 0.0), (1.5, 0.0), (0.0, 1.5), (1.0, 1.0)):
            with self.subTest(delay=delay, lag=lag):
                d = self.d = ScreenDesk()
                d.kb_hidden, d.kb_delay, d.kb_lag = False, delay, lag
                d.entry = d.saved()
                by = self.go('keyboard')
                self.assertEqual([LAYOUT['empty']], d.taps)
                self.assertEqual((True, (240, 21, 570, 379)),
                                 (d.shots[0]['keyboard'], d.shots[0]['frames']['30']))
                self.assertEqual('no reference at', by['keyboard']['detail']['reason'][:15])
                self.assertFalse(d.kb_hidden)
                self.restored()

    def test_keyboard_shown_either_way_is_one_picture(self):
        self.accept('keyboard')
        d = self.d
        d.kb_hidden, d.noise = False, 50
        d.entry = d.saved()
        self.assertEqual('passed', self.go('keyboard')['keyboard']['status'])
        self.restored()

    def test_editor_that_is_not_fitted_above_the_keyboard_fails(self):
        self.d.no_fit = True
        self.failed('keyboard', r'Edit at \(240, 21, 570, 379\) above the touch keyboard: not '
                    r'seen in 2 s; last read \(240, 21, 570, 435\)')
        self.assertEqual([], self.d.shots)
        self.restored()
        d = self.d = ScreenDesk()
        d.kb_hidden, d.no_fit = False, True
        d.entry = d.saved()
        self.failed('keyboard', r'Edit fitted above the touch keyboard at \(21, 570, 379\): not '
                    r'seen in 2 s; last read \(227, 55, 570, 435\)')
        self.restored()

    def test_paired_keyboard_blocks_the_state(self):
        d = self.d
        d.paired = True
        by = self.go('keyboard', 'news')
        self.assertEqual(('blocked', 'a keyboard is paired with the board: the touch keyboard '
                          'stays closed while it is, and whether the user also hid it cannot be '
                          'read'), (by['keyboard']['status'], by['keyboard']['detail']))
        self.assertEqual([LAYOUT['empty']], d.taps[:1])
        self.assertNotIn(BUTTON, d.taps)
        self.assertEqual('failed', by['news']['status'])
        self.assertTrue(d.kb_hidden)
        self.assertTrue(self.ok)
        self.restored()

    def test_keyboard_that_does_not_show_fails(self):
        self.d.no_keyboard = True
        self.failed('keyboard', 'the touch keyboard after a tap on its button: not seen in 2 s')
        self.assertEqual([], self.d.shots)

    def test_keyboard_that_cannot_be_hidden_again_is_a_cleanup_problem(self):
        self.d.sticky_keyboard = True
        by = self.go('keyboard', 'news')
        self.assertIn('the touch keyboard hidden by its Hide key: not seen in 2 s',
                      by['keyboard']['detail'])
        self.assertEqual('blocked', by['news']['status'])
        self.assertFalse(self.ok)

    def test_caret_is_left_out_where_the_editor_is_fitted(self):
        self.d.kb_lag = 0.7
        self.go('keyboard')
        record = json.loads((self.out / 'keyboard.reference.json').read_text())
        self.assertEqual([240 + 36, 21 + 56, 12, 30], record['masks'][2])
        self.assertEqual((240, 21, 570, 379), self.d.shots[0]['frames']['30'])
        self.assertEqual(((240, 21, 570, 379), (36, 56, 12, 30)),
                         (LAYOUT['editor'], LAYOUT['caret']))

    def test_keyboard_is_hidden_with_the_editor_focused_again(self):
        d = self.d
        with d.guard() as guard:
            d.on_launch(states.EDITOR)
            guard.pointer('tap', *BUTTON)
            self.assertTrue(d.keyboard())
            d.raise_('4')
            self.assertFalse(d.keyboard())
            d.kb_hidden = False
            states._hide_keyboard(d.drv, guard, '30', (W, H))
            self.assertEqual(('30', True), (d.focus, d.kb_hidden))
            self.assertIn('write /surface/windows/30/focused 1', d.board.executed)
            d.no_keyboard = True
            with self.assertRaisesRegex(run.CheckFailed, 'the touch keyboard with the editor '
                                        'focused: not seen in 2 s'):
                states._hide_keyboard(d.drv, guard, '30', (W, H))

    def test_news_is_captured_once_the_released_photo_is_laid_out(self):
        d = self.d
        d.layout_reads, d.flat_reads = 6, 3
        self.go('news')
        self.assertEqual(('ready', 225), d.shots[0]['photo'])
        self.assertLess(d.control.index('fixture=release:photo'), d.control.index('capture=hold'))
        self.assertEqual([], d.reloads)
        self.restored()

    def test_photo_that_is_not_loaded_fails_at_once(self):
        self.d.photo_error = True
        self.failed('news', 'the photo of the first article after its release: the photo was '
                    'not loaded')
        self.assertEqual([], self.d.shots)
        self.restored()

    def test_photo_that_stays_away_fails_at_the_deadline(self):
        self.d.no_photo = True
        self.failed('news', 'the photo of the first article after its release: not seen in 15 s')

    def test_news_widget_gets_its_own_feed_back(self):
        d = self.d
        d.shared = True
        self.go('news')
        self.assertEqual([('1', None)], d.reloads)


class CompareTests(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)
        self.root = Path(self.dir.name)
        self.frame = screens.Frame(4, 2, bytes(range(16)))

    def test_identity_names_the_foundation_the_image_and_the_fixture(self):
        self.assertEqual(NAMES, states.identity(CANDIDATE, base.BUNDLE))
        for repositories in (None, {}, {'foundation': None}, {'foundation': {}},
                             {'foundation': {'revision': ''}}, {'foundation': {'revision': 7}}):
            with self.subTest(repositories=repositories):
                with self.assertRaisesRegex(run.CheckFailed, 'the candidate manifest names no '
                                            'foundation revision'):
                    states.identity({**CANDIDATE, 'repositories': repositories}, base.BUNDLE)

    def test_selection_that_cannot_start_is_refused(self):
        refusal = states.refusal
        self.assertIsNone(refusal(KEYS, CANDIDATE, base.BUNDLE))
        self.assertIsNone(refusal(['inventory', 'news'], CANDIDATE, base.BUNDLE))
        self.assertEqual('unknown state: apps, zoom',
                         refusal(['zoom', 'rest', 'apps'], CANDIDATE, base.BUNDLE))
        self.assertEqual('a screen comparison needs --target-manifest',
                         refusal(['rest'], None, base.BUNDLE))
        self.assertEqual('no states are laid out for board ek_ra8p1',
                         refusal(['rest'], {**CANDIDATE, 'board': 'ek_ra8p1'}, base.BUNDLE))
        self.assertEqual('a screen comparison needs the fixture package beside the candidate',
                         refusal(['rest'], CANDIDATE, None))
        self.assertEqual('the candidate manifest names no foundation revision',
                         refusal(['rest'], base.CANDIDATE, base.BUNDLE))
        self.assertEqual(['inventory', 'rest', 'forecast', 'radar', 'window', 'drag', 'menu',
                          'keyboard', 'news'], [key for key, _label in states.CATEGORIES][:9])
        self.assertEqual(('tikusurface-screens', 'rest'), (states.SUITE, states.PICTURED))
        self.assertEqual(
            ['The board is the candidate', 'The desktop at rest on its wallpaper',
             'Forecast in Hourly', 'Radar with its tile', 'A program window over Weather',
             'Weather held mid-drag with a snap guide', 'The Deskbar menu', 'The touch keyboard',
             'News after the delayed photo'],
            [label for _key, label in states.CATEGORIES][:9])
        labels = dict(states.CATEGORIES)
        self.assertEqual(('The program orbit', 'The widget clock',
                          'The program orbit, in the dark theme',
                          'The Deskbar menu, in the dark theme'),
                         (labels['app-orbit'], labels['widget-clock'], labels['dark-app-orbit'],
                          labels['dark-menu']))
        layout = states.LAYOUTS['p4x_function_ev']
        self.assertEqual(
            {'wallpaper': '/system/wallpapers/dune.jpg', 'deskbar': (856, 21, 168),
             'strip': (834, 62, 190, 538), 'shadow': 10, 'trash': (147, 21, 49, 54),
             'empty': (700, 560), 'weather': (159, 96), 'updated': (147, 84, 120, 14),
             'program': (290, 140), 'reader': (2, 40), 'editor': (240, 21, 570, 379),
             'caret': (36, 56, 12, 30), 'widget': (300, 120)},
            {name: value for name, value in layout.items() if name not in ('apps', 'widgets')})
        self.assertEqual((list(states.APPS), list(states.WIDGETS)),
                         (list(layout['apps']), list(layout['widgets'])))

    def test_every_program_has_a_state_or_a_reason_for_none(self):
        named = [entry[0] for entry in programs.PROGRAMS[CANDIDATE['profile']]]
        told = [*states.APPS, *states.UNPICTURED, *programs.EXCLUDED]
        self.assertEqual(sorted(named), sorted(name for name in told if name in named))
        self.assertEqual(len(set(told)), len(told))
        # The three with a reason of their own are shown by one of the first states.
        self.assertEqual({'calculator': 'the state window shows it',
                          'org.tikuos.edit': 'the state keyboard shows it',
                          'news': 'the state news shows it'},
                         {name: why for name, why in states.UNPICTURED.items()
                          if why.startswith('the state')})

    def test_record_text_has_a_field_a_line(self):
        record = screens.reference(self.frame, [[0, 0, 1, 1], [2, 1, 2, 1]], NAMES)
        text = states.record_text(record)
        self.assertEqual(record, json.loads(text))
        self.assertEqual(['{', '  "version": 1,', '  "width": 4,', '  "height": 2,',
                          '  "masks": [[0, 0, 1, 1], [2, 1, 2, 1]],'], text.split('\n')[:5])
        self.assertEqual(['  "fixture": "' + NAMES['fixture'] + '"', '}', ''],
                         text.split('\n')[-3:])

    def test_proposal_blanks_what_the_record_leaves_out(self):
        record = screens.reference(self.frame, [[1, 0, 2, 1]], NAMES)
        path = states.propose('rest', self.frame, record, self.root / 'a' / 'b')
        self.assertEqual(str(self.root / 'a' / 'b' / 'rest.reference.json'), path)
        self.assertEqual(record, screens.load_reference(Path(path)))
        picture = screens.unpng((self.root / 'a' / 'b' / 'rest.reference.png').read_bytes())
        self.assertEqual(bytes([0, 1]) + b'\xf8\x1f' * 2 + bytes([6, 7]), picture.row(0))
        self.assertEqual(self.frame.row(1), picture.row(1))
        self.assertEqual(0xf81f, states.BLANK)

    def propose(self, state, masks=(), frame=None):
        frame = frame or self.frame
        record = screens.reference(frame, masks, NAMES)
        states.propose(state, frame, record, self.root / 'attempt')
        return record

    def test_promote_copies_the_checked_proposals(self):
        rest = self.propose('rest', [[1, 0, 2, 1]])
        self.propose('news')
        target = self.root / 'refs' / 'board'
        self.assertEqual(['rest'], states.promote(self.root / 'attempt', target, ['rest']))
        self.assertEqual(['rest.json', 'rest.png'], sorted(p.name for p in target.iterdir()))
        self.assertEqual(rest, screens.load_reference(target / 'rest.json'))
        self.assertEqual((self.root / 'attempt' / 'rest.reference.png').read_bytes(),
                         (target / 'rest.png').read_bytes())
        self.assertEqual(['news', 'rest'], states.promote(self.root / 'attempt', target))
        self.assertEqual(4, len(list(target.iterdir())))
        self.assertEqual(['news', 'rest'], states.promote(self.root / 'attempt', target, []))

    def test_promote_refuses_what_is_not_there_or_does_not_check(self):
        target = self.root / 'refs'
        with self.assertRaisesRegex(ValueError, 'attempt: no proposed reference$'):
            states.promote(self.root / 'attempt', target)
        self.propose('rest')
        self.propose('news')
        with self.assertRaisesRegex(ValueError, 'no proposed reference for drag, menu$'):
            states.promote(self.root / 'attempt', target, ['menu', 'rest', 'drag'])
        # One picture that is not its record's stops every copy.
        other = screens.Frame(4, 2, bytes(range(1, 17)))
        (self.root / 'attempt' / 'rest.reference.png').write_bytes(screens.png(other))
        with self.assertRaisesRegex(ValueError, 'rest.reference.json: the picture beside it '
                                    'does not hash as the record says'):
            states.promote(self.root / 'attempt', target)
        self.assertFalse(target.exists())
        wide = screens.Frame(8, 1, bytes(range(16)))
        (self.root / 'attempt' / 'rest.reference.png').write_bytes(screens.png(wide))
        with self.assertRaisesRegex(ValueError, 'does not hash as the record says'):
            states.promote(self.root / 'attempt', target, ['rest'])
        (self.root / 'attempt' / 'news.reference.json').write_text('{}')
        with self.assertRaisesRegex(ValueError, 'the fields are not those of a reference'):
            states.promote(self.root / 'attempt', target, ['news'])

    def test_sentence_says_why_a_capture_did_not_match(self):
        self.assertEqual('no reference at x; record to review p',
                         states.sentence({'reason': 'no reference at x', 'proposed': 'p'}))
        self.assertEqual('7 pixels differ from the reference, inside 3 x 2 at 10,20',
                         states.sentence({'changed': 7, 'box': [10, 20, 3, 2], 'recorded': {}}))
        self.assertEqual('the pixels hash ' + 'a' * 16 + ' and the reference ' + 'b' * 16 +
                         '; there is no reference picture to show where; the reference was '
                         'recorded with another assets; capture c; difference d; record to '
                         'review p',
                         states.sentence({'sha256': 'a' * 64, 'reference': 'b' * 64,
                                          'recorded': {'assets': 'x'}, 'proposed': 'p',
                                          'difference': 'd', 'capture': 'c'}))


class ToolTests(unittest.TestCase):
    def setUp(self):
        spec = importlib.util.spec_from_file_location('promote_screens_tests',
                                                      ROOT / 'tools/promote_screens.py')
        self.tool = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(self.tool)
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)
        self.root = Path(self.dir.name)

    def run_tool(self, *arguments, references=None):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            status = self.tool.main(list(arguments), references or self.root / 'none')
        return status, out.getvalue(), err.getvalue()

    def test_usage_and_refusals(self):
        status, out, err = self.run_tool(str(self.root))
        self.assertEqual((2, ''), (status, out))
        self.assertIn('usage: promote_screens.py <attempt directory> <board> [state ...]', err)
        self.assertEqual((2, '', 'no states are laid out for board ek_ra8p1\n'),
                         self.run_tool(str(self.root), 'ek_ra8p1'))
        self.assertEqual((1, '', f'{self.root}: no proposed reference\n'),
                         self.run_tool(str(self.root), BOARD))

    def test_tool_takes_its_arguments_from_the_command_line(self):
        done = subprocess.run([sys.executable, '-B', str(ROOT / 'tools/promote_screens.py'),
                               str(self.root), 'ek_ra8p1'], capture_output=True, text=True)
        self.assertEqual((2, '', 'no states are laid out for board ek_ra8p1\n'),
                         (done.returncode, done.stdout, done.stderr))

    def test_proposals_become_the_references_of_the_board(self):
        frame = screens.Frame(4, 2, bytes(range(16)))
        source, target = self.root / 'attempt', self.root / 'references'
        for state in ('rest', 'news'):
            states.propose(state, frame, screens.reference(frame, [], NAMES), source)
        self.assertEqual((0, f'{target / BOARD}: rest\n', ''),
                         self.run_tool(str(source), BOARD, 'rest', references=target))
        self.assertEqual(['rest.json', 'rest.png'],
                         sorted(path.name for path in (target / BOARD).iterdir()))
        self.assertEqual((0, f'{target / BOARD}: news, rest\n', ''),
                         self.run_tool(str(source), BOARD, references=target))
        (source / 'news.reference.json').write_text('{}')
        status, out, err = self.run_tool(str(source), BOARD, references=target)
        self.assertEqual((1, ''), (status, out))
        self.assertIn('the fields are not those of a reference', err)
        # Without a directory given, the tool's is the one beside the suites.
        self.assertEqual(ROOT / 'bench/references', self.tool.REFERENCES)


if __name__ == '__main__':
    unittest.main()
