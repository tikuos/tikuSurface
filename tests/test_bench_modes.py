#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# test_bench_modes.py - Tests for the Widgets-mode check
#
# Runs mode_round_trips() of bench/run.py against the scripted desktop of
# test_bench_run.py with a theme, Widgets mode and the windows it hides.
#
# SPDX-License-Identifier: Apache-2.0

"""Tests of mode_round_trips() in bench/run.py against a scripted desktop."""
import importlib.util
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('surface_bench_run_tests_modes_base',
                                              ROOT / 'tests/test_bench_run.py')
base = importlib.util.module_from_spec(spec)
spec.loader.exec_module(base)
run, driver = base.run, base.driver
programs = run.programs

SCREEN = (1024, 600)
NEWS = (12, 40, 362, 520)
NOTES = (300, 100, 400, 300)
CALCULATOR = (500, 190, 420, 320)
CLOCK = (40, 300, 228, 146)
# Where the check places Weather over News, and where the desktop arranges
# the two.
OVER_NEWS = (52, 70, 286, 344)
ARRANGED = {'4': (472, 41, 286, 344), '5': (98, 41, 362, 520)}


class ModeDesk(base.Desktop):
    """The scripted desktop with a theme, Widgets mode and snap on enter.

    Weather, window 4, and News, window 5, are widgets; the Clock widget
    opens as window 12.  A theme other than the one shown reads 1.75 s
    after its write.  Entering Widgets mode hides each program window and
    drops the focus; leaving it shows the windows it hid.  Entering with
    snap on enter on arranges the widgets, the tallest first from 98,41
    with 12 pixels between them, ``mode_delay`` seconds later; entering
    with auto-snap on arranges them when two overlap.  The attributes
    named ``mode_*`` switch one behaviour to a faulty one.
    """

    def __init__(self):
        super().__init__()
        self.frames['5'] = NEWS
        self.order = ['4', '5', '7']
        self.widgets = {'4', '5', '12'}
        self.titles['12'] = 'Clock'
        self.settings.update({run.THEME: 'light', run.WIDGET_MODE: '0',
                              run.AUTO_SNAP: '0', run.SNAP_ON_RELEASE: '1',
                              run.SNAP_ON_ENTER: '1', programs.CLOCK_OPEN: '0'})
        for name in ('deaf', 'partial', 'widget', 'stuck', 'moved', 'order', 'enter_theme',
                     'leave_theme', 'late_theme', 'follow', 'follow_back', 'enter_snap',
                     'leave_snap', 'late_snap', 'shown', 'never', 'always', 'crowded_off',
                     'eager', 'inside', 'leaving', 'leaving_off', 'once', 'forget'):
            setattr(self, 'mode_' + name, False)
        self.mode_delay = 0.0
        self.arranged = 0
        self.later = []
        board = self.board
        for path in (run.THEME, run.WIDGET_MODE, run.SNAP_ON_ENTER, programs.CLOCK_OPEN):
            board.nodes[path] = lambda path=path: self.setting(path)
            board.on_write[path] = lambda value, path=path: self.set(path, value)
        for wid in ('4', '5', '12'):
            board.on_write[f'/surface/windows/{wid}/frame'] = (
                lambda value, wid=wid: self.place(wid, value))
        board.on_write['/surface/windows/12/focused'] = lambda value: self.raise_('12')
        board.on_write['/surface/windows/12/close'] = lambda value: self.close('12')

    def setting(self, path):
        for due in [job for job in self.later if job[0] <= self.clock()]:
            self.later.remove(due)
            due[1]()
        return super().setting(path)

    def windows(self):
        self.setting(run.THEME)
        return super().windows()

    def set(self, path, value):
        if path == run.THEME and value != self.settings[path]:
            self.queued.append((self.clock() + 1.75, path, value))
        else:
            super().set(path, value)

    def programs(self):
        return [wid for wid in self.stack() if wid not in self.widgets]

    def shown(self):
        return [wid for wid in self.order if wid in self.frames and wid in self.widgets]

    def crowded(self):
        shown = self.shown()
        return any(run._overlap(self.frames[a], self.frames[b])
                   for n, a in enumerate(shown) for b in shown[n + 1:])

    def arrange(self):
        x = 98
        for wid in sorted(self.shown(), key=lambda wid: -self.frames[wid][3]):
            w, h = self.frames[wid][2:]
            self.frames[wid] = (x, 41, w, h)
            x += w + 12
        self.arranged += 1

    def place(self, wid, value):
        if wid not in self.frames:
            return 'ENOENT'
        self.frames[wid] = tuple(int(v) for v in value.split(','))
        if self.mode_inside and self.settings[run.WIDGET_MODE] == '1' and self.crowded():
            self.later.append((self.clock() + 0.5, self.arrange))
        return None

    def close(self, wid):
        super().close(wid)
        if wid == '12':
            self.order.remove('12')
            self.settings[programs.CLOCK_OPEN] = '0'

    def enter(self):
        """What entering Widgets mode does to the widgets' places."""
        on = self.settings[run.SNAP_ON_ENTER] == '1'
        wanted = (on and not self.mode_never and not (self.mode_once and self.arranged)
                  or self.mode_always or self.mode_crowded_off and self.crowded()
                  or self.settings[run.AUTO_SNAP] == '1' and self.crowded())
        if wanted and self.mode_delay:
            self.later.append((self.clock() + self.mode_delay, self.arrange))
        elif wanted:
            self.arrange()
        if self.mode_forget:
            self.settings[run.SNAP_ON_ENTER] = '0'

    def apply(self, path, value):
        was = self.settings.get(path)
        super().apply(path, value)
        if path == run.AUTO_SNAP and self.mode_follow:
            self.settings[run.SNAP_ON_RELEASE] = value
        if path == run.SNAP_ON_RELEASE and self.mode_follow_back:
            self.settings[run.AUTO_SNAP] = value
        if path == run.SNAP_ON_ENTER and value == '1' != was and self.mode_eager:
            self.arrange()
        if path == programs.CLOCK_OPEN and value == '1' and '12' not in self.frames:
            self.frames['12'] = CLOCK
            self.order.append('12')
        elif path == programs.CLOCK_OPEN and value == '0' and '12' in self.frames:
            self.close('12')
        if path != run.WIDGET_MODE or value == was:
            return
        if value == '1':
            if not self.mode_deaf:
                self.hidden = set(self.programs()[int(self.mode_partial):])
            if self.mode_widget:
                self.hidden.add('4')
            if self.mode_shown:
                self.later.append((self.clock() + 0.5, self.hidden.clear))
            if self.mode_enter_theme:
                self.settings[run.THEME] = 'light'
            if self.mode_enter_snap:
                self.settings[run.AUTO_SNAP] = '0'
            self.focus = None
            self.enter()
        else:
            if not self.mode_stuck:
                self.hidden = set()
            if self.mode_moved:
                x, y, w, h = self.frames['7']
                self.frames['7'] = (x + 1, y, w, h)
            if self.mode_order:
                self.order.remove('7')
                self.order.append('7')
            if self.mode_leave_theme:
                self.settings[run.THEME] = 'light'
            if self.mode_late_theme:
                self.later.append((self.clock() + 0.5,
                                   lambda: self.settings.__setitem__(run.THEME, 'light')))
            if self.mode_leave_snap:
                self.settings[run.SNAP_ON_RELEASE] = '1'
            if self.mode_late_snap:
                self.later.append((self.clock() + 0.5,
                                   lambda: self.settings.__setitem__(run.AUTO_SNAP, '0')))
            if (self.mode_leaving and self.settings[run.SNAP_ON_ENTER] == '1'
                    or self.mode_leaving_off and self.crowded()):
                self.arrange()


class ModeTests(unittest.TestCase):
    def setUp(self):
        self.d = ModeDesk()

    def go(self):
        with self.d.guard(run.MODE_SETTINGS) as guard:
            self.guard = guard
            return run.mode_round_trips(self.d.drv, guard, 'calculator', SCREEN)

    def restored(self, theme='light', mode='0'):
        d = self.d
        self.assertTrue(self.guard.cleanup_ok, self.guard.problems)
        self.assertEqual({'4': d.forecast, '5': NEWS, '7': NOTES}, d.frames)
        self.assertEqual((theme, mode, '0', '1', '1', '0'),
                         tuple(d.settings[path] for path in (
                             run.THEME, run.WIDGET_MODE, run.AUTO_SNAP, run.SNAP_ON_RELEASE,
                             run.SNAP_ON_ENTER, programs.CLOCK_OPEN)))
        self.assertEqual(set(), d.hidden)
        self.assertEqual(['4', '5', '7'], d.stack())

    def fails(self, text):
        with self.assertRaisesRegex(run.CheckFailed, text):
            self.go()
        self.restored()

    def writes(self, path):
        return [line.rsplit(' ', 1)[1] for line in self.d.board.executed
                if line.startswith(f'write {path} ')]

    def test_each_theme_is_entered_and_left_and_the_desktop_restored(self):
        result = self.go()
        self.assertEqual({'programs': ['7', '9'], 'themes': ['light', 'dark', 'light', 'dark inside'],
                          'arranged': [ARRANGED, ARRANGED]}, result)
        self.restored()
        # light is shown already; then dark, light, dark inside and light back.
        self.assertEqual(['dark', 'light', 'dark', 'light'], self.writes(run.THEME))
        # Four entries for the themes and the snap pairs, one with no widgets
        # on the Desktop, one with snap on enter off and two with it on.
        self.assertEqual(['1', '0'] * 8, self.writes(run.WIDGET_MODE))
        self.assertEqual(['0', '1'], self.writes(run.ON_DESKTOP))
        # Off for the round trips, on for the two entries, off after them
        # and back to the value found.
        self.assertEqual(['0', '1', '0', '1'], self.writes(run.SNAP_ON_ENTER))
        self.assertEqual(2, self.d.arranged)
        self.assertEqual([], self.writes(programs.CLOCK_OPEN))

    def test_snap_on_enter_found_off_stays_off(self):
        self.d.settings[run.SNAP_ON_ENTER] = '0'
        self.go()
        self.assertTrue(self.guard.cleanup_ok, self.guard.problems)
        self.assertEqual('0', self.d.settings[run.SNAP_ON_ENTER])
        self.assertEqual(['1', '0'], self.writes(run.SNAP_ON_ENTER))

    def test_snap_on_enter_is_written_back_after_the_windows_and_widgets_mode(self):
        d = self.d
        d.apply(run.WIDGET_MODE, '1')
        # The user has dragged Weather over News inside Widgets mode.
        d.frames['4'] = OVER_NEWS
        found = dict(d.frames)
        self.go()
        self.assertTrue(self.guard.cleanup_ok, self.guard.problems)
        self.assertEqual(found, d.frames)
        self.assertEqual(('1', '1'), (d.settings[run.WIDGET_MODE], d.settings[run.SNAP_ON_ENTER]))
        done = d.board.executed
        last = {path: max(n for n, line in enumerate(done) if line.startswith(f'write {path} '))
                for path in (run.WIDGET_MODE, run.SNAP_ON_ENTER)}
        frames = max(n for n, line in enumerate(done)
                     if line.startswith('write /surface/windows/4/frame '))
        self.assertLess(frames, last[run.WIDGET_MODE])
        self.assertLess(last[run.WIDGET_MODE], last[run.SNAP_ON_ENTER])
        self.assertEqual(f'write {run.SNAP_ON_ENTER} 1', done[last[run.SNAP_ON_ENTER]])

    def test_failure_with_snap_on_enter_on_leaves_the_widgets_as_found_in_widgets_mode(self):
        d = self.d
        d.apply(run.WIDGET_MODE, '1')
        d.frames['4'] = OVER_NEWS
        found = dict(d.frames)
        d.mode_inside = True
        with self.assertRaisesRegex(run.CheckFailed, 'snap on enter on: inside Widgets mode'):
            self.go()
        self.assertTrue(self.guard.cleanup_ok, self.guard.problems)
        self.assertEqual(found, d.frames)
        self.assertEqual(('1', '1'), (d.settings[run.WIDGET_MODE], d.settings[run.SNAP_ON_ENTER]))

    def test_clock_is_opened_when_one_widget_is_shown_and_closed_after(self):
        d = self.d
        del d.frames['5']
        d.order.remove('5')
        result = self.go()
        self.assertTrue(self.guard.cleanup_ok, self.guard.problems)
        self.assertEqual([{'12': (396, 41, 228, 146), '4': (98, 41, 286, 344)}] * 2,
                         result['arranged'])
        self.assertEqual({'4': d.forecast, '7': NOTES}, d.frames)
        self.assertEqual('0', d.settings[programs.CLOCK_OPEN])
        self.assertEqual('1', self.writes(programs.CLOCK_OPEN)[0])

    def test_clock_that_does_not_open_fails(self):
        d = self.d
        del d.frames['5']
        d.order.remove('5')
        d.board.on_write[programs.CLOCK_OPEN] = lambda value: None
        with self.assertRaisesRegex(run.CheckFailed, f'{programs.CLOCK_OPEN} does not read the '
                                    'value written'):
            self.go()

    def test_widget_that_does_not_go_where_it_is_placed_fails(self):
        self.d.board.on_write['/surface/windows/4/frame'] = lambda value: None
        with self.assertRaisesRegex(run.CheckFailed, r'snap on enter off: widget 4 placed at '
                                    r'\(52, 70, 286, 344\) over widget 5: not seen in 1 s'):
            self.go()

    def test_widgets_moved_on_entering_with_snap_on_enter_off_fail(self):
        self.d.mode_always = True
        self.fails('Widgets mode entered under the light theme: the windows as')
        self.d = ModeDesk()
        self.d.mode_crowded_off = True
        self.fails('snap on enter off: 1 s after Widgets mode was entered: the widgets read '
                   r"\{'4': \(472, 41, 286, 344\), '5': \(98, 41, 362, 520\)\}, placed as "
                   r"\{'4': \(52, 70, 286, 344\), '5': \(12, 40, 362, 520\)\}")

    def test_widgets_moved_on_leaving_fail(self):
        self.d.mode_leaving_off = True
        self.fails('snap on enter off: after Widgets mode was left: the widgets read')
        self.d = ModeDesk()
        self.d.mode_leaving = True
        self.fails('snap on enter on: after Widgets mode was left: the widgets read')

    def test_widgets_moved_by_the_write_of_snap_on_enter_fail(self):
        self.d.mode_eager = True
        # The write that puts the setting back moves them once more.
        with self.assertRaisesRegex(run.CheckFailed, 'snap on enter on: outside Widgets mode: '
                                    'the widgets read'):
            self.go()

    def test_widgets_left_overlapping_on_entering_with_snap_on_enter_on_fail(self):
        self.d.mode_never = True
        self.fails('snap on enter on: Widgets mode entered the first time: no two widgets '
                   'overlapping with snap on enter on: not seen in 3 s')
        self.assertEqual(0, self.d.arranged)

    def test_widgets_arranged_at_the_first_entry_alone_fail(self):
        self.d.mode_once = True
        self.fails('snap on enter on: Widgets mode entered the second time: no two widgets '
                   'overlapping with snap on enter on: not seen in 3 s')

    def test_widgets_are_given_three_seconds_to_part(self):
        self.d.mode_delay = 2.5
        self.go()
        self.restored()
        self.d = ModeDesk()
        self.d.mode_delay = 3.5
        self.fails('snap on enter on: Widgets mode entered the first time: no two widgets '
                   'overlapping with snap on enter on: not seen in 3 s')

    def test_widgets_arranged_inside_widgets_mode_fail(self):
        self.d.mode_inside = True
        self.fails('snap on enter on: inside Widgets mode: the widgets read')

    def test_snap_on_enter_turned_off_by_entering_fails(self):
        self.d.mode_forget = True
        self.fails(f'{run.SNAP_ON_ENTER} reads 0 inside Widgets mode, entered the first time '
                   'with 1 written')

    def test_auto_snap_left_on_by_the_snap_pairs_is_off_for_the_entries(self):
        self.assertEqual('1', run.MODE_SNAPS[-1][0])
        self.go()
        writes = self.writes(run.AUTO_SNAP)
        self.assertEqual('0', writes[-1])
        # The entry with snap on enter off arranged nothing.
        self.assertEqual(2, self.d.arranged)

    def test_dark_theme_and_snap_settings_of_the_user_come_back(self):
        d = self.d
        d.settings.update({run.THEME: 'dark', run.AUTO_SNAP: '1', run.SNAP_ON_RELEASE: '0'})
        self.go()
        self.assertTrue(self.guard.cleanup_ok, self.guard.problems)
        self.assertEqual(('dark', '0', '1', '0', '1'),
                         tuple(d.settings[path] for path in (
                             run.THEME, run.WIDGET_MODE, run.AUTO_SNAP, run.SNAP_ON_RELEASE,
                             run.SNAP_ON_ENTER)))
        self.assertEqual({'4': d.forecast, '5': NEWS, '7': NOTES}, d.frames)

    def test_desktop_found_in_widgets_mode_is_left_first_and_entered_again_after(self):
        d = self.d
        d.apply(run.WIDGET_MODE, '1')
        self.assertEqual({'7'}, d.hidden)
        self.go()
        self.assertTrue(self.guard.cleanup_ok, self.guard.problems)
        self.assertEqual('1', d.settings[run.WIDGET_MODE])
        self.assertEqual({'7'}, d.hidden)

    def test_cleanup_leaves_widgets_mode_and_restores_the_theme_before_the_windows(self):
        self.d.mode_shown = True
        with self.assertRaisesRegex(run.CheckFailed, 'the dark theme written inside'):
            self.go()
        self.restored()
        done = self.d.board.executed
        close = done.index('write /surface/windows/9/close 1')
        self.assertLess(max(n for n, line in enumerate(done)
                            if line.startswith(f'write {run.WIDGET_MODE} ')), close)
        self.assertLess(max(n for n, line in enumerate(done)
                            if line.startswith(f'write {run.THEME} ')), close)

    def test_theme_comes_back_when_widgets_mode_cannot_be_left(self):
        d = self.d
        d.settings[run.THEME] = 'dark'
        took = d.board.on_write[run.WIDGET_MODE]
        d.board.on_write[run.WIDGET_MODE] = lambda value: 'EIO' if value == '0' else took(value)
        with self.assertRaises(driver.ShellError) as raised:
            self.go()
        self.assertRegex(raised.exception.__notes__[0], 'turn auto-snap and snap on enter off, '
                         'show the widgets on the Desktop, leave Widgets mode and restore the '
                         'theme before the windows: ShellError')
        self.assertEqual(('dark', '1'), (d.settings[run.THEME], d.settings[run.WIDGET_MODE]))

    def apart(self, faulty, text):
        """Run the check on a desktop where ``faulty(desk, wid, since)`` says
        whether a window is out; ``since`` holds the writes from the first
        that turned the widgets on the Desktop off."""
        self.d = d = ModeDesk()
        off = f'write {run.ON_DESKTOP} 0'

        def out(wid):
            done = d.board.executed
            since = done[done.index(off):] if off in done else []
            return faulty(d, wid, since)
        d.out = out
        self.fails(text + r': the windows as \(ID, frame, hidden, widget\) .*: not seen in 1 s')
        self.assertEqual(['0', '1'], self.writes(run.ON_DESKTOP))
        done = d.board.executed
        self.assertLess(done.index(off.replace(' 0', ' 1')),
                        done.index('write /surface/windows/9/close 1'))

    def test_widgets_shown_or_hidden_in_the_wrong_mode_with_them_off_fail(self):
        entered = f'write {run.WIDGET_MODE} 1'
        right = ModeDesk.out
        for faulty, text in (
                (lambda d, wid, since: wid in d.hidden, 'before'),
                (lambda d, wid, since: wid in d.hidden or bool(since) and wid in d.widgets,
                 'inside'),
                (lambda d, wid, since: (wid in d.hidden if entered in since else right(d, wid)),
                 'after')):
            with self.subTest(text=text):
                self.apart(faulty, f'no widgets on the Desktop, {text} Widgets mode')

    def test_widgets_that_stay_hidden_once_they_are_on_again_fail(self):
        self.apart(lambda d, wid, since: (
            wid in d.hidden or bool(since) and wid in d.widgets
            and d.settings[run.WIDGET_MODE] == '0'), 'widgets on the Desktop again')

    def test_program_that_stays_shown_in_widgets_mode_fails(self):
        for flag in ('mode_deaf', 'mode_partial'):
            self.d = ModeDesk()
            setattr(self.d, flag, True)
            self.fails('Widgets mode entered under the light theme: the windows as '
                       r'\(ID, frame, hidden, widget\) .*: not seen in 1 s')

    def test_program_shown_again_inside_widgets_mode_fails_at_the_next_look(self):
        self.d.mode_shown = True
        self.fails('the dark theme written inside Widgets mode: the windows as')

    def test_widget_hidden_in_widgets_mode_fails(self):
        self.d.mode_widget = True
        self.fails('Widgets mode entered under the light theme: the windows as')

    def test_program_still_hidden_after_leaving_fails(self):
        self.d.mode_stuck = True
        with self.assertRaisesRegex(run.CheckFailed, 'Widgets mode left under the light theme: '
                                    'the windows as'):
            self.go()

    def test_program_moved_or_reordered_by_leaving_fails(self):
        self.d.mode_moved = True
        with self.assertRaisesRegex(run.CheckFailed, 'Widgets mode left under the light theme: '
                                    'the windows as'):
            self.go()
        self.d = ModeDesk()
        self.d.mode_order = True
        self.fails('Widgets mode left under the light theme: the windows as')

    def test_window_hidden_before_the_check_fails(self):
        self.d.hidden = {'7'}
        with self.assertRaisesRegex(run.CheckFailed, 'windows 7 are hidden outside Widgets mode'):
            self.go()

    def test_theme_forced_back_on_entering_or_leaving_fails(self):
        self.d.mode_enter_theme = True
        self.fails(f'Widgets mode entered under the dark theme: {run.THEME} reads light, dark '
                   'before')
        self.d = ModeDesk()
        self.d.mode_leave_theme = True
        self.fails(f'Widgets mode left under the dark theme: {run.THEME} reads light, dark before')

    def test_theme_forced_back_a_moment_after_leaving_fails(self):
        self.d.mode_late_theme = True
        self.fails(f'{run.THEME} reads light 1 s after Widgets mode was left with dark written '
                   'inside it')

    def test_theme_that_does_not_show_in_time_names_the_node(self):
        self.d.board.on_write[run.THEME] = lambda value: None
        self.fails(f'{run.THEME} does not read the value written 5 s after the write')

    def test_theme_is_given_five_seconds_to_show(self):
        d = self.d
        d.set = lambda path, value: (
            d.queued.append((d.clock() + (4.5 if path == run.THEME else 0.0), path, value)))
        self.go()
        self.restored()

    def test_snap_setting_that_follows_the_other_fails(self):
        self.d.mode_follow = True
        self.fails('inside Widgets mode: auto_snap and snap_on_release read 1 and 1, 1 and 0 '
                   'written')
        self.d = ModeDesk()
        self.d.mode_follow_back = True
        self.fails('inside Widgets mode: auto_snap and snap_on_release read 1 and 1, 0 and 1 '
                   'written')

    def test_snap_setting_changed_by_leaving_fails(self):
        self.d.mode_leave_snap = True
        self.fails('1 s after Widgets mode was left: auto_snap and snap_on_release read 1 and 1, '
                   '1 and 0 written')
        self.d = ModeDesk()
        self.d.mode_late_snap = True
        self.fails('1 s after Widgets mode was left: auto_snap and snap_on_release read 0 and 0, '
                   '1 and 0 written')

    def test_each_snap_pair_differs_from_the_one_before_in_one_setting(self):
        pairs = run.MODE_SNAPS
        changes = set()
        for before, after in zip(pairs, pairs[1:]):
            changed = [n for n in (0, 1) if before[n] != after[n]]
            self.assertEqual(1, len(changed), (before, after))
            if after[changed[0]] != after[1 - changed[0]]:
                changes.add((changed[0], after[changed[0]]))
        # Each setting goes to 0 and to 1 while the other holds the opposite.
        self.assertEqual({(0, '0'), (0, '1'), (1, '0'), (1, '1')}, changes)
        self.assertNotEqual(*pairs[-1])

    def test_program_that_does_not_open_fails(self):
        self.d.break_launch = True
        self.fails('one new window for calculator: not seen in 5 s')


class SuiteTests(unittest.TestCase):
    def test_workload_modes_runs_after_workload_drag_and_before_restore(self):
        d = ModeDesk()
        d.settings[run.THEME] = 'dark'
        keys = [key for key, _label in run.CATEGORIES]
        self.assertEqual(['workload-drag', 'workload-modes'], keys[5:7])
        results, clean = run.run(d.drv, d, ['workload-modes'], base.CANDIDATE, base.BUNDLE)
        self.assertEqual([('inventory', 'passed'), ('workload-modes', 'passed')],
                         [(r['key'], r['status']) for r in results])
        self.assertTrue(clean)
        self.assertEqual(['7', '9'], results[1]['detail']['programs'])
        self.assertEqual(('dark', '0', '1'), tuple(
            d.settings[path] for path in (run.THEME, run.AUTO_SNAP, run.SNAP_ON_RELEASE)))


if __name__ == '__main__':
    unittest.main()
