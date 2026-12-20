#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# test_bench_seeded.py - Order and reports of a seeded run
#
# Runs bench/seeded.py with steps that record what was asked of them and fail
# on request; no board, build or installer is used.
#
# SPDX-License-Identifier: Apache-2.0

"""A seeded run writes to a board that holds the recovery image only, and puts that image back."""
import hashlib
import importlib.util
from pathlib import Path
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('surface_bench_seeded', ROOT / 'bench/seeded.py')
seeded = importlib.util.module_from_spec(spec)
spec.loader.exec_module(seeded)

RUN, BENCH, SCREENS = seeded.ORIGINS


def manifest(**changes):
    base = {'board': 'p4x_function_ev', 'profile': 'desktop-net-packages', 'sdk_abi': 'abi-1',
            'files': {}, 'packages': {'org.editor': {'sha256': 'e1'}, 'org.clock': {'sha256': 'c1'}}}
    return {**base, **changes}


RECOVERY = manifest(name='recovery')
BUILT = manifest(name='built')


class Steps:
    """Steps that record each call in ``calls`` and raise where ``fail`` says."""

    def __init__(self, fail=(), built=BUILT, results=None, cleanup=True):
        self.calls, self.fail, self.built = [], dict(fail), built
        self.results, self.cleanup = results or {}, cleanup

    def _step(self, *call):
        self.calls.append(call)
        reason = self.fail.get(call) or self.fail.get(call[:2]) or self.fail.get(call[:1])
        if isinstance(reason, list):
            reason = reason.pop(0) if reason else None
        if isinstance(reason, BaseException):
            raise reason
        if reason:
            raise seeded.SeededError(reason)

    def holds(self, candidate):
        self._step('holds', candidate['name'])

    def build(self):
        self._step('build')
        return self.built, b'fixtures', '/copy/build'

    def install(self, directory, candidate):
        self._step('install', directory, candidate['name'])

    def checks(self, origin, categories, candidate, bundle, finished):
        self._step('checks', origin, tuple(categories), candidate['name'], bundle)
        finished({'key': 'inventory', 'status': 'passed', 'detail': {}})
        for category in categories:
            finished(self.results.get(category, {'key': category, 'status': 'passed', 'detail': {}}))
        return self.cleanup


def ran(selected, steps):
    seen = []
    results, cleanup = seeded.run(seeded.split(selected), RECOVERY, '/kept', steps,
                                  finished=seen.append)
    assert seen == results
    return results, cleanup


def rows(results):
    return [(row['key'], row['status'], row['check']) for row in results]


class SelectionTests(unittest.TestCase):
    def test_names_are_grouped_by_suite_in_the_order_the_suites_run(self):
        self.assertEqual([(RUN, ['drag', 'radar']), (BENCH, ['press']), (SCREENS, ['rest'])],
                         seeded.split([f'{SCREENS}/rest', f'{RUN}/drag', f'{BENCH}/press',
                                       f'{RUN}/radar', f'{RUN}/drag']))
        self.assertEqual([(BENCH, ['a/b'])], seeded.split([f'{BENCH}/a/b']))

    def test_other_names_and_an_empty_selection_are_refused(self):
        for name in ('drag', f'{RUN}/', '/drag', 'tikusurface-host/check', f'{RUN}:drag'):
            with self.subTest(name=name):
                with self.assertRaisesRegex(seeded.SeededError, '^' + name + ': not <suite>/'):
                    seeded.split([f'{RUN}/radar', name])
        for nothing in (None, [], ()):
            with self.assertRaisesRegex(seeded.SeededError, '^no category: --only names'):
                seeded.split(nothing)


class ImageTests(unittest.TestCase):
    def test_files_are_checked_against_the_manifest(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            files = {}
            for name in seeded.IMAGE:
                (base / name).write_bytes(name.encode())
                files[name] = hashlib.sha256(name.encode()).hexdigest()
            self.assertEqual(('worker.bin', 'assets.bin'), seeded.IMAGE)
            self.assertIsNone(seeded.image(tmp, {'files': files}))
            for name in seeded.IMAGE:
                with self.subTest(changed=name):
                    (base / name).write_bytes(b'other')
                    with self.assertRaisesRegex(seeded.SeededError,
                                                f'{name} is not the {name} its manifest names'):
                        seeded.image(tmp, {'files': files})
                    (base / name).write_bytes(name.encode())
                with self.subTest(unnamed=name):
                    with self.assertRaisesRegex(seeded.SeededError, 'is not the'):
                        seeded.image(tmp, {'files': {k: v for k, v in files.items() if k != name}})
                with self.subTest(absent=name):
                    (base / name).unlink()
                    with self.assertRaisesRegex(seeded.SeededError, f'{name}: .*No such file'):
                        seeded.image(tmp, {'files': files})
                    (base / name).write_bytes(name.encode())


class FitTests(unittest.TestCase):
    def test_same_board_profile_sdk_and_packages_fit(self):
        self.assertIsNone(seeded.fits(BUILT, RECOVERY))
        self.assertIsNone(seeded.fits(manifest(files={'worker.bin': 'x'}, input_id='i2'), RECOVERY))

    def test_each_difference_is_named(self):
        cases = {
            'board is other, and the recovery image has p4x_function_ev': manifest(board='other'),
            'profile is desktop, and the recovery image has desktop-net-packages':
                manifest(profile='desktop'),
            'sdk_abi is abi-2, and the recovery image has abi-1': manifest(sdk_abi='abi-2'),
            "its packages differ from the recovery image's: org.clock, org.new": manifest(
                packages={'org.editor': {'sha256': 'e1'}, 'org.clock': {'sha256': 'c2'},
                          'org.new': {'sha256': 'n'}}),
            "its packages differ from the recovery image's: org.editor": manifest(
                packages={'org.clock': {'sha256': 'c1'}}),
        }
        for reason, built in cases.items():
            with self.subTest(reason=reason):
                self.assertEqual(reason, seeded.fits(built, RECOVERY))


class CommandTests(unittest.TestCase):
    def test_build_runs_the_flash_makefile_into_the_seeded_directory(self):
        self.assertEqual(
            ['make', '-f', 'tikuSurface/desktop/p4x-flash.mk', 'SURFACE_PACKAGES=1', 'PYTHON=py',
             'BUILD_DIR=build/esp32p4/p4x/seeded', 'surface-p4x-candidate', 'surface-p4x-fixtures'],
            seeded.build_command('tikuSurface', ['SURFACE_PACKAGES=1', 'PYTHON=py']))

    def test_install_names_the_directory_the_port_and_the_device(self):
        self.assertEqual(['py', 'tikuSurface/tools/install_p4x.py', '--build', '/kept', '--port',
                          '/dev/ttyX', '--serial', 'AB:CD'],
                         seeded.install_command('py', 'tikuSurface', '/kept', '/dev/ttyX', 'AB:CD'))


class NameTests(unittest.TestCase):
    def test_a_named_check_a_limit_and_a_reference(self):
        self.assertEqual('named', seeded.name({'check': 'named', 'detail': {'breaches': ['x']}}))
        self.assertEqual(seeded.LIMIT, seeded.name({'detail': {'breaches': ['p95 over']}}))
        self.assertEqual(seeded.REFERENCE, seeded.name({'detail': {'match': False}}))
        for unnamed in ({'detail': 'text'}, {'detail': {'breaches': []}}, {'detail': {'match': True}},
                        {'detail': {'match': None}}, {'check': None, 'detail': None}, {}):
            with self.subTest(unnamed=unnamed):
                self.assertIsNone(seeded.name(unnamed))


class OrderTests(unittest.TestCase):
    def test_steps_run_in_order_and_the_recovery_image_returns(self):
        failed = {'key': 'drag', 'status': 'failed', 'detail': 'Weather stayed', 'check': 'follows'}
        steps = Steps(results={'drag': failed})
        results, cleanup = ran([f'{BENCH}/press', f'{RUN}/drag', f'{RUN}/radar'], steps)
        self.assertEqual([('holds', 'recovery'), ('build',), ('install', '/copy/build', 'built'),
                          ('checks', RUN, ('drag', 'radar'), 'built', b'fixtures'),
                          ('checks', BENCH, ('press',), 'built', b'fixtures'),
                          ('install', '/kept', 'recovery'), ('holds', 'recovery')], steps.calls)
        self.assertEqual([(f'{RUN}/inventory', 'passed', None), (f'{RUN}/drag', 'failed', 'follows'),
                          (f'{RUN}/radar', 'passed', None), (f'{BENCH}/inventory', 'passed', None),
                          (f'{BENCH}/press', 'passed', None), ('restore', 'passed', None)],
                         rows(results))
        self.assertEqual('Weather stayed', results[1]['detail'])
        self.assertIs(True, cleanup)

    def test_a_passed_result_carries_no_name(self):
        passed = {'key': 'drag', 'status': 'passed', 'detail': {'match': False}, 'check': 'x'}
        results, _cleanup = ran([f'{RUN}/drag'], Steps(results={'drag': passed}))
        self.assertEqual((f'{RUN}/drag', 'passed', None), rows(results)[1])

    def test_limits_and_references_name_a_failure_without_a_check(self):
        over = {'key': 'press', 'status': 'failed', 'detail': {'breaches': ['p95 over']}}
        differs = {'key': 'rest', 'status': 'failed', 'detail': {'match': False}}
        unnamed = {'key': 'drag', 'status': 'failed', 'detail': 'no prompt'}
        results, _cleanup = ran([f'{BENCH}/press', f'{SCREENS}/rest', f'{RUN}/drag'],
                                Steps(results={'press': over, 'rest': differs, 'drag': unnamed}))
        self.assertEqual({f'{BENCH}/press': seeded.LIMIT, f'{SCREENS}/rest': seeded.REFERENCE,
                          f'{RUN}/drag': None},
                         {key: check for key, status, check in rows(results) if status == 'failed'})

    def test_board_without_the_recovery_image_is_not_written(self):
        steps = Steps(fail={('holds',): 'input_id: the board reads a, the candidate has b'})
        results, cleanup = ran([f'{RUN}/drag', f'{BENCH}/press'], steps)
        self.assertEqual([('holds', 'recovery')], steps.calls)
        self.assertEqual([(f'{RUN}/drag', 'blocked', None), (f'{BENCH}/press', 'blocked', None)],
                         rows(results))
        self.assertEqual('the board does not hold the recovery image: input_id: the board reads '
                         'a, the candidate has b', results[0]['detail'])
        self.assertIs(True, cleanup)

    def test_failed_build_leaves_the_board_alone(self):
        steps = Steps(fail={('build',): 'make exit 2; log /x/build.log'})
        results, cleanup = ran([f'{RUN}/drag'], steps)
        self.assertEqual([('holds', 'recovery'), ('build',)], steps.calls)
        self.assertEqual([(f'{RUN}/drag', 'failed', None)], rows(results))
        self.assertEqual('build/flash failed: make exit 2; log /x/build.log', results[0]['detail'])
        self.assertIs(True, cleanup)

    def test_image_that_does_not_fit_is_not_installed(self):
        steps = Steps(built=manifest(name='built', sdk_abi='abi-2'))
        results, cleanup = ran([f'{RUN}/drag', f'{RUN}/radar'], steps)
        self.assertEqual([('holds', 'recovery'), ('build',)], steps.calls)
        self.assertEqual({'build/flash failed: the image with the defect was not installed: sdk_abi '
                          'is abi-2, and the recovery image has abi-1'},
                         {row['detail'] for row in results})
        self.assertEqual(['failed', 'failed'], [row['status'] for row in results])
        self.assertIs(True, cleanup)

    def test_failed_install_is_followed_by_the_recovery_image(self):
        steps = Steps(fail={('install', '/copy/build'): 'python exit 1; log /x/install-1.log'})
        results, cleanup = ran([f'{RUN}/drag'], steps)
        self.assertEqual([('holds', 'recovery'), ('build',), ('install', '/copy/build', 'built'),
                          ('install', '/kept', 'recovery'), ('holds', 'recovery')], steps.calls)
        self.assertEqual([(f'{RUN}/drag', 'failed', None), ('restore', 'passed', None)],
                         rows(results))
        self.assertEqual('build/flash failed: python exit 1; log /x/install-1.log',
                         results[0]['detail'])
        self.assertIs(True, cleanup)

    def test_checks_that_cannot_start_leave_their_categories_failed(self):
        steps = Steps(fail={('checks', BENCH): '/dev/ttyX: no such port'})
        results, cleanup = ran([f'{RUN}/drag', f'{BENCH}/press', f'{SCREENS}/rest'], steps)
        self.assertEqual(('install', '/kept', 'recovery'), steps.calls[-2])
        self.assertEqual([(f'{RUN}/inventory', 'passed', None), (f'{RUN}/drag', 'passed', None),
                          (f'{BENCH}/press', 'failed', None), (f'{SCREENS}/rest', 'failed', None),
                          ('restore', 'passed', None)], rows(results))
        self.assertEqual('/dev/ttyX: no such port', results[2]['detail'])
        self.assertIs(True, cleanup)

    def test_recovery_image_that_is_not_installed_fails_the_restore(self):
        for fail, said in (
                ({('install', '/kept'): 'python exit 1'}, 'python exit 1'),
                ({('holds',): [None, 'profile: the board reads x']}, 'profile: the board reads x')):
            with self.subTest(fail=fail):
                results, cleanup = ran([f'{RUN}/drag'], Steps(fail=fail))
                self.assertEqual(('restore', 'failed', None), rows(results)[-1])
                self.assertEqual('the recovery image is not on the board: ' + said,
                                 results[-1]['detail'])
                self.assertIs(False, cleanup)

    def test_desktop_left_changed_by_a_check_is_not_a_clean_end(self):
        results, cleanup = ran([f'{RUN}/drag', f'{BENCH}/press'], Steps(cleanup=False))
        self.assertEqual(('restore', 'passed', None), rows(results)[-1])
        self.assertIs(False, cleanup)

    def test_category_a_suite_gave_no_result_for_is_blocked(self):
        class Silent(Steps):
            def checks(self, origin, categories, candidate, bundle, finished):
                self._step('checks', origin)
                return True
        results, cleanup = ran([f'{RUN}/drag'], Silent())
        self.assertEqual([('restore', 'passed', None), (f'{RUN}/drag', 'blocked', None)],
                         rows(results))
        self.assertEqual('the suite gave no result for it', results[1]['detail'])
        self.assertIs(True, cleanup)

    def test_error_of_another_kind_still_returns_the_recovery_image(self):
        steps = Steps(fail={('checks',): KeyError('frame')})
        with self.assertRaises(KeyError):
            seeded.run(seeded.split([f'{RUN}/drag']), RECOVERY, '/kept', steps)
        self.assertEqual([('install', '/kept', 'recovery'), ('holds', 'recovery')], steps.calls[-2:])

    def test_run_without_a_listener_returns_the_same_results(self):
        results, cleanup = seeded.run(seeded.split([f'{RUN}/drag']), RECOVERY, '/kept', Steps())
        self.assertEqual([f'{RUN}/inventory', f'{RUN}/drag', 'restore'],
                         [row['key'] for row in results])
        self.assertIs(True, cleanup)


if __name__ == '__main__':
    unittest.main()
