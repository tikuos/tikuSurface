#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# test_bench_driver.py - Board shell driver tests
#
# Drives the bench shell driver against a scripted TikuOS shell: commands,
# records, lists, writes, streams, reset detection, fixtures and the desktop
# guard, each with the faults it must reject.
#
# SPDX-License-Identifier: Apache-2.0

"""The shell driver parses replies strictly and restores the desktop on every exit."""
import hashlib
import importlib.util
from pathlib import Path
import re
import unittest

spec = importlib.util.spec_from_file_location('surface_bench_driver',
        Path(__file__).resolve().parents[1] / 'bench/driver.py')
driver = importlib.util.module_from_spec(spec)
spec.loader.exec_module(driver)

ROOT = Path(__file__).resolve().parents[1]

PROMPT = b'\x1b[32m\x1b[1mtikuOS:/> \x1b[0m'


class Clock:
    """Time that moves only when the driver sleeps or waits for bytes."""

    def __init__(self):
        self.now = 0.0

    def __call__(self):
        return self.now

    def sleep(self, seconds):
        self.now += seconds


class Board:
    """A scripted TikuOS shell behind a byte link.

    ``nodes`` maps a path to its text or to a function returning it.  A write
    calls ``on_write[path](value)``, which may return an error status;
    without a handler the value replaces the node's text.
    """

    def __init__(self, clock, nodes=None, echo=True):
        self.clock = clock
        self.nodes = dict(nodes or {})
        self.echo = echo
        self.on_write = {}
        self.out = bytearray()
        self.line = bytearray()
        self.executed = []
        self.silent = False
        self.dead = False
        self.streams = {}
        self.escape = 0
        self.injected = bytearray()

    # Link side
    def write(self, data):
        if self.dead:
            raise OSError(5, 'Input/output error')
        # The shell takes bytes from the injection queue before the wire's.
        data, self.injected = bytes(self.injected) + bytes(data), bytearray()
        for byte in data:
            # The arrow-key decoder takes ESC and the two bytes after it.
            if self.escape:
                self.escape = 2 if self.escape == 1 and byte == ord('[') else 0
                continue
            if byte == 0x1b:
                self.escape = 1
            elif byte == 3:
                self.line.clear()
                self.out += b'^C\r\n' + PROMPT
            elif byte in (8, 127):
                if self.line:
                    self.line.pop()
                    if self.echo:
                        self.out += b'\b \b'
            elif byte in (10, 13):
                self.out += b'\r\n'
                line = self.line.decode()
                self.line.clear()
                if line:
                    self.executed.append(line)
                    self.execute(line)
                if not self.silent:
                    self.out += PROMPT
            elif len(self.line) < 255:
                self.line.append(byte)
                if self.echo:
                    self.out.append(byte)

    def read(self, timeout):
        if self.dead:
            raise OSError(5, 'Input/output error')
        if not self.out:
            self.clock.sleep(timeout)
            return b''
        data = bytes(self.out[:64])
        del self.out[:64]
        return data

    # Shell side
    def value(self, path):
        node = self.nodes.get(path)
        return node() if callable(node) else node

    def say(self, text):
        self.out += text.replace('\n', '\r\n').encode()

    @staticmethod
    def arguments(line):
        """Split a line as the shell does: spaces separate arguments, and a
        quoted span, which ends at the next quote of its kind, is one."""
        words, i = [], 0
        while i < len(line):
            if line[i] == ' ':
                i += 1
            elif line[i] in '"\'':
                end = line.find(line[i], i + 1)
                end = len(line) if end < 0 else end
                words.append(line[i + 1:end])
                i = end + 1
            else:
                end = line.find(' ', i)
                end = len(line) if end < 0 else end
                words.append(line[i:end])
                i = end
        return words

    def execute(self, line):
        words = self.arguments(line)
        if words[0] in self.streams:
            self.out += self.streams[words[0]]
            return
        if words[0] == 'read' and len(words) >= 2:
            text = self.value(words[1])
            if text is None:
                self.say(f"read: cannot read '{words[1]}' (ENOENT)\n")
                return
            text = text[:8191]
            self.say(text if text.endswith('\n') else text + '\n')
        elif words[0] == 'write' and len(words) == 3:
            handler = self.on_write.get(words[1])
            status = handler(words[2]) if handler else None
            if handler is None:
                if words[1] not in self.nodes:
                    status = 'ENOENT'
                else:
                    self.nodes[words[1]] = words[2] + '\n'
            if status:
                self.say(f"write: cannot write '{words[1]}' ({status})\n")
        else:
            self.say(f"Unknown command: {words[0]}\nType 'help' for a list of commands.\n")


def make(nodes=None, echo=True):
    clock = Clock()
    board = Board(clock, nodes, echo)
    return board, driver.Driver(board, clock=clock, sleep=clock.sleep, timeout=2.0)


TIMING = driver.Schema('surface.timing', 1, (
    driver.Field('frame', unit='us'), driver.Field('max_frame', unit='us'),
    driver.Field('frame_app', hi=64), driver.Field('frame_count'),
    driver.Field('pending', hi=1)))

RECORD = 'frame_us=20000 max_frame_us=21000 frame_app=3 frame_count=118 pending=0\n'


class CommandTests(unittest.TestCase):
    def test_reply_loses_its_echo_and_prompt(self):
        board, drv = make({'/a': 'one\n'})
        self.assertEqual('one\n', drv.command('read /a'))
        board, drv = make({'/a': 'one\n'}, echo=False)
        self.assertEqual('one\n', drv.command('read /a'))

    def test_line_over_255_bytes_is_refused_before_sending(self):
        board, drv = make()
        with self.assertRaisesRegex(driver.DriverError, '255'):
            drv.command('read /' + 'x' * 250)
        self.assertEqual([], board.executed)

    def test_control_bytes_are_refused(self):
        board, drv = make()
        for line in ('read /a\nread /b', 'read\t/a', 'read /a\x03'):
            with self.assertRaises(driver.DriverError):
                drv.command(line)
        self.assertEqual([], board.executed)

    def test_no_prompt_is_a_lost_link(self):
        board, drv = make({'/a': 'one\n'})
        board.silent = True
        with self.assertRaisesRegex(driver.LinkLost, 'read /a'):
            drv.command('read /a')

    def test_link_error_is_a_lost_link(self):
        board, drv = make({'/a': 'one\n'})
        board.dead = True
        with self.assertRaises(driver.LinkLost):
            drv.command('read /a')

    def test_output_before_the_echo_is_refused(self):
        board, drv = make({'/a': 'one\n'})
        board.out += b'late log line\r\n'
        with self.assertRaisesRegex(driver.DriverError, 'echo'):
            drv.command('read /a')

    def test_stray_bytes_change_the_command_until_resync(self):
        board, drv = make({'/a': 'one\n'})
        board.line += b'xy'
        with self.assertRaises(driver.DriverError):
            drv.read_text('/a')
        self.assertEqual('xyread /a', board.executed[-1])
        board.line += b'zz'
        ran = len(board.executed)
        drv.resync()
        self.assertEqual('one\n', drv.read_text('/a'))
        self.assertEqual(['read /a'], board.executed[ran:])

    def test_answer_to_a_ctrl_c_taken_before_the_command_is_skipped(self):
        board, drv = make({'/a': 'one\n'})
        board.injected.append(3)
        self.assertEqual('one\n', drv.read_text('/a'))
        self.assertEqual(['read /a'], board.executed)

    def test_resync_clears_a_full_line_and_an_open_escape(self):
        board, drv = make({'/a': 'one\n'})
        board.write(b'x' * 255 + b'\x1b[')
        drv.resync()
        self.assertEqual('one\n', drv.read_text('/a'))
        self.assertEqual(['read /a'], board.executed)

    def test_read_with_nothing_before_the_prompt_fails(self):
        board, drv = make({'/a': 'one\n'})
        board.streams['read'] = b''
        with self.assertRaisesRegex(driver.RecordError, 'empty reply'):
            drv.read_text('/a')

    def test_resync_without_a_prompt_fails(self):
        board, drv = make()
        board.silent = True
        with self.assertRaisesRegex(driver.LinkLost, 'resync'):
            drv.resync()


class RecordTests(unittest.TestCase):
    def read(self, text, schema=TIMING):
        board, drv = make({'/surface/timing': text})
        return drv.read_record('/surface/timing', schema)

    def test_fields_types_and_units(self):
        rec = self.read(RECORD)
        self.assertEqual({'frame': 20000, 'max_frame': 21000, 'frame_app': 3,
                          'frame_count': 118, 'pending': 0}, rec)

    def test_truncated_line_fails(self):
        with self.assertRaisesRegex(driver.RecordError, "'frame_co' has no value"):
            self.read('frame_us=20000 max_frame_us=21000 frame_app=3 frame_co\n')

    def test_duplicate_field_fails(self):
        with self.assertRaisesRegex(driver.RecordError, 'duplicate.*frame_app'):
            self.read(RECORD.replace('pending=0', 'pending=0 frame_app=4'))

    def test_missing_field_fails(self):
        with self.assertRaisesRegex(driver.RecordError, 'missing.*pending'):
            self.read(RECORD.replace(' pending=0', ''))

    def test_out_of_range_value_fails(self):
        with self.assertRaisesRegex(driver.RecordError, 'pending.*range'):
            self.read(RECORD.replace('pending=0', 'pending=2'))
        with self.assertRaisesRegex(driver.RecordError, 'frame_count'):
            self.read(RECORD.replace('frame_count=118', 'frame_count=-1'))

    def test_wrong_unit_fails(self):
        with self.assertRaisesRegex(driver.RecordError, 'unit ms.*us'):
            self.read(RECORD.replace('frame_us=', 'frame_ms='))

    def test_unknown_trailing_field_fails_unless_optional(self):
        with self.assertRaisesRegex(driver.RecordError, 'unknown.*heap_live'):
            self.read(RECORD.replace('\n', ' heap_live=5\n'))
        schema = driver.Schema('surface.timing', 1, TIMING.fields,
                               optional=(driver.Field('heap_live'),))
        self.assertEqual(5, self.read(RECORD.replace('\n', ' heap_live=5\n'), schema)['heap_live'])
        self.assertNotIn('heap_live', self.read(RECORD, schema))

    def test_stamped_schema_needs_its_version_first(self):
        schema = driver.Schema('surface.build', 1, (
            driver.Field('board', kind='text'),
            driver.Field('profile', kind='enum', choices=('flash', 'ram')),
            driver.Field('input_id', kind='hex', length=16)), stamped=True)
        good = 'schema=1 board=p4x_function_ev profile=flash input_id=0123456789abcdef\n'
        self.assertEqual('flash', self.read(good, schema)['profile'])
        for bad in (good.replace('schema=1 ', ''), good.replace('schema=1', 'schema=2'),
                    good.replace('flash', 'rom'), good.replace('0123456789abcdef', '0123'),
                    good.replace('0123456789abcdef', '0123456789abcdeg')):
            with self.assertRaises(driver.RecordError, msg=bad):
                self.read(bad, schema)

    def test_error_reply_names_the_status(self):
        board, drv = make()
        with self.assertRaisesRegex(driver.ShellError, 'ENOENT') as caught:
            drv.read_record('/surface/nope', TIMING)
        self.assertEqual('ENOENT', caught.exception.status)

    def test_two_lines_fail(self):
        with self.assertRaisesRegex(driver.RecordError, 'one line'):
            self.read(RECORD + RECORD)


WINDOWS = '4\t0\t0\t564,20,212,136\t0\t1\tClock\n7\t1\t0\t520,172,256,196\t0\t1\tWeather Radar\n'


class ListTests(unittest.TestCase):
    def test_one_read_gives_rows_of_columns(self):
        board, drv = make({'/surface/windows/list': WINDOWS})
        rows = drv.read_list('/surface/windows/list', 7)
        self.assertEqual([['4', '0', '0', '564,20,212,136', '0', '1', 'Clock'],
                          ['7', '1', '0', '520,172,256,196', '0', '1', 'Weather Radar']], rows)
        self.assertEqual(['read /surface/windows/list'], board.executed)

    def test_truncated_row_fails(self):
        board, drv = make({'/surface/windows/list': WINDOWS + '9\t0\t0\n'})
        with self.assertRaisesRegex(driver.RecordError, 'truncated row'):
            drv.read_list('/surface/windows/list', 7)

    def test_duplicate_id_fails(self):
        board, drv = make({'/surface/windows/list': WINDOWS + '4\t0\t0\t1,1,1,1\t0\t0\tAgain\n'})
        with self.assertRaisesRegex(driver.RecordError, 'duplicate.*4'):
            drv.read_list('/surface/windows/list', 7)

    def test_empty_reply_fails_and_an_empty_list_is_no_rows(self):
        board, drv = make({'/surface/windows/list': ''})
        self.assertEqual([], drv.read_list('/surface/windows/list', 7))
        board.streams['read'] = b''
        with self.assertRaisesRegex(driver.RecordError, 'empty reply'):
            drv.read_list('/surface/windows/list', 7)

    def test_error_reply_fails(self):
        board, drv = make()
        with self.assertRaises(driver.ShellError):
            drv.read_list('/surface/launch', 3)

    def big(self, count):
        return ''.join(f'app{i:04d}\tTools\tApplication number {i:04d} with a long name\n'
                       for i in range(count))

    def test_list_that_fills_one_read_fails(self):
        board, drv = make({'/surface/launch': self.big(148)})
        self.assertEqual(148, len(drv.read_list('/surface/launch', 3)))
        board.nodes['/surface/launch'] = self.big(149)
        with self.assertRaisesRegex(driver.RecordError, '8191'):
            drv.read_list('/surface/launch', 3)


class WriteTests(unittest.TestCase):
    def test_refused_write_raises_with_its_status(self):
        board, drv = make({'/surface/theme': 'light\n'})
        board.on_write['/surface/theme'] = lambda value: 'EINVAL'
        with self.assertRaisesRegex(driver.ShellError, 'EINVAL'):
            drv.write('/surface/theme', 'plaid')

    def test_value_with_spaces_arrives_as_one_argument(self):
        board, drv = make({'/surface/sync/weather/location': 'A,1,2\n'})
        drv.write('/surface/sync/weather/location', 'New Town, 1.5, -2')
        self.assertEqual('New Town, 1.5, -2\n', board.nodes['/surface/sync/weather/location'])
        self.assertEqual(['write /surface/sync/weather/location "New Town, 1.5, -2"'],
                         board.executed)

    def test_value_with_a_double_quote_or_no_bytes_is_quoted(self):
        board, drv = make({'/n': 'x\n'})
        drv.write('/n', 'say "hi"')
        self.assertEqual('say "hi"\n', board.nodes['/n'])
        drv.write('/n', '')
        self.assertEqual('\n', board.nodes['/n'])
        drv.write('/n', 'plain,1.5')
        self.assertEqual(['write /n \'say "hi"\'', 'write /n ""', 'write /n plain,1.5'],
                         board.executed)

    def test_value_or_path_the_shell_cannot_take_is_refused(self):
        board, drv = make({'/n': 'x\n'})
        for path, value in (('/n', 'it\'s "so"'), ('/a b', 'x'), ('/n', 'tab\there')):
            with self.assertRaises(driver.DriverError):
                drv.write(path, value)
        self.assertEqual([], board.executed)

    def test_driver_without_a_save_time_adds_no_wait(self):
        _board, drv = make()
        self.assertEqual([0.0, 0.0], [drv.saving(), drv.saving()])

    def test_saves_are_counted_one_after_the_other_from_now(self):
        board, _drv = make()
        clock = board.clock
        drv = driver.Driver(board, clock=clock, sleep=clock.sleep, save=4.0)
        self.assertEqual([4.0, 8.0], [drv.saving(), drv.saving()])
        clock.sleep(5.0)
        self.assertEqual(7.0, drv.saving())
        clock.sleep(20.0)
        self.assertEqual(4.0, drv.saving())

    def test_wait_returns_the_value_that_satisfied_the_predicate(self):
        state = {'polls': 0}
        board, drv = make()

        def theme():
            state['polls'] += 1
            return 'dark\n' if state['polls'] >= 4 else 'light\n'
        board.nodes['/surface/theme'] = theme
        board.on_write['/surface/theme'] = lambda value: None
        self.assertEqual('dark\n', drv.write_and_wait('/surface/theme', 'dark',
                                                       lambda v: v == 'dark\n', 5.0))

    def test_accepted_write_without_change_names_it(self):
        board, drv = make({'/surface/theme': 'light\n'})
        board.on_write['/surface/theme'] = lambda value: None
        with self.assertRaisesRegex(driver.WaitError, 'nothing changed') as caught:
            drv.write_and_wait('/surface/theme', 'dark', lambda v: v == 'dark\n', 1.0)
        self.assertEqual('light\n', caught.exception.last)

    def test_deadline_keeps_the_last_value(self):
        values = iter(['light\n'] + ['dusk\n'] * 100)
        board, drv = make({'/surface/theme': lambda: next(values)})
        board.on_write['/surface/theme'] = lambda value: None
        with self.assertRaisesRegex(driver.WaitError, 'deadline') as caught:
            drv.write_and_wait('/surface/theme', 'dark', lambda v: v == 'dark\n', 1.0)
        self.assertEqual('dusk\n', caught.exception.last)


def capture(rows, width=4, end=True, prompt_after=None):
    out = b'CAPTURE BEGIN %d %d front=1\r\n' % (width, len(rows))
    for index, row in enumerate(rows):
        if prompt_after == index:
            out += PROMPT
        out += row.encode() + b'\r\n'
    if end:
        out += b'CAPTURE END\r\n'
    return out


def row_check(width):
    expected = {'next': 0}

    def check(line, index):
        number, _, runs = line.partition(' ')
        if number != f'F{expected["next"]}':
            raise ValueError(f'row {expected["next"]} missing before {number}')
        if sum(int(run.split('x')[0]) for run in runs.split()) != width:
            raise ValueError(f'{number}: width is not {width}')
        expected['next'] += 1
    return check


ROWS = ['F0 4x0000', 'F1 2x0000 2xffff', 'F2 4xffff']


class StreamTests(unittest.TestCase):
    def stream(self, data, **kw):
        board, drv = make()
        board.streams['capture'] = data
        return drv.read_stream('capture', 'CAPTURE BEGIN ', 'CAPTURE END', 1 << 16,
                               row=row_check(4), **kw)

    def test_rows_between_the_begin_and_end_lines(self):
        begin, rows = self.stream(capture(ROWS))
        self.assertEqual('CAPTURE BEGIN 4 3 front=1', begin)
        self.assertEqual(ROWS, rows)

    def test_answer_to_a_ctrl_c_before_the_stream_is_skipped(self):
        board, drv = make()
        board.streams['capture'] = capture(ROWS)
        board.injected.append(3)
        begin, rows = drv.read_stream('capture', 'CAPTURE BEGIN ', 'CAPTURE END', 1 << 16)
        self.assertEqual(ROWS, rows)

    def test_missing_end_line_fails(self):
        board, drv = make()
        board.streams['capture'] = capture(ROWS, end=False)
        board.silent = True
        with self.assertRaisesRegex(driver.StreamError, 'end line'):
            drv.read_stream('capture', 'CAPTURE BEGIN ', 'CAPTURE END', 1 << 16)

    def test_dropped_row_fails(self):
        with self.assertRaisesRegex(driver.StreamError, 'row 1 missing'):
            self.stream(capture([ROWS[0], ROWS[2]]))

    def test_wrong_width_fails(self):
        with self.assertRaisesRegex(driver.StreamError, 'width'):
            self.stream(capture([ROWS[0], 'F1 3x0000']))

    def test_prompt_inside_the_stream_fails(self):
        with self.assertRaisesRegex(driver.StreamError, 'prompt'):
            self.stream(capture(ROWS, prompt_after=1))

    def test_stream_over_its_byte_bound_fails(self):
        board, drv = make()
        board.streams['capture'] = capture(ROWS)
        with self.assertRaisesRegex(driver.StreamError, 'bytes'):
            drv.read_stream('capture', 'CAPTURE BEGIN ', 'CAPTURE END', 20)


class ResetTests(unittest.TestCase):
    def test_reset_between_two_reads(self):
        self.assertTrue(driver.reset_seen(100, 5, 10.0))

    def test_reset_straight_after_the_first_read(self):
        self.assertTrue(driver.reset_seen(3, 0, 0.2))
        self.assertTrue(driver.reset_seen(3, 1, 1.5))

    def test_first_read_below_three_seconds_is_refused(self):
        with self.assertRaises(ValueError):
            driver.reset_seen(2, 3, 1.0)

    def test_whole_second_rounding_is_not_a_reset(self):
        self.assertFalse(driver.reset_seen(100, 109, 10.4))
        self.assertFalse(driver.reset_seen(100, 108, 10.0))
        self.assertTrue(driver.reset_seen(100, 107, 10.0))

    def test_frame_counter_that_went_backwards_is_a_reset(self):
        self.assertTrue(driver.reset_seen(100, 110, 10.0, prev_count=500, now_count=20))
        self.assertFalse(driver.reset_seen(100, 110, 10.0, prev_count=500, now_count=500))

    def test_wait_for_uptime_reaches_the_floor(self):
        ticks = iter(['1\n', '2\n', '3\n'])
        board, drv = make({'/sys/uptime': lambda: next(ticks)})
        self.assertEqual(3, drv.wait_uptime(deadline=10.0))
        board, drv = make({'/sys/uptime': '1\n'})
        with self.assertRaises(driver.WaitError):
            drv.wait_uptime(deadline=2.0)


class Port:
    """A serial port over a scripted board: ``in_waiting`` and ``read(n)``."""

    def __init__(self, board):
        self.board = board

    @property
    def in_waiting(self):
        return len(self.board.out)

    def read(self, n):
        data = bytes(self.board.out[:n])
        del self.board.out[:n]
        return data


class Session:
    """The parts of a TikuBench ShellSession the link uses."""

    def __init__(self, board):
        self.board = board
        self.ser = Port(board)

    def send_raw(self, data):
        self.board.write(data)


class SessionLinkTests(unittest.TestCase):
    def test_commands_run_through_a_session(self):
        clock = Clock()
        board = Board(clock, {'/a': 'one\n'})
        link = driver.SessionLink(Session(board), clock=clock, sleep=clock.sleep)
        drv = driver.Driver(link, clock=clock, sleep=clock.sleep)
        self.assertEqual('one\n', drv.read_text('/a'))

    def test_reads_the_port_the_session_holds_after_a_reopen(self):
        clock = Clock()
        board = Board(clock)
        session = Session(board)
        link = driver.SessionLink(session, clock=clock, sleep=clock.sleep)
        board.out += b'before'
        self.assertEqual(b'before', link.read(1.0))
        reopened = Board(clock)
        reopened.out += b'after'
        session.ser = Port(reopened)
        self.assertEqual(b'after', link.read(1.0))

    def test_read_returns_nothing_at_its_timeout(self):
        clock = Clock()
        link = driver.SessionLink(Session(Board(clock)), clock=clock, sleep=clock.sleep)
        self.assertEqual(b'', link.read(0.5))
        self.assertGreaterEqual(clock.now, 0.5)


STATUS = (b'desktop: turns=3090 frames=14 waits=2 events=0/0 present=14/14 phase=0 max_us=4340'
          b' heap=6774784/60000000 refused=0/0 stack=9000/65536 writes=9/88/10:views'
          b' up_ms=412000 camera=0/0/0\n')


class Pieces:
    """A link that hands out the given pieces, one per read, and then nothing;
    a read with nothing left waits out its timeout on ``clock``."""

    def __init__(self, clock, *pieces):
        self.clock, self.pieces, self.written = clock, list(pieces), []

    def write(self, data):
        self.written.append(bytes(data))

    def read(self, timeout):
        if self.pieces:
            return self.pieces.pop(0)
        self.clock.sleep(timeout)
        return b''


def drained(link, reads=8, timeout=0.05):
    return b''.join(link.read(timeout) for _ in range(reads))


class QuietLinkTests(unittest.TestCase):
    def test_commands_run_while_the_desktop_prints_its_status(self):
        """A status line before the echo, inside it and inside the reply
        leaves each command its reply."""
        clock = Clock()
        board = Board(clock, {'/a': 'one two three\n', '/b': 'four\n'})
        link = driver.QuietLink(board, clock=clock)
        drv = driver.Driver(link, clock=clock, sleep=clock.sleep)
        board.out += STATUS
        self.assertEqual('one two three\n', drv.read_text('/a'))
        inside = board.write

        def write(data):
            inside(data[:6])
            board.out += STATUS
            inside(data[6:])
        board.write = write
        self.assertEqual('four\n', drv.read_text('/b'))
        board.write = inside
        board.nodes['/a'] = 'one ' + STATUS.decode() + 'two\n'
        self.assertEqual('one two\n', drv.read_text('/a'))
        self.assertEqual(3, link.dropped)

    def test_bare_link_refuses_a_command_after_a_status_line(self):
        clock = Clock()
        board = Board(clock, {'/a': 'one\n'})
        drv = driver.Driver(board, clock=clock, sleep=clock.sleep)
        board.out += STATUS
        with self.assertRaisesRegex(driver.DriverError, 'does not begin with the echo'):
            drv.read_text('/a')

    def test_line_split_at_any_byte_is_removed(self):
        text = b'before d' + STATUS + b'after\n'
        for at in range(1, len(text)):
            clock = Clock()
            link = driver.QuietLink(Pieces(clock, text[:at], text[at:]), clock=clock)
            self.assertEqual((b'before dafter\n', 1), (drained(link), link.dropped), at)

    def test_line_ends_at_its_last_field(self):
        """Bytes of the writes= field that are a line end, an escape or not
        text do not end the line; a line end before the last field leaves
        the start kept back."""
        for name in (b'a\nb', b'\x1b[2J', b'\xe0E\x17h', b'\n'):
            clock = Clock()
            line = STATUS.replace(b':views', b':' + name)
            link = driver.QuietLink(Pieces(clock, b'x' + line + b'y'), clock=clock)
            self.assertEqual((b'xy', 1), (drained(link), link.dropped), name)
        clock = Clock()
        link = driver.QuietLink(Pieces(clock, b'x' + STATUS[:40] + b'\ny'), clock=clock)
        self.assertEqual((b'x', 0), (link.read(0.05), link.dropped))

    def test_two_lines_and_the_start_of_a_third(self):
        clock = Clock()
        link = driver.QuietLink(Pieces(clock, b'a' + STATUS + STATUS[:20], STATUS[20:] + b'b' + STATUS[:9]),
                                clock=clock)
        self.assertEqual(b'a', link.read(0.05))
        self.assertEqual(b'b', link.read(0.05))
        self.assertEqual(2, link.dropped)
        self.assertEqual(b'', link.read(0.05))

    def test_bytes_that_begin_no_status_line_pass_with_the_next_read(self):
        clock = Clock()
        link = driver.QuietLink(Pieces(clock, b'method', b' desk', b'top: turned\n'), clock=clock)
        self.assertEqual(b'metho', link.read(0.05))
        self.assertEqual(b'd ', link.read(0.05))
        self.assertEqual(b'desktop: turned\n', link.read(0.05))
        self.assertEqual(0, link.dropped)

    def test_start_without_an_end_passes_after_the_hold(self):
        clock = Clock()
        link = driver.QuietLink(Pieces(clock, b'x' + STATUS[:30]), clock=clock)
        self.assertEqual(b'x', link.read(0.25))
        waited = 0.0
        while waited + 0.25 < driver.STATUS_HOLD:
            self.assertEqual(b'', link.read(0.25))
            waited += 0.25
        self.assertEqual(STATUS[:30], link.read(0.25))

    def test_hold_is_timed_from_the_bytes_kept_back(self):
        """A second start, kept back after the first was removed, has the
        whole hold of its own."""
        clock = Clock()
        link = driver.QuietLink(Pieces(clock, STATUS[:30]), clock=clock)
        link.read(0.25)
        clock.sleep(driver.STATUS_HOLD - 0.5)
        link.link.pieces.append(STATUS[30:] + STATUS[:30])
        self.assertEqual(b'', link.read(0.25))
        clock.sleep(driver.STATUS_HOLD - 0.5)
        link.link.pieces.append(STATUS[30:])
        self.assertEqual(b'', link.read(0.25))
        self.assertEqual(2, link.dropped)

    def test_hold_begins_when_the_start_arrives(self):
        """The hold is not timed from the link's first read, nor from bytes
        kept back before and since passed on."""
        clock = Clock()
        link = driver.QuietLink(Pieces(clock), clock=clock)
        clock.sleep(5 * driver.STATUS_HOLD)
        link.link.pieces.append(STATUS[:30])
        self.assertEqual(b'', link.read(0.05))
        link.link.pieces.append(STATUS[30:] + b'd')
        self.assertEqual(b'', link.read(0.05))
        clock.sleep(driver.STATUS_HOLD - 0.2)
        link.link.pieces.append(b'x' + STATUS[:20])
        self.assertEqual(b'dx', link.read(0.05))
        self.assertEqual(b'', link.read(0.25))
        link.link.pieces.append(STATUS[20:])
        self.assertEqual(b'', link.read(0.05))
        self.assertEqual(2, link.dropped)

    def test_start_after_a_long_reply_is_kept_back(self):
        clock = Clock()
        reply = b'y' * (driver.STATUS_MAX + 40)
        link = driver.QuietLink(Pieces(clock, reply + STATUS[:30], STATUS[30:]), clock=clock)
        self.assertEqual(reply, link.read(0.05))
        self.assertEqual(b'', link.read(0.05))
        self.assertEqual(1, link.dropped)

    def test_longest_line_is_the_desktop_buffer(self):
        """STATUS_MAX is the size of the buffer the desktop formats its
        status line in."""
        text = (ROOT / 'desktop/runtime.c').read_text()
        found = re.search(r'>= STATUS_US\) \{\n\s+char line\[(\d+)\];', text)
        self.assertEqual(driver.STATUS_MAX, int(found.group(1)))
        self.assertIn('"desktop: turns=%lu ', text)
        self.assertIn('" camera=%lu/%lu/%lu\\n",', text)

    def test_start_longer_than_a_status_line_passes(self):
        clock = Clock()
        long = STATUS[:-1] + b'x' * (driver.STATUS_MAX + 1 - len(STATUS[:-1]))
        link = driver.QuietLink(Pieces(clock, long[:-1], long[-1:]), clock=clock)
        self.assertEqual(b'', link.read(0.05))
        self.assertEqual(long, link.read(0.05))
        self.assertEqual(0, link.dropped)

    def test_writes_reach_the_link(self):
        clock = Clock()
        inner = Pieces(clock)
        driver.QuietLink(inner, clock=clock).write(b'cat /a\n')
        self.assertEqual([b'cat /a\n'], inner.written)


class Installer:
    """A scripted package channel."""

    def __init__(self, board, status=0):
        self.board = board
        self.status = status
        self.calls = []

    def install(self, data):
        self.calls.append(('install', len(data)))
        if self.status:
            raise driver.PackageStatus('C', self.status)
        digest = hashlib.sha256(data).hexdigest()[:16]
        self.board.nodes['/surface/packages'] = f'news\t9000\t{"1" * 16}\t{"a" * 16}\n' \
                                                f'tsb-fixtures\t{len(data)}\t{digest}\t{"a" * 16}\n'
        return 'tsb-fixtures'

    def remove(self, package):
        self.calls.append(('remove', package))
        self.board.nodes['/surface/packages'] = f'news\t9000\t{"1" * 16}\t{"a" * 16}\n'


def desktop(windows=WINDOWS):
    board, drv = make({'/surface/theme': 'light\n', '/surface/reduce_motion': '0\n',
                       '/surface/windows/list': windows,
                       '/surface/packages': f'news\t9000\t{"1" * 16}\t{"a" * 16}\n',
                       '/surface/touch_magnifier': '1\n', '/surface/control': None,
                       '/surface/fixture': ('schema=1 state=armed package=tsb-fixtures served=2 '
                                            'refused=0 released=0\n')})
    log = []
    board.on_write['/surface/control'] = lambda value: log.append(value)
    frames = {'4': '564,20,212,136', '7': '520,172,256,196'}

    def windows_list():
        return ''.join(f'{i}\t{int(i == board.focus)}\t0\t{frame}\t0\t0\t{"T" + i}\n'
                       for i, frame in frames.items())
    board.focus = '7'
    board.nodes['/surface/windows/list'] = windows_list
    for i in ('4', '7', '9'):
        board.on_write[f'/surface/windows/{i}/frame'] = (
            lambda value, i=i: frames.__setitem__(i, value))
        board.on_write[f'/surface/windows/{i}/focused'] = (
            lambda value, i=i: setattr(board, 'focus', i))
        board.on_write[f'/surface/windows/{i}/close'] = (
            lambda value, i=i: frames.pop(i, None) and None)
    return board, drv, log, frames


class Stacked:
    """A desktop that stacks its windows as the P4X does.

    ``order`` names the windows lowest first; those in ``widgets`` are
    widgets.  The list reads the widgets and then the programs, each in
    that order.  A focus write puts a window above the others of its kind
    and focuses it, ``lag`` seconds later when that is set; a widget loses
    the focus 3 s after it got it.  With ``deaf`` set a focus write changes
    nothing.  ``focused`` lists the windows of the focus writes.
    """

    def __init__(self, order=('3', '2', '1'), widgets=('3', '2'), focus=None):
        self.board, self.drv = make({'/surface/packages': '\n', '/surface/touch_magnifier': '1\n',
                                     '/surface/control': None})
        self.order, self.widgets, self.focus = list(order), set(widgets), focus
        self.until = 3.0
        self.frames = {wid: f'{10 * int(wid)},20,100,100' for wid in '123456789'}
        self.focused, self.due = [], []
        self.deaf, self.lag = False, 0.0
        self.board.nodes['/surface/windows/list'] = self.rows
        for wid in self.frames:
            self.board.on_write[f'/surface/windows/{wid}/focused'] = (
                lambda value, wid=wid: self.raise_(wid))
            self.board.on_write[f'/surface/windows/{wid}/frame'] = (
                lambda value, wid=wid: self.frames.__setitem__(wid, value))
            self.board.on_write[f'/surface/windows/{wid}/close'] = (
                lambda value, wid=wid: self.order.remove(wid))

    def raise_(self, wid):
        self.focused.append(wid)
        if not self.deaf:
            self.due.append((self.drv.clock() + self.lag, wid))
        self.step()

    def step(self):
        clock = self.drv.clock()
        while self.due and self.due[0][0] <= clock:
            _when, wid = self.due.pop(0)
            self.order.remove(wid)
            self.order.append(wid)
            self.focus, self.until = wid, clock + 3.0
        if self.focus in self.widgets and clock >= self.until:
            self.focus = None

    def listed(self):
        return ([wid for wid in self.order if wid in self.widgets]
                + [wid for wid in self.order if wid not in self.widgets])

    def rows(self):
        self.step()
        return ''.join(f'{wid}\t{int(wid == self.focus)}\t0\t{self.frames[wid]}\t0\t'
                       f'{int(wid in self.widgets)}\tT{wid}\n' for wid in self.listed())


BUNDLE = b'TSAPP001' + b'fixture bytes' * 10


SNAP, DESK = '/surface/widgets/auto_snap', '/surface/widgets/on_desk'


class GuardTests(unittest.TestCase):
    def test_restores_settings_windows_and_focus_after_a_pass(self):
        board, drv, log, frames = desktop()
        with driver.DesktopGuard(drv, settings=('/surface/theme', '/surface/reduce_motion')) as guard:
            drv.write('/surface/theme', 'dark')
            drv.write('/surface/reduce_motion', '1')
            frames['9'] = '10,10,100,100'
            board.focus = '9'
            drv.write('/surface/windows/4/frame', '0,0,50,50')
        self.assertTrue(guard.cleanup_ok, guard.problems)
        self.assertEqual('light\n', board.nodes['/surface/theme'])
        self.assertEqual('0\n', board.nodes['/surface/reduce_motion'])
        self.assertEqual({'4': '564,20,212,136', '7': '520,172,256,196'}, frames)
        self.assertEqual('7', board.focus)

    def test_window_rows_without_the_flags_stop_the_guard_on_entry(self):
        board, drv, log, frames = desktop()
        board.nodes['/surface/windows/list'] = '4\t0\t0\t564,20,212,136\tClock\n'
        ran = []
        with self.assertRaisesRegex(driver.RecordError, 'truncated row'):
            with driver.DesktopGuard(drv):
                ran.append(True)
        self.assertEqual([], ran)

    def test_closing_a_terminal_lets_its_ctrl_c_pass_before_reading_back(self):
        board, drv, log, frames = desktop()
        board.on_write['/surface/windows/9/close'] = lambda value: (
            frames.pop('9'), board.injected.append(3)) and None
        with driver.DesktopGuard(drv) as guard:
            frames['9'] = '0,0,640,400'
        self.assertTrue(guard.cleanup_ok, guard.problems)
        self.assertNotIn('9', frames)

    def test_waits_for_a_closed_window_to_leave_the_list(self):
        board, drv, log, frames = desktop()
        reads = {'left': 3}
        listed = board.nodes['/surface/windows/list']

        def windows_list():
            if '9' in frames and board.closing:
                reads['left'] -= 1
                if not reads['left']:
                    frames.pop('9')
            return listed()
        board.closing = False
        board.nodes['/surface/windows/list'] = windows_list
        board.on_write['/surface/windows/9/close'] = lambda value: setattr(board, 'closing', True)
        with driver.DesktopGuard(drv) as guard:
            frames['9'] = '0,0,640,400'
        self.assertTrue(guard.cleanup_ok, guard.problems)
        self.assertNotIn('9', frames)

    def test_window_that_stays_open_fails_the_cleanup(self):
        board, drv, log, frames = desktop()
        board.on_write['/surface/windows/9/close'] = lambda value: None
        with self.assertRaisesRegex(driver.CleanupError, '^cleanup: restore windows: CleanupError: '
                                    'windows 9 still open after a close request and a tap on the '
                                    'close box; windows read'):
            with driver.DesktopGuard(drv, close_deadline=1.0) as guard:
                frames['9'] = '30,40,640,400'
        self.assertFalse(guard.cleanup_ok)
        self.assertEqual([], guard.notes)
        self.assertEqual(['tap=40,52'], log)
        self.assertEqual('1\n', board.nodes['/surface/touch_magnifier'])

    def deaf(self, lens='1'):
        """A desktop whose windows 8 and 9 ignore a close request and close
        on a tap in their close box while the touch lens is off."""
        board, drv, log, frames = desktop()
        board.nodes['/surface/touch_magnifier'] = lens + '\n'
        for wid in ('8', '9'):
            board.on_write[f'/surface/windows/{wid}/close'] = lambda value: None
            board.on_write[f'/surface/windows/{wid}/focused'] = (
                lambda value, wid=wid: setattr(board, 'focus', wid))

        def tap(value):
            log.append(value)
            x, y = (int(v) for v in value.partition('=')[2].split(','))
            fx, fy = (int(v) for v in frames.get(board.focus, '0,0').split(',')[:2])
            lens_off = board.nodes['/surface/touch_magnifier'] == '0\n'
            if board.focus in ('8', '9') and lens_off and fx <= x < fx + 24 and fy <= y < fy + 24:
                del frames[board.focus]
                board.focus = '7'
        board.on_write['/surface/control'] = tap
        return board, drv, log, frames

    def test_window_that_ignores_the_close_request_is_closed_by_its_close_box(self):
        board, drv, log, frames = self.deaf()
        with driver.DesktopGuard(drv, close_deadline=1.0) as guard:
            frames['8'] = '300,200,640,400'
            frames['9'] = '30,40,640,400'
        self.assertTrue(guard.cleanup_ok)
        self.assertEqual(['windows 8, 9 stayed open 1 s after the close request and were closed '
                          'by the close box'], guard.notes)
        self.assertEqual(['tap=310,212', 'tap=40,52'], log)
        self.assertEqual('1\n', board.nodes['/surface/touch_magnifier'])
        wrote = [line for line in board.executed if line.startswith('write ')]
        self.assertEqual(['write /surface/windows/8/close 1', 'write /surface/windows/9/close 1',
                          'write /surface/touch_magnifier 0', 'write /surface/windows/8/focused 1',
                          'write /surface/control tap=310,212', 'write /surface/windows/9/focused 1',
                          'write /surface/control tap=40,52', 'write /surface/touch_magnifier 1'],
                         wrote)

    def test_window_that_closes_at_the_request_needs_no_close_box(self):
        board, drv, log, frames = self.deaf()
        board.on_write['/surface/windows/9/close'] = lambda value: frames.pop('9', None) and None
        with driver.DesktopGuard(drv, close_deadline=1.0) as guard:
            frames['8'] = '300,200,640,400'
            frames['9'] = '30,40,640,400'
        self.assertEqual(['windows 8 stayed open 1 s after the close request and were closed by '
                          'the close box'], guard.notes)
        self.assertEqual(['tap=310,212'], log)

    def test_lens_that_is_off_is_left_off(self):
        board, drv, log, frames = self.deaf(lens='0')
        with driver.DesktopGuard(drv, close_deadline=1.0) as guard:
            frames['9'] = '30,40,640,400'
        self.assertTrue(guard.cleanup_ok)
        self.assertEqual([], [line for line in board.executed if 'touch_magnifier ' in line
                              and line.startswith('write ')])

    def test_lens_is_set_back_when_a_close_box_tap_is_refused(self):
        board, drv, log, frames = self.deaf()
        board.on_write['/surface/control'] = lambda value: 'EINVAL'
        with self.assertRaisesRegex(driver.CleanupError, 'restore windows: ShellError'):
            with driver.DesktopGuard(drv, close_deadline=1.0):
                frames['9'] = '30,40,640,400'
        self.assertEqual('1\n', board.nodes['/surface/touch_magnifier'])

    def test_close_box_is_tapped_once_the_window_is_focused(self):
        board, drv, log, frames = self.deaf()
        clock = drv.clock
        late = {}
        board.on_write['/surface/windows/9/focused'] = (
            lambda value: late.__setitem__('at', clock() + 0.5))
        listed = board.nodes['/surface/windows/list']

        def windows_list():
            if late and clock() >= late['at']:
                board.focus = '9'
                late.clear()
            return listed()
        board.nodes['/surface/windows/list'] = windows_list
        with driver.DesktopGuard(drv, close_deadline=1.0) as guard:
            frames['9'] = '30,40,640,400'
        self.assertTrue(guard.cleanup_ok)
        self.assertEqual(['tap=40,52'], log)

    def test_next_close_box_is_tapped_after_the_window_before_has_left(self):
        board, drv, log, frames = self.deaf()
        clock = drv.clock
        closing = {}

        def tap(value):
            log.append(value)
            if closing or board.focus not in ('8', '9'):
                return
            closing.update(wid=board.focus, at=clock() + 0.3)
        board.on_write['/surface/control'] = tap
        listed = board.nodes['/surface/windows/list']

        def windows_list():
            if closing and clock() >= closing['at']:
                del frames[closing['wid']]
                closing.clear()
            return listed()
        board.nodes['/surface/windows/list'] = windows_list
        with driver.DesktopGuard(drv, close_deadline=1.0) as guard:
            frames['8'] = '300,200,640,400'
            frames['9'] = '30,40,640,400'
        self.assertTrue(guard.cleanup_ok)
        self.assertEqual(['tap=310,212', 'tap=40,52'], log)

    def test_finger_left_placed_is_lifted_on_exit(self):
        board, drv, log, frames = desktop()
        with self.assertRaisesRegex(AssertionError, 'stop'):
            with driver.DesktopGuard(drv) as guard:
                guard.finger(100, 200)
                guard.finger(100, 140)
                raise AssertionError('stop')
        self.assertEqual(['finger=100,200', 'finger=100,140', 'lift'], log)
        self.assertTrue(guard.cleanup_ok)

    def test_finger_lifted_by_the_test_is_not_lifted_again(self):
        board, drv, log, frames = desktop()
        with driver.DesktopGuard(drv) as guard:
            guard.finger(100, 200)
            guard.lift()
        self.assertEqual(['finger=100,200', 'lift'], log)

    def test_finger_whose_placing_is_refused_is_still_lifted(self):
        board, drv, log, frames = desktop()
        board.on_write['/surface/control'] = lambda value: log.append(value) or (
            'EINVAL' if value.startswith('finger') else None)
        with self.assertRaises(driver.ShellError):
            with driver.DesktopGuard(drv) as guard:
                guard.finger(100, 200)
        self.assertEqual(['finger=100,200', 'lift'], log)

    def test_exception_mid_test_still_cleans_up_and_propagates(self):
        board, drv, log, frames = desktop()
        with self.assertRaisesRegex(AssertionError, 'radar never ready'):
            with driver.DesktopGuard(drv, settings=('/surface/theme',)) as guard:
                drv.write('/surface/theme', 'dark')
                raise AssertionError('radar never ready')
        self.assertTrue(guard.cleanup_ok)
        self.assertEqual('light\n', board.nodes['/surface/theme'])

    def test_held_pointer_is_released(self):
        board, drv, log, frames = desktop()
        with driver.DesktopGuard(drv) as guard:
            guard.pointer('down', 300, 200)
            guard.pointer('move', 340, 210)
        self.assertEqual(['down=300,200', 'move=340,210', 'up=340,210'], log)
        self.assertTrue(guard.cleanup_ok)

    def test_lost_connection_marks_cleanup_failed_beside_the_first_failure(self):
        board, drv, log, frames = desktop()
        with self.assertRaises(driver.LinkLost) as caught:
            with driver.DesktopGuard(drv, settings=('/surface/theme',)) as guard:
                drv.write('/surface/theme', 'dark')
                board.dead = True
                drv.read_text('/surface/theme')
        self.assertFalse(guard.cleanup_ok)
        self.assertTrue(guard.problems)
        self.assertTrue(any('cleanup' in note for note in caught.exception.__notes__))

    def test_restore_that_does_not_take_fails_the_attempt(self):
        board, drv, log, frames = desktop()
        board.on_write['/surface/theme'] = lambda value: (
            board.nodes.__setitem__('/surface/theme', 'dark\n') if value == 'dark' else None)
        with self.assertRaisesRegex(driver.CleanupError, '/surface/theme'):
            with driver.DesktopGuard(drv, settings=('/surface/theme',)) as guard:
                drv.write('/surface/theme', 'dark')
        self.assertFalse(guard.cleanup_ok)
        self.assertIn("'light'", guard.problems[0])

    def test_deferred_actions_run_last_first_before_fixtures_are_disarmed(self):
        board, drv, log, frames = desktop()
        with self.assertRaises(driver.CleanupError):
            with driver.DesktopGuard(drv) as guard:
                guard.pointer('down', 5, 6)
                guard.arm('tsb-fixtures')
                guard.defer('first', lambda: log.append('first'))
                guard.defer('second', lambda: log.append('second'))
                guard.defer('third', lambda: 1 / 0)
        self.assertEqual(['down=5,6', 'fixture=arm:tsb-fixtures', 'up=5,6', 'second', 'first',
                          'fixture=off'], log)
        self.assertEqual(['third: ZeroDivisionError: division by zero'], guard.problems)

    def test_actions_deferred_until_restored_run_after_the_settings_are_back(self):
        board, drv, log, frames = desktop()
        board.nodes['/surface/theme'] = 'light\n'
        board.on_write['/surface/theme'] = lambda value: (
            log.append('theme=' + value), board.nodes.__setitem__('/surface/theme', value + '\n'))[0]
        seen = []
        with self.assertRaises(driver.CleanupError):
            with driver.DesktopGuard(drv, settings=('/surface/theme',)) as guard:
                guard.arm('tsb-fixtures')
                drv.write('/surface/theme', 'dark')
                guard.defer('after', lambda: seen.append(board.nodes['/surface/theme']),
                            restored=True)
                guard.defer('later', lambda: 1 / 0, restored=True)
                guard.defer('before', lambda: log.append('before'))
        self.assertEqual(['fixture=arm:tsb-fixtures', 'theme=dark', 'before', 'fixture=off',
                          'theme=light'], log)
        self.assertEqual(['light\n'], seen)
        self.assertEqual(['later: ZeroDivisionError: division by zero'], guard.problems)

    def under(self, snap='1', desk='0', deaf=(), moves=None):
        """A desktop with the settings SNAP and DESK, the guard that runs
        under 0 and 1 of them, the log of their writes and the frames.  The
        writes in ``deaf`` change nothing; the one ``moves`` names moves
        window 4."""
        board, drv, log, frames = desktop()
        board.nodes.update({SNAP: snap + '\n', DESK: desk + '\n'})

        def take(path):
            def write(value):
                log.append(f'{path[-4:]}={value}')
                if log[-1] not in deaf:
                    board.nodes[path] = value + '\n'
                if log[-1] == moves:
                    frames['4'] = '1,2,212,136'
            return write
        for path in (SNAP, DESK):
            board.on_write[path] = take(path)
        return board, driver.DesktopGuard(drv, settings=(SNAP,), under=((SNAP, '0'), (DESK, '1')),
                                          settle=1.0), log, frames

    def test_test_runs_under_settings_written_back_after_the_rest(self):
        board, guard, log, frames = self.under()
        with guard:
            self.assertEqual(('0\n', '1\n'), (board.nodes[SNAP], board.nodes[DESK]))
            guard.defer('restored', lambda: log.append('restored'), restored=True)
            frames['4'] = '0,0,50,50'
        self.assertEqual(['snap=0', 'desk=1', 'restored', 'desk=0', 'snap=1'], log)
        self.assertTrue(guard.cleanup_ok, guard.problems)
        self.assertEqual('564,20,212,136', frames['4'])

    def test_setting_found_as_the_test_wants_it_is_not_written(self):
        for snap, desk, wrote in (('0', '1', []), ('0', '0', ['desk=1', 'desk=0'])):
            _board, guard, log, _frames = self.under(snap, desk)
            with guard:
                pass
            self.assertEqual(wrote, log)

    def test_setting_that_cannot_be_put_back_or_moves_a_window_is_a_problem(self):
        for faults, text in (
                ({'deaf': ('desk=0',)}, f'write {DESK} back: CleanupError: {DESK} does not read '
                                        'the value written'),
                ({'moves': 'snap=1'}, 'read the windows again: CleanupError: they read .* with '
                                      f'{SNAP} and {DESK} written back')):
            with self.subTest(faults=faults):
                _board, guard, log, _frames = self.under(**faults)
                with self.assertRaisesRegex(driver.CleanupError, text):
                    with guard:
                        pass
                self.assertIs(False, guard.cleanup_ok)
                self.assertEqual('snap=1', log[-1])

    def test_failed_entry_writes_back_what_it_wrote(self):
        board, guard, log, _frames = self.under(deaf=('desk=1',))
        with self.assertRaisesRegex(driver.CleanupError, f'{DESK} does not read the value'):
            with guard:
                self.fail('the guard was entered')
        self.assertEqual(['snap=0', 'desk=1', 'desk=0', 'snap=1'], log)
        self.assertEqual(('1\n', '0\n'), (board.nodes[SNAP], board.nodes[DESK]))
        board, guard, log, _frames = self.under(deaf=('desk=1', 'snap=1'))
        with self.assertRaises(driver.CleanupError) as raised:
            guard.__enter__()
        self.assertRegex(raised.exception.__notes__[0], f'^cleanup: write {SNAP} back: ')

    def test_setting_whose_restore_shows_late_is_waited_for(self):
        board, drv, log, frames = desktop()
        clock = drv.clock
        shown = {'value': 'light', 'next': None, 'at': 0.0}

        def read():
            if shown['next'] is not None and clock() >= shown['at']:
                shown['value'], shown['next'] = shown['next'], None
            return shown['value'] + '\n'

        def queue(value):
            shown['next'], shown['at'] = value, clock() + 0.6
        board.nodes['/surface/theme'] = read
        board.on_write['/surface/theme'] = queue
        with driver.DesktopGuard(drv, settings=('/surface/theme',)) as guard:
            drv.write('/surface/theme', 'dark')
            drv.sleep(1.0)
            self.assertEqual('dark\n', read())
        self.assertTrue(guard.cleanup_ok)
        self.assertEqual('light', shown['value'])

    def late(self, save):
        """Change two settings under a guard on a board that shows the first
        restored 3.5 s and the second 7 s after its write, with a driver
        that has ``save``; return the guard and the board."""
        board, drv, _log, _frames = desktop()
        drv.save = save
        clock = drv.clock
        shown = {'/surface/theme': ['light', None, 0.0], '/surface/reduce_motion': ['0', None, 0.0]}
        for late_by, path in ((3.5, '/surface/theme'), (7.0, '/surface/reduce_motion')):
            def read(path=path):
                now = shown[path]
                if now[1] is not None and clock() >= now[2]:
                    now[0], now[1] = now[1], None
                return now[0] + '\n'

            def queue(value, path=path, late_by=late_by):
                shown[path][1], shown[path][2] = value, clock() + late_by
            board.nodes[path], board.on_write[path] = read, queue
        guard = driver.DesktopGuard(drv, settings=tuple(shown))
        try:
            with guard:
                for path, value in (('/surface/theme', 'dark'), ('/surface/reduce_motion', '1')):
                    drv.write(path, value)
                drv.sleep(8.0)
        except driver.CleanupError:
            pass
        return guard, shown

    def test_restores_are_given_the_save_time_of_the_board_one_after_the_other(self):
        guard, shown = self.late(4.0)
        self.assertTrue(guard.cleanup_ok, guard.problems)
        self.assertEqual(['light', '0'], [now[0] for now in shown.values()])

    def test_restore_later_than_the_settle_time_fails_without_a_save_time(self):
        guard, _shown = self.late(0.0)
        self.assertEqual(["/surface/reduce_motion reads '1' after restoring '0'"], guard.problems)

    def test_two_restores_get_two_save_times(self):
        guard, _shown = self.late(1.5)
        self.assertTrue(guard.cleanup_ok, guard.problems)
        guard, _shown = self.late(0.5)
        self.assertEqual(["/surface/reduce_motion reads '1' after restoring '0'"], guard.problems)

    def test_setting_that_needs_no_restore_adds_no_save_time(self):
        board, drv, _log, _frames = desktop()
        drv.save = 0.5
        clock = drv.clock
        shown = {'value': 'light', 'next': None, 'at': 0.0}

        def read():
            if shown['next'] is not None and clock() >= shown['at']:
                shown['value'], shown['next'] = shown['next'], None
            return shown['value'] + '\n'

        def queue(value):
            shown['next'], shown['at'] = value, clock() + 6.2
        board.nodes['/surface/theme'], board.on_write['/surface/theme'] = read, queue
        guard = driver.DesktopGuard(drv, settings=('/surface/theme', '/surface/reduce_motion',
                                                   '/surface/touch_magnifier'))
        with self.assertRaises(driver.CleanupError):
            with guard:
                drv.write('/surface/theme', 'dark')
                drv.sleep(7.0)
        self.assertEqual(["/surface/theme reads 'dark' after restoring 'light'"], guard.problems)

    def test_focus_the_desktop_drops_by_itself_is_waited_for(self):
        board, drv, log, frames = desktop()
        board.focus = None
        clock = drv.clock

        def tap(value):
            log.append(value)
            board.focus, board.until = '4', clock() + 2.0
        board.on_write['/surface/control'] = tap
        listed = board.nodes['/surface/windows/list']

        def windows_list():
            if board.focus and clock() >= board.until:
                board.focus = None
            return listed()
        board.nodes['/surface/windows/list'] = windows_list
        with driver.DesktopGuard(drv) as guard:
            guard.pointer('tap', 600, 40)
        self.assertTrue(guard.cleanup_ok)
        self.assertEqual([], guard.problems)

    def test_focus_that_stays_where_none_was_saved_is_a_note_after_the_wait(self):
        board, drv, log, frames = desktop()
        board.focus = None
        board.on_write['/surface/control'] = lambda value: setattr(board, 'focus', '4')
        start = drv.clock()
        with driver.DesktopGuard(drv, settle=3.0) as guard:
            guard.pointer('tap', 600, 40)
        self.assertGreaterEqual(drv.clock() - start, 3.0)
        self.assertLess(drv.clock() - start, 4.0)
        self.assertTrue(guard.cleanup_ok)
        self.assertEqual(['no window was focused on entry and window 4 is now; no write clears '
                          'the focus'], guard.notes)

    def test_frame_that_differs_where_no_focus_was_saved_is_still_a_problem(self):
        board, drv, log, frames = desktop()
        board.focus = None
        board.on_write['/surface/windows/4/frame'] = lambda value: None
        with self.assertRaisesRegex(driver.CleanupError, 'windows read'):
            with driver.DesktopGuard(drv, settle=1.0) as guard:
                frames['4'] = '1,2,212,136'
        self.assertEqual([], guard.notes)

    def test_focus_that_moved_from_a_saved_window_is_restored_or_a_problem(self):
        board, drv, log, frames = desktop()
        board.on_write['/surface/windows/7/focused'] = lambda value: None
        with self.assertRaisesRegex(driver.CleanupError, 'focus 4 after restoring .* focus 7'):
            with driver.DesktopGuard(drv, settle=1.0) as guard:
                board.focus = '4'
        self.assertEqual([], guard.notes)

    def test_widget_raised_by_the_test_goes_back_below(self):
        desk = Stacked()
        with driver.DesktopGuard(desk.drv) as guard:
            desk.drv.write('/surface/windows/3/focused', '1')
            self.assertEqual(['2', '3', '1'], desk.listed())
        self.assertTrue(guard.cleanup_ok, guard.problems)
        self.assertEqual(['3', '2', '1'], desk.listed())
        self.assertEqual(['3', '2'], desk.focused)
        # The focus the write gave the widget has ended by the last read.
        self.assertIsNone(desk.focus)
        self.assertEqual([], guard.notes)

    def test_programs_go_back_in_order_and_the_saved_focus_is_written_last(self):
        desk = Stacked(('3', '2', '1', '5', '6'), focus='6')
        with driver.DesktopGuard(desk.drv) as guard:
            desk.drv.write('/surface/windows/1/focused', '1')
            desk.drv.write('/surface/windows/3/focused', '1')
            self.assertEqual(['2', '3', '5', '6', '1'], desk.listed())
        self.assertTrue(guard.cleanup_ok, guard.problems)
        self.assertEqual(['3', '2', '1', '5', '6'], desk.listed())
        self.assertEqual(['1', '3', '2', '5', '6'], desk.focused)
        self.assertEqual('6', desk.focus)

    def test_widget_focused_on_entry_gets_the_last_focus_write(self):
        desk = Stacked(('3', '2', '1', '5'), focus='2')
        with driver.DesktopGuard(desk.drv) as guard:
            desk.drv.write('/surface/windows/1/focused', '1')
            desk.drv.write('/surface/windows/3/focused', '1')
        self.assertTrue(guard.cleanup_ok, guard.problems)
        self.assertEqual(['3', '2', '1', '5'], desk.listed())
        self.assertEqual(['1', '3', '5', '2'], desk.focused)

    def test_only_the_windows_out_of_place_are_focused(self):
        desk = Stacked(('3', '2', '1', '5', '6', '8'), focus='8')
        with driver.DesktopGuard(desk.drv) as guard:
            desk.drv.write('/surface/windows/5/focused', '1')
            self.assertEqual(['3', '2', '1', '6', '8', '5'], desk.listed())
        self.assertTrue(guard.cleanup_ok, guard.problems)
        self.assertEqual(['3', '2', '1', '5', '6', '8'], desk.listed())
        self.assertEqual(['5', '6', '8'], desk.focused)

    def test_windows_in_place_get_no_focus_write(self):
        desk = Stacked(('3', '2', '1', '5'), focus='5')
        with driver.DesktopGuard(desk.drv) as guard:
            desk.drv.write('/surface/windows/5/frame', '1,2,3,4')
        self.assertTrue(guard.cleanup_ok, guard.problems)
        self.assertEqual([], desk.focused)

    def test_window_opened_by_the_test_has_no_part_in_the_order(self):
        desk = Stacked(('3', '2', '1', '5'), focus='5')
        with driver.DesktopGuard(desk.drv) as guard:
            desk.order.insert(0, '9')
            desk.drv.write('/surface/windows/1/focused', '1')
        self.assertTrue(guard.cleanup_ok, guard.problems)
        self.assertEqual(['3', '2', '1', '5'], desk.listed())
        self.assertEqual(['1', '5'], desk.focused)

    def test_window_closed_by_the_test_gets_no_focus_write(self):
        desk = Stacked(('3', '2', '1', '5'), focus='5')
        with self.assertRaises(driver.CleanupError) as raised:
            with driver.DesktopGuard(desk.drv, settle=1.0):
                desk.drv.write('/surface/windows/1/close', '1')
                desk.drv.write('/surface/windows/3/focused', '1')
        self.assertRegex(str(raised.exception), '^cleanup: windows read ')
        self.assertEqual(['3', '2', '5'], desk.focused)
        self.assertEqual(['3', '2', '5'], desk.listed())

    def test_program_left_focused_where_none_was_gives_way_to_the_top_widget(self):
        desk = Stacked()
        start = desk.drv.clock()
        with driver.DesktopGuard(desk.drv) as guard:
            desk.drv.write('/surface/windows/1/focused', '1')
        self.assertTrue(guard.cleanup_ok, guard.problems)
        self.assertEqual(['1', '2'], desk.focused)
        self.assertEqual(['3', '2', '1'], desk.listed())
        self.assertIsNone(desk.focus)
        self.assertEqual([], guard.notes)
        self.assertGreaterEqual(desk.drv.clock() - start, 3.0)

    def test_widget_left_focused_where_none_was_is_waited_for_without_a_write(self):
        desk = Stacked()
        with driver.DesktopGuard(desk.drv) as guard:
            desk.drv.write('/surface/windows/2/focused', '1')
        self.assertTrue(guard.cleanup_ok, guard.problems)
        self.assertEqual(['2'], desk.focused)
        self.assertIsNone(desk.focus)

    def test_order_that_does_not_come_back_is_a_problem(self):
        desk = Stacked()
        with self.assertRaisesRegex(driver.CleanupError, 'windows listed in the order 2, 3, 1 '
                                    'after restoring the order 3, 2, 1'):
            with driver.DesktopGuard(desk.drv, settle=1.0):
                desk.drv.write('/surface/windows/3/focused', '1')
                desk.deaf = True

    def test_order_is_waited_for_within_the_settle_time(self):
        desk = Stacked()
        desk.lag = 2.0
        with driver.DesktopGuard(desk.drv) as guard:
            desk.order[:] = ['2', '3', '1']
        self.assertTrue(guard.cleanup_ok, guard.problems)
        self.assertEqual(['3', '2', '1'], desk.listed())

    def test_private_setting_stays_out_of_the_cleanup_text(self):
        board, drv, log, frames = desktop()
        board.nodes['/surface/sync/weather/location'] = 'Home Town, 1.5, 2.5\n'
        board.on_write['/surface/sync/weather/location'] = lambda value: (
            board.nodes.__setitem__('/surface/sync/weather/location', 'Bench,1.0,2.0\n')
            if value == 'Bench,1.0,2.0' else None)
        with self.assertRaises(driver.CleanupError) as raised:
            with driver.DesktopGuard(drv, settings=('/surface/sync/weather/location',),
                                     private=('/surface/sync/weather/location',)) as guard:
                drv.write('/surface/sync/weather/location', 'Bench,1.0,2.0')
        self.assertEqual(['/surface/sync/weather/location differs from the value saved on entry'],
                         guard.problems)
        self.assertNotIn('Home', str(raised.exception))

    def test_private_setting_that_cannot_be_sent_is_named_without_its_value(self):
        board, drv, log, frames = desktop()
        board.nodes['/surface/sync/weather/location'] = 'O\'Hare "ORD", 41.9, -87.9\n'
        board.on_write['/surface/sync/weather/location'] = lambda value: (
            board.nodes.__setitem__('/surface/sync/weather/location', value + '\n'))
        with self.assertRaises(driver.CleanupError):
            with driver.DesktopGuard(drv, settings=('/surface/sync/weather/location',),
                                     private=('/surface/sync/weather/location',)) as guard:
                drv.write('/surface/sync/weather/location', 'Bench,1.0,2.0')
        self.assertEqual(['restore /surface/sync/weather/location: DriverError',
                          '/surface/sync/weather/location differs from the value saved on entry'],
                         guard.problems)

    def test_fixtures_install_confirm_and_leave_in_order(self):
        board, drv, log, frames = desktop()
        installer = Installer(board)
        with driver.DesktopGuard(drv, installer=installer) as guard:
            guard.fixtures(BUNDLE)
            guard.arm('tsb-fixtures')
            self.assertIn('tsb-fixtures', board.nodes['/surface/packages'])
        self.assertEqual(['fixture=arm:tsb-fixtures', 'fixture=off'], log)
        self.assertEqual([('install', len(BUNDLE)), ('remove', 'tsb-fixtures')], installer.calls)
        self.assertNotIn('tsb-fixtures', board.nodes['/surface/packages'])
        self.assertTrue(guard.cleanup_ok, guard.problems)

    def test_fixture_digest_mismatch_fails(self):
        board, drv, log, frames = desktop()
        installer = Installer(board)
        original = installer.install

        def corrupt(data):
            original(data)
            board.nodes['/surface/packages'] = board.nodes['/surface/packages'].replace(
                hashlib.sha256(data).hexdigest()[:16], '0' * 16)
            return 'tsb-fixtures'
        installer.install = corrupt
        with self.assertRaisesRegex(driver.FixtureError, 'digest'):
            with driver.DesktopGuard(drv, installer=installer) as guard:
                guard.fixtures(BUNDLE)
        self.assertIn(('remove', 'tsb-fixtures'), installer.calls)

    def test_store_full_and_refused_package_are_named(self):
        for status, words in ((-2, 'store full'), (-3, 'store full'), (-8, 'digest'),
                              (-1, 'refused')):
            board, drv, log, frames = desktop()
            with self.assertRaisesRegex(driver.FixtureError, words):
                with driver.DesktopGuard(drv, installer=Installer(board, status)) as guard:
                    guard.fixtures(BUNDLE)


if __name__ == '__main__':
    unittest.main()
