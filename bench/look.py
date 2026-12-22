#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# look.py - Measured rules of the look of a state
#
# Measures the reference picture of a state of tikusurface-screens: where its
# keys, rows and lines of text lie and in which colours, and judges each
# figure by rules of spacing, alignment, clearance and contrast.
#
# SPDX-License-Identifier: Apache-2.0

"""The figures of tikusurface-look and their rules.

A figure is a part of a state's picture with a declared place: a grid of
keys, a list of icon rows, a line of text, a stack of parts on one axis.
It is measured from the pixels alone and judged by the rules it names.  The
pictures are the references of tikusurface-screens, which a board's panel
equals outside their left-out rectangles when that suite passes.
"""
from collections import Counter
from pathlib import Path
import struct

from . import screens, states

SUITE = 'tikusurface-look'

# The least contrast of text against what it is drawn on: success criterion
# 1.4.3 of WCAG 2.2 for text under 24 px, or under 19 px in bold.
TEXT_CONTRAST = 4.5
# The contrast against a fill from which a pixel counts as drawn on it, for
# a fill that is a gradient: the bands of one differ by less.
DRAWN = 1.5
# Pixels two lengths may differ by when both are one length divided into
# whole pixels, and two centres when one of the lengths is odd.
ROUNDING = 1
# Pixels the two margins of a centred drawing may differ by.  Text is centred
# by its advance, and the bearings of its first and last glyph differ by a
# pixel.
CENTRED = 2
# The least height of a line of text that holds a capital or a digit: the
# cap height of tiku_font_small() at the 16 px the scene sets, which is the
# 14 px face of DejaVu Sans.  The interface has no smaller face.
SMALL_CAPS = 10
# Pixels a drawing keeps from the edge of what holds it.  With none it
# touches the edge or is cut by it.
CLEAR = 1


class Picture:
    """The pixels of a screens.Frame as RGB565 values."""

    def __init__(self, frame):
        self.width, self.height, self._frame, self._rows = frame.width, frame.height, frame, {}

    def row(self, y):
        """The values of row ``y``."""
        if y not in self._rows:
            self._rows[y] = struct.unpack(f'>{self.width}H', self._frame.row(y))
        return self._rows[y]

    def block(self, box):
        """The rows of ``box`` ``(x, y, w, h)``, each cut to its columns."""
        x, y, w, h = box
        if x < 0 or y < 0 or w < 1 or h < 1 or x + w > self.width or y + h > self.height:
            raise ValueError(f'{list(box)} is not inside {self.width} x {self.height}')
        return [self.row(at)[x:x + w] for at in range(y, y + h)]


_LUMINANCE = {}


def luminance(value):
    """The relative luminance WCAG 2.2 gives the RGB565 colour ``value``,
    with the high bits of a channel repeated in its low bits."""
    if value not in _LUMINANCE:
        red, green, blue = value >> 11, value >> 5 & 63, value & 31
        total = 0.0
        for weight, channel in ((0.2126, red << 3 | red >> 2), (0.7152, green << 2 | green >> 4),
                                (0.0722, blue << 3 | blue >> 2)):
            part = channel / 255
            total += weight * (part / 12.92 if part <= 0.03928 else ((part + 0.055) / 1.055) ** 2.4)
        _LUMINANCE[value] = total
    return _LUMINANCE[value]


def contrast(one, other):
    """The contrast ratio WCAG 2.2 gives two RGB565 colours: 1 to 21."""
    high, low = sorted((luminance(one), luminance(other)), reverse=True)
    return (high + 0.05) / (low + 0.05)


def runs(picture, box, axis, ground):
    """The spans ``(start, length)`` of ``box`` along ``axis`` whose lines
    hold a pixel outside the colours ``ground``: its rows for ``'y'``, its
    columns for ``'x'``."""
    rows = picture.block(box)
    if axis == 'y':
        busy, base = [any(value not in ground for value in row) for row in rows], box[1]
    else:
        busy = [any(row[at] not in ground for row in rows) for at in range(box[2])]
        base = box[0]
    spans, start = [], None
    for at, drawn in enumerate([*busy, False]):
        if drawn and start is None:
            start = at
        elif not drawn and start is not None:
            spans.append((base + start, at - start))
            start = None
    return spans


def cells(picture, box, ground):
    """The cells of ``box`` that lines of ``ground`` separate: one list a
    row, each cell ``(x, y, w, h)`` with no line of ``ground`` at an edge."""
    x, _y, w, _h = box
    found = []
    for top, tall in runs(picture, box, 'y', ground):
        row = []
        for left, wide in runs(picture, (x, top, w, tall), 'x', ground):
            (up, high), *_rest = runs(picture, (left, top, wide, tall), 'y', ground)
            row.append((left, up, wide, high))
        found.append(row)
    return found


def drawn(picture, box, inset=0, flat=False):
    """What is drawn in ``box`` less ``inset`` pixels at each edge, or None
    for nothing.

    The fill is the most frequent colour there.  On a ``flat`` fill each
    pixel of another colour is drawn; on a gradient, each with a contrast of
    DRAWN or more against the fill.  Returns ``box``, the bounds of the
    drawn pixels; ``within``, the part of the box that was read; ``fill``;
    ``colour``, the drawn colour with the most contrast against the fill;
    and ``contrast``, that contrast.
    """
    x, y, w, h = box
    within = (x + inset, y + inset, w - 2 * inset, h - 2 * inset)
    rows = picture.block(within)
    fill = Counter(value for row in rows for value in row).most_common(1)[0][0]
    left, top, right, bottom, best, colour = within[2], within[3], -1, -1, 1.0, fill
    for down, row in enumerate(rows):
        for across, value in enumerate(row):
            if value == fill:
                continue
            ratio = contrast(value, fill)
            if not flat and ratio < DRAWN:
                continue
            left, right = min(left, across), max(right, across)
            top, bottom = min(top, down), max(bottom, down)
            if ratio > best:
                best, colour = ratio, value
    if right < 0:
        return None
    return {'box': (within[0] + left, within[1] + top, right - left + 1, bottom - top + 1),
            'within': within, 'fill': fill, 'colour': colour, 'contrast': best}


def margins(inner, outer):
    """Pixels between ``inner`` and each edge of ``outer``: left, top, right,
    bottom."""
    return (inner[0] - outer[0], inner[1] - outer[1],
            outer[0] + outer[2] - inner[0] - inner[2], outer[1] + outer[3] - inner[1] - inner[3])


def _spread(values):
    return max(values) - min(values)


def _range(values, unit='px'):
    low, high = min(values), max(values)
    return f'{low} {unit}' if low == high else f'{low} to {high} {unit}'


def _at(box):
    return f'{box[2]} x {box[3]} at {box[0]},{box[1]}'


def _known(name, rules, known):
    """``rules`` as a tuple.  Raises ValueError for one outside ``known``."""
    unknown = [rule for rule in rules if rule not in known]
    if unknown:
        raise ValueError(f'{name}: no rule {", ".join(unknown)}')
    return tuple(rules)


# What each rule of drawn content says when it is broken.  ``found`` is what
# drawn() returned for the part ``what``.

def _uncentred(found, what):
    left, _top, right, _bottom = margins(found['box'], found['within'])
    if abs(left - right) > CENTRED:
        return [f'{what} has {left} px to its left and {right} px to its right']
    return []


def _unclear(found, what, sides='ltrb', gap=CLEAR):
    kept = dict(zip('ltrb', margins(found['box'], found['within'])))
    names = {'l': 'left', 't': 'top', 'r': 'right', 'b': 'bottom'}
    near = [names[side] for side in sides if kept[side] < CLEAR]
    broken = []
    if near:
        broken.append(f'{what} reaches the {" and ".join(near)} of {_at(found["within"])}')
    broken += [f'{what} keeps {kept[side]} px from the {names[side]} of '
               f'{_at(found["within"])}, under {gap}'
               for side in sides if CLEAR <= kept[side] < gap]
    return broken


def _faint(found, what):
    if found['contrast'] < TEXT_CONTRAST:
        return [f'{what} has a contrast of {found["contrast"]:.2f} against its ground, under '
                f'{TEXT_CONTRAST}']
    return []


class Grid:
    """Cells in rows, which lines of ``ground`` separate inside ``box``.

    ``shape`` is the count of cells in each row.  With ``cut`` the last cell
    of each row lies against the right edge of ``box``, where a left-out
    rectangle begins, and is not measured.  ``inset`` is the border of a
    cell, ``flat`` whether its fill is one colour, and ``blank`` the cells
    that hold nothing, each ``(row, cell)`` counted from 1.  The rules:

    - ``gaps``: the gaps between the cells of the rows differ by ROUNDING
      at most, and so do the gaps between the rows
    - ``level``: the cells of a row have one top and one height
    - ``widths``, ``heights``: the cells differ by ROUNDING at most
    - ``margins``: the rows leave as much of ``box`` to their left as to
      their right, within ROUNDING
    - ``labels``: something is drawn in each cell outside ``blank``, and
      nothing in those
    - ``centred``: what is drawn has as much of the cell to its left as to
      its right, within CENTRED
    - ``clear``: what is drawn keeps CLEAR from the cell's border
    - ``contrast``: what is drawn has TEXT_CONTRAST against the fill
    """

    RULES = ('gaps', 'level', 'widths', 'heights', 'margins', 'labels', 'centred', 'clear',
             'contrast')

    def __init__(self, name, box, ground, shape, rules, inset=0, flat=False, cut=False,
                 blank=()):
        self.name, self.box, self.ground, self.shape = name, tuple(box), frozenset(ground), shape
        self.rules, self.inset, self.flat = _known(name, rules, self.RULES), inset, flat
        self.cut, self.blank = cut, frozenset(blank)

    def measure(self, picture):
        """The rows of cells, or the reason the figure is not in the picture."""
        rows = cells(picture, self.box, self.ground)
        if self.cut:
            edge = self.box[0] + self.box[2]
            if any(row[-1][0] + row[-1][2] != edge for row in rows):
                return None, 'a row ends before the right edge of ' + _at(self.box)
            rows = [row[:-1] for row in rows]
        shape = tuple(len(row) for row in rows)
        if shape != tuple(self.shape):
            return None, (f'rows of {list(shape)} cells in {_at(self.box)}, and '
                          f'{list(self.shape)} declared')
        return rows, None

    def judge(self, picture):
        """Return ``(measured, broken)``: what was found in a sentence and
        the broken rules, one sentence each."""
        rows, missing = self.measure(picture)
        if rows is None:
            return None, [missing]
        every = [cell for row in rows for cell in row]
        broken = []
        across = [right[0] - left[0] - left[2] for row in rows for left, right in zip(row, row[1:])]
        down = [min(cell[1] for cell in below) - max(cell[1] + cell[3] for cell in above)
                for above, below in zip(rows, rows[1:])]
        if 'gaps' in self.rules:
            if across and _spread(across) > ROUNDING:
                broken.append(f'the gaps between cells of a row are {_range(across)}')
            if down and _spread(down) > ROUNDING:
                broken.append(f'the gaps between rows are {_range(down)}')
        if 'level' in self.rules:
            for at, row in enumerate(rows):
                if _spread([cell[1] for cell in row]) or _spread([cell[3] for cell in row]):
                    broken.append(f'row {at + 1} has tops at {_range([c[1] for c in row], "")}'
                                  f'and heights of {_range([c[3] for c in row])}')
        if 'widths' in self.rules and _spread([cell[2] for cell in every]) > ROUNDING:
            broken.append(f'the cells are {_range([cell[2] for cell in every])} wide')
        if 'heights' in self.rules and _spread([cell[3] for cell in every]) > ROUNDING:
            broken.append(f'the cells are {_range([cell[3] for cell in every])} high')
        if 'margins' in self.rules:
            left = min(row[0][0] for row in rows) - self.box[0]
            right = self.box[0] + self.box[2] - max(row[-1][0] + row[-1][2] for row in rows)
            if abs(left - right) > ROUNDING:
                broken.append(f'{left} px to the left of the rows and {right} px to their right')
        for down_at, row in enumerate(rows):
            for across_at, cell in enumerate(row):
                what = f'cell {across_at + 1} of row {down_at + 1}'
                found = drawn(picture, cell, self.inset, self.flat)
                empty = (down_at + 1, across_at + 1) in self.blank
                if 'labels' in self.rules and (found is None) != empty:
                    broken.append(f'{what}, {_at(cell)}, has '
                                  f'{"something" if empty else "nothing"} drawn in it')
                if found is None or empty:
                    continue
                if 'centred' in self.rules:
                    broken += _uncentred(found, what)
                if 'clear' in self.rules:
                    broken += _unclear(found, what)
                if 'contrast' in self.rules:
                    broken += _faint(found, what)
        measured = f'{len(rows)} rows of {_range([len(row) for row in rows], "")}'.rstrip()
        return f'{measured} cells', broken


class Rows:
    """A list on one ``ground`` inside ``box``: each row an icon, then a
    label.  A row of ``rule`` pixels or fewer is a separator and ends a
    group of rows.  ``icon`` is the largest size of an icon.  The rules:

    - ``pitch``: the tops of the labels of a group, each of which starts
      with a capital, lie one distance apart, each within ROUNDING of its
      place
    - ``icons``: the icons have one vertical axis, within ROUNDING, and
      none is larger than ``icon``
    - ``labels``: the labels start at one column, within ROUNDING
    - ``beside``: the middle of a label is within ``beside`` pixels of the
      middle of its icon
    - ``clear``: a label leaves as much of ``box`` to its right as the
      icons leave to their left
    - ``contrast``: the labels have TEXT_CONTRAST against the most frequent
      colour of ``box``
    """

    RULES = ('pitch', 'icons', 'labels', 'beside', 'clear', 'contrast')

    def __init__(self, name, box, ground, count, rules, icon=(24, 24), rule=2, beside=2):
        self.name, self.box, self.ground, self.count = name, tuple(box), frozenset(ground), count
        self.rules, self.icon, self.rule = _known(name, rules, self.RULES), icon, rule
        self.beside = beside

    def measure(self, picture):
        """The groups of rows, each row ``(icon, label)``, or the reason the
        figure is not in the picture."""
        x, _y, w, _h = self.box
        groups = [[]]
        for top, tall in runs(picture, self.box, 'y', self.ground):
            if tall <= self.rule:
                groups.append([])
                continue
            parts = runs(picture, (x, top, w, tall), 'x', self.ground)
            if len(parts) < 2:
                return None, f'the row at {top} of {_at(self.box)} is not an icon and a label'
            first, last = parts[1], parts[-1]
            spans = [(parts[0][0], parts[0][1]), (first[0], last[0] + last[1] - first[0])]
            row = []
            for left, wide in spans:
                (up, high), *_rest = runs(picture, (left, top, wide, tall), 'y', self.ground)
                row.append((left, up, wide, high))
            groups[-1].append(tuple(row))
        groups = [group for group in groups if group]
        count = sum(len(group) for group in groups)
        if count != self.count:
            return None, f'{count} rows in {_at(self.box)}, and {self.count} declared'
        return groups, None

    def judge(self, picture):
        """As Grid.judge()."""
        groups, missing = self.measure(picture)
        if groups is None:
            return None, [missing]
        rows = [row for group in groups for row in group]
        icons, labels = [row[0] for row in rows], [row[1] for row in rows]
        broken = []
        if 'pitch' in self.rules:
            steps = [below[1][1] - above[1][1]
                     for group in groups for above, below in zip(group, group[1:])]
            if steps and _spread(steps) > 2 * ROUNDING:
                broken.append(f'the labels of neighbouring rows are {_range(steps)} apart')
        if 'icons' in self.rules:
            axes = [2 * icon[0] + icon[2] for icon in icons]
            if _spread(axes) > 2 * ROUNDING:
                broken.append(f'the icons are centred on columns {min(axes) / 2:g} to '
                              f'{max(axes) / 2:g}')
            for at, icon in enumerate(icons):
                if icon[2] > self.icon[0] or icon[3] > self.icon[1]:
                    broken.append(f'the icon of row {at + 1} is {icon[2]} x {icon[3]}, over '
                                  f'{self.icon[0]} x {self.icon[1]}')
        if 'labels' in self.rules and _spread([label[0] for label in labels]) > ROUNDING:
            broken.append(f'the labels start at columns {_range([l[0] for l in labels], "")}'
                          .rstrip())
        if 'beside' in self.rules:
            for at, (icon, label) in enumerate(rows):
                off = (2 * label[1] + label[3] - 2 * icon[1] - icon[3]) / 2
                if abs(off) > self.beside:
                    broken.append(f'the label of row {at + 1} has its middle {abs(off):g} px '
                                  f'{"below" if off > 0 else "above"} the middle of its icon')
        if 'clear' in self.rules:
            before = min(icon[0] for icon in icons) - self.box[0]
            for at, label in enumerate(labels):
                after = self.box[0] + self.box[2] - label[0] - label[2]
                if after < before:
                    broken.append(f'the label of row {at + 1} leaves {after} px to its right '
                                  f'and the icons {before} px to their left')
        if 'contrast' in self.rules:
            fill = Counter(value for row in picture.block(self.box)
                           for value in row).most_common(1)[0][0]
            for at, label in enumerate(labels):
                most = max(contrast(value, fill) for row in picture.block(label)
                           for value in set(row))
                broken += _faint({'contrast': most}, f'the label of row {at + 1}')
        return f'{len(rows)} rows in {len(groups)} groups', broken


class Text:
    """What is drawn in ``box``, which is one fill: a line of text, a label
    with its icon.  ``inset``, ``flat`` as for Grid.  The rules:

    - ``centred``: as much of ``box`` to its left as to its right, within
      CENTRED
    - ``clear``: it keeps ``gap`` pixels, CLEAR where none is given, from
      the edges of ``box`` that ``sides`` names, of ``l``, ``t``, ``r`` and
      ``b``
    - ``contrast``: TEXT_CONTRAST against the fill
    - ``size``: it is SMALL_CAPS high or more
    """

    RULES = ('centred', 'clear', 'contrast', 'size')

    def __init__(self, name, box, rules, inset=0, flat=False, sides='ltrb', gap=CLEAR):
        self.name, self.box, self.rules = name, tuple(box), _known(name, rules, self.RULES)
        self.inset, self.flat, self.sides, self.gap = inset, flat, sides, gap

    def judge(self, picture):
        """As Grid.judge()."""
        found = drawn(picture, self.box, self.inset, self.flat)
        if found is None:
            return None, [f'nothing is drawn in {_at(self.box)}']
        broken = []
        if 'centred' in self.rules:
            broken += _uncentred(found, 'it')
        if 'clear' in self.rules:
            broken += _unclear(found, 'it', self.sides, self.gap)
        if 'contrast' in self.rules:
            broken += _faint(found, 'it')
        if 'size' in self.rules and found['box'][3] < SMALL_CAPS:
            broken.append(f'it is {found["box"][3]} px high, under the {SMALL_CAPS} px of the '
                          f'smallest face')
        return f'{_at(found["box"])}, contrast {found["contrast"]:.2f}', broken


class Stack:
    """Parts one above the other on the flat fill of ``box``, which rows of
    the fill separate: an icon over its label, the lines of a column.
    ``count`` is how many.  The rules:

    - ``axis``: twice the middles of the parts differ by CENTRED at most
    - ``centred``: each part has as much of ``box`` to its left as to its
      right, within CENTRED
    """

    RULES = ('axis', 'centred')

    def __init__(self, name, box, count, rules):
        self.name, self.box, self.count = name, tuple(box), count
        self.rules = _known(name, rules, self.RULES)

    def measure(self, picture):
        """The parts as ``(x, y, w, h)``, or the reason the figure is not in
        the picture."""
        x, _y, w, _h = self.box
        rows = picture.block(self.box)
        fill = {Counter(value for row in rows for value in row).most_common(1)[0][0]}
        parts = []
        for top, tall in runs(picture, self.box, 'y', fill):
            spans = runs(picture, (x, top, w, tall), 'x', fill)
            left, right = spans[0][0], spans[-1][0] + spans[-1][1]
            parts.append((left, top, right - left, tall))
        if len(parts) != self.count:
            return None, f'{len(parts)} parts in {_at(self.box)}, and {self.count} declared'
        return parts, None

    def judge(self, picture):
        """As Grid.judge()."""
        parts, missing = self.measure(picture)
        if parts is None:
            return None, [missing]
        broken = []
        axes = [2 * part[0] + part[2] for part in parts]
        if 'axis' in self.rules and _spread(axes) > CENTRED:
            broken.append(f'the parts are centred on columns {min(axes) / 2:g} to '
                          f'{max(axes) / 2:g}')
        if 'centred' in self.rules:
            for at, part in enumerate(parts):
                left, _top, right, _bottom = margins(part, self.box)
                if abs(left - right) > CENTRED:
                    broken.append(f'part {at + 1} has {left} px to its left and {right} px to '
                                  f'its right')
        return f'{len(parts)} parts', broken


# The figures of each state, by board.

def _from(corner, box):
    """``box`` moved by ``corner``."""
    return (corner[0] + box[0], corner[1] + box[1], box[2], box[3])


def _overlap(box, mask):
    return (box[0] < mask[0] + mask[2] and mask[0] < box[0] + box[2]
            and box[1] < mask[1] + mask[3] and mask[1] < box[1] + box[3])


# The pixels a label keeps from the control it names, whose left edge ends
# the label's box: nearer than that, the control has cut the label short.
APART = 3

# The ground colours of the P4X's figures in each theme: the panel of a
# window, the lines between the hours of Forecast and the board of the touch
# keyboard.
P4X_GROUNDS = {'light': (0xdedb, 0xe73c, 0xbdf7), 'dark': (0x39c7, 0x2945, 0x3186)}


def _menu(layout, panel, rows, reach=183, pitch=28, above=0, slots=None,
          name='the rows of the menu'):
    """``rows`` rows of the Deskbar menu under the layout's Deskbar, from
    ``reach`` pixels left of the strip as far as the first column every
    state leaves out at the right.  That column cuts the menu short of its
    right edge, so the rows are not judged by ``clear``.  A row and a
    separator each take a slot of ``pitch`` pixels, and the menu has three
    separators.  The figure starts ``above`` slots down the menu and is
    ``slots`` slots tall, to the menu's end when ``slots`` is None."""
    deskbar, strip = layout['deskbar'][:2], layout['strip']
    edge = strip[0] - layout['shadow']
    tall = (rows + 3) * pitch - 2 if slots is None else slots * pitch
    return Rows(name,
                (strip[0] - reach, deskbar[1] + 43 + above * pitch, edge - strip[0] + reach, tall),
                {panel}, rows, ('pitch', 'icons', 'labels', 'beside', 'contrast'))


def _p4x(theme):
    """The figures of the P4X's states under ``theme``, placed from the
    corners states.LAYOUTS gives the board."""
    layout = states.LAYOUTS['p4x_function_ev']
    panel, hours, board = P4X_GROUNDS[theme]
    weather, program, editor = layout['weather'], layout['program'], layout['editor'][:2]
    deskbar, strip = layout['deskbar'][:2], layout['strip']
    # The first column every state leaves out at the right.
    edge = strip[0] - layout['shadow']
    button = ('centred', 'clear', 'contrast')
    forecast = [
        Text('the title in the menu bar', (0, 0, 120, 20), ('clear', 'contrast', 'size'),
             sides='tb'),
        Stack('the Disks icon over its label', (0, 21, 140, 70), 2, ('axis',)),
        Text('the label of the Disks icon', (0, 57, 140, 16), ('contrast', 'size'), flat=True),
        Text('the Widgets button', (13, 561, 121, 26), button, inset=2),
        Text('the Deskbar button', _from(deskbar, (2, 3, 164, 36)), button, inset=1),
        Text('the place in Weather', _from(weather, (14, 38, 150, 37)),
             ('clear', 'contrast', 'size')),
        Text('the Radar button', _from(weather, (171, 41, 96, 30)), button, inset=3),
        Text('the highs and lows of the day', _from(weather, (91, 130, 180, 14)), ('contrast',)),
        Text('the heading of the hours', _from(weather, (18, 181, 251, 15)),
             ('clear', 'contrast'), sides='tb'),
        Grid('the hours', _from(weather, (14, 202, 258, 59)), {hours}, (4,),
             ('level', 'widths')),
        Grid('the day cards', _from(weather, (1, 271, 284, 66)), {panel}, (3,),
             ('gaps', 'level', 'widths', 'heights', 'margins')),
    ]
    for at in range(4):
        left = 14 + 65 * at
        forecast += [
            Text(f'the time of hour {at + 1}', _from(weather, (left, 202, 63, 16)),
                 ('centred', 'contrast'), flat=True),
            Text(f'the icon of hour {at + 1}', _from(weather, (left, 218, 63, 24)), ('centred',),
                 flat=True),
            Text(f'the temperature of hour {at + 1}', _from(weather, (left, 244, 63, 17)),
                 ('centred', 'contrast'), flat=True),
        ]
    for at in range(3):
        forecast.append(Text(f'the high and low of day {at + 1}',
                             _from(weather, (15 + 88 * at, 311, 78, 18)),
                             ('centred', 'contrast'), flat=True))
    return {
        'forecast': tuple(forecast),
        'radar': (
            Text('the Forecast button', _from(weather, (314, 29, 96, 30)), button, inset=3),
            Text('the north mark', _from(weather, (26, 79, 40, 22)), ('contrast',)),
            Text('the scale of the rings', _from(weather, (26, 426, 140, 26)), ('contrast',)),
            Text('the time of the tile', _from(weather, (16, 470, 150, 22)),
                 ('contrast', 'size')),
            Text('the source of the tile', _from(weather, (261, 470, 160, 24)),
                 ('contrast', 'size')),
        ),
        'window': (
            Text('the tab of the window', _from(program, (2, 2, 146, 20)), ('clear', 'contrast'),
                 sides='tb'),
            Grid('the mode buttons', _from(program, (1, 30, 332, 44)), {panel}, (3,),
                 ('level', 'heights', 'labels', 'centred', 'clear', 'contrast'), inset=4),
            Text('the display', _from(program, (15, 76, 304, 68)), ('clear', 'contrast'), inset=2),
            Grid('the keys', _from(program, (1, 146, 332, 290)), {panel}, (4, 4, 4, 4, 4),
                 Grid.RULES, inset=5),
        ),
        'menu': (_menu(layout, panel, 13),),
        'keyboard': (
            Grid('the keys', (0, 400, edge, 200), {board}, (11, 11, 10, 10, 4),
                 ('gaps', 'level', 'labels', 'centred', 'clear', 'contrast'), inset=3, cut=True,
                 blank={(5, 4)}),
            Text('the name of the document', _from(editor, (180, 35, 200, 22)),
                 ('clear', 'contrast', 'size')),
            Text('the caret position in the status line', _from(editor, (6, 356, 100, 16)),
                 ('contrast', 'size')),
            Text('the encoding in the status line', _from(editor, (106, 356, 100, 16)),
                 ('contrast', 'size')),
        ),
        'news': (
            Text('the date of the first story', (119, 132, 170, 16), ('contrast',)),
            Text('the date of the second story', (27, 208, 200, 16), ('contrast',)),
            Text('the source of the article', (350, 98, 124, 22), button, inset=1),
            Text('the date of the article', (480, 98, 200, 22), ('contrast',)),
            Text('the headline', (340, 128, 440, 26), ('clear', 'contrast', 'size')),
            Text('the first line of the article', (340, 422, 450, 20), ('contrast',)),
            Text('the feed in the status line', (10, 527, 400, 23),
                 ('clear', 'contrast', 'size'), sides='tb'),
            Text('the story count in the status line', (600, 527, 222, 23),
                 ('clear', 'contrast', 'size'), sides='tb'),
        ),
        **_p4x_programs(layout, panel),
        **_p4x_widgets(layout, panel),
    }


def _p4x_programs(layout, panel):
    """The figures of the P4X's program states, for the programs
    ``layout`` places: each box is counted from the corner the layout puts
    the program's window at."""
    button, label, text = ('centred', 'clear', 'contrast'), ('clear', 'contrast', 'size'), \
        ('contrast', 'size')
    row = ('level', 'heights', 'labels', 'centred', 'clear', 'contrast')
    # A latched button draws its label a pixel right and down, so the rows
    # that hold one are not judged by ``centred``.
    lit = ('level', 'heights', 'labels', 'clear', 'contrast')

    def of(name, *figures):
        if name not in layout['apps']:
            return {}
        corner = layout['apps'][name][0]
        return {'app-' + name: tuple(kind(what, _from(corner, box), *rest, **more)
                                     for kind, what, box, rest, more in figures)}

    def one(kind, what, box, *rest, **more):
        return kind, what, box, rest, more
    return {
        **of('basic-launcher',
             one(Text, 'the heading', (17, 40, 200, 24), text),
             one(Grid, 'the buttons', (16, 263, 400, 34), {panel}, (3,), row, inset=4)),
        **of('browser',
             one(Text, 'the address', (143, 37, 528, 26), label, inset=2),
             one(Text, 'the Go button', (677, 36, 60, 28), button, inset=4),
             one(Grid, 'the bookmarks', (12, 67, 556, 26), {panel}, (8,), ('gaps', *row),
                 inset=3),
             one(Text, 'the heading of the page', (18, 104, 300, 20), text),
             one(Text, 'the first link of the page', (56, 250, 204, 20), ('contrast',)),
             one(Text, 'the title in the status line', (6, 452, 300, 20), label, sides='tb'),
             one(Text, 'the load in the status line', (638, 452, 104, 20), ('contrast',))),
        **of('datetime-prefs',
             one(Text, 'the label of the zone', (17, 362, 74, 30), label, sides='r', gap=APART),
             one(Text, 'the zone', (96, 363, 290, 28), text),
             one(Text, 'the hint', (17, 410, 470, 22), text)),
        **of('widgets-prefs',
             one(Text, 'the heading', (49, 44, 200, 20), text),
             one(Text, 'the label of the location', (241, 253, 59, 24), label, sides='r',
                 gap=APART),
             one(Text, 'the label of the unit', (241, 285, 64, 24), label, sides='r', gap=APART),
             one(Text, 'the label of the forecast', (241, 317, 64, 24), label, sides='r',
                 gap=APART),
             one(Text, 'the Apply button', (505, 252, 66, 26), button, inset=4),
             one(Text, 'the Sync Now button', (241, 352, 88, 26), button, inset=4),
             one(Text, 'the line of help', (15, 449, 580, 20), label, sides='tb')),
        **of('mouse-prefs',
             one(Text, 'the heading of the speed', (17, 42, 200, 20), text),
             one(Text, 'the heading of the cursor size', (17, 113, 250, 20), text),
             one(Grid, 'the cursor sizes', (17, 136, 346, 67), {panel}, (5,),
                 ('gaps', 'level', 'widths', 'heights', 'labels', 'centred', 'clear'),
                 inset=4)),
        **of('touch-prefs',
             one(Text, 'the heading', (17, 42, 200, 20), text),
             one(Grid, 'the choices', (17, 65, 326, 73), {panel}, (2,),
                 ('level', 'widths', 'heights', 'labels', 'centred', 'clear'), inset=4)),
        **of('image',
             one(Text, 'the heading of the empty view', (95, 223, 400, 18), text),
             one(Text, 'the first line of the hint', (95, 251, 700, 18), text),
             # The Widgets button of the desktop lies over the start of the line.
             one(Text, 'the status line', (138, 517, 380, 21), text)),
        **of('task-manager',
             one(Text, 'the Pause button', (535, 36, 70, 26), button, inset=4),
             one(Text, 'the heading of the processes', (50, 70, 80, 18), text),
             one(Text, 'the second process', (50, 121, 115, 18), text)),
        **of('vfs-explorer',
             one(Grid, 'the buttons of the path', (537, 40, 200, 28), {panel}, (3,), row,
                 inset=4),
             one(Text, 'the Expand Folder button', (302, 269, 132, 24), button, inset=4),
             one(Text, 'the path of the node', (328, 79, 200, 20), text),
             one(Text, 'the count of entries', (308, 136, 300, 20), text)),
        **of('orbit',
             one(Text, 'the label of the frame rate', (13, 166, 130, 22), label)),
        **of('magnify',
             one(Text, 'the button of less', (13, 38, 26, 28), button, inset=4),
             one(Text, 'the button of more', (79, 38, 26, 28), button, inset=4),
             one(Grid, 'the switches', (197, 38, 164, 28), {panel}, (3,), lit, inset=4),
             one(Text, 'the Copy button', (305, 331, 56, 26), button, inset=4),
             one(Text, 'the colour under the cross', (51, 326, 254, 20), text),
             one(Text, 'the place under the cross', (51, 348, 254, 18), text)),
    }


def _p4x_widgets(layout, panel):
    """The figures of the P4X's widget states, counted from the corner the
    layout puts a widget at."""
    corner = layout['widget']
    button = ('centred', 'clear', 'contrast')
    row = ('gaps', 'level', 'heights', 'labels', 'centred', 'clear', 'contrast')
    # A latched button draws its label a pixel right and down, so the rows
    # that hold one are not judged by ``centred``.
    lit = ('gaps', 'level', 'heights', 'labels', 'clear', 'contrast')

    def at(box):
        return _from(corner, box)
    return {
        'widget-clock': (
            Text('the Analog button', at((15, 107, 78, 26)), button, inset=4),
            Text('the Sec button', at((155, 107, 58, 26)), button, inset=4),
        ),
        'widget-calendar': (
            Text('the button of the month before', at((13, 38, 30, 26)), button, inset=4),
            Text('the button of the month after', at((203, 38, 30, 26)), button, inset=4),
            Text('the month', at((50, 38, 146, 22)), ('contrast', 'size')),
            Text('the days of the week', at((14, 64, 218, 18)), ('contrast',)),
            Text('the selected date', at((12, 206, 146, 24)), ('contrast', 'size')),
            Text('the Today button', at((161, 205, 72, 26)), ('contrast',), inset=4),
        ),
        'widget-pomodoro': (
            Grid('the modes', at((14, 38, 238, 30)), {panel}, (3,), lit, inset=4),
            Text('the time left', at((100, 114, 68, 20)), ('contrast', 'size'), flat=True),
            Text('the mode under the time', at((105, 136, 60, 16)), ('contrast',), flat=True),
            Text('the count of sessions', at((170, 194, 84, 20)), ('contrast', 'size')),
            Grid('the buttons', at((14, 228, 238, 28)), {panel}, (3,), row, inset=4),
        ),
        'widget-timer': (
            Text('the heading', at((14, 34, 120, 20)), ('contrast', 'size')),
            Text('the hint of the heading', at((170, 34, 104, 20)), ('contrast',)),
            Text('the label of the first timer', at((22, 68, 120, 14)), ('contrast',)),
            Text('the time of the first timer', at((22, 82, 120, 18)), ('contrast', 'size')),
            Grid('the presets', at((14, 260, 258, 30)), {panel}, (5,), ('widths', *lit),
                 inset=4),
        ),
        'widget-stopwatch': (
            Text('the heading', at((14, 34, 130, 20)), ('contrast', 'size')),
            Text('the state', at((190, 34, 64, 20)), ('contrast',)),
            Text('the time', at((15, 62, 236, 60)), ('centred', 'contrast', 'size'), inset=3),
            Grid('the buttons', at((14, 128, 238, 34)), {panel}, (3,), row, inset=4),
            Text('the hint of the laps', at((15, 170, 236, 90)), ('centred', 'contrast'),
                 inset=3),
        ),
        'widget-sketch': (
            Text('the button of the brush', at((191, 36, 46, 26)), button, inset=4),
            Text('the Clr button', at((243, 36, 44, 26)), button, inset=4),
            Text('the hint of the canvas', at((15, 68, 272, 200)), ('centred', 'contrast'),
                 inset=2),
        ),
    }


def _ra8p1(theme):
    """The figures of the EK-RA8P1's states under ``theme``: those the P4X
    has for the same states, whose windows the board's layout puts at the
    P4X's corners, less each figure of a program that meets a rectangle the
    board's layout leaves out of the program's state.  The board's menu
    has 12 rows."""
    layout, has = states.LAYOUTS['ra8p1'], states.checks('ra8p1')
    figures = {'menu': (_menu(layout, P4X_GROUNDS[theme][0], 12),)}
    for state, declared in _p4x(theme).items():
        if state not in has or state in figures:
            continue
        corner, masks = layout['apps'].get(state.removeprefix('app-'), ((0, 0), ()))
        left_out = [_from(corner, mask) for mask in masks]
        figures[state] = tuple(figure for figure in declared
                               if not any(_overlap(figure.box, mask) for mask in left_out))
    return figures


# The S31 Korvo-1's panel, and the Widgets button the desktop draws with
# its shadow over the windows at the panel's bottom left.
S31_PANEL = (800, 480)
S31_WIDGETS_BUTTON = (12, 440, 124, 30)


def _s31(theme):
    """The figures of the S31 Korvo-1's states under ``theme``: those the
    P4X has for the same programs and widgets, counted from the corners the
    board's layout gives, less each figure that is not whole on the panel
    or meets a rectangle the layout leaves out of its state, the Deskbar
    with the strip under it, the Trash or the Widgets button.  The Trash is
    left out beside the heading of the Widgets settings, whose box ends
    before it here.

    The board's menu has slots of 25 pixels.  The row of its board is
    followed by the form the board publishes, which the Deskbar lists
    without an icon: the rows above the form and those under it are two
    lists, and the form a line of text between them."""
    layout, has = states.LAYOUTS['esp32s31_korvo1'], states.checks('esp32s31_korvo1')
    panel = P4X_GROUNDS[theme][0]
    deskbar, strip = layout['deskbar'], layout['strip']
    edge = strip[0] - layout['shadow']
    covered = [(deskbar[0], deskbar[1], deskbar[2], strip[1] - deskbar[1]),
               (edge, strip[1], S31_PANEL[0] - edge, strip[3]), layout['trash'],
               S31_WIDGETS_BUTTON]

    def shown(figure, masks):
        x, y, w, h = figure.box
        return (0 <= x and 0 <= y and x + w <= S31_PANEL[0] and y + h <= S31_PANEL[1]
                and not any(_overlap(figure.box, mask) for mask in (*covered, *masks)))
    reach, slot = 175, 25
    figures = {'menu': (
        _menu(layout, panel, 10, reach, slot, slots=11),
        Text('the form of the board',
             (strip[0] - reach, deskbar[1] + 43 + 11 * slot, edge - strip[0] + reach, slot),
             ('contrast', 'size')),
        # A separator, Recent folders, a separator and Shut down.
        _menu(layout, panel, 2, reach, slot, above=12, slots=4, name='the rows under the form'),
    )}
    for state, declared in {**_p4x_programs(layout, panel),
                            **_p4x_widgets(layout, panel)}.items():
        if state not in has:
            continue
        corner, masks = layout['apps'].get(state.removeprefix('app-'), ((0, 0), ()))
        left_out = [_from(corner, mask) for mask in masks]
        figures[state] = tuple(figure for figure in declared if shown(figure, left_out))
    corner = layout['apps']['widgets-prefs'][0]
    figures['app-widgets-prefs'] = (
        Text('the heading', _from(corner, (49, 44, 76, 20)), ('contrast', 'size')),)
    return figures


def _themes(board_figures):
    """The figures of a board's states in both themes: ``board_figures``
    gives those of a theme, and a state has a dark twin where
    tikusurface-screens captures one."""
    light, dark = board_figures('light'), board_figures('dark')
    captured = {key for key, _label in states.CATEGORIES}
    return {**light, **{states.DARK + key: figures for key, figures in dark.items()
                        if states.DARK + key in captured}}


FIGURES = {'p4x_function_ev': _themes(_p4x), 'ra8p1': _themes(_ra8p1),
           'esp32s31_korvo1': _themes(_s31)}

_LABELS = {'forecast': 'Forecast in Hourly, and the desktop around it',
           'window': 'The Calculator', 'keyboard': 'The touch keyboard under the editor',
           'news': 'The news reader'}


def _label(key, label):
    """What the suite calls the state ``key`` that tikusurface-screens
    labels ``label``: a dark twin has the words of its state and those of
    the dark theme."""
    if key.startswith(states.DARK):
        return _label(key[len(states.DARK):], label[:-len(states.DARK_LABEL)]) + states.DARK_LABEL
    return _LABELS.get(key, label)


# The check of the pictures, then the states a board has figures for, in the
# order tikusurface-screens captures them.
CATEGORIES = (
    ('references', 'The pictures are those of their records'),
    *((key, _label(key, label)) for key, label in states.CATEGORIES
      if any(key in figures for figures in FIGURES.values())),
)


def held(directory, state):
    """The reference of ``state`` in ``directory`` as ``(picture, masks)``.
    Raises ValueError when a file is missing or the picture is not the one
    the record names."""
    return _held(directory, state)[:2]


def _held(directory, state):
    """As held(), with the digest the record gives the picture."""
    record = screens.load_reference(Path(directory) / f'{state}.json')
    path = Path(directory) / f'{state}.png'
    if not path.is_file():
        raise ValueError(f'no picture at {path}')
    frame = screens.unpng(path.read_bytes())
    if ((frame.width, frame.height) != (record['width'], record['height'])
            or screens.digest(frame, record['masks']) != record['sha256']):
        raise ValueError(f'{path} does not hash as the record beside it says')
    return Picture(frame), record['masks'], record['sha256']


def judge(figures, picture, masks):
    """Judge ``figures`` in ``picture``, whose pixels inside ``masks`` are
    not the panel's.  Returns one dict a figure: ``name``, ``measured`` and
    ``broken``.  A figure whose box meets a mask is not measured and has
    that as its one broken rule."""
    rows = []
    for figure in figures:
        met = [list(mask) for mask in masks if _overlap(figure.box, mask)]
        if met:
            measured, broken = None, [f'its place {_at(figure.box)} meets the left-out {met[0]}']
        else:
            measured, broken = figure.judge(picture)
        rows.append({'name': figure.name, 'measured': measured, 'broken': broken})
    return rows


def checks(board):
    """Return the keys of CATEGORIES ``board`` has: ``references``, then
    the states it has figures for."""
    return [key for key, _label in CATEGORIES
            if key == 'references' or key in FIGURES.get(board, ())]


def refusal(selected, board):
    """Return why ``selected`` cannot be judged for ``board``, or None."""
    keys = [key for key, _label in CATEGORIES]
    unknown = sorted(key for key in selected if key not in keys)
    if unknown:
        return 'unknown state: ' + ', '.join(unknown)
    if board not in FIGURES:
        return f'no figures are declared for board {board}'
    absent = [key for key in keys if key in selected and key not in checks(board)]
    if absent:
        return ', '.join(absent) + f': no figures are declared for board {board}'
    return None


def run(board, selected, references=states.REFERENCES, finished=None):
    """Judge the figures of the selected states of ``board`` in the
    references under ``references``/<board>.

    ``references`` comes first: it passes when each state with figures has
    a picture that hashes as its record says.  A state whose reference
    failed that is ``blocked``.  A state is ``passed`` when no rule of its
    figures is broken and ``failed`` otherwise; its ``detail`` is what
    judge() returned and its ``sha256`` the digest of the picture it was
    judged in.  Returns one dict a category with ``key``, ``status`` and
    ``detail``; ``finished`` is called with each.
    """
    results = []

    def done(key, status, detail, **more):
        results.append({'key': key, 'status': status, 'detail': detail, **more})
        if finished:
            finished(results[-1])
    directory = Path(references) / board
    loaded, missing = {}, {}
    for state in FIGURES[board]:
        try:
            loaded[state] = _held(directory, state)
        except (OSError, ValueError) as e:
            missing[state] = str(e)
    if missing:
        done('references', 'failed', '; '.join(missing[state] for state in sorted(missing)))
    else:
        done('references', 'passed', f'{len(loaded)} pictures in {directory}')
    for key in checks(board)[1:]:
        if key not in selected:
            continue
        if key in missing:
            done(key, 'blocked', missing[key])
            continue
        picture, masks, digest = loaded[key]
        rows = judge(FIGURES[board][key], picture, masks)
        done(key, 'failed' if any(row['broken'] for row in rows) else 'passed', rows,
             sha256=digest)
    return results


def sentences(rows):
    """One line a figure of ``rows`` with a broken rule: its name and the
    broken rules."""
    return [f'{row["name"]}: {"; ".join(row["broken"])}' for row in rows if row['broken']]


def render(results):
    """The figures of ``results`` as a Markdown table: state, figure, what
    was measured and the count of broken rules."""
    lines = ['| State | Figure | Measured | Broken rules |', '|---|---|---|---:|']
    for result in results:
        if not isinstance(result['detail'], list):
            continue
        for row in result['detail']:
            lines.append(f'| {result["key"]} | {row["name"]} | {row["measured"] or "not found"} | '
                         f'{len(row["broken"])} |')
    return '\n'.join(lines)
