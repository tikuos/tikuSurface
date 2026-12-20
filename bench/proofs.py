#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# proofs.py - Defects the host and board checks must fail under
#
# Names source changes that tikusurface-host must report as failed tests and
# tikusurface-seeded as failed checks, and the files of each category's test.
#
# SPDX-License-Identifier: Apache-2.0

"""Defects for ``tikubench run <suite> --expect-fail <id>`` and the test files of each category.

DEFECTS are for ``tikusurface-host``.  BOARD_DEFECTS are firmware changes for
``tikusurface-seeded``, which runs a category of a board suite on an image
built with the change.
"""
import glob
import os

SUITE = 'tikusurface-host'

# The files of each category's test, as patterns relative to the checkout.
# A change to one of them makes an earlier proof in that category stale.
SOURCES = {
    'check': ('Makefile', 'tests/test_*.py'),
    'host': ('mk/host.mk', 'tests/*.c', 'tests/*.h'),
    'tikuos': ('mk/tikuos-test.mk', 'tests/*.c', 'tests/*.h', 'tests/tikuos/*'),
    'asan': ('mk/host.mk', 'tests/*.c', 'tests/*.h'),
}

# Id, category, the defect in one line, the file with its text before and
# after, and the failed test as host.failures() names it.
DEFECTS = (
    ('surface-record-range', 'check',
     'A record field one above its range is accepted',
     ('bench/driver.py', '(self.hi is not None and number > self.hi)',
      '(self.hi is not None and number > self.hi + 1)'),
     'test_bench_driver.RecordTests.test_out_of_range_value_fails'),
    ('surface-difference-low-byte', 'check',
     'Two pixels that differ in the low byte alone compare equal',
     ('bench/screens.py', '                if mine[2 * x:2 * x + 2] != theirs[2 * x:2 * x + 2]:',
      '                if mine[2 * x:2 * x + 1] != theirs[2 * x:2 * x + 1]:'),
     'test_bench_screens.DifferenceTests.test_change_in_the_low_byte_alone_is_counted'),
    ('surface-capture-row-cut', 'tikuos',
     'A capture page ends a row that did not fit in it',
     ('desktop/runtime.c', "        if (x < SURFACE_DESKTOP_W) break;\n        buffer[at++] = '\\n';",
      "        buffer[at++] = '\\n';"),
     'tests/tikuos/test_desktop_requests.c: held_capture: '
     'surface_runtime_capture_read(small, head_len + row0_len) == (int)head_len'),
    ('surface-capture-seek-row', 'tikuos',
     'capture=row:N written to /surface/control seeks row 0',
     ('platform/tikuos/diagnostics.c',
      'return surface_runtime_capture_seek(row) ? TIKU_VFS_OK : TIKU_VFS_EINVAL;',
      'return surface_runtime_capture_seek(0) ? TIKU_VFS_OK : TIKU_VFS_EINVAL;'),
     'tests/test_ui_vfs.c: main: capture_row_asked == 65535u'),
    ('surface-present-error-kept', 'host',
     'A presentation that ends in an error leaves the presenter accepting frames',
     ('platform/tikuos/presentation.c',
      '    if (result == TIKU_PRESENT_ERROR) p->failed = 1;\n    if (p->source.owner',
      '    if (p->source.owner'),
     'tests/test_presentation.c: refusals_and_errors: '
     'p.failed && tiku_framebuffer_begin(frame, NULL)'),
)


SEEDED = 'tikusurface-seeded'
BOARD = 'p4x_function_ev'
_BOARD_COMMON = ('bench/__init__.py', 'bench/driver.py', 'bench/programs.py', 'bench/run.py',
                 'bench/seeded.py', 'bench/fixtures/*')
# The files of a board category's test, by the suite the category is from.
BOARD_SOURCES = {
    'tikusurface-run': _BOARD_COMMON,
    'tikusurface-bench': (*_BOARD_COMMON, 'bench/timing.py', 'bench/baselines/*'),
    'tikusurface-screens': (*_BOARD_COMMON, 'bench/screens.py', 'bench/states.py',
                            f'bench/references/{BOARD}/*'),
}

# Each row: id, the suite and category that must fail, the defect in a line,
# the edit, and the failed check as bench/run.py or bench/timing.py names it.
BOARD_DEFECTS = (
    ('surface-press-frame-kept', 'tikusurface-bench', 'press',
     'A press shown by a frame names no frame in input_timing',
     ('desktop/runtime.c', '        rt.frame.input_frame = rt.frame.completed;\n', ''),
     'a frame is named for a press'),
    ('surface-drag-not-tracked', 'tikusurface-run', 'drag',
     'A widget held and moved stays where it was pressed',
     ('desktop/widgets.c',
      '            (void)tiku_workspace_track(widget_ws, ev->x, ev->y);\n', ''),
     'Weather follows the pointer during a held drag'),
    ('surface-radar-image-kept', 'tikusurface-run', 'radar',
     'Radar keeps its decoded tile after the return to Forecast',
     ('desktop/weather_radar.c',
      '    release_image(&radar.image);\n    radar = (struct radar_state)',
      '    radar = (struct radar_state)'),
     'Radar frees its image on the return to Forecast'),
    ('surface-news-anchor-moved', 'tikusurface-run', 'workload-news',
     'The text of a News article moves when its photo arrives above it',
     ('desktop/news.c',
      '        st->doc_scroll += delta;\n        if (st->doc_down) st->doc_down_scroll += delta;',
      '        if (st->doc_down) st->doc_down_scroll += delta;'),
     'News keeps the reading place when the photo arrives'),
    ('surface-screen-row-cut', 'tikusurface-screens', 'rest',
     'A capture page read on the board ends a row that did not fit in it',
     ('desktop/runtime.c', "        if (x < SURFACE_DESKTOP_W) break;\n        buffer[at++] = '\\n';",
      "        buffer[at++] = '\\n';"),
     'each page of a capture is whole rows'),
)


def _files(prefix, surface, patterns):
    """Return the files of ``surface`` that match ``patterns``, sorted, each
    under ``prefix``."""
    found = sorted({os.path.relpath(path, surface) for pattern in patterns
                    for path in glob.glob(os.path.join(surface, pattern))
                    if os.path.isfile(path)})
    return tuple(os.path.join(prefix, path) for path in found)


def categories(prefix, surface):
    """Return one row per category for TikuBench: its key, its suite and the
    files of its test in the checkout ``surface``, each under ``prefix``.
    The rows are ``tikusurface-host:<name>`` for each name of SOURCES, then
    ``tikusurface-seeded:<suite>/<category>`` for each board category a
    defect names, with ``supported_boards``, the board it runs on."""
    rows = [{'key': f'{SUITE}:{name}', 'suite': SUITE,
             'sources': _files(prefix, surface, patterns)}
            for name, patterns in SOURCES.items()]
    named = dict.fromkeys((origin, category)
                          for _id, origin, category, _summary, _edit, _failed in BOARD_DEFECTS)
    rows += [{'key': f'{SEEDED}:{origin}/{category}', 'suite': SEEDED,
              'supported_boards': (BOARD,),
              'sources': _files(prefix, surface, BOARD_SOURCES[origin])}
             for origin, category in named]
    return tuple(rows)


def defects(prefix):
    """Return each defect as the fields of TikuBench's Defect, in its order:
    id, suite, categories, boards, summary, edits and assertions, with the
    edited file under ``prefix``; DEFECTS, then BOARD_DEFECTS."""
    host = tuple((ident, SUITE, (f'{SUITE}:{category}',), ('any',), summary,
                  ((os.path.join(prefix, path), old, new),), (failed,))
                 for ident, category, summary, (path, old, new), failed in DEFECTS)
    return host + tuple(
        (ident, SEEDED, (f'{SEEDED}:{origin}/{category}',), (BOARD,), summary,
         ((os.path.join(prefix, path), old, new),), (failed,))
        for ident, origin, category, summary, (path, old, new), failed in BOARD_DEFECTS)
