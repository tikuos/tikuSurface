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

NOTES = (300, 100, 400, 300)
CALCULATOR = (500, 190, 420, 320)


class ModeDesk(base.Desktop):
    """The scripted desktop with a theme and Widgets mode.

    A theme other than the one shown reads 1.75 s after its write.  Entering
    Widgets mode hides each program window and drops the focus; leaving it
    shows the windows it hid.  The attributes named ``mode_*`` switch one
    behaviour to a faulty one.
    """

    def __init__(self):
        super().__init__()
        self.settings.update({run.THEME: 'light', run.WIDGET_MODE: '0',
                              run.AUTO_SNAP: '0', run.SNAP_ON_RELEASE: '1'})
        for name in ('deaf', 'partial', 'widget', 'stuck', 'moved', 'order', 'enter_theme',
                     'leave_theme', 'late_theme', 'follow', 'follow_back', 'enter_snap',
                     'leave_snap', 'late_snap', 'shown'):
            setattr(self, 'mode_' + name, False)
        self.later = []
        for path in (run.THEME, run.WIDGET_MODE):
            self.board.nodes[path] = lambda path=path: self.setting(path)
            self.board.on_write[path] = lambda value, path=path: self.set(path, value)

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

    def apply(self, path, value):
        was = self.settings.get(path)
        super().apply(path, value)
        if path == run.AUTO_SNAP and self.mode_follow:
            self.settings[run.SNAP_ON_RELEASE] = value
        if path == run.SNAP_ON_RELEASE and self.mode_follow_back:
            self.settings[run.AUTO_SNAP] = value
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


class ModeTests(unittest.TestCase):
    def setUp(self):
        self.d = ModeDesk()

    def go(self):
        with self.d.guard(run.MODE_SETTINGS) as guard:
            self.guard = guard
            return run.mode_round_trips(self.d.drv, guard, 'calculator')

    def restored(self, theme='light', mode='0'):
        d = self.d
        self.assertTrue(self.guard.cleanup_ok, self.guard.problems)
        self.assertEqual({'4': d.forecast, '7': NOTES}, d.frames)
        self.assertEqual((theme, mode, '0', '1'),
                         tuple(d.settings[path] for path in (run.THEME, run.WIDGET_MODE,
                                                             run.AUTO_SNAP, run.SNAP_ON_RELEASE)))
        self.assertEqual(set(), d.hidden)
        self.assertEqual(['4', '7'], d.stack())

    def fails(self, text):
        with self.assertRaisesRegex(run.CheckFailed, text):
            self.go()
        self.restored()

    def writes(self, path):
        return [line.rsplit(' ', 1)[1] for line in self.d.board.executed
                if line.startswith(f'write {path} ')]

    def test_each_theme_is_entered_and_left_and_the_desktop_restored(self):
        result = self.go()
        self.assertEqual({'programs': ['7', '9'], 'themes': ['light', 'dark', 'light', 'dark inside']},
                         result)
        self.restored()
        # light is shown already; then dark, light, dark inside and light back.
        self.assertEqual(['dark', 'light', 'dark', 'light'], self.writes(run.THEME))
        self.assertEqual(['1', '0'] * 4, self.writes(run.WIDGET_MODE))

    def test_dark_theme_and_snap_settings_of_the_user_come_back(self):
        d = self.d
        d.settings.update({run.THEME: 'dark', run.AUTO_SNAP: '1', run.SNAP_ON_RELEASE: '0'})
        self.go()
        self.assertTrue(self.guard.cleanup_ok, self.guard.problems)
        self.assertEqual(('dark', '0', '1', '0'),
                         tuple(d.settings[path] for path in (run.THEME, run.WIDGET_MODE,
                                                             run.AUTO_SNAP, run.SNAP_ON_RELEASE)))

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
        self.assertRegex(raised.exception.__notes__[0], 'turn auto-snap off, leave Widgets mode '
                         'and restore the theme before the windows: ShellError')
        self.assertEqual(('dark', '1'), (d.settings[run.THEME], d.settings[run.WIDGET_MODE]))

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
        self.assertEqual(['workload-drag', 'workload-modes', 'restore'], keys[-3:])
        results, clean = run.run(d.drv, d, ['workload-modes'], base.CANDIDATE, base.BUNDLE)
        self.assertEqual([('inventory', 'passed'), ('workload-modes', 'passed')],
                         [(r['key'], r['status']) for r in results])
        self.assertTrue(clean)
        self.assertEqual(['7', '9'], results[1]['detail']['programs'])
        self.assertEqual(('dark', '0', '1'), tuple(
            d.settings[path] for path in (run.THEME, run.AUTO_SNAP, run.SNAP_ON_RELEASE)))


if __name__ == '__main__':
    unittest.main()
