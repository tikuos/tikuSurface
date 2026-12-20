#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# test_bench_snap.py - Tests for the drags under the snap settings
#
# Runs snap_drags() of bench/run.py against the scripted desktop of
# test_bench_programs.py with a second widget, an arrangement for
# auto-snap and alignment at a release.
#
# SPDX-License-Identifier: Apache-2.0

"""Tests of snap_drags() in bench/run.py against a scripted desktop."""
import importlib.util
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('surface_bench_programs_tests_base',
                                              ROOT / 'tests/test_bench_programs.py')
progs = importlib.util.module_from_spec(spec)
spec.loader.exec_module(progs)
base, run, driver, programs = progs.base, progs.run, progs.driver, progs.programs

SCREEN = (1024, 600)
WEATHER = (12, 33, 286, 344)
NEWS = (76, 51, 362, 537)
NOTES = (402, 366, 460, 300)
PAIRS = ['auto_snap=0 snap_on_release=0', 'auto_snap=0 snap_on_release=1',
         'auto_snap=1 snap_on_release=0', 'auto_snap=1 snap_on_release=1']


def overlap(a, b):
    return a[0] < b[0] + b[2] and b[0] < a[0] + a[2] and a[1] < b[1] + b[3] and b[1] < a[1] + a[3]


class SnapDesk(progs.Desk):
    """The scripted desktop with the News widget and the two snap rules.

    Weather is window 4, News window 5 and both are widgets; Notes, window
    7, is a program.  A press takes the topmost widget at its point, and a
    move puts that widget where the pointer's displacement says.  At a
    release with snap on release on, each axis of the widget goes to the
    nearest alignment within 11 pixels: the left margin at 12, and another
    widget's left edge, centre, top, or 12 pixels past its right edge.
    With auto-snap on, widgets that overlap are arranged 0.5 s later, the
    tallest first from 98,41 with 12 pixels between them; turning it on
    arranges them at once.  The attributes named ``snap_*`` switch one
    behaviour to a faulty one; with ``snap_slow`` a release takes effect
    0.9 s later.
    """

    def __init__(self):
        super().__init__()
        self.forecast = WEATHER
        self.frames = {'4': WEATHER, '5': NEWS, '7': NOTES}
        self.titles['5'] = 'News'
        self.order = ['4', '5', '7']
        self.widgets = {'4', '5', '12'}
        self.settings.update({run.AUTO_SNAP: '0', run.SNAP_ON_RELEASE: '1'})
        self.grab = None
        self.arrange_at = None
        self.reads = 0
        for name in ('always', 'never', 'far', 'stay', 'back', 'nudge', 'messy', 'cling',
                     'restless', 'grow', 'late', 'slow', 'jump'):
            setattr(self, 'snap_' + name, False)
        self.later = []
        self.board.on_write['/surface/windows/5/frame'] = lambda value: self.place('5', value)
        self.board.on_write['/surface/windows/4/frame'] = lambda value: self.place('4', value)

    def shown(self):
        return [wid for wid in self.order if wid in self.frames and wid in self.widgets]

    def crowded(self):
        shown = self.shown()
        return any(overlap(self.frames[a], self.frames[b])
                   for n, a in enumerate(shown) for b in shown[n + 1:])

    def arrange(self):
        x = 98
        for wid in sorted(self.shown(), key=lambda wid: -self.frames[wid][3]):
            w, h = self.frames[wid][2:]
            self.frames[wid] = (x, 41, w, h)
            x += w + 12

    def watch(self):
        """Arrange the widgets later when auto-snap is on and two overlap."""
        if self.settings[run.AUTO_SNAP] == '1' and self.crowded() and not self.snap_cling:
            self.arrange_at = self.clock() + (5.0 if self.snap_late else 0.5)

    def windows(self):
        for due in [job for job in self.later if job[0] <= self.clock()]:
            self.later.remove(due)
            due[1]()
        if self.arrange_at is not None and self.clock() >= self.arrange_at:
            self.arrange_at = None
            self.arrange()
        self.reads += 1
        if self.snap_restless and '5' in self.frames:
            x, y, w, h = self.frames['5']
            self.frames['5'] = (x, 51 + self.reads % 7, w, h)
        return super().windows()

    def place(self, wid, value):
        result = super().place(wid, value)
        self.watch()
        return result

    def apply(self, path, value):
        super().apply(path, value)
        if path == run.AUTO_SNAP and value == '1' and not self.snap_messy:
            self.arrange()

    def align(self, wid):
        x, y, w, h = self.frames[wid]
        xs, ys = [12], []
        for other in self.shown():
            if other != wid:
                ox, oy, ow, _oh = self.frames[other]
                xs += [ox, ox + (ow - w) // 2, ox + ow + 12]
                ys.append(oy)
        near_x = min(xs, key=lambda c: abs(c - x))
        near_y = min(ys, key=lambda c: abs(c - y)) if ys else y
        reach = 40 if self.snap_far else 11
        self.frames[wid] = (near_x if abs(near_x - x) <= reach else x,
                            near_y if abs(near_y - y) <= 11 else y,
                            w + 2 * self.snap_grow, h)

    def on_control(self, value):
        verb, _, rest = value.partition('=')
        if verb not in ('down', 'move', 'up'):
            return super().on_control(value)
        self.control.append(value)
        px, py = (int(v) for v in rest.split(','))
        if verb == 'down':
            wid = self.top(px, py)
            if wid in self.widgets:
                self.grab = (wid, px, py, self.frames[wid])
        elif verb == 'move' and self.grab and not self.snap_stay:
            wid, sx, sy, (x, y, w, h) = self.grab
            if not (self.snap_jump and abs(px - sx) > 60):
                self.frames[wid] = (x + px - sx, y + py - sy, w, h)
            self.watch()
        elif verb == 'up' and self.grab:
            wid, sx, sy, frame = self.grab
            self.grab = None
            if self.snap_jump:
                self.frames[wid] = (frame[0] + px - sx, frame[1] + py - sy, *frame[2:])
            if self.snap_slow:
                self.later.append((self.clock() + 0.9, lambda: self.release(wid, px - sx, frame)))
            else:
                self.release(wid, px - sx, frame)
        return None

    def release(self, wid, dx, frame):
        """What the release of ``wid`` does, ``dx`` from its press at ``frame``."""
        far = abs(dx) > 60
        if self.snap_back and far:
            self.frames[wid] = frame
        elif self.snap_nudge and far:
            x, y, w, h = self.frames[wid]
            self.frames[wid] = (x + self.snap_nudge[0], y + self.snap_nudge[1], w, h)
        elif (self.settings[run.SNAP_ON_RELEASE] == '1' or self.snap_always) \
                and not self.snap_never:
            self.align(wid)
        self.watch()


class SnapTests(unittest.TestCase):
    def setUp(self):
        self.d = SnapDesk()

    def go(self):
        with self.d.guard(run.SNAP_SETTINGS) as guard:
            self.guard = guard
            return run.snap_drags(self.d.drv, guard, SCREEN)

    def fails(self, text, **frames):
        with self.assertRaisesRegex(run.CheckFailed, text):
            self.go()
        self.restored(**frames)

    def restored(self, news=NEWS, notes=NOTES):
        self.assertTrue(self.guard.cleanup_ok, self.guard.problems)
        self.assertEqual({'4': WEATHER, '5': news, '7': notes}, self.d.frames)
        self.assertEqual(('0', '1', '0'), (self.d.settings[run.AUTO_SNAP],
                                           self.d.settings[run.SNAP_ON_RELEASE],
                                           self.d.settings[programs.CLOCK_OPEN]))

    def test_each_pair_of_settings_is_dragged_and_the_desktop_restored(self):
        seen = self.go()
        self.assertEqual(PAIRS, list(seen))
        self.assertEqual({'short': [(19, 33, 286, 344), (19, 33, 286, 344)],
                          'long': [(116, 81), (116, 81, 286, 344)]}, seen[PAIRS[0]])
        self.assertEqual({'short': [(19, 81, 286, 344), (12, 81, 286, 344)],
                          'long': [(116, 81), (114, 81, 286, 344)]}, seen[PAIRS[1]])
        self.assertEqual({'short': [(479, 48, 286, 344), (479, 48, 286, 344)],
                          'long': [(138, 71), (472, 41, 286, 344)]}, seen[PAIRS[2]])
        self.assertEqual({'short': [(479, 48, 286, 344), (472, 41, 286, 344)],
                          'long': [(138, 71), (472, 41, 286, 344)]}, seen[PAIRS[3]])
        self.restored()

    def test_press_is_on_a_point_of_weather_that_nothing_covers(self):
        # Notes covers the column 20 pixels into Weather at 59,33: the
        # press is 8 pixels in.  At 19,33 that column is clear.
        notes = (70, 0, 20, 600)
        self.d.frames['7'] = notes
        with self.d.guard(run.SNAP_SETTINGS) as guard:
            run.snap_drags(self.d.drv, guard, SCREEN)
        self.assertEqual(['down=67,205', 'move=53,205', 'move=40,205', 'move=27,205', 'up=27,205'],
                         self.d.control[:5])
        self.assertEqual(['down=39,205', 'move=71,221', 'move=103,237', 'move=136,253',
                          'up=136,253'], self.d.control[5:10])

    def test_weather_is_put_above_the_other_widgets_and_the_order_restored(self):
        self.assertEqual(['4', '5', '7'], self.d.stack())
        seen = self.go()
        # News lay above Weather: the column 20 pixels in is pressed all the same.
        self.assertEqual('down=79,205', self.d.control[0])
        self.assertEqual(PAIRS, list(seen))
        self.assertEqual(['4', '5', '7'], self.d.stack())

    def test_auto_snap_is_turned_off_before_the_frames_are_restored(self):
        self.go()
        done = self.d.board.executed
        off = max(n for n, line in enumerate(done) if line == f'write {run.AUTO_SNAP} 0')
        back = max(n for n, line in enumerate(done)
                   if line == 'write /surface/windows/5/frame ' + ','.join(map(str, NEWS)))
        self.assertLess(off, back)

    def test_widget_that_does_not_follow_the_pointer_fails(self):
        self.d.snap_stay = True
        self.fails(r'auto_snap=0 snap_on_release=0: Weather held at \(19, 33, 286, 344\): not '
                   r'seen in 1 s; last read \(59, 33, 286, 344\)')

    def test_alignment_with_snap_on_release_off_fails(self):
        self.d.snap_always = True
        self.fails(r'auto_snap=0 snap_on_release=0: Weather held at \(19, 33, 286, 344\) rests at '
                   r'\(12, 33, 286, 344\) with snap on release off')

    def test_no_alignment_with_snap_on_release_on_fails(self):
        self.d.snap_never = True
        self.fails(r'auto_snap=0 snap_on_release=1: Weather held at \(19, 81, 286, 344\) rests at '
                   r'\(19, 81, 286, 344\) with snap on release on; a move of 1 to 11')

    def test_alignment_from_further_than_the_reach_fails(self):
        self.d.snap_far = True
        # An upright Deskbar 20 wide at the left edge puts the left margin
        # at 32; the desktop aligns Weather to 12 from 27 pixels off.
        self.d.board.nodes[programs.DESKBAR_FRAME] = '0,21,20,203\n'
        self.fails(r'auto_snap=0 snap_on_release=1: Weather held at \(39, 81, 286, 344\) rests at '
                   r'\(12, 81, 286, 344\) with snap on release on')

    def test_alignment_that_changes_the_size_fails(self):
        self.d.snap_grow = True
        self.fails(r'auto_snap=0 snap_on_release=1: Weather held at \(19, 81, 286, 344\) rests at '
                   r'\(12, 81, 288, 344\) with snap on release on')

    def test_widget_sent_back_from_another_with_auto_snap_off_fails(self):
        self.d.snap_back = True
        self.fails(r'auto_snap=0 snap_on_release=0: Weather released at \(116, 81\) over widget 5 '
                   r'rests at \(19, 33, 286, 344\) with auto-snap off')

    def test_widget_moved_at_a_release_with_both_settings_off_fails(self):
        for nudge, rest in (((2, 0), '118, 81'), ((0, -1), '116, 80')):
            self.d = SnapDesk()
            self.d.snap_nudge = nudge
            self.fails(r'auto_snap=0 snap_on_release=0: Weather released at \(116, 81\) over '
                       rf'widget 5 rests at \({rest}, 286, 344\) with auto-snap off')

    def test_widget_moved_further_than_the_reach_from_another_fails(self):
        # With snap on release off the widget rests where held; with it on,
        # 12 pixels from there is one too many on either axis.
        for nudge, rest in (((12, 0), '128, 81'), ((0, 12), '116, 93')):
            self.d = SnapDesk()
            self.d.snap_nudge = nudge
            self.d.settings[run.SNAP_ON_RELEASE] = '0'
            with self.assertRaisesRegex(run.CheckFailed, 'auto_snap=0 snap_on_release=0'):
                self.go()
            self.d = SnapDesk()
            self.d.snap_nudge = nudge
            pairs = run.SNAP_PAIRS
            run.SNAP_PAIRS = (('0', '1'),)
            try:
                self.fails(r'auto_snap=0 snap_on_release=1: Weather released at \(116, 81\) over '
                           rf'widget 5 rests at \({rest}, 286, 344\) with auto-snap off')
            finally:
                run.SNAP_PAIRS = pairs

    def test_widget_within_the_reach_of_its_release_over_another_passes(self):
        pairs = run.SNAP_PAIRS
        run.SNAP_PAIRS = (('0', '1'),)
        try:
            for nudge in ((11, 0), (0, -11)):
                self.d = SnapDesk()
                self.d.snap_nudge = nudge
                self.go()
        finally:
            run.SNAP_PAIRS = pairs

    def test_move_that_shows_late_after_a_release_is_seen(self):
        self.d.snap_always = self.d.snap_slow = True
        self.fails(r'auto_snap=0 snap_on_release=0: Weather held at \(19, 33, 286, 344\) rests at '
                   r'\(12, 33, 286, 344\) with snap on release off')
        self.d = SnapDesk()
        self.d.snap_back = self.d.snap_slow = True
        self.fails(r'auto_snap=0 snap_on_release=0: Weather released at \(116, 81\) over widget 5 '
                   r'rests at \(19, 33, 286, 344\) with auto-snap off')

    def test_widget_that_jumps_to_its_place_at_the_release_fails(self):
        self.d.snap_jump = True
        self.fails(r'auto_snap=0 snap_on_release=0: Weather held at \(116, 81\) over widget 5: not '
                   'seen in 1 s')

    def test_overlap_left_when_auto_snap_is_turned_on_fails(self):
        self.d.snap_messy = self.d.snap_cling = True
        self.fails('auto_snap=1 snap_on_release=0: no two widgets overlapping with auto-snap on: '
                   'not seen in 3 s')

    def test_overlap_left_after_a_release_with_auto_snap_on_fails(self):
        self.d.snap_cling = True
        self.fails('auto_snap=1 snap_on_release=0: after Weather was released over widget 5: no '
                   'two widgets overlapping with auto-snap on: not seen in 3 s')

    def test_arrangement_later_than_the_settle_time_fails(self):
        self.d.snap_late = True
        self.fails('auto_snap=1 snap_on_release=0: after Weather was released over widget 5: no '
                   'two widgets overlapping')

    def test_widgets_that_keep_moving_fail(self):
        self.d.snap_restless = True
        with self.assertRaisesRegex(run.CheckFailed, 'the widgets still move 3 s on'):
            self.go()

    def test_clock_is_opened_as_the_second_widget_and_closed_again(self):
        self.d.frames.pop('5')
        self.d.order.remove('5')
        with self.d.guard(run.SNAP_SETTINGS) as guard:
            seen = run.snap_drags(self.d.drv, guard, SCREEN)
        # The Clock at 772,41 leaves no room to its right: Weather's right
        # edge goes 40 pixels into it.
        self.assertEqual([(526, 71), (526, 71, 286, 344)], seen[PAIRS[0]]['long'])
        self.assertTrue(guard.cleanup_ok, guard.problems)
        self.assertEqual({'4': WEATHER, '7': NOTES}, self.d.frames)
        self.assertEqual('0', self.d.settings[programs.CLOCK_OPEN])

    def test_clock_that_does_not_open_fails(self):
        self.d.frames.pop('5')
        self.d.order.remove('5')
        self.d.apply = lambda path, value: self.d.settings.__setitem__(path, value)
        with self.assertRaisesRegex(run.CheckFailed, 'a second widget after the Clock was opened'):
            self.go()

    def test_weather_with_no_clear_point_fails(self):
        self.d.frames['7'] = (0, 0, 1024, 600)
        self.fails(r'no point of widget 4 at \(59, 33, 286, 344\) is clear of the windows '
                   r'above it and the Deskbar for a drag by \(-40, 0\)', notes=(0, 0, 1024, 600))


class HelperTests(unittest.TestCase):
    def setUp(self):
        self.d = SnapDesk()

    def test_left_margin_is_past_an_upright_deskbar_in_the_left_half(self):
        nodes = self.d.board.nodes
        self.assertEqual(12, run._left_margin(self.d.drv, SCREEN))
        nodes[programs.DESKBAR_FRAME] = '100,21,0,203\n'
        self.assertEqual(12, run._left_margin(self.d.drv, SCREEN))
        nodes[programs.DESKBAR_FRAME] = '0,21,168,203\n'
        self.assertEqual(180, run._left_margin(self.d.drv, SCREEN))
        nodes[programs.DESKBAR_FRAME] = '512,21,168,203\n'
        self.assertEqual(692, run._left_margin(self.d.drv, SCREEN))
        for frame in ('513,21,168,203', '0,21,203,168', '0,21,203,203', '0,0,0,0'):
            nodes[programs.DESKBAR_FRAME] = frame + '\n'
            self.assertEqual(12, run._left_margin(self.d.drv, SCREEN), frame)

    def test_place_over_stays_on_the_screen(self):
        size = (286, 344)
        self.assertEqual((116, 81), run._place_over(size, NEWS, SCREEN))
        self.assertEqual((738, 81), run._place_over(size, (698, 51, 300, 300), SCREEN))
        self.assertEqual((453, 81), run._place_over(size, (699, 51, 300, 300), SCREEN))
        self.assertEqual((116, 256), run._place_over(size, (76, 226, 300, 300), SCREEN))
        self.assertEqual((116, 32), run._place_over(size, (76, 346, 300, 200), SCREEN))
        self.assertEqual((116, 2 + 30), run._place_over(size, (76, 2, 300, 200), SCREEN))
        with self.assertRaisesRegex(run.CheckFailed, 'no place on the screen'):
            run._place_over(size, (76, 1, 300, 200), SCREEN)
        with self.assertRaisesRegex(run.CheckFailed, 'no place on the screen'):
            run._place_over((286, 569), (76, 100, 300, 200), SCREEN)
        self.assertEqual((0, 81), run._place_over(size, (246, 51, 300, 300), (300, 600)))
        with self.assertRaisesRegex(run.CheckFailed, 'no place on the screen'):
            run._place_over(size, (245, 51, 300, 300), (300, 600))

    def test_press_point_keeps_the_end_of_the_drag_on_the_screen(self):
        drv = self.d.drv
        self.assertEqual((32, 205), run._press_point(drv, '4', (0, 0), SCREEN))
        self.assertEqual((32, 205), run._press_point(drv, '4', (-32, 394), SCREEN))
        self.assertEqual((72, 205), run._press_point(drv, '4', (-33, 0), SCREEN))
        self.assertEqual((32, 93), run._press_point(drv, '4', (0, 395), SCREEN))
        self.assertEqual((32, 205), run._press_point(drv, '4', (991, 0), SCREEN))
        self.assertEqual((20, 205), run._press_point(drv, '4', (992, 0), SCREEN))
        self.assertEqual((20, 205), run._press_point(drv, '4', (1003, 0), SCREEN))
        with self.assertRaisesRegex(run.CheckFailed, 'no point of widget 4'):
            run._press_point(drv, '4', (1004, 0), SCREEN)

    def test_press_point_is_inside_the_widget_and_clear_of_hidden_windows_only(self):
        d, drv = self.d, self.d.drv
        d.frames['4'] = (12, 33, 60, 100)
        self.assertEqual((32, 93), run._press_point(drv, '4', (0, 0), SCREEN))
        # Notes covers the two columns the widget is wide enough for.
        d.frames['7'] = (0, 0, 50, 600)
        with self.assertRaisesRegex(run.CheckFailed, 'no point of widget 4'):
            run._press_point(drv, '4', (0, 0), SCREEN)
        d.frames['7'] = NOTES
        d.frames['4'] = (840, 33, 286, 344)
        # The Deskbar covers the rows above 224 from column 856.
        self.assertEqual((860, 333), run._press_point(drv, '4', (0, 0), SCREEN))

    def test_overlapping_names_the_first_pair_and_edges_that_touch_do_not_overlap(self):
        frames = {'4': (0, 0, 10, 10), '5': (10, 0, 10, 10), '6': (0, 10, 10, 10)}
        self.assertIsNone(run._overlapping(frames))
        frames['6'] = (9, 9, 10, 10)
        self.assertEqual(('4', '6'), run._overlapping(frames))
        frames['4'] = (30, 30, 5, 5)
        self.assertEqual(('5', '6'), run._overlapping(frames))


class SuiteTests(unittest.TestCase):
    def test_workload_drag_runs_after_drag_and_before_restore(self):
        d = SnapDesk()
        d.settings[run.SNAP_ON_RELEASE] = '0'
        keys = [key for key, _label in run.CATEGORIES]
        self.assertEqual(['drag', 'workload-drag', 'restore'], keys[-3:])
        results, clean = run.run(d.drv, d, ['workload-drag'], base.CANDIDATE, base.BUNDLE)
        self.assertEqual([('inventory', 'passed'), ('workload-drag', 'passed')],
                         [(r['key'], r['status']) for r in results])
        self.assertTrue(clean)
        self.assertEqual(PAIRS, list(results[1]['detail']))
        self.assertEqual({'4': WEATHER, '5': NEWS, '7': NOTES}, d.frames)
        self.assertEqual(('0', '0'), (d.settings[run.AUTO_SNAP], d.settings[run.SNAP_ON_RELEASE]))


if __name__ == '__main__':
    unittest.main()
