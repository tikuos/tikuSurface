#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# test_bench_run.py - Tests for the checks of a running desktop
#
# Runs bench/run.py against a scripted desktop behind the scripted shell of
# test_bench_driver.py: its identity nodes, the Weather widget with its Radar
# view, the fixture source, a program window and a pointer.
#
# SPDX-License-Identifier: Apache-2.0

"""Tests of bench/run.py against a scripted desktop."""
import hashlib
import importlib
import importlib.util
import json
import re
from pathlib import Path
import struct
import sys
import tempfile
import types
import unittest

ROOT = Path(__file__).resolve().parents[1]
package = types.ModuleType('surface_bench_run_tests')
package.__path__ = [str(ROOT / 'bench')]
sys.modules[package.__name__] = package
run = importlib.import_module(package.__name__ + '.run')
driver = run.driver
spec = importlib.util.spec_from_file_location('surface_bench_driver_tests',
                                              ROOT / 'tests/test_bench_driver.py')
shell = importlib.util.module_from_spec(spec)
spec.loader.exec_module(shell)

SDK = 'ab' * 32
ASSETS = 'cd' * 32
SCREEN = (1024, 600)
BUNDLE = b'TSAPP001' + b'fixture bytes' * 10
BUNDLE_DIGEST = hashlib.sha256(BUNDLE).hexdigest()[:16]
CANDIDATE = {
    'board': 'p4x_function_ev', 'profile': 'desktop-net-packages', 'input_id': '0123456789abcdef',
    'sdk_abi': SDK, 'files': {'assets.bin': ASSETS},
    'packages': {'org.tikuos.edit': {'file': 'editor.tsp', 'sha256': '11' * 32},
                 'org.tikuos.widget.todo': {'file': 'todo.tsp', 'sha256': '22' * 32}},
}


# The Weather source setting, which no check writes.
WEATHER_MODE = '/surface/sync/weather/mode'


class DriverForTests(unittest.TestCase):
    """run.driver_for(): the driver of each board."""

    def test_s31_has_its_save_time_and_a_console_without_the_status_line(self):
        link = object()
        drv = run.driver_for('esp32s31_korvo1', link)
        self.assertIsInstance(drv.link, driver.QuietLink)
        self.assertEqual(4.0, drv.save)

    def test_ek_ra8p1_has_a_console_without_the_status_line_and_no_save_time(self):
        drv = run.driver_for('ra8p1', object())
        self.assertIsInstance(drv.link, driver.QuietLink)
        self.assertEqual(0.0, drv.save)

    def test_p4x_has_the_link_as_given_and_no_save_time(self):
        link = object()
        drv = run.driver_for('p4x_function_ev', link)
        self.assertIs(link, drv.link)
        self.assertEqual(0.0, drv.save)


class Desktop:
    """The nodes bench/run.py reads and writes, behind a scripted shell.

    The Weather widget is window 4 at ``forecast``.  A tap on its view button
    switches the view; Radar becomes ready ``radar_reads`` reads of its record
    later when a fixture package is armed, the source is internet, the
    location is the fixture's and the tile's tag is released: until then the
    index and the tile are asked for and Radar stays fetching.  A return to
    Forecast gives the widget the frame it had before Radar.  The source is internet unless ``effective``
    names another.  A write of ``weather`` to the
    refresh node makes the feed due, unless one of ``refresh_busy`` earlier
    writes is still refused with EBUSY; a write of the mode or the location
    does not.  ``feed_reads`` reads of the city later the feed is answered:
    from the armed fixture for the fixture's location, refused by it for
    another, and from the network with nothing armed, where the first
    ``fetch_fails`` answers are a TCP timeout that leaves the forecast.  While
    a fetch is due the feed's state reads ``fetching``, after one read of
    the state it had when ``stale_state`` is set.  ``stray`` requests of
    other widgets are counted as refused.  The network reads ``net`` with the
    link generation ``link``.  A press on the widget drags it by the
    pointer's displacement; with a snap setting on, the widget's left edge
    goes to a multiple of 16, while it moves for ``auto_snap`` and at the
    release for ``snap_on_release``.  The Desktop shows the widgets, unless
    ``on_desktop`` reads 0.  The attributes named ``break_*`` switch one
    behaviour to a faulty one.
    """

    def __init__(self):
        self.clock = shell.Clock()
        self.board = board = shell.Board(self.clock)
        self.drv = driver.Driver(board, clock=self.clock, sleep=self.clock.sleep, timeout=2.0)
        self.forecast = (700, 40, 286, 344)
        self.frames = {'4': self.forecast, '7': (300, 100, 400, 300)}
        self.titles = {'4': 'Weather', '5': 'News', '7': 'Notes'}
        self.order = ['4', '7']
        self.widgets = {'4', '5'}
        self.focus = '7'
        self.focus_until = 0.0
        self.flipped = False
        self.hidden = set()
        self.minimized = set()
        self.view = 'forecast'
        self.state = 'idle'
        self.images = 0
        self.countdown = 0
        self.radar_reads = 3
        self.armed = None
        self.released = set()
        self.asked = False
        self.jobs = 0
        self.before = None
        self.served = self.refused = 0
        self.stray = 0
        self.net, self.link = 'ready', 8
        self.weather = {'city': 'Home Town', 'temp': '30', 'condition': 'clear',
                        'forecast': 'Mon:clear:31/25'}
        self.feed = {'state': 'ok', 'last_error': ''}
        self.feed_due = None
        self.fetch_fails, self.stale_state, self.stale = 0, False, None
        self.feed_reads = 2
        self.refresh_busy = 0
        self.refreshes = []
        self.heap = 400000
        self.holds = []
        self.setting_lag = 0
        self.queued = []
        self.drag = None
        self.control = []
        self.installed = {'org.tikuos.edit': '11' * 8, 'org.tikuos.widget.todo': '22' * 8}
        self.settings = {WEATHER_MODE: 'inherit', run.WEATHER_LOCATION: 'Home Town, 1.5, 2.5',
                         run.WEATHER_OPEN: '1', run.SNAP_ON_RELEASE: '1', run.AUTO_SNAP: '1',
                         run.ON_DESKTOP: '1'}
        self.effective = None
        self.break_growth = self.break_retain = self.break_back = False
        self.break_jump = self.break_snap = self.break_program = self.break_order = False
        self.break_launch = self.break_image = self.break_flat = False
        self.break_feed = self.break_tile = self.break_low = False
        self.late_snap = self.snap_at = None
        nodes = board.nodes
        nodes.update({
            '/sys/desktop': 'TikuOS 0.06 TikuSurface flash frames=900 ready=1\n',
            '/sys/uptime': '120\n',
            '/surface/build': ('schema=1 board=p4x_function_ev profile=desktop-net-packages '
                               f'input_id=0123456789abcdef foundation=07b87b41e0f5 sdk_abi={SDK} '
                               f'assets={ASSETS}\n'),
            '/surface/screen': 'width=1024 height=600 bpp=16 accel=1\n',
            '/surface/display': 'enabled=1 completed=900 errors=0\n',
            '/surface/status': 'running=1 stopping=0 turns=5000\n',
            '/surface/timing': 'frame_us=16000 max_frame_us=21000 frame_count=900\n',
            '/surface/input_timing': 'input_frame=3 input_us=900 present_us=14000 pixels=2880\n',
            '/surface/launch': 'notes\twidgets\tSticky Notes\ncalculator\tutilities\tCalculator\n',
            run.programs.DESKBAR_FRAME: '0,560,1024,40\n',
            '/surface/memory': self.memory, '/surface/windows/list': self.windows,
            '/surface/packages': self.packages, run.RADAR: self.radar, run.FIXTURE: self.fixture,
            '/surface/sync/weather/effective_mode': lambda: self.source() + '\n',
            run.NET_STATE: lambda: self.net + '\n',
            run.NET_GENERATION: lambda: f'{self.link}\n',
        })
        for name in self.weather:
            nodes[f'{run.WEATHER}/{name}'] = lambda name=name: self.weather_node(name)
        for name in self.feed:
            nodes[f'{run.WEATHER_SYNC}/{name}'] = lambda name=name: self.feed_node(name)
        for path in self.settings:
            nodes[path] = lambda path=path: self.setting(path)
            board.on_write[path] = lambda value, path=path: self.set(path, value)
        board.on_write['/surface/control'] = self.on_control
        board.on_write[run.SYNC_REFRESH] = self.on_refresh
        board.on_write['/surface/launch'] = self.on_launch
        for wid in ('4', '5', '7', '9'):
            board.on_write[f'/surface/windows/{wid}/frame'] = (
                lambda value, wid=wid: self.frames.__setitem__(
                    wid, tuple(int(v) for v in value.split(','))))
            board.on_write[f'/surface/windows/{wid}/focused'] = (
                lambda value, wid=wid: self.raise_(wid))
            board.on_write[f'/surface/windows/{wid}/close'] = lambda value, wid=wid: self.close(wid)

    # Nodes
    def source(self):
        return self.effective or 'internet'

    def weather_node(self, name):
        if name == 'city' and self.feed_due is not None:
            self.feed_due -= 1
            if self.feed_due <= 0:
                self.feed_due = None
                self.answer_feed()
        return self.weather[name] + '\n'

    def feed_node(self, name):
        if name == 'state' and self.feed_due is not None:
            stale, self.stale = self.stale, None
            return (stale or 'fetching') + '\n'
        return self.feed[name] + '\n'

    def answer_feed(self):
        city = self.settings[run.WEATHER_LOCATION].split(',')[0]
        if self.break_feed or self.source() != 'internet':
            self.feed = {'state': 'error', 'last_error': 'network offline'}
        elif not self.armed and self.fetch_fails:
            self.fetch_fails -= 1
            self.feed = {'state': 'error', 'last_error': 'tcp timeout'}
        elif not self.armed:
            self.weather = {'city': city, 'temp': '30', 'condition': 'clear',
                            'forecast': 'Mon:clear:31/25'}
            self.feed = {'state': 'ok', 'last_error': ''}
        elif self.settings[run.WEATHER_LOCATION] == run.LOCATION:
            self.weather = dict(run.FORECAST)
            self.feed = {'state': 'ok', 'last_error': ''}
            self.served += 1
        else:
            self.feed = {'state': 'error', 'last_error': 'fixture: no answer for this URL'}
            self.refused += 1

    def memory(self):
        return ('psram=1 tier=2 spare=3 span=4 heap=5 frames=6 stack=100/8192 jobs=50/4096 '
                f'store=7 heap_live={self.heap + 589824 * self.images + self.held()} '
                'scan_gen=9\n')

    def held(self):
        """Bytes another widget holds at this reading: the next of ``holds``."""
        return self.holds.pop(0) if self.holds else 0

    def windows(self):
        if self.snap_at is not None and self.clock() >= self.snap_at:
            x, y, w, h = self.frames['4']
            self.frames['4'] = (x - x % 16, y, w, h)
            self.snap_at = None
        if self.focus in self.widgets and self.clock() >= self.focus_until:
            self.focus = None
        return ''.join(f'{wid}\t{int(wid == self.focus)}\t{int(wid in self.minimized)}'
                       f'\t{",".join(map(str, self.frames[wid]))}'
                       f'\t{int(self.out(wid))}\t{int(wid in self.widgets)}'
                       f'\t{self.titles[wid]}\n' for wid in self.stack()) or '\n'

    def out(self, wid):
        """Whether a window is not shown: a widget outside Widgets mode with
        the widgets on the Desktop turned off is one."""
        return (wid in self.hidden or wid in self.widgets
                and self.settings[run.ON_DESKTOP] == '0'
                and self.settings.get(run.WIDGET_MODE, '0') == '0')

    def stack(self):
        """The open windows lowest first: the widgets, then the programs."""
        shown = [wid for wid in self.order if wid in self.frames]
        kinds = ([wid for wid in shown if wid in self.widgets],
                 [wid for wid in shown if wid not in self.widgets])
        return kinds[1] + kinds[0] if self.flipped else kinds[0] + kinds[1]

    def raise_(self, wid):
        """A focus write: the window goes above the others of its kind, and
        a widget keeps the focus for 3 s."""
        if wid not in self.frames:
            return 'ENOENT'
        self.order.remove(wid)
        self.order.append(wid)
        self.focus, self.focus_until = wid, self.clock() + 3.0
        return None

    def covered(self, wid, px, py):
        """Whether a window above ``wid`` holds the point."""
        stack = self.stack()
        return any(x <= px < x + w and y <= py < y + h
                   for x, y, w, h in (self.frames[o] for o in stack[stack.index(wid) + 1:]
                                      if not self.out(o) and o not in self.minimized))

    def packages(self):
        return ''.join(f'{name}\t9000\t{digest}\t{SDK[:16]}\n'
                       for name, digest in self.installed.items()) or '\n'

    def advance(self):
        """One read of the Radar record further in a fetch."""
        if self.state != 'fetching':
            return
        self.countdown -= 1
        if self.countdown > 0:
            return
        if not (self.armed and self.source() == 'internet' and not self.break_tile
                and self.settings[run.WEATHER_LOCATION] == run.LOCATION):
            self.state = 'error'
            self.refused += 1
            return
        if not self.asked:
            self.asked = True
            self.served += 2
        if run.TILE_TAG in self.released:
            self.fetched()

    def fetched(self):
        """The tile has arrived."""
        self.state = 'ready'
        self.images = int(not self.break_image)

    def radar(self):
        self.advance()
        view = self.view if '4' in self.frames else 'forecast'
        return (f'schema=1 view={view} state={self.state} live_images={self.images} '
                f'jobs={self.jobs} fixture={self.armed or "none"}\n')

    def fixture(self):
        return (f'schema=1 state={"armed" if self.armed else "off"} package={self.armed or "none"} '
                f'served={self.served} refused={self.refused + self.stray} '
                f'released={len(self.released)}\n')

    # Writes
    def setting(self, path):
        """The setting at ``path`` once the writes queued for it are due."""
        for due in [q for q in self.queued if q[0] <= self.clock()]:
            self.queued.remove(due)
            self.apply(due[1], due[2])
        return self.settings[path] + '\n'

    def set(self, path, value):
        """Take a write: at once, or ``setting_lag`` seconds later."""
        if self.setting_lag:
            self.queued.append((self.clock() + self.setting_lag, path, value))
        else:
            self.apply(path, value)

    def apply(self, path, value):
        self.settings[path] = value
        if path == run.WEATHER_OPEN and value == '1' and '4' not in self.frames:
            self.frames['4'] = self.forecast
        elif path == run.WEATHER_OPEN and value == '0':
            self.close('4')

    def on_refresh(self, value):
        self.refreshes.append((value, self.armed, self.settings[run.WEATHER_LOCATION] == run.LOCATION))
        if value != 'weather' or self.source() != 'internet':
            return 'EACCES'
        if self.refresh_busy:
            self.refresh_busy -= 1
            return 'EBUSY'
        self.feed_due = self.feed_reads
        self.stale = self.feed['state'] if self.stale_state else None

    def close(self, wid):
        self.frames.pop(wid, None)
        if wid == self.focus or wid not in self.widgets:
            # A program that closes leaves the focus with the program below.
            self.focus = '7' if '7' in self.frames else None
        if wid == '4':
            self.view, self.state, self.images = 'forecast', 'idle', 0
            self.settings[run.WEATHER_OPEN] = '0'

    def on_launch(self, value):
        if value != 'calculator':
            return 'EINVAL'
        if not self.break_launch:
            self.frames['9'] = (500, 190, 420, 320)
            self.titles['9'] = 'Calculator'
            self.order.append('9')
            self.focus = '9'

    def button(self):
        x, y, w, _h = self.frames['4']
        tab = 27
        return x + 5 + (w - 10) - 110, y + tab + 5 + 11, 96, 30

    def toggle(self):
        x, y, w, h = self.frames['4']
        if self.view == 'forecast':
            self.view, self.state, self.countdown = 'radar', 'fetching', self.radar_reads
            self.asked, self.before = False, self.frames['4']
            grow = (w, h) if self.break_growth else (min(w + w // 2, SCREEN[0]), h + h // 2)
            self.frames['4'] = (min(x, SCREEN[0] - grow[0]),
                                y if self.break_low else min(y, SCREEN[1] - grow[1]), *grow)
        elif not self.break_back:
            self.view, self.state = 'forecast', 'idle'
            self.images = int(self.break_retain)
            self.frames['4'] = self.before

    def on_control(self, value):
        self.control.append(value)
        verb, _, rest = value.partition('=')
        if verb == 'fixture':
            if rest == 'off':
                self.armed = None
                self.released = set()
            elif rest.startswith('release:') and self.armed:
                self.released.add(rest[8:])
            elif rest.startswith('arm:') and rest[4:] in self.installed:
                self.armed, self.served, self.refused = rest[4:], 0, 0
            else:
                return 'EINVAL'
            return None
        px, py = (int(v) for v in rest.split(','))
        if verb == 'tap' and '4' in self.frames:
            bx, by, bw, bh = self.button()
            if bx <= px < bx + bw and by <= py < by + bh and not self.covered('4', px, py):
                self.toggle()
        elif verb == 'down' and '4' in self.frames:
            x, y, w, h = self.frames['4']
            if x <= px < x + w and y <= py < y + h and not self.covered('4', px, py):
                self.drag = (px, py, x, y)
                self.raise_('4')
        elif verb == 'move' and self.drag:
            sx, sy, x, y = self.drag
            dx, dy = px - sx, py - sy
            if self.break_jump:
                dx, dy = run.CHECKPOINTS[-1]
            if self.break_flat:
                dy = 0
            left = x + dx
            if self.settings[run.AUTO_SNAP] == '1':
                left -= left % 16
            self.frames['4'] = (left, y + dy, *self.frames['4'][2:])
            if self.break_program:
                self.frames['9'] = (501, 190, 420, 320)
            self.flipped = self.break_order
        elif verb == 'up' and self.drag:
            self.drag = None
            self.flipped = False
            if self.late_snap is not None:
                self.snap_at = self.clock() + self.late_snap
            if self.break_snap or self.settings[run.SNAP_ON_RELEASE] == '1':
                x, y, w, h = self.frames['4']
                self.frames['4'] = (x - x % 16, y, w, h)
        return None

    # Package channel
    def install(self, data):
        self.installed[run.FIXTURE_PACKAGE] = hashlib.sha256(data).hexdigest()[:16]
        return run.FIXTURE_PACKAGE

    def remove(self, name):
        if self.armed == name:
            raise RuntimeError('package in use')
        del self.installed[name]

    def guard(self, settings=run.RADAR_SETTINGS):
        return driver.DesktopGuard(self.drv, settings=settings, installer=self,
                                   private=run.PRIVATE)


class InventoryTests(unittest.TestCase):
    def setUp(self):
        self.d = Desktop()

    def mismatch(self, text, candidate=CANDIDATE, extra=()):
        with self.assertRaisesRegex(run.Mismatch, text):
            run.inventory(self.d.drv, candidate, extra)

    def test_matching_board_is_the_candidate(self):
        facts = run.inventory(self.d.drv, CANDIDATE)
        self.assertEqual('candidate', facts['identity'])
        self.assertEqual(120, facts['uptime'])
        self.assertEqual(['notes', 'calculator'], facts['launch'])
        self.assertEqual('07b87b41e0f5', facts['build']['foundation'])
        self.assertEqual({'input_frame': '3', 'input_us': '900', 'present_us': '14000',
                          'pixels': '2880'}, facts['input_timing'])

    def test_each_identity_field_is_compared(self):
        for key, value in (('board', 'ek_ra8p1'), ('profile', 'desktop'),
                           ('input_id', 'f' * 16), ('sdk_abi', 'ef' * 32)):
            with self.subTest(key=key):
                self.mismatch(f'^{key}: the board reads .* the candidate has {value}$',
                              {**CANDIDATE, key: value})
        self.mismatch('^assets.bin: the board holds', {**CANDIDATE, 'files': {'assets.bin': '0' * 64}})

    def test_screen_display_and_heap_are_checked(self):
        nodes = self.d.board.nodes
        for path, text, pattern in (
                ('/surface/screen', 'width=800 height=600 bpp=16 accel=1\n', 'screen: 800 x 600'),
                ('/surface/screen', 'width=1024 height=768 bpp=16 accel=1\n', 'screen: 1024 x 768'),
                ('/surface/display', 'enabled=0 completed=9 errors=0\n', 'display: enabled=0'),
                ('/surface/display', 'enabled=1 completed=9 errors=2\n', 'display: .*errors=2'),
                ('/surface/launch', '\n', 'launch: the list is empty'),
                ('/surface/memory', nodes['/surface/memory']().replace('heap_live=400000',
                                                                      'heap_live=0'),
                 'memory: heap_live=0')):
            with self.subTest(text=text):
                saved, nodes[path] = nodes[path], text
                self.mismatch(pattern)
                nodes[path] = saved

    def test_packages_are_the_candidates_with_their_digests(self):
        d = self.d
        d.installed['org.tikuos.widget.todo'] = '33' * 8
        self.mismatch('package org.tikuos.widget.todo: digest 3333333333333333 on the board, '
                      '2222222222222222 in the candidate')
        del d.installed['org.tikuos.widget.todo']
        self.mismatch('package org.tikuos.widget.todo: not installed')
        d.installed.update({'org.tikuos.widget.todo': '22' * 8, 'tsb-fixtures': '44' * 8})
        self.mismatch('package tsb-fixtures: installed and not in the candidate')
        self.assertEqual('candidate', run.inventory(d.drv, CANDIDATE, ('tsb-fixtures',))['identity'])

    def test_package_built_for_another_sdk_is_named(self):
        self.d.board.nodes['/surface/packages'] = (
            f'org.tikuos.edit\t9000\t{"11" * 8}\t{SDK[:16]}\n'
            f'org.tikuos.widget.todo\t9000\t{"22" * 8}\t{"9" * 16}\n')
        self.mismatch('package org.tikuos.widget.todo: built for SDK 9999999999999999')

    def test_older_image_without_a_candidate_is_unknown(self):
        nodes = self.d.board.nodes
        del nodes['/surface/build'], nodes['/surface/packages']
        nodes['/surface/display'] = 'enabled=1 completed=9\n'
        facts = run.inventory(self.d.drv)
        self.assertEqual('unknown', facts['identity'])
        self.assertEqual((None, None, None), (facts['build'], facts['packages'], facts['display']))
        self.assertEqual(1024, facts['screen']['width'])
        with self.assertRaises(driver.ShellError):
            run.inventory(self.d.drv, CANDIDATE)

    def test_matching_board_without_a_candidate_is_still_unknown(self):
        self.assertEqual('unknown', run.inventory(self.d.drv)['identity'])

    def test_desktop_that_is_not_ready_fails(self):
        for line in ('TikuOS 0.06 TikuSurface flash frames=0 ready=0\n',
                     'TikuOS 0.06 TikuSurface ram frames=9 ready=1\n'):
            self.d.board.nodes['/sys/desktop'] = line
            with self.assertRaisesRegex(run.CheckFailed, '/sys/desktop: not seen in 10 s'):
                run.inventory(self.d.drv)


RA8P1 = {**CANDIDATE, 'board': 'ra8p1', 'profile': 'desktop-net-packages-processes',
         'files': {'native.elf': 'ef' * 32, 'main.map': '12' * 32}}
RA8P1_STATUS = ('running=1 stopping=0 turns=3090 frames=14 allocations=0 live_bytes=6774784 '
                'peak_bytes=6774784 last_us=155 max_us=4340 overruns=0 failures=0 app=0\n')


def ra8p1_desktop(made=None):
    """A Desktop, or what ``made()`` returns, whose nodes are the EK-RA8P1's:
    no /sys/desktop, a status record that counts frames and a build record
    without an assets digest."""
    d = (made or Desktop)()
    nodes = d.board.nodes
    del nodes['/sys/desktop']
    nodes['/surface/status'] = RA8P1_STATUS
    nodes['/surface/build'] = (f'schema=1 board=ra8p1 profile={RA8P1["profile"]} '
                               f'input_id={RA8P1["input_id"]} foundation=07b87b41e0f5 '
                               f'sdk_abi={SDK} assets=none\n')
    return d


class Ra8p1InventoryTests(unittest.TestCase):
    def setUp(self):
        self.d = ra8p1_desktop()

    def test_matching_board_is_the_candidate(self):
        facts = run.inventory(self.d.drv, RA8P1)
        self.assertEqual(('candidate', 'none'), (facts['identity'], facts['build']['assets']))
        self.assertEqual(RA8P1_STATUS.strip(), facts['desktop'])

    def test_desktop_is_up_once_it_runs_with_a_frame_presented(self):
        nodes = self.d.board.nodes
        for old, new in (('running=1', 'running=0'), ('stopping=0', 'stopping=1'),
                         ('frames=14', 'frames=0'), ('frames=14', 'frames=')):
            with self.subTest(new=new):
                nodes['/surface/status'] = RA8P1_STATUS.replace(old, new)
                with self.assertRaisesRegex(run.CheckFailed, '/surface/status: not seen in 10 s'):
                    run.inventory(self.d.drv, RA8P1)
        nodes['/surface/status'] = RA8P1_STATUS.replace('frames=14', 'frames=100')
        self.assertEqual('candidate', run.inventory(self.d.drv, RA8P1)['identity'])

    def test_record_with_an_assets_digest_is_not_this_boards(self):
        nodes = self.d.board.nodes
        nodes['/surface/build'] = nodes['/surface/build'].replace('assets=none', 'assets=' + ASSETS)
        with self.assertRaisesRegex(driver.RecordError, 'assets='):
            run.inventory(self.d.drv, RA8P1)

    def test_identity_fields_and_packages_are_compared(self):
        for key, value in (('profile', 'desktop'), ('input_id', 'f' * 16), ('sdk_abi', 'ef' * 32)):
            with self.subTest(key=key), self.assertRaisesRegex(
                    run.Mismatch, f'^{key}: the board reads .* the candidate has {value}$'):
                run.inventory(self.d.drv, {**RA8P1, key: value})
        del self.d.installed['org.tikuos.widget.todo']
        with self.assertRaisesRegex(run.Mismatch, 'package org.tikuos.widget.todo: not installed'):
            run.inventory(self.d.drv, RA8P1)

    def test_board_is_compared_before_a_node_of_one_board_is_read(self):
        """A P4X is not asked for the EK-RA8P1's status record, nor an
        EK-RA8P1 for /sys/desktop."""
        p4x = Desktop()
        with self.assertRaisesRegex(run.Mismatch, '^board: the board reads p4x_function_ev, '
                                    'the candidate has ra8p1$'):
            run.inventory(p4x.drv, RA8P1)
        self.assertEqual(['read /surface/build'], p4x.board.executed)
        with self.assertRaisesRegex(run.Mismatch, '^board: the board reads ra8p1, '
                                    'the candidate has p4x_function_ev$'):
            run.inventory(self.d.drv, CANDIDATE)
        self.assertEqual(['read /surface/build'], self.d.board.executed)
        with self.assertRaisesRegex(run.Mismatch, '^board: no checks for board esp32s31_function_coreboard1$'):
            run.inventory(self.d.drv, board='esp32s31_function_coreboard1')

    def test_named_board_without_a_candidate_is_read_as_that_board(self):
        facts = run.inventory(self.d.drv, board='ra8p1')
        self.assertEqual(('unknown', 'ra8p1'), (facts['identity'], facts['build']['board']))
        with self.assertRaises(driver.ShellError):
            run.inventory(self.d.drv)

    def test_suite_has_the_inventory_check_for_the_board(self):
        self.assertEqual(['inventory', 'input', 'apps', 'drag', 'workload-drag', 'workload-modes'],
                         run.checks('ra8p1'))
        self.assertEqual([key for key, _label in run.CATEGORIES], run.checks('p4x_function_ev'))
        self.assertEqual(run.checks('p4x_function_ev'), run.checks(None))
        self.assertIsNone(run.refusal(['inventory'], RA8P1, None, 'ra8p1'))
        self.assertIsNone(run.refusal(['inventory'], None, None, 'ra8p1'))
        self.assertIsNone(run.refusal(['apps'], RA8P1, None, 'ra8p1'))
        self.assertEqual('apps: a check that changes the desktop needs --target-manifest',
                         run.refusal(['apps'], None, None, 'ra8p1'))
        self.assertIsNone(run.refusal(['drag', 'input', 'workload-drag', 'workload-modes'],
                                      RA8P1, None, 'ra8p1'))
        self.assertEqual('radar, workload-weather, workload-news, restore: not among the checks of '
                         'board ra8p1',
                         run.refusal([key for key, _label in run.CATEGORIES], RA8P1, None, 'ra8p1'))
        self.assertEqual('radar: not among the checks of board ra8p1',
                         run.refusal(['radar'], RA8P1, None))
        self.assertEqual('restore: not among the checks of board ra8p1',
                         run.refusal(['restore'], None, None, 'ra8p1'))
        self.assertEqual('the manifest is for board ra8p1, and the run is for p4x_function_ev',
                         run.refusal(['inventory'], RA8P1, None, 'p4x_function_ev'))
        self.assertEqual('the manifest is for board p4x_function_ev, and the run is for ra8p1',
                         run.refusal(['inventory'], CANDIDATE, None, 'ra8p1'))
        self.assertIsNone(run.refusal(['apps', 'input'], CANDIDATE, None, 'p4x_function_ev'))

    def test_run_takes_the_board_for_an_inventory_without_a_candidate(self):
        results, clean = run.run(self.d.drv, self.d, ['inventory'], board='ra8p1')
        self.assertEqual([('inventory', 'passed', True)],
                         [(r['key'], r['status'], clean) for r in results])
        results, _clean = run.run(self.d.drv, self.d, ['inventory'])
        self.assertEqual('failed', results[0]['status'])

    def test_boot_is_waited_for_through_the_first_heap_scan(self):
        d = self.d
        nodes = d.board.nodes
        memory, reads = nodes['/surface/memory'], []

        def scanning():
            reads.append(d.clock.now)
            return memory().replace('heap_live=400000', 'heap_live=0') if len(reads) < 4 else memory()
        nodes['/surface/memory'] = scanning
        d.board.out += b'88/10:\xe0E\x17h up_ms=1049437 camera=0/0/0\r\n'
        self.assertEqual(400000, run.booted(d.drv, 'ra8p1'))
        self.assertEqual(4, len(reads))
        nodes['/surface/memory'] = lambda: memory().replace('heap_live=400000', 'heap_live=0')
        with self.assertRaisesRegex(run.CheckFailed, '/surface/memory heap_live: not seen in 30 s'):
            run.booted(d.drv, 'ra8p1')
        nodes['/surface/memory'] = memory
        nodes['/surface/status'] = RA8P1_STATUS.replace('frames=14', 'frames=0')
        with self.assertRaisesRegex(run.CheckFailed, '/surface/status: not seen in 5 s'):
            run.booted(d.drv, 'ra8p1', deadline=5.0)
        d.board.silent = True
        with self.assertRaisesRegex(driver.LinkLost, 'resync'):
            run.booted(d.drv, 'ra8p1', deadline=5.0)

    def test_port_must_be_the_console_of_the_named_probe(self):
        ports = [('/dev/ttyACM0', run.SEGGER, '000123456789'), ('/dev/ttyACM1', 0x303a, 'AA:BB'),
                 ('/dev/ttyACM2', run.SEGGER, '000987654321'), ('/dev/ttyACM3', run.SEGGER, 'E2A1')]
        self.assertIsNone(run.probe_refusal('/dev/ttyACM0', '000123456789', ports))
        self.assertIsNone(run.probe_refusal('/dev/ttyACM0', '123456789', ports))
        self.assertIsNone(run.probe_refusal('/dev/ttyACM3', 'E2A1', ports))
        for port, wanted, text in (
                ('/dev/ttyACM0', None, 'set TIKUBENCH_JLINK_SN'),
                ('/dev/ttyACM0', '', 'set TIKUBENCH_JLINK_SN'),
                ('/dev/ttyACM9', '123456789', '/dev/ttyACM9 is not a serial port of this computer'),
                ('/dev/ttyACM1', 'AA:BB', '/dev/ttyACM1 is not a port of a J-Link'),
                ('/dev/ttyACM2', '123456789', '/dev/ttyACM2 belongs to another J-Link'),
                ('/dev/ttyACM0', '1234567890', 'another J-Link'),
                ('/dev/ttyACM3', 'e2a1', 'another J-Link'),
                ('/dev/ttyACM3', '123456789', 'another J-Link')):
            with self.subTest(port=port, wanted=wanted):
                reason = run.probe_refusal(port, wanted, ports)
                self.assertIn(text, reason)
                self.assertNotRegex(reason, '123456789|987654321|E2A1|AA:BB')
        self.assertEqual(('ra8p1',), run.PROBE_CONSOLES)

    def test_console_of_the_board_carries_the_status_line(self):
        self.assertIn('ra8p1', run.STATUS_CONSOLES)
        self.assertNotIn('p4x_function_ev', run.STATUS_CONSOLES)


S31 = {'board': 'esp32s31_korvo1', 'profile': 'desktop', 'input_id': '0123456789abcdef',
       'sdk_abi': None, 'packages': {},
       'files': {'main.bin': 'ef' * 32, 'partition-table.bin': '12' * 32,
                 'main.elf': '34' * 32, 'main.map': '56' * 32}}
S31_STATUS = ('running=1 stopping=0 turns=2275 frames=9 allocations=0 live_bytes=5755264 '
              'peak_bytes=5755264 last_us=551 max_us=22962 overruns=46 failures=0 app=0 '
              'media_unavailable=0\n')


def s31_desktop(made=None):
    """A Desktop, or what ``made()`` returns, whose nodes are the S31
    Korvo-1's: no /sys/desktop and no package list, a status record that
    counts frames, a screen of 800 by 480 and a build record without an SDK
    fingerprint and without an assets digest."""
    d = (made or Desktop)()
    nodes = d.board.nodes
    del nodes['/sys/desktop'], nodes['/surface/packages']
    nodes['/surface/status'] = S31_STATUS
    nodes['/surface/screen'] = 'width=800 height=480 bpp=16 accel=1\n'
    nodes['/surface/build'] = (f'schema=1 board=esp32s31_korvo1 profile=desktop '
                               f'input_id={S31["input_id"]} foundation=07b87b41e0f5 '
                               'sdk_abi=none assets=none\n')
    return d


class S31InventoryTests(unittest.TestCase):
    def setUp(self):
        self.d = s31_desktop()

    def test_matching_board_is_the_candidate_and_has_no_package_list(self):
        facts = run.inventory(self.d.drv, S31)
        self.assertEqual(('candidate', 'none', 'none', {}),
                         (facts['identity'], facts['build']['sdk_abi'], facts['build']['assets'],
                          facts['packages']))
        self.assertEqual(S31_STATUS.strip(), facts['desktop'])
        self.assertEqual(800, facts['screen']['width'])
        self.assertNotIn('read /surface/packages', self.d.board.executed)

    def test_desktop_is_up_once_it_runs_with_a_frame_presented(self):
        self.d.board.nodes['/surface/status'] = S31_STATUS.replace('frames=9', 'frames=0')
        with self.assertRaisesRegex(run.CheckFailed, '/surface/status: not seen in 10 s'):
            run.inventory(self.d.drv, S31)

    def test_sdk_of_the_record_is_the_candidates(self):
        """A candidate without an SDK takes a record that reads none, and a
        candidate with one a record that holds a fingerprint."""
        nodes = self.d.board.nodes
        with self.assertRaisesRegex(driver.RecordError, "sdk_abi='none' is not 64 hex digits"):
            run.inventory(self.d.drv, {**S31, 'sdk_abi': SDK})
        nodes['/surface/build'] = nodes['/surface/build'].replace('sdk_abi=none', 'sdk_abi=' + SDK)
        with self.assertRaisesRegex(driver.RecordError, 'sdk_abi=.* is not one of none'):
            run.inventory(self.d.drv, S31)

    def test_identity_fields_and_the_screen_are_compared(self):
        for key, value in (('profile', 'desktop-net'), ('input_id', 'f' * 16)):
            with self.subTest(key=key), self.assertRaisesRegex(
                    run.Mismatch, f'^{key}: the board reads .* the candidate has {value}$'):
                run.inventory(self.d.drv, {**S31, key: value})
        self.d.board.nodes['/surface/screen'] = 'width=1024 height=600 bpp=16 accel=1\n'
        with self.assertRaisesRegex(run.Mismatch, '^screen: 1024 x 600, 800 x 480 expected$'):
            run.inventory(self.d.drv, S31)

    def test_candidate_that_names_a_package_needs_the_package_list(self):
        named = {**S31, 'sdk_abi': SDK,
                 'packages': {'org.tikuos.edit': {'file': 'editor.tsp', 'sha256': '11' * 32}}}
        nodes = self.d.board.nodes
        nodes['/surface/build'] = nodes['/surface/build'].replace('sdk_abi=none', 'sdk_abi=' + SDK)
        with self.assertRaises(driver.ShellError):
            run.inventory(self.d.drv, named)
        self.assertIn('read /surface/packages', self.d.board.executed)

    def test_board_is_compared_before_a_node_of_one_board_is_read(self):
        p4x = Desktop()
        with self.assertRaisesRegex(run.Mismatch, '^board: the board reads p4x_function_ev, '
                                    'the candidate has esp32s31_korvo1$'):
            run.inventory(p4x.drv, S31)
        self.assertEqual(['read /surface/build'], p4x.board.executed)

    def test_named_board_without_a_candidate_is_read_as_that_board(self):
        facts = run.inventory(self.d.drv, board='esp32s31_korvo1')
        self.assertEqual(('unknown', 'esp32s31_korvo1', 'none', None),
                         (facts['identity'], facts['build']['board'], facts['build']['sdk_abi'],
                          facts['packages']))
        ra8p1 = ra8p1_desktop()
        self.assertEqual(SDK, run.inventory(ra8p1.drv, board='ra8p1')['build']['sdk_abi'])

    def test_suite_has_the_inventory_check_for_the_board(self):
        self.assertEqual('inventory', run.checks('esp32s31_korvo1')[0])
        self.assertIsNone(run.refusal(['inventory'], S31, None, 'esp32s31_korvo1'))
        self.assertIsNone(run.refusal(['inventory'], None, None, 'esp32s31_korvo1'))
        self.assertEqual('radar: not among the checks of board esp32s31_korvo1',
                         run.refusal(['radar'], S31, None, 'esp32s31_korvo1'))
        self.assertEqual('the manifest is for board esp32s31_korvo1, and the run is for ra8p1',
                         run.refusal(['inventory'], S31, None, 'ra8p1'))
        results, clean = run.run(self.d.drv, self.d, ['inventory'], S31)
        self.assertEqual([('inventory', 'passed', True)],
                         [(r['key'], r['status'], clean) for r in results])

    def test_boot_is_waited_for_through_the_first_heap_scan(self):
        nodes = self.d.board.nodes
        memory, reads = nodes['/surface/memory'], []

        def scanning():
            reads.append(1)
            return memory().replace('heap_live=400000', 'heap_live=0') if len(reads) < 3 else memory()
        nodes['/surface/memory'] = scanning
        self.assertEqual(400000, run.booted(self.d.drv, 'esp32s31_korvo1'))
        self.assertEqual(3, len(reads))

    def test_console_carries_the_status_line_and_is_no_probes(self):
        self.assertIn('esp32s31_korvo1', run.STATUS_CONSOLES)
        self.assertNotIn('esp32s31_korvo1', run.PROBE_CONSOLES)
        self.assertEqual((800, 480), run.SCREENS['esp32s31_korvo1'])


class RadarTests(unittest.TestCase):
    def setUp(self):
        self.d = Desktop()

    def trip(self, **kw):
        with self.d.guard() as guard:
            self.guard = guard
            return run.radar_round_trip(self.d.drv, guard, BUNDLE, SCREEN, **kw)

    def fails(self, text, **kw):
        with self.assertRaisesRegex(run.CheckFailed, text) as raised:
            self.trip(**kw)
        self.assertEqual([], getattr(raised.exception, '__notes__', []))
        self.at_rest()
        return raised.exception

    def at_rest(self):
        d = self.d
        self.assertEqual(('forecast', None, 0), (d.view, d.armed, d.images))
        self.assertNotIn(run.FIXTURE_PACKAGE, d.installed)
        self.assertEqual({WEATHER_MODE: 'inherit', run.WEATHER_LOCATION: 'Home Town, 1.5, 2.5',
                          run.WEATHER_OPEN: '1'},
                         {path: d.settings[path] for path in (WEATHER_MODE, *run.RADAR_SETTINGS)})
        self.assertEqual(d.forecast, d.frames['4'])

    def test_round_trip_reads_radar_then_forecast_and_restores(self):
        result = self.trip()
        self.assertEqual({'forecast_frame': (700, 40, 286, 344), 'radar_frame': (595, 40, 429, 516),
                          'heap_before': 400000, 'heap_radar': 989824, 'heap_after': 400000,
                          'refused': 0}, result)
        self.assertEqual(['fixture=arm:tsb-fixtures', 'fixture=release:tile', 'tap=919,95',
                          'tap=957,95', 'fixture=off'], self.d.control)
        self.assertTrue(self.guard.cleanup_ok)
        self.at_rest()

    def test_tile_left_held_keeps_radar_fetching_to_the_deadline(self):
        self.d.on_control = lambda value, took=self.d.on_control: (
            None if value == 'fixture=release:tile' else took(value))
        self.d.board.on_write['/surface/control'] = self.d.on_control
        self.fails("Radar ready on the fixture tile: not seen in 30 s; last read .*'fetching'")

    def taps(self):
        return [value for value in self.d.control if value.startswith('tap=')]

    def focus_writes(self):
        return [line for line in self.d.board.executed
                if line.startswith('write /surface/windows/') and line.endswith('/focused 1')]

    def test_weather_under_another_widget_is_put_above_it_for_the_taps(self):
        d = self.d
        # News lies above Weather and over the view button in both views.
        d.frames['5'] = (600, 20, 420, 560)
        d.order = ['4', '5', '7']
        self.trip()
        self.assertEqual(['tap=919,95', 'tap=957,95'], self.taps())
        self.assertTrue(self.guard.cleanup_ok, self.guard.problems)
        self.assertEqual(['4', '5', '7'], d.stack())
        self.assertEqual(['write /surface/windows/4/focused 1', 'write /surface/windows/5/focused 1',
                          'write /surface/windows/7/focused 1'], self.focus_writes())

    def test_weather_above_the_other_widgets_gets_no_focus_write(self):
        d = self.d
        d.frames['5'] = (600, 20, 420, 560)
        d.order = ['5', '4', '7']
        self.trip()
        self.assertEqual(['tap=919,95', 'tap=957,95'], self.taps())
        self.assertEqual([], self.focus_writes())

    def test_weather_that_does_not_come_above_fails_before_a_tap(self):
        d = self.d
        d.frames['5'] = (600, 20, 420, 560)
        d.order = ['4', '5', '7']
        d.board.on_write['/surface/windows/4/focused'] = lambda value: None
        self.fails('Weather above the other widgets: not seen in 1 s')
        self.assertEqual([], self.taps())

    def test_view_button_under_a_program_or_the_deskbar_is_not_tapped(self):
        self.d.frames['7'] = (919, 95, 1, 1)
        self.fails('the view button of Weather at 919,95 is under Notes')
        self.d.frames['7'] = (300, 100, 400, 300)
        self.d.board.nodes[run.programs.DESKBAR_FRAME] = '919,95,1,1\n'
        self.fails('the view button of Weather at 919,95 is under the Deskbar')
        self.assertEqual([], self.taps())

    def test_window_beside_the_view_button_or_hidden_over_it_leaves_it_clear(self):
        d = self.d
        for frame in ((918, 95, 1, 1), (920, 95, 1, 1), (919, 94, 1, 1), (919, 96, 1, 1)):
            d.frames['7'] = frame
            d.control.clear()
            self.trip()
            self.assertEqual(['tap=919,95', 'tap=957,95'], self.taps(), frame)
        d.frames['7'] = (900, 80, 100, 100)
        for d.hidden, d.minimized in (({'7'}, set()), (set(), {'7'})):
            d.control.clear()
            self.trip()
            self.assertEqual(['tap=919,95', 'tap=957,95'], self.taps())

    def test_radar_is_not_opened_where_its_view_button_would_be_covered(self):
        self.d.frames['7'] = (957, 95, 1, 1)
        self.fails('the view button of Weather in Radar would be at 957,95, under Notes')
        self.d.frames['7'] = (300, 100, 400, 300)
        self.d.board.nodes[run.programs.DESKBAR_FRAME] = '957,95,1,1\n'
        self.fails('the view button of Weather in Radar would be at 957,95, under the Deskbar')
        self.assertEqual([], self.taps())
        self.assertTrue(self.guard.cleanup_ok)

    def test_radar_button_is_looked_for_where_the_screen_edges_move_the_frame(self):
        d = self.d
        # Radar of this frame is 429 x 516 at 595,84: its button is at 957,139.
        d.forecast = d.frames['4'] = (734, 250, 286, 344)
        d.board.nodes[run.programs.DESKBAR_FRAME] = '957,139,1,1\n'
        with self.assertRaisesRegex(run.CheckFailed, 'in Radar would be at 957,139, under the '
                                    'Deskbar'):
            self.trip()
        self.assertEqual([], self.taps())
        d.board.nodes[run.programs.DESKBAR_FRAME] = '957,305,1,1\n'
        self.assertEqual((595, 84, 429, 516), self.trip()['radar_frame'])

    def test_window_that_covers_the_view_button_after_radar_opens_leaves_radar_open(self):
        d = self.d
        opened = d.toggle

        def cover():
            opened()
            d.frames['7'] = (950, 90, 10, 10)
        d.toggle = cover
        with self.assertRaisesRegex(run.CheckFailed, 'at 957,95 is under Notes') as raised:
            self.trip()
        self.assertEqual(['tap=919,95'], self.taps())
        self.assertRegex(raised.exception.__notes__[0], 'return Weather to Forecast: CheckFailed')
        self.assertFalse(self.guard.cleanup_ok)

    def test_radar_frame_keeps_to_the_screen(self):
        for frame, radar in (((12, 33, 286, 344), (12, 33, 429, 516)),
                             ((12, 250, 286, 344), (12, 84, 429, 516)),
                             ((734, 330, 286, 252), (595, 222, 429, 378)),
                             ((595, 222, 286, 252), (595, 222, 429, 378)),
                             ((596, 223, 286, 252), (595, 222, 429, 378)),
                             ((2, 340, 286, 252), (2, 222, 429, 378)),
                             ((-40, 100, 286, 252), (0, 100, 429, 378)),
                             ((0, 0, 800, 500), (0, 0, 1024, 600))):
            self.assertEqual(radar, run._radar_frame(frame, SCREEN), frame)

    def test_closed_widget_is_opened_and_closed_again(self):
        self.d.set(run.WEATHER_OPEN, '0')
        self.trip()
        self.assertNotIn('4', self.d.frames)
        self.assertEqual('0', self.d.settings[run.WEATHER_OPEN])

    def test_widget_not_at_rest_stops_the_check_before_any_write(self):
        self.d.view = 'radar'
        with self.assertRaisesRegex(run.CheckFailed, 'not at rest in Forecast'):
            self.trip()
        self.assertEqual([], self.d.control)

    def test_source_that_is_not_internet_is_named(self):
        self.d.effective = 'agent'
        self.fails('the Weather source is agent')
        self.assertEqual([], self.d.control)
        self.assertEqual([], self.d.refreshes)
        self.assertEqual([], [line for line in self.d.board.executed if line.startswith('write')])

    def test_forecast_is_asked_for_and_awaited_before_the_tap(self):
        self.d.feed_reads = 40
        self.trip()
        # Asked once armed at the fixture's location, and once restored.
        self.assertEqual([('weather', 'tsb-fixtures', True), ('weather', None, False)],
                         self.d.refreshes)

    def test_restored_location_gets_its_own_forecast_back(self):
        self.trip()
        self.assertEqual('Home Town', self.d.weather['city'])
        self.assertTrue(self.guard.cleanup_ok)

    def test_fixture_forecast_left_after_the_restore_is_a_cleanup_problem(self):
        d = self.d
        refresh = d.on_refresh

        def only_while_armed(value):
            return refresh(value) if d.armed else None
        d.board.on_write[run.SYNC_REFRESH] = only_while_armed
        with self.assertRaisesRegex(driver.CleanupError,
                                    "still read the fixture's forecast 30 s after"):
            self.trip()
        self.assertIs(False, self.guard.cleanup_ok)

    def test_fetch_that_fails_after_the_restore_is_asked_for_again(self):
        self.d.fetch_fails, self.d.stale_state, self.d.feed_reads = 2, True, 6
        self.trip()
        self.assertEqual('Home Town', self.d.weather['city'])
        self.assertTrue(self.guard.cleanup_ok)
        self.assertEqual([('weather', None, False)] * 3, self.d.refreshes[1:])
        self.assertEqual(3, run.OWN_FETCHES)

    def test_fetches_that_all_fail_after_the_restore_are_a_cleanup_problem(self):
        self.d.fetch_fails = 3
        with self.assertRaisesRegex(driver.CleanupError,
                                    "still read the fixture's forecast after 3 fetches for the "
                                    'restored location ended in an error, the last: tcp timeout'):
            self.trip()
        self.assertEqual([('weather', None, False)] * 3, self.d.refreshes[1:])
        self.assertIs(False, self.guard.cleanup_ok)

    def test_refresh_refused_while_a_fetch_is_in_flight_is_asked_again(self):
        self.d.refresh_busy = 3
        self.trip()
        self.assertEqual(5, len(self.d.refreshes))

    def test_refresh_refused_for_good_fails(self):
        self.d.refresh_busy = 10 ** 6
        with self.assertRaisesRegex(driver.ShellError, 'EBUSY'):
            self.trip()

    def test_forecast_that_the_fixture_does_not_fill_fails_before_the_tap(self):
        self.d.break_feed = True
        self.fails('the Forecast of the fixture: not shown in 15 s; city, condition, forecast, '
                   'temp read otherwise; /surface/sync/weather: state=error '
                   'last_error=network offline')
        self.assertEqual(['fixture=arm:tsb-fixtures', 'fixture=off'], self.d.control)

    def test_one_forecast_value_that_differs_is_named(self):
        d = self.d
        answer = d.answer_feed

        def warmer():
            answer()
            d.weather['temp'] = '22'
        d.answer_feed = warmer
        self.fails('not shown in 15 s; temp read otherwise; /surface/sync/weather: state=ok')

    def test_feed_asked_for_another_location_is_refused_and_named(self):
        d = self.d
        refresh = d.on_refresh

        def elsewhere(value):
            if d.armed:
                d.settings[run.WEATHER_LOCATION] = 'Else Town, 9, 9'
            return refresh(value)
        d.board.on_write[run.SYNC_REFRESH] = elsewhere
        error = self.fails('last_error=fixture: no answer for this URL')
        self.assertNotRegex(str(error), 'Home|Else')

    def test_location_write_that_does_not_show_is_named_without_its_value(self):
        self.d.board.on_write[run.WEATHER_LOCATION] = lambda value: None
        error = self.fails('/surface/sync/weather/location does not read the value written 2 s '
                           'after the write')
        self.assertNotRegex(str(error), 'Home|Bench')

    def test_setting_that_shows_late_is_waited_for(self):
        d = self.d
        d.setting_lag = 0.7
        run._set(d.drv, run.AUTO_SNAP, '0')
        self.assertEqual('0', d.settings[run.AUTO_SNAP])
        # A setting that reads as wanted is not written.
        run._set(d.drv, run.AUTO_SNAP, '0')
        self.assertEqual(1, sum(line.startswith('write ' + run.AUTO_SNAP)
                                for line in d.board.executed))
        d.setting_lag = 0
        self.trip()

    def test_setting_gets_the_save_time_of_the_board_past_its_deadline(self):
        d = self.d
        d.drv.save = 4.0
        d.setting_lag = 5.0
        run._set(d.drv, run.AUTO_SNAP, '0')
        self.assertEqual('0', d.settings[run.AUTO_SNAP])
        d.setting_lag = 7.0
        with self.assertRaisesRegex(run.CheckFailed, f'^{run.AUTO_SNAP} does not read the value '
                                    'written 6 s after the write$'):
            run._set(d.drv, run.AUTO_SNAP, '1')

    def test_setting_written_after_another_waits_for_both_saves(self):
        d = self.d
        d.drv.save = 4.0
        d.setting_lag = 0.2
        run._set(d.drv, run.AUTO_SNAP, '0')
        d.setting_lag = 9.0
        run._set(d.drv, run.SNAP_ON_RELEASE, '0')
        self.assertEqual('0', d.settings[run.SNAP_ON_RELEASE])

    def test_setting_later_than_its_deadline_fails_without_a_save_time(self):
        d = self.d
        d.setting_lag = 2.5
        with self.assertRaisesRegex(run.CheckFailed, 'written 2 s after the write'):
            run._set(d.drv, run.AUTO_SNAP, '0')

    def test_radar_error_fails_at_once_with_the_fixture_record(self):
        self.d.break_tile = True
        error = self.fails('the radar reports an error; /surface/fixture reads schema=1 '
                           'state=armed package=tsb-fixtures served=1 refused=1')
        self.assertNotIn('not seen', str(error))

    def test_ready_without_an_image_fails_at_the_deadline(self):
        self.d.break_image = True
        self.fails('Radar ready on the fixture tile: not seen in 3 s', deadline=3.0)

    def test_radar_that_never_gets_ready_fails_at_the_deadline(self):
        self.d.radar_reads = 10 ** 6
        self.fails('Radar ready on the fixture tile: not seen in 3 s', deadline=3.0)

    def test_answers_other_than_the_index_and_the_tile_fail(self):
        d = self.d
        radar = d.radar

        def once_more():
            text = radar()
            if d.state == 'ready' and d.served == 3:
                d.served = 4
            return text
        d.board.nodes[run.RADAR] = once_more
        self.fails("'served': 4.*1 answered before the tap")

    def test_tile_answered_alone_fails(self):
        d = self.d
        radar = d.radar

        def tile_only():
            text = radar()
            if d.state == 'ready' and d.served == 3:
                d.served = 2
            return text
        d.board.nodes[run.RADAR] = tile_only
        self.fails("'served': 2.*1 answered before the tap")

    def test_another_package_named_in_the_radar_record_fails(self):
        radar = self.d.radar
        self.d.board.nodes[run.RADAR] = lambda: radar().replace('fixture=tsb-fixtures', 'fixture=other')
        self.fails('fixture=other, tsb-fixtures armed')

    def test_frame_that_does_not_grow_fails(self):
        self.d.break_growth = True
        self.fails(r'grown by half to \(595, 40, 429, 516\): not seen in 1 s')

    def test_frame_that_keeps_its_size_where_radar_does_not_move_it_fails(self):
        d = self.d
        d.forecast = d.frames['4'] = (100, 40, 286, 344)
        d.break_growth = True
        with self.assertRaisesRegex(run.CheckFailed, r'grown by half to \(100, 40, 429, 516\): '
                                    r'not seen in 1 s; last read \(100, 40, 286, 344\)'):
            self.trip()

    def test_radar_frame_left_over_the_screen_edge_fails(self):
        d = self.d
        d.forecast = d.frames['4'] = (700, 250, 286, 344)
        d.break_low = True
        with self.assertRaisesRegex(run.CheckFailed, r'grown by half to \(595, 84, 429, 516\): '
                                    r'not seen in 1 s; last read \(595, 250, 429, 516\)') as raised:
            self.trip()
        self.assertIsNone(raised.exception.check)

    def test_image_kept_after_the_return_fails(self):
        self.d.break_retain = True
        with self.assertRaisesRegex(run.CheckFailed, 'Forecast with no radar image') as raised:
            self.trip()
        self.assertEqual(('Radar frees its image on the return to Forecast', run.RADAR_FREED),
                         (raised.exception.check, raised.exception.check))

    def test_bytes_kept_after_the_return_fail(self):
        d = self.d
        toggle = d.toggle

        def leak():
            toggle()
            if d.view == 'forecast':
                d.heap += run.RADAR_RETAINED_MAX + 1
        d.toggle = leak
        self.fails('heap_live 400000 before and 465537 after the round trip: more than 65536 '
                   'kept for 5 s')
        d.heap = 400000

        def at_the_bound():
            toggle()
            if d.view == 'forecast':
                d.heap += run.RADAR_RETAINED_MAX
        d.toggle = at_the_bound
        self.assertEqual(400000 + run.RADAR_RETAINED_MAX, self.trip()['heap_after'])

    def test_bytes_another_widget_holds_for_a_moment_are_not_kept_bytes(self):
        d = self.d
        # The first reading before the tap, and the first two after the return.
        d.holds = [24608]
        toggle = d.toggle

        def busy_return():
            toggle()
            if d.view == 'forecast':
                d.holds = [103128, 103128]
        d.toggle = busy_return
        result = self.trip()
        self.assertEqual((400000, 400000), (result['heap_before'], result['heap_after']))

    def test_frame_that_does_not_return_fails(self):
        d = self.d
        toggle = d.toggle

        def shifted():
            toggle()
            if d.view == 'forecast':
                d.frames['4'] = (701, 40, 286, 344)
        d.toggle = shifted
        with self.assertRaisesRegex(run.CheckFailed, 'Forecast frame .* after the round trip'):
            self.trip()

    def test_forced_stop_leaves_radar_through_the_guard(self):
        with self.assertRaisesRegex(run.Forced, 'forced failure with Radar open') as raised:
            self.trip(stop_in_radar=True)
        self.assertEqual([], getattr(raised.exception, '__notes__', []))
        self.assertEqual(['fixture=arm:tsb-fixtures', 'fixture=release:tile', 'tap=919,95',
                          'tap=957,95', 'fixture=off'], self.d.control)
        self.at_rest()

    def test_location_on_the_board_stays_out_of_a_failure(self):
        self.d.board.on_write[run.WEATHER_LOCATION] = lambda value: None
        d = self.d
        d.break_back = True
        with self.assertRaises(run.CheckFailed) as raised:
            self.trip()
        text = str(raised.exception) + ' '.join(getattr(raised.exception, '__notes__', []))
        self.assertNotIn('Home', text)


class DragTests(unittest.TestCase):
    def setUp(self):
        self.d = Desktop()

    def drag(self):
        with self.d.guard(run.DRAG_SETTINGS) as guard:
            self.guard = guard
            return run.held_drag(self.d.drv, guard, 'calculator')

    def fails(self, text):
        with self.assertRaisesRegex(run.CheckFailed, text) as raised:
            self.drag()
        self.assertEqual({'4': self.d.forecast, '7': (300, 100, 400, 300)}, self.d.frames)
        self.assertEqual(('1', '1'), (self.d.settings[run.SNAP_ON_RELEASE],
                                      self.d.settings[run.AUTO_SNAP]))
        return raised.exception

    def test_widget_is_held_at_each_checkpoint_and_the_desktop_restored(self):
        result = self.drag()
        self.assertEqual({'program': '9', 'start': (357, 230, 286, 344),
                          'held': [(397, 230, 286, 344), (437, 260, 286, 344),
                                   (477, 290, 286, 344)]}, result)
        self.assertEqual(['down=377,402', 'move=417,402', 'move=457,432', 'move=497,462',
                          'up=497,462'], self.d.control)
        self.assertEqual({'4': self.d.forecast, '7': (300, 100, 400, 300)}, self.d.frames)
        self.assertEqual(('1', '1', '7'), (self.d.settings[run.SNAP_ON_RELEASE],
                                           self.d.settings[run.AUTO_SNAP], self.d.focus))

    def test_weather_under_another_widget_is_put_above_it_for_the_press(self):
        d = self.d
        # News lies above Weather and over the point pressed.
        d.frames['5'] = (300, 380, 200, 100)
        d.order = ['4', '5', '7']
        result = self.drag()
        self.assertEqual((357, 230, 286, 344), result['start'])
        self.assertEqual('down=377,402', d.control[0])
        self.assertTrue(self.guard.cleanup_ok, self.guard.problems)
        self.assertEqual(['4', '5', '7'], d.stack())
        self.assertEqual({'4': d.forecast, '5': (300, 380, 200, 100), '7': (300, 100, 400, 300)},
                         d.frames)

    def test_press_goes_to_the_first_row_no_window_covers(self):
        self.d.frames['7'] = (377, 402, 1, 1)
        result = self.drag()
        self.assertEqual((357, 230, 286, 344), result['start'])
        self.assertEqual('down=377,290', self.d.control[0])
        self.assertTrue(self.guard.cleanup_ok, self.guard.problems)

    def test_press_points_all_under_another_program_fail_before_the_press(self):
        self.d.frames['7'] = (377, 230, 1, 344)
        with self.assertRaisesRegex(
                run.CheckFailed, r'^no point of Weather at \(357, 230, 286, 344\) to press on is '
                r'clear: 377,402 under Notes; 377,290 under Notes; 377,530 under Notes; '
                r'377,350 under Notes; 377,470 under Notes; 377,560 under the Deskbar$'):
            self.drag()
        self.assertEqual([], self.d.control)

    def test_row_below_a_short_widget_is_not_pressed(self):
        d = self.d
        d.forecast = d.frames['4'] = (d.forecast[0], d.forecast[1], 286, 172)
        d.frames['7'] = (377, 230, 1, 172)
        with self.assertRaisesRegex(run.CheckFailed, r'377,402 under its own lower edge; '
                                    r'377,290 under Notes; 377,530 under its own lower edge; '
                                    r'377,350 under Notes; 377,470 under its own lower edge; '
                                    r'377,560 under its own lower edge$'):
            self.drag()
        self.assertEqual([], d.control)

    def test_jump_to_the_end_point_fails_at_the_first_checkpoint(self):
        self.d.break_jump = True
        error = self.fails(r'Weather held near \(397, 230\) at checkpoint 40,0: not seen in 1 s')
        self.assertEqual('Weather follows the pointer during a held drag', error.check)
        self.assertEqual(run.DRAG_FOLLOWS, error.check)

    def test_widget_that_keeps_its_height_on_screen_fails(self):
        self.d.break_flat = True
        self.fails(r'Weather held near \(437, 260\) at checkpoint 80,30: not seen in 1 s')

    def test_program_that_moves_fails(self):
        self.d.break_program = True
        self.fails('calculator moved during the drag')

    def test_widget_that_changes_order_fails(self):
        self.d.break_order = True
        self.fails('Weather changed its order or size at checkpoint 40,0')

    def test_widget_that_moves_after_the_release_fails(self):
        self.d.break_snap = True
        self.fails(r'Weather at \(464, 290, 286, 344\) after the release')

    def test_widget_that_moves_in_the_list_after_the_release_fails(self):
        self.d.late_snap = 0.8
        self.fails(r'Weather at \(464, 290, 286, 344\) after the release')

    def test_launch_without_a_window_fails(self):
        self.d.break_launch = True
        self.fails('one new window for calculator: not seen in 5 s')

    def test_program_that_covers_the_widget_fails_before_the_press(self):
        launch = self.d.on_launch

        def at_the_left_edge(value):
            launch(value)
            self.d.frames['9'] = (10, 120, 420, 320)
        self.d.board.on_write['/surface/launch'] = at_the_left_edge
        self.fails('leaves no free part of Weather')
        self.assertEqual([], self.d.control)

    def test_press_needs_twenty_free_columns_of_the_widget(self):
        launch = self.d.on_launch

        def opened_at(x):
            def launched(value):
                launch(value)
                self.d.frames['9'] = (x, 120, 420, 320)
            return launched
        self.d.board.on_write['/surface/launch'] = opened_at(20)
        with self.assertRaisesRegex(run.CheckFailed, r'calculator at \(20, 120, 420, 320\) leaves no '
                                    r'free part of Weather at \(0, 160, 286, 344\) to press on'):
            self.drag()
        self.assertEqual([], self.d.control)
        self.setUp()
        launch = self.d.on_launch
        self.d.board.on_write['/surface/launch'] = opened_at(21)
        self.assertEqual((0, 160, 286, 344), self.drag()['start'])
        self.assertEqual('down=20,332', self.d.control[0])


class ForcedFailureTests(unittest.TestCase):
    def setUp(self):
        self.d = Desktop()

    def run_it(self):
        return run.forced_failure(self.d.drv, self.d.guard, BUNDLE, SCREEN)

    def test_failure_is_reported_and_the_desktop_reads_as_before(self):
        self.assertEqual(['fixture', 'packages', 'radar', 'settings', 'windows'], self.run_it())
        self.assertEqual(['fixture=arm:tsb-fixtures', 'fixture=release:tile', 'tap=919,95',
                          'tap=957,95', 'fixture=off'], self.d.control)

    def test_radar_left_open_is_a_cleanup_problem(self):
        self.d.break_back = True
        with self.assertRaisesRegex(run.CheckFailed, 'the forced failure left the desktop changed: '
                                    'cleanup: return Weather to Forecast'):
            self.run_it()

    def test_state_that_differs_without_a_cleanup_problem_is_named(self):
        d = self.d
        toggle = d.toggle

        def stale():
            toggle()
            if d.view == 'forecast':
                d.state = 'error'
        d.toggle = stale
        with self.assertRaisesRegex(run.CheckFailed, "these differ: radar; radar: .*'state': 'idle'"
                                    ".* before, .*'state': 'error'.* after"):
            self.run_it()

    def test_round_trip_that_does_not_fail_is_not_a_pass(self):
        d = self.d
        d.radar_reads = 10 ** 6
        with self.assertRaisesRegex(run.CheckFailed, 'Radar ready'):
            self.run_it()
        saved = run.radar_round_trip
        run.radar_round_trip = lambda *a, **kw: None
        try:
            with self.assertRaisesRegex(run.CheckFailed, 'the forced failure was not reported'):
                self.run_it()
        finally:
            run.radar_round_trip = saved


class FixtureFileTests(unittest.TestCase):
    """The committed fixture files against what the Weather feed and the
    radar request."""

    FIXTURES = ROOT / 'bench/fixtures'

    def test_map_names_the_index_and_the_tile_of_the_bench_location(self):
        spec = importlib.util.spec_from_file_location('surface_fixture_package',
                                                      self.FIXTURES / 'package.py')
        packager = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(packager)
        self.assertEqual(run.LOCATION, packager.LOCATION)
        _city, latitude, longitude = run.LOCATION.split(',')
        index = json.loads((self.FIXTURES / 'radar-index.json').read_text())
        self.assertEqual('https://tilecache.rainviewer.com', index['host'])
        frame = index['radar']['past'][0]
        self.assertGreater(frame['time'], 0)
        rows = [line.split('\t') for line in
                (self.FIXTURES / 'fixture-map.tsv').read_text().splitlines()]
        self.assertEqual([
            ['https://api.rainviewer.com/public/weather-maps.json', 'radar-index.json',
             'application/json'],
            [f'https://tilecache.rainviewer.com{frame["path"]}/256/7/{latitude}/{longitude}'
             '/2/1_0.png', 'radar-tile.png', 'image/png', run.TILE_TAG],
            [self.feed_url(latitude, longitude), 'forecast.json', 'application/json'],
            [self.first_news_feed(), 'news-feed.xml', 'application/rss+xml'],
            ['https://www.channelnewsasia.com/tsb/photo.png', 'news-photo.png', 'image/png',
             run.PHOTO_TAG]], rows)
        # The fixture source reads a map of at most 2,048 bytes.
        self.assertLessEqual((self.FIXTURES / 'fixture-map.tsv').stat().st_size, 2048)
        tile = packager.radar_tile()
        # The radar accepts a PNG whose header names 256 x 256.
        self.assertEqual(bytes([137, 80, 78, 71, 13, 10, 26, 10, 0, 0, 0, 13]) + b'IHDR'
                         + bytes([0, 0, 1, 0, 0, 0, 1, 0]), tile[:24])
        self.assertLess(len(tile), 256 * 256 * 4 + 4096)
        manifest = (self.FIXTURES / 'tsb-fixtures.manifest').read_text().splitlines()
        self.assertIn('id=' + run.FIXTURE_PACKAGE, manifest)


    def first_news_feed(self):
        """The URL of the first source in desktop/news.c, which the reader opens on."""
        source = (ROOT / 'desktop/news.c').read_text()
        table = source[source.index('news_builtin_feeds[NEWS_BUILTIN_COUNT] = {'):]
        return re.search(r'\{\s*"[^"]*",\s*"([^"]*)"', table).group(1)

    def feed_url(self, latitude, longitude):
        """The Weather feed's URL as desktop/data_sources.c writes it."""
        source = (ROOT / 'desktop/data_sources.c').read_text()
        host = re.search(r'snprintf\(host_out, host_cap, "(api\.open-meteo\.com)"\);', source)
        path = re.search(r'snprintf\(path_out, path_cap,\s*((?:"[^"]*"\s*)+),\s*lat, lon\);', source)
        return (f'https://{host.group(1)}'
                + ''.join(re.findall(r'"([^"]*)"', path.group(1))) % (latitude, longitude))

    def test_forecast_values_are_those_the_parser_test_pins(self):
        forecast = json.loads((self.FIXTURES / 'forecast.json').read_text())
        self.assertEqual((0.5, 0.5), (forecast['latitude'], forecast['longitude']))
        self.assertLess((self.FIXTURES / 'forecast.json').stat().st_size, 4096)
        pinned = (ROOT / 'tests/test_data_sources.c').read_text()
        start = pinned.index('bench/fixtures/forecast.json')
        block = pinned[start:pinned.index('\n    }\n', start)]
        want = run.FORECAST
        for text in (f'wsnap.city, "{want["city"]}"', f'wsnap.temp_c == {want["temp"]} ',
                     f'wsnap.condition, "{want["condition"]}"',
                     f'wsnap.forecast, "{want["forecast"]}"'):
            self.assertIn(text, block)
        self.assertEqual(want['city'], run.LOCATION.split(',')[0])


class SuiteTests(unittest.TestCase):
    def setUp(self):
        self.d = Desktop()
        self.seen = []

    def run_it(self, selected, candidate=CANDIDATE, bundle=BUNDLE):
        results, clean = run.run(self.d.drv, self.d, selected, candidate, bundle,
                                 finished=lambda result: self.seen.append(result['key']))
        return [(r['key'], r['status']) for r in results], clean, results

    def test_inputs_are_refused_before_a_board_is_read(self):
        self.assertIsNone(run.refusal(['inventory'], None, None))
        self.assertIsNone(run.refusal(['inventory', 'drag'], CANDIDATE, None))
        self.assertIsNone(run.refusal(['radar', 'restore'], CANDIDATE, BUNDLE))
        self.assertEqual('unknown category: news, zoom', run.refusal(['zoom', 'news', 'drag'], CANDIDATE, None))
        self.assertRegex(run.refusal(['apps', 'input'], None, None),
                         '^input, apps: a check that changes the desktop needs --target-manifest')
        self.assertIsNone(run.refusal(['apps', 'input'], CANDIDATE, None))
        self.assertRegex(run.refusal(['inventory', 'drag', 'radar'], None, BUNDLE),
                         '^radar, drag: a check that changes the desktop needs --target-manifest')
        for key in ('radar', 'restore', 'workload-weather'):
            self.assertEqual(f'{key}: a check on the fixture needs its package beside the candidate',
                             run.refusal([key], CANDIDATE, None))
            self.assertIsNone(run.refusal([key], CANDIDATE, BUNDLE))
        self.assertRegex(run.refusal(['restore', 'drag', 'radar'], CANDIDATE, None),
                         '^radar, restore: a check on the fixture')

    def test_checks_run_in_order_after_inventory(self):
        statuses, clean, results = self.run_it(['restore', 'drag', 'radar'])
        self.assertEqual([('inventory', 'passed'), ('radar', 'passed'), ('drag', 'passed'),
                          ('restore', 'passed')], statuses)
        self.assertTrue(clean)
        self.assertEqual(['inventory', 'radar', 'drag', 'restore'], self.seen)
        self.assertEqual('candidate', results[0]['detail']['identity'])
        self.assertEqual('9', results[2]['detail']['program'])
        self.assertEqual({'4': self.d.forecast, '7': (300, 100, 400, 300)}, self.d.frames)

    def test_each_check_has_the_widgets_on_the_desktop_and_puts_them_away(self):
        d = self.d
        d.settings[run.ON_DESKTOP] = '0'
        rows = d.windows()
        self.assertTrue(d.out('4') and not d.out('7'))
        statuses, clean, _results = self.run_it(['radar', 'drag', 'restore'])
        self.assertEqual([('inventory', 'passed'), ('radar', 'passed'), ('drag', 'passed'),
                          ('restore', 'passed')], statuses)
        self.assertTrue(clean)
        self.assertEqual([['1', '0'] * 3, ['0', '1'] * 3],
                         [[line.rsplit(' ', 1)[1] for line in d.board.executed
                           if line.startswith(f'write {path} ')]
                          for path in (run.ON_DESKTOP, run.AUTO_SNAP)])
        self.assertEqual((rows, '1', '0'), (d.windows(), d.settings[run.AUTO_SNAP],
                                            d.settings[run.ON_DESKTOP]))

    def test_widgets_that_cannot_be_shown_fail_the_check_and_stop_the_run(self):
        self.d.settings[run.ON_DESKTOP] = '0'
        self.d.board.on_write[run.ON_DESKTOP] = lambda value: None
        statuses, clean, results = self.run_it(['radar', 'drag'])
        self.assertEqual([('inventory', 'passed'), ('radar', 'failed'), ('drag', 'blocked')],
                         statuses)
        self.assertFalse(clean)
        self.assertRegex(results[1]['detail'],
                         f'^{run.ON_DESKTOP} does not read the value written')
        self.assertEqual('1', self.d.settings[run.AUTO_SNAP])

    def test_program_left_focused_where_none_was_gives_way_to_the_widget(self):
        self.d.focus = None
        statuses, clean, results = self.run_it(['drag'])
        self.assertEqual([('inventory', 'passed'), ('drag', 'passed')], statuses)
        self.assertTrue(clean)
        self.assertNotIn('cleanup_notes', results[1]['detail'])
        self.assertIsNone(self.d.focus)
        self.assertEqual(['4', '7'], self.d.stack())

    def test_focus_left_where_none_was_is_a_note_in_the_detail(self):
        self.d.focus = None
        self.d.board.on_write['/surface/windows/4/focused'] = lambda value: None
        statuses, clean, results = self.run_it(['drag', 'radar'])
        self.assertEqual([('inventory', 'passed'), ('radar', 'passed'), ('drag', 'passed')], statuses)
        self.assertTrue(clean)
        self.assertNotIn('cleanup_notes', results[1]['detail'])
        self.assertEqual(['no window was focused on entry and window 7 is now; no write clears '
                          'the focus'], results[2]['detail']['cleanup_notes'])

    def test_note_of_a_failed_check_is_in_its_text(self):
        self.d.focus = None
        self.d.board.on_write['/surface/windows/4/focused'] = lambda value: None
        self.d.break_jump = True
        statuses, clean, results = self.run_it(['drag'])
        self.assertEqual([('inventory', 'passed'), ('drag', 'failed')], statuses)
        self.assertEqual(run.DRAG_FOLLOWS, results[1]['check'])
        self.assertNotIn('check', results[0])
        self.assertTrue(clean)
        self.assertRegex(results[1]['detail'], 'no window was focused on entry and window 7 is now')

    def test_checks_pass_when_settings_show_late(self):
        self.d.setting_lag = 0.4
        statuses, clean, _results = self.run_it(['radar', 'drag', 'restore'])
        self.assertEqual([('inventory', 'passed'), ('radar', 'passed'), ('drag', 'passed'),
                          ('restore', 'passed')], statuses)
        self.assertTrue(clean)

    def test_inventory_alone_runs_without_a_candidate(self):
        statuses, clean, results = self.run_it(['inventory'], None, None)
        self.assertEqual([('inventory', 'passed')], statuses)
        self.assertEqual('unknown', results[0]['detail']['identity'])
        self.assertTrue(clean)

    def test_board_that_is_not_the_candidate_is_left_alone(self):
        statuses, clean, results = self.run_it(['radar', 'drag'], {**CANDIDATE, 'input_id': 'f' * 16})
        self.assertEqual([('inventory', 'failed'), ('radar', 'blocked'), ('drag', 'blocked')], statuses)
        self.assertRegex(results[0]['detail'], '^input_id: the board reads')
        self.assertTrue(clean)
        self.assertEqual([], [line for line in self.d.board.executed if line.startswith('write')])

    def test_failed_check_with_the_desktop_restored_lets_the_next_run(self):
        self.d.break_growth = True
        statuses, clean, results = self.run_it(['radar', 'drag'])
        self.assertEqual([('inventory', 'passed'), ('radar', 'failed'), ('drag', 'passed')], statuses)
        self.assertRegex(results[1]['detail'], 'grown by half')
        self.assertEqual([{'key', 'status', 'detail'}] * 3, [set(result) for result in results])
        self.assertTrue(clean)

    def test_name_of_a_failed_check_stays_with_its_category(self):
        self.d.break_retain = True
        statuses, clean, results = self.run_it(['radar', 'drag'])
        self.assertEqual([('inventory', 'passed'), ('radar', 'failed'), ('drag', 'passed')], statuses)
        self.assertEqual([None, run.RADAR_FREED, None], [result.get('check') for result in results])
        self.assertTrue(clean)

    def test_cleanup_problem_blocks_the_checks_after_it(self):
        self.d.break_back = True
        statuses, clean, results = self.run_it(['radar', 'drag', 'restore'])
        self.assertEqual([('inventory', 'passed'), ('radar', 'failed'), ('drag', 'blocked'),
                          ('restore', 'blocked')], statuses)
        self.assertRegex(results[1]['detail'], 'Forecast with no radar image.*; cleanup: return Weather')
        self.assertEqual([None, run.RADAR_FREED, None, None],
                         [result.get('check') for result in results])
        self.assertEqual('the desktop was not restored after radar', results[2]['detail'])
        self.assertFalse(clean)

    def test_lost_link_in_a_check_is_a_failure_without_cleanup(self):
        d = self.d
        launch = d.on_launch

        def die(value):
            launch(value)
            d.board.dead = True
        d.board.on_write['/surface/launch'] = die
        statuses, clean, results = self.run_it(['drag', 'restore'])
        self.assertEqual([('inventory', 'passed'), ('drag', 'failed'), ('restore', 'blocked')], statuses)
        self.assertFalse(clean)

    def test_forced_failure_whose_cleanup_fails_is_not_clean(self):
        self.d.break_back = True
        statuses, clean, results = self.run_it(['restore'])
        self.assertEqual([('inventory', 'passed'), ('restore', 'failed')], statuses)
        self.assertFalse(clean)

    def test_shell_that_does_not_answer_fails_inventory_and_blocks_the_rest(self):
        self.d.board.dead = True
        statuses, clean, results = self.run_it(['radar'])
        self.assertEqual([('inventory', 'failed'), ('radar', 'blocked')], statuses)
        self.assertTrue(clean)

    def test_line_noise_before_the_run_is_passed_by_the_resync(self):
        self.d.board.out += b'half a rep'
        statuses, _clean, _results = self.run_it(['inventory'])
        self.assertEqual([('inventory', 'passed')], statuses)


class LoadTests(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)
        self.manifest = Path(self.dir.name) / 'candidate.json'

    def write(self, candidate):
        self.manifest.write_text(candidate if isinstance(candidate, str)
                                 else json.dumps(candidate))

    def refused(self, candidate, text):
        self.write(candidate)
        with self.assertRaisesRegex(run.CheckFailed, 'candidate.json: ' + text):
            run.load(self.manifest)

    def test_manifest_and_the_fixture_package_beside_it_are_read(self):
        self.write(CANDIDATE)
        candidate, bundle, provenance = run.load(self.manifest)
        self.assertEqual((CANDIDATE, None), (candidate, bundle))
        self.assertEqual({'target_manifest': str(self.manifest),
                          'candidate_id': hashlib.sha256(self.manifest.read_bytes()).hexdigest()},
                         provenance)
        (self.manifest.parent / 'bench').mkdir()
        (self.manifest.parent / 'bench/tsb-fixtures.tsp').write_bytes(BUNDLE)
        _candidate, bundle, provenance = run.load(str(self.manifest))
        self.assertEqual(BUNDLE, bundle)
        self.assertEqual(hashlib.sha256(BUNDLE).hexdigest(), provenance['fixtures'])

    def test_manifest_that_inventory_cannot_compare_is_refused(self):
        self.refused('{"board": ', 'Expecting value')
        self.refused('[]', 'not a candidate manifest')
        for key in ('board', 'profile', 'input_id', 'sdk_abi'):
            self.refused({k: v for k, v in CANDIDATE.items() if k != key}, f'no {key}$')
        self.refused({**CANDIDATE, 'input_id': 7}, 'no input_id$')
        self.refused({**CANDIDATE, 'board': 'ek_ra8p1'}, 'no checks for board ek_ra8p1')
        self.refused({**CANDIDATE, 'files': {}}, 'no digest of assets.bin')
        self.refused({k: v for k, v in CANDIDATE.items() if k != 'files'}, 'no digest of assets.bin')
        self.refused({k: v for k, v in RA8P1.items() if k != 'files'}, 'no file digests')
        self.refused({**RA8P1, 'files': []}, 'no file digests')
        self.write(RA8P1)
        self.assertEqual(RA8P1, run.load(self.manifest)[0])
        self.write(S31)
        self.assertEqual(S31, run.load(self.manifest)[0])
        self.refused({**S31, 'sdk_abi': 7}, 'no sdk_abi$')
        self.refused({**S31, 'profile': None}, 'no profile$')
        self.refused({k: v for k, v in S31.items() if k != 'sdk_abi'}, 'no sdk_abi$')
        self.refused({**CANDIDATE, 'packages': {'a': {'file': 'a.tsp'}}}, 'no package digests')
        self.refused({**CANDIDATE, 'packages': []}, 'no package digests')
        self.manifest.unlink()
        with self.assertRaisesRegex(run.CheckFailed, 'No such file'):
            run.load(self.manifest)


class Wire:
    """A serial port whose far end answers the package channel's frames with
    ``status``; ``requests`` holds each command letter with its body."""

    ESCAPES = {0xc0: 0xdc, 0xdb: 0xdd, 0: 0xde}

    def __init__(self):
        self.requests = []
        self.reply = b''
        self.status = 0

    @property
    def in_waiting(self):
        return len(self.reply)

    def read(self, count):
        data, self.reply = self.reply[:count], self.reply[count:]
        return data

    def write(self, frame):
        frame = bytes(frame)
        assert frame[0] == frame[-1] == 0xc0 and frame[1] == 0xf7, frame
        body, escaped = bytearray(), False
        for byte in frame[2:-1]:
            if escaped:
                body.append({0xdc: 0xc0, 0xdd: 0xdb}[byte])
                escaped = False
            elif byte == 0xdb:
                escaped = True
            else:
                body.append(byte)
        self.requests.append((chr(body[0]), bytes(body[5:])))
        reply = bytearray([0xc0, 0xf7])
        for byte in bytes(body[:5]) + struct.pack('b', self.status):
            reply.extend((0xdb, self.ESCAPES[byte]) if byte in self.ESCAPES else (byte,))
        self.reply += bytes(reply) + b'\xc0'


class PackageChannelTests(unittest.TestCase):
    MANIFEST = b'version=1\nid=tsb-fixtures\nname=Bench fixtures\n'
    PACKAGE = struct.pack('<8sII', b'TSAPP001', len(MANIFEST), 600) + MANIFEST + bytes(600)

    def setUp(self):
        self.wire = Wire()
        self.channel = run.PackageChannel(self.wire)

    def test_install_sends_the_package_and_returns_its_id(self):
        self.assertEqual('tsb-fixtures', self.channel.install(self.PACKAGE))
        data = self.PACKAGE
        self.assertEqual([('B', struct.pack('<I', len(data)) + b'tsb-fixtures'),
                          ('D', struct.pack('<I', 0) + data[:512]),
                          ('D', struct.pack('<I', 512) + data[512:]),
                          ('C', hashlib.sha256(data).digest())], self.wire.requests)

    def test_remove_names_the_package(self):
        self.channel.remove('tsb-fixtures')
        self.assertEqual([('R', b'tsb-fixtures')], self.wire.requests)

    def test_refusal_carries_the_stores_status(self):
        self.wire.status = -9
        with self.assertRaises(RuntimeError) as raised:
            self.channel.remove('tsb-fixtures')
        self.assertEqual(-9, raised.exception.status)

    def test_guard_installs_and_removes_through_the_channel(self):
        d = Desktop()
        wire = self.wire

        class Both:
            def install(_self, data):
                d.install(data)
                return self.channel.install(data)

            def remove(_self, name):
                d.remove(name)
                self.channel.remove(name)
        with driver.DesktopGuard(d.drv, installer=Both()) as guard:
            guard.fixtures(self.PACKAGE)
        self.assertEqual(['B', 'D', 'D', 'C', 'R'], [op for op, _body in wire.requests])
        self.assertTrue(guard.cleanup_ok)


if __name__ == '__main__':
    unittest.main()
