#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# test_bench_timing.py - Tests of the timed measurements of a desktop
#
# Runs bench/timing.py against a scripted desktop with a press record by
# stage, a replay with its trace, launches, a News reader and stack scans,
# and with the faults each measurement refuses.
#
# SPDX-License-Identifier: Apache-2.0

"""Tests of bench/timing.py against a scripted desktop."""
import importlib
import importlib.util
import json
from pathlib import Path
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('surface_bench_weather_tests_timing_base',
                                              ROOT / 'tests/test_bench_weather.py')
weather = importlib.util.module_from_spec(spec)
spec.loader.exec_module(weather)
base = weather.base
run, driver = base.run, base.driver
timing = importlib.import_module(run.__package__ + '.timing')
programs = timing.programs

HOME = weather.HOME
GROWN = (595, 40, 429, 516)
# The press and release points on the view button at HOME and in Radar.
INSIDE, OUTSIDE = (964, 95), (970, 95)
PRESS = (720, 212)
BUDGETS = timing.load_policy()


class TimingDesk(weather.WeatherDesk):
    """The scripted desktop with a press record by stage, a trace, launches
    and stack scans.

    A press on the view button takes the next ``(queue, submit, present)``
    of ``plan``, or ``stages``.  Each read of the window list or the Radar
    record takes ``read_cost`` seconds, a tap ``tap_cost`` and a launch
    ``launch_cost``.  The uptime follows the clock.  ``trace=arm`` starts a
    record of at most ``capacity`` moves; a replay records its moves at
    once and reads in progress until its last move is due.  Each
    ``show_every``-th move and the last one are shown ``frame_us`` after
    their posting, which is ``post_us`` late; the others are dropped.  A
    launched program's window opens ``launch_lag`` seconds later.  A round
    of stack scans takes ``scan_period`` seconds.

    A press on a program window gives the press record a new frame: on the
    top TAB rows ``tab_stages`` and a hold of the window, which a replay
    moves; below them, in Calculator, the next of ``key_plan`` or
    ``key_stages`` with the window's pixels.  ``news`` opens the reader at
    ``reader_frame`` on its first article, the photo loading until the
    photo's tag is released; a press below its tab holds the article, and
    a replay scrolls it by the pointer's rise, not below 0.  The
    attributes named after a fault switch one behaviour to a faulty one.
    """

    OPENS = {'calculator': ('9', 'Calculator'), 'task-manager': ('10', 'Task Manager'),
             'news': ('20', run.NEWS_TITLE)}
    TAB = 24

    def __init__(self):
        super().__init__()
        self.settings[run.THEME] = 'light'
        self.stages = (1000, 3000, 2000)
        self.plan = []
        self.presses = 0
        self.read_cost, self.tap_cost, self.launch_cost = 0.01, 0.0, 0.0
        self.boot = 120
        self.touches = 'none\n'
        self.armed_trace, self.armed_at, self.records = False, 0.0, []
        self.overflow = self.dropped = self.waiting = 0
        self.capacity = 120
        self.replay_end = 0.0
        self.show_every, self.post_us, self.frame_us = 2, 3000, 9000
        self.opening = []
        self.launch_lag = 0.0
        self.stack_use, self.job_use = '2000000/2883584', '39144/1572864'
        self.scan_period = 1.0
        self.leak_plan = []
        self.key_stages, self.key_plan, self.tab_stages = (700, 60000, 9000), [], (900, 17000, 2000)
        self.program_frame, self.reader_frame = (500, 190, 420, 320), (97, 29, 560, 511)
        self.grab = None
        self.scroll_y = 0
        self.status = '20 stories\n'
        self.reloads = 0
        self.launched = []
        for name in ('skew', 'old_image', 'touch_at', 'reset_at', 'sticky_at', 'dark_at',
                     'miscount', 'only_last', 'lost_last', 'endless', 'stay_armed', 'shift',
                     'wrong_title', 'no_window', 'no_close', 'early', 'job_left', 'twin',
                     'no_follow', 'no_scroll', 'stuck_scroll', 'no_photo', 'deaf_key', 'wander',
                     'unfocused', 'pinned_reader', 'shared', 'bad_photo'):
            setattr(self, name, None)
        nodes, on_write = self.board.nodes, self.board.on_write
        nodes[run.THEME] = lambda: self.setting(run.THEME)
        on_write[run.THEME] = lambda value: self.set(run.THEME, value)
        nodes['/sys/uptime'] = lambda: f'{self.boot + int(self.clock())}\n'
        nodes[programs.TOUCHLOG] = lambda: self.touches
        nodes[run.INPUT_TIMING] = self.press_record
        nodes[timing.TRACE] = self.trace
        on_write['/surface/windows/10/close'] = lambda value: self.close('10')
        on_write['/surface/windows/10/frame'] = lambda value: None
        on_write['/surface/windows/10/focused'] = lambda value: self.raise_('10')
        on_write['/surface/windows/9/close'] = lambda value: self.close('9')
        nodes[run.NEWS_STATE] = self.news_state
        nodes[run.NEWS_STATUS] = lambda: self.status
        on_write[run.NEWS_RELOAD] = self.on_reload
        on_write['/surface/windows/20/close'] = lambda value: self.close('20')
        on_write['/surface/windows/20/focused'] = lambda value: self.raise_('20')
        on_write['/surface/windows/20/frame'] = self.place_reader

    # Records
    def press_record(self):
        queue, submit, present = self.stages
        line = (f'input_frame={self.input_frame} input_us={queue + submit + present + (self.skew or 0)}'
                f' present_us={present} pixels={self.shown}')
        return line + ('\n' if self.old_image else f' queue_us={queue} submit_us={submit}\n')

    def memory(self):
        scans = int(self.clock() / self.scan_period) if self.scan_period else 0
        return ('psram=1 tier=2 spare=3 span=4 heap=5 frames=6 '
                f'stack={self.stack_use} jobs={self.job_use} store=7 '
                f'heap_live={self.heap + 589824 * self.images + self.held()} '
                f'scan_gen={9 + scans}\n')

    def windows(self):
        self.clock.sleep(self.read_cost)
        for due in [entry for entry in self.opening if entry[0] <= self.clock()]:
            self.opening.remove(due)
            _at, wid, title = due
            self.frames[wid] = self.reader_frame if wid == '20' else self.program_frame
            self.titles[wid] = title
            if wid in self.order:
                self.order.remove(wid)
            self.order.append(wid)
            self.focus = None if self.unfocused else wid
            if wid == '20':
                self.scroll_y = 0
                if self.shared:
                    self.status = '3 stories\n'
        return super().windows()

    # The News reader
    def news_state(self):
        if '20' not in self.frames:
            return ('schema=1 article=-1 scroll_y=0 anchor_line=-1 anchor_y=0 photo_state=idle '
                    'photo_h=0\n')
        photo = 'loading'
        if run.PHOTO_TAG in self.released and not self.no_photo:
            photo = 'error' if self.bad_photo else 'ready'
        return (f'schema=1 article=0 scroll_y={self.scroll_y} anchor_line={self.scroll_y // 100} '
                f'anchor_y={51 - self.scroll_y % 100} photo_state={photo} '
                f'photo_h={225 if photo == "ready" else 0}\n')

    def on_reload(self, value):
        self.reloads += 1
        self.status = '20 stories\n'

    def place_reader(self, value):
        if not self.pinned_reader:
            self.frames['20'] = tuple(int(part) for part in value.split(','))

    def top_at(self, px, py):
        """The topmost shown window that holds the point, or None."""
        for wid in reversed(self.stack()):
            x, y, w, h = self.frames[wid]
            if wid not in self.hidden and x <= px < x + w and y <= py < y + h:
                return wid
        return None

    def press_program(self, wid, px, py):
        """A press on the program window ``wid``."""
        x, y, w, h = self.frames[wid]
        self.raise_(wid)
        if py < y + self.TAB:
            self.grab = ('window', wid)
            self.stages, self.shown = self.tab_stages, 34048
        elif wid == '20':
            self.grab = ('article',)
            self.stages, self.shown = self.tab_stages, w * h
        else:
            self.grab = ('key',)
            self.stages = self.key_plan.pop(0) if self.key_plan else self.key_stages
            self.shown = w * h
            if self.wander:
                self.frames[wid] = (x + 1, y, w, h)
            if self.deaf_key:
                return
        self.input_frame += 2

    def radar(self):
        self.clock.sleep(self.read_cost)
        return super().radar()

    def close(self, wid):
        if not (self.no_close and wid in ('9', '10')):
            super().close(wid)

    def toggle(self):
        was = self.view
        super().toggle()
        if was == 'radar' and self.leak_plan:
            self.heap += self.leak_plan.pop(0)
        if was == 'radar' and self.job_left:
            self.jobs = 1

    def on_launch(self, value):
        self.clock.sleep(self.launch_cost)
        if value not in self.OPENS:
            return 'EINVAL'
        wid, title = self.OPENS[value]
        self.launched.append(value)
        if self.no_window != value:
            self.opening.append((self.clock() + self.launch_lag, wid,
                                 'Other' if self.wrong_title == value else title))
        if self.twin == value:
            self.opening.append((self.clock(), '10', title))
        return None

    # The trace
    def replaying(self):
        return self.clock() < self.replay_end

    def trace(self):
        head = (f'schema=1 armed={int(self.armed_trace)} replay={int(self.replaying())} '
                f'count={len(self.records) + (self.miscount or 0)} overflow={self.overflow} '
                f'dropped_moves={self.dropped} waiting={self.waiting}\n')
        return head + ''.join('T ' + ' '.join(str(cell) for cell in record) + '\n'
                              for record in self.records)

    def replay(self, rest):
        x0, y0, x1, y1, steps, period = (int(part) for part in rest.split(','))
        if self.replaying():
            return 'EBUSY'
        start = self.clock()
        self.replay_end = float('inf') if self.endless else start + steps * period / 1000
        for step in range(1, steps + 1):
            if not self.armed_trace:
                break
            if len(self.records) >= self.capacity:
                self.overflow += 1
                continue
            due = round((start - self.armed_at) * 1000000) + step * period * 1000
            shown = step == steps if self.only_last else (step % self.show_every == 0
                                                          or step == steps)
            if self.lost_last and step == steps:
                shown = False
            self.dropped += not shown
            posted = due - 1 if self.early else due + self.post_us
            self.records.append((step, x0 + (x1 - x0) * step // steps,
                                 y0 + (y1 - y0) * step // steps, due, posted,
                                 posted + self.frame_us if shown else 0,
                                 98384 if shown else 0))
        held = '4' if self.drag else self.grab[1] if self.grab and self.grab[0] == 'window' else None
        if held and not self.no_follow:
            x, y, w, h = self.frames[held]
            self.frames[held] = (x + x1 - x0 + (self.shift or 0), y + y1 - y0, w, h)
        if self.grab == ('article',) and not self.no_scroll and not (self.stuck_scroll and y1 > y0):
            self.scroll_y = max(0, self.scroll_y + y0 - y1)
        return None

    def on_control(self, value):
        verb, _, rest = value.partition('=')
        if verb == 'trace':
            self.control.append(value)
            if rest == 'arm' and not self.replaying():
                self.armed_trace, self.armed_at, self.records = True, self.clock(), []
                self.overflow = self.dropped = 0
            elif rest == 'off':
                self.armed_trace = bool(self.stay_armed)
            else:
                return 'EBUSY' if rest == 'arm' else 'EINVAL'
            return None
        if verb == 'replay':
            self.control.append(value)
            return self.replay(rest)
        if verb == 'tap':
            self.clock.sleep(self.tap_cost)
        if verb == 'down':
            top = self.top_at(*(int(v) for v in rest.split(',')))
            if top is not None and top not in self.widgets and top != '7':
                self.control.append(value)
                self.press_program(top, *(int(v) for v in rest.split(',')))
                return None
        if verb == 'up' and self.grab:
            self.control.append(value)
            self.grab = None
            return None
        if verb == 'down' and self.on_button(*(int(v) for v in rest.split(','))):
            self.presses += 1
            self.stages = self.plan.pop(0) if self.plan else (1000, 3000, 2000)
            self.sticky = self.presses == self.sticky_at
            if self.presses == self.touch_at:
                self.touches = 'touch 300,200\n'
            if self.presses == self.reset_at:
                self.boot = 5 - int(self.clock())
            if self.presses == self.dark_at:
                self.settings[run.THEME] = 'dark'
        return super().on_control(value)

    def guard(self, settings=timing.SETTINGS):
        return super().guard(settings)


class Case(unittest.TestCase):
    def setUp(self):
        self.d = TimingDesk()

    def measure(self, call):
        with self.d.guard() as guard:
            self.guard = guard
            return call(self.d.drv, guard)

    def restored(self):
        d = self.d
        self.assertTrue(self.guard.cleanup_ok, self.guard.problems)
        self.assertEqual(('forecast', None, 0, 0), (d.view, d.armed, d.images, d.jobs))
        self.assertEqual(HOME, d.frames['4'])
        self.assertEqual(('light', '16', '1', '1', '1'), tuple(d.settings[path] for path in (
            run.THEME, run.FONT_SIZE, run.HOURLY_OPEN, run.AUTO_SNAP, run.SNAP_ON_RELEASE)))
        self.assertEqual('Home Town, 1.5, 2.5', d.settings[run.WEATHER_LOCATION])
        self.assertNotIn(run.FIXTURE_PACKAGE, d.installed)
        self.assertFalse(d.pressed or d.drag or d.armed_trace or d.grab)
        self.assertEqual(['4', '7'], sorted(d.frames))

    def fails(self, call, text, kind=run.CheckFailed):
        with self.assertRaisesRegex(kind, text) as raised:
            self.measure(call)
        self.assertEqual([], getattr(raised.exception, '__notes__', []))
        self.restored()
        return raised.exception

    def control(self, verb):
        return [value for value in self.d.control if value.startswith(verb + '=')]

    @staticmethod
    def named(result):
        return {record['name']: record for record in result['metrics']}


class MetricTests(unittest.TestCase):
    def test_aggregates_are_the_ones_tikubench_computes(self):
        record = timing.metric('press.view_button.input_us', range(100, 0, -1))
        self.assertEqual((100, 1, 50, 50, 95, 99, 100), tuple(
            record[key] for key in ('n', 'min', 'mean', 'p50', 'p95', 'p99', 'max')))
        self.assertEqual(list(range(100, 0, -1)), record['samples'])
        self.assertEqual(('us', 'lower', 'board', 1000000, 1, 0), tuple(
            record[key] for key in ('unit', 'direction', 'clock', 'hz', 'resolution', 'warmup')))
        self.assertNotIn('warmup_samples', record)
        self.assertEqual((2, 5), tuple(timing.metric('m.x', [1, 2, 9, 9])[key]
                                        for key in ('p50', 'mean')))
        self.assertEqual((2, 2, 2, 2), tuple(timing.metric('m.x', [5, 1, 2])[key]
                                             for key in ('p50', 'p95', 'p99', 'mean')))

    def test_one_long_press_among_32_leaves_the_percentiles(self):
        record = timing.metric('press.view_button.input_us', [5000] * 31 + [821974])
        self.assertEqual((5000, 5000, 5000, 821974), tuple(
            record[key] for key in ('p50', 'p95', 'p99', 'max')))
        self.assertEqual(['press.view_button.input_us: over_ceiling_count=1 of 32 samples, '
                          'max=821974 us, ceiling=250000'],
                         timing.breaches(record, {record['name']: {'ceiling': 250000}}))

    def test_warmup_samples_stay_out_of_the_aggregates(self):
        record = timing.metric('m.x', [4, 6], warmup=[900, 800])
        self.assertEqual((2, 2, 4, 5, 6, [900, 800]), tuple(
            record[key] for key in ('n', 'warmup', 'min', 'mean', 'max', 'warmup_samples')))

    def test_other_units_count_one_a_second_and_a_step_is_at_least_one(self):
        record = timing.metric('m.x', [7], unit='bytes', direction='higher', clock='host',
                               resolution=0)
        self.assertEqual(('bytes', 'higher', 'host', 1, 1), tuple(
            record[key] for key in ('unit', 'direction', 'clock', 'hz', 'resolution')))
        self.assertEqual(25000, timing.metric('m.x', [7], resolution=25000.9)['resolution'])

    def test_empty_and_negative_samples_are_refused(self):
        with self.assertRaisesRegex(run.CheckFailed, '^m.x: no samples$'):
            timing.metric('m.x', [], warmup=[1])
        with self.assertRaisesRegex(run.CheckFailed, '^m.x: a sample is negative: -3$'):
            timing.metric('m.x', [4, -3])
        with self.assertRaisesRegex(run.CheckFailed, 'a sample is negative: -1$'):
            timing.metric('m.x', [4], warmup=[-1])

    def test_ceiling_counts_every_sample_over_it_and_the_warmup(self):
        budgets = {'m.x': {'ceiling': 100}}
        self.assertEqual([], timing.breaches(timing.metric('m.x', [100, 99], warmup=[100]), budgets))
        self.assertEqual(['m.x: over_ceiling_count=2 of 4 samples, max=300 us, ceiling=100'],
                         timing.breaches(timing.metric('m.x', [100, 101, 300], warmup=[5]), budgets))
        self.assertEqual(['m.x: over_ceiling_count=1 of 3 samples, max=101 us, ceiling=100'],
                         timing.breaches(timing.metric('m.x', [1, 2], warmup=[101]), budgets))
        self.assertEqual([], timing.breaches(timing.metric('m.y', [101]), budgets))
        self.assertEqual([], timing.breaches(timing.metric('m.x', [0]), {'m.x': {'ceiling': 0}}))
        self.assertEqual(['m.x: over_ceiling_count=1 of 1 samples, max=1 us, ceiling=0'],
                         timing.breaches(timing.metric('m.x', [1]), {'m.x': {'ceiling': 0}}))
        self.assertEqual(['m.x: 1 of 1 samples under the floor, min=0 us, floor=1'],
                         timing.breaches(timing.metric('m.x', [0]), {'m.x': {'floor': 1}}))

    def test_floor_counts_every_sample_under_it(self):
        budgets = {'m.x': {'floor': 100, 'ceiling': 500}}
        self.assertEqual([], timing.breaches(timing.metric('m.x', [100, 500], unit='bytes'), budgets))
        self.assertEqual(['m.x: over_ceiling_count=1 of 3 samples, max=501 bytes, ceiling=500',
                          'm.x: 2 of 3 samples under the floor, min=7 bytes, floor=100'],
                         timing.breaches(timing.metric('m.x', [99, 501, 7], unit='bytes'), budgets))


class PolicyTests(unittest.TestCase):
    def write(self, text):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        path = Path(folder.name) / 'policy.json'
        path.write_text(text)
        return path

    def test_policy_holds_the_ceilings_and_the_reserves_with_their_reasons(self):
        motion = {f'motion.{kind}.{field}': limit
                  for kind in ('drag', 'window', 'scroll', 'soak', 'loaded')
                  for field, limit in (('latency_us', 250000), ('frame_gap_us', 100000))}
        motion['motion.loaded.frame_gap_us'] = 250000
        self.assertEqual(
            {'press.view_button.input_us': 100000, 'press.soak.input_us': 100000,
             'press.first_view.radar.input_us': 250000,
             'press.first_view.forecast.input_us': 250000,
             'press.program_key.input_us': 100000, 'press.switch.input_us': 100000,
             'press.loaded.input_us': 250000,
             'memory.radar.retained_bytes': 65536, 'memory.radar.retained_last_bytes': 65536,
             **motion},
            {name: budget['ceiling'] for name, budget in BUDGETS.items() if 'ceiling' in budget})
        self.assertEqual(
            {name: 100000 if name.endswith('latency_us') else 50000 for name in motion},
            {name: budget['p50_ceiling'] for name, budget in BUDGETS.items()
             if 'p50_ceiling' in budget})
        self.assertEqual({'stack.desktop.headroom_bytes': 65536, 'stack.jobs.headroom_bytes': 65536},
                         {name: budget['floor'] for name, budget in BUDGETS.items()
                          if 'floor' in budget})
        for name, budget in BUDGETS.items():
            if 'ceiling' in budget or 'floor' in budget:
                self.assertTrue(budget.get('reason'), name)
        policy = json.loads(timing.POLICY.read_text())
        self.assertEqual((timing.SUITE, ['p4x_function_ev'], {}), (
            policy['suite'], policy['required_profiles'], policy['profiles']))
        self.assertTrue(BUDGETS['press.view_button.input_us']['p95'])

    def test_file_of_another_suite_or_shape_is_refused(self):
        good = {'suite': timing.SUITE, 'budgets': {'metrics': {'m.x': {'ceiling': 1}}}}
        self.assertEqual({'m.x': {'ceiling': 1}}, timing.load_policy(self.write(json.dumps(good))))
        for text, pattern in (
                (json.dumps({**good, 'suite': 'kernel'}), 'not the policy of tikusurface-bench'),
                (json.dumps({'budgets': good['budgets']}), 'not the policy of tikusurface-bench'),
                (json.dumps({**good, 'budgets': {'metrics': []}}), 'not the policy'),
                (json.dumps({'suite': timing.SUITE}), 'KeyError'),
                (json.dumps([1]), 'TypeError'),
                ('{', 'JSONDecodeError')):
            with self.subTest(text=text), self.assertRaisesRegex(run.CheckFailed, pattern):
                timing.load_policy(self.write(text))
        with self.assertRaisesRegex(run.CheckFailed, 'FileNotFoundError'):
            timing.load_policy(Path(tempfile.gettempdir()) / 'no-such-policy.json')


class SentinelTests(unittest.TestCase):
    def setUp(self):
        self.d = TimingDesk()

    def test_quiet_board_passes_however_long_the_sequence(self):
        sentinel = timing.Sentinel(self.d.drv)
        self.d.clock.sleep(900)
        sentinel.check('the wait')

    def test_reset_is_told_by_the_time_the_host_counted(self):
        # The uptime reads more than at the start, and less than the host
        # counted since.
        d = self.d
        sentinel = timing.Sentinel(d.drv)
        d.clock.sleep(200)
        d.boot -= 150
        with self.assertRaisesRegex(run.CheckFailed, r'the board reset during the wait: '
                                    r'/sys/uptime read 120 s and reads 170 s 200 s later'):
            sentinel.check('the wait')

    def test_touch_log_is_compared_whole(self):
        d = self.d
        d.touches = 'touch 1,1\n'
        sentinel = timing.Sentinel(d.drv)
        sentinel.check('the wait')
        d.touches = 'touch 1,1\ntouch 2,2\n'
        with self.assertRaisesRegex(run.CheckFailed, 'the panel was touched during the wait'):
            sentinel.check('the wait')

    def test_theme_text_size_and_acceleration_are_held(self):
        state = timing.conditions(self.d.drv)
        timing._held(state, {**state, 'net': 'offline', 'sync': 'error', 'jobs': 3}, 'the wait')
        for name, value in (('theme', 'dark'), ('font', '12'), ('accel', 0)):
            with self.subTest(name=name), self.assertRaisesRegex(
                    run.CheckFailed, f'^the wait did not run under one state: {name} read '
                    f'{state[name]} before and {value} after$'):
                timing._held(state, {**state, name: value}, 'the wait')
        with self.assertRaisesRegex(run.CheckFailed, 'theme read light before and dark after; '
                                    'font read 16 before and 10 after$'):
            timing._held(state, {**state, 'theme': 'dark', 'font': '10'}, 'the wait')


class WatchTests(unittest.TestCase):
    """_watch() against a clock that each read of a state advances."""

    def setUp(self):
        self.now = 0.0
        self.reads = []
        self.drv = mock.Mock(clock=lambda: self.now)

    def state(self, name, costs, shows_at):
        """A state whose i-th read takes ``costs[i]`` seconds, the last of
        them from then on, and shows from read ``shows_at``."""
        def read():
            self.reads.append(name)
            count = self.reads.count(name)
            self.now += costs[min(count, len(costs)) - 1]
            return count >= shows_at
        return read

    def test_time_runs_to_the_read_that_first_shows_each_state(self):
        seen, step = timing._watch(self.drv, 0.0, {
            'a': self.state('a', [0.5, 0.1], 3), 'b': self.state('b', [0.2], 1)}, 9.0, 'x')
        self.assertEqual({'b': 700000, 'a': 900000}, seen)
        # The longest pass was the first, of 0.7 s; the last took 0.1 s.
        self.assertEqual(700000, step)
        self.assertEqual(['a', 'b', 'a', 'a'], self.reads)

    def test_start_may_lie_before_the_first_read(self):
        self.now = 4.0
        seen, step = timing._watch(self.drv, 3.0, {'a': self.state('a', [0.5], 1)}, 9.0, 'x')
        self.assertEqual(({'a': 1500000}, 1500000), (seen, step))

    def test_states_not_seen_at_the_deadline_are_named(self):
        with self.assertRaisesRegex(run.CheckFailed, '^x: b, c not seen in 2 s$'):
            timing._watch(self.drv, 0.0, {'c': self.state('c', [0.3], 99),
                                          'a': self.state('a', [0.3], 2),
                                          'b': self.state('b', [0.3], 99)}, 2.0, 'x')
        self.assertEqual(3, self.reads.count('c'))
        self.reads.clear()
        self.now = 0.0
        with self.assertRaisesRegex(run.CheckFailed, '^x: a not seen in 2 s$'):
            timing._watch(self.drv, 0.0, {'a': self.state('a', [1.0], 99)}, 2.0, 'x')
        self.assertEqual(2, len(self.reads))

    def test_pass_that_shows_the_last_state_is_not_late(self):
        seen, _step = timing._watch(self.drv, 0.0, {'a': self.state('a', [3.0], 1)}, 2.0, 'x')
        self.assertEqual({'a': 3000000}, seen)
        self.now = 0.0
        self.reads.clear()
        seen, _step = timing._watch(self.drv, 0.0, {'a': self.state('a', [1.0], 2)}, 2.0, 'x')
        self.assertEqual({'a': 2000000}, seen)


class PressTests(Case):
    def go(self):
        return self.measure(lambda drv, guard: timing.press_timing(drv, guard, base.BUNDLE,
                                                                   base.SCREEN))

    def test_presses_are_grouped_and_split_by_stage(self):
        d = self.d
        d.pixels = [614400, 9000]
        d.plan = ([(1, 2, 3), (40, 50, 60)] + [(7, 7, 7 + i) for i in range(5)]
                  + [(100 + i, 200, 300) for i in range(32)] + [(500, 100, 100)] * 7
                  + [(500, 100, 900)])
        result = self.go()
        named = self.named(result)
        self.assertEqual(['press.view_button.input_us', 'press.view_button.queue_us',
                          'press.view_button.submit_us', 'press.view_button.present_us',
                          'press.first_view.radar.input_us', 'press.first_view.forecast.input_us',
                          'press.traced.input_us'], list(named))
        steady = named['press.view_button.input_us']
        self.assertEqual([600 + i for i in range(32)], steady['samples'])
        self.assertEqual([21 + i for i in range(5)], steady['warmup_samples'])
        self.assertEqual((32, 5, 'board', 'us'), tuple(
            steady[key] for key in ('n', 'warmup', 'clock', 'unit')))
        self.assertEqual([100 + i for i in range(32)], named['press.view_button.queue_us']['samples'])
        self.assertEqual([7] * 5, named['press.view_button.queue_us']['warmup_samples'])
        self.assertEqual([200] * 32, named['press.view_button.submit_us']['samples'])
        self.assertEqual([300] * 32, named['press.view_button.present_us']['samples'])
        self.assertEqual([7 + i for i in range(5)],
                         named['press.view_button.present_us']['warmup_samples'])
        self.assertEqual([6], named['press.first_view.radar.input_us']['samples'])
        self.assertEqual([150], named['press.first_view.forecast.input_us']['samples'])
        self.assertEqual([700] * 7 + [1500], named['press.traced.input_us']['samples'])
        self.assertEqual(700 - 615, result['trace_cost_us'])
        self.assertEqual({'steady_min': 2880, 'steady_max': 2880, 'first_radar': 614400,
                          'first_forecast': 9000}, result['pixels'])
        self.restored()

    def test_presses_are_sent_on_the_button_and_released_beside_it(self):
        self.go()
        d = self.d
        radar = (run._button(GROWN, run.BUTTON_LAST + 2), run._button(GROWN, run.BUTTON_LAST - 4))
        self.assertEqual([f'down={radar[0][0]},{radar[0][1]}']
                         + [f'down={INSIDE[0]},{INSIDE[1]}'] * 46, self.control('down'))
        self.assertEqual([f'up={radar[1][0]},{radar[1][1]}']
                         + [f'up={OUTSIDE[0]},{OUTSIDE[1]}'] * 46, self.control('up'))
        control = d.control
        self.assertLess(control.index('fixture=release:tile'), control.index('tap=957,95'))
        self.assertEqual(['trace=arm', 'trace=off', 'trace=off'], self.control('trace'))
        arm = control.index('trace=arm')
        self.assertEqual(39, sum(value.startswith('down=') for value in control[:arm]))
        self.assertEqual(8, sum(value.startswith('down=') for value in
                                control[arm:control.index('trace=off')]))

    def test_each_press_rests_a_quarter_second_after_its_release(self):
        d = self.d
        rests = []
        sleep = d.drv.sleep

        def spy(seconds):
            if seconds == 0.25:
                rests.append(d.control[-1].partition('=')[0])
            sleep(seconds)
        d.drv.sleep = spy
        self.go()
        self.assertEqual(['up'] * 47, rests)

    def test_closed_weather_is_opened_and_closed_again(self):
        d = self.d
        d.close('4')
        self.assertEqual(7, len(self.go()['metrics']))
        self.assertTrue(self.guard.cleanup_ok, self.guard.problems)
        self.assertEqual(('0', ['7']), (d.settings[run.WEATHER_OPEN], sorted(d.frames)))

    def test_radar_must_take_its_frame_before_the_press(self):
        self.d.break_low = True
        self.d.frames['4'] = self.d.forecast = (700, 300, 286, 344)
        with self.assertRaisesRegex(run.CheckFailed, r'the Radar frame \(595, 84, 429, 516\): '
                                    'not seen in 1 s'):
            self.go()
        self.assertEqual([], self.control('down'))

    def test_press_in_radar_waits_for_the_tile(self):
        self.d.decode_span = 40
        self.go()
        self.assertEqual(['ready'], self.d.left_in)

    def test_conditions_are_read_before_and_after(self):
        self.d.net = 'offline'
        result = self.go()
        state = {'theme': 'light', 'font': '16', 'accel': 1, 'net': 'offline', 'sync': 'ok',
                 'jobs': 0}
        self.assertEqual({'before': state, 'after': state}, result['conditions'])

    def test_fixed_state_is_written_and_given_back(self):
        d = self.d
        d.settings.update({run.THEME: 'dark', run.FONT_SIZE: '12', run.HOURLY_OPEN: '0',
                           run.AUTO_SNAP: '1'})
        d.forecast = d.frames['4'] = (HOME[0], HOME[1], *run.FORECAST_SIZES['0'])
        seen = []
        press = timing.press

        def spy(drv, guard, inside, outside):
            seen.append(tuple(d.settings[path] for path, _value in timing.FIXED))
            return press(drv, guard, inside, outside)
        with mock.patch.object(timing, 'press', spy):
            self.go()
        self.assertEqual({('light', '16', '1', '0')}, set(seen))
        self.assertEqual(('dark', '12', '0', '1'), tuple(
            d.settings[path] for path, _value in timing.FIXED))
        self.assertTrue(self.guard.cleanup_ok, self.guard.problems)

    def test_stages_that_do_not_add_up_fail(self):
        self.d.skew = 1
        self.fails(lambda drv, guard: timing.press_timing(drv, guard, base.BUNDLE, base.SCREEN),
                   r'frame 42 reads input_us=6001, and its stages add up to 6000')

    def test_image_without_the_stage_fields_is_named(self):
        self.d.old_image = True
        self.fails(lambda drv, guard: timing.press_timing(drv, guard, base.BUNDLE, base.SCREEN),
                   'has no queue_us, submit_us: the image does not split a press by stage')

    def test_record_that_is_not_numbers_is_refused(self):
        self.d.board.nodes[run.INPUT_TIMING] = (
            'input_frame=x input_us=1 present_us=1 pixels=1 queue_us=0 submit_us=0\n')
        self.fails(lambda drv, guard: timing.press_timing(drv, guard, base.BUNDLE, base.SCREEN),
                   'is not a number', driver.RecordError)

    def test_press_with_no_frame_fails_and_is_released(self):
        self.d.no_frame = True
        error = self.fails(
            lambda drv, guard: timing.press_timing(drv, guard, base.BUNDLE, base.SCREEN),
            r'a frame after the press at \d+,95: not seen in 2 s')
        self.assertEqual(('a frame is named for a press', timing.PRESS_FRAME),
                         (error.check, error.check))
        self.assertEqual(1, len(self.control('down')))
        self.assertEqual(1, len(self.control('up')))

    def test_touch_on_the_panel_voids_the_presses(self):
        self.d.touch_at = 20
        self.fails(lambda drv, guard: timing.press_timing(drv, guard, base.BUNDLE, base.SCREEN),
                   'the panel was touched during the presses: its timing is void')

    def test_reset_is_seen(self):
        self.d.reset_at = 30
        self.fails(lambda drv, guard: timing.press_timing(drv, guard, base.BUNDLE, base.SCREEN),
                   r'the board reset during the presses: /sys/uptime read 12\d s and reads \d s')

    def test_uptime_that_is_not_seconds_is_refused(self):
        d = self.d
        d.plan = [(1, 1, 1)] * 46 + [(2, 2, 2)]
        uptime = d.board.nodes['/sys/uptime']
        d.board.nodes['/sys/uptime'] = lambda: 'soon\n' if d.stages == (2, 2, 2) else uptime()
        with self.assertRaisesRegex(driver.RecordError, "/sys/uptime: 'soon' is not whole seconds"):
            self.go()

    def test_steady_presses_that_repaint_the_screen_fail(self):
        self.d.pixels = [614400] * 38 + [2881]
        self.fails(lambda drv, guard: timing.press_timing(drv, guard, base.BUNDLE, base.SCREEN),
                   'repainted 2881 pixels at the least, more than the 2880 of the button')
        # A warm-up press on the button alone does not stand in for them.
        self.d = TimingDesk()
        self.d.pixels = [614400] * 2 + [2880] * 5 + [614400] * 32
        self.fails(lambda drv, guard: timing.press_timing(drv, guard, base.BUNDLE, base.SCREEN),
                   'repainted 614400 pixels at the least')

    def test_one_steady_press_on_the_button_alone_is_enough(self):
        self.d.pixels = [614400] * 38 + [2880]
        self.assertEqual({'steady_min': 2880, 'steady_max': 614400, 'first_radar': 614400,
                          'first_forecast': 614400}, self.go()['pixels'])

    def test_release_that_switches_the_view_fails(self):
        self.d.sticky_at = 1
        self.fails(lambda drv, guard: timing.press_timing(drv, guard, base.BUNDLE, base.SCREEN),
                   'a press released outside the view button left Radar')
        self.d = TimingDesk()
        self.d.sticky_at = 47
        self.fails(lambda drv, guard: timing.press_timing(drv, guard, base.BUNDLE, base.SCREEN),
                   'presses released outside the view button left Forecast')

    def test_covered_button_is_not_pressed(self):
        self.d.frames['7'] = (INSIDE[0] - 1, INSIDE[1] - 1, 3, 3)
        self.d.titles['7'] = 'Notes'
        self.fails(lambda drv, guard: timing.press_timing(drv, guard, base.BUNDLE, base.SCREEN),
                   'the view button of Weather at 964,95 is under Notes')
        # The press in Radar, where nothing covers the button, was made.
        self.assertEqual(['down=1002,95'], self.control('down'))

    def test_theme_that_changes_under_the_presses_fails(self):
        self.d.dark_at = 12
        with self.assertRaisesRegex(run.CheckFailed, 'the presses did not run under one state: '
                                    'theme read light before and dark after$'):
            self.go()

    def test_weather_must_take_its_hourly_size(self):
        self.d.stuck_hourly = True
        self.d.settings[run.HOURLY_OPEN] = '0'
        self.d.forecast = self.d.frames['4'] = (HOME[0], HOME[1], *run.FORECAST_SIZES['0'])
        with self.assertRaisesRegex(run.CheckFailed, r'the Weather widget at its hourly size '
                                    r'\(286, 344\): not seen'):
            self.go()


class SoakTests(Case):
    def go(self):
        return self.measure(lambda drv, guard: timing.soak(drv, guard, base.BUNDLE))

    def setUp(self):
        super().setUp()
        patch = mock.patch.object(timing, 'SOAK', 12)
        patch.start()
        self.addCleanup(patch.stop)

    def test_every_press_is_a_sample(self):
        self.d.plan = [(i, 10, 20) for i in range(12)]
        result = self.go()
        self.assertEqual(['press.soak.input_us'], list(self.named(result)))
        self.assertEqual([30 + i for i in range(12)], result['metrics'][0]['samples'])
        self.assertEqual(result['conditions']['before'], result['conditions']['after'])
        self.assertEqual([f'down={INSIDE[0]},{INSIDE[1]}'] * 12, self.control('down'))
        self.assertEqual([f'up={OUTSIDE[0]},{OUTSIDE[1]}'] * 12, self.control('up'))
        self.assertEqual([], self.control('tap'))
        self.restored()

    def test_soak_is_300_presses(self):
        self.assertEqual((5, 32, 8), (timing.WARMUP, timing.STEADY, timing.TRACED))
        mock.patch.stopall()
        self.assertEqual(300, timing.SOAK)

    def test_touch_reset_and_a_changed_view_fail(self):
        for fault, value, pattern in (
                ('touch_at', 12, 'the panel was touched during the soak'),
                ('reset_at', 1, 'the board reset during the soak'),
                ('sticky_at', 12, 'presses released outside the view button left Forecast'),
                ('dark_at', 3, 'the soak did not run under one state')):
            with self.subTest(fault=fault):
                self.d = TimingDesk()
                setattr(self.d, fault, value)
                with self.assertRaisesRegex(run.CheckFailed, pattern):
                    self.go()


class TransitionTests(Case):
    def go(self):
        return self.measure(lambda drv, guard: timing.transitions(
            drv, guard, base.BUNDLE, base.SCREEN, 'desktop-net-packages'))

    def test_each_transition_is_timed_five_times_on_the_host(self):
        d = self.d
        d.launch_lag = 0.5
        result = self.go()
        named = self.named(result)
        self.assertEqual(['weather.radar.resize_us', 'weather.radar.tile_ready_us',
                          'weather.radar.return_us', 'app.launch.calculator_us',
                          'app.launch.task_manager_us'], list(named))
        for record in named.values():
            self.assertEqual((5, 'host', 'us', 'lower'), tuple(
                record[key] for key in ('n', 'clock', 'unit', 'direction')), record['name'])
            self.assertGreaterEqual(record['resolution'], 10000)
            self.assertLess(record['resolution'], 100000)
        # The frame grows at the tap; the tile is ready some reads later.
        self.assertEqual([10000] * 5, named['weather.radar.resize_us']['samples'])
        self.assertTrue(all(40000 <= took <= 200000
                            for took in named['weather.radar.tile_ready_us']['samples']))
        self.assertTrue(all(20000 <= took <= 40000
                            for took in named['weather.radar.return_us']['samples']))
        for name in ('app.launch.calculator_us', 'app.launch.task_manager_us'):
            self.assertTrue(all(500000 <= took <= 520000 for took in named[name]['samples']),
                            named[name]['samples'])
        self.assertEqual(['tap=919,95', 'tap=957,95'] * 5, self.control('tap'))
        self.assertEqual(['calculator'] * 5 + ['task-manager'] * 5,
                         [line.rsplit(' ', 1)[1] for line in d.board.executed
                          if line.startswith(f'write {programs.LAUNCH} ')])
        self.assertEqual(result['conditions']['before'], result['conditions']['after'])
        self.restored()

    def test_time_counts_from_before_the_write(self):
        self.d.tap_cost, self.d.launch_cost = 0.2, 0.3
        named = self.named(self.go())
        self.assertEqual([210000] * 5, named['weather.radar.resize_us']['samples'])
        self.assertTrue(all(took >= 220000 for took in named['weather.radar.return_us']['samples']))
        self.assertEqual([310000] * 5, named['app.launch.calculator_us']['samples'])

    def test_resolution_is_the_longest_time_between_two_reads(self):
        self.d.read_cost = 0.05
        named = self.named(self.go())
        self.assertEqual(100000, named['weather.radar.tile_ready_us']['resolution'])
        self.assertEqual(50000, named['app.launch.calculator_us']['resolution'])

    def test_tile_that_is_still_decoded_is_not_ready(self):
        self.d.decode_span = 60
        named = self.named(self.go())
        self.assertTrue(all(took >= 300000 for took in
                            named['weather.radar.tile_ready_us']['samples']))
        self.assertEqual(['ready'] * 5, self.d.left_in)

    def test_radar_that_is_not_ready_fails_at_the_deadline(self):
        self.d.break_tile = True
        self.d.read_cost = 0.5
        self.fails(lambda drv, guard: timing.transitions(drv, guard, base.BUNDLE, base.SCREEN,
                                                         'desktop-net-packages'),
                   'Radar after the tap: tile_ready not seen in 30 s')

    def test_next_trip_waits_for_weather_at_rest(self):
        self.d.job_left = True
        self.d.read_cost = 0.2
        with self.assertRaisesRegex(run.CheckFailed, 'Weather at rest in Forecast: not seen in 5 s'):
            self.go()
        self.assertEqual(2, len(self.control('tap')))

    def test_state_is_held_across_the_transitions(self):
        d = self.d
        launch = d.on_launch
        d.board.on_write[programs.LAUNCH] = lambda value: (
            d.settings.__setitem__(run.FONT_SIZE, '14'), launch(value))[1]
        with self.assertRaisesRegex(run.CheckFailed, 'the transitions did not run under one '
                                    'state: font read 16 before and 14 after'):
            self.go()

    def test_frame_that_does_not_grow_is_named(self):
        self.d.break_growth = True
        self.d.read_cost = 0.5
        self.fails(lambda drv, guard: timing.transitions(drv, guard, base.BUNDLE, base.SCREEN,
                                                         'desktop-net-packages'),
                   'Radar after the tap: resize not seen in 30 s')

    def test_return_needs_forecast_the_image_gone_and_the_frame(self):
        for fault, value in (('break_back', True), ('break_retain', True), ('stay_grown', True),
                             ('stuck_view', True)):
            with self.subTest(fault=fault):
                self.d = d = TimingDesk()
                d.read_cost = 0.2
                setattr(d, fault, value)
                if fault == 'stuck_view':
                    # The record reads Radar after a return that gave the
                    # image and the frame back.
                    d.toggle = lambda d=d: (TimingDesk.toggle(d), d.view == 'forecast'
                                            and setattr(d, 'view', 'radar'))
                if fault == 'stay_grown':
                    # The frame of Radar stays after every return.
                    d.toggle = lambda d=d: (TimingDesk.toggle(d), d.view == 'forecast'
                                            and d.frames.__setitem__('4', GROWN))
                with self.assertRaisesRegex(run.CheckFailed,
                                            'Forecast after the tap: return not seen in 5 s'):
                    self.go()

    def test_launch_needs_one_window_with_the_title_that_closes(self):
        for fault, value, pattern in (
                ('no_window', 'calculator', 'a window of calculator: window not seen in 5 s'),
                ('wrong_title', 'task-manager', "one window titled 'Task Manager' expected of "
                                                "task-manager; the list has 10 'Other'"),
                ('twin', 'calculator', "one window titled 'Calculator' expected of calculator; "
                                       "the list has 9 'Calculator', 10 'Calculator'"),
                ('no_close', True, 'the window of calculator closed: not seen in 3 s')):
            with self.subTest(fault=fault):
                self.d = TimingDesk()
                self.d.read_cost = 0.1
                setattr(self.d, fault, value)
                with self.assertRaisesRegex(run.CheckFailed, pattern):
                    self.go()

    def test_forecast_button_under_a_window_is_not_tapped(self):
        self.d.frames['7'] = (919, 95, 1, 1)
        self.fails(lambda drv, guard: timing.transitions(drv, guard, base.BUNDLE, base.SCREEN,
                                                         'desktop-net-packages'),
                   'the view button of Weather at 919,95 is under Notes')
        self.assertEqual([], self.control('tap'))

    def test_ready_radar_needs_its_image(self):
        self.d.break_image = True
        self.d.decode_span = 0
        self.d.read_cost = 0.5
        with self.assertRaisesRegex(run.CheckFailed, 'Radar after the tap: tile_ready not seen'):
            self.go()

    def test_resolution_is_the_longest_step_of_every_sequence(self):
        d = self.d
        control, launch = d.on_control, d.on_launch
        taps, launches = [], []

        def tapped(value):
            if value.startswith('tap='):
                taps.append(value)
                d.read_cost = 0.05 if len(taps) <= 2 else 0.01
            return control(value)

        def launched(value):
            launches.append(value)
            d.read_cost = 0.05 if launches.count(value) == 1 else 0.01
            return launch(value)
        d.board.on_write[programs.CONTROL] = tapped
        d.board.on_write[programs.LAUNCH] = launched
        named = self.named(self.go())
        # Two reads show the Radar states, three the return and one a launch.
        self.assertEqual([100000, 100000, 150000, 50000, 50000],
                         [record['resolution'] for record in named.values()])

    def test_radar_button_under_a_window_stops_the_measurement(self):
        self.d.frames['7'] = (run._button(GROWN)[0], 95, 2, 2)
        self.fails(lambda drv, guard: timing.transitions(drv, guard, base.BUNDLE, base.SCREEN,
                                                         'desktop-net-packages'),
                   'the view button of Weather in Radar would be under Notes')
        self.assertEqual([], self.control('tap'))

    def test_touch_voids_the_transitions(self):
        self.d.touches = 'none\n'
        launch = self.d.on_launch
        self.d.board.on_write[programs.LAUNCH] = lambda value: (
            setattr(self.d, 'touches', 'touch 1,1\n'), launch(value))[1]
        with self.assertRaisesRegex(run.CheckFailed, 'the panel was touched during the transitions'):
            self.go()


def record(seq, x, sched, post=None, present=None, pixels=100, y=50):
    post = sched + 100 if post is None else post
    return {'seq': seq, 'x': x, 'y': y, 'sched': sched, 'post': post,
            'present': post + 400 if present is None else present, 'pixels': pixels}


HEAD = {'armed': 0, 'replay': 0, 'count': 4, 'overflow': 0, 'dropped_moves': 0, 'waiting': 0}


class MotionReportTests(unittest.TestCase):
    def test_figures_of_a_trace(self):
        # Two replays of three moves: the second and third moves of the
        # first share a frame, and the first move of the second was dropped.
        records = [record(1, 11, 1000), record(2, 12, 2000, present=3700),
                   record(3, 13, 3000, present=3700),
                   record(1, 12, 5000, present=0), record(2, 11, 6000), record(3, 10, 7000)]
        report = timing.motion_report({**HEAD, 'dropped_moves': 1}, records, 3)
        self.assertEqual([500, 1700, 700, 500, 500], report['latency'])
        self.assertEqual([100] * 6, report['post_delay'])
        self.assertEqual([2200, 1000], report['gaps'])
        self.assertEqual([2800], report['pauses'])
        self.assertEqual((500, 500), (report['leading_gap'], report['trailing_gap']))
        self.assertEqual((4, 3, 5, 6, 1), tuple(report[key] for key in (
            'frames', 'positions', 'shown', 'moves', 'dropped_moves')))

    def test_frame_shows_the_last_move_it_carries(self):
        # The one frame between the ends carries the moves at 11 and 13:
        # it shows 13, an end, so no position between the ends was shown.
        records = [record(1, 11, 1000, present=2500), record(2, 13, 2000, present=2500),
                   record(1, 12, 3000, present=0), record(2, 10, 4000)]
        with self.assertRaisesRegex(run.CheckFailed, 'no position between the ends of the '
                                    r'replays: 2 frames at \[\(10, 50\), \(13, 50\)\]'):
            timing.motion_report(HEAD, records, 2)
        records[2] = record(1, 12, 3000)
        self.assertEqual(3, timing.motion_report(HEAD, records, 2)['positions'])

    def test_gap_is_taken_inside_one_replay(self):
        # Frames 40 ms apart in each replay, and 540 ms between the two: the
        # time the host took to start the second.
        first = [record(n, 10 + n, 40000 * n, present=40000 * n + 9000) for n in (1, 2, 3)]
        second = [record(n, 13 - n, 660000 + 40000 * n, present=660000 + 40000 * n + 9000)
                  for n in (1, 2, 3)]
        report = timing.motion_report(HEAD, first + second, 3)
        self.assertEqual([40000] * 4, report['gaps'])
        self.assertEqual([580000], report['pauses'])
        self.assertEqual(6, report['frames'])

    def test_frame_belongs_to_the_replay_of_the_move_it_shows(self):
        # The last move of the first replay and the first of the second
        # share a frame: it is the second replay's.
        records = [record(1, 11, 1000, present=1500), record(2, 12, 2000, present=9000),
                   record(1, 11, 8000, present=9000), record(2, 10, 9500, present=9900)]
        report = timing.motion_report(HEAD, records, 2)
        self.assertEqual(([900], [7500]), (report['gaps'], report['pauses']))

    def test_position_differs_by_either_coordinate(self):
        records = [record(1, 10, 1000, y=51), record(2, 10, 2000, y=52)]
        self.assertEqual(2, timing.motion_report(HEAD, records, 2)['positions'])

    def test_overflow_an_open_trace_and_a_cut_replay_fail(self):
        good = [record(1, 11, 1000), record(2, 12, 2000)]
        for head, records, steps, pattern in (
                ({**HEAD, 'overflow': 3}, good, 2, 'the trace overflowed: 3 moves had no record'),
                ({**HEAD, 'armed': 1}, good, 2, 'read with armed=1 replay=0'),
                ({**HEAD, 'replay': 1}, good, 2, 'read with armed=0 replay=1'),
                (HEAD, [], 2, 'the trace has 0 records, not whole replays of 2 moves'),
                (HEAD, good[:1], 2, 'the trace has 1 records, not whole replays of 2'),
                (HEAD, good + good[:1], 2, 'the trace has 3 records'),
                (HEAD, [good[1], good[0]], 2, 'the trace has 2 records, not whole replays'),
                (HEAD, [record(1, 11, 1000, post=999), good[1]], 2, 'out of order'),
                (HEAD, [record(1, 11, 1000, post=1100, present=1099), good[1]], 2, 'out of order'),
                (HEAD, [good[0], record(2, 12, 2000, present=0)], 2,
                 'the last move of the trace was never shown')):
            with self.subTest(pattern=pattern), self.assertRaisesRegex(run.CheckFailed, pattern):
                timing.motion_report(head, records, steps)

    def test_times_on_the_due_time_are_in_order(self):
        records = [record(1, 11, 1000, post=1000, present=1000), record(2, 12, 2000)]
        self.assertEqual([0, 500], timing.motion_report(HEAD, records, 2)['latency'])


class MotionTests(Case):
    def go(self):
        return self.measure(lambda drv, guard: timing.motion(drv, guard, base.SCREEN))

    def test_drag_is_replayed_each_way_and_its_trace_judged(self):
        d = self.d
        d.settings[run.THEME] = 'dark'
        result = self.go()
        named = self.named(result)
        self.assertEqual(['motion.drag.latency_us', 'motion.drag.post_delay_us',
                          'motion.drag.frame_gap_us', 'motion.drag.positions',
                          'motion.drag.dropped_moves'], list(named))
        self.assertEqual([12000] * 60, named['motion.drag.latency_us']['samples'])
        self.assertEqual([3000] * 120, named['motion.drag.post_delay_us']['samples'])
        gaps = named['motion.drag.frame_gap_us']['samples']
        self.assertEqual([34000] * 58, gaps)
        self.assertEqual(([31], 'count', 'higher'), tuple(
            named['motion.drag.positions'][key] for key in ('samples', 'unit', 'direction')))
        self.assertEqual(([60], 'count', 'lower'), tuple(
            named['motion.drag.dropped_moves'][key] for key in ('samples', 'unit', 'direction')))
        pauses = result['report'].pop('pauses')
        self.assertEqual(1, len(pauses))
        self.assertGreater(pauses[0], 34000)
        self.assertEqual({'leading_gap': 29000, 'trailing_gap': 12000, 'frames': 60,
                          'positions': 31, 'shown': 60, 'moves': 120, 'dropped_moves': 60},
                         result['report'])
        self.assertEqual(len(d.trace().encode()), result['trace_bytes'])
        self.assertEqual(['trace=arm', f'down={PRESS[0]},{PRESS[1]}',
                          f'replay={PRESS[0]},{PRESS[1]},{PRESS[0] + 60},{PRESS[1]},60,17',
                          f'replay={PRESS[0] + 60},{PRESS[1]},{PRESS[0]},{PRESS[1]},60,17',
                          f'up={PRESS[0]},{PRESS[1]}', 'trace=off', 'trace=off'], d.control)
        self.assertEqual('dark', d.settings[run.THEME])
        d.settings[run.THEME] = 'light'
        self.restored()

    def test_widget_follows_the_pointer_with_no_snap(self):
        d = self.d
        seen = []
        replay = d.replay

        def spy(rest):
            seen.append((d.settings[run.THEME], d.settings[run.AUTO_SNAP],
                         d.settings[run.SNAP_ON_RELEASE], d.frames['4'], d.armed_trace))
            return replay(rest)
        d.replay = spy
        self.go()
        self.assertEqual([('light', '0', '0', HOME, True),
                          ('light', '0', '0', (HOME[0] + 60, *HOME[1:]), True)], seen)
        self.restored()

    def test_trace_is_not_read_while_a_replay_posts_its_moves(self):
        d = self.d
        reads = []
        trace = d.trace
        d.board.nodes[timing.TRACE] = lambda: (reads.append(d.replaying()), trace())[1]
        self.go()
        self.assertEqual([], [early for early in reads if early])

    def test_faults_of_the_trace_fail_the_drag(self):
        for fault, value, pattern in (
                ('capacity', 100, 'the trace overflowed: 20 moves had no record'),
                ('miscount', 1, 'count=61 and 60 records read: the reply is truncated'),
                ('only_last', True, 'no position between the ends of the replays: 2 frames'),
                ('lost_last', True, 'the last move of the trace was never shown'),
                ('early', True, 'a trace record is out of order'),
                ('endless', True, 'the end of the replay: not seen in 2 s'),
                ('waiting', 1, 'a frame for the last moves of the replay: not seen in 2 s'),
                ('stay_armed', True, 'the trace was read with armed=1 replay=0'),
                ('shift', 1, r'Weather back at \(700, 40, 286, 344\) after the drag: not seen'),
                ('touch_at', 0, 'the panel was touched during the drag')):
            with self.subTest(fault=fault):
                self.d = d = TimingDesk()
                setattr(d, fault, value)
                if fault == 'touch_at':
                    replay = d.replay
                    d.replay = lambda rest: (setattr(d, 'touches', 'touch 9,9\n'), replay(rest))[1]
                with self.assertRaisesRegex(driver.DriverError, pattern):
                    self.go()
                self.assertFalse(d.drag)
                self.assertEqual('trace=off', d.control[-1])

    def test_state_is_held_across_the_drag(self):
        d = self.d
        replay = d.replay
        d.replay = lambda rest: (d.settings.__setitem__(run.FONT_SIZE, '12'), replay(rest))[1]
        with self.assertRaisesRegex(run.CheckFailed, 'the drag did not run under one state: '
                                    'font read 16 before and 12 after'):
            self.go()

    def test_trace_lines_are_checked(self):
        d = self.d
        for text, pattern in (
                ('', 'does not begin with schema=1'),
                ('schema=1 armed=0 replay=0 count=1 overflow=0 dropped_moves=0 waiting=0\n'
                 'T 1 2 3 4 5 6\n', "'T 1 2 3 4 5 6' is not a trace record"),
                ('schema=1 armed=0 replay=0 count=1 overflow=0 dropped_moves=0 waiting=0\n'
                 'U 1 2 3 4 5 6 7\n', 'is not a trace record'),
                ('schema=1 armed=0 replay=0 count=1 overflow=0 dropped_moves=0 waiting=0\n'
                 'T 1 2 3 4 x 6 7\n', 'is not a trace record'),
                ('schema=2 armed=0 replay=0 count=0 overflow=0 dropped_moves=0 waiting=0\n',
                 'does not begin with schema=1'),
                ('schema=1 armed=2 replay=0 count=0 overflow=0 dropped_moves=0 waiting=0\n',
                 'armed=2 is out of range'),
                ('schema=1 armed=0 replay=0 count=0 overflow=0 dropped_moves=0\n',
                 'missing field waiting')):
            with self.subTest(text=text):
                d.board.nodes[timing.TRACE] = text
                with self.assertRaisesRegex(driver.RecordError, pattern):
                    timing.read_trace(d.drv)
        d.board.nodes[timing.TRACE] = (
            'schema=1 armed=1 replay=1 count=1 overflow=2 dropped_moves=3 waiting=4\n'
            'T 7 -3 9 100 110 0 0\n')
        head, records, size = timing.read_trace(d.drv)
        self.assertEqual({'armed': 1, 'replay': 1, 'count': 1, 'overflow': 2, 'dropped_moves': 3,
                          'waiting': 4}, head)
        self.assertEqual([{'seq': 7, 'x': -3, 'y': 9, 'sched': 100, 'post': 110, 'present': 0,
                           'pixels': 0}], records)
        self.assertEqual(len(d.board.nodes[timing.TRACE]), size)

    def test_no_clear_point_stops_the_drag_before_the_trace(self):
        self.d.frames['7'] = (0, 0, 1024, 560)
        self.fails(lambda drv, guard: timing.motion(drv, guard, base.SCREEN),
                   'no point of widget 4')
        self.assertEqual([], self.d.control)


class MemoryTests(Case):
    def setUp(self):
        super().setUp()
        patch = mock.patch.object(timing, 'MEMORY_TRIPS', (1, 3, 6))
        patch.start()
        self.addCleanup(patch.stop)

    def go(self):
        return self.measure(lambda drv, guard: timing.memory(drv, guard, base.BUNDLE,
                                                             base.SCREEN))

    def samples(self, result):
        return {name: record['samples'] for name, record in self.named(result).items()}

    def test_heap_is_read_at_rest_with_radar_and_after_the_trips(self):
        result = self.go()
        self.assertEqual({'rest': 400000, 'radar': 989824, '1': 400000, '3': 400000,
                          '6': 400000}, result['heap'])
        self.assertEqual({'memory.radar.open_bytes': [589824], 'memory.radar.retained_bytes': [0],
                          'memory.radar.retained_last_bytes': [0],
                          'memory.radar.growth_per_trip_bytes': [0]}, self.samples(result))
        self.assertTrue(all(record['unit'] == 'bytes' and record['direction'] == 'lower'
                            for record in result['metrics']))
        self.assertEqual((6, 6), (result['round_trips'], self.d.returns))
        self.assertEqual(['ready'] * 6, self.d.left_in)
        self.assertEqual(result['conditions']['before'], result['conditions']['after'])
        self.restored()

    def test_radar_is_left_once_its_tile_is_shown(self):
        self.d.decode_span = 40
        self.go()
        self.assertEqual(['ready'] * 6, self.d.left_in)

    def test_rest_is_the_lowest_of_the_first_readings(self):
        self.d.holds = [5000, 0, 300]
        result = self.go()
        self.assertEqual(400000, result['heap']['rest'])
        self.assertEqual([589824], self.samples(result)['memory.radar.open_bytes'])

    def test_job_left_after_the_return_fails(self):
        self.d.job_left = True
        with self.assertRaisesRegex(run.CheckFailed, 'Forecast with no radar image after the tap: '
                                    'not seen in 5 s'):
            self.go()
        self.assertEqual(1, self.d.returns)

    def test_frame_of_before_is_awaited_after_the_return(self):
        d = self.d
        d.toggle = lambda: (TimingDesk.toggle(d), d.view == 'forecast'
                            and d.frames.__setitem__('4', GROWN))
        with self.assertRaisesRegex(run.CheckFailed, r'the Forecast frame \(700, 40, 286, 344\) '
                                    'after the return: not seen in 1 s'):
            self.go()

    def test_failure_in_radar_returns_weather_to_forecast(self):
        self.d.break_tile = True
        self.fails(lambda drv, guard: timing.memory(drv, guard, base.BUNDLE, base.SCREEN),
                   'Radar ready on the fixture tile: the radar reports an error')

    def test_the_trips_are_1_10_and_100(self):
        mock.patch.stopall()
        self.assertEqual((1, 10, 100), timing.MEMORY_TRIPS)

    def test_growth_is_reported_for_each_trip(self):
        self.d.leak_plan = [1000] * 6
        result = self.go()
        self.assertEqual({'memory.radar.open_bytes': [589824],
                          'memory.radar.retained_bytes': [1000],
                          'memory.radar.retained_last_bytes': [6000],
                          'memory.radar.growth_per_trip_bytes': [1000]}, self.samples(result))
        self.assertEqual((401000, 403000, 406000), tuple(result['heap'][key] for key in '136'))

    def test_growth_counts_from_the_trip_before_the_last_and_rounds_up(self):
        self.d.leak_plan = [9000, 500, 0, 1, 0, 0]
        self.assertEqual([1], self.samples(self.go())['memory.radar.growth_per_trip_bytes'])
        self.d = TimingDesk()
        self.d.leak_plan = [9000, 0, 0, -4, 0, 0]
        self.assertEqual([0], self.samples(self.go())['memory.radar.growth_per_trip_bytes'])

    def test_reading_below_rest_counts_as_none_kept_and_keeps_its_sign(self):
        self.d.leak_plan = [-500]
        result = self.go()
        self.assertEqual(([0], [0]), (self.samples(result)['memory.radar.retained_bytes'],
                                      self.samples(result)['memory.radar.retained_last_bytes']))
        self.assertEqual(399500, result['heap']['6'])

    def test_image_left_after_the_return_fails_by_its_count(self):
        # The image is counted and its bytes are not in the heap figure.
        self.d.break_retain = True
        self.d.memory = None
        self.d.board.nodes['/surface/memory'] = (
            'psram=1 tier=2 spare=3 span=4 heap=5 frames=6 stack=1/8 jobs=1/393216 store=7 '
            'heap_live=400000 scan_gen=9\n')
        with self.assertRaisesRegex(run.CheckFailed, 'Forecast with no radar image after the tap: '
                                    'not seen in 5 s'):
            self.go()

    def test_bytes_of_an_image_kept_fail_with_none_counted(self):
        self.d.leak_plan = [589824]
        self.fails(lambda drv, guard: timing.memory(drv, guard, base.BUNDLE, base.SCREEN),
                   'heap_live 400000 before and 989824 after 1 round trips: more than 65536 kept')

    def test_kept_bytes_at_the_limit_pass(self):
        self.d.leak_plan = [65536]
        self.assertEqual([65536], self.samples(self.go())['memory.radar.retained_bytes'])

    def test_touch_voids_the_trips(self):
        d = self.d
        toggle = d.toggle
        d.toggle = lambda: (setattr(d, 'touches', 'touch 5,5\n'), toggle())[1]
        with self.assertRaisesRegex(run.CheckFailed, 'the panel was touched during the round trips'):
            self.go()


class StackTests(Case):
    def go(self, board='p4x_function_ev'):
        return timing.stacks(self.d.drv, board)

    def test_headroom_is_read_after_two_rounds_of_scans(self):
        d = self.d
        d.clock.sleep(3.2)
        result = self.go()
        named = self.named(result)
        self.assertEqual(['stack.desktop.headroom_bytes', 'stack.jobs.headroom_bytes'], list(named))
        self.assertEqual([883584], named['stack.desktop.headroom_bytes']['samples'])
        self.assertEqual([393216 - 39144], named['stack.jobs.headroom_bytes']['samples'])
        self.assertTrue(all((record['unit'], record['direction']) == ('bytes', 'higher')
                            for record in named.values()))
        self.assertEqual(('2000000/2883584', '39144/1572864', 4, 14), tuple(
            result[key] for key in ('stack', 'jobs', 'workers', 'scan_gen')))
        self.assertGreaterEqual(d.clock(), 5.0)

    def test_figures_are_those_of_the_reading_after_the_scans(self):
        d = self.d
        memory = d.memory
        d.board.nodes['/surface/memory'] = lambda: (
            setattr(d, 'stack_use', '2800000/2883584') if d.clock() >= 2.0 else None, memory())[1]
        self.assertEqual([83584], self.named(self.go())['stack.desktop.headroom_bytes']['samples'])

    def test_scans_that_stand_still_fail(self):
        self.d.scan_period = None
        with self.assertRaisesRegex(run.CheckFailed, 'two rounds of stack scans after scan_gen=9: '
                                    'not seen in 30 s'):
            self.go()

    def test_one_worker_stack_bounds_the_use_of_all(self):
        self.d.job_use = '393216/1572864'
        self.assertEqual([0], self.named(self.go())['stack.jobs.headroom_bytes']['samples'])
        for text, kind, pattern in (
                ('393217/1572864', run.CheckFailed, 'used more than the 393216 bytes of one stack'),
                ('100/1572865', run.CheckFailed, 'is not whole stacks of 393216 bytes'),
                ('0/0', run.CheckFailed, 'is not whole stacks'),
                ('9/8', driver.RecordError, "jobs='9/8' is not used/capacity"),
                ('100', driver.RecordError, "jobs='100' is not used/capacity"),
                ('a/393216', driver.RecordError, 'is not used/capacity'),
                ('1/x', driver.RecordError, 'is not used/capacity')):
            with self.subTest(text=text):
                self.d = TimingDesk()
                self.d.job_use = text
                with self.assertRaisesRegex(kind, pattern):
                    self.go()

    def test_full_and_malformed_desktop_stacks(self):
        self.d.stack_use = '2883584/2883584'
        self.assertEqual([0], self.named(self.go())['stack.desktop.headroom_bytes']['samples'])
        self.d = TimingDesk()
        self.d.stack_use = '2883585/2883584'
        with self.assertRaisesRegex(driver.RecordError, "stack='2883585/2883584' is not"):
            self.go()

    def test_board_without_a_worker_stack_size_is_an_error(self):
        with self.assertRaises(KeyError):
            self.go('ek_ra8p1')

    def test_ek_ra8p1_has_one_worker_stack_of_the_p4x_size(self):
        self.assertEqual({'p4x_function_ev': 393216, 'ra8p1': 393216, 'esp32s31_korvo1': 393216},
                         timing.JOB_STACK)
        self.d.job_use = '17012/393216'
        self.assertEqual([376204],
                         self.named(self.go('ra8p1'))['stack.jobs.headroom_bytes']['samples'])

    def test_s31_has_four_worker_stacks_of_the_p4x_size(self):
        # What an S31 Korvo-1 read: four workers, and their deepest uses added up.
        self.d.job_use = '57408/1572864'
        self.assertEqual([393216 - 57408], self.named(self.go('esp32s31_korvo1'))[
            'stack.jobs.headroom_bytes']['samples'])


class RunTests(unittest.TestCase):
    KEYS = [key for key, _label in timing.CATEGORIES]

    def setUp(self):
        self.d = TimingDesk()
        for name, value in (('SOAK', 6), ('MEMORY_TRIPS', (1, 2, 3)), ('TRANSITIONS', 2),
                            ('SOAK_DRAGS', 2), ('LOAD_PRESSES', 2)):
            patch = mock.patch.object(timing, name, value)
            patch.start()
            self.addCleanup(patch.stop)

    def run_it(self, selected=None, candidate=base.CANDIDATE, bundle=base.BUNDLE, budgets=BUDGETS):
        seen = []
        results, clean, metrics = timing.run_timed(
            self.d.drv, self.d, self.KEYS if selected is None else selected, candidate, bundle,
            budgets, finished=seen.append)
        self.assertEqual(results, seen)
        return [(result['key'], result['status']) for result in results], clean, results, metrics

    def test_each_measurement_has_the_widgets_on_the_desktop_and_puts_them_away(self):
        self.d.settings[run.ON_DESKTOP] = '0'
        statuses, clean, _results, _metrics = self.run_it(['motion', 'window-drag'])
        self.assertEqual([('inventory', 'passed'), ('motion', 'passed'),
                          ('window-drag', 'passed')], statuses)
        self.assertTrue(clean)
        self.assertEqual(['1', '0'] * 2, [line.rsplit(' ', 1)[1] for line in self.d.board.executed
                                          if line.startswith(f'write {run.ON_DESKTOP} ')])

    def test_every_measurement_passes_and_gives_the_policys_metrics(self):
        statuses, clean, results, metrics = self.run_it()
        self.assertEqual([(key, 'passed') for key in self.KEYS], statuses,
                         [result['detail'] for result in results if result['status'] != 'passed'])
        self.assertTrue(clean)
        names = [record['name'] for record in metrics]
        self.assertEqual(len(names), len(set(names)))
        policy = json.loads(timing.POLICY.read_text())
        self.assertEqual([], sorted(set(policy['required_metrics']) - set(names)))
        self.assertEqual([], sorted(set(BUDGETS) - set(names)))
        self.assertEqual(len(policy['required_metrics']), len(set(policy['required_metrics'])))
        extra = [f'motion.{kind}.{field}' for kind in ('drag', 'loaded', 'scroll', 'soak', 'window')
                 for field in ('dropped_moves', 'positions')]
        self.assertEqual(sorted(extra + ['memory.radar.growth_per_trip_bytes',
                                         'press.traced.input_us']),
                         sorted(set(names) - set(policy['required_metrics'])))
        self.assertEqual('candidate', results[0]['detail']['identity'])
        d = self.d
        self.assertEqual(('forecast', None, 0, HOME), (d.view, d.armed, d.images, d.frames['4']))
        self.assertNotIn(run.FIXTURE_PACKAGE, d.installed)

    def test_names_fit_tikubench(self):
        _statuses, _clean, _results, metrics = self.run_it()
        for record in metrics:
            self.assertRegex(record['name'], r'^[a-z][a-z0-9_.-]{1,95}$')
            self.assertIn(record['unit'], ('us', 'bytes', 'count'))
            self.assertRegex(record['clock'], r'^[a-z][a-z0-9_.-]{0,31}$')
            self.assertEqual(record['n'], len(record['samples']))

    def test_measurements_run_in_order_with_stacks_last(self):
        self.assertEqual(['inventory', 'press', 'keys', 'switch', 'transitions', 'motion',
                          'window-drag', 'scroll', 'loaded', 'memory', 'soak', 'drag-soak',
                          'stacks'], self.KEYS)
        statuses, _clean, _results, metrics = self.run_it(['stacks', 'motion'])
        self.assertEqual([('inventory', 'passed'), ('motion', 'passed'), ('stacks', 'passed')],
                         statuses)
        self.assertEqual(7, len(metrics))

    def test_sample_over_its_ceiling_fails_and_keeps_the_metrics(self):
        self.d.plan = [(1, 1, 1)] * 20 + [(1, 99999, 1)]
        statuses, clean, results, metrics = self.run_it(['press', 'motion'])
        self.assertEqual([('inventory', 'passed'), ('press', 'failed'), ('motion', 'passed')],
                         statuses)
        self.assertTrue(clean)
        self.assertEqual(['press.view_button.input_us: over_ceiling_count=1 of 37 samples, '
                          'max=100001 us, ceiling=100000'], results[1]['detail']['breaches'])
        self.assertEqual(7, len(results[1]['detail']['metrics']))
        self.assertIn('press.view_button.input_us', [record['name'] for record in metrics])
        self.assertEqual(12, len(metrics))

    def test_long_warmup_first_view_and_soak_presses_fail(self):
        for at, key, pattern in ((3, 'press', r'press.view_button.input_us: over_ceiling_count=1'),
                                 (0, 'press', r'press.first_view.radar.input_us: over_ceil'),
                                 (1, 'press', r'press.first_view.forecast.input_us: over_ceil'),
                                 (4, 'soak', r'press.soak.input_us: over_ceiling_count=1 of 6')):
            with self.subTest(at=at, key=key):
                self.d = TimingDesk()
                self.d.plan = [(1, 1, 1)] * at + [(1, 250000, 1)]
                statuses, _clean, results, _metrics = self.run_it([key])
                self.assertEqual([('inventory', 'passed'), (key, 'failed')], statuses)
                self.assertRegex(results[1]['detail']['breaches'][0], pattern)
                self.assertEqual(1, len(results[1]['detail']['breaches']))

    def test_first_view_has_its_own_ceiling(self):
        self.d.plan = [(1, 249998, 1), (1, 249998, 1)]
        statuses, _clean, _results, _metrics = self.run_it(['press'])
        self.assertEqual([('inventory', 'passed'), ('press', 'passed')], statuses)

    def test_stack_under_its_reserve_fails(self):
        self.d.stack_use = '2861332/2883584'
        statuses, clean, results, metrics = self.run_it(['stacks'])
        self.assertEqual([('inventory', 'passed'), ('stacks', 'failed')], statuses)
        self.assertEqual(['stack.desktop.headroom_bytes: 1 of 1 samples under the floor, '
                          'min=22252 bytes, floor=65536'], results[1]['detail']['breaches'])
        self.assertEqual(2, len(metrics))
        self.assertTrue(clean)

    def test_failed_measurement_gives_its_reason_and_no_metrics(self):
        self.d.skew = 1
        statuses, clean, results, metrics = self.run_it(['press', 'stacks'])
        self.assertEqual([('inventory', 'passed'), ('press', 'failed'), ('stacks', 'passed')],
                         statuses)
        self.assertRegex(results[1]['detail'], 'its stages add up to')
        self.assertNotIn('check', results[1])

    def test_named_check_is_in_the_result_of_the_measurement_it_failed(self):
        self.d.no_frame = True
        statuses, clean, results, metrics = self.run_it(['press', 'stacks'])
        self.assertEqual([('inventory', 'passed'), ('press', 'failed'), ('stacks', 'passed')],
                         statuses)
        self.assertEqual([None, timing.PRESS_FRAME, None],
                         [result.get('check') for result in results])
        self.assertEqual(['stack.desktop.headroom_bytes', 'stack.jobs.headroom_bytes'],
                         [record['name'] for record in metrics])
        self.assertTrue(clean)

    def test_board_that_is_not_the_candidate_is_left_alone(self):
        statuses, clean, results, metrics = self.run_it(
            ['press', 'stacks'], {**base.CANDIDATE, 'input_id': 'f' * 16})
        self.assertEqual([('inventory', 'failed'), ('press', 'blocked'), ('stacks', 'blocked')],
                         statuses)
        self.assertRegex(results[0]['detail'], '^input_id: the board reads')
        self.assertEqual('the board did not pass inventory', results[1]['detail'])
        self.assertEqual((True, []), (clean, metrics))
        self.assertEqual([], [line for line in self.d.board.executed if line.startswith('write')])

    def test_cleanup_problem_blocks_the_measurements_after_it(self):
        self.d.break_back = True
        self.d.read_cost = 0.2
        statuses, clean, results, _metrics = self.run_it(['transitions', 'motion', 'stacks'])
        self.assertEqual([('inventory', 'passed'), ('transitions', 'failed'), ('motion', 'blocked'),
                          ('stacks', 'blocked')], statuses)
        self.assertRegex(results[1]['detail'], 'return not seen in 5 s; cleanup: return Weather')
        self.assertEqual('the desktop was not restored after transitions', results[2]['detail'])
        self.assertFalse(clean)

    def test_fixture_measurements_say_whether_they_ran_offline(self):
        self.d.net = 'offline'
        _statuses, _clean, results, _metrics = self.run_it(['press', 'motion', 'stacks'])
        self.assertTrue(results[1]['detail']['offline']['proven'])
        self.assertNotIn('offline', results[2]['detail'])
        self.assertNotIn('offline', results[3]['detail'])
        self.d = TimingDesk()
        _statuses, _clean, results, _metrics = self.run_it(['soak'])
        self.assertFalse(results[1]['detail']['offline']['proven'])

    def test_line_noise_before_the_run_is_passed_by_the_resync(self):
        self.d.board.line.extend(b'rea')
        statuses, _clean, _results, _metrics = self.run_it(['stacks'])
        self.assertEqual([('inventory', 'passed'), ('stacks', 'passed')], statuses)

    def test_notes_of_the_guard_are_kept_with_the_detail(self):
        note = 'no window was focused on entry and window 7 is now; no write clears the focus'
        self.d.focus = None
        self.d.board.on_write['/surface/windows/4/focused'] = lambda value: None
        statuses, clean, results, _metrics = self.run_it(['transitions'])
        self.assertEqual(([('inventory', 'passed'), ('transitions', 'passed')], True),
                         (statuses, clean))
        self.assertEqual([note], results[1]['detail']['cleanup_notes'])
        self.d = TimingDesk()
        self.d.focus = None
        self.d.board.on_write['/surface/windows/4/focused'] = lambda value: None
        self.d.wrong_title = 'task-manager'
        statuses, clean, results, _metrics = self.run_it(['transitions', 'stacks'])
        self.assertEqual(([('inventory', 'passed'), ('transitions', 'failed'),
                           ('stacks', 'passed')], True), (statuses, clean))
        self.assertRegex(results[1]['detail'], "^one window titled 'Task Manager' expected.*; "
                         + note + '$')
        self.assertNotIn('cleanup_notes', results[2]['detail'])

    def test_guard_saves_the_settings_and_keeps_the_location_private(self):
        made = []
        guard = driver.DesktopGuard

        def spy(*args, **kwargs):
            made.append(kwargs)
            return guard(*args, **kwargs)
        with mock.patch.object(driver, 'DesktopGuard', spy):
            self.run_it(['motion'])
        self.assertEqual([(timing.SETTINGS, run.PRIVATE, self.d,
                           (run.NET_STATE, run.NET_GENERATION))], [
            (kwargs['settings'], kwargs['private'], kwargs['installer'], kwargs['watch'])
            for kwargs in made])
        self.assertEqual({run.WEATHER_LOCATION, run.WEATHER_OPEN, run.HOURLY_OPEN, run.FONT_SIZE,
                          run.AUTO_SNAP, run.SNAP_ON_RELEASE, run.THEME}, set(timing.SETTINGS))

    def test_ek_ra8p1_has_the_measurements_that_arm_no_fixture(self):
        mine = ['inventory', 'keys', 'motion', 'window-drag', 'drag-soak', 'stacks']
        self.assertEqual(mine, timing.checks('ra8p1'))
        self.assertEqual([key for key in self.KEYS
                          if key == 'inventory' or key not in timing.FIXTURE_CHECKS], mine)
        self.assertEqual((self.KEYS, self.KEYS), (timing.checks('p4x_function_ev'), timing.checks(None)))
        self.assertIsNone(timing.refusal(mine, base.RA8P1, None, 'ra8p1'))
        self.assertIsNone(timing.refusal(mine, base.RA8P1, None))
        self.assertEqual('press, switch, transitions, scroll, loaded, memory, soak: not among the '
                         'measurements of board ra8p1',
                         timing.refusal(self.KEYS, base.RA8P1, base.BUNDLE, 'ra8p1'))
        self.assertEqual('soak: not among the measurements of board ra8p1',
                         timing.refusal(['stacks', 'soak'], base.RA8P1, base.BUNDLE))
        self.assertEqual('the manifest is for board ra8p1, and the run is for p4x_function_ev',
                         timing.refusal(['stacks'], base.RA8P1, None, 'p4x_function_ev'))
        self.assertEqual('the manifest is for board p4x_function_ev, and the run is for ra8p1',
                         timing.refusal(['stacks'], base.CANDIDATE, None, 'ra8p1'))
        self.assertIsNone(timing.refusal(self.KEYS, base.CANDIDATE, base.BUNDLE, 'p4x_function_ev'))

    def s31(self):
        """The scripted desktop of an S31 Korvo-1: no package list, no
        /sys/net/state, nothing under /surface/sync and no radar record."""
        d = base.s31_desktop(TimingDesk)
        for path in [path for path in d.board.nodes
                     if path == run.NET_STATE or path == run.RADAR
                     or path.startswith(run.WEATHER_SYNC + '/')]:
            del d.board.nodes[path]
        return d

    def test_s31_has_the_measurements_of_the_ek_ra8p1(self):
        self.assertEqual(timing.checks('ra8p1'), timing.checks('esp32s31_korvo1'))
        mine = timing.checks('esp32s31_korvo1')
        self.assertIsNone(timing.refusal(mine, base.S31, None, 'esp32s31_korvo1'))
        self.assertEqual('press, switch, transitions, scroll, loaded, memory, soak: not among the '
                         'measurements of board esp32s31_korvo1',
                         timing.refusal(self.KEYS, base.S31, base.BUNDLE, 'esp32s31_korvo1'))

    def test_s31_measurements_read_no_node_of_a_network_or_a_package_list(self):
        self.d = self.s31()
        for path in (run.NET_STATE, run.RADAR, run.WEATHER_LOCATION, f'{run.WEATHER_SYNC}/state'):
            self.assertNotIn(path, self.d.board.nodes)
        mine = [key for key in timing.checks('esp32s31_korvo1') if key != 'inventory']
        statuses, clean, results, _metrics = self.run_it(mine, base.S31, None)
        self.assertEqual(([('inventory', 'passed')] + [(key, 'passed') for key in mine], True),
                         (statuses, clean),
                         [result['detail'] for result in results if result['status'] != 'passed'])
        for result in results[1:-1]:
            self.assertEqual({'theme', 'font', 'accel'},
                             set(result['detail']['conditions']['before']), result['key'])
        self.assertNotIn('read /surface/packages', self.d.board.executed)

    def test_s31_guard_saves_no_weather_location_and_compares_no_package_list(self):
        self.assertFalse(run.net_nodes(base.S31))
        self.assertTrue(run.net_nodes(base.CANDIDATE) and run.net_nodes(base.RA8P1))
        self.assertEqual(timing.SETTINGS, run.saved(timing.SETTINGS, base.CANDIDATE))
        mine = run.saved(timing.SETTINGS, base.S31)
        self.assertEqual([path for path in timing.SETTINGS if path != run.WEATHER_LOCATION],
                         list(mine))
        made = []
        guard = driver.DesktopGuard

        def spy(*args, **kwargs):
            made.append(kwargs)
            return guard(*args, **kwargs)
        self.d = self.s31()
        with mock.patch.object(driver, 'DesktopGuard', spy):
            self.run_it(['motion'], base.S31, None)
        self.assertEqual([(mine, None)], [(kwargs['settings'], kwargs['packages'])
                                          for kwargs in made])
        with mock.patch.object(driver, 'DesktopGuard', spy):
            self.setUp()
            self.run_it(['motion'])
        self.assertEqual((timing.SETTINGS, run.PACKAGES),
                         (made[-1]['settings'], made[-1]['packages']))

    def test_conditions_without_a_network_read_what_is_held(self):
        self.d = self.s31()
        self.assertEqual({'theme', 'font', 'accel'}, set(timing.conditions(self.d.drv, net=False)))
        with self.assertRaises(driver.DriverError):
            timing.conditions(self.d.drv)
        self.setUp()
        self.assertEqual({'theme', 'font', 'accel', 'net', 'sync', 'jobs'},
                         set(timing.conditions(self.d.drv)))

    def test_ek_ra8p1_stacks_run_after_its_inventory(self):
        self.d = base.ra8p1_desktop(TimingDesk)
        statuses, clean, results, metrics = self.run_it(['stacks'], base.RA8P1, None)
        self.assertEqual(([('inventory', 'passed'), ('stacks', 'passed')], True), (statuses, clean))
        self.assertEqual(['stack.desktop.headroom_bytes', 'stack.jobs.headroom_bytes'],
                         [record['name'] for record in metrics])
        self.assertNotIn('offline', results[1]['detail'])

    def test_calculator_is_launched_under_the_id_of_the_profile(self):
        self.assertEqual(('calculator', 'org.tikuos.calculator', 'task-manager', 'task-manager'),
                         (timing._launch_id('calculator', base.CANDIDATE['profile']),
                          timing._launch_id('calculator', base.RA8P1['profile']),
                          timing._launch_id('task-manager', base.CANDIDATE['profile']),
                          timing._launch_id('task-manager', base.RA8P1['profile'])))
        self.assertEqual('calculator', timing._launch_id('calculator', base.S31['profile']))
        with self.assertRaisesRegex(run.CheckFailed,
                                    'no Calculator is named for the profile desktop-net$'):
            timing._launch_id('calculator', 'desktop-net')

    def test_inputs_that_cannot_start_are_refused(self):
        self.assertIsNone(timing.refusal(self.KEYS, base.CANDIDATE, base.BUNDLE))
        self.assertIsNone(timing.refusal(['inventory', 'motion', 'stacks'], base.CANDIDATE, None))
        self.assertEqual('unknown category: radar, zz',
                         timing.refusal(['press', 'zz', 'radar'], base.CANDIDATE, base.BUNDLE))
        self.assertEqual('a timed measurement needs --target-manifest',
                         timing.refusal(['inventory'], None, None))
        self.assertEqual('press, switch, transitions, scroll, loaded, memory, soak: a measurement '
                         'on the fixture needs its package beside the candidate',
                         timing.refusal(self.KEYS, base.CANDIDATE, None))
        self.assertIsNone(timing.refusal(['keys', 'motion', 'window-drag', 'drag-soak'],
                                         base.CANDIDATE, None))
        self.assertEqual('soak: a measurement on the fixture needs its package beside the '
                         'candidate', timing.refusal(['stacks', 'soak'], base.CANDIDATE, None))


if __name__ == '__main__':
    unittest.main()
