#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# run.py - Checks of a running desktop
#
# The checks of tikusurface-run on an installed image: the board's identity
# against a candidate, the Weather widget's Radar round trip on a staged
# tile, a held drag of the widget across a program window, and a failure
# forced while Radar is open, after which the desktop reads as before.  The
# checks of the input paths and of the programs are in programs.py.
#
# SPDX-License-Identifier: Apache-2.0

"""Check a running TikuSurface desktop through the shell driver.

Each check takes a ``driver.Driver``.  A check that changes the desktop also
takes a ``driver.DesktopGuard`` it has entered, and leaves the restoring to it.
"""
import hashlib
import importlib.util
import json
from pathlib import Path
import re

from . import driver, programs
from .programs import CheckFailed, windows

FIXTURE_PACKAGE = 'tsb-fixtures'
# The Weather location bench/fixtures/fixture.map names its tile for.
LOCATION = 'Bench,0.5,0.5'
# Width and height of each board's screen.
SCREENS = {'p4x_function_ev': (1024, 600), 'ra8p1': (1024, 600), 'esp32s31_korvo1': (800, 480)}
# The board whose nodes a reading without a candidate and without a named
# board expects.
P4X = 'p4x_function_ev'
# The candidate file whose digest /surface/build holds as ``assets``, by
# board; None for an image without an assets file, whose record reads
# ``none``.
ASSETS = {'p4x_function_ev': 'assets.bin', 'ra8p1': None, 'esp32s31_korvo1': None}
# The boards whose desktop prints its status line on the shell's console.
STATUS_CONSOLES = ('ra8p1', 'esp32s31_korvo1')
# Seconds a board's store may take to save one setting, for the boards
# where a write's deadline does not cover it.  The S31 shows a preference
# once its file is replaced, and its store erases seven sectors for each
# one it writes.
SAVE_SECONDS = {'esp32s31_korvo1': 4.0}
# The boards whose console is a port of their J-Link, and SEGGER's USB
# vendor ID.
PROBE_CONSOLES = ('ra8p1',)
SEGGER = 0x1366
# Bytes heap_live may differ by after a Radar round trip.  A decoded tile the
# widget kept is 384 * 384 * 4 = 589,824 bytes.
RADAR_RETAINED_MAX = 65536
# Readings of heap_live taken before the tap, and seconds a reading may stay
# over the bound after the return: other widgets hold bytes for a moment.
HEAP_READINGS = 4
HEAP_SETTLE = 5.0
# Pixels a held widget may lie from the pointer's displacement.
DRAG_SLOP = 8
# Seconds a window-list assertion polls: the list trails the desktop by up to
# 500 ms while input moves.
LIST_DEADLINE = 1.0

DESKTOP = '/sys/desktop'
BUILD = '/surface/build'
MEMORY = '/surface/memory'
WINDOWS = '/surface/windows/list'
PACKAGES = '/surface/packages'
RADAR = '/surface/widgets/weather/radar'
FIXTURE = '/surface/fixture'
WEATHER_OPEN = '/surface/widgets/weather/open'
WEATHER_LOCATION = '/surface/sync/weather/location'
SNAP_ON_RELEASE = '/surface/widgets/snap_on_release'
AUTO_SNAP = '/surface/widgets/auto_snap'
SNAP_ON_ENTER = '/surface/widgets/snap_on_enter'
ON_DESKTOP = '/surface/widgets/on_desktop'

WEATHER = '/surface/widgets/weather'
WEATHER_SYNC = '/surface/sync/weather'
SYNC_REFRESH = '/surface/sync/refresh'
# What the Weather nodes read once the feed has parsed bench/fixtures/forecast.json.
FORECAST = {'city': 'Bench', 'temp': '21', 'condition': 'cloudy',
            'forecast': 'Fri:clear:26/16 Sat:light_rain:23/15 Sun:partly_cloudy:27/18'}

# The tag of the radar tile in bench/fixtures/fixture-map.tsv.
TILE_TAG = 'tile'

RADAR_SETTINGS = (WEATHER_LOCATION, WEATHER_OPEN)
# What the checks run under: the Desktop shows the widgets beside the programs.
# Auto-snap is off, or it would arrange them as that changes.
SHOWN = ((AUTO_SNAP, '0'), (ON_DESKTOP, '1'))
DRAG_SETTINGS = (SNAP_ON_RELEASE, AUTO_SNAP, WEATHER_OPEN)
PRIVATE = (WEATHER_LOCATION, programs.CLIPBOARD)

_F = driver.Field
_BUILD = (_F('board', 'text'), _F('profile', 'text'), _F('input_id', 'hex', length=16),
          _F('foundation', 'text'))
# The /surface/build record, by whether the image has a package SDK and
# whether it has an assets file: each of ``sdk_abi`` and ``assets`` is 64 hex
# digits in an image that has one and reads ``none`` in an image without.
BUILD_RECORDS = {
    (sdk, assets): driver.Schema('surface.build', 1, (
        *_BUILD,
        *(_F(name, 'hex', length=64) if held else _F(name, 'enum', choices=('none',))
          for name, held in (('sdk_abi', sdk), ('assets', assets)))), stamped=True)
    for sdk in (True, False) for assets in (True, False)}
SCREEN_RECORD = driver.Schema('surface.screen', 1, (
    _F('width'), _F('height'), _F('bpp'), _F('accel')))
DISPLAY_RECORD = driver.Schema('surface.display', 1, (
    _F('enabled'), _F('completed'), _F('errors')))
MEMORY_RECORD = driver.Schema('surface.memory', 1, (
    _F('psram'), _F('tier'), _F('spare'), _F('span'), _F('heap'), _F('frames'),
    _F('stack', 'text'), _F('jobs', 'text'), _F('store'), _F('heap_live'), _F('scan_gen')))
RADAR_RECORD = driver.Schema('surface.radar', 1, (
    _F('view', 'enum', choices=('forecast', 'radar')),
    _F('state', 'enum', choices=('idle', 'fetching', 'decoding', 'ready', 'cached', 'error')),
    _F('live_images'), _F('jobs'), _F('fixture', 'text')), stamped=True)
FIXTURE_RECORD = driver.Schema('surface.fixture', 1, (
    _F('state', 'enum', choices=('off', 'armed')), _F('package', 'text'),
    _F('served'), _F('refused'), _F('released')), stamped=True)


class Mismatch(driver.DriverError):
    """The board is not the candidate; the text names the first difference."""


class Forced(CheckFailed):
    """The failure the forced-failure check asks for."""


# The checks a seen-failing proof names: bench/proofs.py holds the same text.
RADAR_FREED = 'Radar frees its image on the return to Forecast'
DRAG_FOLLOWS = 'Weather follows the pointer during a held drag'
NEWS_PLACE = 'News keeps the reading place when the photo arrives'


# Reading

def _widget(rows, title):
    found = [row for row in rows if row['widget'] and row['title'] == title]
    return found[0] if len(found) == 1 else None


def _poll(drv, read, accept, deadline, what, refuse=None, interval=0.1, check=None):
    """Read until ``accept(value)`` holds and return the value.  Raise
    CheckFailed with the last value at ``deadline`` seconds, or at once when
    ``refuse(value)`` returns a reason; ``check`` names the check in it."""
    end = drv.clock() + deadline
    while True:
        value = read()
        if accept(value):
            return value
        reason = refuse(value) if refuse else None
        if reason:
            raise CheckFailed(f'{what}: {reason}; last read {value}', check)
        if drv.clock() >= end:
            raise CheckFailed(f'{what}: not seen in {deadline:g} s; last read {value}', check)
        drv.sleep(interval)


def _p4x_up(line):
    return 'TikuSurface flash' in line and 'ready=1' in line.split()


def _status_up(line):
    fields = line.split()
    return ('running=1' in fields and 'stopping=0' in fields
            and any(re.fullmatch(r'frames=[1-9]\d*', field) for field in fields))


# The node that says a board's desktop is up, and what its line then holds:
# /sys/desktop names the P4X's flash desktop with ready=1; the EK-RA8P1 and
# S31 images have no such node, and their /surface/status counts the frames
# presented.
READY = {'p4x_function_ev': (DESKTOP, _p4x_up), 'ra8p1': ('/surface/status', _status_up),
         'esp32s31_korvo1': ('/surface/status', _status_up)}


def desktop_ready(drv, deadline=10.0, board=P4X):
    """Wait for the node of READY to say the desktop of ``board`` runs with a
    frame presented; return its line."""
    path, up = READY[board]

    def read():
        return drv.read_text(path).strip()
    return _poll(drv, read, up, deadline, path)


def booted(drv, board, deadline=30.0):
    """Wait, after a reset of ``board``, for its shell, for its desktop to be
    up and for the first scan of the desktop's heap: until that scan
    /surface/memory reads heap_live=0.  Each wait takes up to ``deadline``
    seconds; returns the bytes the heap then holds."""
    drv.resync(timeout=deadline)
    desktop_ready(drv, deadline, board)
    return _poll(drv, lambda: drv.read_record(MEMORY, MEMORY_RECORD)['heap_live'],
                 lambda live: live > 0, deadline, MEMORY + ' heap_live')


def _pairs(drv, path):
    """Return the ``key=value`` fields of a one-line record as a dict of strings."""
    line = drv.read_text(path).strip()
    fields = dict(token.partition('=')[::2] for token in line.split())
    if not fields or '' in fields.values():
        raise driver.RecordError(f'{path}: {line!r} is not a record')
    return fields


def package_list(candidate):
    """Return the node that lists the packages of the image of ``candidate``,
    for a guard to compare, or None for an image without a package SDK,
    which has no such node."""
    return None if candidate['sdk_abi'] is None else PACKAGES


def net_nodes(candidate):
    """Return whether the image of ``candidate`` has the nodes of a network:
    /sys/net/state, /surface/sync and the radar's record.  The images whose
    profile names ``net`` do."""
    return 'net' in candidate['profile'].split('-')


def saved(settings, candidate):
    """Return the paths of ``settings`` the image of ``candidate`` has, for a
    guard to save: the Weather location is under /surface/sync."""
    return tuple(path for path in settings
                 if net_nodes(candidate) or path != WEATHER_LOCATION)


# Identity

def inventory(drv, candidate=None, extra=(), board=None):
    """Read what identifies the board and return it as a dict.

    Without ``candidate``, a node the image lacks, or prints in another
    form, is recorded as None and ``identity`` is ``unknown``; ``board``
    names the board then, the P4X when None.  With a candidate, the parsed
    manifest, every node is required, and Mismatch names the first of these
    that differs from it: board, profile, ``input_id``, ``sdk_abi``, the
    digest of the board's file in ASSETS, the screen size, the display state,
    and the installed packages with their digests.  The board is compared
    before a node that only the candidate's board has is read.  A candidate
    whose ``sdk_abi`` is None is of an image without a package SDK: its
    record reads ``sdk_abi=none`` and /surface/packages, which that image
    lacks, is not read.  ``extra`` names packages allowed beside the
    candidate's.
    """
    strict = candidate is not None
    board = candidate['board'] if strict else board or P4X
    if strict:
        named = _pairs(drv, BUILD).get('board')
        if named != board:
            raise Mismatch(f'board: the board reads {named}, the candidate has {board}')
    if board not in READY:
        raise Mismatch(f'board: no checks for board {board}')
    bare = strict and candidate['sdk_abi'] is None

    def build():
        """The build record, as an image with a package SDK prints it or as
        one without: the form the candidate has, or without a candidate
        either."""
        forms = ((not bare,) if strict else (True, False))
        for index, sdk in enumerate(forms):
            try:
                return drv.read_record(BUILD, BUILD_RECORDS[sdk, bool(ASSETS[board])])
            except driver.RecordError:
                if index + 1 == len(forms):
                    raise

    def read(action):
        try:
            return action()
        except (driver.ShellError, driver.RecordError):
            if strict:
                raise
            return None
    facts = {'desktop': desktop_ready(drv, board=board), 'uptime': drv.wait_uptime()}
    facts['build'] = read(build)
    facts['screen'] = read(lambda: drv.read_record('/surface/screen', SCREEN_RECORD))
    facts['display'] = read(lambda: drv.read_record('/surface/display', DISPLAY_RECORD))
    for name in ('status', 'timing', 'input_timing'):
        facts[name] = read(lambda name=name: _pairs(drv, '/surface/' + name))
    facts['memory'] = read(lambda: drv.read_record(MEMORY, MEMORY_RECORD))
    launch = read(lambda: drv.read_list('/surface/launch', 3))
    facts['launch'] = None if launch is None else [row[0] for row in launch]
    packages = [] if bare else read(lambda: drv.read_list(PACKAGES, 4))
    facts['packages'] = None if packages is None else {row[0]: row[2] for row in packages}
    facts['identity'] = 'unknown'
    if not strict:
        return facts

    build = facts['build']
    for key in ('profile', 'input_id', 'sdk_abi'):
        wanted = 'none' if candidate[key] is None else candidate[key]
        if build[key] != wanted:
            raise Mismatch(f'{key}: the board reads {build[key]}, the candidate has {wanted}')
    if ASSETS[board]:
        assets = candidate['files'][ASSETS[board]]
        if build['assets'] != assets:
            raise Mismatch(f'{ASSETS[board]}: the board holds {build["assets"]}, '
                           f'the candidate has {assets}')
    size = SCREENS[board]
    if (facts['screen']['width'], facts['screen']['height']) != size:
        raise Mismatch(f'screen: {facts["screen"]["width"]} x {facts["screen"]["height"]}, '
                       f'{size[0]} x {size[1]} expected')
    if facts['display']['enabled'] != 1 or facts['display']['errors'] != 0:
        raise Mismatch(f'display: enabled={facts["display"]["enabled"]} '
                       f'errors={facts["display"]["errors"]}')
    if facts['memory']['heap_live'] == 0:
        raise Mismatch('memory: heap_live=0')
    if not facts['launch']:
        raise Mismatch('launch: the list is empty')
    wanted = {name: entry['sha256'][:16] for name, entry in candidate['packages'].items()}
    for name in sorted(wanted):
        if name not in facts['packages']:
            raise Mismatch(f'package {name}: not installed')
        if facts['packages'][name] != wanted[name]:
            raise Mismatch(f'package {name}: digest {facts["packages"][name]} on the board, '
                           f'{wanted[name]} in the candidate')
    for row in packages:
        if row[0] not in wanted and row[0] not in extra:
            raise Mismatch(f'package {row[0]}: installed and not in the candidate')
        if row[0] in wanted and row[3] != build['sdk_abi'][:16]:
            raise Mismatch(f'package {row[0]}: built for SDK {row[3]}, the image has '
                           f'{build["sdk_abi"][:16]}')
    facts['identity'] = 'candidate'
    return facts


# Weather

def _covering(drv, wid, x, y):
    """What takes a press at ``x``, ``y`` in place of window ``wid``: the
    Deskbar, or the title of a window listed after ``wid`` that is neither
    hidden nor minimized, which the desktop draws above it.  None when the
    point is clear."""
    def holds(rect):
        return rect[0] <= x < rect[0] + rect[2] and rect[1] <= y < rect[1] + rect[3]
    if holds(tuple(int(part) for part in drv.read_text(programs.DESKBAR_FRAME).strip().split(','))):
        return 'the Deskbar'
    rows = windows(drv)
    at = next(row['index'] for row in rows if row['id'] == wid)
    return next((row['title'] for row in rows[at + 1:]
                 if not row['hidden'] and not row['minimized'] and holds(row['frame'])),
                None)


# The columns of the view button, counted from the right edge of the frame:
# its first, its middle and its last.
BUTTON_FIRST, BUTTON_MIDDLE, BUTTON_LAST = 115, 67, 20


def _button(frame, inset=BUTTON_MIDDLE):
    """The point ``inset`` columns from the right edge of the Weather frame
    ``frame``, in the row the view button's taps use.  The button is
    96 x 30, 110 pixels from the content's right edge and 11 below its top;
    the content starts one border (5) and one tab below the frame, and the
    tab is 21 to 39 pixels for the row chosen here."""
    x, y, w, _h = frame
    return x + w - inset, y + 55


def _toggle(drv, guard, window, inset=BUTTON_MIDDLE):
    """Tap the view button of the Weather widget, the window row
    ``window``, ``inset`` columns from the frame's right edge.  The tap is
    not sent when something covers the point."""
    px, py = _button(window['frame'], inset)
    over = _covering(drv, window['id'], px, py)
    if over:
        raise CheckFailed(f'the view button of Weather at {px},{py} is under {over}')
    guard.pointer('tap', px, py)


def _radar_frame(frame, screen):
    """The frame Weather takes in Radar from its Forecast frame ``frame``:
    half again as wide and as high, no larger than the screen, and moved
    as far as keeps it on the screen to the left, the right and upward.
    Requires a Radar frame that ends up below the menu bar, which the
    desktop keeps clear too."""
    x, y, w, h = frame
    wide, high = min(w + w // 2, screen[0]), min(h + h // 2, screen[1])
    return max(min(x, screen[0] - wide), 0), min(y, screen[1] - high), wide, high


def _open_radar(drv, guard, window, screen, inset=BUTTON_MIDDLE, back=BUTTON_MIDDLE):
    """Tap the view button of Weather in Forecast, the window row
    ``window``, ``inset`` columns from the frame's right edge, and return
    the frame Radar takes.  The tap is not sent when something would cover
    the view button ``back`` columns from the right edge of that frame:
    Weather could not be returned to Forecast."""
    grown = _radar_frame(window['frame'], screen)
    px, py = _button(grown, back)
    over = _covering(drv, window['id'], px, py)
    if over:
        raise CheckFailed(f'the view button of Weather in Radar would be at {px},{py}, under '
                          f'{over}')
    _toggle(drv, guard, window, inset)
    return grown


def _return_to_forecast(drv, guard):
    """Tap Weather back to Forecast when it shows Radar: what a check
    defers once it has armed the fixture."""
    if drv.read_record(RADAR, RADAR_RECORD)['view'] != 'radar':
        return
    row = _widget(windows(drv), 'Weather')
    if row:
        _toggle(drv, guard, row)
        _poll(drv, lambda: drv.read_record(RADAR, RADAR_RECORD),
              lambda r: r['view'] == 'forecast', 2.0, 'Forecast after the tap')


def _fixture_weather(drv, guard, bundle):
    """Fill Forecast from the fixture and return the armed package's ID.

    ``guard`` saves WEATHER_LOCATION, with PRIVATE private, and has the
    package channel.  Requires Weather at rest in Forecast and the Weather
    source to be internet.  Installs and arms ``bundle``, sets the
    location, asks the feed to fetch and waits for the fixture's Forecast;
    once the guard has restored the location, own_forecast() fetches that
    location's forecast again.  The armed package holds the radar tile until
    TILE_TAG is released.
    """
    first = drv.read_record(RADAR, RADAR_RECORD)
    if first['view'] != 'forecast' or first['live_images'] != 0:
        raise CheckFailed(f'Weather is not at rest in Forecast before the check: {first}')
    effective = drv.read_text(f'{WEATHER_SYNC}/effective_mode').strip()
    if effective != 'internet':
        raise CheckFailed(f'the Weather source is {effective}: the fixture fills Forecast '
                          'through the internet source only, and the check leaves the '
                          'source as it finds it')
    package = guard.fixtures(bundle)
    guard.arm(package)
    _set(drv, WEATHER_LOCATION, LOCATION)
    guard.defer('fetch the forecast of the restored location', lambda: own_forecast(drv),
                restored=True)
    refresh_forecast(drv)
    fixture_forecast(drv)
    return package


def _lowest_heap(drv):
    """The lowest ``heap_live`` of HEAP_READINGS readings 0.3 s apart."""
    lowest = drv.read_record(MEMORY, MEMORY_RECORD)['heap_live']
    for _ in range(HEAP_READINGS - 1):
        drv.sleep(0.3)
        lowest = min(lowest, drv.read_record(MEMORY, MEMORY_RECORD)['heap_live'])
    return lowest


def _settled_heap(drv, before, what):
    """Return ``heap_live`` once it reads no more than RADAR_RETAINED_MAX
    over ``before``; fail when it does not within HEAP_SETTLE seconds."""
    end = drv.clock() + HEAP_SETTLE
    while True:
        after = drv.read_record(MEMORY, MEMORY_RECORD)['heap_live']
        if after - before <= RADAR_RETAINED_MAX:
            return after
        if drv.clock() >= end:
            raise CheckFailed(f'heap_live {before} before and {after} after {what}: more than '
                              f'{RADAR_RETAINED_MAX} kept for {HEAP_SETTLE:g} s')
        drv.sleep(0.5)


def _weather(drv):
    """Open the Weather widget when it is closed, put it above the other
    widgets when it is not, and return its window row as read before that."""
    if drv.read_text(WEATHER_OPEN).strip() != '1':
        drv.write(WEATHER_OPEN, '1')
    row = _poll(drv, lambda: _widget(windows(drv), 'Weather'), bool, 2.0,
                'the Weather widget in ' + WINDOWS)
    programs.raise_widget(drv, row['id'], 'Weather')
    return row


def driver_for(board, link):
    """Return a driver on ``link`` for ``board``: the desktop's status line
    is taken out of a console that carries it, and the driver has the
    board's save time."""
    if board in STATUS_CONSOLES:
        link = driver.QuietLink(link)
    return driver.Driver(link, save=SAVE_SECONDS.get(board, 0.0))


def _set(drv, path, value, deadline=2.0):
    """Write ``value`` to ``path`` unless it reads so, and return once it
    does: the desktop queues the write.  The wait is ``deadline`` seconds
    and the driver's ``saving()``.  The failure names the path alone."""
    if drv.read_text(path).rstrip('\n') == value:
        return
    drv.write(path, value)
    wait = deadline + drv.saving()
    end = drv.clock() + wait
    while drv.read_text(path).rstrip('\n') != value:
        if drv.clock() >= end:
            raise CheckFailed(f'{path} does not read the value written {wait:g} s after '
                              'the write')
        drv.sleep(0.1)


def refresh_forecast(drv, deadline=10.0):
    """Ask the Weather feed to fetch now: a location write alone leaves it to
    its interval.  A fetch in flight refuses the request with EBUSY, and the
    request is repeated until ``deadline`` seconds have passed."""
    end = drv.clock() + deadline
    while True:
        try:
            drv.write(SYNC_REFRESH, 'weather')
            return
        except driver.ShellError as refused:
            if refused.status != 'EBUSY' or drv.clock() >= end:
                raise
        drv.sleep(0.25)


# The fetches own_forecast() asks the feed for before it gives up.
OWN_FETCHES = 3


def own_forecast(drv, deadline=30.0):
    """Ask the feed for the forecast of the location now set and wait until
    the Weather nodes no longer read the fixture's city.  A fetch the feed
    is seen to start and to end in ``error`` is asked for again: OWN_FETCHES
    fetches at most, each given ``deadline`` seconds."""
    left = f'the Weather nodes still read the fixture\'s forecast {deadline:g} s after the ' \
           'feed was asked for the restored location'
    for _fetch in range(OWN_FETCHES):
        refresh_forecast(drv)
        end = drv.clock() + deadline
        started = False
        while True:
            if drv.read_text(f'{WEATHER}/city').strip() != FORECAST['city']:
                return
            state = drv.read_text(f'{WEATHER_SYNC}/state').strip()
            started = started or state in ('fetching', 'parsing')
            if started and state == 'error':
                break
            if drv.clock() >= end:
                raise CheckFailed(left)
            drv.sleep(0.5)
    error = drv.read_text(f'{WEATHER_SYNC}/last_error').strip()
    raise CheckFailed(f'the Weather nodes still read the fixture\'s forecast after {OWN_FETCHES} '
                      f'fetches for the restored location ended in an error, the last: {error}')


def fixture_forecast(drv, deadline=15.0):
    """Wait until the Weather nodes read FORECAST, the fixture's Forecast as
    the feed parses it.  The failure names the nodes that read otherwise and
    the feed's state and last error, and none of the values read: the city is
    part of the location."""
    def read():
        return sorted(name for name, want in FORECAST.items()
                      if drv.read_text(f'{WEATHER}/{name}').strip() != want)
    end = drv.clock() + deadline
    while True:
        differ = read()
        if not differ:
            return
        if drv.clock() >= end:
            feed = ' '.join(f'{name}={drv.read_text(f"{WEATHER_SYNC}/{name}").strip()}'
                            for name in ('state', 'last_error'))
            raise CheckFailed(f'the Forecast of the fixture: not shown in {deadline:g} s; '
                              f'{", ".join(differ)} read otherwise; {WEATHER_SYNC}: {feed}')
        drv.sleep(0.1)


def radar_round_trip(drv, guard, bundle, screen, deadline=30.0, stop_in_radar=False):
    """Fill Forecast from the fixture, open Radar on the fixture tile and
    return to Forecast.

    ``guard`` saves RADAR_SETTINGS with PRIVATE private and has the package
    channel.  Fills Forecast as _fixture_weather() does and releases
    TILE_TAG.  Taps the view button, unless something would
    cover it in Radar, and
    expects ``view=radar state=ready live_images=1`` with two more fixture
    answers, the index and the tile, and the widget at _radar_frame() of its
    Forecast frame; taps again and expects ``view=forecast live_images=0``, the frame
    as before and, within HEAP_SETTLE seconds, ``heap_live`` no more than
    RADAR_RETAINED_MAX over the lowest of HEAP_READINGS readings taken before
    the tap.
    With ``stop_in_radar``, raises Forced once Radar is ready.  Returns the
    frames, the ``heap_live`` readings and ``refused``, the requests the
    fixture refused meanwhile: those of other widgets and of a Weather feed
    asked for another location, since the radar's own refusal ends in an
    error.
    """
    def radar():
        return drv.read_record(RADAR, RADAR_RECORD)

    def heap():
        return drv.read_record(MEMORY, MEMORY_RECORD)['heap_live']

    package = _fixture_weather(drv, guard, bundle)
    guard.release(TILE_TAG)
    answered = drv.read_record(FIXTURE, FIXTURE_RECORD)['served']
    window = _weather(drv)
    frame = window['frame']
    heap_before = _lowest_heap(drv)
    guard.defer('return Weather to Forecast', lambda: _return_to_forecast(drv, guard))
    radar_frame = _open_radar(drv, guard, window, screen)
    shown = _poll(drv, radar, lambda r: (r['view'], r['state'], r['live_images'])
                  == ('radar', 'ready', 1), deadline, 'Radar ready on the fixture tile',
                  refuse=lambda r: (f'the radar reports an error; {FIXTURE} reads '
                                    f'{drv.read_text(FIXTURE).strip()}')
                  if r['state'] == 'error' else None)
    if shown['fixture'] != package:
        raise CheckFailed(f'{RADAR}: fixture={shown["fixture"]}, {package} armed')
    served = drv.read_record(FIXTURE, FIXTURE_RECORD)
    if (served['state'], served['package'], served['served']) != ('armed', package, answered + 2):
        raise CheckFailed(f'{FIXTURE}: {served}; {answered} answered before the tap, and the '
                          'index and one tile expected since')
    grown = _poll(drv, lambda: _widget(windows(drv), 'Weather')['frame'],
                  lambda now: now == radar_frame, LIST_DEADLINE,
                  f'the Forecast frame {frame} grown by half to {radar_frame}')
    heap_radar = heap()
    if stop_in_radar:
        raise Forced('forced failure with Radar open')
    _toggle(drv, guard, {**window, 'frame': grown})
    _poll(drv, radar, lambda r: (r['view'], r['live_images'], r['jobs']) == ('forecast', 0, 0),
          5.0, 'Forecast with no radar image after the second tap', check=RADAR_FREED)
    _poll(drv, lambda: _widget(windows(drv), 'Weather')['frame'], lambda now: now == frame,
          LIST_DEADLINE, f'the Forecast frame {frame} after the round trip')
    heap_after = _settled_heap(drv, heap_before, 'the round trip')
    return {'forecast_frame': frame, 'radar_frame': grown, 'heap_before': heap_before,
            'heap_radar': heap_radar, 'heap_after': heap_after, 'refused': served['refused']}


# Weather views

HOURLY_OPEN = WEATHER + '/hourly_open'
WEATHER_UNIT = WEATHER + '/unit'
FONT_SIZE = '/surface/font/size'
INPUT_TIMING = '/surface/input_timing'
WEATHER_SETTINGS = (WEATHER_LOCATION, WEATHER_OPEN, HOURLY_OPEN, FONT_SIZE, AUTO_SNAP)
TEXT_SIZES = ('12', '14', '16')
# The size of the Forecast frame by hourly_open: Compact and Hourly.
FORECAST_SIZES = {'0': (286, 252), '1': (286, 344)}
ROUND_TRIPS = 100
# The pixels of the view button, 96 x 30.
PRESS_PIXELS_MAX = 96 * 30
PRESS_SAMPLES = 3
# How long a held tile is watched, and how long Weather is watched after a
# leave, in seconds.
FETCH_HOLD = 1.0
LEAVE_SETTLE = 2.0
DECODE_OPENINGS = 5
OUTSIDE_WAIT = 0.5


def _at_rest(record):
    """Whether a Radar record reads Forecast with no request, image or job."""
    return ((record['view'], record['state'], record['live_images'], record['jobs'])
            == ('forecast', 'idle', 0, 0))


def _radar_error(record):
    return 'the radar reports an error' if record['state'] == 'error' else None


def _edge_places(screen):
    """Where weather_views() places Weather besides where it finds it, as
    (hourly_open, the edges Radar meets, x, y)."""
    wide, high = screen
    return (('1', 'the bottom edge', SNAP_MARGIN, high - FORECAST_SIZES['1'][1] - 6),
            ('0', 'the right and the bottom edge', wide - FORECAST_SIZES['0'][0] - 4,
             high - FORECAST_SIZES['0'][1] - 18),
            ('0', 'the bottom edge at the left', 2, high - FORECAST_SIZES['0'][1] - 8))


def weather_views(drv, guard, bundle, screen, deadline=30.0):
    """Leave Radar during the fetch and the decode, take it through the
    text sizes and the screen edges, and make ROUND_TRIPS round trips.

    ``guard`` saves WEATHER_SETTINGS with PRIVATE private and has the
    package channel.  Fills Forecast as _fixture_weather() does and turns
    auto-snap off.  Every tap is on the view button, and none is sent to a
    covered button or into a Radar frame whose button would be covered.
    Then, with ``rest`` for a Radar record that reads ``view=forecast
    state=idle live_images=0 jobs=0``:

    - Radar is opened with the tile held: the record reads ``fetching``
      for FETCH_HOLD seconds with the index and the tile asked for.  A tap
      returns to Forecast, the tile is released, and the record reads rest
      at each reading for LEAVE_SETTLE seconds, with the Forecast frame
      after them.
    - Radar is opened again and tapped back as soon as its record reads
      ``decoding``; the record then reads rest within 5 s and for
      LEAVE_SETTLE seconds, with the Forecast frame after them.  An opening
      that reads ``ready`` first is repeated, DECODE_OPENINGS times at most.
    - At each text size of TEXT_SIZES the Forecast frame is as before, a
      tap one column outside each side of the view button leaves Forecast,
      and a round trip with the taps on the button's first and last column
      reads Radar ready at _radar_frame() and rest at the Forecast frame;
      the daily forecast reads the fixture's.
    - With hourly_open 1 and then 0 the Forecast frame has the size of
      FORECAST_SIZES and makes a round trip where it stands and at each of
      _edge_places().
    - ROUND_TRIPS round trips are made in the Hourly frame.  After them
      the record reads rest, the fixture has answered two requests for
      each, the frame, the unit and the fixture's Forecast are as before,
      and ``heap_live`` is within RADAR_RETAINED_MAX of the lowest of
      HEAP_READINGS readings before them, HEAP_SETTLE seconds at most later.
    - The view button is pressed and released one column outside itself,
      which leaves the view, 1 + PRESS_SAMPLES times.  The smallest
      ``pixels`` of /surface/input_timing after the first press is no more
      than PRESS_PIXELS_MAX.

    Returns the frames, the opening that met the decode, the ``heap_live``
    readings with their growth for each round trip, and the press samples.
    """
    def radar():
        return drv.read_record(RADAR, RADAR_RECORD)

    def at():
        return _widget(windows(drv), 'Weather')['frame']

    def served():
        return drv.read_record(FIXTURE, FIXTURE_RECORD)['served']

    def quiet(frame, what):
        end = drv.clock() + LEAVE_SETTLE
        while True:
            now = radar()
            if not _at_rest(now):
                raise CheckFailed(f'{what}: the Radar record reads {now}')
            if drv.clock() >= end:
                break
            drv.sleep(0.1)
        if at() != frame:
            raise CheckFailed(f'{what}: Weather is at {at()}, {frame} in Forecast before')

    def round_trip(frame, what, first=BUTTON_MIDDLE, last=BUTTON_MIDDLE):
        grown = _open_radar(drv, guard, {'id': wid, 'frame': frame}, screen, first, last)
        _poll(drv, radar, lambda r: (r['view'], r['state'], r['live_images']) == ('radar', 'ready', 1),
              deadline, f'{what}: Radar ready', refuse=_radar_error)
        _poll(drv, at, lambda now: now == grown, LIST_DEADLINE,
              f'{what}: the Forecast frame {frame} grown by half to {grown}')
        _toggle(drv, guard, {'id': wid, 'frame': grown}, last)
        _poll(drv, radar, _at_rest, 5.0, f'{what}: Forecast with no radar image after the return')
        _poll(drv, at, lambda now: now == frame, LIST_DEADLINE,
              f'{what}: the Forecast frame {frame} after the return')
        return grown

    _fixture_weather(drv, guard, bundle)
    unit = drv.read_text(WEATHER_UNIT).strip()
    window = _weather(drv)
    wid, frame = window['id'], window['frame']
    guard.defer('return Weather to Forecast', lambda: _return_to_forecast(drv, guard))
    guard.defer('turn auto-snap off before the frames are restored',
                lambda: _set(drv, AUTO_SNAP, '0'))
    _set(drv, AUTO_SNAP, '0')

    # Leave during the fetch.
    answered = served()
    grown = _open_radar(drv, guard, window, screen)

    def answered_early(now):
        if now['state'] in ('decoding', 'ready'):
            return (f'the tile was answered with {TILE_TAG} not released: the fixture package '
                    'beside the candidate does not hold it')
        return _radar_error(now)
    _poll(drv, radar, lambda r: (r['view'], r['state']) == ('radar', 'fetching')
          and served() >= answered + 2, deadline, 'Radar fetching the held tile',
          refuse=answered_early)
    drv.sleep(FETCH_HOLD)
    held = radar()
    if (held['view'], held['state'], held['live_images']) != ('radar', 'fetching', 0):
        raise CheckFailed(f'the tile was not held for {FETCH_HOLD:g} s: the Radar record reads '
                          f'{held}')
    _poll(drv, at, lambda now: now == grown, LIST_DEADLINE,
          f'the Forecast frame {frame} grown by half to {grown}')
    _toggle(drv, guard, {'id': wid, 'frame': grown})
    _poll(drv, radar, _at_rest, 5.0, 'Forecast after leaving Radar during the fetch')
    guard.release(TILE_TAG)
    quiet(frame, 'after leaving Radar during the fetch')

    # Leave during the decode.
    met = None
    for opening in range(1, DECODE_OPENINGS + 1):
        grown = _open_radar(drv, guard, {'id': wid, 'frame': frame}, screen)
        seen = _poll(drv, radar, lambda r: r['state'] in ('decoding', 'ready'), deadline,
                     'the radar tile in decoding', refuse=_radar_error, interval=0.01)
        if seen['state'] == 'decoding':
            guard.pointer('tap', *_button(grown))
            met = opening
        else:
            _toggle(drv, guard, {'id': wid, 'frame': grown})
        _poll(drv, radar, _at_rest, 5.0, 'Forecast after leaving Radar during the decode'
              if met else 'Forecast after leaving Radar ready')
        if met:
            break
    if not met:
        raise CheckFailed(f'the Radar record did not read decoding in {DECODE_OPENINGS} '
                          'openings: no tap was sent during a decode')
    quiet(frame, 'after leaving Radar during the decode')

    # The text sizes.
    for size in TEXT_SIZES:
        what = f'at text size {size}'
        _set(drv, FONT_SIZE, size, 5.0)
        _poll(drv, at, lambda now: now == frame, LIST_DEADLINE, f'{what}: Weather at {frame}')
        for inset in (BUTTON_FIRST + 1, BUTTON_LAST - 1):
            px, py = _button(frame, inset)
            over = _covering(drv, wid, px, py)
            if over:
                raise CheckFailed(f'{what}: the point {px},{py} beside the view button is under '
                                  f'{over}')
            guard.pointer('tap', px, py)
            drv.sleep(OUTSIDE_WAIT)
            now = radar()
            if not _at_rest(now):
                raise CheckFailed(f'{what}: a tap at {px},{py}, one column outside the view '
                                  f'button, left Forecast: {now}')
        round_trip(frame, what, BUTTON_FIRST, BUTTON_LAST)
        if drv.read_text(f'{WEATHER}/forecast').strip() != FORECAST['forecast']:
            raise CheckFailed(f'{what}: the daily forecast does not read the fixture\'s')

    # Hourly and Compact, where they stand and at the screen edges.
    frames = []
    hourly_frame = None
    for hourly in ('1', '0'):
        form = 'Hourly' if hourly == '1' else 'Compact'
        _set(drv, HOURLY_OPEN, hourly)
        stands = _poll(drv, at, lambda now: now[2:] == FORECAST_SIZES[hourly], LIST_DEADLINE,
                       f'{form}: a Forecast frame of {FORECAST_SIZES[hourly]}')
        if hourly == '1':
            hourly_frame = stands
        frames.append((form, stands, round_trip(stands, f'{form} at {stands[:2]}')))
        for _hourly, edge, x, y in (place for place in _edge_places(screen)
                                    if place[0] == hourly):
            placed = (x, y, *FORECAST_SIZES[hourly])
            drv.write(f'/surface/windows/{wid}/frame', ','.join(str(part) for part in placed))
            _poll(drv, at, lambda now: now == placed, LIST_DEADLINE,
                  f'{form}: Weather placed at {placed}')
            frames.append((form, placed, round_trip(placed, f'{form} near {edge}')))

    # The round trips.
    _set(drv, HOURLY_OPEN, '1')
    drv.write(f'/surface/windows/{wid}/frame', ','.join(str(part) for part in hourly_frame))
    _poll(drv, at, lambda now: now == hourly_frame, LIST_DEADLINE,
          f'Weather placed at {hourly_frame}')
    grown = _radar_frame(hourly_frame, screen)
    taps = _button(hourly_frame), _button(grown)
    for px, py in taps:
        over = _covering(drv, wid, px, py)
        if over:
            raise CheckFailed(f'the view button of Weather at {px},{py} is under {over}')
    heap_before = _lowest_heap(drv)
    answered = served()
    for trip in range(1, ROUND_TRIPS + 1):
        guard.pointer('tap', *taps[0])
        _poll(drv, radar, lambda r: (r['view'], r['state'], r['live_images']) == ('radar', 'ready', 1),
              deadline, f'Radar ready in round trip {trip} of {ROUND_TRIPS}',
              refuse=_radar_error, interval=0.02)
        guard.pointer('tap', *taps[1])
        _poll(drv, radar, _at_rest, 5.0,
              f'Forecast with no radar image after round trip {trip} of {ROUND_TRIPS}',
              interval=0.02)
    _poll(drv, at, lambda now: now == hourly_frame, LIST_DEADLINE,
          f'the Forecast frame {hourly_frame} after {ROUND_TRIPS} round trips')
    asked = served() - answered
    if asked < 2 * ROUND_TRIPS:
        raise CheckFailed(f'the fixture answered {asked} requests in {ROUND_TRIPS} round trips: '
                          'an index and a tile are asked for in each')
    heap_after = _settled_heap(drv, heap_before, f'{ROUND_TRIPS} round trips')
    now = drv.read_text(WEATHER_UNIT).strip()
    if now != unit:
        raise CheckFailed(f'{WEATHER_UNIT} reads {now} after the round trips, {unit} before')
    fixture_forecast(drv, 1.0)

    # A press on the view button.
    inside, outside = _button(hourly_frame, BUTTON_LAST + 2), _button(hourly_frame, BUTTON_LAST - 4)
    samples = []
    for _press in range(1 + PRESS_SAMPLES):
        before = _pairs(drv, INPUT_TIMING)['input_frame']
        guard.pointer('down', *inside)
        sample = _poll(drv, lambda: _pairs(drv, INPUT_TIMING),
                       lambda now: now['input_frame'] != before, 2.0,
                       f'a frame after the press on the view button at {inside}')
        guard.pointer('up', *outside)
        drv.sleep(0.25)
        samples.append(int(sample['pixels']))
        now = radar()
        if not _at_rest(now):
            raise CheckFailed(f'a press at {inside} released at {outside}, outside the view '
                              f'button, left Forecast: {now}')
    if min(samples[1:]) > PRESS_PIXELS_MAX:
        raise CheckFailed(f'a press on the view button repainted {min(samples[1:])} pixels at '
                          f'the least, more than the {PRESS_PIXELS_MAX} of the button')
    return {'frames': frames, 'decode_met_at_opening': met, 'round_trips': ROUND_TRIPS,
            'heap_before': heap_before, 'heap_after': heap_after,
            'heap_per_trip': (heap_after - heap_before) / ROUND_TRIPS, 'press_pixels': samples}


# The reading position in the News reader

NEWS_STATE = '/surface/news/state'
NEWS_STATUS = '/surface/widgets/news/status'
NEWS_RELOAD = '/surface/widgets/news/reload'
# The /surface/launch ID of the News reader and the title of its window.
NEWS_PROGRAM, NEWS_TITLE = 'news', 'TikuNews'
# The tag the fixture map gives the photo of the first article.
PHOTO_TAG = 'photo'
# The pixels one move scrolls the article, and the move the photo is released
# after: by then the article has scrolled RELEASE_AT * SCROLL_STEP pixels,
# past the place the photo takes below a headline of up to three lines.
SCROLL_STEP = 120
RELEASE_AT = 3
# The most moves the article may take from the release to its end.
SCROLL_MOVES_MAX = 40
# Seconds a move is given to show in the reading record.
MOVE_DEADLINE = 1.0
# The press point of a move, from the right and the bottom edge of the
# reader's frame: in the article, left of its scroll bar.
ARTICLE_INSET = (150, 110)
# The rows the top of the frame keeps above a move's highest point.
ARTICLE_TOP = 60
NEWS_RECORD = driver.Schema('surface.news', 1, (
    _F('article', 'int', lo=-1), _F('scroll_y', 'int'), _F('anchor_line', 'int', lo=-1),
    _F('anchor_y', 'int'),
    _F('photo_state', 'enum', choices=('idle', 'loading', 'ready', 'error')), _F('photo_h')),
    stamped=True)


def own_news(drv, before, deadline=30.0):
    """Ask the News widget for its own feed when its status differs from
    ``before``, the text read before the fixture was armed, and wait for the
    status to change again.  The reader hands a feed it loads to a widget set
    to the same URL."""
    now = drv.read_text(NEWS_STATUS)
    if now == before:
        return
    drv.write(NEWS_RELOAD, '1')
    end = drv.clock() + deadline
    while drv.read_text(NEWS_STATUS) == now:
        if drv.clock() >= end:
            raise CheckFailed(f'the status of the News widget did not change {deadline:g} s '
                              'after the widget was asked to fetch its own feed again')
        drv.sleep(0.5)


def _reading(drv):
    return drv.read_record(NEWS_STATE, NEWS_RECORD)


def _position(record):
    return f'line {record["anchor_line"]} at y {record["anchor_y"]}'


def _move(drv, guard, point, travel, before):
    """Drag from ``point`` up by ``travel`` pixels, down when negative, in
    one move, and return the first reading record whose ``scroll_y`` differs
    from that of ``before``, or the reading at MOVE_DEADLINE."""
    x, y = point
    guard.pointer('down', x, y)
    guard.pointer('move', x, y - travel)
    guard.pointer('up', x, y - travel)
    end = drv.clock() + MOVE_DEADLINE
    while True:
        now = _reading(drv)
        if now['scroll_y'] != before['scroll_y'] or drv.clock() >= end:
            return now
        drv.sleep(0.1)


def _open_reader(drv, known, photo, deadline):
    """Launch the News reader and wait for its window and for the first
    article with its photo ``photo``, ``loading`` or ``ready``.  Returns the
    window's row, the press point of a move and the reading record."""
    drv.write(programs.LAUNCH, NEWS_PROGRAM)
    opened = _poll(drv, lambda: [r for r in windows(drv) if r['id'] not in known],
                   lambda rows: len(rows) == 1 and rows[0]['title'] == NEWS_TITLE
                   and not rows[0]['widget'], deadline, 'one new window titled ' + NEWS_TITLE)[0]

    def refuse(record):
        if record['photo_state'] == 'error':
            return 'the photo was not loaded'
        if photo == 'loading' and record['photo_state'] == 'ready':
            return (f'the photo arrived with {PHOTO_TAG} not released: the fixture package is '
                    'not the one built from this map')
        return None

    def shown(record):
        return (record['article'] == 0 and record['photo_state'] == photo
                and record['anchor_line'] >= 0 and (photo == 'loading') == (record['photo_h'] == 0))
    _poll(drv, lambda: _reading(drv), shown, deadline,
          f'the first article with its photo {photo}', refuse)
    drv.sleep(0.2)
    record = _reading(drv)
    if not shown(record) or record['scroll_y'] != 0:
        raise CheckFailed(f'the first article opened with its photo {photo} reads {record}; '
                          'scroll_y 0 and that photo expected')
    x, y, w, h = opened['frame']
    point = (x + w - ARTICLE_INSET[0], y + h - ARTICLE_INSET[1])
    if point[1] - SCROLL_STEP < y + ARTICLE_TOP or point[0] < x:
        raise CheckFailed(f'{NEWS_TITLE} at {opened["frame"]} is too small for a move of '
                          f'{SCROLL_STEP} px in its article')
    over = _covering(drv, opened['id'], *point)
    if over:
        raise CheckFailed(f'the point {point[0]},{point[1]} of the article in {NEWS_TITLE} at '
                          f'{opened["frame"]} is under {over}')
    return opened, point, record


def _close_reader(drv, window, deadline=programs.CLOSE_DEADLINE):
    drv.write(f'/surface/windows/{window["id"]}/close', '1')
    _poll(drv, lambda: (any(r['id'] == window['id'] for r in windows(drv)), _reading(drv)),
          lambda seen: not seen[0] and seen[1]['article'] == -1, deadline,
          f'{NEWS_TITLE} closed and no article in the reading record')


def news_reading(drv, guard, bundle, deadline=15.0):
    """Scroll the first article of the fixture's feed while its photo
    arrives, and again with the photo there from the start.

    ``guard`` has the package channel.  Requires no News reader open: the
    check opens its own on the reader's first feed, which the fixture map
    answers with three articles, the first with a photo tagged PHOTO_TAG.

    - With the photo held the article opens at ``scroll_y`` 0 with the photo
      ``loading``; each of RELEASE_AT moves scrolls SCROLL_STEP pixels and
      the photo stays ``loading``.
    - PHOTO_TAG is released.  Within ``deadline`` the photo is ``ready``
      with a height, and ``anchor_line`` and ``anchor_y`` read as before the
      release.
    - Each further move scrolls SCROLL_STEP pixels until one scrolls fewer
      and the next none: the end, within SCROLL_MOVES_MAX moves.
    - The reader is closed and opened again; the photo is ``ready`` at once.
      After RELEASE_AT moves and one more of the pixels ``scroll_y`` changed
      by when the photo arrived, the reading record equals the first
      reader's after the arrival, and after each further move it equals the
      first reader's after that move, to the end.
    - The fixture answered at least four requests and took one release, and
      once the reader is closed ``heap_live`` reads no more than
      RADAR_RETAINED_MAX over its lowest reading before the check.

    A move that scrolls nothing reads the same at the end and where the
    scroll has stopped short of it; the second reader tells the two apart
    where the photo's arrival is the cause.  The reader opens where the
    desktop places it.  When the News widget's status changes during the
    check, own_news() asks for the widget's own feed once the guard has
    restored the desktop.  Returns the frame, the positions and the heap
    readings.
    """
    if any(row['title'] == NEWS_TITLE and not row['widget'] for row in windows(drv)):
        raise CheckFailed(f'{NEWS_TITLE} is open: the check opens and closes its own reader and '
                          'leaves this one as it finds it')
    status = drv.read_text(NEWS_STATUS)
    guard.defer('fetch the own feed of the News widget', lambda: own_news(drv, status),
                restored=True)
    heap = _lowest_heap(drv)
    guard.arm(guard.fixtures(bundle))
    start = drv.read_record(FIXTURE, FIXTURE_RECORD)
    known = {row['id'] for row in windows(drv)}

    def step(point, at, n, photo, what):
        now = _move(drv, guard, point, SCROLL_STEP, at)
        if (now['scroll_y'] != n * SCROLL_STEP or now['article'] != 0
                or now['photo_state'] != photo):
            raise CheckFailed(f'move {n} of {SCROLL_STEP} px {what}: the reader reads {now}; '
                              f'scroll_y {n * SCROLL_STEP} and the photo {photo} expected')
        return now

    window, point, at = _open_reader(drv, known, 'loading', deadline)
    for n in range(1, RELEASE_AT + 1):
        at = step(point, at, n, 'loading', 'with the photo held')
    before = at
    guard.release(PHOTO_TAG)
    _poll(drv, lambda: _reading(drv), lambda r: r['photo_state'] == 'ready' and r['photo_h'] > 0,
          deadline, f'the photo in the article after {PHOTO_TAG} was released',
          lambda r: 'the photo was not loaded' if r['photo_state'] == 'error' else None)
    drv.sleep(0.2)
    arrived = _reading(drv)
    if (arrived['article'], arrived['anchor_line'], arrived['anchor_y']) != (
            0, before['anchor_line'], before['anchor_y']):
        raise CheckFailed(f'the reading position moved when the photo arrived: {_position(before)} '
                          f'before, {_position(arrived)} after; the reader reads {arrived}',
                          NEWS_PLACE)
    shift = arrived['scroll_y'] - before['scroll_y']
    later, at, short = [], arrived, False
    while True:
        now = _move(drv, guard, point, SCROLL_STEP, at)
        moved = now['scroll_y'] - at['scroll_y']
        if any(now[key] != arrived[key] for key in ('article', 'photo_state', 'photo_h')):
            raise CheckFailed(f'move {RELEASE_AT + len(later) + 1} after the photo arrived: the '
                              f'reader reads {now}')
        later.append(now)
        if moved == 0:
            break
        if short or not 0 < moved <= SCROLL_STEP:
            raise CheckFailed(f'move {RELEASE_AT + len(later)} scrolled {moved} px from '
                              f'{at["scroll_y"]}'
                              + (f' after one that scrolled fewer than {SCROLL_STEP}: only the '
                                 'last move before the end scrolls fewer' if short
                                 else f'; {SCROLL_STEP} expected, or fewer at the end'))
        short = moved < SCROLL_STEP
        if len(later) >= SCROLL_MOVES_MAX:
            raise CheckFailed(f'the article has not ended {SCROLL_MOVES_MAX} moves after the '
                              f'photo arrived: the reader reads {now}')
        at = now
    served = drv.read_record(FIXTURE, FIXTURE_RECORD)
    if served['released'] - start['released'] != 1:
        raise CheckFailed(f'the fixture counts {served["released"] - start["released"]} releases '
                          f'after the one of {PHOTO_TAG}: {served}')
    _close_reader(drv, window)

    again, point, at = _open_reader(drv, known, 'ready', deadline)
    if at['photo_h'] != arrived['photo_h'] or again['frame'] != window['frame']:
        raise CheckFailed(f'the second reader opened at {again["frame"]} with a photo '
                          f'{at["photo_h"]} px high; the first at {window["frame"]} with one of '
                          f'{arrived["photo_h"]} px')
    for n in range(1, RELEASE_AT + 1):
        at = step(point, at, n, 'ready', 'with the photo there from the start')
    if shift:
        at = _move(drv, guard, point, shift, at)
    if at != arrived:
        raise CheckFailed(f'{RELEASE_AT} moves and {shift} px with the photo there from the start '
                          f'read {at}; the reader read {arrived} when the photo arrived at move '
                          f'{RELEASE_AT}')
    for n, want in enumerate(later, RELEASE_AT + 1):
        at = _move(drv, guard, point, SCROLL_STEP, at)
        if at != want:
            raise CheckFailed(f'move {n} with the photo there from the start reads {at}; {want} '
                              'where the photo arrived on the way')
    _close_reader(drv, again)
    served = drv.read_record(FIXTURE, FIXTURE_RECORD)
    if served['served'] - start['served'] < 4:
        raise CheckFailed(f'the fixture answered {served["served"] - start["served"]} requests; '
                          f'each reader asks for the feed and the photo: {served}')
    after = _settled_heap(drv, heap, 'two readers')
    return {'frame': window['frame'], 'released_at': before['scroll_y'], 'shift': shift,
            'photo_h': arrived['photo_h'], 'anchor': (arrived['anchor_line'], arrived['anchor_y']),
            'moves': RELEASE_AT + len(later), 'end': later[-1]['scroll_y'],
            'heap_before': heap, 'heap_after': after}


# Drag

CHECKPOINTS = ((40, 0), (80, 30), (120, 60))


def held_drag(drv, guard, program, launch_deadline=5.0):
    """Drag the Weather widget from partly behind a program window, holding
    at each checkpoint.

    ``guard`` saves DRAG_SETTINGS.  Launches ``program``, a /surface/launch
    ID, and waits for its window; turns both snap settings off; places
    Weather across the program's left edge; presses 20 pixels inside the
    widget's left edge, at the first row of PRESS_ROWS that no window
    covers, and moves through CHECKPOINTS.  At each, within LIST_DEADLINE, the
    widget's frame lies within DRAG_SLOP of its start moved by the pointer's
    displacement, the program's frame is unchanged and the two keep their
    order in the list.  LIST_DEADLINE after the release the widget is where
    it was held.  Returns the frames seen.
    """
    before = {row['id'] for row in windows(drv)}
    drv.write('/surface/launch', program)
    opened = _poll(drv, lambda: [r for r in windows(drv) if r['id'] not in before and not r['widget']],
                   lambda rows: len(rows) == 1, launch_deadline, f'one new window for {program}')[0]
    _set(drv, SNAP_ON_RELEASE, '0')
    _set(drv, AUTO_SNAP, '0')
    widget = _weather(drv)
    px, py, _pw, _ph = opened['frame']
    _x, _y, w, h = widget['frame']
    start = (max(px - w // 2, 0), py + 40, w, h)
    if start[0] + 20 >= px:
        raise CheckFailed(f'{program} at {opened["frame"]} leaves no free part of Weather '
                          f'at {start} to press on')
    drv.write(f'/surface/windows/{widget["id"]}/frame', ','.join(str(v) for v in start))

    def pair():
        rows = {row['id']: row for row in windows(drv)}
        return rows.get(widget['id']), rows.get(opened['id'])
    placed, under = _poll(drv, pair, lambda p: p[0] and p[1] and p[0]['frame'] == start,
                          LIST_DEADLINE, f'Weather placed at {start}')
    below = placed['index'] < under['index']
    covered = []
    for row in PRESS_ROWS:
        grab = (start[0] + 20, start[1] + row)
        over = _covering(drv, widget['id'], *grab) if row < h else 'its own lower edge'
        if not over:
            break
        covered.append(f'{grab[0]},{grab[1]} under {over}')
    else:
        raise CheckFailed(f'no point of Weather at {start} to press on is clear: '
                          + '; '.join(covered))
    seen = []
    guard.pointer('down', *grab)
    for dx, dy in CHECKPOINTS:
        guard.pointer('move', grab[0] + dx, grab[1] + dy)
        want = (start[0] + dx, start[1] + dy)

        def held(p, want=want):
            return (p[0] and abs(p[0]['frame'][0] - want[0]) <= DRAG_SLOP
                    and abs(p[0]['frame'][1] - want[1]) <= DRAG_SLOP)
        moved, under = _poll(drv, pair, held, LIST_DEADLINE,
                             f'Weather held near {want} at checkpoint {dx},{dy}',
                             check=DRAG_FOLLOWS)
        if under is None or under['frame'] != opened['frame']:
            raise CheckFailed(f'{program} moved during the drag: {under}')
        if (moved['index'] < under['index']) != below or moved['frame'][2:] != (w, h):
            raise CheckFailed(f'Weather changed its order or size at checkpoint {dx},{dy}: '
                              f'{moved}, {program} at index {under["index"]}')
        seen.append(moved['frame'])
    guard.pointer('up', grab[0] + CHECKPOINTS[-1][0], grab[1] + CHECKPOINTS[-1][1])
    drv.sleep(LIST_DEADLINE)
    rest = pair()[0]
    if rest is None or rest['frame'] != seen[-1]:
        raise CheckFailed(f'Weather at {rest and rest["frame"]} after the release, held at '
                          f'{seen[-1]} with snapping off')
    return {'program': opened['id'], 'start': start, 'held': seen}


# Drags under the snap settings

SNAP_SETTINGS = (SNAP_ON_RELEASE, AUTO_SNAP, WEATHER_OPEN, programs.CLOCK_OPEN)
SNAP_PAIRS = (('0', '0'), ('0', '1'), ('1', '0'), ('1', '1'))
# A release moves a widget at most this far along each axis to align it.
SNAP_REACH = 11
# How long the widgets may take to rest after a setting or a release.
SNAP_SETTLE = 3.0
# Offsets inside the widget's frame at which a press is tried: each column
# of PRESS_COLUMNS, in order, with each row of PRESS_ROWS.
PRESS_COLUMNS = (20, 8, 60, 143, 226, 266, 278)
PRESS_ROWS = (172, 60, 300, 120, 240, 330)
# The gap the desktop keeps between a widget and the edge of its work area.
SNAP_MARGIN = 12


def _overlap(a, b):
    return a[0] < b[0] + b[2] and b[0] < a[0] + a[2] and a[1] < b[1] + b[3] and b[1] < a[1] + a[3]


def _widgets(drv):
    """The frames of the visible widgets by window ID."""
    return {row['id']: row['frame'] for row in windows(drv) if row['widget'] and not row['hidden']}


def _rested(drv, deadline=SNAP_SETTLE):
    """Return the widgets' frames once two readings 0.4 s apart agree."""
    end = drv.clock() + deadline
    last = _widgets(drv)
    while True:
        drv.sleep(0.4)
        now = _widgets(drv)
        if now == last:
            return now
        if drv.clock() >= end:
            raise CheckFailed(f'the widgets still move {deadline:g} s on: {last} then {now}')
        last = now


def _overlapping(frames):
    """The first two widgets of ``frames`` that overlap, or None."""
    ids = sorted(frames)
    for n, a in enumerate(ids):
        for b in ids[n + 1:]:
            if _overlap(frames[a], frames[b]):
                return a, b
    return None


def _apart(drv, what, setting='auto-snap'):
    """Wait up to SNAP_SETTLE for no two widgets to overlap, then for the
    widgets to rest, and return their frames.  ``setting`` names the
    setting that is on in the failure."""
    _poll(drv, lambda: _widgets(drv), lambda frames: not _overlapping(frames), SNAP_SETTLE,
          f'{what}: no two widgets overlapping with {setting} on')
    return _rested(drv)


def _place_over(size, other, screen):
    """Return a corner at which a widget of ``size`` covers 40 columns and
    30 rows, or more, of the frame ``other`` and lies on ``screen`` below
    its top 32 rows."""
    w, h = size
    for y in (other[1] + 30, other[1] + 30 - h):
        for x in (other[0] + 40, other[0] + 40 - w):
            if 0 <= x and x + w <= screen[0] and 32 <= y and y + h <= screen[1]:
                return x, y
    raise CheckFailed(f'no place on the screen where a widget of {w} x {h} covers a corner of '
                      f'the widget at {other}')


def _deskbar(drv):
    return tuple(int(part) for part in drv.read_text(programs.DESKBAR_FRAME).strip().split(','))


def _left_margin(drv, screen):
    """The x a widget released near the left edge of the work area aligns
    to: SNAP_MARGIN right of the screen's edge, or of an upright Deskbar in
    the left half of the screen."""
    x, _, w, h = _deskbar(drv)
    if w > 0 and h > w and x <= screen[0] // 2:
        return max(SNAP_MARGIN, x + w + SNAP_MARGIN)
    return SNAP_MARGIN


def _press_point(drv, wid, travel, screen):
    """Return a point of widget ``wid`` that nothing covers, by
    _covering(), and from which a pointer moved by ``travel`` stays on
    ``screen``."""
    frame = _widgets(drv)[wid]
    for ox in PRESS_COLUMNS:
        for oy in PRESS_ROWS:
            px, py = frame[0] + ox, frame[1] + oy
            ex, ey = px + travel[0], py + travel[1]
            if (ox < frame[2] and oy < frame[3] and 0 <= ex < screen[0] and 0 <= ey < screen[1]
                    and not _covering(drv, wid, px, py)):
                return px, py
    raise CheckFailed(f'no point of widget {wid} at {frame} is clear of the windows above it and '
                      f'the Deskbar for a drag by {travel}')


def _drag(drv, guard, wid, travel, screen):
    """Press widget ``wid``, move the pointer by ``travel`` in three steps
    and return the point of the last move."""
    px, py = _press_point(drv, wid, travel, screen)
    guard.pointer('down', px, py)
    for step in (1, 2, 3):
        at = px + travel[0] * step // 3, py + travel[1] * step // 3
        guard.pointer('move', *at)
    return at


def snap_drags(drv, guard, screen):
    """Drag the Weather widget under each pair of the two snap settings.

    ``guard`` saves SNAP_SETTINGS.  Weather is put above the other widgets,
    and with no other widget shown the check opens the Clock widget.  Auto-snap is turned off before the guard
    restores the frames, since with it on the desktop moves the widgets
    when two of them overlap.  For each pair of SNAP_PAIRS, auto-snap then
    snap on release:

    - with auto-snap on, no two widgets overlap within SNAP_SETTLE of the
      two writes;
    - a short drag ends 7 pixels right of and below the place Weather
      rested in, with auto-snap on, or with its left edge 7 pixels right of
      the place _left_margin() names, with it off.  Released with snap on
      release off, Weather rests where it was held; with it on, it rests
      elsewhere, no more than SNAP_REACH from there on each axis;
    - a long drag ends with Weather at the place _place_over() names on
      another widget.  With auto-snap off it is held there and rests
      there, with snap on release off, or within SNAP_REACH of there on
      each axis.  With auto-snap on, no two widgets overlap within
      SNAP_SETTLE of the release.

    A resting place is read LIST_DEADLINE after the release, once two
    readings agree.  Returns the frames read for each pair.
    """
    guard.defer('turn auto-snap off before the frames are restored',
                lambda: _set(drv, AUTO_SNAP, '0'))
    weather = _weather(drv)['id']
    if len(_widgets(drv)) < 2:
        _set(drv, programs.CLOCK_OPEN, '1')
        _poll(drv, lambda: _widgets(drv), lambda frames: len(frames) >= 2, 2.0,
              'a second widget after the Clock was opened')
    seen = {}
    for auto, release in SNAP_PAIRS:
        name = f'auto_snap={auto} snap_on_release={release}'
        _set(drv, AUTO_SNAP, auto)
        _set(drv, SNAP_ON_RELEASE, release)
        frames = _apart(drv, name) if auto == '1' else _rested(drv)
        # The short drag.
        if auto == '1':
            travel = (7, 7)
        else:
            x, y, w, h = frames[weather]
            start = (_left_margin(drv, screen) + 47, y, w, h)
            drv.write(f'/surface/windows/{weather}/frame', ','.join(str(v) for v in start))
            _poll(drv, lambda: _widgets(drv).get(weather), lambda frame: frame == start,
                  LIST_DEADLINE, f'{name}: Weather placed at {start}')
            travel = (-40, 0)
        before = _widgets(drv)[weather]
        want = (before[0] + travel[0], before[1] + travel[1], *before[2:])
        at = _drag(drv, guard, weather, travel, screen)
        held = _poll(drv, lambda: _widgets(drv).get(weather), lambda frame: frame == want,
                     LIST_DEADLINE, f'{name}: Weather held at {want}')
        guard.pointer('up', *at)
        drv.sleep(LIST_DEADLINE)
        short = _rested(drv)[weather]
        moved = max(abs(short[0] - held[0]), abs(short[1] - held[1]))
        if release == '0' and short != held:
            raise CheckFailed(f'{name}: Weather held at {held} rests at {short} with snap on '
                              'release off')
        if release == '1' and (short[2:] != held[2:] or not 1 <= moved <= SNAP_REACH):
            raise CheckFailed(f'{name}: Weather held at {held} rests at {short} with snap on '
                              f'release on; a move of 1 to {SNAP_REACH} on an axis expected')
        # The long drag, onto another widget.
        frames = _widgets(drv)
        other = next(wid for wid in sorted(frames) if wid != weather)
        target = _place_over(frames[weather][2:], frames[other], screen)
        travel = (target[0] - frames[weather][0], target[1] - frames[weather][1])
        at = _drag(drv, guard, weather, travel, screen)
        if auto == '0':
            _poll(drv, lambda: _widgets(drv).get(weather), lambda frame: frame[:2] == target,
                  LIST_DEADLINE, f'{name}: Weather held at {target} over widget {other}')
        guard.pointer('up', *at)
        if auto == '1':
            frames = _apart(drv, f'{name}: after Weather was released over widget {other}')
        else:
            drv.sleep(LIST_DEADLINE)
            frames = _rested(drv)
        rest = frames[weather]
        if auto == '0':
            reach = SNAP_REACH if release == '1' else 0
            if abs(rest[0] - target[0]) > reach or abs(rest[1] - target[1]) > reach:
                raise CheckFailed(f'{name}: Weather released at {target} over widget {other} '
                                  f'rests at {rest} with auto-snap off')
        seen[name] = {'short': [held, short], 'long': [target, rest]}
    return seen


# Widgets mode

THEME = '/surface/theme'
WIDGET_MODE = '/surface/widget_mode'
MODE_SETTINGS = (THEME, WIDGET_MODE, SNAP_ON_RELEASE, AUTO_SNAP, programs.CLOCK_OPEN)
THEMES = ('light', 'dark')
# A theme switch repaints the screen before the node reads the new theme.
THEME_DEADLINE = 5.0
# The pairs of auto-snap and snap on release written in turn inside Widgets
# mode.  Each differs from the pair before in one setting, and each setting
# changes once to 0 and once to 1 while the other holds the opposite value.
MODE_SNAPS = (('0', '0'), ('1', '0'), ('1', '1'), ('0', '1'), ('0', '0'), ('0', '1'), ('1', '1'),
              ('1', '0'))


def _mode_rows(drv, known):
    """The rows of the windows in ``known`` as (ID, frame, hidden, widget)."""
    return [(row['id'], row['frame'], row['hidden'], row['widget'])
            for row in windows(drv) if row['id'] in known]


def _in_mode(drv, mode, rest, what, theme):
    """Write ``mode`` to WIDGET_MODE and wait LIST_DEADLINE for the windows
    of ``rest`` to read as there, with each program hidden in mode 1 and
    none in mode 0, each widget shown, and the frames and the order of
    ``rest``.  The theme must then read ``theme``."""
    _set(drv, WIDGET_MODE, mode)
    want = [(wid, frame, mode == '1' and not widget, widget) for wid, frame, _h, widget in rest]
    _poll(drv, lambda: _mode_rows(drv, {row[0] for row in rest}), lambda rows: rows == want,
          LIST_DEADLINE, f'{what}: the windows as (ID, frame, hidden, widget) {want}')
    now = drv.read_text(THEME).strip()
    if now != theme:
        raise CheckFailed(f'{what}: {THEME} reads {now}, {theme} before')


def _apart_by_mode(drv, rest):
    """Turn the widgets on the Desktop off, and back on at the end.

    With them off, each widget of ``rest`` is hidden on the Desktop and each
    program shown, before Widgets mode is entered and after it is left;
    inside, each program is hidden and each widget shown.  The frames and
    the order stay as in ``rest``.
    """
    ids = {row[0] for row in rest}
    _set(drv, ON_DESKTOP, '0')
    for mode, what in (('0', 'before Widgets mode'), ('1', 'inside Widgets mode'),
                       ('0', 'after Widgets mode')):
        _set(drv, WIDGET_MODE, mode)
        want = [(wid, frame, widget != (mode == '1'), widget) for wid, frame, _h, widget in rest]
        _poll(drv, lambda: _mode_rows(drv, ids), lambda rows, want=want: rows == want,
              LIST_DEADLINE, f'no widgets on the Desktop, {what}: the windows as '
                             f'(ID, frame, hidden, widget) {want}')
    _set(drv, ON_DESKTOP, '1')
    _poll(drv, lambda: _mode_rows(drv, ids), lambda rows: rows == list(rest), LIST_DEADLINE,
          f'widgets on the Desktop again: the windows as (ID, frame, hidden, widget) {rest}')


def _entering_arranges(drv, screen):
    """Enter Widgets mode with one widget placed over another, under each
    value of snap on enter.

    Called outside Widgets mode, and returns there with snap on enter off.
    Auto-snap is turned off, and with one widget shown the Clock widget is
    opened.  The widget with the lowest ID is placed where _place_over()
    names over the next.  Then:

    - with snap on enter off, the widgets rest as placed LIST_DEADLINE
      after Widgets mode is entered and after it is left;
    - snap on enter written 1 outside Widgets mode moves no widget;
    - with it on, no two widgets overlap within SNAP_SETTLE of entering
      Widgets mode, and snap on enter still reads 1.  The widget placed
      over the other again inside the mode rests there, and leaving the
      mode moves no widget.  This is done twice.

    Returns the frames read after each of the two entries.
    """
    _set(drv, AUTO_SNAP, '0')
    if len(_widgets(drv)) < 2:
        _set(drv, programs.CLOCK_OPEN, '1')
        _poll(drv, lambda: _widgets(drv), lambda frames: len(frames) >= 2, 2.0,
              'a second widget after the Clock was opened')

    def cover(what):
        frames = _rested(drv)
        top, under = sorted(frames)[:2]
        want = (*_place_over(frames[top][2:], frames[under], screen), *frames[top][2:])
        drv.write(f'/surface/windows/{top}/frame', ','.join(str(v) for v in want))
        _poll(drv, lambda: _widgets(drv).get(top), lambda frame: frame == want, LIST_DEADLINE,
              f'{what}: widget {top} placed at {want} over widget {under}')
        return _widgets(drv)

    def held(placed, what):
        drv.sleep(LIST_DEADLINE)
        now = _rested(drv)
        if now != placed:
            raise CheckFailed(f'{what}: the widgets read {now}, placed as {placed}')

    off, on = 'snap on enter off', 'snap on enter on'
    placed = cover(off)
    _set(drv, WIDGET_MODE, '1')
    held(placed, f'{off}: {LIST_DEADLINE:g} s after Widgets mode was entered')
    _set(drv, WIDGET_MODE, '0')
    held(placed, f'{off}: after Widgets mode was left')
    _set(drv, SNAP_ON_ENTER, '1')
    held(placed, f'{on}: outside Widgets mode')
    seen = []
    for turn in ('first', 'second'):
        _set(drv, WIDGET_MODE, '1')
        seen.append(_apart(drv, f'{on}: Widgets mode entered the {turn} time', 'snap on enter'))
        now = drv.read_text(SNAP_ON_ENTER).strip()
        if now != '1':
            raise CheckFailed(f'{SNAP_ON_ENTER} reads {now} inside Widgets mode, entered the '
                              f'{turn} time with 1 written')
        placed = cover(f'{on}: inside Widgets mode')
        held(placed, f'{on}: inside Widgets mode')
        _set(drv, WIDGET_MODE, '0')
        held(placed, f'{on}: after Widgets mode was left')
    _set(drv, SNAP_ON_ENTER, '0')
    return seen


def mode_round_trips(drv, guard, program, screen, launch_deadline=5.0):
    """Enter and leave Widgets mode under each theme and snap setting.

    ``guard`` saves MODE_SETTINGS.  The check reads snap on enter and turns
    it off, leaves Widgets mode when the desktop is in it, launches
    ``program``, a /surface/launch ID, and waits for its window.  Before
    the guard restores the windows it turns auto-snap and snap on enter
    off, leaves Widgets mode and writes the saved theme back.  Snap on
    enter is written back after the guard has restored the settings and
    the windows: a desktop the guard puts back into Widgets mode with it
    on would arrange the widgets the guard had placed.  Then:

    - under each theme of THEMES, entering Widgets mode hides each program
      window and no widget, and leaving it shows them again; each time the
      frames and the order of the windows are as before and the theme is
      the one written;
    - the theme written inside Widgets mode holds there and LIST_DEADLINE
      after leaving it;
    - inside Widgets mode each pair of MODE_SNAPS is written, which after
      the first is a write to one setting, and both settings read as the
      pair; the last pair still reads so LIST_DEADLINE after leaving;
    - _apart_by_mode(), with auto-snap off;
    - _entering_arranges() on ``screen``, a (width, height).

    Returns the IDs of the program windows hidden, the theme switches and
    the widgets' frames after each entry that arranged them.
    """
    theme = drv.read_text(THEME).strip()
    enter = drv.read_text(SNAP_ON_ENTER).strip()

    def back():
        _set(drv, AUTO_SNAP, '0')
        _set(drv, ON_DESKTOP, '1')
        _set(drv, SNAP_ON_ENTER, '0')
        _set(drv, WIDGET_MODE, '0')
        _set(drv, THEME, theme, THEME_DEADLINE)
    guard.defer('turn auto-snap and snap on enter off, show the widgets on the Desktop, leave '
                'Widgets mode and restore the theme before the windows', back)
    guard.defer('write snap on enter back after the windows',
                lambda: _set(drv, SNAP_ON_ENTER, enter), restored=True)
    _set(drv, SNAP_ON_ENTER, '0')
    _set(drv, WIDGET_MODE, '0')
    before = {row['id'] for row in windows(drv)}
    drv.write('/surface/launch', program)
    _poll(drv, lambda: [r for r in windows(drv) if r['id'] not in before and not r['widget']],
          lambda rows: len(rows) == 1, launch_deadline, f'one new window for {program}')
    rest = [(row['id'], row['frame'], False, row['widget']) for row in windows(drv)]
    hidden = [row['id'] for row in windows(drv) if row['hidden']]
    if hidden:
        raise CheckFailed(f'windows {", ".join(hidden)} are hidden outside Widgets mode')
    switches = []
    for name in THEMES:
        _set(drv, THEME, name, THEME_DEADLINE)
        _in_mode(drv, '1', rest, f'Widgets mode entered under the {name} theme', name)
        _in_mode(drv, '0', rest, f'Widgets mode left under the {name} theme', name)
        switches.append(name)
    first, second = THEMES
    _set(drv, THEME, first, THEME_DEADLINE)
    _in_mode(drv, '1', rest, f'Widgets mode entered under the {first} theme', first)
    _set(drv, THEME, second, THEME_DEADLINE)
    _in_mode(drv, '1', rest, f'the {second} theme written inside Widgets mode', second)
    _in_mode(drv, '0', rest, f'Widgets mode left with the {second} theme written inside it',
             second)
    drv.sleep(LIST_DEADLINE)
    now = drv.read_text(THEME).strip()
    if now != second:
        raise CheckFailed(f'{THEME} reads {now} {LIST_DEADLINE:g} s after Widgets mode was left '
                          f'with {second} written inside it')
    switches += [first, second + ' inside']

    def snaps(what, auto, release):
        now = drv.read_text(AUTO_SNAP).strip(), drv.read_text(SNAP_ON_RELEASE).strip()
        if now != (auto, release):
            raise CheckFailed(f'{what}: auto_snap and snap_on_release read {now[0]} and {now[1]}, '
                              f'{auto} and {release} written')
    _set(drv, WIDGET_MODE, '1')
    auto, release = MODE_SNAPS[0]
    _set(drv, AUTO_SNAP, auto)
    _set(drv, SNAP_ON_RELEASE, release)
    for pair in MODE_SNAPS[1:]:
        if pair[0] != auto:
            _set(drv, AUTO_SNAP, pair[0])
        else:
            _set(drv, SNAP_ON_RELEASE, pair[1])
        auto, release = pair
        snaps('inside Widgets mode', auto, release)
    _set(drv, WIDGET_MODE, '0')
    drv.sleep(LIST_DEADLINE)
    snaps(f'{LIST_DEADLINE:g} s after Widgets mode was left', auto, release)
    _set(drv, AUTO_SNAP, '0')
    _apart_by_mode(drv, [(row['id'], row['frame'], False, row['widget']) for row in windows(drv)])
    return {'programs': [wid for wid, _f, _h, widget in rest if not widget], 'themes': switches,
            'arranged': _entering_arranges(drv, screen)}


# Forced failure

def state(drv, settings):
    """Return what a guard restores, for comparison: the windows without
    their list order, each setting as a digest, the package IDs, the fixture
    source's state and package, and the Radar record."""
    return {
        'windows': sorted((r['id'], r['focused'], r['frame'], r['hidden']) for r in windows(drv)),
        'settings': {path: hashlib.sha256(drv.read_text(path).encode()).hexdigest()[:16]
                     for path in settings},
        'packages': sorted(row[0] for row in drv.read_list(PACKAGES, 4)),
        'fixture': [drv.read_record(FIXTURE, FIXTURE_RECORD)[key] for key in ('state', 'package')],
        'radar': drv.read_record(RADAR, RADAR_RECORD),
    }


# The offline claim

NET_STATE = '/sys/net/state'
NET_GENERATION = '/sys/net/generation'
# The nodes that count the frames an image has sent to the network, by
# board.  The P4X image has none.  A board without an entry has no check
# that arms a fixture, so offline() is not asked about it.
SENT_FRAMES = {'p4x_function_ev': ()}


def offline(guards, counters):
    """Say whether the board proves that a check ran without the network.

    ``guards`` are the check's guards that armed a fixture package, each
    with its readings of NET_STATE, NET_GENERATION and ``counters``, the
    board's sent-frame counters, from the arming and from before the
    disarming.  The claim is proven when the fixture refused no request,
    and each counter reads the same at both readings or, on a board with no
    counter, the network read ``offline`` at both with one link generation.
    Returns ``proven``, ``refused``, the network state at the last reading
    and the reasons the claim is not proven.
    """
    refused = sum(guard.refused for guard in guards)
    reasons = []
    if refused:
        reasons.append(f'the fixture refused {refused} requests for URLs its map lacks')
    for guard in guards:
        before, after = guard.armed_reading, guard.disarmed_reading
        sent = [f'{path} went from {before[path]} to {after[path]}' for path in counters
                if before[path] != after[path]]
        if sent:
            reasons.append('frames were sent: ' + ', '.join(sent))
        elif not counters and (before[NET_STATE], after[NET_STATE]) != ('offline', 'offline'):
            reasons.append('the image has no sent-frame counter and the network read '
                           f'{before[NET_STATE]} when the fixture was armed and '
                           f'{after[NET_STATE]} before it was disarmed')
        elif not counters and before[NET_GENERATION] != after[NET_GENERATION]:
            reasons.append('the image has no sent-frame counter and the link generation went '
                           f'from {before[NET_GENERATION]} to {after[NET_GENERATION]} with the '
                           'fixture armed')
    return {'proven': not reasons, 'refused': refused,
            'network': guards[-1].disarmed_reading[NET_STATE], 'reasons': reasons}


def forced_failure(drv, make_guard, bundle, screen, deadline=30.0):
    """Fail the round trip while Radar is open and expect the desktop back.

    ``make_guard()`` returns a guard for RADAR_SETTINGS.  The Forced error
    must reach here without a cleanup note, and what state() reads must equal
    what it read before.  Returns the names of what was compared.
    """
    before = state(drv, RADAR_SETTINGS)
    try:
        with make_guard() as guard:
            radar_round_trip(drv, guard, bundle, screen, deadline, stop_in_radar=True)
    except Forced as failure:
        notes = getattr(failure, '__notes__', [])
        if notes:
            raise CheckFailed('the forced failure left the desktop changed: ' + '; '.join(notes))
    else:
        raise CheckFailed('the forced failure was not reported')
    after = state(drv, RADAR_SETTINGS)
    changed = [name for name in before if before[name] != after[name]]
    if changed:
        detail = '; '.join(f'{name}: {before[name]} before, {after[name]} after'
                           for name in changed if name != 'settings')
        raise CheckFailed('after the forced failure these differ: ' + ', '.join(changed)
                          + ('; ' + detail if detail else ''))
    return sorted(before)


# The suite

# Key and label, in run order.
CATEGORIES = (
    ('inventory', 'Identity, records and packages'),
    ('input', 'Tap, finger and typed keys reach their controls'),
    ('apps', 'Programs open, answer a second launch and close'),
    ('radar', 'Weather Radar round trip on the fixture tile'),
    ('drag', 'Weather held across a program window'),
    ('workload-drag', 'Weather dragged under each pair of snap settings'),
    ('workload-modes', 'Widgets mode under each theme and snap setting'),
    ('workload-weather', 'Weather left in the fetch and the decode, its frames and round trips'),
    ('workload-news', 'The reading position in News when the photo arrives'),
    ('restore', 'Desktop restored after a failure forced in Radar'),
)
# The checks that arm the fixture package.
FIXTURE_CHECKS = ('radar', 'workload-weather', 'workload-news', 'restore')
# The checks of a board other than the P4X, which has each of CATEGORIES.
# The EK-RA8P1 has those outside FIXTURE_CHECKS: its image has no fixture
# source, and neither has the S31 Korvo-1's.
BOARD_CHECKS = {'ra8p1': ('inventory', 'input', 'apps', 'drag', 'workload-drag', 'workload-modes'),
                'esp32s31_korvo1': ('inventory', 'input', 'apps', 'drag', 'workload-drag',
                                    'workload-modes')}


def checks(board):
    """Return the keys of CATEGORIES the desktop of ``board`` has, in run order."""
    return [key for key, _label in CATEGORIES if key in BOARD_CHECKS.get(board, (key,))]


def load(manifest):
    """Read the candidate manifest at ``manifest`` and the fixture package
    ``bench/tsb-fixtures.tsp`` beside it.

    Returns ``(candidate, bundle, provenance)``: the manifest, the package's
    bytes or None when the file is absent, and the SHA-256 of each file read.
    Raises ``CheckFailed`` for a manifest that cannot be read, names a board
    with no entry in SCREENS, or lacks a field ``inventory`` compares;
    ``sdk_abi`` is a string, or null for an image without a package SDK.
    """
    manifest = Path(manifest)
    try:
        raw = manifest.read_bytes()
        candidate = json.loads(raw)
    except (OSError, ValueError) as e:
        raise CheckFailed(f'{manifest}: {e}') from e
    if not isinstance(candidate, dict):
        raise CheckFailed(f'{manifest}: not a candidate manifest')
    for key in ('board', 'profile', 'input_id', 'sdk_abi'):
        if not isinstance(candidate.get(key), str) and not (
                key == 'sdk_abi' and key in candidate and candidate[key] is None):
            raise CheckFailed(f'{manifest}: no {key}')
    if candidate['board'] not in SCREENS:
        raise CheckFailed(f'{manifest}: no checks for board {candidate["board"]}')
    files, packages = candidate.get('files'), candidate.get('packages')
    assets = ASSETS[candidate['board']]
    if not isinstance(files, dict) or (assets and not isinstance(files.get(assets), str)):
        raise CheckFailed(f'{manifest}: no digest of {assets}' if assets
                          else f'{manifest}: no file digests')
    if not isinstance(packages, dict) or not all(
            isinstance(entry, dict) and isinstance(entry.get('sha256'), str)
            for entry in packages.values()):
        raise CheckFailed(f'{manifest}: no package digests')
    provenance = {'target_manifest': str(manifest), 'candidate_id': hashlib.sha256(raw).hexdigest()}
    bundle = None
    fixtures = manifest.parent / 'bench' / (FIXTURE_PACKAGE + '.tsp')
    if fixtures.is_file():
        try:
            bundle = fixtures.read_bytes()
        except OSError as e:
            raise CheckFailed(f'{fixtures}: {e}') from e
        provenance['fixtures'] = hashlib.sha256(bundle).hexdigest()
    return candidate, bundle, provenance


class PackageChannel:
    """The package channel of tools/surface_packages.py on the serial port
    ``wire``, with the two calls a ``driver.DesktopGuard`` makes.

    The channel's frames share the port with the shell: call it between
    driver commands, with no reply pending.
    """

    TOOL = Path(__file__).resolve().parents[1] / 'tools/surface_packages.py'

    def __init__(self, wire):
        spec = importlib.util.spec_from_file_location('surface_packages', self.TOOL)
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        self._client = module.Installer(wire)

    def install(self, data):
        """Install the package ``data`` and return its manifest ID."""
        return self._client.install(data)

    def remove(self, package):
        """Remove the installed package ``package``."""
        self._client.request('R', package.encode())


def probe_refusal(port, wanted, ports):
    """Return why ``port`` is not a console of the J-Link with serial
    ``wanted``, or None.

    ``ports`` holds the device path, USB vendor ID and USB serial of each
    serial port of the computer.  Two serials of digits are the same when
    their numbers are.  The reason names no serial.
    """
    if not wanted:
        return 'the board\'s J-Link is not named: set TIKUBENCH_JLINK_SN to its serial'
    found = [(vendor, serial) for device, vendor, serial in ports if device == port]
    if not found:
        return f'{port} is not a serial port of this computer'
    vendor, serial = found[0]
    if vendor != SEGGER:
        return f'{port} is not a port of a J-Link'
    if serial.isdigit() and wanted.isdigit():
        same = int(serial) == int(wanted)
    else:
        same = serial == wanted
    if not same:
        return f'{port} belongs to another J-Link than the one TIKUBENCH_JLINK_SN names'
    return None


def refusal(selected, candidate, bundle, board=None):
    """Return why ``selected`` cannot start with these inputs, or None.

    ``board`` names the board the run is for; a candidate must be for it, and
    each selected check must be among checks() of it.  Every check but
    ``inventory`` changes the desktop and needs the candidate the board must
    match; those of FIXTURE_CHECKS need the fixture package.
    """
    keys = [key for key, _label in CATEGORIES]
    unknown = sorted(set(selected) - set(keys))
    if unknown:
        return 'unknown category: ' + ', '.join(unknown)
    if candidate is not None and board is not None and candidate['board'] != board:
        return f'the manifest is for board {candidate["board"]}, and the run is for {board}'
    board = candidate['board'] if candidate is not None else board
    absent = [key for key in keys if key in selected and key not in checks(board)]
    if absent:
        return ', '.join(absent) + f': not among the checks of board {board}'
    changing = [key for key in keys if key in selected and key != 'inventory']
    if changing and candidate is None:
        return ', '.join(changing) + ': a check that changes the desktop needs --target-manifest'
    armed = [key for key in keys if key in selected and key in FIXTURE_CHECKS]
    if armed and bundle is None:
        return ', '.join(armed) + ': a check on the fixture needs its package beside the candidate'
    return None


def run(drv, installer, selected, candidate=None, bundle=None, finished=None, board=None):
    """Run ``inventory``, then the selected checks in CATEGORIES order.
    ``board`` names the board for an inventory without a candidate.

    ``inventory`` runs whether selected or not, after the shell has answered
    a resync: no check changes a board that is not the candidate.  A check that fails with the desktop restored lets
    the next one run; after one that leaves a cleanup problem the rest are
    ``blocked``.  Returns ``(results, cleanup_ok)``: one dict per category
    with ``key``, ``status`` (``passed``, ``failed`` or ``blocked``) and
    ``detail``, what the check returned or why it did not pass, and with
    ``check`` when the check that failed has a name.  The record
    a passed check returns after arming the fixture gains ``offline``, what
    offline() says of it.
    ``finished`` receives each dict once decided.
    """
    results = []

    def done(key, status, detail, check=None):
        results.append({'key': key, 'status': status, 'detail': detail,
                        **({'check': check} if check else {})})
        if finished:
            finished(results[-1])
    order = [key for key, _label in CATEGORIES if key in selected and key != 'inventory']
    try:
        drv.resync()
        done('inventory', 'passed', inventory(drv, candidate, board=board))
    except driver.DriverError as e:
        done('inventory', 'failed', str(e))
        for key in order:
            done(key, 'blocked', 'the board did not pass inventory')
        return results, True
    stopped = None
    for key in order:
        if stopped:
            done(key, 'blocked', f'the desktop was not restored after {stopped}')
            continue
        guards = []

        def guard(settings):
            guards.append(driver.DesktopGuard(drv, settings=settings, installer=installer,
                                              packages=package_list(candidate),
                                              private=PRIVATE, watch=watch, under=SHOWN))
            return guards[-1]
        screen = SCREENS[candidate['board']]
        counters = SENT_FRAMES.get(candidate['board'], ())
        watch = (NET_STATE, NET_GENERATION, *counters)
        named = None
        try:
            if key == 'input':
                with guard(programs.INPUT_SETTINGS) as entered:
                    detail = programs.input_paths(drv, entered, screen,
                                                  programs.calculator(candidate['profile']))
            elif key == 'apps':
                detail = programs.programs(drv, lambda: guard(()), candidate['profile'])
            elif key == 'radar':
                with guard(RADAR_SETTINGS) as entered:
                    detail = radar_round_trip(drv, entered, bundle, screen)
            elif key == 'drag':
                with guard(DRAG_SETTINGS) as entered:
                    detail = held_drag(drv, entered, programs.calculator(candidate['profile']))
            elif key == 'workload-drag':
                with guard(SNAP_SETTINGS) as entered:
                    detail = snap_drags(drv, entered, screen)
            elif key == 'workload-modes':
                with guard(MODE_SETTINGS) as entered:
                    detail = mode_round_trips(drv, entered,
                                              programs.calculator(candidate['profile']), screen)
            elif key == 'workload-weather':
                with guard(WEATHER_SETTINGS) as entered:
                    detail = weather_views(drv, entered, bundle, screen)
            elif key == 'workload-news':
                with guard(()) as entered:
                    detail = news_reading(drv, entered, bundle)
            else:
                detail = forced_failure(drv, lambda: guard(RADAR_SETTINGS), bundle, screen)
            armed = [entered for entered in guards if entered.refused is not None]
            if armed and isinstance(detail, dict):
                detail['offline'] = offline(armed, counters)
            status = 'passed'
        except driver.DriverError as e:
            status = 'failed'
            detail = '; '.join([str(e), *getattr(e, '__notes__', [])])
            named = getattr(e, 'check', None)
        notes = [note for made in guards for note in made.notes]
        if notes and isinstance(detail, dict):
            detail = {**detail, 'cleanup_notes': notes}
        elif notes:
            detail = '; '.join([str(detail), *notes])
        done(key, status, detail, named)
        if not guards or guards[-1].cleanup_ok is not True:
            stopped = key
    return results, stopped is None
