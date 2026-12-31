#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# timing.py - Timed measurements of a running desktop
#
# The measurements of tikusurface-bench on an installed image: presses by
# stage, transitions, replayed drags and a scroll with their traces, the
# memory Radar round trips keep and the stacks' headroom.
#
# SPDX-License-Identifier: Apache-2.0

"""Time a running TikuSurface desktop through the shell driver.

Each measurement takes a ``driver.Driver`` and a ``driver.DesktopGuard`` it
has entered, and returns a dict whose ``metrics`` are records TikuBench keeps
as benchmark metrics.  A touch on the panel, a reset or an incomplete record
fails the measurement; run_timed() fails one whose samples break the policy
and keeps its metrics.
"""
import json
from pathlib import Path

from . import driver, programs, run
from .programs import CheckFailed, windows

POLICY = Path(__file__).resolve().parent / 'baselines/surface_benchmarks.json'
SUITE = 'tikusurface-bench'

TRACE = '/surface/trace'
SCREEN = '/surface/screen'
UPTIME = '/sys/uptime'
# The state every timed sequence runs under, and the settings a guard saves
# for it.
FIXED = ((run.THEME, 'light'), (run.FONT_SIZE, '16'), (run.HOURLY_OPEN, '1'),
         (run.AUTO_SNAP, '0'))
SETTINGS = (run.WEATHER_LOCATION, run.WEATHER_OPEN, run.HOURLY_OPEN, run.FONT_SIZE,
            run.AUTO_SNAP, run.SNAP_ON_RELEASE, run.THEME)
# The conditions that must read the same before and after a sequence.
HELD = ('theme', 'font', 'accel')

# Presses of each group.
WARMUP, STEADY, SOAK, TRACED = 5, 32, 300, 8
# Seconds a press waits for its frame, and the rest after its release.
PRESS_DEADLINE = 2.0
PRESS_REST = 0.25
# The check a seen-failing proof names: bench/proofs.py holds the same text.
PRESS_FRAME = 'a frame is named for a press'
PRESS_FIELDS = ('input_frame', 'input_us', 'present_us', 'pixels', 'queue_us', 'submit_us')
STAGES = ('queue_us', 'submit_us', 'present_us')

# Round trips and launches timed for the transitions.
TRANSITIONS = 5
LAUNCHES = ('calculator', 'task-manager')
READY_DEADLINE = 30.0

# The replayed drag: moves each way, milliseconds between two, and pixels
# travelled.
REPLAY_STEPS, REPLAY_PERIOD, REPLAY_TRAVEL = 60, 17, 60
# Seconds the last moves are given to reach the panel after a replay.
REPLAY_SETTLE = 2.0
MOTION_FIXED = ((run.THEME, 'light'), (run.AUTO_SNAP, '0'), (run.SNAP_ON_RELEASE, '0'))
# Pixels what is dragged may lie from where the pointer took it.
FOLLOW_SLOP = 8
# Columns of a window moved aside that stay on the screen.
ASIDE_VISIBLE = 100
# Round trips of the drag soak.
SOAK_DRAGS = 10

# The program whose window is dragged, pressed and launched under presses, the
# point of its tab a drag holds, and seconds its first frames are given.
PROGRAM = 'calculator'
TAB_POINT = (30, 12)
WINDOW_SETTLE = 1.0
# The points of the program's keys, in thousandths of its frame, and the
# presses at each after KEY_WARMUP at the first.
KEY_POINTS = ((150, 500), (400, 650), (650, 800), (880, 920))
KEY_PRESSES, KEY_WARMUP = 4, 2
# Presses that go from the program to the widget and back, in pairs.
SWITCH_PAIRS = 8
# Presses made while the program launches.
LOAD_PRESSES = 8

# The round trips after which heap_live is read.
MEMORY_TRIPS = (1, 10, 100)
# Seconds two rounds of stack scans may take.
SCAN_DEADLINE = 30.0
# The bytes of one worker's stack, by board.
JOB_STACK = {'p4x_function_ev': 384 * 1024, 'ra8p1': 384 * 1024, 'esp32s31_korvo1': 384 * 1024}

_F = driver.Field
TRACE_RECORD = driver.Schema('surface.trace', 1, (
    _F('armed', hi=1), _F('replay', hi=1), _F('count'), _F('overflow'), _F('dropped_moves'),
    _F('waiting')), stamped=True)
TRACE_COLUMNS = ('seq', 'x', 'y', 'sched', 'post', 'present', 'pixels')


# Metrics and the policy

def metric(name, samples, unit='us', direction='lower', clock='board', resolution=1,
           warmup=()):
    """Return the benchmark record of ``samples``: whole, non-negative numbers.

    The aggregates are the ones TikuBench computes from the samples: the
    mean rounded down, and percentile p as the sorted sample at index
    ``(n - 1) * p // 100``.  ``warmup`` samples are kept beside them and
    enter no aggregate.
    """
    values, warm = [int(v) for v in samples], [int(v) for v in warmup]
    if not values:
        raise CheckFailed(f'{name}: no samples')
    if min(values + warm) < 0:
        raise CheckFailed(f'{name}: a sample is negative: {min(values + warm)}')
    ordered = sorted(values)

    def at(percent):
        return ordered[(len(ordered) - 1) * percent // 100]
    record = {'name': name, 'unit': unit, 'direction': direction, 'clock': clock,
              'hz': 1000000 if unit == 'us' else 1, 'resolution': max(1, int(resolution)),
              'n': len(values), 'warmup': len(warm), 'min': ordered[0],
              'mean': sum(ordered) // len(ordered), 'p50': at(50), 'p95': at(95), 'p99': at(99),
              'max': ordered[-1], 'samples': values}
    if warm:
        record['warmup_samples'] = warm
    return record


def load_policy(path=POLICY):
    """Read the policy file and return the budget of each metric it names."""
    try:
        policy = json.loads(Path(path).read_text(encoding='utf-8'))
        budgets = policy['budgets']['metrics']
    except (OSError, ValueError, KeyError, TypeError) as e:
        raise CheckFailed(f'{path}: {e!r}') from e
    if policy.get('suite') != SUITE or not isinstance(budgets, dict):
        raise CheckFailed(f'{path}: not the policy of {SUITE}')
    return budgets


def breaches(record, budgets):
    """Return what the policy refuses in ``record``, as sentences: samples,
    warm-up included, over the metric's ``ceiling`` or under its ``floor``,
    and a ``p50`` or ``p95`` over its ``p50_ceiling`` or ``p95_ceiling``."""
    budget = budgets.get(record['name'], {})
    samples = record['samples'] + record.get('warmup_samples', [])
    found = []
    ceiling, floor = budget.get('ceiling'), budget.get('floor')
    if ceiling is not None:
        over = [v for v in samples if v > ceiling]
        if over:
            found.append(f'{record["name"]}: over_ceiling_count={len(over)} of {len(samples)} '
                         f'samples, max={max(samples)} {record["unit"]}, ceiling={ceiling}')
    if floor is not None:
        under = [v for v in samples if v < floor]
        if under:
            found.append(f'{record["name"]}: {len(under)} of {len(samples)} samples under the '
                         f'floor, min={min(under)} {record["unit"]}, floor={floor}')
    for name in ('p50', 'p95'):
        limit = budget.get(name + '_ceiling')
        if limit is not None and record[name] > limit:
            found.append(f'{record["name"]}: {name}={record[name]} {record["unit"]} over its '
                         f'ceiling of {limit}')
    return found


# What a sequence runs under

class Sentinel:
    """Notice a touch on the panel or a reset during a timed sequence.

    Reads the touch log and the uptime when made.  ``check(what)`` raises
    CheckFailed when the log has changed, which a pointer event posted
    through the control node does not do, or when the uptime has fallen
    behind the host's clock.
    """

    def __init__(self, drv):
        self.drv = drv
        self.touches = drv.read_text(programs.TOUCHLOG)
        self.uptime = drv.wait_uptime()
        self.at = drv.clock()

    def check(self, what):
        text = self.drv.read_text(UPTIME).strip()
        if not text.isdigit():
            raise driver.RecordError(f'{UPTIME}: {text!r} is not whole seconds')
        if driver.reset_seen(self.uptime, int(text), self.drv.clock() - self.at):
            raise CheckFailed(f'the board reset during {what}: {UPTIME} read {self.uptime} s '
                              f'and reads {text} s {self.drv.clock() - self.at:.0f} s later')
        if self.drv.read_text(programs.TOUCHLOG) != self.touches:
            raise CheckFailed(f'the panel was touched during {what}: its timing is void')


def conditions(drv, net=True):
    """Read what a timed sequence ran under: the theme, the text size and the
    display's acceleration, which HELD names, and with ``net`` what else the
    board was doing: the network, the Weather feed and the radar's jobs.
    An image without those nodes, by run.net_nodes(), is read without
    ``net``."""
    held = {'theme': drv.read_text(run.THEME).strip(),
            'font': drv.read_text(run.FONT_SIZE).strip(),
            'accel': drv.read_record(SCREEN, run.SCREEN_RECORD)['accel']}
    if not net:
        return held
    return {**held, 'net': drv.read_text(run.NET_STATE).strip(),
            'sync': drv.read_text(f'{run.WEATHER_SYNC}/state').strip(),
            'jobs': drv.read_record(run.RADAR, run.RADAR_RECORD)['jobs']}


def _held(before, after, what):
    differ = [f'{name} read {before[name]} before and {after[name]} after'
              for name in HELD if before[name] != after[name]]
    if differ:
        raise CheckFailed(f'{what} did not run under one state: ' + '; '.join(differ))


def _prepare(drv, guard, bundle, fixed=FIXED):
    """Fill Forecast from the fixture with its tile released, write the
    ``fixed`` state, put Weather above the other widgets and return its
    window row with the hourly Forecast frame.

    ``guard`` saves SETTINGS with run.PRIVATE private and has the package
    channel.
    """
    run._fixture_weather(drv, guard, bundle)
    guard.release(run.TILE_TAG)
    for path, value in fixed:
        run._set(drv, path, value, run.THEME_DEADLINE)
    run._weather(drv)
    size = run.FORECAST_SIZES['1']
    return run._poll(drv, lambda: run._widget(windows(drv), 'Weather'),
                     lambda row: bool(row) and row['frame'][2:] == size, run.SNAP_SETTLE,
                     f'the Weather widget at its hourly size {size}')


# A press by stage

def _press_record(drv):
    fields = run._pairs(drv, run.INPUT_TIMING)
    missing = [name for name in PRESS_FIELDS if name not in fields]
    if missing:
        raise CheckFailed(f'{run.INPUT_TIMING} has no {", ".join(missing)}: the image does not '
                          'split a press by stage')
    try:
        return {name: int(fields[name]) for name in PRESS_FIELDS}
    except ValueError:
        raise driver.RecordError(f'{run.INPUT_TIMING}: a field of {fields} is not a number') from None


def press(drv, guard, inside, outside):
    """Press at ``inside``, wait for the frame the press record names next,
    release at ``outside`` and return that record.

    Raises CheckFailed when no new frame is named within PRESS_DEADLINE or
    the stages of the record do not add up to its ``input_us``.
    """
    before = _press_record(drv)['input_frame']
    guard.pointer('down', *inside)
    sample = run._poll(drv, lambda: _press_record(drv),
                       lambda now: now['input_frame'] != before, PRESS_DEADLINE,
                       f'a frame after the press at {inside[0]},{inside[1]}', interval=0.05,
                       check=PRESS_FRAME)
    guard.pointer('up', *outside)
    stages = sum(sample[name] for name in STAGES)
    if stages != sample['input_us']:
        raise CheckFailed(f'the press shown by frame {sample["input_frame"]} reads input_us='
                          f'{sample["input_us"]}, and its stages add up to {stages}: {sample}')
    drv.sleep(PRESS_REST)
    return sample


def _points(drv, window, frame):
    """The press and release points on the view button of Weather at
    ``frame``: two columns inside its last column and four outside it."""
    inside = run._button(frame, run.BUTTON_LAST + 2)
    outside = run._button(frame, run.BUTTON_LAST - 4)
    over = run._covering(drv, window['id'], *inside)
    if over:
        raise CheckFailed(f'the view button of Weather at {inside[0]},{inside[1]} is under {over}')
    return inside, outside


def _radar(drv):
    return drv.read_record(run.RADAR, run.RADAR_RECORD)


def _frame(drv):
    row = run._widget(windows(drv), 'Weather')
    return row['frame'] if row else None


def _open(drv, guard, window, screen, deadline=READY_DEADLINE):
    """Tap Weather into Radar and return its frame once the tile is shown."""
    grown = run._open_radar(drv, guard, window, screen)
    run._poll(drv, lambda: _radar(drv),
              lambda r: (r['view'], r['state'], r['live_images']) == ('radar', 'ready', 1),
              deadline, 'Radar ready on the fixture tile', refuse=run._radar_error)
    run._poll(drv, lambda: _frame(drv), lambda now: now == grown, run.LIST_DEADLINE,
              f'the Radar frame {grown}')
    return grown


def _back(drv, guard, window, grown):
    """Tap Weather back to Forecast and wait for its frame of before."""
    run._toggle(drv, guard, {**window, 'frame': grown})
    run._poll(drv, lambda: _radar(drv),
              lambda r: (r['view'], r['live_images'], r['jobs']) == ('forecast', 0, 0), 5.0,
              'Forecast with no radar image after the tap')
    run._poll(drv, lambda: _frame(drv), lambda now: now == window['frame'], run.LIST_DEADLINE,
              f'the Forecast frame {window["frame"]} after the return')


def _column(samples, name):
    return [sample[name] for sample in samples]


def press_timing(drv, guard, bundle, screen):
    """Time presses on the view button of Weather by stage.

    ``guard`` is as _prepare() takes it.  The first press in Radar and the
    first in Forecast after it are the two ``first_view`` samples; WARMUP
    presses in Forecast follow, then STEADY presses, then TRACED presses
    with the trace recording.  Each press is released outside the button,
    so the view stays.  Fails when the least repaint of a steady press is
    over run.PRESS_PIXELS_MAX or when the view left Forecast.  Returns the
    metrics, the conditions before and after, and ``trace_cost_us``: the
    median of the traced presses less the steady one.
    """
    window = _prepare(drv, guard, bundle)
    sentinel, before = Sentinel(drv), conditions(drv)
    guard.defer('return Weather to Forecast', lambda: run._return_to_forecast(drv, guard))
    grown = _open(drv, guard, window, screen)
    first_radar = press(drv, guard, *_points(drv, window, grown))
    shown = _radar(drv)
    if (shown['view'], shown['state']) != ('radar', 'ready'):
        raise CheckFailed(f'a press released outside the view button left Radar: {shown}')
    _back(drv, guard, window, grown)
    inside, outside = _points(drv, window, window['frame'])
    first_forecast = press(drv, guard, inside, outside)
    warm = [press(drv, guard, inside, outside) for _ in range(WARMUP)]
    steady = [press(drv, guard, inside, outside) for _ in range(STEADY)]
    least = min(_column(steady, 'pixels'))
    if least > run.PRESS_PIXELS_MAX:
        raise CheckFailed(f'a press on the view button repainted {least} pixels at the least, '
                          f'more than the {run.PRESS_PIXELS_MAX} of the button')
    guard.defer('stop the trace', lambda: drv.write(programs.CONTROL, 'trace=off'))
    drv.write(programs.CONTROL, 'trace=arm')
    traced = [press(drv, guard, inside, outside) for _ in range(TRACED)]
    drv.write(programs.CONTROL, 'trace=off')
    now = _radar(drv)
    if not run._at_rest(now):
        raise CheckFailed(f'presses released outside the view button left Forecast: {now}')
    sentinel.check('the presses')
    after = conditions(drv)
    _held(before, after, 'the presses')
    records = [metric('press.view_button.input_us', _column(steady, 'input_us'),
                      warmup=_column(warm, 'input_us'))]
    records += [metric(f'press.view_button.{name}', _column(steady, name),
                       warmup=_column(warm, name)) for name in STAGES]
    records += [metric('press.first_view.radar.input_us', [first_radar['input_us']]),
                metric('press.first_view.forecast.input_us', [first_forecast['input_us']]),
                metric('press.traced.input_us', _column(traced, 'input_us'))]
    return {'metrics': records, 'conditions': {'before': before, 'after': after},
            'pixels': {'steady_min': least, 'steady_max': max(_column(steady, 'pixels')),
                       'first_radar': first_radar['pixels'],
                       'first_forecast': first_forecast['pixels']},
            'trace_cost_us': records[-1]['p50'] - records[0]['p50']}


def soak(drv, guard, bundle):
    """Take SOAK presses on the view button of Weather in Forecast, for the
    pause ceiling.  ``guard`` is as _prepare() takes it.  Returns the
    metric and the conditions before and after."""
    window = _prepare(drv, guard, bundle)
    sentinel, before = Sentinel(drv), conditions(drv)
    inside, outside = _points(drv, window, window['frame'])
    samples = [press(drv, guard, inside, outside) for _ in range(SOAK)]
    now = _radar(drv)
    if not run._at_rest(now):
        raise CheckFailed(f'presses released outside the view button left Forecast: {now}')
    sentinel.check('the soak')
    after = conditions(drv)
    _held(before, after, 'the soak')
    records = [metric('press.soak.input_us', _column(samples, 'input_us'))]
    return {'metrics': records, 'conditions': {'before': before, 'after': after}}


# Transitions

def _watch(drv, start, wanted, deadline, what):
    """Read each of ``wanted``, a dict of name to a function that says
    whether its state shows, in turn and with no wait between two reads.

    Returns the microseconds from ``start`` on the host's clock to the read
    that first showed each, and the longest time between two reads of one
    state.  Raises CheckFailed naming the states not shown ``deadline``
    seconds after ``start``.
    """
    seen, step, last = {}, 0.0, start
    while len(seen) < len(wanted):
        for name, shows in wanted.items():
            if name not in seen and shows():
                seen[name] = round((drv.clock() - start) * 1000000)
        now = drv.clock()
        step, last = max(step, now - last), now
        if now - start >= deadline and len(seen) < len(wanted):
            raise CheckFailed(f'{what}: {", ".join(sorted(set(wanted) - set(seen)))} not seen in '
                              f'{deadline:g} s')
    return seen, round(step * 1000000)


def _tap_view(drv, guard, window, frame):
    """Tap the view button of Weather at ``frame`` and return the host's
    time just before the tap was written."""
    px, py = run._button(frame)
    over = run._covering(drv, window['id'], px, py)
    if over:
        raise CheckFailed(f'the view button of Weather at {px},{py} is under {over}')
    start = drv.clock()
    guard.pointer('tap', px, py)
    return start


def _radar_shown(drv):
    now = _radar(drv)
    return (now['view'], now['state'], now['live_images']) == ('radar', 'ready', 1)


def transitions(drv, guard, bundle, screen, profile):
    """Time the Radar round trip and the launch of each of LAUNCHES,
    TRANSITIONS times each, on the host's clock: from just before the write
    that starts a transition to the read that first shows its state.

    ``guard`` is as _prepare() takes it.  ``weather.radar.resize_us`` ends
    with the Radar frame in the window list, ``tile_ready_us`` with the
    radar ready on its image, ``return_us`` with Forecast, no image and the
    frame of before, and ``app.launch.<id>_us`` with the program's window.
    Each time includes the write and one read, and each metric's
    resolution is the longest time between two reads of its sequences.
    """
    window = _prepare(drv, guard, bundle)
    sentinel, before = Sentinel(drv), conditions(drv)
    frame = window['frame']
    grown = run._radar_frame(frame, screen)
    over = run._covering(drv, window['id'], *run._button(grown))
    if over:
        raise CheckFailed(f'the view button of Weather in Radar would be under {over}')
    guard.defer('return Weather to Forecast', lambda: run._return_to_forecast(drv, guard))
    times = {'resize': [], 'tile_ready': [], 'return': []}
    steps = dict.fromkeys(times, 0)
    for _trip in range(TRANSITIONS):
        start = _tap_view(drv, guard, window, frame)
        seen, step = _watch(drv, start, {'resize': lambda: _frame(drv) == grown,
                                         'tile_ready': lambda: _radar_shown(drv)},
                            READY_DEADLINE, 'Radar after the tap')
        for name in seen:
            times[name].append(seen[name])
            steps[name] = max(steps[name], step)
        start = _tap_view(drv, guard, window, grown)
        seen, step = _watch(drv, start, {
            'return': lambda: (_radar(drv)['view'], _radar(drv)['live_images']) == ('forecast', 0)
            and _frame(drv) == frame}, 5.0, 'Forecast after the tap')
        times['return'].append(seen['return'])
        steps['return'] = max(steps['return'], step)
        run._poll(drv, lambda: _radar(drv), run._at_rest, 5.0, 'Weather at rest in Forecast')
    records = [metric(f'weather.radar.{name}_us', times[name], clock='host',
                      resolution=steps[name]) for name in times]
    titles = {entry[0]: entry[1] for entry in programs.PROGRAMS[profile]}
    for name in LAUNCHES:
        program = _launch_id(name, profile)
        took, step = [], 0
        for _launch in range(TRANSITIONS):
            known = {row['id'] for row in windows(drv)}

            def opened():
                return [row for row in windows(drv) if row['id'] not in known]
            start = drv.clock()
            drv.write(programs.LAUNCH, program)
            seen, each = _watch(drv, start, {'window': lambda: bool(opened())},
                                programs.LAUNCH_DEADLINE, f'a window of {program}')
            rows = opened()
            if len(rows) != 1 or rows[0]['title'] != titles[program]:
                raise CheckFailed(f'one window titled {titles[program]!r} expected of {program}; '
                                  'the list has ' + ', '.join(f'{row["id"]} {row["title"]!r}'
                                                              for row in rows))
            took.append(seen['window'])
            step = max(step, each)
            drv.write(f'/surface/windows/{rows[0]["id"]}/close', '1')
            run._poll(drv, opened, lambda rows: not rows, programs.CLOSE_DEADLINE,
                      f'the window of {program} closed')
        records.append(metric(f'app.launch.{name.replace("-", "_")}_us', took, clock='host',
                              resolution=step))
    sentinel.check('the transitions')
    after = conditions(drv)
    _held(before, after, 'the transitions')
    return {'metrics': records, 'conditions': {'before': before, 'after': after}}


# A replayed drag and its trace

def read_trace(drv):
    """Read /surface/trace: return its first line's fields, its records as
    dicts with TRACE_COLUMNS, and the bytes read."""
    text = drv.read_text(TRACE)
    first, _, rest = text.partition('\n')
    head = driver.parse_record(first, TRACE_RECORD)
    records = []
    for line in rest.splitlines():
        cells = line.split()
        if len(cells) != 8 or cells[0] != 'T' or not all(c.lstrip('-').isdigit() for c in cells[1:]):
            raise driver.RecordError(f'{TRACE}: {line!r} is not a trace record')
        records.append(dict(zip(TRACE_COLUMNS, (int(c) for c in cells[1:]))))
    if len(records) != head['count']:
        raise driver.RecordError(f'{TRACE}: count={head["count"]} and {len(records)} records '
                                 'read: the reply is truncated')
    return head, records, len(text.encode())


def motion_report(head, records, steps):
    """Judge the trace of replays of ``steps`` moves each and return its
    figures.

    A frame is the set of records with one completion time; the position
    it shows, and the replay it belongs to, are those of the last of them.
    ``latency`` is each shown move's completion less its due time,
    ``post_delay`` each move's posting less its due time, ``gaps`` the
    times between two frames of one replay, ``pauses`` the times between
    the last frame of a replay and the first of the next, which the host
    takes to start it, ``leading_gap`` the first frame less the first due
    time and ``trailing_gap`` the last frame less the last due time.  Raises
    CheckFailed for an overflow, a recording or a replay still running, a
    move count that is not a multiple of ``steps``, a time before its due
    time, a last move with no frame, or no shown position between the ends
    of the replays.
    """
    if head['overflow']:
        raise CheckFailed(f'the trace overflowed: {head["overflow"]} moves had no record')
    if head['armed'] or head['replay']:
        raise CheckFailed(f'the trace was read with armed={head["armed"]} replay={head["replay"]}')
    if not records or len(records) % steps or any(
            record['seq'] != at % steps + 1 for at, record in enumerate(records)):
        raise CheckFailed(f'the trace has {len(records)} records, not whole replays of {steps} '
                          'moves numbered from 1')
    late = [record for record in records if record['post'] < record['sched']
            or (record['present'] and record['present'] < record['post'])]
    if late:
        raise CheckFailed(f'a trace record is out of order: {late[0]}')
    if not records[-1]['present']:
        raise CheckFailed('the last move of the trace was never shown: ' + str(records[-1]))
    shown = [record for record in records if record['present']]
    frames, replay = {}, {}
    for at, record in enumerate(records):
        if record['present']:
            frames[record['present']] = record
            replay[record['present']] = at // steps
    order = sorted(frames)
    pairs = list(zip(order, order[1:]))
    ends = {(record['x'], record['y']) for record in records if record['seq'] == steps}
    positions = {(frames[at]['x'], frames[at]['y']) for at in order}
    if not positions - ends:
        raise CheckFailed(f'the trace shows no position between the ends of the replays: '
                          f'{len(order)} frames at {sorted(positions)}')
    return {'latency': [record['present'] - record['sched'] for record in shown],
            'post_delay': [record['post'] - record['sched'] for record in records],
            'gaps': [b - a for a, b in pairs if replay[a] == replay[b]],
            'pauses': [b - a for a, b in pairs if replay[a] != replay[b]],
            'leading_gap': order[0] - records[0]['sched'],
            'trailing_gap': order[-1] - records[-1]['sched'],
            'frames': len(order), 'positions': len(positions), 'shown': len(shown),
            'moves': len(records), 'dropped_moves': head['dropped_moves']}


def _replay(drv, start, end, load=None):
    """Replay REPLAY_STEPS moves from ``start`` to ``end`` and return once
    the trace reads no replay in progress.  The trace is not read while the
    moves are posted: the read would take the kernel's turns.  ``load`` is
    called once the replay has started."""
    drv.write(programs.CONTROL, f'replay={start[0]},{start[1]},{end[0]},{end[1]},'
                                f'{REPLAY_STEPS},{REPLAY_PERIOD}')
    if load:
        load()
    drv.sleep(REPLAY_STEPS * REPLAY_PERIOD / 1000 + 0.1)
    run._poll(drv, lambda: read_trace(drv)[0], lambda head: not head['replay'], REPLAY_SETTLE,
              'the end of the replay')


def traced_drag(drv, guard, start, end, between=None, load=None):
    """Press at ``start``, replay REPLAY_STEPS moves to ``end`` and as many
    back with the trace recording, release, and return motion_report() of
    the trace with its size as ``trace_bytes``.

    ``between`` is called with the pointer held at ``end``, and ``load``
    once the first replay has started.  The last moves are given
    REPLAY_SETTLE for their frames.  The caller defers a ``trace=off`` for
    a failure that leaves the trace recording.
    """
    drv.write(programs.CONTROL, 'trace=arm')
    guard.pointer('down', *start)
    _replay(drv, start, end, load)
    if between:
        between()
    _replay(drv, end, start)
    run._poll(drv, lambda: read_trace(drv)[0], lambda head: not head['waiting'], REPLAY_SETTLE,
              'a frame for the last moves of the replay')
    guard.pointer('up', *start)
    drv.write(programs.CONTROL, 'trace=off')
    head, records, size = read_trace(drv)
    return {**motion_report(head, records, REPLAY_STEPS), 'trace_bytes': size}


def motion_metrics(kind, reports):
    """The metrics ``motion.<kind>.*`` of the reports of traced drags: the
    latencies, posting delays and frame gaps of all of them, and the shown
    positions and dropped moves of each."""
    def every(key):
        return [value for report in reports for value in report[key]]
    return [metric(f'motion.{kind}.latency_us', every('latency')),
            metric(f'motion.{kind}.post_delay_us', every('post_delay')),
            metric(f'motion.{kind}.frame_gap_us', every('gaps')),
            metric(f'motion.{kind}.positions', [report['positions'] for report in reports],
                   unit='count', direction='higher'),
            metric(f'motion.{kind}.dropped_moves',
                   [report['dropped_moves'] for report in reports], unit='count')]


def _summary(report):
    return {key: value for key, value in report.items()
            if key not in ('latency', 'post_delay', 'gaps', 'trace_bytes')}


def _follows(drv, read, start, travel, what):
    """Return a call that waits up to run.LIST_DEADLINE for the frame
    ``read`` returns to lie within FOLLOW_SLOP of ``start`` moved by
    ``travel``."""
    want = (start[0] + travel[0], start[1] + travel[1])

    def near(now):
        return (now is not None and abs(now[0] - want[0]) <= FOLLOW_SLOP
                and abs(now[1] - want[1]) <= FOLLOW_SLOP and now[2:] == start[2:])
    return lambda: run._poll(drv, read, near, run.LIST_DEADLINE,
                             f'{what} near {want} with the pointer {travel} from its press')


def _widget_drag(drv, guard, screen):
    """Write MOTION_FIXED and return the Weather widget's ID, its frame at
    rest and the press and far points of a drag of it."""
    for path, value in MOTION_FIXED:
        run._set(drv, path, value, run.THEME_DEADLINE)
    window = run._weather(drv)
    frame = run._rested(drv)[window['id']]
    start = run._press_point(drv, window['id'], (REPLAY_TRAVEL, 0), screen)
    return window['id'], frame, start, (start[0] + REPLAY_TRAVEL, start[1])


def motion(drv, guard, screen, net=True):
    """Drag the Weather widget REPLAY_TRAVEL pixels to the right and back
    with replayed moves and judge their trace.

    ``guard`` saves SETTINGS.  Writes MOTION_FIXED, presses a clear point
    of the widget and makes a traced_drag().  Fails as motion_report() does,
    when the widget is not within FOLLOW_SLOP of the pointer at the far
    end, and when it does not stand where it stood after the release.
    Returns the metrics, the report and the bytes of the trace.
    """
    _wid, frame, start, end = _widget_drag(drv, guard, screen)
    sentinel, before = Sentinel(drv), conditions(drv, net)
    guard.defer('stop the trace', lambda: drv.write(programs.CONTROL, 'trace=off'))
    report = traced_drag(drv, guard, start, end, _follows(
        drv, lambda: _frame(drv), frame, (REPLAY_TRAVEL, 0), 'Weather'))
    run._poll(drv, lambda: _frame(drv), lambda now: now == frame, run.SNAP_SETTLE,
              f'Weather back at {frame} after the drag')
    sentinel.check('the drag')
    after = conditions(drv, net)
    _held(before, after, 'the drag')
    return {'metrics': motion_metrics('drag', [report]),
            'conditions': {'before': before, 'after': after}, 'report': _summary(report),
            'trace_bytes': report['trace_bytes']}


def drag_soak(drv, guard, screen, net=True):
    """Make SOAK_DRAGS drags of the Weather widget as motion() does and
    return their figures as ``motion.soak.*``: enough frames for a pause
    one drag misses."""
    _wid, frame, start, end = _widget_drag(drv, guard, screen)
    sentinel, before = Sentinel(drv), conditions(drv, net)
    guard.defer('stop the trace', lambda: drv.write(programs.CONTROL, 'trace=off'))
    reports = []
    for _drag in range(SOAK_DRAGS):
        reports.append(traced_drag(drv, guard, start, end, _follows(
            drv, lambda: _frame(drv), frame, (REPLAY_TRAVEL, 0), 'Weather')))
        run._poll(drv, lambda: _frame(drv), lambda now: now == frame, run.SNAP_SETTLE,
                  f'Weather back at {frame} after drag {len(reports)}')
    sentinel.check('the drags')
    after = conditions(drv, net)
    _held(before, after, 'the drags')
    return {'metrics': motion_metrics('soak', reports),
            'conditions': {'before': before, 'after': after}, 'drags': len(reports),
            'frames': sum(report['frames'] for report in reports)}


# A program window: its drag, its keys, and presses that leave and enter it

def _launch_id(name, profile):
    """Return the launch ID in ``profile`` of the program this module calls
    ``name``: PROGRAM is the Calculator, which programs.calculator() names,
    and each other name is the ID."""
    return programs.calculator(profile) if name == PROGRAM else name


def _launch(drv, profile, deadline=programs.LAUNCH_DEADLINE):
    """Launch PROGRAM, wait for its one focused window and return its row
    after WINDOW_SETTLE.  The guard closes the window."""
    program = _launch_id(PROGRAM, profile)
    title = {entry[0]: entry[1] for entry in programs.PROGRAMS[profile]}[program]
    known = {row['id'] for row in windows(drv)}
    drv.write(programs.LAUNCH, program)

    def opened():
        return [row for row in windows(drv) if row['id'] not in known and not row['widget']]
    row = run._poll(drv, opened, lambda rows: len(rows) == 1 and rows[0]['focused']
                    and rows[0]['title'] == title, deadline,
                    f'one focused window titled {title!r} for {PROGRAM}')[0]
    drv.sleep(WINDOW_SETTLE)
    return row


def _window_frame(drv, wid):
    rows = [row for row in windows(drv) if row['id'] == wid]
    return rows[0]['frame'] if rows else None


def _tab(drv, row):
    """The point of the tab of the window ``row`` a press holds."""
    point = (row['frame'][0] + TAB_POINT[0], row['frame'][1] + TAB_POINT[1])
    over = run._covering(drv, row['id'], *point)
    if over:
        raise CheckFailed(f'the tab of {PROGRAM} at {point[0]},{point[1]} is under {over}')
    return point


def window_drag(drv, guard, screen, profile, net=True):
    """Drag the window of PROGRAM REPLAY_TRAVEL pixels by its tab and back
    with replayed moves and judge their trace, as ``motion.window.*``.

    ``guard`` saves SETTINGS and closes the program it launches.  The
    drag goes right, or left when the window has no room on its right.
    Fails as motion() does of the window.
    """
    for path, value in MOTION_FIXED:
        run._set(drv, path, value, run.THEME_DEADLINE)
    row = _launch(drv, profile)
    frame, start = row['frame'], _tab(drv, row)
    travel = REPLAY_TRAVEL if frame[0] + frame[2] + REPLAY_TRAVEL <= screen[0] else -REPLAY_TRAVEL
    if start[0] + travel < 0:
        raise CheckFailed(f'{PROGRAM} at {frame} has no room for a drag of {REPLAY_TRAVEL} px')
    sentinel, before = Sentinel(drv), conditions(drv, net)
    guard.defer('stop the trace', lambda: drv.write(programs.CONTROL, 'trace=off'))

    def read():
        return _window_frame(drv, row['id'])
    report = traced_drag(drv, guard, start, (start[0] + travel, start[1]),
                         _follows(drv, read, frame, (travel, 0), PROGRAM))
    run._poll(drv, read, lambda now: now == frame, run.SNAP_SETTLE,
              f'{PROGRAM} back at {frame} after the drag')
    sentinel.check('the window drag')
    after = conditions(drv, net)
    _held(before, after, 'the window drag')
    return {'metrics': motion_metrics('window', [report]),
            'conditions': {'before': before, 'after': after}, 'report': _summary(report),
            'frame': frame, 'travel': travel}


def _stage_metrics(name, samples, warmup=()):
    """``press.<name>.input_us`` and its three stages from press records."""
    return [metric(f'press.{name}.{field}', _column(samples, field),
                   warmup=_column(warmup, field)) for field in ('input_us', *STAGES)]


def key_presses(drv, guard, profile, net=True):
    """Time presses on the keys of PROGRAM by stage, as
    ``press.program_key.*``.

    ``guard`` saves SETTINGS and closes the program it launches.  After
    KEY_WARMUP presses at the first of KEY_POINTS, presses each point
    KEY_PRESSES times and releases on the window's tab, outside the key.
    Returns the metrics and the least and most pixels a press repainted.
    """
    row = _launch(drv, profile)
    x, y, w, h = row['frame']
    outside = _tab(drv, row)
    points = [(x + w * fx // 1000, y + h * fy // 1000) for fx, fy in KEY_POINTS]
    for point in points:
        over = run._covering(drv, row['id'], *point)
        if over:
            raise CheckFailed(f'the key of {PROGRAM} at {point[0]},{point[1]} is under {over}')
    sentinel, before = Sentinel(drv), conditions(drv, net)
    warm = [press(drv, guard, points[0], outside) for _n in range(KEY_WARMUP)]
    samples = [press(drv, guard, point, outside) for point in points for _n in range(KEY_PRESSES)]
    if _window_frame(drv, row['id']) != row['frame']:
        raise CheckFailed(f'{PROGRAM} moved from {row["frame"]} under presses on its keys')
    sentinel.check('the key presses')
    after = conditions(drv, net)
    _held(before, after, 'the key presses')
    pixels = _column(samples, 'pixels')
    return {'metrics': _stage_metrics('program_key', samples, warm),
            'conditions': {'before': before, 'after': after},
            'pixels': {'least': min(pixels), 'most': max(pixels)}, 'frame': row['frame']}


def _in_forecast(drv, frame):
    """Raise CheckFailed unless Weather shows Forecast at ``frame``."""
    view, now = _radar(drv)['view'], _frame(drv)
    if view != 'forecast' or now != frame:
        raise CheckFailed(f'Weather reads {view} at {now} after a press released outside its '
                          f'view button; forecast at {frame} expected')


def switch_presses(drv, guard, bundle, profile):
    """Time presses that go from PROGRAM's window to the Weather widget and
    back, as ``press.switch.*``.

    ``guard`` is as _prepare() takes it and closes the program launched.
    SWITCH_PAIRS times: a press and release on the program's tab, then a
    press on the view button of Weather, released outside it.  Each
    press lands on a surface the press before it left, and the last is on
    the widget: a press and release on a tab as the last gesture before
    its window closes makes the next window ignore its first drag
    (tikuSurface#44).  Fails when a press on the widget leaves it out of
    Forecast or off its frame, or the program moved.
    """
    window = _prepare(drv, guard, bundle)
    row = _launch(drv, profile)
    tab = _tab(drv, row)
    inside, outside = _points(drv, window, window['frame'])
    sentinel, before = Sentinel(drv), conditions(drv)
    widget, program = [], []
    for _pair in range(SWITCH_PAIRS):
        program.append(press(drv, guard, tab, tab))
        widget.append(press(drv, guard, inside, outside))
        _in_forecast(drv, window['frame'])
    if _window_frame(drv, row['id']) != row['frame']:
        raise CheckFailed(f'{PROGRAM} moved from {row["frame"]} under presses on its tab')
    sentinel.check('the switching presses')
    after = conditions(drv)
    _held(before, after, 'the switching presses')
    return {'metrics': _stage_metrics('switch', program + widget),
            'conditions': {'before': before, 'after': after},
            'pixels': {'to_widget': sorted(_column(widget, 'pixels')),
                       'to_program': sorted(_column(program, 'pixels'))}}


# A scroll

def scroll(drv, guard, bundle, deadline=15.0):
    """Scroll the first article of the fixture's feed by run.SCROLL_STEP
    pixels and back with replayed moves and judge their trace, as
    ``motion.scroll.*``.

    ``guard`` has the package channel.  Requires no News reader open, as
    run.news_reading() does, and leaves the News widget's feed as that
    does.  Opens the reader with the photo released, presses in the
    article and makes a traced_drag() upwards.  Fails as motion_report()
    does, when the article has not scrolled at the far end, and when it
    does not read as it opened after the release.  The guard closes the
    reader.
    """
    if any(row['title'] == run.NEWS_TITLE and not row['widget'] for row in windows(drv)):
        raise CheckFailed(f'{run.NEWS_TITLE} is open: the measurement opens and closes its own '
                          'reader and leaves this one as it finds it')
    status = drv.read_text(run.NEWS_STATUS)
    guard.defer('fetch the own feed of the News widget', lambda: run.own_news(drv, status),
                restored=True)
    guard.arm(guard.fixtures(bundle))
    guard.release(run.PHOTO_TAG)
    known = {row['id'] for row in windows(drv)}
    window, point, opened = run._open_reader(drv, known, 'ready', deadline)
    drv.sleep(WINDOW_SETTLE)
    sentinel, before = Sentinel(drv), conditions(drv)
    guard.defer('stop the trace', lambda: drv.write(programs.CONTROL, 'trace=off'))
    far = []

    def between():
        far.append(run._poll(drv, lambda: run._reading(drv), lambda now: now['scroll_y'] > 0,
                             run.MOVE_DEADLINE, 'the article scrolled with the pointer '
                             f'{run.SCROLL_STEP} px above its press'))
    report = traced_drag(drv, guard, point, (point[0], point[1] - run.SCROLL_STEP), between)
    run._poll(drv, lambda: run._reading(drv), lambda now: now == opened, run.MOVE_DEADLINE,
              f'the article as it opened, {run._position(opened)}, after the scroll back')
    sentinel.check('the scroll')
    after = conditions(drv)
    _held(before, after, 'the scroll')
    return {'metrics': motion_metrics('scroll', [report]),
            'conditions': {'before': before, 'after': after}, 'report': _summary(report),
            'frame': window['frame'], 'scrolled': far[0]['scroll_y']}


def _aside(drv, reader, frame, screen):
    """Move the window ``reader`` to the right of the band a widget at
    ``frame`` is dragged through, when the two overlap, and return the
    window's frame.  Raises CheckFailed when fewer than ASIDE_VISIBLE of
    its columns would stay on ``screen``."""
    band = (frame[0], frame[1], frame[2] + REPLAY_TRAVEL + FOLLOW_SLOP, frame[3])
    if not run._overlap(band, reader['frame']):
        return reader['frame']
    aside = (band[0] + band[2], *reader['frame'][1:])
    if aside[0] + ASIDE_VISIBLE > screen[0]:
        raise CheckFailed(f'{run.NEWS_TITLE} at {reader["frame"]} lies over the drag of Weather '
                          f'at {frame}, and the screen has no room to the right of it')
    drv.write(f'/surface/windows/{reader["id"]}/frame', ','.join(str(v) for v in aside))
    run._poll(drv, lambda: _window_frame(drv, reader['id']), lambda now: now == aside,
              run.LIST_DEADLINE, f'{run.NEWS_TITLE} moved to {aside}')
    return aside


# Under load

def loaded(drv, guard, bundle, screen, profile, deadline=15.0):
    """Drag the Weather widget while the News reader decodes a photo, and
    press its view button while PROGRAM launches, as ``motion.loaded.*``
    and ``press.loaded.*``.

    ``guard`` is as _prepare() takes it.  Requires no News reader open and
    leaves the News widget's feed, as run.news_reading() does.  The reader
    is opened on the fixture's feed with its photo held and, where it lies
    over the widget's drag, moved to the right of it; the drag is
    motion()'s, with PHOTO_TAG released once its first replay has started,
    and the photo is ready within ``deadline`` of its end.  Then LOAD_PRESSES times: the
    launch is written, the button pressed at once and released outside it,
    and the program's window closed.  Fails as motion() and press() do,
    and when the photo does not arrive or a launch brings no window.  The
    guard closes what a failure leaves open.
    """
    if any(row['title'] == run.NEWS_TITLE and not row['widget'] for row in windows(drv)):
        raise CheckFailed(f'{run.NEWS_TITLE} is open: the measurement opens and closes its own '
                          'reader and leaves this one as it finds it')
    status = drv.read_text(run.NEWS_STATUS)
    guard.defer('fetch the own feed of the News widget', lambda: run.own_news(drv, status),
                restored=True)
    window = _prepare(drv, guard, bundle)
    _wid, frame, start, end = _widget_drag(drv, guard, screen)
    program = _launch_id(PROGRAM, profile)
    title = {entry[0]: entry[1] for entry in programs.PROGRAMS[profile]}[program]
    known = {row['id'] for row in windows(drv)}
    reader, _point, _opened = run._open_reader(drv, known, 'loading', deadline)
    aside = _aside(drv, reader, frame, screen)
    drv.sleep(WINDOW_SETTLE)
    sentinel, before = Sentinel(drv), conditions(drv)
    guard.defer('stop the trace', lambda: drv.write(programs.CONTROL, 'trace=off'))
    report = traced_drag(drv, guard, start, end, _follows(
        drv, lambda: _frame(drv), frame, (REPLAY_TRAVEL, 0), 'Weather'),
        load=lambda: guard.release(run.PHOTO_TAG))
    run._poll(drv, lambda: run._reading(drv), lambda now: now['photo_state'] == 'ready',
              deadline, f'the photo of the article after {run.PHOTO_TAG} was released',
              lambda now: 'the photo was not loaded' if now['photo_state'] == 'error' else None)
    run._poll(drv, lambda: _frame(drv), lambda now: now == frame, run.SNAP_SETTLE,
              f'Weather back at {frame} after the drag')
    run._close_reader(drv, reader)

    def opened():
        return [row for row in windows(drv) if row['id'] not in known and not row['widget']]

    def shut():
        for row in opened():
            drv.write(f'/surface/windows/{row["id"]}/close', '1')
        run._poll(drv, opened, lambda rows: not rows, programs.CLOSE_DEADLINE,
                  f'the window of {PROGRAM} closed')
    inside, outside = _points(drv, window, frame)
    samples = []
    for _press in range(LOAD_PRESSES):
        drv.write(programs.LAUNCH, program)
        samples.append(press(drv, guard, inside, outside))
        run._poll(drv, opened, lambda rows: len(rows) == 1 and rows[0]['title'] == title,
                  programs.LAUNCH_DEADLINE, f'one window titled {title!r} for {PROGRAM}')
        shut()
        _in_forecast(drv, frame)
    sentinel.check('the drag and the presses under load')
    after = conditions(drv)
    _held(before, after, 'the drag and the presses under load')
    return {'metrics': motion_metrics('loaded', [report]) + _stage_metrics('loaded', samples),
            'conditions': {'before': before, 'after': after}, 'report': _summary(report),
            'launches': len(samples), 'reader': aside}


# Memory

def _used(record, name):
    """The ``used/capacity`` pair of the memory record's field ``name``."""
    used, slash, capacity = record[name].partition('/')
    if not (slash and used.isdigit() and capacity.isdigit()) or int(used) > int(capacity):
        raise driver.RecordError(f'{run.MEMORY}: {name}={record[name]!r} is not used/capacity')
    return int(used), int(capacity)


def memory(drv, guard, bundle, screen):
    """Read heap_live around Radar round trips.

    ``guard`` is as _prepare() takes it.  Reads the lowest heap_live at
    rest, the reading with Radar ready, and the settled reading after each
    of MEMORY_TRIPS round trips, every one of which ends with no radar
    image.  ``memory.radar.growth_per_trip_bytes`` is the growth between
    the last two of those readings for each trip, rounded up.  A reading
    below the one at rest counts as 0 in a metric and keeps its sign in
    ``heap``.  Fails as run._settled_heap() does.
    """
    window = _prepare(drv, guard, bundle)
    sentinel, before = Sentinel(drv), conditions(drv)
    guard.defer('return Weather to Forecast', lambda: run._return_to_forecast(drv, guard))
    heap = {'rest': run._lowest_heap(drv)}
    for trip in range(1, MEMORY_TRIPS[-1] + 1):
        grown = _open(drv, guard, window, screen)
        if trip == 1:
            heap['radar'] = drv.read_record(run.MEMORY, run.MEMORY_RECORD)['heap_live']
        _back(drv, guard, window, grown)
        if trip in MEMORY_TRIPS:
            heap[trip] = run._settled_heap(drv, heap['rest'], f'{trip} round trips')
    low, high = MEMORY_TRIPS[-2], MEMORY_TRIPS[-1]
    growth = max(0, -(-(heap[high] - heap[low]) // (high - low)))
    sentinel.check('the round trips')
    after = conditions(drv)
    _held(before, after, 'the round trips')

    def kept(key):
        return [max(0, heap[key] - heap['rest'])]
    records = [metric('memory.radar.open_bytes', kept('radar'), unit='bytes'),
               metric('memory.radar.retained_bytes', kept(MEMORY_TRIPS[0]), unit='bytes'),
               metric('memory.radar.retained_last_bytes', kept(high), unit='bytes'),
               metric('memory.radar.growth_per_trip_bytes', [growth], unit='bytes')]
    return {'metrics': records, 'conditions': {'before': before, 'after': after},
            'round_trips': high, 'heap': {str(key): value for key, value in heap.items()}}


def stacks(drv, board, deadline=SCAN_DEADLINE):
    """Read the stacks' headroom once two more rounds of stack scans have
    run, so the figures cover every use before this call.

    ``stack.desktop.headroom_bytes`` is the desktop stack's capacity less
    its deepest use.  The memory record adds the workers' deepest uses up,
    so ``stack.jobs.headroom_bytes`` is one worker's stack, JOB_STACK of
    ``board``, less that sum: no worker has less.
    """
    first = drv.read_record(run.MEMORY, run.MEMORY_RECORD)['scan_gen']
    record = run._poll(drv, lambda: drv.read_record(run.MEMORY, run.MEMORY_RECORD),
                       lambda now: now['scan_gen'] >= first + 2, deadline,
                       f'two rounds of stack scans after scan_gen={first}', interval=0.5)
    stack, jobs = _used(record, 'stack'), _used(record, 'jobs')
    each = JOB_STACK[board]
    if jobs[1] % each or not jobs[1]:
        raise CheckFailed(f'{run.MEMORY}: jobs={record["jobs"]} is not whole stacks of {each} '
                          'bytes')
    if jobs[0] > each:
        raise CheckFailed(f'{run.MEMORY}: jobs={record["jobs"]}: the workers used more than the '
                          f'{each} bytes of one stack between them, and the record does not say '
                          'which')
    records = [metric('stack.desktop.headroom_bytes', [stack[1] - stack[0]], unit='bytes',
                      direction='higher'),
               metric('stack.jobs.headroom_bytes', [each - jobs[0]], unit='bytes',
                      direction='higher')]
    return {'metrics': records, 'stack': record['stack'], 'jobs': record['jobs'],
            'workers': jobs[1] // each, 'scan_gen': record['scan_gen']}


# The suite

# Key and label, in run order.  ``stacks`` is last: its figures cover what
# the measurements before it used.
CATEGORIES = (
    ('inventory', 'The board is the candidate'),
    ('press', 'A press on the Weather view button, by stage'),
    ('keys', 'Presses on the keys of a program'),
    ('switch', 'Presses that go from a program to a widget and back'),
    ('transitions', 'The Radar round trip and program launches'),
    ('motion', 'A replayed drag of a widget and its trace'),
    ('window-drag', 'A replayed drag of a program window'),
    ('scroll', 'A replayed scroll of an article'),
    ('loaded', 'A drag and presses while a program launches'),
    ('memory', 'The memory Radar round trips keep'),
    ('soak', 'Presses under the pause ceiling'),
    ('drag-soak', 'Drags under the stall ceiling'),
    ('stacks', 'The headroom of the desktop and worker stacks'),
)
# The measurements that arm the fixture package.
FIXTURE_CHECKS = ('press', 'switch', 'transitions', 'scroll', 'loaded', 'memory', 'soak')


# The measurements of a board other than the P4X, which has each of
# CATEGORIES.  The EK-RA8P1 and the S31 Korvo-1 have those outside
# FIXTURE_CHECKS: their images have no fixture source.
BOARD_CHECKS = {'ra8p1': ('inventory', 'keys', 'motion', 'window-drag', 'drag-soak', 'stacks'),
                'esp32s31_korvo1': ('inventory', 'keys', 'motion', 'window-drag', 'drag-soak',
                                    'stacks')}


def checks(board):
    """Return the keys of CATEGORIES the desktop of ``board`` has, in run order."""
    return [key for key, _label in CATEGORIES if key in BOARD_CHECKS.get(board, (key,))]


def refusal(selected, candidate, bundle, board=None):
    """Return why ``selected`` cannot start with these inputs, or None.
    ``board`` names the board the run is for; the candidate must be for it,
    and each selected measurement must be among checks() of the
    candidate's board."""
    keys = [key for key, _label in CATEGORIES]
    unknown = sorted(set(selected) - set(keys))
    if unknown:
        return 'unknown category: ' + ', '.join(unknown)
    if candidate is None:
        return 'a timed measurement needs --target-manifest'
    if board is not None and candidate['board'] != board:
        return f'the manifest is for board {candidate["board"]}, and the run is for {board}'
    absent = [key for key in keys if key in selected and key not in checks(candidate['board'])]
    if absent:
        return ', '.join(absent) + f': not among the measurements of board {candidate["board"]}'
    armed = [key for key in keys if key in selected and key in FIXTURE_CHECKS]
    if armed and bundle is None:
        return ', '.join(armed) + ': a measurement on the fixture needs its package beside the candidate'
    return None


def run_timed(drv, installer, selected, candidate, bundle, budgets, finished=None):
    """Run ``inventory``, then the selected measurements in CATEGORIES order.

    As run.run() does: no measurement changes a board that is not the
    candidate, one that fails with the desktop restored lets the next run,
    and after one that leaves a cleanup problem the rest are ``blocked``.
    A measurement whose samples break ``budgets``, by breaches(), is
    ``failed`` with the sentences in ``breaches`` and keeps its metrics.
    One that armed the fixture gains ``offline``, what run.offline() says
    of it.
    Returns ``(results, cleanup_ok, metrics)``: one dict per category with
    ``key``, ``status`` and ``detail``, and the metric records of every
    measurement that returned.
    """
    results, metrics = [], []

    def done(key, status, detail, check=None):
        results.append({'key': key, 'status': status, 'detail': detail,
                        **({'check': check} if check else {})})
        if finished:
            finished(results[-1])
    order = [key for key, _label in CATEGORIES if key in selected and key != 'inventory']
    try:
        drv.resync()
        done('inventory', 'passed', run.inventory(drv, candidate))
    except driver.DriverError as e:
        done('inventory', 'failed', str(e))
        for key in order:
            done(key, 'blocked', 'the board did not pass inventory')
        return results, True, metrics
    screen = run.SCREENS[candidate['board']]
    counters = run.SENT_FRAMES.get(candidate['board'], ())
    net = run.net_nodes(candidate)
    stopped = None
    for key in order:
        if stopped:
            done(key, 'blocked', f'the desktop was not restored after {stopped}')
            continue
        guard = driver.DesktopGuard(drv, settings=run.saved(SETTINGS, candidate),
                                    installer=installer,
                                    packages=run.package_list(candidate), private=run.PRIVATE,
                                    watch=(run.NET_STATE, run.NET_GENERATION, *counters),
                                    under=run.SHOWN)
        named = None
        try:
            with guard as entered:
                profile = candidate['profile']
                if key == 'press':
                    detail = press_timing(drv, entered, bundle, screen)
                elif key == 'keys':
                    detail = key_presses(drv, entered, profile, net)
                elif key == 'switch':
                    detail = switch_presses(drv, entered, bundle, profile)
                elif key == 'transitions':
                    detail = transitions(drv, entered, bundle, screen, profile)
                elif key == 'motion':
                    detail = motion(drv, entered, screen, net)
                elif key == 'window-drag':
                    detail = window_drag(drv, entered, screen, profile, net)
                elif key == 'scroll':
                    detail = scroll(drv, entered, bundle)
                elif key == 'loaded':
                    detail = loaded(drv, entered, bundle, screen, profile)
                elif key == 'memory':
                    detail = memory(drv, entered, bundle, screen)
                elif key == 'soak':
                    detail = soak(drv, entered, bundle)
                elif key == 'drag-soak':
                    detail = drag_soak(drv, entered, screen, net)
                else:
                    detail = stacks(drv, candidate['board'])
            if guard.refused is not None:
                detail['offline'] = run.offline([guard], counters)
            metrics += detail['metrics']
            found = [line for record in detail['metrics'] for line in breaches(record, budgets)]
            status = 'failed' if found else 'passed'
            if found:
                detail = {**detail, 'breaches': found}
        except driver.DriverError as e:
            status = 'failed'
            detail = '; '.join([str(e), *getattr(e, '__notes__', [])])
            named = getattr(e, 'check', None)
        if guard.notes and isinstance(detail, dict):
            detail = {**detail, 'cleanup_notes': list(guard.notes)}
        elif guard.notes:
            detail = '; '.join([str(detail), *guard.notes])
        done(key, status, detail, named)
        if guard.cleanup_ok is not True:
            stopped = key
    return results, stopped is None, metrics
