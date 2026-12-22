#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# test_bench_smooth.py - Tests of the timed drags, scroll and presses
#
# Runs the window drag, the scroll, the key and switching presses, the
# measurements under load and the drag soak of bench/timing.py against the
# scripted desktop of test_bench_timing.py.
#
# SPDX-License-Identifier: Apache-2.0

"""Tests of the drags, the scroll and the presses bench/timing.py times."""
import importlib.util
from pathlib import Path
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('surface_bench_timing_tests_smooth_base',
                                              ROOT / 'tests/test_bench_timing.py')
timed = importlib.util.module_from_spec(spec)
spec.loader.exec_module(timed)
timing, run, driver, base, programs = timed.timing, timed.run, timed.driver, timed.base, timed.programs

HOME = timed.HOME
PROFILE = base.CANDIDATE['profile']
PROGRAM = (500, 190, 420, 320)
TAB = (530, 202)
READER = (97, 29, 560, 511)
ARTICLE = (507, 430)
INSIDE, OUTSIDE = timed.INSIDE, timed.OUTSIDE
KEYS = [(563, 350), (668, 398), (773, 446), (869, 484)]


class Case(timed.Case):
    def downs(self):
        return [tuple(int(v) for v in value[5:].split(',')) for value in self.control('down')]

    def ups(self):
        return [tuple(int(v) for v in value[3:].split(',')) for value in self.control('up')]


class BreachTests(unittest.TestCase):
    def test_median_and_p95_over_their_ceilings_are_named(self):
        record = timing.metric('m.gap_us', [10, 20, 30, 40, 1000])
        self.assertEqual((30, 40), (record['p50'], record['p95']))
        for budget, found in (
                ({'p50_ceiling': 30}, []),
                ({'p50_ceiling': 29}, ['m.gap_us: p50=30 us over its ceiling of 29']),
                ({'p95_ceiling': 40}, []),
                ({'p95_ceiling': 39}, ['m.gap_us: p95=40 us over its ceiling of 39']),
                ({'p50_ceiling': 0, 'p95_ceiling': 0, 'ceiling': 999},
                 ['m.gap_us: over_ceiling_count=1 of 5 samples, max=1000 us, ceiling=999',
                  'm.gap_us: p50=30 us over its ceiling of 0',
                  'm.gap_us: p95=40 us over its ceiling of 0'])):
            with self.subTest(budget=budget):
                self.assertEqual(found, timing.breaches(record, {'m.gap_us': budget}))

    def test_warmup_enters_no_median(self):
        record = timing.metric('m.gap_us', [10, 10, 10], warmup=[900, 900])
        self.assertEqual([], timing.breaches(record, {'m.gap_us': {'p50_ceiling': 10}}))


class MetricsTests(unittest.TestCase):
    REPORT = {'latency': [5, 6], 'post_delay': [1, 2, 3], 'gaps': [40], 'positions': 7,
              'dropped_moves': 1}

    def test_samples_of_every_report_and_one_count_for_each(self):
        other = {'latency': [9], 'post_delay': [4], 'gaps': [41, 42], 'positions': 3,
                 'dropped_moves': 2}
        named = {record['name']: record for record in
                 timing.motion_metrics('kind', [self.REPORT, other])}
        self.assertEqual(['motion.kind.latency_us', 'motion.kind.post_delay_us',
                          'motion.kind.frame_gap_us', 'motion.kind.positions',
                          'motion.kind.dropped_moves'], list(named))
        self.assertEqual(([5, 6, 9], [1, 2, 3, 4], [40, 41, 42], [7, 3], [1, 2]), tuple(
            record['samples'] for record in named.values()))
        self.assertEqual(('count', 'higher'), (named['motion.kind.positions']['unit'],
                                               named['motion.kind.positions']['direction']))
        self.assertEqual(('count', 'lower'), (named['motion.kind.dropped_moves']['unit'],
                                              named['motion.kind.dropped_moves']['direction']))
        self.assertEqual('us', named['motion.kind.frame_gap_us']['unit'])

    def test_replay_with_one_frame_gives_no_gap_to_judge(self):
        with self.assertRaisesRegex(run.CheckFailed, 'motion.kind.frame_gap_us: no samples'):
            timing.motion_metrics('kind', [{**self.REPORT, 'gaps': []}])


class FollowTests(Case):
    def go(self):
        return self.measure(lambda drv, guard: timing.motion(drv, guard, base.SCREEN))

    def test_widget_that_stays_behind_fails_the_drag(self):
        self.d.no_follow = True
        with self.assertRaisesRegex(run.CheckFailed, r'Weather near \(760, 40\) with the pointer '
                                    r'\(60, 0\) from its press: not seen in 1 s; last read '
                                    r'\(700, 40, 286, 344\)'):
            self.go()
        self.assertEqual(1, len(self.control('replay')))
        self.assertEqual('trace=off', self.d.control[-1])
        self.restored()

    def test_widget_within_the_slop_follows(self):
        for shift, follows in ((8, True), (-8, True), (9, False), (-9, False)):
            with self.subTest(shift=shift):
                self.d = timed.TimingDesk()
                self.d.shift = shift
                with self.assertRaisesRegex(run.CheckFailed, 'Weather back at' if follows
                                            else 'Weather near'):
                    self.go()

    def test_widget_off_the_pointer_in_rows_does_not_follow(self):
        for rows, pattern in ((8, None), (9, 'Weather near')):
            with self.subTest(rows=rows):
                self.d = d = timed.TimingDesk()
                replay = d.replay
                state = []

                def lift(rest, d=d, replay=replay, state=state, rows=rows):
                    code = replay(rest)
                    x, y, w, h = d.frames['4']
                    d.frames['4'] = (x, y + (rows if not state else -rows), w, h)
                    state.append(rest)
                    return code
                d.replay = lift
                if pattern:
                    with self.assertRaisesRegex(run.CheckFailed, pattern):
                        self.go()
                else:
                    self.go()

    def test_widget_of_another_size_does_not_follow(self):
        d = self.d
        replay = d.replay

        def grow(rest):
            code = replay(rest)
            x, y, w, h = d.frames['4']
            d.frames['4'] = (x, y, w, h + 1)
            return code
        d.replay = grow
        with self.assertRaisesRegex(run.CheckFailed, 'Weather near'):
            self.go()

    def test_summary_holds_the_figures_and_no_sample(self):
        report = self.go()['report']
        self.assertEqual(['dropped_moves', 'frames', 'leading_gap', 'moves', 'pauses',
                          'positions', 'shown', 'trailing_gap'], sorted(report))


class WindowDragTests(Case):
    def go(self):
        return self.measure(lambda drv, guard: timing.window_drag(drv, guard, base.SCREEN,
                                                                  PROFILE))

    def test_window_of_the_ek_ra8p1_profile_opens_under_its_package_id(self):
        d = self.d
        d.OPENS = {'org.tikuos.calculator': d.OPENS['calculator']}
        result = self.measure(lambda drv, guard: timing.window_drag(
            drv, guard, base.SCREEN, base.RA8P1['profile']))
        self.assertEqual((PROGRAM, ['org.tikuos.calculator']), (result['frame'], d.launched))
        self.setUp()
        self.d.OPENS = {'org.tikuos.calculator': self.d.OPENS['calculator']}
        with self.assertRaisesRegex(driver.ShellError, 'EINVAL'):
            self.measure(lambda drv, guard: timing.window_drag(drv, guard, base.SCREEN, PROFILE))
        self.assertEqual([], self.d.launched)

    def test_window_is_dragged_by_its_tab_each_way(self):
        d = self.d
        result = self.go()
        named = self.named(result)
        self.assertEqual(['motion.window.latency_us', 'motion.window.post_delay_us',
                          'motion.window.frame_gap_us', 'motion.window.positions',
                          'motion.window.dropped_moves'], list(named))
        self.assertEqual([12000] * 60, named['motion.window.latency_us']['samples'])
        self.assertEqual([34000] * 58, named['motion.window.frame_gap_us']['samples'])
        self.assertEqual((PROGRAM, 60), (result['frame'], result['travel']))
        self.assertEqual(['calculator'], d.launched)
        self.assertEqual(['trace=arm', f'down={TAB[0]},{TAB[1]}',
                          f'replay={TAB[0]},{TAB[1]},{TAB[0] + 60},{TAB[1]},60,17',
                          f'replay={TAB[0] + 60},{TAB[1]},{TAB[0]},{TAB[1]},60,17',
                          f'up={TAB[0]},{TAB[1]}', 'trace=off', 'trace=off'], d.control)
        self.assertEqual(8, len(result['report']))
        self.restored()

    def test_snap_is_off_and_the_theme_light_during_the_drag(self):
        d = self.d
        d.settings[run.THEME] = 'dark'
        seen = []
        replay = d.replay
        d.replay = lambda rest: (seen.append(tuple(d.settings[path] for path in (
            run.THEME, run.AUTO_SNAP, run.SNAP_ON_RELEASE))), replay(rest))[1]
        self.go()
        self.assertEqual([('light', '0', '0')] * 2, seen)
        self.assertEqual('dark', d.settings[run.THEME])

    def test_window_near_the_right_edge_is_dragged_left(self):
        d = self.d
        d.program_frame = (545, 190, 420, 320)
        result = self.go()
        self.assertEqual(-60, result['travel'])
        self.assertEqual('replay=575,202,515,202,60,17', self.control('replay')[0])
        d.program_frame = (544, 190, 420, 320)
        self.assertEqual(60, self.go()['travel'])

    def test_window_with_no_room_either_way_is_refused(self):
        self.d.program_frame = (29, 190, 990, 320)
        self.fails(lambda drv, guard: timing.window_drag(drv, guard, base.SCREEN, PROFILE),
                   r'calculator at \(29, 190, 990, 320\) has no room for a drag of 60 px')
        self.assertEqual([], self.d.control)
        self.d.program_frame = (30, 190, 990, 320)
        self.assertEqual(-60, self.go()['travel'])

    def test_faults_of_the_window_fail_the_drag(self):
        for fault, value, pattern in (
                ('no_follow', True, r'calculator near \(560, 190\) with the pointer \(60, 0\)'),
                ('shift', 1, r'calculator back at \(500, 190, 420, 320\) after the drag'),
                ('no_window', 'calculator', "one focused window titled 'Calculator'"),
                ('wrong_title', 'calculator', "one focused window titled 'Calculator'"),
                ('unfocused', True, "one focused window titled 'Calculator'"),
                ('twin', 'calculator', "one focused window titled 'Calculator'"),
                ('capacity', 100, 'the trace overflowed'),
                ('lost_last', True, 'the last move of the trace was never shown'),
                ('touch_at', 0, 'the panel was touched during the window drag')):
            with self.subTest(fault=fault):
                self.d = d = timed.TimingDesk()
                setattr(d, fault, value)
                if fault == 'touch_at':
                    replay = d.replay
                    d.replay = lambda rest: (setattr(d, 'touches', 'touch 9,9\n'), replay(rest))[1]
                with self.assertRaisesRegex(driver.DriverError, pattern):
                    self.go()
                self.assertFalse(d.grab)
                self.assertNotIn('9', d.frames)
                self.assertNotIn('10', d.frames)

    def test_second_window_of_the_launch_fails(self):
        d = self.d
        d.twin = 'calculator'
        windows = d.windows

        def first_focused():
            windows()
            if '9' in d.frames:
                d.focus = '9'
            return windows()
        d.board.nodes[run.WINDOWS] = first_focused
        with self.assertRaisesRegex(run.CheckFailed, "one focused window titled 'Calculator'"):
            self.go()

    def test_covered_tab_stops_the_drag_before_the_trace(self):
        self.d.board.nodes[programs.DESKBAR_FRAME] = '520,195,40,20\n'
        self.fails(lambda drv, guard: timing.window_drag(drv, guard, base.SCREEN, PROFILE),
                   'the tab of calculator at 530,202 is under the Deskbar')
        self.assertEqual([], self.d.control)

    def test_state_is_held_across_the_drag(self):
        d = self.d
        replay = d.replay
        d.replay = lambda rest: (d.settings.__setitem__(run.FONT_SIZE, '12'), replay(rest))[1]
        with self.assertRaisesRegex(run.CheckFailed, 'the window drag did not run under one '
                                    'state: font read 16 before and 12 after'):
            self.go()

    def test_window_is_given_its_first_frames(self):
        d = self.d
        d.launch_lag = 0.5
        at = []
        on_control = d.on_control
        d.board.on_write[programs.CONTROL] = lambda value: (at.append(d.clock()),
                                                            on_control(value))[1]
        start = d.clock()
        self.go()
        self.assertGreaterEqual(at[0] - start, 0.5 + timing.WINDOW_SETTLE)


class KeyTests(Case):
    def go(self):
        return self.measure(lambda drv, guard: timing.key_presses(drv, guard, PROFILE))

    def test_each_key_is_pressed_and_released_on_the_tab(self):
        d = self.d
        d.key_plan = [(1, 2, 3), (4, 5, 6)] + [(10 * n, 20 * n, 30 * n) for n in range(1, 17)]
        result = self.go()
        named = self.named(result)
        self.assertEqual(['press.program_key.input_us', 'press.program_key.queue_us',
                          'press.program_key.submit_us', 'press.program_key.present_us'],
                         list(named))
        self.assertEqual([60 * n for n in range(1, 17)],
                         named['press.program_key.input_us']['samples'])
        self.assertEqual([6, 15], named['press.program_key.input_us']['warmup_samples'])
        self.assertEqual([10 * n for n in range(1, 17)],
                         named['press.program_key.queue_us']['samples'])
        self.assertEqual([20 * n for n in range(1, 17)],
                         named['press.program_key.submit_us']['samples'])
        self.assertEqual([30 * n for n in range(1, 17)],
                         named['press.program_key.present_us']['samples'])
        self.assertEqual([KEYS[0]] * 2 + [key for key in KEYS for _n in range(4)], self.downs())
        self.assertEqual([TAB] * 18, self.ups())
        self.assertEqual({'least': 134400, 'most': 134400}, result['pixels'])
        self.assertEqual(PROGRAM, result['frame'])
        self.restored()

    def test_least_and_most_pixels_are_of_the_judged_presses(self):
        d = self.d
        shown = iter([1, 2] + [500 + n for n in range(16)])
        press = d.press_program

        def repaint(wid, px, py):
            press(wid, px, py)
            d.shown = next(shown)
        d.press_program = repaint
        self.assertEqual({'least': 500, 'most': 515}, self.go()['pixels'])

    def test_faults_of_the_keys_fail_the_presses(self):
        for fault, value, pattern in (
                ('deaf_key', True, 'a frame after the press at 563,350: not seen in 2 s'),
                ('skew', 1, 'its stages add up to'),
                ('wander', True, r'calculator moved from \(500, 190, 420, 320\) under presses'),
                ('no_window', 'calculator', "one focused window titled 'Calculator'"),
                ('old_image', True, 'the image does not split a press by stage')):
            with self.subTest(fault=fault):
                self.d = d = timed.TimingDesk()
                setattr(d, fault, value)
                with self.assertRaisesRegex(driver.DriverError, pattern):
                    self.go()
                self.assertNotIn('9', d.frames)
                self.assertFalse(d.grab)

    def test_touch_or_a_changed_state_voids_the_presses(self):
        d = self.d
        press = d.press_program
        d.press_program = lambda *a: (setattr(d, 'touches', 'touch 1,1\n'), press(*a))[1]
        with self.assertRaisesRegex(run.CheckFailed, 'the panel was touched during the key '
                                    'presses'):
            self.go()
        self.d = d = timed.TimingDesk()
        press = d.press_program
        d.press_program = lambda *a: (d.settings.__setitem__(run.THEME, 'dark'), press(*a))[1]
        with self.assertRaisesRegex(run.CheckFailed, 'the key presses did not run under one '
                                    'state: theme read light before and dark after'):
            self.go()

    def test_covered_key_or_tab_stops_before_any_press(self):
        for frame, pattern in (('760,440,30,20', 'the key of calculator at 773,446 is under'),
                               ('520,195,40,20', 'the tab of calculator at 530,202 is under')):
            with self.subTest(frame=frame):
                self.d = timed.TimingDesk()
                self.d.board.nodes[programs.DESKBAR_FRAME] = frame + '\n'
                self.fails(lambda drv, guard: timing.key_presses(drv, guard, PROFILE), pattern)
                self.assertEqual([], self.d.control)

    def test_long_key_press_breaks_its_ceiling_in_a_run(self):
        d = self.d
        d.key_plan = [(1, 1, 1)] * 5 + [(1, 99999, 1)]
        results, clean, metrics = timing.run_timed(d.drv, d, ['keys'], base.CANDIDATE, None,
                                                   timed.BUDGETS)
        self.assertEqual(('keys', 'failed'), (results[1]['key'], results[1]['status']))
        self.assertEqual(['press.program_key.input_us: over_ceiling_count=1 of 18 samples, '
                          'max=100001 us, ceiling=100000'], results[1]['detail']['breaches'])
        self.assertEqual((True, 4), (clean, len(metrics)))


class SwitchTests(Case):
    def go(self):
        return self.measure(lambda drv, guard: timing.switch_presses(drv, guard, base.BUNDLE,
                                                                     PROFILE))

    def test_presses_alternate_and_the_last_is_on_the_widget(self):
        d = self.d
        d.tab_stages = (5, 6, 7)
        d.plan = [(n, 2 * n, 3 * n) for n in range(1, 9)]
        result = self.go()
        named = self.named(result)
        self.assertEqual(['press.switch.input_us', 'press.switch.queue_us',
                          'press.switch.submit_us', 'press.switch.present_us'], list(named))
        self.assertEqual([18] * 8 + [6 * n for n in range(1, 9)],
                         named['press.switch.input_us']['samples'])
        self.assertEqual([5] * 8 + list(range(1, 9)), named['press.switch.queue_us']['samples'])
        self.assertNotIn('warmup_samples', named['press.switch.input_us'])
        self.assertEqual([TAB, INSIDE] * 8, self.downs())
        self.assertEqual([TAB, OUTSIDE] * 8, self.ups())
        self.assertEqual({'to_widget': [2880] * 7 + [614400], 'to_program': [34048] * 8},
                         result['pixels'])
        self.assertEqual(['calculator'], d.launched)
        self.restored()

    def test_pixels_are_sorted_by_surface(self):
        self.d.pixels = [614400, 7, 9, 8]
        result = self.go()
        self.assertEqual([7, 8, 9, 2880, 2880, 2880, 2880, 614400], result['pixels']['to_widget'])

    def test_faults_fail_the_switching_presses(self):
        for fault, value, pattern in (
                ('sticky_at', 3, r'Weather reads radar at \(595, 40, 429, 516\) after a press '
                                 r'released outside its view button; forecast at \(700, 40, 286, '
                                 r'344\) expected'),
                ('skew', 1, 'its stages add up to'),
                ('no_window', 'calculator', "one focused window titled 'Calculator'"),
                ('touch_at', 2, 'the panel was touched during the switching presses'),
                ('dark_at', 2, 'the switching presses did not run under one state')):
            with self.subTest(fault=fault):
                self.d = d = timed.TimingDesk()
                setattr(d, fault, value)
                with self.assertRaisesRegex(driver.DriverError, pattern):
                    self.go()
                self.assertNotIn('9', d.frames)

    def test_moved_widget_or_program_fails(self):
        d = self.d
        d.break_growth = True
        d.sticky_at = 8
        with self.assertRaisesRegex(run.CheckFailed, r'Weather reads radar at \(700, 40, 286, '
                                    r'344\) after a press'):
            self.go()
        self.d = d = timed.TimingDesk()
        press = d.press_program

        def slide(wid, px, py):
            press(wid, px, py)
            x, y, w, h = d.frames[wid]
            d.frames[wid] = (x, y + 1, w, h)
        d.press_program = slide
        with self.assertRaisesRegex(run.CheckFailed, r'calculator moved from \(500, 190, 420, '
                                    r'320\) under presses on its tab'):
            self.go()

    def test_weather_off_its_frame_fails(self):
        d = self.d
        on_control = d.on_control
        seen = []

        def nudge(value):
            code = on_control(value)
            if value.startswith('up=') and len(seen) < 1 and d.presses == 2:
                seen.append(1)
                x, y, w, h = d.frames['4']
                d.frames['4'] = (x + 1, y, w, h)
            return code
        d.board.on_write[programs.CONTROL] = nudge
        with self.assertRaisesRegex(run.CheckFailed, r'Weather reads forecast at \(701, 40, 286, '
                                    r'344\) after a press'):
            self.go()
        self.assertEqual(2, d.presses)

    def test_covered_button_stops_before_any_press(self):
        self.d.program_frame = (600, 60, 420, 320)
        with self.assertRaisesRegex(run.CheckFailed, 'the view button of Weather at 964,95 is '
                                    'under'):
            self.go()
        self.assertEqual([], self.downs())


class ScrollTests(Case):
    def go(self):
        return self.measure(lambda drv, guard: timing.scroll(drv, guard, base.BUNDLE))

    def test_article_is_scrolled_up_and_back(self):
        d = self.d
        result = self.go()
        named = self.named(result)
        self.assertEqual(['motion.scroll.latency_us', 'motion.scroll.post_delay_us',
                          'motion.scroll.frame_gap_us', 'motion.scroll.positions',
                          'motion.scroll.dropped_moves'], list(named))
        self.assertEqual([34000] * 58, named['motion.scroll.frame_gap_us']['samples'])
        self.assertEqual((READER, 120), (result['frame'], result['scrolled']))
        self.assertEqual([f'fixture=arm:{run.FIXTURE_PACKAGE}', f'fixture=release:{run.PHOTO_TAG}',
                          'trace=arm', f'down={ARTICLE[0]},{ARTICLE[1]}',
                          f'replay={ARTICLE[0]},{ARTICLE[1]},{ARTICLE[0]},{ARTICLE[1] - 120},60,17',
                          f'replay={ARTICLE[0]},{ARTICLE[1] - 120},{ARTICLE[0]},{ARTICLE[1]},60,17',
                          f'up={ARTICLE[0]},{ARTICLE[1]}', 'trace=off', 'trace=off',
                          'fixture=off'], d.control)
        self.assertEqual((['news'], 0, 0), (d.launched, d.scroll_y, d.reloads))
        self.restored()

    def test_open_reader_is_left_alone(self):
        d = self.d
        d.frames['20'], d.titles['20'] = READER, run.NEWS_TITLE
        d.order.append('20')
        with self.assertRaisesRegex(run.CheckFailed, 'TikuNews is open: the measurement opens '
                                    'and closes its own reader'):
            self.go()
        self.assertEqual(([], [], READER), (d.control, d.launched, d.frames['20']))
        self.assertEqual([], [line for line in d.board.executed if line.startswith('write')])

    def test_faults_of_the_reader_fail_the_scroll(self):
        for fault, value, pattern in (
                ('no_scroll', True, 'the article scrolled with the pointer 120 px above its '
                                    'press: not seen in 1 s'),
                ('stuck_scroll', True, 'the article as it opened, line 0 at y 51, after the '
                                       'scroll back: not seen'),
                ('no_photo', True, 'the first article with its photo ready: not seen'),
                ('bad_photo', True, 'the photo was not loaded'),
                ('no_window', 'news', 'one new window titled TikuNews'),
                ('lost_last', True, 'the last move of the trace was never shown'),
                ('touch_at', 0, 'the panel was touched during the scroll')):
            with self.subTest(fault=fault):
                self.d = d = timed.TimingDesk()
                setattr(d, fault, value)
                if fault == 'touch_at':
                    replay = d.replay
                    d.replay = lambda rest: (setattr(d, 'touches', 'touch 9,9\n'), replay(rest))[1]
                with self.assertRaisesRegex(driver.DriverError, pattern):
                    self.go()
                self.assertEqual((None, ['4', '7']), (d.armed, sorted(d.frames)))
                self.assertFalse(d.grab)
                self.assertNotIn(run.FIXTURE_PACKAGE, d.installed)

    def test_state_is_held_across_the_scroll(self):
        d = self.d
        replay = d.replay
        d.replay = lambda rest: (d.settings.__setitem__(run.FONT_SIZE, '12'), replay(rest))[1]
        with self.assertRaisesRegex(run.CheckFailed, 'the scroll did not run under one state'):
            self.go()

    def test_widget_whose_feed_the_reader_replaced_fetches_its_own(self):
        d = self.d
        d.shared = True
        self.go()
        self.assertEqual((1, '20 stories\n'), (d.reloads, d.status))

    def test_photo_is_released_before_the_reader_opens(self):
        d = self.d
        self.go()
        self.assertLess(d.control.index(f'fixture=release:{run.PHOTO_TAG}'),
                        d.control.index('trace=arm'))
        executed = d.board.executed
        self.assertLess(executed.index(f'write /surface/control fixture=release:{run.PHOTO_TAG}'),
                        executed.index('write /surface/launch news'))


class LoadedTests(Case):
    def setUp(self):
        super().setUp()
        patch = mock.patch.object(timing, 'LOAD_PRESSES', 3)
        patch.start()
        self.addCleanup(patch.stop)

    def go(self):
        return self.measure(lambda drv, guard: timing.loaded(drv, guard, base.BUNDLE,
                                                             base.SCREEN, PROFILE))

    def test_drag_runs_while_the_photo_arrives_and_presses_while_a_program_launches(self):
        d = self.d
        d.plan = [(10, 20, 30), (11, 21, 31), (12, 22, 32)]
        result = self.go()
        named = self.named(result)
        self.assertEqual(['motion.loaded.latency_us', 'motion.loaded.post_delay_us',
                          'motion.loaded.frame_gap_us', 'motion.loaded.positions',
                          'motion.loaded.dropped_moves', 'press.loaded.input_us',
                          'press.loaded.queue_us', 'press.loaded.submit_us',
                          'press.loaded.present_us'], list(named))
        self.assertEqual([60, 63, 66], named['press.loaded.input_us']['samples'])
        self.assertEqual([34000] * 58, named['motion.loaded.frame_gap_us']['samples'])
        self.assertEqual((3, READER), (result['launches'], result['reader']))
        self.assertEqual(['news', 'calculator', 'calculator', 'calculator'], d.launched)
        moves = [value for value in d.control if value.startswith(('replay=', 'fixture=release'))]
        self.assertEqual(['fixture=release:tile', 'replay=720,212,780,212,60,17',
                          f'fixture=release:{run.PHOTO_TAG}', 'replay=780,212,720,212,60,17'],
                         moves)
        self.assertEqual([INSIDE] * 3, self.downs()[1:])
        self.assertEqual([OUTSIDE] * 3, self.ups()[1:])
        self.restored()

    def test_press_is_made_before_the_launched_window_is_there(self):
        d = self.d
        d.launch_lag = 0.4
        seen = []
        on_control = d.on_control

        def spy(value):
            if value.startswith('down=') and d.launched[-1] == 'calculator':
                seen.append(('9' in d.frames, '20' in d.frames))
            return on_control(value)
        d.board.on_write[programs.CONTROL] = spy
        open_at = []
        on_launch = d.on_launch
        d.board.on_write[programs.LAUNCH] = lambda value: (
            open_at.append((value, '9' in d.frames)), on_launch(value))[1]
        self.go()
        self.assertEqual([(False, False)] * 3, seen)
        self.assertEqual([('news', False)] + [('calculator', False)] * 3, open_at)

    def test_program_that_does_not_close_fails(self):
        self.d.no_close = True
        with self.assertRaisesRegex(driver.DriverError, 'the window of calculator closed: not '
                                    'seen in 3 s'):
            self.go()
        self.assertEqual(['news', 'calculator'], self.d.launched)

    def test_view_that_changes_with_no_new_frame_fails(self):
        d = self.d
        d.break_growth = True
        d.sticky_at = 1
        with self.assertRaisesRegex(run.CheckFailed, r'Weather reads radar at \(700, 40, 286, '
                                    r'344\) after a press'):
            self.go()

    def test_reader_over_the_drag_is_moved_to_its_right(self):
        d = self.d
        d.forecast = d.frames['4'] = (12, 40, 286, 344)
        seen = []
        replay = d.replay
        d.replay = lambda rest: (seen.append(d.frames['20']), replay(rest))[1]
        with d.guard() as guard:
            result = timing.loaded(d.drv, guard, base.BUNDLE, base.SCREEN, PROFILE)
        self.assertEqual((366, 29, 560, 511), result['reader'])
        self.assertEqual([(366, 29, 560, 511)] * 2, seen)
        self.assertEqual(['4', '7'], sorted(d.frames))

    def test_reader_clear_of_the_drag_stays(self):
        d = self.d
        d.reader_frame = (97, 29, 603 - 97, 511)
        self.assertEqual(d.reader_frame, self.go()['reader'])
        self.d = d = timed.TimingDesk()
        d.forecast = d.frames['4'] = (12, 40, 286, 344)
        d.reader_frame = (365, 29, 560, 511)
        with d.guard() as guard:
            self.assertEqual((366, 29, 560, 511), timing.loaded(
                d.drv, guard, base.BUNDLE, base.SCREEN, PROFILE)['reader'])

    def test_no_room_beside_the_drag_is_refused(self):
        d = self.d
        d.reader_frame = (97, 29, 830, 511)
        with self.assertRaisesRegex(run.CheckFailed, r'TikuNews at \(97, 29, 830, 511\) lies over '
                                    r'the drag of Weather at \(700, 40, 286, 344\), and the '
                                    'screen has no room'):
            self.go()
        self.assertEqual([], self.control('trace'))
        self.assertEqual(['4', '7'], sorted(d.frames))

    def test_room_is_what_stays_on_the_screen(self):
        d = self.d
        d.forecast = d.frames['4'] = (570, 40, 286, 344)
        d.reader_frame = (97, 29, 560, 511)
        with d.guard() as guard:
            self.assertEqual(924, timing.loaded(d.drv, guard, base.BUNDLE, base.SCREEN,
                                                PROFILE)['reader'][0])
        self.d = d = timed.TimingDesk()
        d.forecast = d.frames['4'] = (571, 40, 286, 344)
        with self.assertRaisesRegex(run.CheckFailed, 'the screen has no room'):
            with d.guard() as guard:
                timing.loaded(d.drv, guard, base.BUNDLE, base.SCREEN, PROFILE)

    def test_faults_fail_the_measurement_under_load(self):
        for fault, value, pattern in (
                ('no_photo', True, 'the photo of the article after photo was released: not '
                                   'seen in 15 s'),
                ('bad_photo', True, 'the photo was not loaded'),
                ('no_follow', True, r'Weather near \(760, 40\)'),
                ('shift', 1, 'Weather back at'),
                ('no_window', 'calculator', "one window titled 'Calculator' for calculator"),
                ('wrong_title', 'calculator', "one window titled 'Calculator' for calculator"),
                ('no_window', 'news', 'one new window titled TikuNews'),
                ('pinned_reader', True, 'TikuNews moved to'),
                ('skew', 1, 'its stages add up to'),
                ('sticky_at', 2, r'Weather reads radar at \(595, 40, 429, 516\) after a press'),
                ('touch_at', 2, 'the panel was touched during the drag and the presses under '
                                'load'),
                ('dark_at', 2, 'the drag and the presses under load did not run under one state')):
            with self.subTest(fault=fault, value=value):
                self.d = d = timed.TimingDesk()
                setattr(d, fault, value)
                if fault == 'pinned_reader':
                    d.forecast = d.frames['4'] = (12, 40, 286, 344)
                with self.assertRaisesRegex(driver.DriverError, pattern):
                    with d.guard() as guard:
                        timing.loaded(d.drv, guard, base.BUNDLE, base.SCREEN, PROFILE)
                self.assertEqual((None, ['4', '7']), (d.armed, sorted(d.frames)))
                self.assertFalse(d.grab or d.drag or d.armed_trace)

    def test_open_reader_is_left_alone(self):
        d = self.d
        d.frames['20'], d.titles['20'] = READER, run.NEWS_TITLE
        d.order.append('20')
        with self.assertRaisesRegex(run.CheckFailed, 'TikuNews is open'):
            self.go()
        self.assertEqual([], [line for line in d.board.executed if line.startswith('write')])

    def test_photo_is_held_until_the_drag_has_started(self):
        d = self.d
        seen = []
        replay = d.replay
        d.replay = lambda rest: (seen.append(run.PHOTO_TAG in d.released), replay(rest))[1]
        self.go()
        self.assertEqual([False, True], seen)

    def test_widget_whose_feed_the_reader_replaced_fetches_its_own(self):
        d = self.d
        d.shared = True
        self.go()
        self.assertEqual(1, d.reloads)


class ConstantTests(unittest.TestCase):
    def test_counts_and_points_of_the_measurements(self):
        self.assertEqual((10, 8, 8, 4, 2), (timing.SOAK_DRAGS, timing.LOAD_PRESSES,
                                             timing.SWITCH_PAIRS, timing.KEY_PRESSES,
                                             timing.KEY_WARMUP))
        self.assertEqual(('calculator', (30, 12), 8, 100), (
            timing.PROGRAM, timing.TAB_POINT, timing.FOLLOW_SLOP, timing.ASIDE_VISIBLE))
        self.assertEqual(((150, 500), (400, 650), (650, 800), (880, 920)), timing.KEY_POINTS)
        self.assertGreaterEqual(timing.WINDOW_SETTLE, 1.0)
        self.assertLessEqual(timing.SOAK_DRAGS * 2 * timing.REPLAY_STEPS // timing.SOAK_DRAGS, 120)


class DragSoakTests(Case):
    def setUp(self):
        super().setUp()
        patch = mock.patch.object(timing, 'SOAK_DRAGS', 3)
        patch.start()
        self.addCleanup(patch.stop)

    def go(self):
        return self.measure(lambda drv, guard: timing.drag_soak(drv, guard, base.SCREEN))

    def test_every_drag_gives_its_samples(self):
        d = self.d
        result = self.go()
        named = self.named(result)
        self.assertEqual(['motion.soak.latency_us', 'motion.soak.post_delay_us',
                          'motion.soak.frame_gap_us', 'motion.soak.positions',
                          'motion.soak.dropped_moves'], list(named))
        self.assertEqual((180, 360, 174), tuple(len(named[f'motion.soak.{name}']['samples'])
                                                for name in ('latency_us', 'post_delay_us',
                                                             'frame_gap_us')))
        self.assertEqual([31] * 3, named['motion.soak.positions']['samples'])
        self.assertEqual([60] * 3, named['motion.soak.dropped_moves']['samples'])
        self.assertEqual((3, 180), (result['drags'], result['frames']))
        self.assertEqual(6, len(self.control('replay')))
        self.assertEqual(['trace=arm'] * 3, [v for v in d.control if v == 'trace=arm'])
        self.restored()

    def test_fault_in_a_later_drag_fails_the_soak(self):
        d = self.d
        replay = d.replay
        count = []

        def later(rest):
            count.append(rest)
            if len(count) == 5:
                d.no_follow = True
            return replay(rest)
        d.replay = later
        with self.assertRaisesRegex(run.CheckFailed, 'Weather near'):
            self.go()
        self.assertEqual(5, len(count))
        self.assertFalse(d.armed_trace)

    def test_widget_off_its_place_after_a_drag_fails(self):
        d = self.d
        replay = d.replay
        count = []

        def later(rest):
            count.append(rest)
            d.shift = 1 if len(count) == 4 else None
            return replay(rest)
        d.replay = later
        with self.assertRaisesRegex(run.CheckFailed, r'Weather back at \(700, 40, 286, 344\) '
                                    'after drag 2'):
            self.go()

    def test_touch_or_a_changed_state_voids_the_soak(self):
        d = self.d
        replay = d.replay
        d.replay = lambda rest: (setattr(d, 'touches', 'touch 9,9\n'), replay(rest))[1]
        with self.assertRaisesRegex(run.CheckFailed, 'the panel was touched during the drags'):
            self.go()
        self.d = d = timed.TimingDesk()
        replay = d.replay
        d.replay = lambda rest: (d.settings.__setitem__(run.FONT_SIZE, '12'), replay(rest))[1]
        with self.assertRaisesRegex(run.CheckFailed, 'the drags did not run under one state'):
            self.go()

    def test_stall_in_one_drag_breaks_the_ceiling_in_a_run(self):
        d = self.d
        d.frame_us = 9000
        replay = d.replay
        count = []

        def stall(rest):
            count.append(rest)
            d.show_every = 8 if len(count) == 3 else 2
            return replay(rest)
        d.replay = stall
        results, _clean, _metrics = timing.run_timed(d.drv, d, ['drag-soak'], base.CANDIDATE,
                                                     None, timed.BUDGETS)
        self.assertEqual('failed', results[1]['status'])
        self.assertEqual(['motion.soak.frame_gap_us: over_ceiling_count=6 of 152 samples, '
                          'max=136000 us, ceiling=100000'], results[1]['detail']['breaches'])


if __name__ == '__main__':
    unittest.main()
