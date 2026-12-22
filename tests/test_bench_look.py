#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# test_bench_look.py - Tests of the measured rules of a state's look
#
# Runs bench/look.py on painted pictures with one rule kept or broken, and
# on the committed references of each board.
#
# SPDX-License-Identifier: Apache-2.0

"""Tests of bench/look.py: the measures, the rules of each figure and the run."""
import importlib
import json
from pathlib import Path
import struct
import sys
import tempfile
import types
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
package = types.ModuleType('surface_bench_look_tests')
package.__path__ = [str(ROOT / 'bench')]
sys.modules[package.__name__] = package
look = importlib.import_module(package.__name__ + '.look')
screens, states = look.screens, look.states

PANEL, KEY, INK, GREY = 0xdedb, 0xffff, 0x0000, 0x7bef
# Greys on either side of the contrast of 4.5 against white: 4.4942, 4.6449.
UNDER, OVER = 0x7baf, 0x73ae
W, H = 120, 90
NAMES = {'foundation': 'f0' * 20, 'assets': 'a5' * 32, 'fixture': 'f1' * 32}


def canvas(colour=PANEL, width=W, height=H):
    return [[colour] * width for _ in range(height)]


def paint(grid, box, colour):
    x, y, w, h = box
    for row in grid[y:y + h]:
        row[x:x + w] = [colour] * w
    return grid


def frame(grid):
    return screens.Frame(len(grid[0]), len(grid),
                         b''.join(struct.pack(f'>{len(row)}H', *row) for row in grid))


def picture(grid):
    return look.Picture(frame(grid))


# A grid of three rows of three keys, 20 x 12 with gaps of 4, and 4 pixels
# of its box at each side.  Each key holds a label 6 x 4 in its middle.
GRID_BOX = (6, 6, 76, 52)


def grid_cells():
    return [[(10 + 24 * across, 10 + 16 * down, 20, 12) for across in range(3)]
            for down in range(3)]


def middle(cell, size=(6, 4)):
    return (cell[0] + (cell[2] - size[0]) // 2, cell[1] + (cell[3] - size[1]) // 2, *size)


def keys(cells, label=middle, ink=INK, ground=PANEL):
    grid = canvas(ground)
    for row in cells:
        for cell in row:
            paint(grid, cell, KEY)
            if label is not None and label(cell) is not None:
                paint(grid, label(cell), ink)
    return picture(grid)


def grid(*rules, **more):
    return look.Grid('keys', more.pop('box', GRID_BOX), {PANEL}, more.pop('shape', (3, 3, 3)),
                     rules or look.Grid.RULES, flat=True, **more)


# A list of five rows 28 apart in two groups: an icon 24 x 24 three pixels
# from the left of its box, and a label 40 x 12 whose middle is the icon's.
ROWS_BOX = (10, 4, 90, 150)


def list_rows():
    tops = (6, 34, 62, 96, 124)
    return [((13, top, 24, 24), (46, top + 6, 40, 12)) for top in tops]


def menu(rows, rule=((10, 91, 90, 2),), ink=INK):
    grid = canvas(PANEL, 120, 160)
    for icon, label in rows:
        paint(grid, icon, 0xfe40)
        if label is not None:
            paint(grid, label, ink)
    for box in rule:
        paint(grid, box, 0x8410)
    return picture(grid)


def rows(*rules, **more):
    return look.Rows('menu', ROWS_BOX, {PANEL}, more.pop('count', 5),
                     rules or look.Rows.RULES, **more)


class ColourTests(unittest.TestCase):
    def test_contrast_of_white_and_black_is_21(self):
        self.assertAlmostEqual(21.0, look.contrast(0xffff, 0x0000), places=9)
        self.assertAlmostEqual(21.0, look.contrast(0x0000, 0xffff), places=9)

    def test_contrast_of_a_colour_with_itself_is_1(self):
        self.assertEqual(1.0, look.contrast(PANEL, PANEL))

    def test_luminance_weighs_the_three_channels(self):
        self.assertAlmostEqual(0.2126, look.luminance(0xf800), places=9)
        self.assertAlmostEqual(0.7152, look.luminance(0x07e0), places=9)
        self.assertAlmostEqual(0.0722, look.luminance(0x001f), places=9)
        self.assertAlmostEqual(2.148936, look.contrast(0xf800, 0x001f), places=5)

    def test_greys_against_white_and_the_panel(self):
        for colour, on_white, on_panel in ((GREY, 4.1488, 3.0214), (UNDER, 4.4942, 3.2729),
                                           (OVER, 4.6449, 3.3827), (0x6b6d, 5.2175, 3.7997)):
            with self.subTest(colour=hex(colour)):
                self.assertAlmostEqual(on_white, look.contrast(colour, 0xffff), places=4)
                self.assertAlmostEqual(on_panel, look.contrast(colour, PANEL), places=4)

    def test_dark_channel_is_on_the_linear_part(self):
        # 0x0841 is 8, 8, 8 of 255: under the knee of the transfer curve.
        self.assertAlmostEqual(8 / 255 / 12.92, look.luminance(0x0841), places=9)


class PictureTests(unittest.TestCase):
    def test_rows_are_the_values_of_the_frame(self):
        grid = canvas(PANEL, 4, 3)
        grid[1][2], grid[2][3] = 0x1234, 0xabcd
        shown = picture(grid)
        self.assertEqual((PANEL, PANEL, 0x1234, PANEL), shown.row(1))
        self.assertEqual([(0x1234, PANEL), (PANEL, 0xabcd)], shown.block((2, 1, 2, 2)))

    def test_box_outside_the_picture_is_refused(self):
        shown = picture(canvas(PANEL, 4, 3))
        for box in ((-1, 0, 2, 2), (0, -1, 2, 2), (3, 0, 2, 2), (0, 2, 2, 2), (0, 0, 0, 2),
                    (0, 0, 2, 0)):
            with self.subTest(box=box), self.assertRaisesRegex(
                    ValueError, r'^\[.*\] is not inside 4 x 3$'):
                shown.block(box)
        self.assertEqual(3, len(shown.block((0, 0, 4, 3))))
        self.assertEqual([(PANEL,)], shown.block((3, 2, 1, 1)))


class MeasureTests(unittest.TestCase):
    def test_runs_along_each_axis(self):
        grid = canvas()
        paint(grid, (10, 20, 5, 3), KEY)
        paint(grid, (30, 40, 2, 7), INK)
        shown = picture(grid)
        self.assertEqual([(10, 5), (30, 2)], look.runs(shown, (0, 0, W, H), 'x', {PANEL}))
        self.assertEqual([(20, 3), (40, 7)], look.runs(shown, (0, 0, W, H), 'y', {PANEL}))

    def test_runs_are_of_the_box_alone(self):
        grid = canvas()
        paint(grid, (10, 20, 5, 3), KEY)
        paint(grid, (30, 40, 2, 7), INK)
        shown = picture(grid)
        self.assertEqual([(12, 3)], look.runs(shown, (12, 0, 10, 30), 'x', {PANEL}))
        self.assertEqual([(21, 2)], look.runs(shown, (0, 21, 20, 10), 'y', {PANEL}))
        self.assertEqual([], look.runs(shown, (50, 50, 10, 10), 'x', {PANEL}))

    def test_run_that_reaches_the_end_of_the_box_is_closed(self):
        shown = picture(paint(canvas(), (10, 20, 5, 3), KEY))
        self.assertEqual([(10, 2)], look.runs(shown, (0, 0, 12, H), 'x', {PANEL}))

    def test_each_colour_of_the_ground_separates(self):
        grid = paint(canvas(), (10, 20, 5, 3), KEY)
        paint(grid, (12, 0, 1, H), 0x8410)
        self.assertEqual([(10, 2), (13, 2)],
                         look.runs(picture(grid), (0, 20, W, 3), 'x', {PANEL, 0x8410}))

    def test_cells_have_no_ground_at_an_edge(self):
        grid = canvas()
        paint(grid, (10, 10, 20, 12), KEY)
        paint(grid, (40, 12, 10, 8), KEY)
        paint(grid, (10, 30, 20, 12), KEY)
        self.assertEqual([[(10, 10, 20, 12), (40, 12, 10, 8)], [(10, 30, 20, 12)]],
                         look.cells(picture(grid), (0, 0, W, H), {PANEL}))

    def test_drawn_on_a_flat_fill_is_each_other_colour(self):
        grid = paint(canvas(), (10, 10, 30, 20), KEY)
        paint(grid, (20, 14, 6, 4), GREY)
        grid[25][12] = 0xf7be
        found = look.drawn(picture(grid), (10, 10, 30, 20), flat=True)
        self.assertEqual((12, 14, 14, 12), found['box'])
        self.assertEqual((10, 10, 30, 20), found['within'])
        self.assertEqual((KEY, GREY), (found['fill'], found['colour']))
        self.assertAlmostEqual(4.1488, found['contrast'], places=4)

    def test_drawn_on_a_gradient_needs_the_contrast_of_drawn(self):
        # 0xce79 has 1.138 against the panel and 0xb596 1.52.
        grid = paint(canvas(), (20, 14, 6, 4), INK)
        grid[25][12] = 0xce79
        self.assertEqual((20, 14, 6, 4), look.drawn(picture(grid), (10, 10, 30, 20))['box'])
        grid[25][12] = 0xb596
        self.assertEqual((12, 14, 14, 12), look.drawn(picture(grid), (10, 10, 30, 20))['box'])

    def test_drawn_colour_is_the_one_with_the_most_contrast(self):
        grid = paint(canvas(KEY), (20, 14, 6, 4), GREY)
        paint(grid, (22, 15, 2, 2), INK)
        paint(grid, (24, 15, 1, 1), UNDER)
        found = look.drawn(picture(grid), (10, 10, 30, 20))
        self.assertEqual(INK, found['colour'])
        self.assertAlmostEqual(21.0, found['contrast'], places=9)

    def test_inset_leaves_the_border_of_the_box_unread(self):
        grid = paint(canvas(), (10, 10, 30, 20), KEY)
        paint(grid, (12, 12, 26, 16), PANEL)
        paint(grid, (20, 16, 6, 4), INK)
        found = look.drawn(picture(grid), (10, 10, 30, 20), inset=2)
        self.assertEqual((20, 16, 6, 4), found['box'])
        self.assertEqual((12, 12, 26, 16), found['within'])
        self.assertEqual((10, 10, 30, 20),
                         look.drawn(picture(grid), (10, 10, 30, 20), flat=True)['box'])

    def test_bounds_are_of_the_drawn_pixels_wherever_they_lie(self):
        # Further right than the box is high, and in its first column alone.
        shown = picture(paint(canvas(), (60, 14, 6, 4), INK))
        self.assertEqual((60, 14, 6, 4), look.drawn(shown, (10, 10, 70, 20))['box'])
        shown = picture(paint(canvas(), (10, 14, 1, 4), INK))
        self.assertEqual((10, 14, 1, 4), look.drawn(shown, (10, 10, 70, 20))['box'])
        shown = picture(paint(canvas(), (30, 10, 4, 1), INK))
        self.assertEqual((30, 10, 4, 1), look.drawn(shown, (10, 10, 70, 20))['box'])

    def test_nothing_drawn_is_none(self):
        self.assertIsNone(look.drawn(picture(canvas()), (10, 10, 30, 20)))
        self.assertIsNone(look.drawn(picture(canvas()), (10, 10, 30, 20), flat=True))

    def test_margins_are_left_top_right_and_bottom(self):
        self.assertEqual((2, 3, 14, 7), look.margins((12, 13, 4, 5), (10, 10, 20, 15)))


class GridTests(unittest.TestCase):
    def test_regular_grid_breaks_no_rule(self):
        self.assertEqual(('3 rows of 3 cells', []), grid().judge(keys(grid_cells())))

    def test_rows_of_other_lengths_are_named(self):
        cells = grid_cells()
        cells[2] = cells[2][:2]
        self.assertEqual(('3 rows of 2 to 3 cells', []),
                         grid('gaps', shape=(3, 3, 2)).judge(keys(cells)))

    def test_other_count_of_cells_is_not_the_figure(self):
        cells = grid_cells()
        cells[1] = cells[1][:2]
        self.assertEqual((None, ['rows of [3, 2, 3] cells in 76 x 52 at 6,6, and [3, 3, 3] '
                                 'declared']), grid().judge(keys(cells)))

    def test_gaps_in_a_row_may_differ_by_a_pixel(self):
        cells = grid_cells()
        cells[1][1] = (34, 26, 21, 12)
        self.assertEqual([], grid('gaps').judge(keys(cells))[1])
        cells[0][1] = (36, 10, 20, 12)
        self.assertEqual(['the gaps between cells of a row are 2 to 6 px'],
                         grid('gaps').judge(keys(cells))[1])

    def test_gaps_between_rows_may_differ_by_a_pixel(self):
        cells = [[(x, y + 1 if y == 42 else y, w, h) for x, y, w, h in row]
                 for row in grid_cells()]
        self.assertEqual([], grid('gaps').judge(keys(cells))[1])
        cells = [[(x, y + 2 if y == 42 else y, w, h) for x, y, w, h in row]
                 for row in grid_cells()]
        self.assertEqual(['the gaps between rows are 4 to 6 px'],
                         grid('gaps').judge(keys(cells))[1])

    def test_gap_between_rows_is_from_the_lowest_cell_above(self):
        cells = grid_cells()
        cells[0][2] = (58, 10, 20, 14)
        self.assertEqual(['the gaps between rows are 2 to 4 px'],
                         grid('gaps').judge(keys(cells))[1])

    def test_cells_of_a_row_have_one_top_and_one_height(self):
        cells = grid_cells()
        cells[1][2] = (58, 27, 20, 12)
        self.assertEqual(['row 2 has tops at 26 to 27 and heights of 12 px'],
                         grid('level').judge(keys(cells))[1])
        cells[1][2] = (58, 26, 20, 13)
        self.assertEqual(['row 2 has tops at 26 and heights of 12 to 13 px'],
                         grid('level').judge(keys(cells))[1])

    def test_widths_may_differ_by_a_pixel(self):
        cells = grid_cells()
        cells[2][2] = (58, 42, 21, 12)
        self.assertEqual([], grid('widths').judge(keys(cells))[1])
        cells[2][2] = (58, 42, 22, 12)
        self.assertEqual(['the cells are 20 to 22 px wide'],
                         grid('widths').judge(keys(cells))[1])

    def test_heights_may_differ_by_a_pixel(self):
        cells = grid_cells()
        cells[2] = [(x, y, w, 13) for x, y, w, _h in cells[2]]
        self.assertEqual([], grid('heights').judge(keys(cells))[1])
        cells[2] = [(x, y, w, 14) for x, y, w, _h in cells[2]]
        self.assertEqual(['the cells are 12 to 14 px high'],
                         grid('heights').judge(keys(cells))[1])

    def test_margins_of_the_rows_may_differ_by_a_pixel(self):
        shown = keys(grid_cells())
        self.assertEqual([], grid('margins', box=(6, 6, 77, 52)).judge(shown)[1])
        self.assertEqual(['4 px to the left of the rows and 6 px to their right'],
                         grid('margins', box=(6, 6, 78, 52)).judge(shown)[1])
        self.assertEqual(['6 px to the left of the rows and 4 px to their right'],
                         grid('margins', box=(4, 6, 78, 52)).judge(shown)[1])

    def test_margins_are_of_the_widest_row(self):
        cells = grid_cells()
        cells[1] = [(12, 26, 18, 12), *cells[1][1:]]
        self.assertEqual([], grid('margins').judge(keys(cells))[1])

    def test_margins_are_across_and_to_the_end_of_the_last_cell(self):
        # Rows 9 lower than the grid is from the left, with a wider last cell.
        cells = [[(x, y + 9, 26 if x == 58 else w, h) for x, y, w, h in row]
                 for row in grid_cells()]
        self.assertEqual([], grid('margins', box=(6, 15, 82, 52)).judge(keys(cells))[1])

    def test_fill_of_a_cell_is_a_gradient_unless_flat(self):
        # 0xce79 has 1.138 against the key's fill 0xdedb: a band, not a drawing.
        def shaded(flat):
            cells = grid_cells()
            grid_ = canvas(0x8410)
            for row in cells:
                for cell in row:
                    paint(grid_, cell, PANEL)
                    paint(grid_, (cell[0], cell[1], cell[2], 2), 0xce79)
                    paint(grid_, middle(cell), INK)
            return look.Grid('keys', GRID_BOX, {0x8410}, (3, 3, 3), ('clear',),
                             **flat).judge(picture(grid_))[1]
        self.assertEqual([], shaded({}))
        self.assertEqual(9, len(shaded({'flat': True})))

    def test_cell_with_nothing_drawn_is_named(self):
        shown = keys(grid_cells(), lambda cell: None if cell[:2] == (34, 26) else middle(cell))
        self.assertEqual(['cell 2 of row 2, 20 x 12 at 34,26, has nothing drawn in it'],
                         grid('labels').judge(shown)[1])
        self.assertEqual([], grid('centred', 'clear', 'contrast').judge(shown)[1])

    def test_blank_cell_holds_nothing(self):
        shown = keys(grid_cells(), lambda cell: None if cell[:2] == (34, 26) else middle(cell))
        self.assertEqual([], grid(blank={(2, 2)}).judge(shown)[1])
        self.assertEqual(['cell 2 of row 2, 20 x 12 at 34,26, has something drawn in it'],
                         grid('labels', 'centred', blank={(2, 2)}).judge(
                             keys(grid_cells(), lambda cell: (cell[0], cell[1] + 4, 6, 4)
                                  if cell[:2] == (34, 26) else middle(cell)))[1])

    def test_label_may_be_a_pixel_off_the_middle(self):
        def label(off):
            return lambda cell: ((cell[0] + 7 + off, cell[1] + 4, 6, 4)
                                 if cell[:2] == (58, 10) else middle(cell))
        self.assertEqual([], grid('centred').judge(keys(grid_cells(), label(1)))[1])
        self.assertEqual([], grid('centred').judge(keys(grid_cells(), label(-1)))[1])
        self.assertEqual(['cell 3 of row 1 has 9 px to its left and 5 px to its right'],
                         grid('centred').judge(keys(grid_cells(), label(2)))[1])

    def test_label_of_an_odd_width_may_differ_by_two_pixels(self):
        def label(left):
            return lambda cell: ((cell[0] + left, cell[1] + 4, 7, 4)
                                 if cell[:2] == (10, 42) else middle(cell))
        self.assertEqual([], grid('centred').judge(keys(grid_cells(), label(6)))[1])
        self.assertEqual(['cell 1 of row 3 has 5 px to its left and 8 px to its right'],
                         grid('centred').judge(keys(grid_cells(), label(5)))[1])
        self.assertEqual(['cell 1 of row 3 has 8 px to its left and 5 px to its right'],
                         grid('centred').judge(keys(grid_cells(), label(8)))[1])

    def test_label_at_the_edge_of_its_cell_is_not_clear(self):
        def label(box):
            return lambda cell: (_from(cell, box) if cell[:2] == (34, 42) else middle(cell))
        for box, sides in (((0, 4, 6, 4), 'left'), ((14, 4, 6, 4), 'right'),
                           ((7, 0, 6, 4), 'top'), ((7, 8, 6, 4), 'bottom'),
                           ((0, 0, 6, 4), 'left and top')):
            with self.subTest(sides=sides):
                self.assertEqual([f'cell 2 of row 3 reaches the {sides} of 20 x 12 at 34,42'],
                                 grid('clear').judge(keys(grid_cells(), label(box)))[1])
        for box in ((1, 4, 6, 4), (13, 4, 6, 4), (7, 1, 6, 4), (7, 7, 6, 4)):
            with self.subTest(box=box):
                self.assertEqual([], grid('clear').judge(keys(grid_cells(), label(box)))[1])

    def test_clearance_is_from_the_border_of_the_cell(self):
        def label(left):
            return lambda cell: (cell[0] + left, cell[1] + 4, 6, 4)
        self.assertEqual([], grid('clear', inset=2, shape=(3, 3, 3)).judge(
            keys(grid_cells(), label(3)))[1])
        broken = grid('clear', inset=2).judge(keys(grid_cells(), label(2)))[1]
        self.assertEqual(9, len(broken))
        self.assertEqual('cell 1 of row 1 reaches the left of 16 x 8 at 12,12', broken[0])

    def test_label_under_the_contrast_of_text_is_faint(self):
        self.assertEqual([], grid('contrast').judge(keys(grid_cells(), ink=OVER))[1])
        broken = grid('contrast').judge(keys(grid_cells(), ink=UNDER))[1]
        self.assertEqual(9, len(broken))
        self.assertEqual('cell 1 of row 1 has a contrast of 4.49 against its ground, under 4.5',
                         broken[0])

    def test_cut_cell_at_the_right_edge_is_not_measured(self):
        cells = [[*row, (82, row[0][1], 10, 12)] for row in grid_cells()]
        shown = keys(cells, lambda cell: None if cell[0] == 82 else middle(cell))
        cut = grid(box=(6, 6, 86, 52), cut=True, shape=(3, 3, 3))
        self.assertEqual(('3 rows of 3 cells', []),
                         look.Grid('keys', (6, 6, 86, 52), {PANEL}, (3, 3, 3),
                                   ('gaps', 'level', 'widths', 'heights', 'labels', 'centred',
                                    'clear', 'contrast'), flat=True, cut=True).judge(shown))
        self.assertEqual([[(10, 10, 20, 12), (34, 10, 20, 12), (58, 10, 20, 12)]],
                         cut.measure(shown)[0][:1])

    def test_row_that_ends_before_the_cut_edge_is_not_the_figure(self):
        cells = [[*row, (82, row[0][1], 10, 12)] for row in grid_cells()]
        cells[1] = cells[1][:3]
        self.assertEqual((None, ['a row ends before the right edge of 86 x 52 at 6,6']),
                         grid(box=(6, 6, 86, 52), cut=True).judge(keys(cells)))

    def test_unknown_rule_is_refused(self):
        with self.assertRaisesRegex(ValueError, '^keys: no rule wide, even$'):
            look.Grid('keys', GRID_BOX, {PANEL}, (3,), ('gaps', 'wide', 'even'))


def _from(corner, box):
    return (corner[0] + box[0], corner[1] + box[1], box[2], box[3])


class RowsTests(unittest.TestCase):
    def test_regular_list_breaks_no_rule(self):
        self.assertEqual(('5 rows in 2 groups', []), rows().judge(menu(list_rows())))

    def test_rows_are_an_icon_and_the_whole_label(self):
        listed = list_rows()
        shown = menu(listed)
        # A label of two words: a gap of the ground inside it.
        grid = [list(shown.row(y)) for y in range(160)]
        paint(grid, (60, 40, 5, 12), PANEL)
        measured, _reason = rows().measure(picture(grid))
        self.assertEqual([3, 2], [len(group) for group in measured])
        self.assertEqual(((13, 34, 24, 24), (46, 40, 40, 12)), measured[0][1])

    def test_other_count_of_rows_is_not_the_figure(self):
        self.assertEqual((None, ['5 rows in 90 x 150 at 10,4, and 6 declared']),
                         rows(count=6).judge(menu(list_rows())))

    def test_row_without_a_label_is_not_the_figure(self):
        listed = list_rows()
        listed[3] = (listed[3][0], None)
        self.assertEqual((None, ['the row at 96 of 90 x 150 at 10,4 is not an icon and a label']),
                         rows().judge(menu(listed)))

    def test_separator_is_as_high_as_the_rule_at_most(self):
        shown = menu(list_rows(), rule=((10, 90, 90, 3),))
        self.assertEqual((None, ['the row at 90 of 90 x 150 at 10,4 is not an icon and a label']),
                         rows().judge(shown))
        self.assertEqual(('5 rows in 2 groups', []), rows(rule=3).judge(shown))

    def test_labels_of_a_group_lie_one_distance_apart(self):
        listed = list_rows()
        listed[1] = (listed[1][0], (46, 41, 40, 12))
        self.assertEqual([], rows('pitch').judge(menu(listed))[1])
        listed[1] = (listed[1][0], (46, 42, 40, 12))
        self.assertEqual(['the labels of neighbouring rows are 26 to 30 px apart'],
                         rows('pitch').judge(menu(listed))[1])
        listed = list_rows()
        listed[0] = (listed[0][0], (46, 14, 40, 12))
        self.assertEqual([], rows('pitch').judge(menu(listed))[1])
        listed[0] = (listed[0][0], (46, 15, 40, 12))
        self.assertEqual(['the labels of neighbouring rows are 25 to 28 px apart'],
                         rows('pitch').judge(menu(listed))[1])

    def test_pitch_is_not_across_a_separator(self):
        listed = list_rows()
        listed[3:] = [((13, top, 24, 24), (46, top + 6, 40, 12)) for top in (99, 127)]
        self.assertEqual([], rows('pitch').judge(menu(listed))[1])

    def test_icons_have_one_axis(self):
        listed = list_rows()
        listed[2] = ((14, 62, 24, 24), listed[2][1])
        self.assertEqual([], rows('icons').judge(menu(listed))[1])
        listed[2] = ((15, 62, 24, 24), listed[2][1])
        self.assertEqual(['the icons are centred on columns 25 to 27'],
                         rows('icons').judge(menu(listed))[1])

    def test_narrow_icon_on_the_axis_is_in_line(self):
        listed = list_rows()
        listed[2] = ((14, 64, 22, 20), listed[2][1])
        self.assertEqual([], rows('icons').judge(menu(listed))[1])
        listed[2] = ((14, 62, 23, 24), listed[2][1])
        self.assertEqual([], rows('icons').judge(menu(listed))[1])
        listed[2] = ((15, 62, 23, 24), listed[2][1])
        self.assertEqual(['the icons are centred on columns 25 to 26.5'],
                         rows('icons').judge(menu(listed))[1])

    def test_icon_over_its_size_is_named(self):
        listed = list_rows()
        listed[4] = ((12, 124, 26, 24), listed[4][1])
        self.assertEqual(['the icon of row 5 is 26 x 24, over 24 x 24'],
                         rows('icons').judge(menu(listed))[1])
        self.assertEqual([], rows('icons', icon=(26, 24)).judge(menu(listed))[1])
        listed[4] = ((13, 123, 24, 25), (46, 130, 40, 12))
        self.assertEqual(['the icon of row 5 is 24 x 25, over 24 x 24'],
                         rows('icons').judge(menu(listed))[1])
        self.assertEqual([], rows('icons', icon=(24, 25)).judge(menu(listed))[1])
        self.assertEqual(['the icon of row 5 is 24 x 25, over 25 x 24'],
                         rows('icons', icon=(25, 24)).judge(menu(listed))[1])

    def test_labels_start_at_one_column(self):
        listed = list_rows()
        listed[0] = (listed[0][0], (47, 12, 40, 12))
        self.assertEqual([], rows('labels').judge(menu(listed))[1])
        listed[0] = (listed[0][0], (48, 12, 40, 12))
        self.assertEqual(['the labels start at columns 46 to 48'],
                         rows('labels').judge(menu(listed))[1])

    def test_label_lies_beside_the_middle_of_its_icon(self):
        listed = list_rows()
        listed[1] = (listed[1][0], (46, 42, 40, 12))
        self.assertEqual([], rows('beside').judge(menu(listed))[1])
        listed[1] = (listed[1][0], (46, 43, 40, 12))
        self.assertEqual(['the label of row 2 has its middle 3 px below the middle of its icon'],
                         rows('beside').judge(menu(listed))[1])
        listed[1] = (listed[1][0], (46, 37, 40, 13))
        self.assertEqual(['the label of row 2 has its middle 2.5 px above the middle of its '
                          'icon'], rows('beside').judge(menu(listed))[1])
        self.assertEqual([], rows('beside', beside=3).judge(menu(listed))[1])
        listed[1] = (listed[1][0], (46, 41, 40, 12))
        self.assertEqual(['the label of row 2 has its middle 1 px below the middle of its icon'],
                         rows('beside', beside=0).judge(menu(listed))[1])

    def test_label_leaves_what_the_icons_leave(self):
        listed = list_rows()
        listed[2] = (listed[2][0], (46, 68, 51, 12))
        self.assertEqual([], rows('clear').judge(menu(listed))[1])
        listed[2] = (listed[2][0], (46, 68, 52, 12))
        self.assertEqual(['the label of row 3 leaves 2 px to its right and the icons 3 px to '
                          'their left'], rows('clear').judge(menu(listed))[1])

    def test_label_under_the_contrast_of_text_is_faint(self):
        # 4.682 and 4.4938 against the panel.
        self.assertEqual([], rows('contrast').judge(menu(list_rows(), ink=0x6acd))[1])
        broken = rows('contrast').judge(menu(list_rows(), ink=0x6aed))[1]
        self.assertEqual(5, len(broken))
        self.assertEqual('the label of row 1 has a contrast of 4.49 against its ground, under '
                         '4.5', broken[0])

    def test_contrast_is_against_the_ground_of_the_list(self):
        # A label of one colour, with none of the ground inside its bounds.
        listed = list_rows()
        self.assertEqual([], rows('contrast').judge(menu(listed))[1])
        self.assertEqual(5, len(rows('contrast').judge(menu(listed, ink=KEY))[1]))

    def test_unknown_rule_is_refused(self):
        with self.assertRaisesRegex(ValueError, 'menu: no rule gaps'):
            look.Rows('menu', ROWS_BOX, {PANEL}, 5, ('pitch', 'gaps'))


class TextTests(unittest.TestCase):
    BOX = (10, 10, 60, 20)

    def text(self, box, ink=INK, ground=KEY):
        return picture(paint(paint(canvas(), self.BOX, ground), box, ink))

    def judged(self, box, *rules, **more):
        return look.Text('line', self.BOX, rules or look.Text.RULES, **more).judge(
            self.text(box, more.pop('ink', INK)))

    def test_centred_line_breaks_no_rule(self):
        self.assertEqual(('30 x 10 at 25,15, contrast 21.00', []), self.judged((25, 15, 30, 10)))

    def test_nothing_drawn_is_not_the_figure(self):
        self.assertEqual((None, ['nothing is drawn in 60 x 20 at 10,10']),
                         look.Text('line', self.BOX, look.Text.RULES).judge(
                             picture(paint(canvas(), self.BOX, KEY))))

    def test_margins_may_differ_by_two_pixels(self):
        self.assertEqual([], self.judged((26, 15, 30, 10), 'centred')[1])
        self.assertEqual(['it has 17 px to its left and 14 px to its right'],
                         self.judged((27, 15, 29, 10), 'centred')[1])
        self.assertEqual(['it has 14 px to its left and 17 px to its right'],
                         self.judged((24, 15, 29, 10), 'centred')[1])

    def test_clearance_is_of_the_named_sides(self):
        self.assertEqual(['it reaches the bottom of 60 x 20 at 10,10'],
                         self.judged((25, 20, 30, 10), 'clear')[1])
        self.assertEqual([], self.judged((25, 20, 30, 10), 'clear', sides='ltr')[1])
        self.assertEqual(['it reaches the left and right of 60 x 20 at 10,10'],
                         self.judged((10, 15, 60, 4), 'clear')[1])
        self.assertEqual([], self.judged((10, 15, 60, 4), 'clear', sides='tb')[1])
        self.assertEqual(['it reaches the top of 60 x 20 at 10,10'],
                         self.judged((25, 10, 30, 10), 'clear', sides='tb')[1])

    def test_label_keeps_its_gap_from_the_named_sides(self):
        self.assertEqual([], self.judged((25, 15, 42, 10), 'clear', sides='r', gap=3)[1])
        self.assertEqual(['it keeps 2 px from the right of 60 x 20 at 10,10, under 3'],
                         self.judged((25, 15, 43, 10), 'clear', sides='r', gap=3)[1])
        self.assertEqual(['it keeps 1 px from the right of 60 x 20 at 10,10, under 3'],
                         self.judged((25, 15, 44, 10), 'clear', sides='r', gap=3)[1])
        self.assertEqual([], self.judged((25, 15, 44, 10), 'clear', sides='r')[1])
        self.assertEqual(['it reaches the right of 60 x 20 at 10,10'],
                         self.judged((25, 15, 45, 10), 'clear', sides='r', gap=3)[1])
        self.assertEqual([], self.judged((12, 15, 30, 10), 'clear', sides='r', gap=3)[1])
        self.assertEqual(['it keeps 2 px from the left of 60 x 20 at 10,10, under 3',
                          'it keeps 2 px from the top of 60 x 20 at 10,10, under 3'],
                         self.judged((12, 12, 30, 10), 'clear', gap=3)[1])

    def test_text_under_the_contrast_of_text_is_faint(self):
        shown = self.text((25, 15, 30, 10), UNDER)
        self.assertEqual(('30 x 10 at 25,15, contrast 4.49',
                          ['it has a contrast of 4.49 against its ground, under 4.5']),
                         look.Text('line', self.BOX, ('contrast',)).judge(shown))
        self.assertEqual([], look.Text('line', self.BOX, ('contrast',)).judge(
            self.text((25, 15, 30, 10), OVER))[1])

    def test_text_at_the_contrast_of_text_is_not_faint(self):
        with mock.patch.object(look, 'TEXT_CONTRAST', look.contrast(UNDER, KEY)):
            self.assertEqual([], look.Text('line', self.BOX, ('contrast',)).judge(
                self.text((25, 15, 30, 10), UNDER))[1])
            self.assertEqual(1, len(look.Text('line', self.BOX, ('contrast',)).judge(
                self.text((25, 15, 30, 10), GREY))[1]))

    def test_text_under_the_cap_height_of_the_small_face_is_named(self):
        self.assertEqual([], self.judged((25, 15, 30, 10), 'size')[1])
        self.assertEqual(['it is 9 px high, under the 10 px of the smallest face'],
                         self.judged((25, 15, 30, 9), 'size')[1])

    def test_inset_and_flat_are_those_of_drawn(self):
        grid = paint(paint(canvas(), self.BOX, 0x8410), (12, 12, 56, 16), KEY)
        paint(grid, (25, 15, 30, 10), 0xf7be)
        self.assertEqual((None, ['nothing is drawn in 60 x 20 at 10,10']),
                         look.Text('line', self.BOX, ('clear',), inset=2).judge(picture(grid)))
        self.assertEqual(('30 x 10 at 25,15, contrast 1.07', []),
                         look.Text('line', self.BOX, ('clear',), inset=2, flat=True).judge(
                             picture(grid)))

    def test_unknown_rule_is_refused(self):
        with self.assertRaisesRegex(ValueError, 'line: no rule gaps'):
            look.Text('line', self.BOX, ('gaps',))


class StackTests(unittest.TestCase):
    BOX = (10, 10, 60, 60)

    def parts(self, *boxes):
        grid = canvas()
        for box in boxes:
            paint(grid, box, KEY)
        return picture(grid)

    def test_parts_on_one_axis_break_no_rule(self):
        shown = self.parts((24, 14, 32, 30), (20, 50, 40, 12))
        self.assertEqual(('2 parts', []), look.Stack('icon', self.BOX, 2,
                                                     look.Stack.RULES).judge(shown))
        self.assertEqual([(24, 14, 32, 30), (20, 50, 40, 12)],
                         look.Stack('icon', self.BOX, 2, ('axis',)).measure(shown)[0])

    def test_part_is_from_its_first_to_its_last_column(self):
        shown = self.parts((24, 14, 10, 30), (46, 14, 10, 30), (20, 50, 40, 12))
        self.assertEqual([(24, 14, 32, 30), (20, 50, 40, 12)],
                         look.Stack('icon', self.BOX, 2, ('axis',)).measure(shown)[0])

    def test_other_count_of_parts_is_not_the_figure(self):
        shown = self.parts((24, 14, 32, 30), (20, 50, 40, 12))
        self.assertEqual((None, ['2 parts in 60 x 60 at 10,10, and 3 declared']),
                         look.Stack('icon', self.BOX, 3, look.Stack.RULES).judge(shown))

    def test_middles_may_differ_by_a_pixel(self):
        self.assertEqual([], look.Stack('icon', self.BOX, 2, ('axis',)).judge(
            self.parts((25, 14, 32, 30), (20, 50, 40, 12)))[1])
        self.assertEqual(['the parts are centred on columns 40 to 41.5'],
                         look.Stack('icon', self.BOX, 2, ('axis',)).judge(
                             self.parts((25, 14, 33, 30), (20, 50, 40, 12)))[1])

    def test_each_part_is_centred_in_the_box(self):
        self.assertEqual([], look.Stack('icon', self.BOX, 2, ('centred',)).judge(
            self.parts((25, 14, 32, 30), (19, 50, 40, 12)))[1])
        self.assertEqual(['part 2 has 8 px to its left and 11 px to its right'],
                         look.Stack('icon', self.BOX, 2, ('centred',)).judge(
                             self.parts((24, 14, 32, 30), (18, 50, 41, 12)))[1])

    def test_unknown_rule_is_refused(self):
        with self.assertRaisesRegex(ValueError, 'icon: no rule clear'):
            look.Stack('icon', self.BOX, 2, ('clear',))


def reference(directory, state, grid, masks=()):
    """Write the reference of ``state`` under ``directory`` as promote() does."""
    shown = frame(grid)
    with tempfile.TemporaryDirectory() as out:
        states.propose(state, shown, screens.reference(shown, [list(mask) for mask in masks],
                                                       NAMES), Path(out))
        states.promote(out, directory, [state])


TEXT = look.Text('the line', (10, 10, 60, 20), ('contrast',))
STATES = [key for key, _label in look.CATEGORIES[1:]]
SIX = STATES[:6]
# The states each board has figures for: the P4X every one, the EK-RA8P1
# and the S31 Korvo-1 those tikusurface-screens captures there.
S31 = 'esp32s31_korvo1'
BOARD_STATES = {'p4x_function_ev': STATES,
                'ra8p1': [state for state in STATES if state in states.checks('ra8p1')],
                S31: [state for state in STATES if state in states.checks(S31)]}


class JudgeTests(unittest.TestCase):
    def grid(self, ink=INK):
        return paint(paint(canvas(), (10, 10, 60, 20), KEY), (25, 15, 30, 10), ink)

    def test_each_figure_has_a_row(self):
        other = look.Text('the other', (10, 40, 60, 20), ('contrast',))
        self.assertEqual(
            [{'name': 'the line', 'measured': '30 x 10 at 25,15, contrast 4.15',
              'broken': ['it has a contrast of 4.15 against its ground, under 4.5']},
             {'name': 'the other', 'measured': None,
              'broken': ['nothing is drawn in 60 x 20 at 10,40']}],
            look.judge((TEXT, other), picture(self.grid(GREY)), []))

    def test_figure_that_meets_a_left_out_rectangle_is_not_measured(self):
        shown = picture(self.grid())
        for mask in ([69, 29, 5, 5], [0, 0, 11, 11], [20, 15, 2, 2], [0, 12, W, 1]):
            with self.subTest(mask=mask):
                self.assertEqual(
                    [{'name': 'the line', 'measured': None,
                      'broken': [f'its place 60 x 20 at 10,10 meets the left-out {mask}']}],
                    look.judge((TEXT,), shown, [[90, 80, 5, 5], mask]))
        for mask in ([70, 10, 5, 20], [10, 30, 60, 5], [0, 10, 10, 20], [10, 0, 60, 10]):
            with self.subTest(mask=mask):
                self.assertEqual([], look.judge((TEXT,), shown, [mask])[0]['broken'])

    def test_sentences_are_of_the_figures_with_a_broken_rule(self):
        self.assertEqual(['a: one; two', 'c: three'], look.sentences([
            {'name': 'a', 'measured': 'm', 'broken': ['one', 'two']},
            {'name': 'b', 'measured': 'm', 'broken': []},
            {'name': 'c', 'measured': None, 'broken': ['three']}]))

    def test_table_has_a_row_for_each_figure_of_a_judged_state(self):
        self.assertEqual(
            '| State | Figure | Measured | Broken rules |\n|---|---|---|---:|\n'
            '| menu | a | m | 2 |\n| menu | b | not found | 1 |\n| news | c | n | 0 |',
            look.render([
                {'key': 'references', 'status': 'passed', 'detail': '2 pictures'},
                {'key': 'menu', 'status': 'failed', 'detail': [
                    {'name': 'a', 'measured': 'm', 'broken': ['one', 'two']},
                    {'name': 'b', 'measured': None, 'broken': ['three']}]},
                {'key': 'radar', 'status': 'blocked', 'detail': 'no picture'},
                {'key': 'news', 'status': 'passed', 'detail': [
                    {'name': 'c', 'measured': 'n', 'broken': []}]}]))


class RunTests(unittest.TestCase):
    def setUp(self):
        self.held = tempfile.TemporaryDirectory()
        self.addCleanup(self.held.cleanup)
        self.directory = Path(self.held.name) / 'board'
        # A board with the first six states alone.
        for patch in (mock.patch.dict(look.FIGURES, {'board': {state: (TEXT,) for state in SIX}}),
                      mock.patch.object(look, 'CATEGORIES', look.CATEGORIES[:7])):
            patch.start()
            self.addCleanup(patch.stop)

    def grid(self, ink=INK):
        return paint(paint(canvas(), (10, 10, 60, 20), KEY), (25, 15, 30, 10), ink)

    def write(self, faint=(), without=()):
        for state in SIX:
            if state not in without:
                reference(self.directory, state, self.grid(GREY if state in faint else INK),
                          [(90, 80, 5, 5)])

    def run_look(self, selected=None, **more):
        return look.run('board', ['references', *SIX] if selected is None else selected,
                        self.held.name, **more)

    def test_states_are_judged_in_their_order_after_the_references(self):
        self.write(faint=('menu',))
        results = self.run_look()
        self.assertEqual(['references', *SIX], [result['key'] for result in results])
        self.assertEqual({'key': 'references', 'status': 'passed',
                          'detail': f'6 pictures in {self.directory}'}, results[0])
        self.assertEqual(['failed' if state == 'menu' else 'passed' for state in SIX],
                         [result['status'] for result in results[1:]])
        self.assertEqual([{'name': 'the line', 'measured': '30 x 10 at 25,15, contrast 21.00',
                           'broken': []}], results[1]['detail'])
        self.assertEqual(['it has a contrast of 4.15 against its ground, under 4.5'],
                         results[4]['detail'][0]['broken'])

    def test_each_state_names_the_picture_it_was_judged_in(self):
        self.write(faint=('menu',))
        results = self.run_look()
        self.assertNotIn('sha256', results[0])
        for result in results[1:]:
            record = screens.load_reference(self.directory / f'{result["key"]}.json')
            self.assertEqual(record['sha256'], result['sha256'], result['key'])
        self.assertEqual(64, len(results[4]['sha256']))
        self.assertNotEqual(results[3]['sha256'], results[4]['sha256'])
        # A state that was not judged names none.
        (self.directory / 'radar.png').unlink()
        self.assertNotIn('sha256', self.run_look(['radar'])[1])

    def test_states_another_board_has_figures_for_are_passed_by(self):
        few = [SIX[1], SIX[4]]
        with mock.patch.dict(look.FIGURES, {'board': {state: (TEXT,) for state in few}}):
            self.write()
            self.assertEqual(['references', *few],
                             [result['key'] for result in self.run_look()])
            self.assertEqual(f'2 pictures in {self.directory}', self.run_look()[0]['detail'])

    def test_only_the_selected_states_are_judged(self):
        self.write()
        self.assertEqual(['references', 'radar', 'news'],
                         [result['key'] for result in self.run_look(['news', 'radar'])])
        self.assertEqual(['references'], [result['key'] for result in self.run_look([])])

    def test_listener_hears_each_result(self):
        self.write()
        heard = []
        self.assertEqual(self.run_look(['menu'], finished=heard.append), heard)
        self.assertEqual(['references', 'menu'], [result['key'] for result in heard])

    def test_state_without_its_reference_is_blocked(self):
        self.write(without=('radar', 'news'))
        results = self.run_look()
        self.assertEqual('failed', results[0]['status'])
        self.assertIn(str(self.directory / 'news.json'), results[0]['detail'])
        self.assertIn(str(self.directory / 'radar.json'), results[0]['detail'])
        self.assertLess(results[0]['detail'].index('news.json'),
                        results[0]['detail'].index('radar.json'))
        self.assertEqual({'forecast': 'passed', 'radar': 'blocked', 'window': 'passed',
                          'menu': 'passed', 'keyboard': 'passed', 'news': 'blocked'},
                         {result['key']: result['status'] for result in results[1:]})
        self.assertIn(str(self.directory / 'radar.json'), results[2]['detail'])

    def test_record_without_its_picture_is_blocked(self):
        self.write()
        (self.directory / 'menu.png').unlink()
        results = self.run_look(['menu'])
        self.assertEqual(['failed', 'blocked'], [result['status'] for result in results])
        self.assertEqual(f'no picture at {self.directory / "menu.png"}', results[1]['detail'])

    def test_picture_that_is_not_the_records_is_blocked(self):
        self.write()
        (self.directory / 'menu.png').write_bytes(screens.png(frame(self.grid(GREY))))
        results = self.run_look(['menu', 'news'])
        self.assertEqual(['failed', 'blocked', 'passed'],
                         [result['status'] for result in results])
        self.assertEqual(f'{self.directory / "menu.png"} does not hash as the record beside it '
                         'says', results[1]['detail'])

    def test_picture_of_another_size_is_blocked(self):
        self.write()
        small = paint(canvas(PANEL, W, H - 1), (25, 15, 30, 10), INK)
        (self.directory / 'menu.png').write_bytes(screens.png(frame(small)))
        self.assertEqual('blocked', self.run_look(['menu'])[1]['status'])

    def test_left_out_pixels_are_not_hashed(self):
        self.write()
        blanked = paint(self.grid(), (90, 80, 5, 5), states.BLANK)
        (self.directory / 'menu.png').write_bytes(screens.png(frame(blanked)))
        self.assertEqual(['passed', 'passed'],
                         [result['status'] for result in self.run_look(['menu'])])

    def test_figure_on_a_left_out_rectangle_fails_its_state(self):
        self.write()
        reference(self.directory, 'menu', self.grid(), [(60, 20, 5, 5)])
        results = self.run_look(['menu'])
        self.assertEqual('failed', results[1]['status'])
        self.assertEqual(['its place 60 x 20 at 10,10 meets the left-out [60, 20, 5, 5]'],
                         results[1]['detail'][0]['broken'])

    def test_references_default_to_those_of_the_checkout(self):
        with mock.patch.object(look, '_held', side_effect=ValueError('unread')) as held:
            look.run('board', [])
        self.assertEqual(states.REFERENCES / 'board', held.call_args.args[0])


class RefusalTests(unittest.TestCase):
    def test_states_of_a_board_with_figures_are_accepted(self):
        self.assertIsNone(look.refusal(['references', *SIX], 'p4x_function_ev'))
        self.assertIsNone(look.refusal([], 'p4x_function_ev'))

    def test_unknown_state_is_named(self):
        self.assertEqual('unknown state: drag, rest',
                         look.refusal(['rest', 'menu', 'drag'], 'p4x_function_ev'))

    def test_board_without_figures_is_named(self):
        self.assertEqual('no figures are declared for board ek_ra8p1',
                         look.refusal(['menu'], 'ek_ra8p1'))

    def test_state_the_board_has_no_figures_for_is_named(self):
        self.assertIsNone(look.refusal(look.checks('ra8p1'), 'ra8p1'))
        self.assertIsNone(look.refusal(['references'], 'ra8p1'))
        self.assertEqual('forecast, dark-news: no figures are declared for board ra8p1',
                         look.refusal(['dark-news', 'menu', 'forecast'], 'ra8p1'))
        self.assertEqual('unknown state: rest',
                         look.refusal(['rest', 'forecast'], 'ra8p1'))


class DeclaredTests(unittest.TestCase):
    """The figures of each board against its committed references."""

    def test_each_board_declares_the_states_of_the_categories(self):
        captured = [key for key, _label in states.CATEGORIES]
        self.assertEqual(sorted(BOARD_STATES), sorted(look.FIGURES))
        self.assertEqual(28, len(BOARD_STATES['ra8p1']))
        self.assertEqual(24, len(BOARD_STATES[S31]))
        for board, figures in look.FIGURES.items():
            with self.subTest(board=board):
                has = BOARD_STATES[board]
                self.assertEqual(has, [state for state in STATES if state in figures])
                self.assertEqual(sorted(has), sorted(figures))
                self.assertEqual(['references', *has], look.checks(board))
                self.assertIn(board, states.LAYOUTS)
        self.assertEqual(['references'], look.checks('another'))
        self.assertEqual([], [state for state in STATES if state not in captured])
        self.assertEqual('references', look.CATEGORIES[0][0])

    def test_qualification_policy_asks_for_each_category(self):
        policy = json.loads((ROOT / 'bench/policy/p4x_qualification.json').read_text())
        rows = [row for row in policy['rows'] if row['suite'] == look.SUITE]
        self.assertEqual([[key for key, _label in look.CATEGORIES]],
                         [row['categories'] for row in rows])
        self.assertEqual([('host', 'board', 'pictures')],
                         [(row['board'], row['match'], row['judge']) for row in rows])

    def test_ek_ra8p1_policy_asks_for_the_checks_the_board_has(self):
        gate, run, timing, size = (importlib.import_module(f'{package.__name__}.{name}')
                                   for name in ('gate', 'run', 'timing', 'size'))
        policy = gate.load_policy(str(ROOT / 'bench/policy/ra8p1_qualification.json'))
        p4x = gate.load_policy(str(ROOT / 'bench/policy/p4x_qualification.json'))
        board, profile = 'ra8p1', 'desktop-net-packages-processes'
        self.assertEqual(
            [('host', None, 'tikusurface-host', 'revisions', None, p4x['rows'][0]['categories']),
             ('host', profile, 'tikusurface-size', 'files', None, list(size.REGIONS[board])),
             (board, profile, 'tikusurface-run', 'candidate', None, run.checks(board)),
             (board, profile, 'tikusurface-bench', 'candidate', 'budgets', timing.checks(board)),
             (board, profile, 'tikusurface-screens', 'candidate', 'references',
              states.checks(board)),
             ('host', None, look.SUITE, 'board', 'pictures', look.checks(board))],
            [(row['board'], row['profile'], row['suite'], row['match'], row.get('judge'),
              row['categories']) for row in policy['rows']])
        self.assertEqual([5, 5, 6, 6, 29, 29], [len(row['categories']) for row in policy['rows']])
        # The numbers are the P4X policy's, and the host row its host row.
        self.assertEqual((p4x['max_age_hours'], p4x['max_age_reason'], p4x['rows'][0]),
                         (policy['max_age_hours'], policy['max_age_reason'], policy['rows'][0]))
        timed, theirs = policy['rows'][3], p4x['rows'][3]
        self.assertEqual((3, theirs['consecutive_reason']),
                         (timed['consecutive'], timed['consecutive_reason']))
        # No image of this board is built with a defect.
        self.assertEqual([], [row['suite'] for row in policy['rows'][1:] if 'proofs' in row])

    def test_s31_policy_asks_for_the_checks_the_board_has(self):
        gate, run, timing, size = (importlib.import_module(f'{package.__name__}.{name}')
                                   for name in ('gate', 'run', 'timing', 'size'))
        policy = gate.load_policy(str(ROOT / 'bench/policy/s31_qualification.json'))
        p4x = gate.load_policy(str(ROOT / 'bench/policy/p4x_qualification.json'))
        profile = 'desktop'
        self.assertEqual(
            [('host', None, 'tikusurface-host', 'revisions', None, p4x['rows'][0]['categories']),
             ('host', profile, 'tikusurface-size', 'files', None, list(size.REGIONS[S31])),
             (S31, profile, 'tikusurface-run', 'candidate', None, run.checks(S31)),
             (S31, profile, 'tikusurface-bench', 'candidate', 'budgets', timing.checks(S31)),
             (S31, profile, 'tikusurface-screens', 'candidate', 'references',
              states.checks(S31)),
             ('host', None, look.SUITE, 'board', 'pictures', look.checks(S31))],
            [(row['board'], row['profile'], row['suite'], row['match'], row.get('judge'),
              row['categories']) for row in policy['rows']])
        self.assertEqual([5, 5, 6, 6, 25, 25], [len(row['categories']) for row in policy['rows']])
        self.assertEqual(['full'] * 6, [row['scope'] for row in policy['rows']])
        # The numbers are the P4X policy's, and the host row its host row.
        self.assertEqual((p4x['max_age_hours'], p4x['max_age_reason'], p4x['rows'][0]),
                         (policy['max_age_hours'], policy['max_age_reason'], policy['rows'][0]))
        timed, theirs = policy['rows'][3], p4x['rows'][3]
        self.assertEqual((3, theirs['consecutive_reason']),
                         (timed['consecutive'], timed['consecutive_reason']))
        # No image of this board is built with a defect.
        self.assertEqual([], [row['suite'] for row in policy['rows'][1:] if 'proofs' in row])

    def test_figures_of_a_state_have_their_own_names(self):
        for board, figures in look.FIGURES.items():
            for state, declared in figures.items():
                with self.subTest(board=board, state=state):
                    names = [figure.name for figure in declared]
                    self.assertEqual(sorted(set(names)), sorted(names))
                    self.assertTrue(declared)

    def test_each_figure_is_found_in_its_reference(self):
        for board, figures in look.FIGURES.items():
            for state, declared in figures.items():
                shown, masks = look.held(states.REFERENCES / board, state)
                for row in look.judge(declared, shown, masks):
                    with self.subTest(board=board, state=state, figure=row['name']):
                        self.assertIsNotNone(row['measured'], row['broken'])

    def test_p4x_figures_move_with_the_layout(self):
        layout = states.LAYOUTS['p4x_function_ev']
        moved = {**layout, 'weather': (layout['weather'][0] + 7, layout['weather'][1] + 3),
                 'program': (layout['program'][0] + 5, layout['program'][1] + 2),
                 'editor': (layout['editor'][0] + 4, layout['editor'][1] + 1,
                            *layout['editor'][2:]),
                 'deskbar': (layout['deskbar'][0] + 2, layout['deskbar'][1] + 6,
                             layout['deskbar'][2]),
                 'strip': (layout['strip'][0] + 9, *layout['strip'][1:])}
        before = {state: {figure.name: figure.box for figure in declared}
                  for state, declared in look.FIGURES['p4x_function_ev'].items()}
        with mock.patch.dict(states.LAYOUTS, {'p4x_function_ev': moved}):
            after = {state: {figure.name: figure.box for figure in declared}
                     for state, declared in look._themes(look._p4x).items()}

        def shift(state, name):
            one, other = before[state][name], after[state][name]
            return (other[0] - one[0], other[1] - one[1], other[2] - one[2], other[3] - one[3])
        self.assertEqual((7, 3, 0, 0), shift('forecast', 'the day cards'))
        self.assertEqual((7, 3, 0, 0), shift('forecast', 'the time of hour 4'))
        self.assertEqual((7, 3, 0, 0), shift('forecast', 'the high and low of day 3'))
        self.assertEqual((7, 3, 0, 0), shift('radar', 'the Forecast button'))
        self.assertEqual((2, 6, 0, 0), shift('forecast', 'the Deskbar button'))
        self.assertEqual((5, 2, 0, 0), shift('window', 'the keys'))
        self.assertEqual((4, 1, 0, 0), shift('keyboard', 'the name of the document'))
        self.assertEqual((0, 0, 9, 0), shift('keyboard', 'the keys'))
        self.assertEqual((9, 6, 0, 0), shift('menu', 'the rows of the menu'))
        self.assertEqual((7, 3, 0, 0), shift('dark-forecast', 'the day cards'))
        self.assertEqual((9, 6, 0, 0), shift('dark-menu', 'the rows of the menu'))

    def test_p4x_program_and_widget_figures_move_with_their_corners(self):
        layout = states.LAYOUTS['p4x_function_ev']
        apps = {name: ((corner[0] + at, corner[1] + 2 * at), out)
                for at, (name, (corner, out)) in enumerate(layout['apps'].items(), 1)}
        moved = {**layout, 'apps': apps, 'widget': (layout['widget'][0] + 30,
                                                    layout['widget'][1] + 40)}
        before = look.FIGURES['p4x_function_ev']
        with mock.patch.dict(states.LAYOUTS, {'p4x_function_ev': moved}):
            after = look._themes(look._p4x)
        for at, name in enumerate(layout['apps'], 1):
            for state in (f'app-{name}', f'dark-app-{name}'):
                with self.subTest(state=state):
                    self.assertEqual([(x + at, y + 2 * at, w, h)
                                      for x, y, w, h in (f.box for f in before[state])],
                                     [figure.box for figure in after[state]])
        for state in (key for key in before if 'widget-' in key):
            with self.subTest(state=state):
                self.assertEqual([(x + 30, y + 40, w, h)
                                  for x, y, w, h in (f.box for f in before[state])],
                                 [figure.box for figure in after[state]])

    def test_dark_twin_has_the_figures_of_its_state_on_the_dark_grounds(self):
        figures = look.FIGURES['p4x_function_ev']
        captured = [key for key, _label in states.CATEGORIES]
        for state in (key for key in figures if not key.startswith('dark-')):
            with self.subTest(state=state):
                self.assertEqual('dark-' + state in captured, 'dark-' + state in figures)
                if 'dark-' + state not in figures:
                    continue
                light, dark = figures[state], figures['dark-' + state]
                self.assertEqual([(type(f), f.name, f.box, f.rules) for f in light],
                                 [(type(f), f.name, f.box, f.rules) for f in dark])
                for one, other in zip(light, dark):
                    if hasattr(one, 'ground'):
                        self.assertTrue(one.ground <= set(look.P4X_GROUNDS['light']), one.name)
                        self.assertEqual({look.P4X_GROUNDS['dark'][
                            look.P4X_GROUNDS['light'].index(value)] for value in one.ground},
                            set(other.ground), one.name)
        self.assertNotIn('dark-drag', figures)
        self.assertEqual(('The Calculator, in the dark theme',
                          'The program orbit, in the dark theme', 'The widget clock',
                          'Forecast in Hourly, and the desktop around it',
                          'The touch keyboard under the editor, in the dark theme',
                          'The news reader'),
                         tuple(dict(look.CATEGORIES)[key]
                               for key in ('dark-window', 'dark-app-orbit', 'widget-clock',
                                           'forecast', 'dark-keyboard', 'news')))

    def test_ek_ra8p1_has_the_p4x_figures_outside_what_it_leaves_out(self):
        p4x, board = look.FIGURES['p4x_function_ev'], look.FIGURES['ra8p1']
        layouts = states.LAYOUTS

        def shape(figures):
            return [(type(f), f.name, f.box, f.rules, getattr(f, 'ground', None))
                    for f in figures]
        # The corners the P4X's figures are counted from.
        self.assertEqual(
            ({name: corner for name, (corner, _masks) in layouts['p4x_function_ev']['apps'].items()},
             layouts['p4x_function_ev']['widget'], layouts['p4x_function_ev']['deskbar']),
            ({name: corner for name, (corner, _masks) in layouts['ra8p1']['apps'].items()},
             layouts['ra8p1']['widget'], layouts['ra8p1']['deskbar']))
        less = {'app-widgets-prefs': ['the heading', 'the line of help'],
                'app-task-manager': ['the Pause button', 'the heading of the processes']}
        for state in BOARD_STATES['ra8p1']:
            with self.subTest(state=state):
                plain = state.removeprefix('dark-')
                if plain == 'menu':
                    (rows,), (theirs,) = board[state], p4x[state]
                    self.assertEqual((12, (651, 64, 173, 418), 13, (651, 64, 173, 446)),
                                     (rows.count, rows.box, theirs.count, theirs.box))
                    self.assertEqual((theirs.name, theirs.rules, theirs.ground),
                                     (rows.name, rows.rules, rows.ground))
                elif plain in less:
                    self.assertEqual(less[plain], [f.name for f in board[state]])
                    self.assertEqual(shape(f for f in p4x[state] if f.name in less[plain]),
                                     shape(board[state]))
                    self.assertGreater(len(p4x[state]), len(board[state]))
                else:
                    self.assertEqual(shape(p4x[state]), shape(board[state]))

    def test_s31_has_the_p4x_figures_its_panel_shows(self):
        p4x, board = look.FIGURES['p4x_function_ev'], look.FIGURES[S31]
        theirs, layout = states.LAYOUTS['p4x_function_ev'], states.LAYOUTS[S31]

        def shape(figures, by=(0, 0)):
            return [(type(f), f.name, (f.box[0] + by[0], f.box[1] + by[1], *f.box[2:]), f.rules,
                     getattr(f, 'ground', None), getattr(f, 'inset', None),
                     getattr(f, 'sides', None)) for f in figures]
        # The figures of the P4X that are not whole on the panel, or meet
        # what a state leaves out or the desktop draws over the window.
        less = {'app-datetime-prefs': ['the hint'],
                'app-image': ['the first line of the hint', 'the status line'],
                'app-vfs-explorer': ['the buttons of the path']}
        for state in BOARD_STATES[S31]:
            plain = state.removeprefix('dark-')
            if plain in ('menu', 'app-widgets-prefs'):
                continue
            with self.subTest(state=state):
                if plain.startswith('app-'):
                    name = plain.removeprefix('app-')
                    one, other = theirs['apps'][name][0], layout['apps'][name][0]
                else:
                    one, other = theirs['widget'], layout['widget']
                kept = [f for f in p4x[state] if f.name not in less.get(plain, ())]
                self.assertEqual(len(p4x[state]) - len(less.get(plain, ())), len(kept))
                self.assertEqual(shape(kept, (other[0] - one[0], other[1] - one[1])),
                                 shape(board[state]))
        # Each figure is whole on the panel and clear of what covers it.
        covered = [(666, 21, 134, 41), (634, 62, 166, 418), (147, 21, 49, 54),
                   (12, 440, 124, 30)]
        for state, declared in board.items():
            for figure in declared:
                with self.subTest(state=state, figure=figure.name):
                    x, y, w, h = figure.box
                    self.assertTrue(0 <= x and 0 <= y and x + w <= 800 and y + h <= 480)
                    self.assertEqual([], [box for box in covered if look._overlap(figure.box, box)])

    def test_s31_keeps_the_figures_whole_on_its_panel_and_clear_of_what_covers_them(self):
        # TikuImage is at 2,23 and Orbit at 200,30, where the layout leaves
        # out 80 by 22 at 144,166 of the window.
        def text(name, box):
            return look.Text(name, box, ('contrast',))
        image = {'kept': (10, 100, 50, 20), 'kept at the bottom': (300, 437, 50, 20),
                 'kept in the menu bar': (748, -23, 50, 20),
                 'kept beside the strip': (582, 100, 50, 20),
                 'kept under the trash': (150, 52, 40, 20),
                 'kept above the widgets button': (120, 397, 20, 20),
                 'kept beside the widgets button': (134, 420, 20, 22),
                 'past the right': (758, -23, 50, 20), 'past the bottom': (300, 438, 50, 20),
                 'left of the panel': (-3, 100, 50, 20), 'above the panel': (10, -24, 50, 20),
                 'under the deskbar': (698, 7, 50, 20), 'in the strip': (583, 100, 50, 20),
                 'on the trash': (150, 51, 40, 20), 'on the widgets button': (120, 398, 20, 20),
                 'on the right of the widgets button': (133, 420, 20, 22)}
        orbit = {'kept': (93, 166, 50, 22), 'left out': (95, 166, 50, 22),
                 'on the trash': (-10, 20, 20, 20)}
        layout = states.LAYOUTS[S31]
        made = {'app-image': tuple(text(name, look._from(layout['apps']['image'][0], box))
                                   for name, box in image.items()),
                'app-orbit': tuple(text(name, look._from(layout['apps']['orbit'][0], box))
                                   for name, box in orbit.items()),
                'app-browser': (text('another board\'s', (10, 100, 50, 20)),)}
        with mock.patch.object(look, '_p4x_programs', return_value=made) as programs:
            figures = look._s31('light')
        programs.assert_called_once_with(layout, look.P4X_GROUNDS['light'][0])
        self.assertEqual(['kept', 'kept at the bottom', 'kept in the menu bar',
                          'kept beside the strip', 'kept under the trash',
                          'kept above the widgets button', 'kept beside the widgets button'],
                         [f.name for f in figures['app-image']])
        self.assertEqual(['kept'], [f.name for f in figures['app-orbit']])
        self.assertNotIn('app-browser', figures)
        self.assertEqual(sorted(BOARD_STATES[S31][:12]), sorted(look._s31('dark')))

    def test_s31_menu_is_two_lists_around_the_form_of_its_board(self):
        for theme, state in (('light', 'menu'), ('dark', 'dark-menu')):
            with self.subTest(state=state):
                above, form, under = look.FIGURES[S31][state]
                (theirs,) = look.FIGURES['p4x_function_ev'][state]
                self.assertEqual(
                    [(look.Rows, 'the rows of the menu', (469, 64, 165, 275), 10, theirs.rules),
                     (look.Rows, 'the rows under the form', (469, 364, 165, 100), 2, theirs.rules)],
                    [(type(f), f.name, f.box, f.count, f.rules) for f in (above, under)])
                self.assertEqual([theirs.ground, theirs.ground], [above.ground, under.ground])
                self.assertEqual((look.Text, 'the form of the board', (469, 339, 165, 25),
                                  ('contrast', 'size')),
                                 (type(form), form.name, form.box, form.rules))
                shown, masks = look.held(states.REFERENCES / S31, state)
                self.assertEqual([('10 rows in 2 groups', []), ('2 rows in 2 groups', [])],
                                 [figure.judge(shown) for figure in (above, under)])
                # The form has no icon: as a row of a list it is a label alone.
                whole = look._menu(states.LAYOUTS[S31], look.P4X_GROUNDS[theme][0], 13, 175, 25)
                self.assertEqual((469, 64, 165, 398), whole.box)
                self.assertIn('the icons are centred on columns 480 to 500.5',
                              whole.judge(shown)[1])

    def test_s31_heading_of_the_widgets_settings_ends_before_the_trash(self):
        trash = states.LAYOUTS[S31]['trash']
        for state in ('app-widgets-prefs', 'dark-app-widgets-prefs'):
            with self.subTest(state=state):
                (heading,) = look.FIGURES[S31][state]
                (theirs,) = [f for f in look.FIGURES['p4x_function_ev'][state]
                             if f.name == 'the heading']
                self.assertEqual((look.Text, 'the heading', (69, 65, 76, 20), theirs.rules),
                                 (type(heading), heading.name, heading.box, heading.rules))
                self.assertEqual(trash[0] - 2, heading.box[0] + heading.box[2])
                shown, _masks = look.held(states.REFERENCES / S31, state)
                measured, broken = heading.judge(shown)
                self.assertEqual(('73 x 15 at 69,68', []),
                                 (measured.rsplit(', contrast', 1)[0], broken))

    def test_menu_of_the_other_boards_is_one_list_to_its_end(self):
        self.assertEqual([(651, 64, 173, 446), (651, 64, 173, 418)],
                         [look.FIGURES[board]['menu'][0].box
                          for board in ('p4x_function_ev', 'ra8p1')])

    def test_labels_beside_a_control_keep_three_pixels_from_it(self):
        figures = look.FIGURES['p4x_function_ev']
        for state in ('app-datetime-prefs', 'app-widgets-prefs', 'dark-app-widgets-prefs'):
            with self.subTest(state=state):
                labels = [f for f in figures[state] if f.name.startswith('the label of ')]
                self.assertTrue(labels)
                self.assertEqual([('r', 3)] * len(labels), [(f.sides, f.gap) for f in labels])
        self.assertEqual([1], sorted({f.gap for state in ('forecast', 'app-magnify', 'widget-clock')
                                      for f in figures[state] if isinstance(f, look.Text)}))


if __name__ == '__main__':
    unittest.main()
