#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# test_bench_host.py - Host check runner tests
#
# Checks the order, commands, logs, selection and blocking of the categories
# that tikusurface-host runs, with make replaced by a script.
#
# SPDX-License-Identifier: Apache-2.0

"""The host check runner runs categories in order and blocks the dependents of a failure."""
import importlib.util
from pathlib import Path
import subprocess
import tempfile
import time
import unittest
from unittest import mock

spec = importlib.util.spec_from_file_location('surface_bench_host',
        Path(__file__).resolve().parents[1] / 'bench/host.py')
host = importlib.util.module_from_spec(spec)
spec.loader.exec_module(host)

ORDER = ['check', 'sdk', 'host', 'tikuos', 'asan']


class Make:
    """Record each command, write a log line and return the exit code scripted for its category."""

    def __init__(self, codes=None, raises=None):
        self.codes = codes or {}
        self.raises = raises or {}
        self.calls = []

    def __call__(self, argv, log, timeout):
        key = Path(log).stem
        self.calls.append((key, argv, timeout))
        Path(log).write_text('make output for ' + key + '\n')
        if key in self.raises:
            raise self.raises[key]
        return self.codes.get(key, 0)


class HostRunnerTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.logs = Path(self.tmp.name) / 'logs'

    def tearDown(self):
        self.tmp.cleanup()

    def run_host(self, make, selected=None, **kw):
        return host.run('/s', '/os', str(self.logs), selected, execute=make, **kw)

    def test_categories_run_in_order_with_their_commands(self):
        make = Make()
        results = self.run_host(make)
        self.assertEqual(ORDER, [key for key, _argv, _t in make.calls])
        self.assertEqual([['make', '-C', '/s', 'check'], ['make', '-C', '/s', 'sdk-host'],
                          ['make', '-C', '/s', 'test-host'],
                          ['make', '-C', '/s', 'test-tikuos', 'test-display', 'test-input',
                           'test-settings', 'TIKUOS_ROOT=/os'],
                          ['make', '-C', '/s', 'test-asan']],
                         [argv for _key, argv, _t in make.calls])
        self.assertEqual(ORDER, [r['key'] for r in results])
        for r in results:
            self.assertEqual(('passed', 0), (r['status'], r['rc']))
            self.assertEqual(str(self.logs / (r['key'] + '.log')), r['log'])
            self.assertTrue(Path(r['log']).is_file())

    def test_failed_sdk_blocks_the_categories_that_need_it(self):
        make = Make({'sdk': 2})
        results = {r['key']: r for r in self.run_host(make)}
        self.assertEqual(['check', 'sdk'], [key for key, _argv, _t in make.calls])
        self.assertEqual(('passed', 0), (results['check']['status'], results['check']['rc']))
        self.assertEqual(('failed', 2, 'exit 2'),
                         (results['sdk']['status'], results['sdk']['rc'], results['sdk']['reason']))
        for key in ('host', 'tikuos', 'asan'):
            self.assertEqual(('blocked', None, None),
                             (results[key]['status'], results[key]['rc'], results[key]['log']))
            self.assertIn('sdk', results[key]['reason'])

    def test_failed_check_blocks_nothing(self):
        make = Make({'check': 2})
        results = self.run_host(make)
        self.assertEqual(ORDER, [key for key, _argv, _t in make.calls])
        self.assertEqual(['failed', 'passed', 'passed', 'passed', 'passed'],
                         [r['status'] for r in results])

    def test_failed_asan_keeps_its_exit_code_and_log(self):
        results = self.run_host(Make({'asan': 2}))
        asan = results[-1]
        self.assertEqual(('asan', 'failed', 2), (asan['key'], asan['status'], asan['rc']))
        self.assertEqual('make output for asan\n', Path(asan['log']).read_text())
        self.assertEqual(['passed'] * 4, [r['status'] for r in results[:4]])

    def test_timeout_fails_the_category_and_blocks_its_dependents(self):
        make = Make(raises={'sdk': subprocess.TimeoutExpired(['make'], 5)})
        results = {r['key']: r for r in self.run_host(make, timeout=5)}
        self.assertEqual(('failed', None), (results['sdk']['status'], results['sdk']['rc']))
        self.assertIn('timed out after 5 s', results['sdk']['reason'])
        self.assertEqual('blocked', results['asan']['status'])
        self.assertEqual({5}, {t for _key, _argv, t in make.calls})

    def test_command_that_cannot_start_fails_its_category(self):
        make = Make(raises={'check': FileNotFoundError(2, 'No such file', 'make')})
        results = self.run_host(make)
        self.assertEqual(('failed', None), (results[0]['status'], results[0]['rc']))
        self.assertIn('FileNotFoundError', results[0]['reason'])

    def test_selection_runs_the_named_categories_in_contract_order(self):
        make = Make()
        results = self.run_host(make, ['asan', 'check'])
        self.assertEqual(['check', 'asan'], [key for key, _argv, _t in make.calls])
        self.assertEqual(['check', 'asan'], [r['key'] for r in results])

    def test_unselected_prerequisite_blocks_nothing(self):
        make = Make()
        results = self.run_host(make, ['asan'])
        self.assertEqual([('asan', 'passed')], [(r['key'], r['status']) for r in results])

    def test_unknown_category_is_refused_before_anything_runs(self):
        make = Make()
        with self.assertRaisesRegex(ValueError, 'nope'):
            self.run_host(make, ['check', 'nope'])
        self.assertEqual([], make.calls)

    def test_callbacks_see_each_category_start_and_finish(self):
        events = []
        self.run_host(Make({'sdk': 2}), started=lambda key: events.append(('start', key)),
                      finished=lambda r: events.append((r['status'], r['key'])))
        self.assertEqual([('start', 'check'), ('passed', 'check'), ('start', 'sdk'),
                          ('failed', 'sdk'), ('blocked', 'host'), ('blocked', 'tikuos'),
                          ('blocked', 'asan')], events)

    def test_blocked_category_blocks_its_own_dependents(self):
        chain = host.CATEGORIES + (('late', 'Needs host', ('host',)),)
        with mock.patch.object(host, 'CATEGORIES', chain), \
                mock.patch.dict(host._TARGETS, {'late': ('test-late',)}):
            results = {r['key']: r for r in self.run_host(Make({'sdk': 2}))}
        self.assertEqual(('blocked', None), (results['late']['status'], results['late']['rc']))
        self.assertIn('host', results['late']['reason'])

    def test_manifest_hash_names_the_contract(self):
        first = host.manifest_hash()
        self.assertRegex(first, '^[0-9a-f]{64}$')
        self.assertEqual(first, host.manifest_hash())
        with mock.patch.dict(host._TARGETS, {'asan': ('test-asan', 'test-more')}):
            self.assertNotEqual(first, host.manifest_hash())
        with mock.patch.object(host, 'CONTRACT_VERSION', host.CONTRACT_VERSION + 1):
            self.assertNotEqual(first, host.manifest_hash())


class ExecuteTests(unittest.TestCase):
    def test_output_goes_to_the_log_and_the_exit_code_is_returned(self):
        with tempfile.TemporaryDirectory() as tmp:
            log = Path(tmp) / 'x.log'
            rc = host.execute(['sh', '-c', 'echo out; echo err >&2; exit 3'], str(log), 30)
            self.assertEqual(3, rc)
            self.assertEqual({'out', 'err'}, set(log.read_text().split()))

    def test_timeout_kills_the_process_group(self):
        with tempfile.TemporaryDirectory() as tmp:
            log = Path(tmp) / 'x.log'
            mark = Path(tmp) / 'late'
            started = time.monotonic()
            with self.assertRaises(subprocess.TimeoutExpired):
                host.execute(['sh', '-c', '(sleep 2; touch ' + str(mark) + ') & wait'],
                             str(log), 0.3)
            self.assertLess(time.monotonic() - started, 1.5)
            time.sleep(2.5)
            self.assertFalse(mark.exists())


if __name__ == '__main__':
    unittest.main()
