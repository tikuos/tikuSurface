#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# proofs.py - Defects the host checks must fail under
#
# Names source changes that tikusurface-host must report as failed tests,
# and the files that make up the test of each of its categories.
#
# SPDX-License-Identifier: Apache-2.0

"""Defects for ``tikubench run tikusurface-host --expect-fail <id>`` and the test files of each category."""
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


def categories(prefix, surface):
    """Return one row per category of SOURCES for TikuBench: its key
    ``tikusurface-host:<name>``, the suite, and the files that match its
    patterns in the checkout ``surface``, sorted, each under ``prefix``."""
    rows = []
    for name, patterns in SOURCES.items():
        found = sorted({os.path.relpath(path, surface) for pattern in patterns
                        for path in glob.glob(os.path.join(surface, pattern))
                        if os.path.isfile(path)})
        rows.append({'key': f'{SUITE}:{name}', 'suite': SUITE,
                     'sources': tuple(os.path.join(prefix, path) for path in found)})
    return tuple(rows)


def defects(prefix):
    """Return each defect as the fields of TikuBench's Defect, in its order:
    id, suite, categories, boards, summary, edits and assertions, with the
    edited file under ``prefix``."""
    return tuple((ident, SUITE, (f'{SUITE}:{category}',), ('any',), summary,
                  ((os.path.join(prefix, path), old, new),), (failed,))
                 for ident, category, summary, (path, old, new), failed in DEFECTS)
