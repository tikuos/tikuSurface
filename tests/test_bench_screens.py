#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# test_bench_screens.py - Tests of the panel capture and its comparison
#
# Runs bench/screens.py against a scripted board that holds a panel and
# serves it in pages, with the faults a capture must refuse.
#
# SPDX-License-Identifier: Apache-2.0

"""Tests of bench/screens.py: the page parser, the reader, the hash and the comparison."""
import hashlib
import importlib
import importlib.util
import json
from pathlib import Path
import struct
import tempfile
import unittest
import zlib

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('surface_bench_run_tests_screens_base',
                                              ROOT / 'tests/test_bench_run.py')
base = importlib.util.module_from_spec(spec)
spec.loader.exec_module(base)
run, driver = base.run, base.driver
screens = importlib.import_module(run.__package__ + '.screens')
programs = importlib.import_module(run.__package__ + '.programs')

W, H = 300, 7
HEAD = 'schema=1 held=1 width=300 height=7 front=1 row={}\n'


def pixels_of(width=W, height=H):
    """A panel whose row 0 is one colour, row 1 changes at every pixel and
    each later row ends with its own number."""
    rows = []
    for y in range(height):
        row = [0x1234 if y == 0 else 0] * width
        if y == 1:
            row = [0xffff if x & 1 else 0x0001 for x in range(width)]
        if y > 1:
            row[-1] = 0x8000 + y
        rows.append(b''.join(value.to_bytes(2, 'big') for value in row))
    return b''.join(rows)


def encode(row, number):
    """One row as the board writes it: runs of up to 255 equal pixels."""
    out, x, width = f'F{number:03d} ', 0, len(row) // 2
    while x < width:
        run_ = 1
        while run_ < 255 and x + run_ < width and row[2 * (x + run_):2 * (x + run_) + 2] == \
                row[2 * x:2 * x + 2]:
            run_ += 1
        out += f'{run_:02x}{row[2 * x:2 * x + 2].hex()}'
        x += run_
    return out + '\n'


class Panel:
    """A board that holds a panel and serves it at /surface/capture.

    A page has up to ``page_rows`` rows.  ``busy`` holds are refused first.
    ``faults`` maps the number of a page read, from 1, to what that read
    does: 'garble' cuts the page, 'lose' serves a page the host never sees,
    'back' serves the first page again, 'expire' ends the hold, 'empty'
    serves no row, 'front' and 'size' change the first line.
    """

    def __init__(self, width=W, height=H, page_rows=3):
        self.clock = base.shell.Clock()
        self.width, self.height, self.page_rows = width, height, page_rows
        self.pixels = pixels_of(width, height)
        self.held, self.row, self.busy, self.reads = False, 0, 0, 0
        self.faults, self.control, self.deferred = {}, [], []
        self.release_status = None
        self.board = base.shell.Board(self.clock, {screens.CAPTURE: self.page})
        self.board.on_write[programs.CONTROL] = self.on_control
        self.drv = driver.Driver(self.board, clock=self.clock, sleep=self.clock.sleep)

    def frame_row(self, y):
        return self.pixels[2 * y * self.width:2 * (y + 1) * self.width]

    def on_control(self, value):
        self.control.append(value)
        if value == 'capture=hold':
            if self.busy:
                self.busy -= 1
                return 'EBUSY'
            if self.held:
                return 'EBUSY'
            self.held, self.row = True, 0
        elif value == 'capture=off':
            if self.release_status:
                return self.release_status
            if not self.held:
                return 'EIO'
            self.held = False
        elif value.startswith('capture=row:'):
            if not self.held or int(value[12:]) >= self.height:
                return 'EINVAL'
            self.row = int(value[12:])
        else:
            return 'EINVAL'
        return None

    def page(self):
        self.reads += 1
        fault = self.faults.get(self.reads)
        if fault == 'expire':
            self.held = False
        first = self.row if self.held else 0
        width, height, front = self.width, self.height, 1
        if fault == 'back':
            first = self.row = 0
        if fault == 'front':
            front = 0
        if fault == 'size':
            width += 1
        text = (f'schema=1 held={int(self.held)} width={width} height={height} front={front} '
                f'row={first}\n')
        if not self.held or fault == 'empty':
            return text
        rows = range(first, min(self.height, first + self.page_rows))
        text += ''.join(encode(self.frame_row(y), y) for y in rows)
        self.row = rows.stop
        if fault == 'garble':
            return text[:-9] + '\n'
        if fault == 'lose':
            return self.page_again()
        return text

    def page_again(self):
        """Serve the page after the one just made, as when a reply was lost."""
        first = self.row
        rows = range(first, min(self.height, first + self.page_rows))
        self.row = rows.stop
        return (f'schema=1 held=1 width={self.width} height={self.height} front=1 row={first}\n'
                + ''.join(encode(self.frame_row(y), y) for y in rows))

    # The guard a capture is given.
    def defer(self, what, action, restored=False):
        self.deferred.append((what, action))

    def cleanup(self):
        for _what, action in reversed(self.deferred):
            action()


class Case(unittest.TestCase):
    def setUp(self):
        self.p = Panel()

    def take(self):
        return screens.capture(self.p.drv, self.p)

    def refused(self, pattern, kind=None):
        with self.assertRaisesRegex(kind or screens.CaptureError, pattern) as raised:
            self.take()
        return raised.exception


class ParseTests(unittest.TestCase):
    ROW0 = encode(pixels_of()[:2 * W], 0)
    ROW1 = encode(pixels_of()[2 * W:4 * W], 1)

    def test_page_gives_its_first_line_and_rows(self):
        head, rows = screens.parse_page(HEAD.format(0) + self.ROW0 + self.ROW1)
        self.assertEqual({'held': 1, 'width': 300, 'height': 7, 'front': 1, 'row': 0}, head)
        self.assertEqual([(0, pixels_of()[:2 * W]), (1, pixels_of()[2 * W:4 * W])], rows)
        self.assertEqual('F000 ff12342d1234\n', self.ROW0)

    def test_page_past_the_last_row_has_no_rows(self):
        head, rows = screens.parse_page(HEAD.format(7))
        self.assertEqual((7, []), (head['row'], rows))
        head, rows = screens.parse_page('schema=1 held=0 width=300 height=7 front=0 row=0\n')
        self.assertEqual((0, 0, []), (head['held'], head['front'], rows))

    def test_page_names_one_of_three_buffers(self):
        head, rows = screens.parse_page(HEAD.format(0).replace(' front=1', ' front=2') + self.ROW0)
        self.assertEqual((2, [(0, pixels_of()[:2 * W])]), (head['front'], rows))
        with self.assertRaisesRegex(screens.CaptureError, 'is not the schema'):
            screens.parse_page(HEAD.format(0).replace(' front=1', ' front=3') + self.ROW0)

    def test_pages_the_board_does_not_write_are_refused(self):
        row1_as_0 = 'F000' + self.ROW1[4:]
        for text, pattern in (
                (HEAD.format(0) + self.ROW0[:-1], 'does not end with a line end'),
                ('', 'does not end with a line end'),
                (HEAD.format(0).replace('schema=1', 'schema=2') + self.ROW0, 'is not the schema'),
                (HEAD.format(0).replace(' front=1', '') + self.ROW0, 'is not the schema'),
                (HEAD.format(0).replace('held=1', 'held=2'), 'is not the schema'),
                ('x' + HEAD.format(0), 'is not the schema'),
                (HEAD.format(0)[:-1] + ' more=1\n', 'is not the schema'),
                (HEAD.format(8), 'names no row of a panel'),
                (HEAD.format(0).replace('width=300', 'width=0'), 'names no row of a panel'),
                (HEAD.format(0).replace('height=7', 'height=0'), 'names no row of a panel'),
                (HEAD.format(0) + 'garbage\n', "'garbage' is not a row of runs"),
                (HEAD.format(0) + self.ROW0.upper(), 'is not a row of runs'),
                (HEAD.format(0) + self.ROW0[:-2] + '\n', 'is not a row of runs'),
                (HEAD.format(0) + 'F00 ff1234\n', 'is not a row of runs'),
                (HEAD.format(0) + 'F000 \n', 'is not a row of runs'),
                (HEAD.format(0) + self.ROW0 + '\n', "'' is not a row of runs"),
                (HEAD.format(0) + 'F000 ff1234001234\n', 'row 0 has a run of no pixels'),
                (HEAD.format(0) + 'F000 ff12342c1234\n', 'row 0 has 299 pixels of 300'),
                (HEAD.format(0) + 'F000 ff12342e1234\n', 'row 0 has 301 pixels of 300'),
                (HEAD.format(0) + self.ROW1, 'row 1 where row 0 follows'),
                (HEAD.format(0) + self.ROW0 + row1_as_0, 'row 0 where row 1 follows'),
                (HEAD.format(1) + self.ROW0, 'row 0 where row 1 follows'),
                (HEAD.format(0) + self.ROW0 + encode(pixels_of()[:2 * W], 2),
                 'row 2 where row 1 follows'),
                (HEAD.format(7) + encode(pixels_of()[:2 * W], 7), 'row 7 of a panel 7 high')):
            with self.subTest(text=text[-40:]):
                with self.assertRaisesRegex(screens.CaptureError, pattern):
                    screens.parse_page(text)


class CaptureTests(Case):
    def test_panel_is_read_in_pages_and_released(self):
        p = self.p
        frame = self.take()
        self.assertEqual((W, H, p.pixels), (frame.width, frame.height, frame.pixels))
        self.assertEqual(['capture=hold', 'capture=off'], p.control)
        self.assertEqual((3, False), (p.reads, p.held))
        self.assertEqual(['release the capture'], [what for what, _action in p.deferred])
        # The deferred release finds the capture released.
        p.cleanup()
        self.assertEqual(['capture=hold', 'capture=off', 'capture=off'], p.control)

    def test_one_row_a_page_and_one_page(self):
        for page_rows, reads in ((1, 7), (7, 1), (6, 2), (100, 1)):
            with self.subTest(page_rows=page_rows):
                self.p = p = Panel(page_rows=page_rows)
                self.assertEqual(p.pixels, self.take().pixels)
                self.assertEqual(reads, p.reads)

    def test_hold_is_asked_for_until_the_board_grants_it(self):
        p = self.p
        p.busy = 3
        start = p.clock()
        self.take()
        self.assertEqual(['capture=hold'] * 4 + ['capture=off'], p.control)
        self.assertGreaterEqual(p.clock() - start, 0.15)

    def test_hold_refused_past_the_deadline_fails(self):
        p = self.p
        p.busy = 10 ** 6
        start = p.clock()
        with self.assertRaises(driver.ShellError) as caught:
            self.take()
        self.assertEqual('EBUSY', caught.exception.status)
        self.assertEqual((2.0, 3, 5.0), (screens.HOLD_DEADLINE, screens.PAGE_TRIES,
                                         screens.HOLD_SECONDS))
        self.assertGreaterEqual(p.clock() - start, 2.0)
        self.assertLess(p.clock() - start, 2.5)
        self.assertEqual(0, p.reads)
        # The deferred release of a hold never granted is not an error.
        p.cleanup()
        self.assertEqual('capture=off', p.control[-1])

    def test_hold_refused_for_another_reason_fails_at_once(self):
        p = self.p
        p.board.on_write[programs.CONTROL] = lambda value: (p.control.append(value), 'EACCES')[1]
        with self.assertRaises(driver.ShellError) as caught:
            self.take()
        self.assertEqual(('EACCES', ['capture=hold']), (caught.exception.status, p.control))

    def test_release_refused_for_another_reason_is_a_failure(self):
        p = self.p
        p.busy = 10 ** 6
        with self.assertRaises(driver.ShellError):
            self.take()
        p.release_status = 'EACCES'
        with self.assertRaises(driver.ShellError) as caught:
            p.cleanup()
        self.assertEqual('EACCES', caught.exception.status)

    def test_cut_page_is_read_again_from_its_row(self):
        p = self.p
        p.faults = {2: 'garble'}
        frame = self.take()
        self.assertEqual(p.pixels, frame.pixels)
        self.assertEqual(['capture=hold', 'capture=row:3', 'capture=off'], p.control)
        self.assertEqual(4, p.reads)

    def test_page_that_starts_at_a_later_row_is_read_again(self):
        p = self.p
        p.faults = {1: 'lose'}
        frame = self.take()
        self.assertEqual(p.pixels, frame.pixels)
        self.assertEqual(['capture=hold', 'capture=row:0', 'capture=off'], p.control)

    def test_page_that_starts_at_an_earlier_row_is_read_again(self):
        p = self.p
        p.faults = {2: 'back'}
        frame = self.take()
        self.assertEqual(p.pixels, frame.pixels)
        self.assertEqual(['capture=hold', 'capture=row:3', 'capture=off'], p.control)

    def test_page_that_keeps_failing_fails_the_capture(self):
        p = self.p
        p.faults = {2: 'garble', 3: 'garble', 4: 'garble'}
        error = self.refused(r"/surface/capture: row 3 could not be read in 3 pages: "
                             r"/surface/capture: 'F005 ff00002c00' is not a row of runs")
        self.assertEqual(('each page of a capture is whole rows', screens.WHOLE_ROWS),
                         (error.check, error.check))
        self.assertEqual(['capture=hold', 'capture=row:3', 'capture=row:3'], p.control)
        self.assertEqual(4, p.reads)
        p.cleanup()
        self.assertFalse(p.held)

    def test_failures_are_counted_for_one_page(self):
        p = self.p
        p.page_rows = 1
        p.faults = {1: 'garble', 2: 'garble', 4: 'garble', 5: 'garble', 7: 'garble', 8: 'garble'}
        self.assertEqual(p.pixels, self.take().pixels)
        self.assertEqual(6, sum(value.startswith('capture=row:') for value in p.control))

    def test_hold_that_ended_fails_the_capture(self):
        p = self.p
        p.faults = {2: 'expire'}
        self.refused('the hold ended before row 3; the board releases one 5 s after its last page')
        self.assertEqual(['capture=hold'], p.control)

    def test_hold_that_ended_before_a_row_is_chosen_fails_the_capture(self):
        p = self.p
        p.faults = {2: 'garble'}
        on_control = p.on_control

        def expire(value):
            if value.startswith('capture=row:'):
                p.held = False
            return on_control(value)
        p.board.on_write[programs.CONTROL] = expire
        self.refused('^/surface/capture: the hold ended before row 3; the board releases')
        self.assertEqual(2, p.reads)
        self.assertEqual(1, sum(value.startswith('capture=row:') for value in p.control))

    def test_row_refused_for_another_reason_is_the_shells_error(self):
        p = self.p
        p.faults = {2: 'garble'}
        on_control = p.on_control
        p.board.on_write[programs.CONTROL] = lambda value: (
            'EACCES' if value.startswith('capture=row:') else on_control(value))
        with self.assertRaises(driver.ShellError) as caught:
            self.take()
        self.assertEqual('EACCES', caught.exception.status)

    def test_changed_size_or_buffer_fails_the_capture(self):
        for fault, pattern in (('front', r'width, height and front read \(300, 7, 0\) after '
                                         r'\(300, 7, 1\)'),
                               ('size', r'could not be read in 3 pages')):
            with self.subTest(fault=fault):
                self.p = p = Panel()
                p.faults = {2: fault, 3: fault, 4: fault}
                self.refused(pattern)

    def test_page_with_no_row_before_the_end_fails_the_capture(self):
        self.p.faults = {2: 'empty'}
        self.refused('/surface/capture: no row fits a page at row 3')
        self.p = Panel()
        self.p.faults = {1: 'empty'}
        self.refused('/surface/capture: no row fits a page at row 0')

    def test_read_the_shell_refuses_is_the_shells_error(self):
        p = self.p
        del p.board.nodes[screens.CAPTURE]
        with self.assertRaises(driver.ShellError) as caught:
            self.take()
        self.assertIn('ENOENT', caught.exception.status)
        self.assertEqual(['capture=hold'], p.control)

    def test_page_that_fills_a_read_is_taken(self):
        # Two rows of 999 pixels with 1,355 runs between them make a page of
        # 8,191 bytes, which read_text() refuses as a node that may be cut.
        self.p = p = Panel(width=999, height=2, page_rows=2)
        row0 = b''.join((x & 1).to_bytes(2, 'big') for x in range(999))
        row1 = b''.join((x & 1 if x < 353 else 7).to_bytes(2, 'big') for x in range(999))
        p.pixels = row0 + row1
        p.held = True
        self.assertEqual(driver.READ_MAX, len(p.page()))
        p.row = 0
        with self.assertRaisesRegex(driver.RecordError, 'the node may be cut'):
            p.drv.read_text(screens.CAPTURE)
        p.held, p.reads = False, 0
        self.assertEqual(p.pixels, self.take().pixels)
        self.assertEqual(1, p.reads)

    def test_silent_board_is_resynchronised_and_the_page_read_again(self):
        p = self.p
        page = p.page
        state = {'reads': 0}

        def silent():
            state['reads'] += 1
            if state['reads'] == 2:
                p.board.silent = True
            return page()
        p.board.nodes[screens.CAPTURE] = silent
        resync = p.drv.resync
        calls = []

        def wake(timeout=None):
            calls.append(1)
            p.board.silent = False
            return resync(timeout)
        p.drv.resync = wake
        self.assertEqual(p.pixels, self.take().pixels)
        self.assertEqual(1, len(calls))
        self.assertIn('capture=row:3', p.control)


class FrameTests(unittest.TestCase):
    def test_frame_holds_two_bytes_a_pixel(self):
        frame = screens.Frame(2, 2, bytes(range(8)))
        self.assertEqual((bytes([0, 1, 2, 3]), bytes([4, 5, 6, 7])), (frame.row(0), frame.row(1)))
        for width, height, size in ((2, 2, 7), (2, 2, 9), (0, 2, 0), (2, 0, 0), (-1, -1, 2)):
            with self.subTest(width=width, size=size):
                with self.assertRaisesRegex(ValueError, 'are not'):
                    screens.Frame(width, height, bytes(size))

    def test_rgb_repeats_the_high_bits(self):
        frame = screens.Frame(4, 1, bytes.fromhex('f800' '07e0' '001f' '8410'))
        self.assertEqual(bytes.fromhex('ff0000' '00ff00' '0000ff' '848284'), frame.rgb())
        self.assertEqual(bytes(3), screens.Frame(1, 1, bytes(2)).rgb())


def frame_of(values, width):
    return screens.Frame(width, len(values) // width,
                         b''.join(value.to_bytes(2, 'big') for value in values))


class DigestTests(unittest.TestCase):
    def setUp(self):
        self.values = list(range(1, 25))
        self.frame = frame_of(self.values, 6)

    def test_digest_is_of_the_bytes_in_row_order_high_byte_first(self):
        self.assertEqual(hashlib.sha256(self.frame.pixels).hexdigest(),
                         screens.digest(self.frame))
        self.assertEqual(hashlib.sha256(bytes.fromhex('0001' '0002')).hexdigest(),
                         screens.digest(frame_of([1, 2], 2)))
        self.assertNotEqual(screens.digest(frame_of([1, 2], 2)),
                            screens.digest(frame_of([2, 1], 2)))
        self.assertNotEqual(screens.digest(frame_of([0x0100], 1)),
                            screens.digest(frame_of([0x0001], 1)))

    def test_masked_pixels_are_left_out(self):
        # Rows of 6: the mask covers columns 1 to 3 of rows 1 and 2.
        kept = [v for v in self.values if not (1 <= (v - 1) % 6 <= 3 and 1 <= (v - 1) // 6 <= 2)]
        want = hashlib.sha256(b''.join(v.to_bytes(2, 'big') for v in kept)).hexdigest()
        self.assertEqual(want, screens.digest(self.frame, [[1, 1, 3, 2]]))
        self.assertEqual(18, len(kept))

    def test_change_inside_a_mask_keeps_the_digest_and_one_outside_does_not(self):
        masks = [[1, 1, 3, 2]]
        before = screens.digest(self.frame, masks)
        for x, y, same in ((1, 1, True), (3, 2, True), (2, 1, True), (0, 1, False),
                           (4, 1, False), (1, 0, False), (3, 3, False), (4, 2, False)):
            with self.subTest(x=x, y=y):
                values = list(self.values)
                values[y * 6 + x] ^= 0x4000
                self.assertEqual(same, screens.digest(frame_of(values, 6), masks) == before)

    def test_masks_may_overlap_and_touch(self):
        one = screens.digest(self.frame, [[0, 0, 4, 2]])
        self.assertEqual(one, screens.digest(self.frame, [[0, 0, 2, 2], [2, 0, 2, 2]]))
        self.assertEqual(one, screens.digest(self.frame, [[0, 0, 3, 2], [1, 0, 3, 2]]))
        self.assertEqual(one, screens.digest(self.frame, [[1, 0, 3, 2], [0, 0, 3, 2]]))
        self.assertEqual(one, screens.digest(self.frame, [[0, 0, 4, 2], [1, 0, 1, 1]]))
        self.assertEqual(hashlib.sha256(b'').hexdigest(),
                         screens.digest(self.frame, [[0, 0, 6, 4]]))

    def test_mask_outside_the_panel_or_malformed_is_refused(self):
        for mask, pattern in (([0, 0, 7, 1], 'is not inside 6 x 4'), ([0, 0, 1, 5], 'is not inside'),
                              ([-1, 0, 1, 1], 'is not inside'), ([0, -1, 1, 1], 'is not inside'),
                              ([5, 3, 2, 1], 'is not inside'), ([5, 3, 1, 2], 'is not inside'),
                              ([0, 0, 0, 1], 'is not inside'), ([0, 0, 1, 0], 'is not inside'),
                              ([0, 0, 1], r'is not \[x, y, w, h\]'),
                              ([0, 0, 1, 1, 1], r'is not \[x, y, w, h\]'),
                              ([0, 0, 1.0, 1], r'is not \[x, y, w, h\]'),
                              ([0, 0, True, 1], r'is not \[x, y, w, h\]'),
                              ('0011', r'is not \[x, y, w, h\]'),
                              ({0: 0, 1: 0, 2: 0, 3: 0}, r'is not \[x, y, w, h\]'),
                              ({0, 1, 2, 3}, r'is not \[x, y, w, h\]')):
            with self.subTest(mask=mask):
                with self.assertRaisesRegex(ValueError, pattern):
                    screens.digest(self.frame, [mask])
        screens.digest(self.frame, [[5, 3, 1, 1], (0, 0, 6, 4)])


class DifferenceTests(unittest.TestCase):
    def setUp(self):
        self.values = list(range(1, 25))
        self.reference = frame_of(self.values, 6)

    def changed(self, *points):
        values = list(self.values)
        for x, y in points:
            values[y * 6 + x] ^= 0x4000
        return frame_of(values, 6)

    def test_equal_frames_differ_nowhere(self):
        count, box, shown = screens.difference(self.changed(), self.reference)
        self.assertEqual((0, None, self.reference.pixels), (count, box, shown.pixels))

    def test_one_changed_pixel_has_its_exact_box(self):
        for x, y in ((0, 0), (5, 3), (2, 1), (5, 0), (0, 3)):
            with self.subTest(x=x, y=y):
                count, box, shown = screens.difference(self.changed((x, y)), self.reference)
                self.assertEqual((1, [x, y, 1, 1]), (count, box))
                want = list(self.values)
                want[y * 6 + x] = 0xf800
                self.assertEqual(frame_of(want, 6).pixels, shown.pixels)

    def test_box_spans_the_changed_pixels(self):
        count, box, _shown = screens.difference(self.changed((4, 0), (1, 2), (3, 3)),
                                                self.reference)
        self.assertEqual((3, [1, 0, 4, 4]), (count, box))

    def test_pixel_under_a_mask_is_not_counted_and_shows_the_reference(self):
        count, box, shown = screens.difference(self.changed((2, 1), (4, 1)), self.reference,
                                               [[1, 1, 3, 2]])
        self.assertEqual((1, [4, 1, 1, 1]), (count, box))
        want = list(self.values)
        want[1 * 6 + 4] = 0xf800
        self.assertEqual(frame_of(want, 6).pixels, shown.pixels)
        self.assertEqual((0, None), screens.difference(self.changed((2, 1)), self.reference,
                                                       [[1, 1, 3, 2]])[:2])

    def test_frames_of_two_sizes_are_refused(self):
        with self.assertRaisesRegex(ValueError, 'a capture of 4 x 6 against a reference of 6 x 4'):
            screens.difference(frame_of(self.values, 4), self.reference)
        with self.assertRaisesRegex(ValueError, 'a capture of 6 x 2 against a reference of 6 x 4'):
            screens.difference(frame_of(self.values[:12], 6), self.reference)
        with self.assertRaisesRegex(ValueError, 'a capture of 3 x 4 against a reference of 6 x 4'):
            screens.difference(frame_of(self.values[:12], 3), self.reference)

    def test_change_in_the_low_byte_alone_is_counted(self):
        values = list(self.values)
        values[7] ^= 0x0001
        self.assertEqual((1, [1, 1, 1, 1]),
                         screens.difference(frame_of(values, 6), self.reference)[:2])
        self.assertNotEqual(screens.digest(frame_of(values, 6)), screens.digest(self.reference))


class PngTests(unittest.TestCase):
    def setUp(self):
        self.frame = frame_of([0xf800, 0x07e0, 0x001f, 0x8410, 0xffff, 0x0000], 3)

    def test_png_holds_the_rows_as_rgb(self):
        data = screens.png(self.frame)
        self.assertEqual(b'\x89PNG\r\n\x1a\n', data[:8])
        self.assertEqual((13, b'IHDR', 3, 2, 8, 2, 0, 0, 0), struct.unpack('>I4sIIBBBBB', data[8:29]))
        self.assertEqual(zlib.crc32(data[12:29]), struct.unpack('>I', data[29:33])[0])
        size = struct.unpack('>I', data[33:37])[0]
        self.assertEqual(b'IDAT', data[37:41])
        rgb = self.frame.rgb()
        self.assertEqual(b'\0' + rgb[:9] + b'\0' + rgb[9:], zlib.decompress(data[41:41 + size]))
        self.assertEqual(struct.pack('>I4sI', 0, b'IEND', zlib.crc32(b'IEND')), data[-12:])
        self.assertEqual(45 + size + 12, len(data))

    def test_png_reads_back_as_the_frame(self):
        back = screens.unpng(screens.png(self.frame))
        self.assertEqual((3, 2, self.frame.pixels), (back.width, back.height, back.pixels))
        big = frame_of([(x * 7 + y * 131) & 0xffff for y in range(9) for x in range(31)], 31)
        self.assertEqual(big.pixels, screens.unpng(screens.png(big)).pixels)

    def other(self, head=None, raw=None):
        head = head or struct.pack('>IIBBBBB', 3, 2, 8, 2, 0, 0, 0)
        rgb = self.frame.rgb()
        raw = raw if raw is not None else b'\0' + rgb[:9] + b'\0' + rgb[9:]
        return (b'\x89PNG\r\n\x1a\n' + screens._chunk(b'IHDR', head)
                + screens._chunk(b'IDAT', zlib.compress(raw)) + screens._chunk(b'IEND', b''))

    def test_data_in_several_chunks_is_read_as_one(self):
        rgb = self.frame.rgb()
        body = zlib.compress(b'\0' + rgb[:9] + b'\0' + rgb[9:])
        data = (b'\x89PNG\r\n\x1a\n' + screens._chunk(b'IHDR', struct.pack(
            '>IIBBBBB', 3, 2, 8, 2, 0, 0, 0)) + screens._chunk(b'IDAT', body[:5])
            + screens._chunk(b'tEXt', b'note\0x') + screens._chunk(b'IDAT', body[5:])
            + screens._chunk(b'IEND', b''))
        self.assertEqual(self.frame.pixels, screens.unpng(data).pixels)

    def test_other_pngs_are_refused(self):
        good = screens.png(self.frame)
        rgb = self.frame.rgb()
        self.assertEqual(self.frame.pixels, screens.unpng(self.other()).pixels)
        for data, pattern in (
                (b'GIF89a' + good[6:], 'not a PNG'),
                (good[:-4] + b'\0\0\0\0', "the PNG chunk b'IEND' fails its check"),
                (good[:20] + bytes([good[20] ^ 1]) + good[21:], "b'IHDR' fails its check"),
                (good[:-5], 'a PNG chunk is cut'),
                (good[:8] + good[33:], 'not an 8-bit RGB PNG'),
                (self.other(struct.pack('>IIBBBBB', 3, 2, 16, 2, 0, 0, 0)), 'not an 8-bit RGB PNG'),
                (self.other(struct.pack('>IIBBBBB', 3, 2, 8, 6, 0, 0, 0)), 'not an 8-bit RGB PNG'),
                (self.other(struct.pack('>IIBBBBB', 3, 2, 8, 2, 0, 0, 1)), 'not an 8-bit RGB PNG'),
                (self.other(struct.pack('>IIBBBBB', 3, 3, 8, 2, 0, 0, 0)), 'are not unfiltered rows'),
                (self.other(raw=b'\0' + rgb[:9] + b'\1' + rgb[9:]), 'are not unfiltered rows'),
                (self.other(raw=b'\0' + rgb[:9] + b'\0' + rgb[9:17] + b'\x01'),
                 'holds colours RGB565 does not')):
            with self.subTest(pattern=pattern):
                with self.assertRaisesRegex(ValueError, pattern):
                    screens.unpng(data)


IDENTITY = {'foundation': '07b87b4', 'assets': 'f4001bf1', 'fixture': 'tsb-fixtures-3'}


class ReferenceTests(unittest.TestCase):
    def setUp(self):
        self.frame = frame_of(list(range(1, 25)), 6)
        self.record = screens.reference(self.frame, [(1, 1, 3, 2)], IDENTITY)
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)
        self.path = Path(self.dir.name) / 'state.json'

    def test_record_names_the_size_the_masks_the_hash_and_what_it_depends_on(self):
        self.assertEqual({'version': 1, 'width': 6, 'height': 4, 'masks': [[1, 1, 3, 2]],
                          'sha256': screens.digest(self.frame, [[1, 1, 3, 2]]),
                          'foundation': '07b87b4', 'assets': 'f4001bf1',
                          'fixture': 'tsb-fixtures-3'}, self.record)
        self.path.write_text(json.dumps(self.record))
        self.assertEqual(self.record, screens.load_reference(self.path))

    def test_record_without_an_identity_or_with_a_bad_mask_is_refused(self):
        for name in ('foundation', 'assets', 'fixture'):
            for value in (None, '', 7):
                with self.subTest(name=name, value=value):
                    with self.assertRaisesRegex(ValueError, f'a reference names its {name}'):
                        screens.reference(self.frame, [], {**IDENTITY, name: value})
        with self.assertRaisesRegex(ValueError, f'a reference names its assets'):
            screens.reference(self.frame, [], {'foundation': 'a', 'fixture': 'b'})
        with self.assertRaisesRegex(ValueError, 'is not inside 6 x 4'):
            screens.reference(self.frame, [[0, 0, 7, 1]], IDENTITY)

    def test_file_that_is_not_a_reference_is_refused(self):
        def without(name):
            return {key: value for key, value in self.record.items() if key != name}
        for record, pattern in (
                (without('sha256'), 'the fields are not those of a reference'),
                ({**self.record, 'pixels': 'x'}, 'the fields are not those of a reference'),
                ([self.record], 'the fields are not those of a reference'),
                ({**self.record, 'version': 2}, 'version 2'),
                ({**self.record, 'width': 0}, 'width and height are not sizes'),
                ({**self.record, 'height': '4'}, 'width and height are not sizes'),
                ({**self.record, 'height': 4.0}, 'width and height are not sizes'),
                ({**self.record, 'sha256': self.record['sha256'][:-1]}, 'sha256 is not 64'),
                ({**self.record, 'sha256': self.record['sha256'].upper().replace('0', 'A')},
                 'sha256 is not 64'),
                ({**self.record, 'sha256': 7}, 'sha256 is not 64'),
                ({**self.record, 'sha256': self.record['sha256'] + 'a'}, 'sha256 is not 64'),
                ({**self.record, 'masks': {'x': 1}}, 'masks is not a list'),
                ({**self.record, 'masks': [[0, 0, 7, 1]]}, r'state.json: mask \[0, 0, 7, 1\] is not '
                                                           'inside 6 x 4'),
                ({**self.record, 'fixture': ''}, 'fixture is not named'),
                ({**self.record, 'foundation': 5}, 'foundation is not named'),
                ({**self.record, 'assets': None}, 'assets is not named')):
            with self.subTest(pattern=pattern):
                self.path.write_text(json.dumps(record))
                with self.assertRaisesRegex(ValueError, pattern):
                    screens.load_reference(self.path)


class JudgeTests(unittest.TestCase):
    def setUp(self):
        self.values = list(range(1, 25))
        self.reference = frame_of(self.values, 6)
        self.record = screens.reference(self.reference, [[1, 1, 3, 2]], IDENTITY)
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)
        self.out = Path(self.dir.name) / 'screens' / 'attempt'

    def changed(self, *points):
        values = list(self.values)
        for x, y in points:
            values[y * 6 + x] ^= 0x4000
        return frame_of(values, 6)

    def test_capture_that_hashes_as_the_reference_matches(self):
        for frame in (self.reference, self.changed((2, 1))):
            result = screens.judge('rest', frame, self.record, self.reference, self.out)
            self.assertEqual({'state': 'rest', 'match': True, 'sha256': self.record['sha256']},
                             result)
        self.assertFalse(self.out.exists())

    def test_one_pixel_outside_the_masks_fails_with_its_box_and_two_images(self):
        frame = self.changed((4, 2), (2, 1))
        result = screens.judge('rest', frame, self.record, self.reference, self.out)
        self.assertEqual({'state': 'rest', 'match': False, 'sha256': screens.digest(
            frame, [[1, 1, 3, 2]]), 'reference': self.record['sha256'], 'changed': 1,
            'box': [4, 2, 1, 1], 'capture': str(self.out / 'rest.png'),
            'difference': str(self.out / 'rest-diff.png')}, result)
        self.assertEqual(frame.pixels, screens.unpng((self.out / 'rest.png').read_bytes()).pixels)
        want = list(self.values)
        want[2 * 6 + 4] = 0xf800
        self.assertEqual(frame_of(want, 6).pixels,
                         screens.unpng((self.out / 'rest-diff.png').read_bytes()).pixels)

    def test_mismatch_without_reference_pixels_or_a_directory(self):
        frame = self.changed((0, 0))
        result = screens.judge('rest', frame, self.record, None, self.out)
        self.assertEqual(['capture', 'match', 'reference', 'sha256', 'state'], sorted(result))
        self.assertEqual(['rest.png'], [path.name for path in self.out.iterdir()])
        result = screens.judge('rest', frame, self.record, self.reference, None)
        self.assertEqual(['box', 'changed', 'match', 'reference', 'sha256', 'state'],
                         sorted(result))
        self.assertEqual(['match', 'reference', 'sha256', 'state'],
                         sorted(screens.judge('rest', frame, self.record)))

    def test_reference_pixels_that_are_not_the_references_are_refused(self):
        frame = self.changed((0, 0))
        for pixels in (self.changed((5, 3)), frame_of(self.values, 4)):
            with self.assertRaisesRegex(programs.CheckFailed, 'rest: the reference pixels are not '
                                        'those the reference hashes'):
                screens.judge('rest', frame, self.record, pixels, self.out)
        # The same bytes as rows of another width hash alike and are refused.
        bare = screens.reference(self.reference, [], IDENTITY)
        self.assertEqual(bare['sha256'], screens.digest(frame_of(self.values, 4)))
        with self.assertRaisesRegex(programs.CheckFailed, 'the reference pixels are not'):
            screens.judge('rest', frame, bare, frame_of(self.values, 4))
        # Pixels that differ under a mask alone are the reference's.
        self.assertEqual(1, screens.judge('rest', frame, self.record,
                                          self.changed((2, 2)))['changed'])

    def test_capture_of_another_size_is_refused(self):
        with self.assertRaisesRegex(programs.CheckFailed, 'rest: a capture of 4 x 6 against a '
                                    'reference of 6 x 4'):
            screens.judge('rest', frame_of(self.values, 4), self.record)
        with self.assertRaisesRegex(programs.CheckFailed, 'a capture of 12 x 2 against'):
            screens.judge('rest', frame_of(self.values, 12), self.record)


if __name__ == '__main__':
    unittest.main()
