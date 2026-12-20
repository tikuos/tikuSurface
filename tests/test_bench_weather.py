#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# test_bench_weather.py - Tests for the Weather workload
#
# Runs weather_views() of bench/run.py against the scripted desktop of
# test_bench_run.py with a decode, text sizes, the Hourly form and presses.
#
# SPDX-License-Identifier: Apache-2.0

"""Tests of weather_views() in bench/run.py against a scripted desktop."""
import importlib.util
from pathlib import Path
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('surface_bench_run_tests_weather_base',
                                              ROOT / 'tests/test_bench_run.py')
base = importlib.util.module_from_spec(spec)
spec.loader.exec_module(base)
run, driver = base.run, base.driver

HOME = (700, 40, 286, 344)
SETTINGS = (run.HOURLY_OPEN, run.FONT_SIZE, run.AUTO_SNAP, run.WEATHER_OPEN)
# The returns to Forecast before the round trips: the two leaves, the three
# text sizes and the five frames.
RETURNS = 10


class WeatherDesk(base.Desktop):
    """The scripted desktop with a decode, text sizes, Hourly and presses.

    The decode of a tile lasts ``decode_span`` shell commands after the
    read that first shows it, the next of ``decode_plan`` when that is set;
    a decode left by a tap keeps its job and image for one more read.  A
    frame written for Weather keeps the size of its form, and is ignored
    while auto-snap is on.  The
    view button is 96 columns wide and ends 20 columns from the frame's
    right edge; ``button_at`` moves or resizes it at one text size.  A
    press on it gives /surface/input_timing a new frame with the next of
    ``pixels``, and a release on it switches the view.  The attributes
    named after a fault switch one behaviour to a faulty one.
    """

    def __init__(self):
        super().__init__()
        self.settings.update({run.HOURLY_OPEN: '1', run.FONT_SIZE: '16'})
        # Notes lies clear of each point the check taps.
        self.frames['7'] = (480, 430, 200, 120)
        self.unit = 'C'
        self.decode_span = 3
        self.decode_plan = None
        self.decode_from = None
        self.job_reads = 0
        self.left_in = []
        self.returns = 0
        self.opened_at = None
        self.input_frame = 40
        self.pixels = [614400]
        self.shown = 2880
        self.pressed = False
        self.button_at = {}
        for name in ('no_hold', 'lapse', 'late_fetch', 'stay_grown', 'kept_decode',
                     'late_decode', 'resize_at', 'daily_at', 'stuck_hourly', 'lose_place',
                     'pinned', 'error_at', 'leak', 'flip_unit', 'stale_forecast', 'stale_state',
                     'drift', 'cover_at', 'no_frame', 'sticky', 'no_ask'):
            setattr(self, name, None)
        self.late = []
        nodes = self.board.nodes
        nodes[run.WEATHER_UNIT] = lambda: self.unit + '\n'
        nodes[run.INPUT_TIMING] = lambda: (f'input_frame={self.input_frame} input_us=9000 '
                                           f'present_us=1000 pixels={self.shown}\n')
        for path in (run.HOURLY_OPEN, run.FONT_SIZE):
            nodes[path] = lambda path=path: self.setting(path)
            self.board.on_write[path] = lambda value, path=path: self.set(path, value)
        self.board.on_write['/surface/windows/4/frame'] = self.place

    def place(self, value):
        if self.pinned or self.settings[run.AUTO_SNAP] == '1':
            return
        x, y = (int(part) for part in value.split(',')[:2])
        size = self.frames['4'][2:]
        if self.view == 'forecast':
            size = run.FORECAST_SIZES[self.settings[run.HOURLY_OPEN]]
        self.frames['4'] = (x, y, *size)

    # The Radar
    def settle(self):
        """Finish a decode whose commands have passed, and do what is due."""
        for due in [job for job in self.late if job[0] <= self.clock()]:
            self.late.remove(due)
            due[1]()
        if (self.state == 'decoding'
                and len(self.board.executed) - self.decode_from > self.span):
            self.state, self.jobs = 'ready', 0

    def advance(self):
        self.settle()
        if self.view == 'forecast' and self.job_reads:
            self.job_reads -= 1
            if not self.job_reads and self.kept_decode != 'both':
                self.images, self.jobs = 0, int(self.kept_decode == 'job')
        if self.no_hold or (self.lapse and self.opened_at is not None
                            and self.clock() >= self.opened_at + 0.5):
            self.released.add(run.TILE_TAG)
        if self.no_ask:
            self.asked = True
        super().advance()

    def fetched(self):
        if self.error_at == self.returns:
            self.state = 'error'
            return
        plan = self.decode_plan
        self.span = plan.pop(0) if plan else self.decode_span
        if self.span:
            self.state, self.images, self.jobs = 'decoding', 1, 1
            self.decode_from = len(self.board.executed)
        else:
            super().fetched()

    def toggle(self):
        self.settle()
        was = self.state
        if self.view == 'forecast':
            super().toggle()
            self.opened_at = self.clock()
            return
        self.left_in.append(was)
        placed = self.before
        super().toggle()
        self.returns += 1
        self.heap += self.leak or 0
        if was == 'decoding':
            self.images = self.jobs = 1
            self.job_reads = 1
            if self.late_decode:
                self.late.append((self.clock() + 1.5, self.complete))
        elif was == 'fetching' and self.late_fetch:
            self.late.append((self.clock() + self.late_fetch, self.complete))
        if was == 'fetching' and self.stale_state:
            self.state = 'error'
        if self.stay_grown and was == 'fetching':
            self.frames['4'] = _grown(placed)
        if self.lose_place and placed[:2] != HOME[:2]:
            self.frames['4'] = (HOME[0], HOME[1], *placed[2:])
        if self.drift and self.returns > self.drift:
            x, y, w, h = self.frames['4']
            self.frames['4'] = (x + 1, y, w, h)
        if self.flip_unit and self.returns > RETURNS:
            self.unit = 'F'
        if self.stale_forecast and self.returns > RETURNS:
            self.weather['temp'] = '22'
        if self.cover_at == self.returns:
            self.frames['7'] = (*run._button(HOME), 1, 1)

    def complete(self):
        """A completion that arrives after Radar was left."""
        if run.TILE_TAG in self.released:
            self.state, self.images = 'ready', 1
        else:
            self.late.append((self.clock() + 0.1, self.complete))

    # Settings and geometry
    def apply(self, path, value):
        super().apply(path, value)
        if path == run.HOURLY_OPEN and '4' in self.frames and not self.stuck_hourly:
            x, y, _w, _h = self.frames['4']
            self.frames['4'] = (x, y, *run.FORECAST_SIZES[value])
        if path == run.FONT_SIZE and value == self.resize_at:
            x, y, w, h = self.frames['4']
            self.frames['4'] = (x, y, w, h + 8)
        if path == run.FONT_SIZE:
            self.weather['forecast'] = ('Mon:clear:31/25' if value == self.daily_at
                                        else run.FORECAST['forecast'])

    def button(self):
        x, y, w, _h = self.frames['4']
        size = self.settings[run.FONT_SIZE]
        tab = {'10': 21, '12': 25, '14': 30, '16': 34}[size]
        first, columns = self.button_at.get(size, (115, 96))
        return x + w - first, y + tab + 5 + 11, columns, 30

    def on_button(self, px, py):
        bx, by, bw, bh = self.button()
        return bx <= px < bx + bw and by <= py < by + bh and not self.covered('4', px, py)

    def on_control(self, value):
        verb, _, rest = value.partition('=')
        if verb == 'down' and self.on_button(*(int(v) for v in rest.split(','))):
            self.control.append(value)
            self.pressed = True
            if not self.no_frame:
                self.input_frame += 2
                self.shown = self.pixels.pop(0) if self.pixels else 2880
            return None
        if verb == 'up' and self.pressed:
            self.control.append(value)
            self.pressed = False
            if self.sticky or self.on_button(*(int(v) for v in rest.split(','))):
                self.toggle()
            return None
        return super().on_control(value)


def _grown(frame):
    return run._radar_frame(frame, base.SCREEN)


class WeatherTests(unittest.TestCase):
    TRIPS = 4

    def setUp(self):
        self.d = WeatherDesk()
        patch = mock.patch.object(run, 'ROUND_TRIPS', self.TRIPS)
        patch.start()
        self.addCleanup(patch.stop)

    def go(self):
        with self.d.guard(run.WEATHER_SETTINGS) as guard:
            self.guard = guard
            return run.weather_views(self.d.drv, guard, base.BUNDLE, base.SCREEN)

    def restored(self, hourly='1'):
        d = self.d
        self.assertTrue(self.guard.cleanup_ok, self.guard.problems)
        self.assertEqual(('forecast', None, 0, 0), (d.view, d.armed, d.images, d.jobs))
        self.assertEqual((HOME[0], HOME[1], *run.FORECAST_SIZES[hourly]), d.frames['4'])
        self.assertEqual((hourly, '16', '1', '1'), tuple(d.settings[path] for path in SETTINGS))
        self.assertEqual('Home Town, 1.5, 2.5', d.settings[run.WEATHER_LOCATION])
        self.assertNotIn(run.FIXTURE_PACKAGE, d.installed)
        self.assertFalse(d.pressed)

    def fails(self, text, kind=run.CheckFailed):
        with self.assertRaisesRegex(kind, text) as raised:
            self.go()
        self.assertEqual([], getattr(raised.exception, '__notes__', []))
        self.restored()

    def control(self, verb):
        return [value for value in self.d.control if value.startswith(verb + '=')]

    def writes(self, path):
        return [line.rsplit(' ', 1)[1] for line in self.d.board.executed
                if line.startswith(f'write {path} ')]

    # The whole check
    def test_every_part_passes_and_the_desktop_is_restored(self):
        result = self.go()
        hourly, compact = (286, 344), (286, 252)
        self.assertEqual([
            ('Hourly', HOME, (595, 40, 429, 516)),
            ('Hourly', (12, 250, *hourly), (12, 84, 429, 516)),
            ('Compact', (12, 250, *compact), (12, 222, 429, 378)),
            ('Compact', (734, 330, *compact), (595, 222, 429, 378)),
            ('Compact', (2, 340, *compact), (2, 222, 429, 378))], result['frames'])
        self.assertEqual((1, self.TRIPS, 400000, 400000, 0.0),
                         tuple(result[key] for key in ('decode_met_at_opening', 'round_trips',
                                                       'heap_before', 'heap_after',
                                                       'heap_per_trip')))
        self.assertEqual([614400, 2880, 2880, 2880], result['press_pixels'])
        self.restored()
        d = self.d
        self.assertEqual(['fetching', 'decoding'] + ['ready'] * (8 + self.TRIPS), d.left_in)
        self.assertEqual(['12', '14', '16'], self.writes(run.FONT_SIZE))
        self.assertEqual(['0', '1'], self.writes(run.HOURLY_OPEN))
        self.assertEqual(['0', '1'], self.writes(run.AUTO_SNAP))
        self.assertEqual(['down=964,95'] * 4, self.control('down'))
        self.assertEqual(['up=970,95'] * 4, self.control('up'))

    def test_tile_is_released_once_radar_was_left_in_the_fetch(self):
        self.go()
        control = self.d.control
        self.assertEqual(['fixture=arm:tsb-fixtures', 'tap=919,95', 'tap=957,95',
                          'fixture=release:tile'], control[:4])
        self.assertEqual(1, control.count('fixture=release:tile'))

    def test_compact_widget_of_the_user_is_given_back_compact(self):
        d = self.d
        d.settings[run.HOURLY_OPEN] = '0'
        d.forecast = d.frames['4'] = (HOME[0], HOME[1], 286, 252)
        result = self.go()
        self.assertEqual(('Hourly', HOME, (595, 40, 429, 516)), result['frames'][0])
        self.restored(hourly='0')

    def test_check_needs_the_internet_source_and_weather_at_rest(self):
        self.d.effective = 'cache'
        self.fails('the Weather source is cache')
        self.d = WeatherDesk()
        self.d.images = 1
        with self.assertRaisesRegex(run.CheckFailed, 'Weather is not at rest in Forecast'):
            self.go()

    # Leaving during the fetch
    def test_tile_that_is_not_held_is_named_with_the_package(self):
        self.d.no_hold = True
        self.fails('Radar fetching the held tile: the tile was answered with tile not released: '
                   'the fixture package beside the candidate does not hold it')

    def test_tile_that_is_never_asked_for_fails_at_the_deadline(self):
        self.d.no_ask = True
        self.fails('Radar fetching the held tile: not seen in 30 s')

    def test_radar_error_in_the_fetch_fails_at_once(self):
        self.d.break_tile = True
        self.fails('Radar fetching the held tile: the radar reports an error')

    def test_hold_that_lapses_fails(self):
        self.d.lapse = True
        self.fails('the tile was not held for 1 s: the Radar record reads')

    def test_frame_that_has_not_grown_in_the_fetch_fails(self):
        self.d.break_growth = True
        self.fails(r'^the Forecast frame \(700, 40, 286, 344\) grown by half to '
                   r'\(595, 40, 429, 516\): not seen in 1 s')

    def test_radar_that_cannot_be_left_in_the_fetch_fails(self):
        self.d.break_back = True
        with self.assertRaisesRegex(run.CheckFailed, 'Forecast after leaving Radar during the '
                                    'fetch: not seen in 5 s'):
            self.go()

    def test_status_left_after_the_leave_in_the_fetch_fails(self):
        self.d.stale_state = True
        with self.assertRaisesRegex(run.CheckFailed, 'Forecast after leaving Radar during the '
                                    "fetch: not seen in 5 s; last read .*'state': 'error', "
                                    "'live_images': 0, 'jobs': 0"):
            self.go()

    def test_completion_after_the_leave_in_the_fetch_fails(self):
        for delay in (0.1, 1.9):
            self.d = WeatherDesk()
            self.d.late_fetch = delay
            with self.assertRaisesRegex(run.CheckFailed, 'after leaving Radar during the fetch: '
                                        "the Radar record reads .*'state': 'ready', "
                                        "'live_images': 1"):
                self.go()

    def test_frame_kept_grown_after_the_leave_in_the_fetch_fails(self):
        self.d.stay_grown = True
        self.fails(r'after leaving Radar during the fetch: Weather is at \(595, 40, 429, 516\), '
                   r'\(700, 40, 286, 344\) in Forecast before')

    # Leaving during the decode
    def test_tap_is_sent_on_the_read_that_shows_the_decode(self):
        self.d.decode_span = 1
        self.assertEqual(1, self.go()['decode_met_at_opening'])
        self.assertEqual(['fetching', 'decoding'], self.d.left_in[:2])

    def test_decode_met_at_a_later_opening_is_reported(self):
        self.d.decode_plan = [0, 0, 3]
        self.assertEqual(3, self.go()['decode_met_at_opening'])
        self.assertEqual(['fetching', 'ready', 'ready', 'decoding'], self.d.left_in[:4])

    def test_decode_that_is_never_read_fails_after_five_openings(self):
        self.d.decode_span = 0
        self.fails('the Radar record did not read decoding in 5 openings: no tap was sent '
                   'during a decode')
        self.assertEqual(['fetching'] + ['ready'] * 5, self.d.left_in)

    def test_image_or_job_kept_after_the_leave_in_the_decode_fails(self):
        for kept, read in (('both', "'live_images': 1, 'jobs': 1"),
                           ('job', "'live_images': 0, 'jobs': 1")):
            self.d = WeatherDesk()
            self.d.kept_decode = kept
            with self.assertRaisesRegex(run.CheckFailed, 'Forecast after leaving Radar during '
                                        f'the decode: not seen in 5 s; last read .*{read}'):
                self.go()

    def test_completion_after_the_leave_in_the_decode_fails(self):
        self.d.late_decode = True
        with self.assertRaisesRegex(run.CheckFailed, 'after leaving Radar during the decode: the '
                                    "Radar record reads .*'state': 'ready', 'live_images': 1"):
            self.go()

    def test_radar_error_in_the_decode_opening_fails(self):
        d = self.d
        took = d.fetched

        def fail():
            d.state = 'error'
        d.fetched = lambda: fail() if run.TILE_TAG in d.released and len(d.left_in) == 1 else took()
        self.fails('the radar tile in decoding: the radar reports an error')

    # The text sizes
    def test_frame_that_changes_with_the_text_size_fails(self):
        self.d.resize_at = '14'
        with self.assertRaisesRegex(run.CheckFailed, r'at text size 14: Weather at \(700, 40, 286, '
                                    r'344\): not seen in 1 s; last read \(700, 40, 286, 352\)'):
            self.go()

    def test_button_one_column_wider_on_either_side_fails(self):
        self.d.button_at = {'12': (116, 97)}
        self.fails('at text size 12: a tap at 870,95, one column outside the view button, left '
                   'Forecast')
        self.d = WeatherDesk()
        self.d.button_at = {'16': (115, 97)}
        self.fails('at text size 16: a tap at 967,95, one column outside the view button, left '
                   'Forecast')

    def test_button_one_column_narrower_on_either_side_fails(self):
        self.d.button_at = {'14': (114, 95)}
        self.fails('at text size 14: Radar ready: not seen in 30 s')
        self.d = WeatherDesk()
        self.d.button_at = {'14': (115, 95)}
        self.fails('at text size 14: Forecast with no radar image after the return: not seen in '
                   '5 s')

    def test_radar_error_at_a_text_size_fails_at_once(self):
        self.d.error_at = 2
        self.fails('at text size 12: Radar ready: the radar reports an error')

    def test_last_column_of_the_radar_button_is_looked_at_before_radar_opens(self):
        self.d.board.nodes[run.programs.DESKBAR_FRAME] = '1004,95,1,1\n'
        self.fails('the view button of Weather in Radar would be at 1004,95, under the Deskbar')
        self.assertNotIn('tap=871,95', self.d.control)

    def test_point_beside_the_button_under_a_window_is_not_tapped(self):
        self.d.frames['7'] = (870, 95, 1, 1)
        self.fails('at text size 12: the point 870,95 beside the view button is under Notes')
        self.assertNotIn('tap=870,95', self.d.control)

    def test_daily_forecast_that_changes_with_the_text_size_fails(self):
        self.d.daily_at = '16'
        self.fails("at text size 16: the daily forecast does not read the fixture's")

    def test_image_kept_after_a_round_trip_fails(self):
        d = self.d
        took = d.toggle

        def keep():
            took()
            if d.view == 'forecast' and d.returns == 3:
                d.images = 1
        d.toggle = keep
        with self.assertRaisesRegex(run.CheckFailed, 'at text size 12: Forecast with no radar '
                                    'image after the return: not seen in 5 s'):
            self.go()

    # Hourly, Compact and the edges
    def test_form_that_keeps_its_size_fails(self):
        self.d.stuck_hourly = True
        with self.assertRaisesRegex(run.CheckFailed, r'Compact: a Forecast frame of \(286, 252\): '
                                    'not seen in 1 s'):
            self.go()

    def test_widget_that_does_not_go_where_it_is_placed_fails(self):
        self.d.pinned = True
        self.fails(r'Hourly: Weather placed at \(12, 250, 286, 344\): not seen in 1 s')

    def test_radar_left_over_the_bottom_edge_fails(self):
        self.d.break_low = True
        self.fails(r'Hourly near the bottom edge: the Forecast frame \(12, 250, 286, 344\) grown '
                   r'by half to \(12, 84, 429, 516\): not seen in 1 s')

    def test_place_lost_on_the_return_fails(self):
        self.d.lose_place = True
        self.fails(r'Hourly near the bottom edge: the Forecast frame \(12, 250, 286, 344\) after '
                   'the return: not seen in 1 s')

    def test_radar_is_not_opened_at_an_edge_where_its_button_would_be_covered(self):
        self.d.board.nodes[run.programs.DESKBAR_FRAME] = '957,277,1,1\n'
        self.fails('the view button of Weather in Radar would be at 957,277, under the Deskbar')
        self.assertNotIn('tap=953,385', self.d.control)

    def test_edge_places_follow_the_screen(self):
        self.assertEqual((('1', 'the bottom edge', 12, 250),
                          ('0', 'the right and the bottom edge', 734, 330),
                          ('0', 'the bottom edge at the left', 2, 340)),
                         run._edge_places(base.SCREEN))
        self.assertEqual([(12, 450), (1010, 530), (2, 540)],
                         [place[2:] for place in run._edge_places((1300, 800))])

    # The round trips
    def test_default_is_a_hundred_round_trips(self):
        self.assertEqual(4, run.ROUND_TRIPS)
        mock.patch.stopall()
        self.assertEqual(100, run.ROUND_TRIPS)

    def test_radar_error_in_a_round_trip_names_the_trip(self):
        self.d.error_at = RETURNS + 2
        self.fails('Radar ready in round trip 3 of 4: the radar reports an error')

    def test_round_trip_that_does_not_return_names_the_trip(self):
        d = self.d
        took = d.toggle
        d.toggle = lambda: None if d.view == 'radar' and d.returns == RETURNS + 1 else took()
        with self.assertRaisesRegex(run.CheckFailed, 'Forecast with no radar image after round '
                                    'trip 2 of 4: not seen in 5 s'):
            self.go()

    def test_taps_of_the_round_trips_are_checked_once_before_them(self):
        self.d.cover_at = RETURNS
        self.fails('the view button of Weather at 919,95 is under Notes')
        self.assertEqual(RETURNS, self.d.returns)

    def test_bytes_kept_across_the_round_trips_fail(self):
        self.d.leak = 16385
        with self.assertRaisesRegex(run.CheckFailed, 'heap_live 563850 before and 629390 after 4 '
                                    'round trips: more than 65536 kept for 5 s'):
            self.go()

    def test_bytes_within_the_bound_are_reported_for_each_trip(self):
        self.d.leak = 16384
        result = self.go()
        self.assertEqual((563840, 629376, 16384.0), (result['heap_before'], result['heap_after'],
                                                     result['heap_per_trip']))

    def test_fewer_requests_than_two_for_each_trip_fail(self):
        d = self.d
        took = d.toggle

        def skip():
            if d.view == 'forecast' and d.returns == RETURNS + 2:
                d.served -= 1
            took()
        d.toggle = skip
        self.fails('the fixture answered 7 requests in 4 round trips: an index and a tile are '
                   'asked for in each')

    def test_frame_that_drifts_in_the_round_trips_fails(self):
        self.d.drift = RETURNS
        with self.assertRaisesRegex(run.CheckFailed, r'the Forecast frame \(700, 40, 286, 344\) '
                                    r'after 4 round trips: not seen in 1 s; last read \(704, '):
            self.go()

    def test_unit_lost_in_the_round_trips_fails(self):
        self.d.flip_unit = True
        self.fails(f'{run.WEATHER_UNIT} reads F after the round trips, C before')

    def test_forecast_lost_in_the_round_trips_fails(self):
        self.d.stale_forecast = True
        self.fails('the Forecast of the fixture: not shown in 1 s; temp read otherwise')

    # The press
    def test_whole_widget_repaint_on_each_press_fails(self):
        self.d.pixels = [614400, 98384, 98384, 98384]
        self.fails('a press on the view button repainted 98384 pixels at the least, more than '
                   'the 2880 of the button')

    def test_one_pixel_more_than_the_button_fails(self):
        self.d.pixels = [2880, 2881, 2881, 2881]
        self.fails('repainted 2881 pixels at the least')

    def test_presses_that_share_a_frame_with_another_repaint_are_passed_by_one_that_does_not(self):
        for pixels in ([614400, 50000, 2880, 60000], [614400, 50000, 60000, 2880],
                       [614400, 2880, 50000, 60000]):
            self.d = WeatherDesk()
            self.d.pixels = list(pixels)
            self.assertEqual(pixels, self.go()['press_pixels'])

    def test_press_without_a_frame_fails_and_the_pointer_is_released(self):
        self.d.no_frame = True
        self.fails(r'a frame after the press on the view button at \(964, 95\): not seen in 2 s')
        # Released where it was held, on the button, the press opens Radar,
        # and the deferred return taps it back.
        self.assertEqual(['up=964,95', 'tap=957,95', 'fixture=off'], self.d.control[-3:])

    def test_release_outside_the_button_that_switches_the_view_fails(self):
        self.d.sticky = True
        self.fails(r'a press at \(964, 95\) released at \(970, 95\), outside the view button, '
                   'left Forecast')


class GuardTests(unittest.TestCase):
    def test_release_writes_the_tag_to_the_control_node(self):
        d = WeatherDesk()
        d.installed[run.FIXTURE_PACKAGE] = '00' * 8
        with d.guard(()) as guard:
            guard.arm(run.FIXTURE_PACKAGE)
            guard.release('tile')
            self.assertEqual({'tile'}, d.released)
        self.assertEqual(['fixture=arm:tsb-fixtures', 'fixture=release:tile', 'fixture=off'],
                         d.control)


class SuiteTests(unittest.TestCase):
    def test_workload_weather_runs_before_restore_with_a_hundred_round_trips(self):
        d = WeatherDesk()
        d.settings.update({run.FONT_SIZE: '10', run.HOURLY_OPEN: '0', run.AUTO_SNAP: '0'})
        d.forecast = d.frames['4'] = (HOME[0], HOME[1], 286, 252)
        keys = [key for key, _label in run.CATEGORIES]
        self.assertLess(keys.index('workload-weather'), keys.index('restore'))
        results, clean = run.run(d.drv, d, ['workload-weather'], base.CANDIDATE, base.BUNDLE)
        self.assertEqual([('inventory', 'passed'), ('workload-weather', 'passed')],
                         [(r['key'], r['status']) for r in results])
        self.assertTrue(clean)
        self.assertEqual(100, results[1]['detail']['round_trips'])
        self.assertEqual(RETURNS + 100, d.returns)
        self.assertEqual((HOME[0], HOME[1], 286, 252), d.frames['4'])
        self.assertEqual(('0', '10', '0', '1'), tuple(d.settings[path] for path in SETTINGS))


if __name__ == '__main__':
    unittest.main()
