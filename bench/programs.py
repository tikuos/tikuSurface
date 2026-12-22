#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# programs.py - Checks of the programs and the input paths of a desktop
#
# Two checks of tikusurface-run: every program of a profile opens a window,
# answers a second launch and a close request and returns its memory; and a
# tap, a finger through the touch path and typed keys each reach the control
# they are aimed at.
#
# SPDX-License-Identifier: Apache-2.0

"""Check the programs and the input paths of a running TikuSurface desktop.

Each check takes a ``driver.Driver`` and what it needs to make or use a
``driver.DesktopGuard``; the guard restores what the check changed.
"""
from . import driver

LAUNCH = '/surface/launch'
WINDOWS = '/surface/windows/list'
MEMORY = '/surface/memory'
CONTROL = '/surface/control'
TOUCHLOG = '/surface/touchlog'
CLIPBOARD = '/surface/clipboard'
DESKBAR_FRAME = '/surface/deskbar/frame'
CLOCK_OPEN = '/surface/widgets/clock/open'
CLOCK_MODE = '/surface/widgets/clock/mode'
CLOCK_SECONDS = '/surface/widgets/clock/seconds'

INPUT_SETTINGS = (CLOCK_OPEN, CLOCK_MODE, CLOCK_SECONDS, CLIPBOARD)

# Launch ID, window title, and whether a second launch focuses the window
# of the first.  Where it does not, a second window is allowed and not
# required.
PROGRAMS = {
    'desktop-net-packages': (
        ('basic-launcher', 'Basic Launcher', True),
        ('bluetooth-prefs', 'Bluetooth', True),
        ('browser', 'TikuBrowser', False),
        ('news', 'TikuNews', False),
        ('network-prefs', 'Network', False),
        ('data-sources-prefs', 'Data Sources', False),
        ('datetime-prefs', 'Date & Time', False),
        ('widgets-prefs', 'Widgets', False),
        ('mouse-prefs', 'Mouse Preferences', True),
        ('touch-prefs', 'Touch Preferences', True),
        ('image', 'TikuImage', True),
        ('task-manager', 'Task Manager', True),
        ('calculator', 'Calculator', False),
        ('vfs-explorer', 'VFS Explorer', False),
        ('orbit', 'Orbit', True),
        ('magnify', 'Magnify', False),
        ('org.tikuos.edit', 'Edit', True),
    ),
    # The EK-RA8P1's native desktop, whose launch list names the program of
    # a package by the package's ID.
    'desktop-net-packages-processes': (
        ('basic-launcher', 'Basic Launcher', True),
        ('browser', 'TikuBrowser', False),
        ('news', 'TikuNews', False),
        ('network-prefs', 'Network', False),
        ('data-sources-prefs', 'Data Sources', False),
        ('datetime-prefs', 'Date & Time', False),
        ('widgets-prefs', 'Widgets', False),
        ('mouse-prefs', 'Mouse Preferences', True),
        ('touch-prefs', 'Touch Preferences', True),
        ('image', 'TikuImage', True),
        ('task-manager', 'Task Manager', True),
        ('orbit', 'Orbit', True),
        ('org.tikuos.swatches', 'Swatches', True),
        ('org.tikuos.calculator', 'Calculator', True),
        ('org.tikuos.magnify', 'Magnify', True),
        ('org.tikuos.vfs-explorer', 'VFS Explorer', True),
    ),
    # The S31 Korvo-1's native desktop: no network programs, no Task Manager
    # and no packages.
    'desktop': (
        ('basic-launcher', 'Basic Launcher', True),
        ('datetime-prefs', 'Date & Time', False),
        ('widgets-prefs', 'Widgets', False),
        ('mouse-prefs', 'Mouse Preferences', True),
        ('touch-prefs', 'Touch Preferences', True),
        ('image', 'TikuImage', True),
        ('calculator', 'Calculator', False),
        ('vfs-explorer', 'VFS Explorer', False),
        ('orbit', 'Orbit', True),
        ('magnify', 'Magnify', False),
    ),
}
# The launch ID of the Calculator by profile: the program the input check
# types into, and the one the drag and mode checks open.
CALCULATOR = {'desktop-net-packages': 'calculator',
              'desktop-net-packages-processes': 'org.tikuos.calculator',
              'desktop': 'calculator'}
# Programs of the launch list this check does not start, and why.
EXCLUDED = {
    'terminal': 'its keys enter the shell the checks use',
    'camera': 'it switches the camera on',
    'recorder': 'it switches the microphone on',
}
# The category of the launch list's widget rows, which open through their
# own nodes.
WIDGETS = 'widgets'

LAUNCH_DEADLINE = 5.0
CLOSE_DEADLINE = 3.0
# The shortest wait after a second launch before its windows are counted.
SECOND_LAUNCH = 1.0
# heap_live may stay this much above its reading before a launch, in bytes.
PROGRAM_RETAINED_MAX = 65536
HEAP_READINGS = 4
HEAP_SETTLE = 5.0

# The Clock widget is 228 x 146; its mode control is 78 x 26, 8 above the
# content's bottom edge: 10 from the content's right edge when the clock is
# analog, 10 from its left edge when digital.  The content starts one border
# (5) inside the frame.
CLOCK_SIZE = (228, 146)
INPUT_DEADLINE = 2.0
# How far a press travels off the mode control before its release.
CANCEL_TRAVEL = 60
# The keys typed into Calculator and what its Copy control then puts on the
# clipboard.
TYPED = '12+30'
COPIED = '42'
# The key queue and the pointer queue are separate: the wait between a
# write to one and a write to the other.
QUEUE_GAP = 0.3


class CheckFailed(driver.DriverError):
    """A check of the running desktop did not hold.  ``check`` names the
    check when a seen-failing proof depends on it, and is None otherwise."""

    def __init__(self, message, check=None):
        super().__init__(message)
        self.check = check


def windows(drv):
    """Return the window list as dicts with ``id``, ``focused``,
    ``minimized``, ``frame`` (x, y, w, h), ``hidden``, ``widget``, ``title``
    and ``index``, in list order."""
    rows = drv.read_list(WINDOWS, 7)
    return [{'id': r[0], 'focused': r[1] == '1', 'minimized': r[2] == '1',
             'frame': tuple(int(part) for part in r[3].split(',')), 'hidden': r[4] == '1',
             'widget': r[5] == '1', 'title': r[6], 'index': i} for i, r in enumerate(rows)]


def _heap(drv):
    line = drv.read_text(MEMORY)
    fields = dict(token.partition('=')[::2] for token in line.split())
    try:
        return int(fields['heap_live'])
    except (KeyError, ValueError):
        raise driver.RecordError(f'{MEMORY}: no heap_live in {line.strip()!r}') from None


def _lowest_heap(drv):
    """The lowest of HEAP_READINGS readings of heap_live 0.3 s apart: other
    widgets hold bytes for a moment."""
    low = _heap(drv)
    for _ in range(HEAP_READINGS - 1):
        drv.sleep(0.3)
        low = min(low, _heap(drv))
    return low


def _until(drv, read, accept, deadline, interval=0.1):
    """Read until ``accept(value)`` holds or ``deadline`` seconds pass;
    return the last value and whether it was accepted."""
    end = drv.clock() + deadline
    while True:
        value = read()
        if accept(value):
            return value, True
        if drv.clock() >= end:
            return value, False
        drv.sleep(interval)


# Programs

def launch_rows(drv):
    """Return the launch list as ``{ID: category}``."""
    return {row[0]: row[1] for row in drv.read_list(LAUNCH, 3)}


def coverage(listed, programs):
    """Return what differs between the launch list ``listed`` and the table
    ``programs`` with EXCLUDED, as a list of sentences; empty when every
    program of the list is in one of the two and the list has every program
    of the table."""
    known = {entry[0] for entry in programs}
    found = [f'{name}: in the launch list, with no entry in the table of programs'
             for name, category in listed.items()
             if category != WIDGETS and name not in known and name not in EXCLUDED]
    found += [f'{name}: not in the launch list' for name in sorted(known - set(listed))]
    return found


def launch_and_close(drv, program, title, single):
    """Launch ``program`` twice, close its windows and compare heap_live.

    Within LAUNCH_DEADLINE of the first launch the list has one new window,
    titled ``title`` and not a widget.  SECOND_LAUNCH after the second, or
    twice the time the first window took to show when that is longer, that
    window is the only new one and focused when ``single``; otherwise one
    more is allowed.  Every new window leaves the list within CLOSE_DEADLINE
    of its close request, and within HEAP_SETTLE heap_live reads no more
    than PROGRAM_RETAINED_MAX above its lowest reading before the launch.
    Run it inside a guard, which closes a window this leaves open.  Returns
    the number of windows after the second launch and the bytes kept.
    """
    before = _lowest_heap(drv)
    known = {row['id'] for row in windows(drv)}

    def opened():
        return [row for row in windows(drv) if row['id'] not in known]
    started = drv.clock()
    drv.write(LAUNCH, program)
    rows, seen = _until(drv, opened, bool, LAUNCH_DEADLINE)
    if not seen:
        raise CheckFailed(f'no window {LAUNCH_DEADLINE:g} s after the launch')
    took = drv.clock() - started
    first = rows[0]
    if len(rows) != 1 or first['widget'] or first['title'] != title:
        raise CheckFailed(f'one program window titled {title!r} expected, the launch opened '
                          + ', '.join(f'{row["id"]} {row["title"]!r}' for row in rows))
    drv.write(LAUNCH, program)
    drv.sleep(max(SECOND_LAUNCH, 2 * took))
    rows = opened()
    if first['id'] not in [row['id'] for row in rows]:
        raise CheckFailed(f'window {first["id"]} left the list at the second launch')
    if single and (len(rows) != 1 or not rows[0]['focused']):
        raise CheckFailed('a second launch is to focus the first window; the list has '
                          + ', '.join(f'{row["id"]} {row["title"]!r} focused={int(row["focused"])}'
                                      for row in rows))
    if len(rows) > 2 or any(row['title'] != title for row in rows):
        raise CheckFailed('the second launch opened ' + ', '.join(
            f'{row["id"]} {row["title"]!r}' for row in rows if row['id'] != first['id']))
    count = len(rows)
    for row in rows:
        drv.write(f'/surface/windows/{row["id"]}/close', '1')
    rows, closed = _until(drv, opened, lambda rows: not rows, CLOSE_DEADLINE)
    if not closed:
        raise CheckFailed('window ' + ', '.join(row['id'] for row in rows)
                          + f' still open {CLOSE_DEADLINE:g} s after the close request')
    kept, settled = _until(drv, lambda: _heap(drv) - before,
                           lambda kept: kept <= PROGRAM_RETAINED_MAX, HEAP_SETTLE, 0.5)
    if not settled:
        raise CheckFailed(f'heap_live {before} before the launch and {before + kept} after the '
                          f'close: more than {PROGRAM_RETAINED_MAX} kept for {HEAP_SETTLE:g} s')
    return {'windows': count, 'kept': kept}


def programs(drv, make_guard, profile):
    """Run launch_and_close() for every program of ``profile``.

    The launch list must agree with the table and EXCLUDED, as coverage()
    reads it.  ``make_guard()`` returns a guard; each program runs inside its
    own, so a program that fails leaves the next a restored desktop.  A guard
    that cannot restore ends the check.  Returns what each program read and
    the exclusions; raises CheckFailed naming every program that failed.
    """
    table = PROGRAMS.get(profile)
    if table is None:
        raise CheckFailed(f'no table of programs for the profile {profile}')
    failed = coverage(launch_rows(drv), table)
    passed = {}
    for program, title, single in table:
        if any(text.startswith(program + ':') for text in failed):
            continue
        try:
            with make_guard():
                passed[program] = launch_and_close(drv, program, title, single)
        except driver.CleanupError:
            raise
        except driver.DriverError as e:
            notes = getattr(e, '__notes__', [])
            failed.append('; '.join([f'{program}: {e}', *notes]))
            if notes:
                break
    if failed:
        raise CheckFailed(f'{len(failed)} of the programs failed: ' + ' | '.join(failed))
    return {'programs': passed, 'excluded': dict(EXCLUDED)}


# Input

def _log(drv):
    """The touch log's lines as ``(kind, x, y)``."""
    events = []
    for line in drv.read_text(TOUCHLOG).splitlines():
        parts = line.split()
        if len(parts) >= 2 and parts[1].count(',') == 1:
            x, y = parts[1].split(',')
            events.append((parts[0], int(x), int(y)))
    return events


def _pill(frame, mode):
    """The centre of the Clock widget's mode control."""
    x, y, w, h = frame
    return (x + w - 54 if mode == 'analog' else x + 54), y + h - 26


def raise_widget(drv, wid, name):
    """Put widget ``wid`` above the other widgets when it is not: a press
    goes to the topmost window at its point, and a focus write puts a widget
    above the other widgets.  ``name`` names the widget in the failure."""
    def top():
        return [row['id'] for row in windows(drv) if row['widget']][-1:] == [wid]
    if top():
        return
    drv.write(f'/surface/windows/{wid}/focused', '1')
    _, seen = _until(drv, top, bool, 1.0)
    if not seen:
        raise CheckFailed(f'{name} above the other widgets: not seen in 1 s')


def free_place(size, screen, taken):
    """Return the top left corner of the first place on a grid of 20 pixels
    where a rectangle of ``size`` meets none of the rectangles ``taken`` and
    stays 8 pixels inside ``screen``, below the top 32 rows; None without one."""
    w, h = size
    for y in range(32, screen[1] - h - 8 + 1, 20):
        for x in range(8, screen[0] - w - 8 + 1, 20):
            if all(x + w <= tx or tx + tw <= x or y + h <= ty or ty + th <= y
                   for tx, ty, tw, th in taken):
                return x, y
    return None


def _restorable(value):
    """Whether a write can put ``value`` back on the clipboard: one line of
    printable ASCII under 224 bytes with one kind of quote at most."""
    return (len(value) < 224 and all(32 <= ord(c) < 127 for c in value)
            and not ('"' in value and "'" in value))


def _mode(drv):
    return drv.read_text(CLOCK_MODE).strip()


def calculator(profile):
    """Return the launch ID of the Calculator in ``profile``; raises
    CheckFailed for a profile without an entry in CALCULATOR."""
    if profile not in CALCULATOR:
        raise CheckFailed(f'no Calculator is named for the profile {profile}')
    return CALCULATOR[profile]


def launch_id(name, profile):
    """Return the launch ID in ``profile`` of the program the P4X's table
    lists as ``name``: ``name`` itself, or ``org.tikuos.<name>`` where the
    profile lists a package's program by the package's ID.  Raises
    CheckFailed when the profile's table has neither."""
    listed = {entry[0] for entry in PROGRAMS.get(profile, ())}
    for candidate in (name, 'org.tikuos.' + name):
        if candidate in listed:
            return candidate
    raise CheckFailed(f'the profile {profile} has no program {name}')


def input_paths(drv, guard, screen, program='calculator'):
    """Send a tap, a finger and typed keys, and read what each reached.
    ``program`` is the launch ID of the Calculator.

    ``guard`` saves INPUT_SETTINGS; the clipboard's text appears in no
    failure.  The check refuses, before any write, a clipboard whose text a
    write cannot put back.  It opens the Clock widget, puts it above the
    other widgets, moves it to a place clear of the program windows and the
    Deskbar, and then:

    - a ``tap`` on the mode control changes the mode within INPUT_DEADLINE
      and leaves the seconds setting;
    - a finger placed on the control appends a press there to the touch log
      and changes nothing while held; lifted, it appends a release and the
      mode changes;
    - a finger placed on the control, moved CANCEL_TRAVEL above it and
      lifted, logs the press, the move and the release, and the mode and the
      seconds setting stay: the widget follows the finger instead;
    - TYPED and Return typed into a Calculator launched for it, then a tap
      on its Copy control, put COPIED on the clipboard.

    Returns the modes read and the last log entries.
    """
    kept = drv.read_text(CLIPBOARD).rstrip('\n')
    if not _restorable(kept):
        raise CheckFailed(f'{CLIPBOARD} holds text a write cannot put back; the typed-key step '
                          'would lose it')
    if drv.read_text(CLOCK_OPEN).strip() != '1':
        drv.write(CLOCK_OPEN, '1')

    def clock():
        found = [row for row in windows(drv) if row['widget'] and row['title'] == 'Clock']
        return found[0] if len(found) == 1 else None
    widget, seen = _until(drv, clock, bool, INPUT_DEADLINE)
    if not seen:
        raise CheckFailed(f'no Clock widget in {WINDOWS} {INPUT_DEADLINE:g} s after it was opened')
    raise_widget(drv, widget['id'], 'the Clock widget')
    taken = [row['frame'] for row in windows(drv)
             if not row['widget'] and not row['hidden'] and not row['minimized']]
    taken.append(tuple(int(part) for part in drv.read_text(DESKBAR_FRAME).strip().split(',')))
    place = free_place(CLOCK_SIZE, screen, taken)
    if place is None:
        raise CheckFailed('no place for the Clock widget clear of the program windows and the '
                          'Deskbar')
    frame = (*place, *widget['frame'][2:])
    drv.write(f'/surface/windows/{widget["id"]}/frame', ','.join(str(v) for v in frame))
    widget, seen = _until(drv, clock, lambda row: row and row['frame'] == frame, INPUT_DEADLINE)
    if not seen:
        raise CheckFailed(f'the Clock widget at {widget and widget["frame"]}, placed at {frame}')
    seconds = drv.read_text(CLOCK_SECONDS).strip()

    def changed(mode, what):
        now, seen = _until(drv, lambda: _mode(drv), lambda now: now != mode, INPUT_DEADLINE)
        if not seen:
            raise CheckFailed(f'{what}: {CLOCK_MODE} still reads {mode} {INPUT_DEADLINE:g} s later')
        if drv.read_text(CLOCK_SECONDS).strip() != seconds:
            raise CheckFailed(f'{what}: {CLOCK_SECONDS} changed')
        return now

    def logged(kind, x, y, what):
        events, seen = _until(drv, lambda: _log(drv),
                              lambda events: events and events[-1] == (kind, x, y), 1.0)
        if not seen:
            raise CheckFailed(f'{what}: the last line of {TOUCHLOG} is '
                              f'{events[-1] if events else "missing"}, {(kind, x, y)} expected')

    modes = [_mode(drv)]
    x, y = _pill(frame, modes[-1])
    guard.pointer('tap', x, y)
    modes.append(changed(modes[-1], f'tap on the mode control at {x},{y}'))

    x, y = _pill(frame, modes[-1])
    guard.finger(x, y)
    logged('d', x, y, 'finger placed')
    if _mode(drv) != modes[-1]:
        raise CheckFailed('the mode changed while the finger was held on its control')
    guard.lift()
    logged('u', x, y, 'finger lifted')
    modes.append(changed(modes[-1], f'finger placed and lifted at {x},{y}'))

    x, y = _pill(frame, modes[-1])
    guard.finger(x, y)
    logged('d', x, y, 'finger placed for the cancelled press')
    guard.finger(x, y - CANCEL_TRAVEL)
    logged('m', x, y - CANCEL_TRAVEL, 'finger moved off the control')
    guard.lift()
    logged('u', x, y - CANCEL_TRAVEL, 'finger lifted off the control')
    drv.sleep(1.0)
    if _mode(drv) != modes[-1] or drv.read_text(CLOCK_SECONDS).strip() != seconds:
        raise CheckFailed('a press moved off the mode control and released changed the clock: '
                          f'mode {_mode(drv)}, was {modes[-1]}')
    tail = _log(drv)[-3:]

    known = {row['id'] for row in windows(drv)}
    drv.write(LAUNCH, program)
    rows, seen = _until(drv, lambda: [row for row in windows(drv) if row['id'] not in known],
                        lambda rows: len(rows) == 1 and rows[0]['focused'], LAUNCH_DEADLINE)
    if not seen:
        raise CheckFailed(f'one focused Calculator window expected {LAUNCH_DEADLINE:g} s after '
                          f'the launch, the list has {[row["id"] for row in rows]}')
    cx, cy, cw, _ch = rows[0]['frame']
    drv.write(CONTROL, 'type=' + TYPED)
    drv.write(CONTROL, 'key=return')
    drv.sleep(QUEUE_GAP)
    # Copy is 54 x 28, 10 inside the content's top right corner; the point
    # is inside it for a tab of 21 to 39 pixels.
    guard.pointer('tap', cx + cw - 42, cy + 59)
    text, seen = _until(drv, lambda: drv.read_text(CLIPBOARD).rstrip('\n'),
                        lambda text: text == COPIED, INPUT_DEADLINE)
    if not seen:
        raise CheckFailed(f'{CLIPBOARD} does not read {COPIED} {INPUT_DEADLINE:g} s after {TYPED} '
                          'and Return typed into Calculator and a tap on Copy; it '
                          + ('kept its text' if text == kept else 'changed'))
    return {'clock': frame, 'modes': modes, 'touch': tail, 'typed': TYPED, 'copied': COPIED}
