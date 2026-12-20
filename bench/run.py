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

from . import driver, programs
from .programs import CheckFailed, windows

FIXTURE_PACKAGE = 'tsb-fixtures'
# The Weather location bench/fixtures/fixture.map names its tile for.
LOCATION = 'Bench,0.5,0.5'
# Width and height of each board's screen.
SCREENS = {'p4x_function_ev': (1024, 600)}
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
RADAR = '/surface/widgets/weather/radar'
FIXTURE = '/surface/fixture'
WEATHER_OPEN = '/surface/widgets/weather/open'
WEATHER_LOCATION = '/surface/sync/weather/location'
SNAP_ON_RELEASE = '/surface/widgets/snap_on_release'
AUTO_SNAP = '/surface/widgets/auto_snap'

WEATHER = '/surface/widgets/weather'
WEATHER_SYNC = '/surface/sync/weather'
SYNC_REFRESH = '/surface/sync/refresh'
# What the Weather nodes read once the feed has parsed bench/fixtures/forecast.json.
FORECAST = {'city': 'Bench', 'temp': '21', 'condition': 'cloudy',
            'forecast': 'Fri:clear:26/16 Sat:light_rain:23/15 Sun:partly_cloudy:27/18'}

RADAR_SETTINGS = (WEATHER_LOCATION, WEATHER_OPEN)
DRAG_SETTINGS = (SNAP_ON_RELEASE, AUTO_SNAP, WEATHER_OPEN)
PRIVATE = (WEATHER_LOCATION, programs.CLIPBOARD)

_F = driver.Field
BUILD_RECORD = driver.Schema('surface.build', 1, (
    _F('board', 'text'), _F('profile', 'text'), _F('input_id', 'hex', length=16),
    _F('foundation', 'text'), _F('sdk_abi', 'hex', length=64),
    _F('assets', 'hex', length=64)), stamped=True)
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


# Reading

def _widget(rows, title):
    found = [row for row in rows if row['widget'] and row['title'] == title]
    return found[0] if len(found) == 1 else None


def _poll(drv, read, accept, deadline, what, refuse=None, interval=0.1):
    """Read until ``accept(value)`` holds and return the value.  Raise
    CheckFailed with the last value at ``deadline`` seconds, or at once when
    ``refuse(value)`` returns a reason."""
    end = drv.clock() + deadline
    while True:
        value = read()
        if accept(value):
            return value
        reason = refuse(value) if refuse else None
        if reason:
            raise CheckFailed(f'{what}: {reason}; last read {value}')
        if drv.clock() >= end:
            raise CheckFailed(f'{what}: not seen in {deadline:g} s; last read {value}')
        drv.sleep(interval)


def desktop_ready(drv, deadline=10.0):
    """Wait for /sys/desktop to name the flash desktop with a frame presented;
    return its line."""
    def read():
        return drv.read_text(DESKTOP).strip()
    return _poll(drv, read, lambda line: 'TikuSurface flash' in line
                 and 'ready=1' in line.split(), deadline, DESKTOP)


def _pairs(drv, path):
    """Return the ``key=value`` fields of a one-line record as a dict of strings."""
    line = drv.read_text(path).strip()
    fields = dict(token.partition('=')[::2] for token in line.split())
    if not fields or '' in fields.values():
        raise driver.RecordError(f'{path}: {line!r} is not a record')
    return fields


# Identity

def inventory(drv, candidate=None, extra=()):
    """Read what identifies the board and return it as a dict.

    Without ``candidate``, a node the image lacks, or prints in another
    form, is recorded as None and ``identity`` is ``unknown``.  With one, the
    parsed candidate manifest, every node is required, and Mismatch names the
    first of these that differs from it: board, profile, ``input_id``,
    ``sdk_abi``, the digest of ``assets.bin``, the screen size, the display
    state, and the installed packages with their digests.  ``extra`` names
    packages allowed beside the candidate's.
    """
    strict = candidate is not None

    def read(action):
        try:
            return action()
        except (driver.ShellError, driver.RecordError):
            if strict:
                raise
            return None
    facts = {'desktop': desktop_ready(drv), 'uptime': drv.wait_uptime()}
    facts['build'] = read(lambda: drv.read_record(BUILD, BUILD_RECORD))
    facts['screen'] = read(lambda: drv.read_record('/surface/screen', SCREEN_RECORD))
    facts['display'] = read(lambda: drv.read_record('/surface/display', DISPLAY_RECORD))
    for name in ('status', 'timing', 'input_timing'):
        facts[name] = read(lambda name=name: _pairs(drv, '/surface/' + name))
    facts['memory'] = read(lambda: drv.read_record(MEMORY, MEMORY_RECORD))
    launch = read(lambda: drv.read_list('/surface/launch', 3))
    facts['launch'] = None if launch is None else [row[0] for row in launch]
    packages = read(lambda: drv.read_list('/surface/packages', 4))
    facts['packages'] = None if packages is None else {row[0]: row[2] for row in packages}
    facts['identity'] = 'unknown'
    if not strict:
        return facts

    build = facts['build']
    for key in ('board', 'profile', 'input_id', 'sdk_abi'):
        if build[key] != candidate[key]:
            raise Mismatch(f'{key}: the board reads {build[key]}, the candidate has {candidate[key]}')
    assets = candidate['files']['assets.bin']
    if build['assets'] != assets:
        raise Mismatch(f'assets.bin: the board holds {build["assets"]}, the candidate has {assets}')
    size = SCREENS[candidate['board']]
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
    Deskbar, or the title of a visible window listed after ``wid``, which
    the desktop draws above it.  None when the point is clear."""
    def holds(rect):
        return rect[0] <= x < rect[0] + rect[2] and rect[1] <= y < rect[1] + rect[3]
    if holds(tuple(int(part) for part in drv.read_text(programs.DESKBAR_FRAME).strip().split(','))):
        return 'the Deskbar'
    rows = windows(drv)
    at = next(row['index'] for row in rows if row['id'] == wid)
    return next((row['title'] for row in rows[at + 1:]
                 if not row['hidden'] and holds(row['frame'])), None)


def _button(frame):
    """A point on the view button of Weather at ``frame``.  The button is
    96 x 30, 110 pixels from the content's right edge and 11 below its top;
    the content starts one border (5) and one tab below the frame, and the
    tab is 21 to 39 pixels for the point chosen here."""
    x, y, w, _h = frame
    return x + w - 67, y + 55


def _toggle(drv, guard, window):
    """Tap the view button of the Weather widget, the window row
    ``window``.  The tap is not sent when something covers the point."""
    px, py = _button(window['frame'])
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


def _open_radar(drv, guard, window, screen):
    """Tap the view button of Weather in Forecast, the window row
    ``window``, and return the frame Radar takes.  The tap is not sent when
    something would cover the view button in that frame: Weather could not
    be returned to Forecast."""
    grown = _radar_frame(window['frame'], screen)
    px, py = _button(grown)
    over = _covering(drv, window['id'], px, py)
    if over:
        raise CheckFailed(f'the view button of Weather in Radar would be at {px},{py}, under '
                          f'{over}')
    _toggle(drv, guard, window)
    return grown


def _weather(drv):
    """Open the Weather widget when it is closed, put it above the other
    widgets when it is not, and return its window row as read before that."""
    if drv.read_text(WEATHER_OPEN).strip() != '1':
        drv.write(WEATHER_OPEN, '1')
    row = _poll(drv, lambda: _widget(windows(drv), 'Weather'), bool, 2.0,
                'the Weather widget in ' + WINDOWS)
    programs.raise_widget(drv, row['id'], 'Weather')
    return row


def _set(drv, path, value, deadline=2.0):
    """Write ``value`` to ``path`` unless it reads so, and return once it
    does: the desktop queues the write.  The failure names the path alone."""
    if drv.read_text(path).rstrip('\n') == value:
        return
    drv.write(path, value)
    end = drv.clock() + deadline
    while drv.read_text(path).rstrip('\n') != value:
        if drv.clock() >= end:
            raise CheckFailed(f'{path} does not read the value written {deadline:g} s after '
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


def own_forecast(drv, deadline=30.0):
    """Ask the feed for the forecast of the location now set and wait until
    the Weather nodes no longer read the fixture's city."""
    refresh_forecast(drv)
    end = drv.clock() + deadline
    while drv.read_text(f'{WEATHER}/city').strip() == FORECAST['city']:
        if drv.clock() >= end:
            raise CheckFailed(f'the Weather nodes still read the fixture\'s forecast {deadline:g} s '
                              'after the feed was asked for the restored location')
        drv.sleep(0.5)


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
    channel.  Requires the Weather source to be internet, installs and arms
    ``bundle``, sets the location, asks the feed to fetch and waits for the fixture's Forecast;
    once the guard has restored the location, own_forecast() fetches that
    location's forecast again.  Taps the view button, unless something would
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

    first = radar()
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
    answered = drv.read_record(FIXTURE, FIXTURE_RECORD)['served']
    window = _weather(drv)
    frame = window['frame']
    heap_before = heap()
    for _ in range(HEAP_READINGS - 1):
        drv.sleep(0.3)
        heap_before = min(heap_before, heap())

    def back():
        if radar()['view'] != 'radar':
            return
        row = _widget(windows(drv), 'Weather')
        if row:
            _toggle(drv, guard, row)
            _poll(drv, radar, lambda r: r['view'] == 'forecast', 2.0, 'Forecast after the tap')
    guard.defer('return Weather to Forecast', back)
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
          5.0, 'Forecast with no radar image after the second tap')
    _poll(drv, lambda: _widget(windows(drv), 'Weather')['frame'], lambda now: now == frame,
          LIST_DEADLINE, f'the Forecast frame {frame} after the round trip')
    end = drv.clock() + HEAP_SETTLE
    while True:
        heap_after = heap()
        if heap_after - heap_before <= RADAR_RETAINED_MAX:
            break
        if drv.clock() >= end:
            raise CheckFailed(f'heap_live {heap_before} before and {heap_after} after the round '
                              f'trip: more than {RADAR_RETAINED_MAX} kept for {HEAP_SETTLE:g} s')
        drv.sleep(0.5)
    return {'forecast_frame': frame, 'radar_frame': grown, 'heap_before': heap_before,
            'heap_radar': heap_radar, 'heap_after': heap_after, 'refused': served['refused']}


# Drag

CHECKPOINTS = ((40, 0), (80, 30), (120, 60))


def held_drag(drv, guard, program, launch_deadline=5.0):
    """Drag the Weather widget from partly behind a program window, holding
    at each checkpoint.

    ``guard`` saves DRAG_SETTINGS.  Launches ``program``, a /surface/launch
    ID, and waits for its window; turns both snap settings off; places
    Weather across the program's left edge; presses on the widget's free
    part and moves through CHECKPOINTS.  At each, within LIST_DEADLINE, the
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
    grab = (start[0] + 20, start[1] + h // 2)
    if grab[0] >= px:
        raise CheckFailed(f'{program} at {opened["frame"]} leaves no free part of Weather '
                          f'at {start} to press on')
    drv.write(f'/surface/windows/{widget["id"]}/frame', ','.join(str(v) for v in start))

    def pair():
        rows = {row['id']: row for row in windows(drv)}
        return rows.get(widget['id']), rows.get(opened['id'])
    placed, under = _poll(drv, pair, lambda p: p[0] and p[1] and p[0]['frame'] == start,
                          LIST_DEADLINE, f'Weather placed at {start}')
    below = placed['index'] < under['index']
    over = _covering(drv, widget['id'], *grab)
    if over:
        raise CheckFailed(f'the point {grab[0]},{grab[1]} of Weather at {start} to press on is '
                          f'under {over}')
    seen = []
    guard.pointer('down', *grab)
    for dx, dy in CHECKPOINTS:
        guard.pointer('move', grab[0] + dx, grab[1] + dy)
        want = (start[0] + dx, start[1] + dy)

        def held(p, want=want):
            return (p[0] and abs(p[0]['frame'][0] - want[0]) <= DRAG_SLOP
                    and abs(p[0]['frame'][1] - want[1]) <= DRAG_SLOP)
        moved, under = _poll(drv, pair, held, LIST_DEADLINE,
                             f'Weather held near {want} at checkpoint {dx},{dy}')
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


def _apart(drv, what):
    """Wait up to SNAP_SETTLE for no two widgets to overlap, then for the
    widgets to rest, and return their frames."""
    _poll(drv, lambda: _widgets(drv), lambda frames: not _overlapping(frames), SNAP_SETTLE,
          f'{what}: no two widgets overlapping with auto-snap on')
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
MODE_SETTINGS = (THEME, WIDGET_MODE, SNAP_ON_RELEASE, AUTO_SNAP)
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


def mode_round_trips(drv, guard, program, launch_deadline=5.0):
    """Enter and leave Widgets mode under each theme.

    ``guard`` saves MODE_SETTINGS.  The check leaves Widgets mode when the
    desktop is in it, launches ``program``, a /surface/launch ID, and waits
    for its window.  Before the guard restores the windows it turns
    auto-snap off, leaves Widgets mode and writes the saved theme back.
    Then:

    - under each theme of THEMES, entering Widgets mode hides each program
      window and no widget, and leaving it shows them again; each time the
      frames and the order of the windows are as before and the theme is
      the one written;
    - the theme written inside Widgets mode holds there and LIST_DEADLINE
      after leaving it;
    - inside Widgets mode each pair of MODE_SNAPS is written, which after
      the first is a write to one setting, and both settings read as the
      pair; the last pair still reads so LIST_DEADLINE after leaving.

    Returns the IDs of the program windows hidden and the theme switches.
    """
    theme = drv.read_text(THEME).strip()

    def back():
        _set(drv, AUTO_SNAP, '0')
        _set(drv, WIDGET_MODE, '0')
        _set(drv, THEME, theme, THEME_DEADLINE)
    guard.defer('turn auto-snap off, leave Widgets mode and restore the theme before the windows',
                back)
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
    return {'programs': [wid for wid, _f, _h, widget in rest if not widget], 'themes': switches}


# Forced failure

def state(drv, settings):
    """Return what a guard restores, for comparison: the windows without
    their list order, each setting as a digest, the package IDs, the fixture
    source's state and package, and the Radar record."""
    return {
        'windows': sorted((r['id'], r['focused'], r['frame'], r['hidden']) for r in windows(drv)),
        'settings': {path: hashlib.sha256(drv.read_text(path).encode()).hexdigest()[:16]
                     for path in settings},
        'packages': sorted(row[0] for row in drv.read_list('/surface/packages', 4)),
        'fixture': [drv.read_record(FIXTURE, FIXTURE_RECORD)[key] for key in ('state', 'package')],
        'radar': drv.read_record(RADAR, RADAR_RECORD),
    }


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
    ('restore', 'Desktop restored after a failure forced in Radar'),
)
# The /surface/launch ID of the program the drag crosses.
DRAG_PROGRAM = 'calculator'


def load(manifest):
    """Read the candidate manifest at ``manifest`` and the fixture package
    ``bench/tsb-fixtures.tsp`` beside it.

    Returns ``(candidate, bundle, provenance)``: the manifest, the package's
    bytes or None when the file is absent, and the SHA-256 of each file read.
    Raises ``CheckFailed`` for a manifest that cannot be read, names a board
    with no entry in SCREENS, or lacks a field ``inventory`` compares.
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
        if not isinstance(candidate.get(key), str):
            raise CheckFailed(f'{manifest}: no {key}')
    if candidate['board'] not in SCREENS:
        raise CheckFailed(f'{manifest}: no checks for board {candidate["board"]}')
    files, packages = candidate.get('files'), candidate.get('packages')
    if not isinstance(files, dict) or not isinstance(files.get('assets.bin'), str):
        raise CheckFailed(f'{manifest}: no digest of assets.bin')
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


def refusal(selected, candidate, bundle):
    """Return why ``selected`` cannot start with these inputs, or None.

    Every check but ``inventory`` changes the desktop and needs the candidate
    the board must match; ``radar`` and ``restore`` need the fixture package.
    """
    keys = [key for key, _label in CATEGORIES]
    unknown = sorted(set(selected) - set(keys))
    if unknown:
        return 'unknown category: ' + ', '.join(unknown)
    changing = [key for key in keys if key in selected and key != 'inventory']
    if changing and candidate is None:
        return ', '.join(changing) + ': a check that changes the desktop needs --target-manifest'
    if bundle is None and any(key in selected for key in ('radar', 'restore')):
        return 'radar and restore need the fixture package beside the candidate'
    return None


def run(drv, installer, selected, candidate=None, bundle=None, finished=None):
    """Run ``inventory``, then the selected checks in CATEGORIES order.

    ``inventory`` runs whether selected or not, after the shell has answered
    a resync: no check changes a board that is not the candidate.  A check that fails with the desktop restored lets
    the next one run; after one that leaves a cleanup problem the rest are
    ``blocked``.  Returns ``(results, cleanup_ok)``: one dict per category
    with ``key``, ``status`` (``passed``, ``failed`` or ``blocked``) and
    ``detail``, what the check returned or why it did not pass.
    ``finished`` receives each dict once decided.
    """
    results = []

    def done(key, status, detail):
        results.append({'key': key, 'status': status, 'detail': detail})
        if finished:
            finished(results[-1])
    order = [key for key, _label in CATEGORIES if key in selected and key != 'inventory']
    try:
        drv.resync()
        done('inventory', 'passed', inventory(drv, candidate))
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
                                              private=PRIVATE))
            return guards[-1]
        screen = SCREENS[candidate['board']]
        try:
            if key == 'input':
                with guard(programs.INPUT_SETTINGS) as entered:
                    detail = programs.input_paths(drv, entered, screen)
            elif key == 'apps':
                detail = programs.programs(drv, lambda: guard(()), candidate['profile'])
            elif key == 'radar':
                with guard(RADAR_SETTINGS) as entered:
                    detail = radar_round_trip(drv, entered, bundle, screen)
            elif key == 'drag':
                with guard(DRAG_SETTINGS) as entered:
                    detail = held_drag(drv, entered, DRAG_PROGRAM)
            elif key == 'workload-drag':
                with guard(SNAP_SETTINGS) as entered:
                    detail = snap_drags(drv, entered, screen)
            elif key == 'workload-modes':
                with guard(MODE_SETTINGS) as entered:
                    detail = mode_round_trips(drv, entered, DRAG_PROGRAM)
            else:
                detail = forced_failure(drv, lambda: guard(RADAR_SETTINGS), bundle, screen)
            status = 'passed'
        except driver.DriverError as e:
            status = 'failed'
            detail = '; '.join([str(e), *getattr(e, '__notes__', [])])
        notes = [note for made in guards for note in made.notes]
        if notes and isinstance(detail, dict):
            detail = {**detail, 'cleanup_notes': notes}
        elif notes:
            detail = '; '.join([str(detail), *notes])
        done(key, status, detail)
        if not guards or guards[-1].cleanup_ok is not True:
            stopped = key
    return results, stopped is None
