#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# test_bench_proofs.py - Host defect catalog tests
#
# Checks that each defect of bench/proofs.py edits text that occurs once,
# names a test that exists and belongs to a category with test files.
#
# SPDX-License-Identifier: Apache-2.0

"""Each defect names an edit that applies, a category with test files and a test or check that exists."""
import importlib.util
import json
from pathlib import Path
import re
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('surface_bench_proofs', ROOT / 'bench/proofs.py')
proofs = importlib.util.module_from_spec(spec)
spec.loader.exec_module(proofs)


class CatalogTests(unittest.TestCase):
    def test_each_edit_replaces_text_that_occurs_once(self):
        for ident, _category, summary, (path, old, new), _failed in proofs.DEFECTS:
            with self.subTest(defect=ident):
                self.assertRegex(ident, r'^surface(-[a-z0-9]+)+$')
                self.assertTrue(summary)
                self.assertEqual(1, (ROOT / path).read_text().count(old))
                self.assertNotEqual(old, new)
                self.assertNotIn(path.split('/')[0], ('tests', 'foundation'))
        idents = [row[0] for row in proofs.DEFECTS]
        self.assertEqual(len(idents), len(set(idents)))
        self.assertEqual(5, len(idents))

    def test_each_defect_names_a_test_of_its_category(self):
        for ident, category, _summary, _edit, failed in proofs.DEFECTS:
            with self.subTest(defect=ident):
                files = {row['key']: row['sources']
                         for row in proofs.categories('', str(ROOT))}[f'tikusurface-host:{category}']
                if ': ' in failed:
                    path, function, expression = failed.split(': ', 2)
                    text = (ROOT / path).read_text()
                    self.assertIn(f'assert({expression});', text)
                    self.assertRegex(text, rf'(?m)^(static void|int) {function}\(')
                else:
                    module, case, test = failed.split('.')
                    path = f'tests/{module}.py'
                    text = (ROOT / path).read_text()
                    self.assertRegex(text, rf'(?m)^class {case}\(')
                    self.assertRegex(text, rf'(?m)^    def {test}\(self\):')
                self.assertIn(path, files)

    def test_categories_list_the_files_that_match_under_the_prefix(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            for path in ('Makefile', 'tests/test_b.py', 'tests/test_a.py', 'tests/helper.py',
                         'tests/a.c', 'tests/a.h', 'tests/tikuos/t.c', 'tests/tikuos/deep/x.c',
                         'mk/host.mk', 'mk/tikuos-test.mk', 'tests/test_dir.py/inside.py',
                         'bench/__init__.py', 'bench/run.py', 'bench/timing.py', 'bench/states.py',
                         'bench/gate.py', 'bench/fixtures/feed.xml', 'bench/fixtures/deep/x.pyc',
                         'bench/baselines/b.json', 'bench/references/p4x_function_ev/rest.png',
                         'bench/references/other/rest.png'):
                (base / path).parent.mkdir(parents=True, exist_ok=True)
                (base / path).write_text('x')
            rows = proofs.categories('tikuSurface', tmp)
            self.assertEqual(['tikusurface-host:check', 'tikusurface-host:host',
                              'tikusurface-host:tikuos', 'tikusurface-host:asan',
                              'tikusurface-seeded:tikusurface-bench/press',
                              'tikusurface-seeded:tikusurface-run/drag',
                              'tikusurface-seeded:tikusurface-run/radar',
                              'tikusurface-seeded:tikusurface-run/workload-news',
                              'tikusurface-seeded:tikusurface-screens/rest'],
                             [row['key'] for row in rows])
            self.assertEqual(('tikuSurface/bench/__init__.py', 'tikuSurface/bench/fixtures/feed.xml',
                              'tikuSurface/bench/references/p4x_function_ev/rest.png',
                              'tikuSurface/bench/run.py', 'tikuSurface/bench/states.py'),
                             rows[8]['sources'])
            self.assertEqual(['tikusurface-host'] * 4 + ['tikusurface-seeded'] * 5,
                             [row['suite'] for row in rows])
            self.assertEqual([None] * 4 + [('p4x_function_ev',)] * 5,
                             [row.get('supported_boards') for row in rows])
            self.assertEqual(('tikuSurface/bench/__init__.py', 'tikuSurface/bench/baselines/b.json',
                              'tikuSurface/bench/fixtures/feed.xml', 'tikuSurface/bench/run.py',
                              'tikuSurface/bench/timing.py'), rows[4]['sources'])
            self.assertEqual(('tikuSurface/bench/__init__.py', 'tikuSurface/bench/fixtures/feed.xml',
                              'tikuSurface/bench/run.py'), rows[5]['sources'])
            self.assertEqual(rows[5]['sources'], rows[7]['sources'])
            got = {row['key'].split(':')[1]: row['sources'] for row in rows}
            self.assertEqual(('tikuSurface/Makefile', 'tikuSurface/tests/test_a.py',
                              'tikuSurface/tests/test_b.py'), got['check'])
            self.assertEqual(('tikuSurface/mk/host.mk', 'tikuSurface/tests/a.c',
                              'tikuSurface/tests/a.h'), got['host'])
            self.assertEqual(got['host'], got['asan'])
            self.assertEqual(('tikuSurface/mk/tikuos-test.mk', 'tikuSurface/tests/a.c',
                              'tikuSurface/tests/a.h', 'tikuSurface/tests/tikuos/t.c'),
                             got['tikuos'])
            self.assertEqual((), proofs.categories('p', str(base / 'none'))[0]['sources'])

    def test_checkout_has_test_files_for_every_category(self):
        for row in proofs.categories('', str(ROOT)):
            self.assertGreater(len(row['sources']), 2, row['key'])
            self.assertEqual(sorted(row['sources']), list(row['sources']))

    def test_screen_categories_take_the_references_of_the_board(self):
        self.assertEqual(('bench/screens.py', 'bench/states.py', 'bench/references/p4x_function_ev/*'),
                         proofs.BOARD_SOURCES['tikusurface-screens'][-3:])
        for origin, patterns in proofs.BOARD_SOURCES.items():
            with self.subTest(origin=origin):
                self.assertEqual(('bench/__init__.py', 'bench/driver.py', 'bench/programs.py',
                                  'bench/run.py', 'bench/seeded.py', 'bench/fixtures/*'),
                                 patterns[:6])
                for pattern in patterns:
                    self.assertTrue(list(ROOT.glob(pattern)), pattern)

    def test_each_board_edit_replaces_firmware_text_that_occurs_once(self):
        for ident, origin, _category, summary, (path, old, new), _failed in proofs.BOARD_DEFECTS:
            with self.subTest(defect=ident):
                self.assertRegex(ident, r'^surface(-[a-z0-9]+)+$')
                self.assertTrue(summary)
                self.assertEqual(1, (ROOT / path).read_text().count(old))
                self.assertNotEqual(old, new)
                self.assertIn(path.split('/')[0], ('desktop', 'platform'))
                self.assertIn(origin, proofs.BOARD_SOURCES)
        idents = [row[0] for row in proofs.DEFECTS + proofs.BOARD_DEFECTS]
        self.assertEqual(len(idents), len(set(idents)))
        self.assertEqual(5, len(proofs.BOARD_DEFECTS))

    def test_each_board_defect_names_a_category_and_a_check_of_its_suite(self):
        # The file that lists a suite's categories and the one that names the check.
        modules = {'tikusurface-run': ('bench/run.py', 'bench/run.py'),
                   'tikusurface-bench': ('bench/timing.py', 'bench/timing.py'),
                   'tikusurface-screens': ('bench/states.py', 'bench/screens.py')}
        for ident, origin, category, _summary, _edit, failed in proofs.BOARD_DEFECTS:
            with self.subTest(defect=ident):
                listed, text = ((ROOT / path).read_text() for path in modules[origin])
                self.assertRegex(listed, rf"(?m)^    \('{re.escape(category)}', '")
                named = re.findall(rf"(?m)^([A-Z_]+) = '{re.escape(failed)}'$", text)
                self.assertEqual(1, len(named), failed)
                self.assertEqual(1, len(re.findall(rf'\b{named[0]}\)', text)), named)

    def test_each_proof_the_policy_asks_for_is_the_category_of_a_defect(self):
        policy = json.loads((ROOT / 'bench/policy/p4x_qualification.json').read_text())
        proved = {row[2][0] for row in proofs.defects('')}
        self.assertLessEqual(proved, {row['key'] for row in proofs.categories('', str(ROOT))})
        asked = [key for row in policy['rows'] for key in row.get('proofs', ())]
        self.assertEqual(8, len(asked))
        for key in asked:
            self.assertIn(key, proved)
        for row in policy['rows']:
            with self.subTest(suite=row['suite']):
                host = row['suite'] == 'tikusurface-host'
                for key in row.get('proofs', ()):
                    self.assertTrue(key.startswith(
                        'tikusurface-host:' if host else f'tikusurface-seeded:{row["suite"]}/'), key)

    def test_defects_take_the_fields_of_a_tikubench_defect(self):
        rows = proofs.defects('tikuSurface')
        self.assertEqual(len(proofs.DEFECTS) + len(proofs.BOARD_DEFECTS), len(rows))
        self.assertEqual(
            ('surface-press-frame-kept', 'tikusurface-seeded',
             ('tikusurface-seeded:tikusurface-bench/press',), ('p4x_function_ev',),
             'A press shown by a frame names no frame in input_timing',
             (('tikuSurface/desktop/runtime.c',
               '        rt.frame.input_frame = rt.frame.completed;\n', ''),),
             ('a frame is named for a press',)), rows[len(proofs.DEFECTS)])
        self.assertEqual({'tikusurface-host': 5, 'tikusurface-seeded': 5},
                         {suite: sum(row[1] == suite for row in rows)
                          for suite in ('tikusurface-host', 'tikusurface-seeded')})
        self.assertEqual(
            ('surface-record-range', 'tikusurface-host', ('tikusurface-host:check',), ('any',),
             'A record field one above its range is accepted',
             (('tikuSurface/bench/driver.py', '(self.hi is not None and number > self.hi)',
               '(self.hi is not None and number > self.hi + 1)'),),
             ('test_bench_driver.RecordTests.test_out_of_range_value_fails',)), rows[0])
        self.assertEqual({'check': 2, 'tikuos': 2, 'host': 1},
                         {name: sum(row[2] == (f'tikusurface-host:{name}',) for row in rows)
                          for name in ('check', 'tikuos', 'host')})
        for row in rows:
            self.assertTrue(row[5][0][0].startswith('tikuSurface/'))


if __name__ == '__main__':
    unittest.main()
