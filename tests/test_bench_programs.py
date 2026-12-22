#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# test_bench_programs.py - Tests for the checks of programs and input paths
#
# Runs bench/programs.py against the scripted desktop of test_bench_run.py
# with a launch list, programs that open and close windows, the Clock
# widget, the touch path with its log, a key queue and the clipboard.
#
# SPDX-License-Identifier: Apache-2.0

"""Tests of bench/programs.py against a scripted desktop."""
import importlib.util
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('surface_bench_run_tests_base',
                                              ROOT / 'tests/test_bench_run.py')
base = importlib.util.module_from_spec(spec)
spec.loader.exec_module(base)
run, driver = base.run, base.driver
programs = run.programs

PROFILE = 'desktop-net-packages'
TABLE = programs.PROGRAMS[PROFILE]
DESKBAR = (856, 21, 168, 203)
CLOCK_HOME = (772, 41, 228, 146)
SIZES = {'calculator': 500000}
RA8P1_PROFILE = 'desktop-net-packages-processes'
RA8P1_LAUNCH = {
    **{name: 'widgets' for name in (
        'notes', 'clock', 'calendar', 'weather', 'stocks', 'web', 'news-widget', 'slideshow',
        'dengue', 'pomodoro', 'worldclock', 'timer', 'stopwatch', 'todo', 'counter', 'sketch',
        'media', 'smarthome', 'telemetry')},
    'basic-launcher': 'development', 'browser': 'applications', 'news': 'applications',
    'network-prefs': 'settings', 'data-sources-prefs': 'settings', 'datetime-prefs': 'settings',
    'widgets-prefs': 'settings', 'mouse-prefs': 'settings', 'touch-prefs': 'settings',
    'image': 'graphics', 'camera': 'graphics', 'recorder': 'audio', 'task-manager': 'utilities',
    'terminal': 'utilities', 'orbit': 'demos', 'org.tikuos.swatches': 'demos',
    'org.tikuos.calculator': 'utilities', 'org.tikuos.magnify': 'demos',
    'org.tikuos.vfs-explorer': 'utilities',
}
# The title of the window each opened there, and whether a second launch
# left that window the only one.
RA8P1_WINDOWS = {
    'basic-launcher': ('Basic Launcher', True), 'browser': ('TikuBrowser', False),
    'news': ('TikuNews', False), 'network-prefs': ('Network', False),
    'data-sources-prefs': ('Data Sources', False), 'datetime-prefs': ('Date & Time', False),
    'widgets-prefs': ('Widgets', False), 'mouse-prefs': ('Mouse Preferences', True),
    'touch-prefs': ('Touch Preferences', True), 'image': ('TikuImage', True),
    'task-manager': ('Task Manager', True), 'orbit': ('Orbit', True),
    'org.tikuos.swatches': ('Swatches', True), 'org.tikuos.calculator': ('Calculator', True),
    'org.tikuos.magnify': ('Magnify', True), 'org.tikuos.vfs-explorer': ('VFS Explorer', True),
}


# The launch list an S31 Korvo-1 printed for the candidate of tikuSurface
# af3f2f0 with the build record, and the window each program opened there.
S31_PROFILE = 'desktop'
S31_LAUNCH = {
    **{name: 'widgets' for name in (
        'notes', 'clock', 'calendar', 'weather', 'stocks', 'slideshow', 'dengue', 'pomodoro',
        'worldclock', 'timer', 'stopwatch', 'todo', 'counter', 'sketch', 'media', 'smarthome',
        'telemetry')},
    'basic-launcher': 'development', 'datetime-prefs': 'settings', 'widgets-prefs': 'settings',
    'mouse-prefs': 'settings', 'touch-prefs': 'settings', 'image': 'graphics',
    'camera': 'graphics', 'recorder': 'audio', 'terminal': 'utilities',
    'calculator': 'utilities', 'vfs-explorer': 'utilities', 'orbit': 'demos', 'magnify': 'demos',
}
S31_WINDOWS = {
    'basic-launcher': ('Basic Launcher', True), 'datetime-prefs': ('Date & Time', False),
    'widgets-prefs': ('Widgets', False), 'mouse-prefs': ('Mouse Preferences', True),
    'touch-prefs': ('Touch Preferences', True), 'image': ('TikuImage', True),
    'calculator': ('Calculator', False), 'vfs-explorer': ('VFS Explorer', False),
    'orbit': ('Orbit', True), 'magnify': ('Magnify', False),
}


def progs_clock_home():
    return CLOCK_HOME


class Desk(base.Desktop):
    """The scripted desktop with programs, the Clock widget and input paths.

    ``/surface/launch`` lists the Clock and Weather widgets, the programs of
    the table and the excluded ones.  A launch opens a window with a new ID
    from 20, focused, and adds the program's size to heap_live; a program in
    ``one`` focuses its open window instead.  The window of a program in
    ``slow`` shows that many seconds after its launch, or after the next of
    a list of delays.  A close request removes the
    window unless its program is in ``deaf``; a tap on a tab's close box
    removes it while the touch lens is off, and while it is on the lens
    takes the tap.  The Clock widget is window 12, opened under the Deskbar.
    A tap, or a finger placed and lifted, on its mode control changes the
    mode; a finger moved more than 8 pixels drags the widget.  Keys go to
    the focused Calculator, whose Copy control puts its display on the
    clipboard.  The attributes named ``break_*`` switch one behaviour to a
    faulty one.
    """

    def __init__(self):
        super().__init__()
        self.widgets = {'4', '12'}
        self.listed = ([('clock', 'widgets', 'Clock'), ('weather', 'widgets', 'Weather')]
                       + [(name, 'programs', title) for name, title, _single in TABLE]
                       + [(name, 'utilities', name.title()) for name in programs.EXCLUDED])
        self.one = {name for name, _title, single in TABLE if single}
        self.deaf = set()
        self.slow = {}
        self.pending = []
        self.kept = {}
        self.owner = {}
        self.next_id = 20
        self.log = []
        self.finger = None
        self.lens_took = 0
        self.keys = ''
        self.display = '0'
        self.launched = []
        self.settings.update({programs.CLOCK_OPEN: '0', programs.CLOCK_MODE: 'analog',
                              programs.CLOCK_SECONDS: '1', programs.CLIPBOARD: 'kept words',
                              driver.DesktopGuard.LENS: '1'})
        for name in ('tap', 'misroute', 'lift', 'press', 'held', 'cancel', 'cancel_seconds', 'keys',
                     'copy', 'second', 'title', 'widget', 'window', 'twins', 'swap', 'third',
                     'other', 'unfocused', 'behind', 'place', 'box', 'move'):
            setattr(self, 'break_' + name, False)
        nodes, board = self.board.nodes, self.board
        nodes['/surface/launch'] = lambda: ''.join('\t'.join(row) + '\n' for row in self.listed)
        listing = nodes['/surface/windows/list']

        def listed():
            for entry in [entry for entry in self.pending if entry[0] <= self.clock.now]:
                self.pending.remove(entry)
                entry[1]()
            return listing()
        nodes['/surface/windows/list'] = listed
        nodes[programs.TOUCHLOG] = lambda: ''.join(
            f'{kind} {x},{y} +{n * 7} n=1\n' for n, (kind, x, y) in enumerate(self.log)) or '\n'
        nodes[programs.DESKBAR_FRAME] = ','.join(map(str, DESKBAR)) + '\n'
        for path in (programs.CLOCK_OPEN, programs.CLOCK_MODE, programs.CLOCK_SECONDS,
                     programs.CLIPBOARD, driver.DesktopGuard.LENS):
            nodes[path] = lambda path=path: self.setting(path)
            board.on_write[path] = lambda value, path=path: self.set(path, value)
        for wid in ['12', *map(str, range(20, 90))]:
            board.on_write[f'/surface/windows/{wid}/frame'] = (
                lambda value, wid=wid: self.place(wid, value))
            board.on_write[f'/surface/windows/{wid}/focused'] = (
                lambda value, wid=wid: self.raise_(wid))
            board.on_write[f'/surface/windows/{wid}/close'] = lambda value, wid=wid: self.close(wid)

    # Windows
    def place(self, wid, value):
        if wid not in self.frames:
            return 'ENOENT'
        if not (self.break_place and wid == '12'):
            self.frames[wid] = tuple(int(v) for v in value.split(','))

    def open(self, wid, title, frame, focus=True):
        self.frames[wid], self.titles[wid] = frame, title
        if wid in self.order:
            self.order.remove(wid)
        self.order.append(wid)
        if focus:
            self.focus = wid

    def apply(self, path, value):
        super().apply(path, value)
        if path == programs.CLOCK_OPEN and value == '1' and '12' not in self.frames:
            self.open('12', 'Clock', CLOCK_HOME)
        elif path == programs.CLOCK_OPEN and value == '0':
            self.drop('12')

    def close(self, wid):
        if wid not in self.frames:
            return 'ENOENT'
        if self.owner.get(wid) in self.deaf:
            return None
        self.drop(wid)
        return None

    def drop(self, wid):
        if wid not in self.frames:
            return
        name = self.owner.pop(wid, None)
        if name:
            self.heap -= SIZES.get(name, 300000) - self.kept.get(name, 0)
        if wid == '12':
            self.settings[programs.CLOCK_OPEN] = '0'
        super().close(wid)
        if self.focus is None and '7' not in self.frames:
            self.focus = None

    def on_launch(self, value):
        self.launched.append(value)
        row = [row for row in self.listed if row[0] == value]
        if not row or row[0][1] == 'widgets':
            return 'EINVAL'
        if self.break_window:
            return None
        mine = [wid for wid, name in self.owner.items() if name == value]
        if mine and self.break_swap:
            self.drop(mine[0])
            mine = []
        if mine and value in self.one and not self.break_second:
            if not self.break_unfocused:
                self.raise_(mine[0])
            return None
        if len(mine) >= 2 and not self.break_third:
            return None
        title = 'Other' if self.break_title or (mine and self.break_other) else row[0][2]

        def show():
            for _ in range(2 if self.break_twins and not mine else 1):
                wid = str(self.next_id)
                self.next_id += 1
                self.owner[wid] = value
                if self.break_widget:
                    self.widgets.add(wid)
                self.open(wid, title, (345 + 4 * len(mine), 49, 334, 451),
                          focus=not (self.break_unfocused and value == 'calculator')
                          and not (self.break_behind and mine))
                self.heap += SIZES.get(value, 300000)
        delay = self.slow.get(value, 0)
        if isinstance(delay, list):
            delay = delay.pop(0) if delay else 0
        if delay:
            self.pending.append((self.clock.now + delay, show))
        else:
            show()
        return None

    # Input
    def pill(self):
        x, y, w, h = self.frames['12']
        left = x + w - 5 - 88 if self.settings[programs.CLOCK_MODE] == 'analog' else x + 5 + 10
        return left, y + h - 5 - 8 - 26, 78, 26

    @staticmethod
    def inside(rect, px, py):
        x, y, w, h = rect
        return x <= px < x + w and y <= py < y + h

    def top(self, px, py):
        """The ID of the topmost window at a point; ``deskbar`` under the Deskbar."""
        if self.inside(DESKBAR, px, py):
            return 'deskbar'
        widgets = [wid for wid in self.order if wid in self.frames and wid in self.widgets]
        others = [wid for wid in self.order if wid in self.frames and wid not in self.widgets]
        for wid in reversed(widgets + others):
            if (wid not in self.hidden and wid not in self.minimized
                    and self.inside(self.frames[wid], px, py)):
                return wid
        return None

    def toggle_clock(self):
        if self.break_misroute:
            self.settings[programs.CLOCK_SECONDS] = '0'
        elif not self.break_tap:
            mode = self.settings[programs.CLOCK_MODE]
            self.settings[programs.CLOCK_MODE] = 'digital' if mode == 'analog' else 'analog'

    def press(self, px, py):
        """A press and release at one point: what a tap or a finger's tap does."""
        wid = self.top(px, py)
        if wid is None or wid == 'deskbar':
            return
        x, y, _w, _h = self.frames[wid]
        if wid not in self.widgets and self.inside((x, y, 24, 24), px, py):
            if self.settings[driver.DesktopGuard.LENS] != '0':
                self.lens_took += 1
            elif not self.break_box:
                self.drop(wid)
            return
        if wid == '12' and self.inside(self.pill(), px, py):
            self.toggle_clock()
        elif self.owner.get(wid) == 'calculator':
            x, y, w, _h = self.frames[wid]
            if self.inside((x + w - 5 - 10 - 54, y + 27 + 5 + 10, 54, 28), px, py):
                if not self.break_copy:
                    self.settings[programs.CLIPBOARD] = self.display
        elif wid == '4':
            super().on_control(f'tap={px},{py}')

    def on_control(self, value):
        verb, _, rest = value.partition('=')
        if verb == 'tap':
            self.control.append(value)
            self.press(*(int(v) for v in rest.split(',')))
        elif verb == 'finger':
            self.control.append(value)
            px, py = (int(v) for v in rest.split(','))
            if self.finger is None:
                self.finger = {'at': (px, py), 'start': (px, py), 'dragged': False,
                               'frame': self.frames.get('12')}
                if not self.break_press:
                    self.log.append(('d', px, py))
                if self.break_held and self.top(px, py) == '12':
                    self.toggle_clock()
            else:
                sx, sy = self.finger['start']
                self.finger['at'] = (px, py)
                if not self.break_move:
                    self.log.append(('m', px, py))
                if max(abs(px - sx), abs(py - sy)) > 8 and self.finger['frame']:
                    self.finger['dragged'] = True
                    x, y, w, h = self.finger['frame']
                    self.frames['12'] = (x + px - sx, y + py - sy, w, h)
        elif verb == 'lift':
            self.control.append(value)
            finger, self.finger = self.finger, None
            if finger is None:
                return None
            if not self.break_lift:
                self.log.append(('u', *finger['at']))
            if not finger['dragged']:
                self.press(*finger['start'])
            elif self.break_cancel:
                self.toggle_clock()
            elif self.break_cancel_seconds:
                self.settings[programs.CLOCK_SECONDS] = '0'
        elif verb == 'type':
            self.control.append(value)
            if self.owner.get(self.focus) == 'calculator' and not self.break_keys:
                self.keys += rest
        elif value == 'key=return':
            self.control.append(value)
            if self.keys:
                a, _, b = self.keys.partition('+')
                self.display, self.keys = str(int(a) + int(b)), ''
        else:
            return super().on_control(value)
        return None

    def guard(self, settings=()):
        return driver.DesktopGuard(self.drv, settings=settings, installer=self,
                                   private=run.PRIVATE)

    def writes(self, path):
        return [line for line in self.board.executed if line.startswith(f'write {path} ')]


class ProgramTests(unittest.TestCase):
    def setUp(self):
        self.d = Desk()
        self.rest = (dict(self.d.frames), self.d.focus, self.d.heap)

    def go(self, program='task-manager', title='Task Manager', single=True):
        with self.d.guard() as self.guard:
            return programs.launch_and_close(self.d.drv, program, title, single)

    def fails(self, text, *args):
        with self.assertRaisesRegex(programs.CheckFailed, text) as raised:
            self.go(*args)
        self.assertTrue(self.guard.cleanup_ok)
        self.assertEqual(self.rest[0], self.d.frames)
        return raised.exception

    def test_program_opens_answers_a_second_launch_and_closes(self):
        self.assertEqual({'windows': 1, 'kept': 0}, self.go())
        self.assertEqual(['task-manager', 'task-manager'], self.d.launched)
        self.assertEqual(self.rest, (self.d.frames, self.d.focus, self.d.heap))
        self.assertEqual(['write /surface/windows/20/close 1'],
                         [line for line in self.d.board.executed if '/close ' in line])

    def test_second_window_is_allowed_where_the_first_is_not_to_be_focused(self):
        self.assertEqual({'windows': 2, 'kept': 0}, self.go('calculator', 'Calculator', False))
        self.assertEqual(self.rest, (self.d.frames, self.d.focus, self.d.heap))
        self.d.one.add('calculator')
        self.assertEqual({'windows': 1, 'kept': 0}, self.go('calculator', 'Calculator', False))

    def test_second_window_is_given_twice_the_time_the_first_took_to_show(self):
        """A second launch is read SECOND_LAUNCH later, and later still
        after a first window that took more than half of it to show."""
        self.d.slow['calculator'] = 0.4
        self.assertEqual({'windows': 2, 'kept': 0}, self.go('calculator', 'Calculator', False))
        self.setUp()
        self.d.slow['calculator'] = 1.5
        started = self.d.clock.now
        self.assertEqual({'windows': 2, 'kept': 0}, self.go('calculator', 'Calculator', False))
        self.assertEqual(self.rest, (self.d.frames, self.d.focus, self.d.heap))
        self.assertGreater(self.d.clock.now - started, 4.5)
        self.setUp()
        self.d.slow['calculator'] = 1.5
        self.d.one.add('calculator')
        self.assertEqual({'windows': 1, 'kept': 0}, self.go('calculator', 'Calculator', True))
        self.setUp()
        self.d.slow['calculator'] = [0, 0.8]
        self.assertEqual({'windows': 2, 'kept': 0}, self.go('calculator', 'Calculator', False))

    def test_launch_without_a_window_fails(self):
        self.d.break_window = True
        self.fails('^no window 5 s after the launch$')

    def test_window_of_the_first_launch_is_one_program_window_with_its_title(self):
        for flag, text in (('break_title', "one program window titled 'Task Manager' expected, the "
                                           "launch opened 20 'Other'"),
                           ('break_widget', "expected, the launch opened 20 'Task Manager'"),
                           ('break_twins', "the launch opened 20 'Task Manager', 21 'Task Manager'")):
            with self.subTest(flag=flag):
                self.setUp()
                setattr(self.d, flag, True)
                self.fails(text)

    def test_second_launch_of_a_single_program_must_focus_the_first_window(self):
        self.d.break_second = True
        self.fails("a second launch is to focus the first window; the list has 20 'Task Manager' "
                   "focused=0, 21 'Task Manager' focused=1")
        self.setUp()
        self.d.break_unfocused = True
        self.d.focus = '7'
        with self.d.guard() as self.guard:
            self.d.board.on_write['/surface/launch'] = self.unfocus_after(self.d.on_launch)
            with self.assertRaisesRegex(programs.CheckFailed, "the list has 20 'Task Manager' focused=0$"):
                programs.launch_and_close(self.d.drv, 'task-manager', 'Task Manager', True)

    def test_second_window_of_a_single_program_fails_behind_the_first_too(self):
        self.d.break_second = self.d.break_behind = True
        self.fails("a second launch is to focus the first window; the list has 20 'Task Manager' "
                   "focused=1, 21 'Task Manager' focused=0")

    def unfocus_after(self, launch):
        def launched(value):
            status = launch(value)
            if len(self.d.launched) == 2:
                self.d.focus = '7'
            return status
        return launched

    def test_second_launch_may_open_one_more_window_of_the_program_only(self):
        self.d.break_other = True
        self.fails("^the second launch opened 21 'Other'$", 'calculator', 'Calculator', False)
        self.setUp()
        self.d.break_swap = True
        self.fails('^window 20 left the list at the second launch$', 'calculator', 'Calculator', False)

    def test_window_that_stays_open_fails_and_the_guard_closes_it(self):
        self.d.deaf = {'calculator'}
        error = self.fails('^window 20, 21 still open 3 s after the close request$',
                           'calculator', 'Calculator', False)
        self.assertEqual([], getattr(error, '__notes__', []))
        self.assertEqual(['windows 20, 21 stayed open 2 s after the close request and were closed '
                          'by the close box'], self.guard.notes)
        self.assertEqual('1', self.d.settings[driver.DesktopGuard.LENS])
        self.assertEqual(0, self.d.lens_took)

    def test_bytes_kept_after_the_close_are_bounded(self):
        self.d.kept['task-manager'] = programs.PROGRAM_RETAINED_MAX
        self.assertEqual({'windows': 1, 'kept': 65536}, self.go())
        self.setUp()
        self.d.kept['task-manager'] = programs.PROGRAM_RETAINED_MAX + 1
        start = self.d.clock()
        self.fails('^heap_live 400000 before the launch and 465537 after the close: more than '
                   '65536 kept for 5 s$')
        self.assertGreaterEqual(self.d.clock() - start, 5.0)

    def test_bytes_held_for_a_moment_are_not_kept_bytes(self):
        d = self.d
        d.holds = [30000]
        close = d.close

        def busy(wid):
            status = close(wid)
            d.holds = [103128, 103128]
            return status
        d.board.on_write['/surface/windows/20/close'] = lambda value: busy('20')
        self.assertEqual({'windows': 1, 'kept': 0}, self.go())

    def test_reading_before_the_launch_is_the_lowest_of_four(self):
        self.d.holds = [30000, 30000, 30000]
        self.d.kept['task-manager'] = 70000
        self.fails('^heap_live 400000 before the launch and 470000 after')
        self.setUp()
        self.d.holds = [30000, 30000, 30000, 30000]
        self.d.kept['task-manager'] = 70000
        self.assertEqual({'windows': 1, 'kept': 40000}, self.go())


class ProgramsTests(unittest.TestCase):
    def setUp(self):
        self.d = Desk()
        self.guards = []

    def make(self):
        self.guards.append(self.d.guard())
        return self.guards[-1]

    def go(self, profile=PROFILE):
        return programs.programs(self.d.drv, self.make, profile)

    def test_every_program_of_the_table_runs_in_its_own_guard(self):
        result = self.go()
        self.assertEqual([name for name, _title, _single in TABLE], list(result['programs']))
        self.assertEqual(programs.EXCLUDED, result['excluded'])
        self.assertEqual({'windows': 1, 'kept': 0}, result['programs']['orbit'])
        self.assertEqual({'windows': 2, 'kept': 0}, result['programs']['calculator'])
        self.assertEqual(len(TABLE), len(self.guards))
        self.assertTrue(all(made.cleanup_ok for made in self.guards))
        self.assertEqual(sorted(2 * [name for name, _title, _single in TABLE]),
                         sorted(self.d.launched))

    def test_table_has_no_program_twice_and_none_that_is_excluded(self):
        self.assertEqual(['desktop-net-packages', 'desktop-net-packages-processes', 'desktop'],
                         list(programs.PROGRAMS))
        for profile, table in programs.PROGRAMS.items():
            names = [name for name, _title, _single in table]
            with self.subTest(profile=profile):
                self.assertEqual(len(names), len(set(names)))
                self.assertEqual(set(), set(names) & set(programs.EXCLUDED))

    def test_ek_ra8p1_table_is_its_launch_list(self):
        """The launch list an EK-RA8P1 printed at tikuSurface 32c7d03, with
        the window each program opened and whether a second launch opened
        another."""
        listed = RA8P1_LAUNCH
        table = programs.PROGRAMS[RA8P1_PROFILE]
        self.assertEqual([], programs.coverage(listed, table))
        self.assertEqual(sorted(name for name, category in listed.items()
                                if category != programs.WIDGETS and name not in programs.EXCLUDED),
                         sorted(entry[0] for entry in table))
        self.assertEqual(RA8P1_WINDOWS, {name: (title, single) for name, title, single in table})
        self.assertEqual(['org.tikuos.bogus: in the launch list, with no entry in the table of programs',
                          'orbit: not in the launch list'],
                         programs.coverage({**{k: v for k, v in listed.items() if k != 'orbit'},
                                            'org.tikuos.bogus': 'demos'}, table))

    def test_ek_ra8p1_programs_run_from_its_table(self):
        d = self.d
        table = programs.PROGRAMS[RA8P1_PROFILE]
        titles = {name: title for name, title, _single in table}
        d.listed = [(name, category, titles.get(name, name))
                    for name, category in RA8P1_LAUNCH.items()]
        d.one = {name for name, _title, single in table if single}
        result = self.go(RA8P1_PROFILE)
        self.assertEqual([name for name, _title, _single in table], list(result['programs']))
        self.assertEqual({'windows': 1, 'kept': 0}, result['programs']['org.tikuos.calculator'])
        self.assertEqual({'windows': 2, 'kept': 0}, result['programs']['browser'])
        d.one.discard('org.tikuos.calculator')
        with self.assertRaisesRegex(programs.CheckFailed, '^1 of the programs failed: '
                                    'org.tikuos.calculator: a second launch is to focus'):
            self.go(RA8P1_PROFILE)

    def test_s31_table_is_its_launch_list(self):
        listed = S31_LAUNCH
        table = programs.PROGRAMS[S31_PROFILE]
        self.assertEqual([], programs.coverage(listed, table))
        self.assertEqual(sorted(name for name, category in listed.items()
                                if category != programs.WIDGETS and name not in programs.EXCLUDED),
                         sorted(entry[0] for entry in table))
        self.assertEqual(S31_WINDOWS, {name: (title, single) for name, title, single in table})

    def test_s31_programs_run_from_its_table(self):
        d = self.d
        table = programs.PROGRAMS[S31_PROFILE]
        titles = {name: title for name, title, _single in table}
        d.listed = [(name, category, titles.get(name, name)) for name, category in S31_LAUNCH.items()]
        d.one = {name for name, _title, single in table if single}
        d.slow['vfs-explorer'] = 0.97
        result = self.go(S31_PROFILE)
        self.assertEqual([name for name, _title, _single in table], list(result['programs']))
        self.assertEqual({'windows': 2, 'kept': 0}, result['programs']['vfs-explorer'])
        self.assertEqual({'windows': 1, 'kept': 0}, result['programs']['orbit'])

    def test_launch_list_and_table_must_agree(self):
        d = self.d
        d.listed = [row for row in d.listed if row[0] != 'orbit'] + [('paint', 'graphics', 'Paint')]
        with self.assertRaisesRegex(programs.CheckFailed, '^2 of the programs failed: paint: in '
                                    'the launch list, with no entry in the table of programs \\| '
                                    'orbit: not in the launch list$'):
            self.go()
        self.assertNotIn('orbit', d.launched)
        self.assertNotIn('paint', d.launched)
        self.assertEqual(2 * (len(TABLE) - 1), len(d.launched))

    def test_widgets_and_excluded_programs_are_not_launched(self):
        self.go()
        self.assertEqual(set(), set(self.d.launched) & ({'clock', 'weather'} | set(programs.EXCLUDED)))
        self.assertEqual([], programs.coverage({'clock': 'widgets', 'terminal': 'utilities'}, ()))
        self.assertEqual(['clock: in the launch list, with no entry in the table of programs'],
                         programs.coverage({'clock': 'utilities'}, ()))

    def test_program_that_fails_is_named_and_the_rest_still_run(self):
        self.d.deaf = {'news', 'datetime-prefs'}
        with self.assertRaises(programs.CheckFailed) as raised:
            self.go()
        self.assertEqual('2 of the programs failed: news: window 24, 25 still open 3 s after the '
                         'close request | datetime-prefs: window 30, 31 still open 3 s after the '
                         'close request', str(raised.exception))
        self.assertEqual(len(TABLE), len(self.guards))
        self.assertTrue(all(made.cleanup_ok for made in self.guards))
        self.assertEqual(2, sum(bool(made.notes) for made in self.guards))
        self.assertEqual({'4', '7'}, set(self.d.frames))

    def test_desktop_that_cannot_be_restored_ends_the_check(self):
        self.d.deaf = {'news'}
        self.d.break_box = True
        with self.assertRaisesRegex(programs.CheckFailed, '^1 of the programs failed: news: window '
                                    '24, 25 still open 3 s after the close request; cleanup: restore '
                                    'windows: CleanupError: windows 24, 25 still open after a close '
                                    'request and a tap on the close box'):
            self.go()
        self.assertFalse(self.guards[-1].cleanup_ok)
        self.assertEqual(4, len(self.guards))
        self.assertNotIn('network-prefs', self.d.launched)

    def test_cleanup_that_fails_after_a_passing_program_ends_the_check(self):
        self.d.board.on_write['/surface/windows/7/frame'] = lambda value: None

        def moved(value):
            status = Desk.on_launch(self.d, value)
            self.d.frames['7'] = (1, 2, 400, 300)
            return status
        self.d.board.on_write['/surface/launch'] = moved
        with self.assertRaisesRegex(driver.CleanupError, 'windows read'):
            self.go()
        self.assertEqual(1, len(self.guards))

    def test_profile_without_a_table_fails(self):
        with self.assertRaisesRegex(programs.CheckFailed, '^no table of programs for the profile '
                                    'desktop-net$'):
            self.go('desktop-net')
        self.assertEqual([], self.d.launched)


class LaunchIdTests(unittest.TestCase):
    def test_program_is_launched_by_its_name_or_by_its_package_id(self):
        for name, _title, _single in TABLE:
            self.assertEqual(name, programs.launch_id(name, PROFILE))
        self.assertEqual(
            ['orbit', 'org.tikuos.magnify', 'org.tikuos.vfs-explorer', 'org.tikuos.calculator',
             'org.tikuos.calculator'],
            [programs.launch_id(name, RA8P1_PROFILE)
             for name in ('orbit', 'magnify', 'vfs-explorer', 'calculator',
                          'org.tikuos.calculator')])

    def test_program_the_profile_does_not_list_is_refused(self):
        for name, profile in (('bluetooth-prefs', RA8P1_PROFILE), ('tikuos.magnify', RA8P1_PROFILE),
                              ('org.tikuos.magnify', PROFILE), ('magnify', 'desktop-net'),
                              ('org.tikuos.magnify', S31_PROFILE), ('browser', S31_PROFILE),
                              ('', RA8P1_PROFILE)):
            with self.subTest(name=name, profile=profile):
                with self.assertRaisesRegex(
                        run.CheckFailed, f"^the profile {profile} has no program {name}$"):
                    programs.launch_id(name, profile)


class PlaceTests(unittest.TestCase):
    def test_first_free_place_on_the_grid(self):
        self.assertEqual((8, 32), programs.free_place((228, 146), (1024, 600), []))
        self.assertEqual((248, 32), programs.free_place((228, 146), (1024, 600), [(0, 0, 236, 178)]))
        self.assertEqual((8, 192), programs.free_place((228, 146), (1024, 600), [(0, 0, 1024, 179)]))
        self.assertEqual((8, 172), programs.free_place((228, 146), (1024, 600), [(0, 0, 1024, 172)]))

    def test_place_stays_inside_the_screen(self):
        self.assertEqual((788, 432), programs.free_place(
            (228, 146), (1024, 600), [(0, 0, 787, 600), (0, 0, 1024, 431)]))
        self.assertIsNone(programs.free_place((228, 146), (1024, 600), [(0, 0, 789, 600)]))
        self.assertIsNone(programs.free_place((228, 146), (1024, 600), [(0, 0, 1024, 433)]))
        self.assertIsNone(programs.free_place((1020, 146), (1024, 600), []))
        self.assertEqual((8, 452), programs.free_place((228, 146), (1024, 606), [(0, 0, 1024, 451)]))
        self.assertIsNone(programs.free_place((228, 146), (1024, 605), [(0, 0, 1024, 451)]))


class InputTests(unittest.TestCase):
    def setUp(self):
        self.d = Desk()
        self.rest = (dict(self.d.frames), dict(self.d.settings))

    def go(self):
        with self.d.guard(programs.INPUT_SETTINGS) as self.guard:
            return programs.input_paths(self.d.drv, self.guard, base.SCREEN)

    def fails(self, text):
        with self.assertRaisesRegex(programs.CheckFailed, text) as raised:
            self.go()
        self.assertTrue(self.guard.cleanup_ok)
        self.assertEqual(self.rest, (self.d.frames, self.d.settings))
        self.assertIsNone(self.d.finger)
        self.assertNotIn('kept words', str(raised.exception))
        return raised.exception

    def test_tap_finger_and_keys_reach_their_controls(self):
        result = self.go()
        place = (8, 32, 228, 146)
        self.assertEqual({'clock': place, 'modes': ['analog', 'digital', 'analog'],
                          'touch': [('d', 182, 152), ('m', 182, 92), ('u', 182, 92)],
                          'typed': '12+30', 'copied': '42'}, result)
        self.assertTrue(self.guard.cleanup_ok)
        self.assertEqual(self.rest, (self.d.frames, self.d.settings))
        self.assertEqual(['tap=182,152', 'finger=62,152', 'lift', 'finger=182,152',
                          'finger=182,92', 'lift', 'type=12+30', 'key=return', 'tap=637,108'],
                         self.d.control)
        self.assertEqual([('d', 62, 152), ('u', 62, 152), ('d', 182, 152), ('m', 182, 92),
                          ('u', 182, 92)], self.d.log)

    def test_open_clock_goes_back_to_its_frame_and_mode(self):
        d = self.d
        d.set(programs.CLOCK_OPEN, '1')
        d.set(programs.CLOCK_MODE, 'digital')
        d.frames['12'] = (500, 420, 228, 146)
        self.rest = (dict(d.frames), dict(d.settings))
        self.assertEqual(['digital', 'analog', 'digital'], self.go()['modes'])
        self.assertEqual(self.rest, (d.frames, d.settings))

    def test_clock_is_placed_clear_of_the_windows_and_the_deskbar(self):
        d = self.d
        d.frames['7'] = (0, 0, 240, 200)
        self.assertEqual((248, 32, 228, 146), self.go()['clock'])
        d.frames['7'] = (0, 0, 1024, 600)
        self.rest = (dict(d.frames), dict(d.settings))
        self.fails('^no place for the Clock widget clear of the program windows and the Deskbar$')

    def test_clock_is_placed_over_another_widget_and_above_it(self):
        d = self.d
        # Weather leaves no place of its own and lies above an open Clock.
        d.frames['4'] = (0, 0, 1024, 600)
        d.settings[programs.CLOCK_OPEN] = '1'
        d.frames['12'], d.titles['12'] = progs_clock_home(), 'Clock'
        d.order = ['12', '4', '7']
        self.rest = (dict(d.frames), dict(d.settings))
        result = self.go()
        self.assertEqual((8, 32, 228, 146), result['clock'])
        self.assertEqual(['analog', 'digital', 'analog'], result['modes'])
        self.assertEqual(self.rest, (d.frames, d.settings))
        self.assertEqual(['12', '4', '7'], d.stack())

    def test_clock_that_does_not_come_above_the_other_widgets_fails(self):
        d = self.d
        d.settings[programs.CLOCK_OPEN] = '1'
        d.frames['12'], d.titles['12'] = progs_clock_home(), 'Clock'
        d.order = ['12', '4', '7']
        d.board.on_write['/surface/windows/12/focused'] = lambda value: None
        self.rest = (dict(d.frames), dict(d.settings))
        self.fails('^the Clock widget above the other widgets: not seen in 1 s$')
        self.assertEqual([], [value for value in d.control if value.startswith('tap=')])

    def test_hidden_program_window_takes_no_place(self):
        d = self.d
        d.frames['7'] = (0, 0, 1024, 600)
        d.hidden = {'7'}
        self.rest = (dict(d.frames), dict(d.settings))
        self.assertEqual((8, 32, 228, 146), self.go()['clock'])

    def test_minimized_program_window_takes_no_place(self):
        d = self.d
        d.frames['7'] = (0, 0, 1024, 600)
        d.minimized = {'7'}
        self.rest = (dict(d.frames), dict(d.settings))
        self.assertEqual((8, 32, 228, 146), self.go()['clock'])

    def test_clock_is_placed_below_the_deskbar_where_only_that_is_free(self):
        d = self.d
        d.frames['4'], d.frames['7'] = (0, 0, 100, 100), (0, 0, 780, 600)
        self.rest = (dict(d.frames), dict(d.settings))
        self.assertEqual((788, 232, 228, 146), self.go()['clock'])

    def test_clock_that_does_not_open_or_move_fails(self):
        self.d.board.on_write[programs.CLOCK_OPEN] = lambda value: None
        self.fails('^no Clock widget in /surface/windows/list 2 s after it was opened$')
        self.setUp()
        self.d.break_place = True
        self.fails('^the Clock widget at \\(772, 41, 228, 146\\), placed at \\(8, 32, 228, 146\\)$')

    def test_clipboard_a_write_cannot_put_back_is_refused_before_any_write(self):
        for text in ('two\nlines', 'both " and \' quotes', 'x' * 224, 'café', 'tab\there'):
            with self.subTest(text=text):
                self.setUp()
                self.d.settings[programs.CLIPBOARD] = text
                self.rest = (dict(self.d.frames), dict(self.d.settings))
                with self.assertRaisesRegex(programs.CheckFailed, '^/surface/clipboard holds text a '
                                            'write cannot put back') as raised:
                    self.go()
                self.assertNotIn(text[:3], str(raised.exception))
                self.assertEqual([], [line for line in self.d.board.executed
                                      if line.startswith('write ')])
        for text in ('', 'x' * 223, 'it\'s', 'a "b" c'):
            with self.subTest(text=text):
                self.setUp()
                self.d.settings[programs.CLIPBOARD] = text
                self.go()
                self.assertEqual(text, self.d.settings[programs.CLIPBOARD])

    def test_tap_that_changes_nothing_or_another_setting_fails(self):
        self.d.break_tap = True
        self.fails('^tap on the mode control at 182,152: /surface/widgets/clock/mode still reads '
                   'analog 2 s later$')
        self.setUp()
        self.d.break_misroute = True
        self.fails('still reads analog 2 s later$')

    def test_tap_that_also_changes_the_seconds_setting_fails(self):
        d = self.d
        toggle = d.toggle_clock

        def both():
            toggle()
            d.settings[programs.CLOCK_SECONDS] = '0'
        d.toggle_clock = both
        self.fails('^tap on the mode control at 182,152: /surface/widgets/clock/seconds changed$')

    def test_press_and_release_must_reach_the_touch_log(self):
        self.d.break_press = True
        self.fails("^finger placed: the last line of /surface/touchlog is missing, "
                   "\\('d', 62, 152\\) expected$")
        self.assertEqual('lift', self.d.control[-1])
        self.setUp()
        self.d.break_lift = True
        self.fails("^finger lifted: the last line of /surface/touchlog is \\('d', 62, 152\\), "
                   "\\('u', 62, 152\\) expected$")
        self.setUp()
        self.d.break_move = True
        self.fails("^finger moved off the control: the last line of /surface/touchlog is "
                   "\\('d', 182, 152\\), \\('m', 182, 92\\) expected$")
        self.assertEqual('lift', self.d.control[-1])

    def test_finger_changes_the_mode_at_its_lift_and_not_before(self):
        self.d.break_held = True
        self.fails('^the mode changed while the finger was held on its control$')
        self.assertEqual(['tap=182,152', 'finger=62,152', 'lift'], self.d.control)

    def test_finger_lift_that_changes_nothing_fails(self):
        d = self.d
        press = d.press

        def first_only(px, py):
            if not d.log:
                press(px, py)
        d.press = first_only
        self.fails('^finger placed and lifted at 62,152: /surface/widgets/clock/mode still reads '
                   'digital 2 s later$')

    def test_press_released_off_the_control_changes_nothing(self):
        self.d.break_cancel = True
        self.fails('^a press moved off the mode control and released changed the clock: mode '
                   'digital, was analog$')
        self.setUp()
        self.d.break_cancel_seconds = True
        self.fails('^a press moved off the mode control and released changed the clock: mode '
                   'analog, was analog$')

    def test_typed_keys_must_reach_the_calculator_and_its_copy_the_clipboard(self):
        self.d.break_keys = True
        self.fails('^/surface/clipboard does not read 42 2 s after 12\\+30 and Return typed into '
                   'Calculator and a tap on Copy; it changed$')
        self.setUp()
        self.d.break_copy = True
        self.fails('a tap on Copy; it kept its text$')

    def test_calculator_must_open_focused(self):
        self.d.break_window = True
        self.fails('^one focused Calculator window expected 5 s after the launch, the list has '
                   '\\[\\]$')
        self.setUp()
        self.d.break_unfocused = True
        self.fails("the list has \\['20'\\]$")
        self.assertNotIn('type=12+30', self.d.control)


class SuiteTests(unittest.TestCase):
    def setUp(self):
        self.d = Desk()

    def run_it(self, selected):
        results, clean = run.run(self.d.drv, self.d, selected, base.CANDIDATE, base.BUNDLE)
        return [(r['key'], r['status']) for r in results], clean, results

    def test_ek_ra8p1_runs_apps_after_its_inventory(self):
        d = base.ra8p1_desktop(Desk)
        table = programs.PROGRAMS[RA8P1_PROFILE]
        titles = {name: title for name, title, _single in table}
        d.listed = [(name, category, titles.get(name, name))
                    for name, category in RA8P1_LAUNCH.items()]
        d.one = {name for name, _title, single in table if single}
        results, clean = run.run(d.drv, d, ['apps'], base.RA8P1, None, board='ra8p1')
        self.assertEqual(([('inventory', 'passed'), ('apps', 'passed')], True),
                         ([(r['key'], r['status']) for r in results], clean))
        self.assertEqual([name for name, _title, _single in table],
                         list(results[1]['detail']['programs']))
        self.assertNotIn('offline', results[1]['detail'])
        d.listed.append(('paint', 'graphics', 'Paint'))
        results, clean = run.run(d.drv, d, ['apps'], base.RA8P1, None, board='ra8p1')
        self.assertEqual(([('inventory', 'passed'), ('apps', 'failed')], True),
                         ([(r['key'], r['status']) for r in results], clean))

    def test_s31_runs_apps_without_a_package_list(self):
        d = base.s31_desktop(Desk)
        table = programs.PROGRAMS[S31_PROFILE]
        titles = {name: title for name, title, _single in table}
        d.listed = [(name, category, titles.get(name, name)) for name, category in S31_LAUNCH.items()]
        d.one = {name for name, _title, single in table if single}
        results, clean = run.run(d.drv, d, ['apps'], base.S31, None, board='esp32s31_korvo1')
        self.assertEqual(([('inventory', 'passed'), ('apps', 'passed')], True),
                         ([(r['key'], r['status']) for r in results], clean), results)
        self.assertEqual([name for name, _title, _single in table],
                         list(results[1]['detail']['programs']))
        self.assertNotIn('read /surface/packages', d.board.executed)
        self.assertEqual(run.checks('ra8p1'), run.checks('esp32s31_korvo1'))
        self.assertEqual(['inventory', 'input', 'apps', 'drag', 'workload-drag', 'workload-modes'],
                         run.checks('esp32s31_korvo1'))
        self.assertIsNone(run.package_list(base.S31))
        self.assertEqual('/surface/packages', run.package_list(base.RA8P1))

    def test_s31_checks_open_the_calculator_of_the_profile_desktop(self):
        d = base.s31_desktop(Desk)
        for path in run.MODE_SETTINGS:
            d.board.nodes.setdefault(path, '0\n')
        got = {}

        def took(name, at):
            def stub(*args, **kwargs):
                got[name] = args[at]
                return {}
            return stub
        saved = (run.programs.input_paths, run.held_drag)
        run.programs.input_paths, run.held_drag = took('input', 3), took('drag', 2)
        try:
            results, clean = run.run(d.drv, None, ['input', 'drag'], base.S31, None,
                                     board='esp32s31_korvo1')
            self.assertEqual((['passed'] * 3, True), ([r['status'] for r in results], clean), results)
            self.assertEqual({'input': 'calculator', 'drag': 'calculator'}, got)
        finally:
            run.programs.input_paths, run.held_drag = saved

    def test_s31_has_the_touch_checks_and_no_fixture_check(self):
        for key in ('input', 'drag', 'workload-drag', 'workload-modes'):
            self.assertIsNone(run.refusal([key], base.S31, None, 'esp32s31_korvo1'))
        for key in run.FIXTURE_CHECKS:
            self.assertEqual(f'{key}: not among the checks of board esp32s31_korvo1',
                             run.refusal([key], base.S31, None, 'esp32s31_korvo1'))

    def test_checks_open_the_calculator_of_the_candidates_profile(self):
        def desk(made=None):
            made = base.ra8p1_desktop(Desk) if made is None else made
            for path in run.MODE_SETTINGS:
                made.board.nodes.setdefault(path, '0\n')
            return made
        d = desk()
        got = {}

        def took(name, at):
            def stub(*args, **kwargs):
                got[name] = args[at]
                return {}
            return stub
        saved = (run.programs.input_paths, run.held_drag, run.mode_round_trips)
        run.programs.input_paths = took('input', 3)
        run.held_drag, run.mode_round_trips = took('drag', 2), took('workload-modes', 2)
        try:
            selected = ['input', 'drag', 'workload-modes']
            results, clean = run.run(d.drv, None, selected, base.RA8P1, None, board='ra8p1')
            self.assertEqual((['passed'] * 4, True), ([r['status'] for r in results], clean), results)
            self.assertEqual({key: 'org.tikuos.calculator' for key in selected}, got)
            results, _clean = run.run(desk(Desk()).drv, None, selected, base.CANDIDATE, None)
            self.assertEqual({key: 'calculator' for key in selected}, got)
            got.clear()
            other = {**base.RA8P1, 'profile': 'desktop-net'}
            d.board.nodes['/surface/build'] = d.board.nodes['/surface/build'].replace(
                'profile=' + base.RA8P1['profile'], 'profile=desktop-net')
            results, clean = run.run(d.drv, None, selected, other, None, board='ra8p1')
            self.assertEqual(({}, True), (got, clean))
            self.assertEqual([('inventory', 'passed')]
                             + [(key, 'failed') for key in selected],
                             [(r['key'], r['status']) for r in results])
            self.assertEqual({'no Calculator is named for the profile desktop-net'},
                             {r['detail'] for r in results[1:]})
        finally:
            run.programs.input_paths, run.held_drag, run.mode_round_trips = saved

    def test_input_and_apps_run_after_inventory_and_before_the_weather_checks(self):
        self.assertEqual(['inventory', 'input', 'apps', 'radar', 'drag'],
                         [key for key, _label in run.CATEGORIES][:5])
        statuses, clean, results = self.run_it(['apps', 'input'])
        self.assertEqual([('inventory', 'passed'), ('input', 'passed'), ('apps', 'passed')], statuses)
        self.assertTrue(clean)
        self.assertEqual('42', results[1]['detail']['copied'])
        self.assertEqual(len(TABLE), len(results[2]['detail']['programs']))
        self.assertEqual('kept words', self.d.settings[programs.CLIPBOARD])

    def test_program_that_ignores_a_close_request_fails_apps_and_leaves_the_desktop(self):
        self.d.deaf = {'news'}
        statuses, clean, results = self.run_it(['apps', 'input'])
        self.assertEqual([('inventory', 'passed'), ('input', 'passed'), ('apps', 'failed')], statuses)
        self.assertTrue(clean)
        self.assertEqual('1 of the programs failed: news: window 25, 26 still open 3 s after the '
                         'close request; windows 25, 26 stayed open 2 s after the close request '
                         'and were closed by the close box', results[2]['detail'])

    def test_apps_that_cannot_restore_blocks_what_follows(self):
        self.d.deaf = {'news'}
        self.d.break_box = True
        statuses, clean, _results = self.run_it(['apps', 'drag'])
        self.assertEqual([('inventory', 'passed'), ('apps', 'failed'), ('drag', 'blocked')], statuses)
        self.assertFalse(clean)

    def test_clipboard_text_is_private_in_a_cleanup_problem(self):
        self.d.board.on_write[programs.CLIPBOARD] = lambda value: None
        d = self.d
        press = d.press

        def copy(px, py):
            press(px, py)
            if d.owner.get(d.top(px, py)) == 'calculator':
                d.settings[programs.CLIPBOARD] = '42'
        d.press = copy
        statuses, clean, results = self.run_it(['input'])
        self.assertEqual([('inventory', 'passed'), ('input', 'failed')], statuses)
        self.assertFalse(clean)
        self.assertIn('/surface/clipboard differs from the value saved on entry', results[1]['detail'])
        self.assertNotIn('kept words', results[1]['detail'])


if __name__ == '__main__':
    unittest.main()
