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

"""Tests of bench/states.py: the scene, the eight states and their comparison."""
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
STRIP, TRASH = [834, 62, 190, 538], [147, 21, 49, 54]
UPDATED = [306, 180, 120, 14]
BUTTON, HIDE = (992, 576), (979, 581)
MENU = (940, 43)
FIXED = {'/surface/theme': 'light', '/surface/font/size': '16',
         '/surface/widgets/weather/hourly_open': '1', '/surface/widgets/auto_snap': '0',
         '/surface/widgets/snap_on_release': '0', '/surface/deskbar/edge': 'right',
         '/surface/deskbar/clock': '0', '/surface/prefs/reduce_motion': '1',
         '/surface/settings/timezone': 'UTC'}
USER = {run.THEME: 'dark', run.FONT_SIZE: '14', run.HOURLY_OPEN: '0',
        states.DESKBAR_EDGE: 'right', states.DESKBAR_CLOCK: '1', states.MOTION: '0',
        states.TIMEZONE: 'Pacific/Honolulu', states.WALLPAPER: '/system/wallpapers/grove.jpg'}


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
    ``capture=hold`` paints the panel from the windows and the settings,
    keeps what was painted in ``shots`` and serves it in pages; the pixels
    under each mask of a state change from one capture to the next, and
    ``spot`` adds one pixel elsewhere.  The attributes named after a fault
    switch one behaviour to a faulty one.
    """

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
        nodes[driver.DesktopGuard.LENS] = '0\n'
        nodes['/surface/launch'] += 'org.tikuos.edit\tdevelopment\tEdit\n'
        for wid in ('4', '5', '7', '9', '30', *map(str, range(20, 26))):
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
        return ('856,21,168,203\n' if self.settings[states.DESKBAR_EDGE] == 'right'
                else '0,560,1024,40\n')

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
            self.pending.append((self.clock() + self.place_lag, wid, (min(x, W - 190), y, w, h)))
        elif not (self.no_park and wid == '5'):
            self.frames[wid] = (min(x, W - 190), y, w, h)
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
        if value != states.EDITOR:
            return super().on_launch(value)
        self.frames['30'], self.titles['30'] = (227, 55, 570, 435), 'Edit'
        self.order.append('30')
        self.focus, self.kb_from = '30', self.clock() + self.kb_delay
        return None

    def close(self, wid):
        self.dirty()
        if wid == '30' and wid in self.frames:
            self.order.remove(wid)
        return super().close(wid)

    # The panel
    def paint(self):
        rows = [bytearray(colour('wallpaper', self.settings[states.WALLPAPER],
                                 self.settings[run.THEME]).to_bytes(2, 'big') * W)
                for _ in range(H)]

        def fill(rect, value):
            x, y, w, h = rect
            x, w = max(x, 0), min(x + w, W) - max(x, 0)
            for row in range(max(y, 0), min(y + h, H)):
                rows[row][2 * x:2 * (x + w)] = value.to_bytes(2, 'big') * w
        self.noise += 1
        self.fit()
        fill((0, 0, W, 21), colour('menu bar', self.titles.get(self.focus)))
        fill(TRASH, colour('trash', self.noise))
        for wid in self.stack():
            if wid in self.minimized or wid in self.hidden:
                continue
            x, y, w, h = self.frames[wid]
            fill((x, y + 24, w, h - 24), colour(self.titles[wid], wid == self.focus,
                                                self.view if wid == '4' else self.photo,
                                                self.state, self.images, self.photo_h))
            if wid == '4' and self.view == 'forecast':
                fill((x + 147, y + 84, 120, 14), colour('updated', self.noise))
            if wid == '4' and self.drag and self.settings[run.SNAP_ON_RELEASE] == '1':
                fill((12, y, 1, 10), colour('guide'))
            if wid == '30':
                fill((x + 36, y + 56, 12, 30), colour('caret', self.noise))
        fill((856, 21, 168, 41), colour('button', self.menu))
        fill(STRIP, colour('strip', self.noise))
        if self.menu:
            fill((648, 62, 186, 450), colour('menu'))
        if self.keyboard():
            fill((0, 400, 834, 200), colour('keys'))
        if self.spot:
            fill((*self.spot, 1, 1), colour('spot'))
        return [bytes(row) for row in rows]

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
            while x < W:
                n = 1
                while n < 255 and x + n < W and row[2 * (x + n):2 * (x + n) + 2] == \
                        row[2 * x:2 * x + 2]:
                    n += 1
                out += f'{n:02x}{row[2 * x:2 * x + 2].hex()}'
                x += n
            self._runs[row] = out
        return f'F{number:03d} {self._runs[row]}\n'

    def page(self):
        if self.panel is None:
            return f'schema=1 held=0 width={W} height={H} front=0 row=0\n'
        text = f'schema=1 held=1 width={W} height={H} front=1 row={self.cursor}\n'
        while self.cursor < H:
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
            if point == MENU:
                self.control.append(value)
                self.menu = not self.menu
                return None
            if point == LAYOUT['empty']:
                self.control.append(value)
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


class RunTests(Case):
    def test_first_run_proposes_a_reference_for_every_state_and_restores_the_desktop(self):
        by = self.go()
        self.assertEqual(['inventory', *KEYS], [result['key'] for result in self.results])
        self.assertEqual('passed', by['inventory']['status'])
        for key in KEYS:
            with self.subTest(key=key):
                detail = by[key]['detail']
                self.assertEqual('failed', by[key]['status'])
                self.assertEqual(f'no reference at {self.refs / BOARD / (key + ".json")}',
                                 detail['reason'])
                self.assertEqual(str(self.out / f'{key}.reference.json'), detail['proposed'])
                record = screens.load_reference(self.out / f'{key}.reference.json')
                picture = screens.unpng((self.out / f'{key}.reference.png').read_bytes())
                self.assertEqual(record['sha256'], screens.digest(picture, record['masks']))
                self.assertEqual(detail['sha256'], record['sha256'])
                self.assertEqual(NAMES, {name: record[name] for name in NAMES})
                self.assertEqual({'proven': False, 'refused': 0, 'network': 'ready'},
                                 {name: detail['offline'][name]
                                  for name in ('proven', 'refused', 'network')})
        self.assertTrue(self.ok)
        self.assertEqual(8, len(self.d.shots))
        self.restored()

    def test_second_board_matches_the_references_of_the_first(self):
        first = self.accept()
        self.d.noise = 50
        self.assertEqual(sorted(f'{key}.{kind}' for key in KEYS for kind in ('json', 'png')),
                         sorted(path.name for path in (self.refs / BOARD).iterdir()))
        by = self.go()
        for key in KEYS:
            with self.subTest(key=key):
                self.assertEqual('passed', by[key]['status'], by[key]['detail'])
                self.assertEqual({'state', 'match', 'sha256', 'offline'}, set(by[key]['detail']))
        # The two boards painted other pixels under every mask.
        self.assertNotEqual(first.last, self.d.last)
        self.assertFalse(self.out.exists())
        self.restored()

    def test_each_state_is_captured_as_it_is_meant_to_show(self):
        self.go()
        shots = dict(zip(KEYS, self.d.shots))
        weather = (159, 96, 286, 344)
        for key in KEYS:
            with self.subTest(key=key):
                shot = shots[key]
                for path, value in FIXED.items():
                    if (key, path) != ('drag', run.SNAP_ON_RELEASE):
                        self.assertEqual(value, shot['settings'][path], path)
                self.assertFalse(shot['drawing'])
                self.assertEqual(LAYOUT['wallpaper'] if key == 'rest' else 'none',
                                 shot['settings'][states.WALLPAPER])
                self.assertEqual(run.LOCATION, shot['settings'][run.WEATHER_LOCATION])
                self.assertEqual(run.FIXTURE_PACKAGE, shot['armed'])
                # The News widget is parked and Notes is off the panel.
                self.assertEqual((834, 96, 362, 537), shot['frames']['5'])
                self.assertNotIn('7', shot['frames'])
                self.assertEqual(key == 'menu', shot['menu'])
                self.assertEqual(key == 'keyboard', shot['keyboard'])
                self.assertEqual(key == 'drag', shot['held'])
        for key in ('rest', 'forecast', 'menu'):
            self.assertEqual((weather, None, ('forecast', 'idle', 0)),
                             (shots[key]['frames']['4'], shots[key]['focus'],
                              shots[key]['radar']), key)
        self.assertEqual(((159, 84, 429, 516), None, ('radar', 'ready', 1)),
                         (shots['radar']['frames']['4'], shots['radar']['focus'],
                          shots['radar']['radar']))
        self.assertEqual(((290, 140, 420, 320), '9', weather),
                         (shots['window']['frames']['9'], shots['window']['focus'],
                          shots['window']['frames']['4']))
        self.assertEqual(((19, 96, 286, 344), '1'),
                         (shots['drag']['frames']['4'],
                          shots['drag']['settings'][run.SNAP_ON_RELEASE]))
        self.assertEqual(((240, 21, 570, 379), '30'),
                         (shots['keyboard']['frames']['30'], shots['keyboard']['focus']))
        reader = next(frame for wid, frame in shots['news']['frames'].items() if wid == '20')
        self.assertEqual(((2, 40, 830, 511), ('ready', 225)), (reader, shots['news']['photo']))

    def test_states_leave_out_the_rectangles_of_what_changes(self):
        self.go()
        caret = [240 + 36, 21 + 56, 12, 30]
        dragged = [19 + 147, 96 + 84, 120, 14]
        want = {'rest': [STRIP, TRASH, UPDATED], 'forecast': [STRIP, TRASH, UPDATED],
                'radar': [STRIP, TRASH], 'window': [STRIP, TRASH],
                'drag': [STRIP, TRASH, dragged], 'menu': [STRIP, TRASH, UPDATED],
                'keyboard': [STRIP, TRASH, caret], 'news': [STRIP, TRASH]}
        for key in KEYS:
            with self.subTest(key=key):
                record = json.loads((self.out / f'{key}.reference.json').read_text())
                self.assertEqual(want[key], record['masks'])
                picture = screens.unpng((self.out / f'{key}.reference.png').read_bytes())
                for x, y, w, h in want[key]:
                    self.assertEqual(states.BLANK.to_bytes(2, 'big') * w,
                                     picture.row(y + h - 1)[2 * x:2 * (x + w)])
        self.assertEqual((STRIP, TRASH), (list(LAYOUT['strip']), list(LAYOUT['trash'])))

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
        for point in ((834, 62), (1023, 599), (147, 21), (195, 74), (306, 180), (425, 193)):
            with self.subTest(point=point):
                self.d = ScreenDesk()
                self.d.spot = point
                self.assertEqual('passed', self.go('forecast')['forecast']['status'])
        for point in ((833, 62), (834, 61), (146, 21), (196, 74), (305, 180), (426, 193),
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
                          'keyboard', 'news'], [key for key, _label in states.CATEGORIES])
        self.assertEqual(('tikusurface-screens', 'rest'), (states.SUITE, states.PICTURED))
        self.assertEqual(
            ['The board is the candidate', 'The desktop at rest on its wallpaper',
             'Forecast in Hourly', 'Radar with its tile', 'A program window over Weather',
             'Weather held mid-drag with a snap guide', 'The Deskbar menu', 'The touch keyboard',
             'News after the delayed photo'], [label for _key, label in states.CATEGORIES])
        self.assertEqual(
            {'wallpaper': '/system/wallpapers/dune.jpg', 'deskbar': (856, 21, 168),
             'strip': (834, 62, 190, 538), 'trash': (147, 21, 49, 54), 'empty': (700, 560),
             'weather': (159, 96), 'updated': (147, 84, 120, 14), 'program': (290, 140),
             'reader': (2, 40), 'editor': (240, 21, 570, 379), 'caret': (36, 56, 12, 30)},
            states.LAYOUTS['p4x_function_ev'])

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
