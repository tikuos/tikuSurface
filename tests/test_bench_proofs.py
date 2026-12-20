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

"""Each host defect names an edit that applies, a category with test files and a test that exists."""
import importlib.util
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
                         'mk/host.mk', 'mk/tikuos-test.mk', 'tests/test_dir.py/inside.py'):
                (base / path).parent.mkdir(parents=True, exist_ok=True)
                (base / path).write_text('x')
            rows = proofs.categories('tikuSurface', tmp)
            self.assertEqual(['tikusurface-host:check', 'tikusurface-host:host',
                              'tikusurface-host:tikuos', 'tikusurface-host:asan'],
                             [row['key'] for row in rows])
            self.assertEqual({'tikusurface-host'}, {row['suite'] for row in rows})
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

    def test_defects_take_the_fields_of_a_tikubench_defect(self):
        rows = proofs.defects('tikuSurface')
        self.assertEqual(len(proofs.DEFECTS), len(rows))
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
