#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# test_bench_install.py - Order and reports of an installation
#
# Runs bench/install.py with steps that record what was asked of them and
# fail on request; no board or installer is used.
#
# SPDX-License-Identifier: Apache-2.0

"""An installation writes to a board whose packages the image accepts, and reads the board after it."""
import hashlib
import importlib
from pathlib import Path
import sys
import tempfile
import types
import unittest

ROOT = Path(__file__).resolve().parents[1]
package = types.ModuleType('surface_bench_install_tests')
package.__path__ = [str(ROOT / 'bench')]
sys.modules[package.__name__] = package
install = importlib.import_module(package.__name__ + '.install')
seeded = install.seeded

SDK = 'ab' * 32
OTHER = 'cd' * 32
KEYS = [key for key, _label in install.CATEGORIES]


def rows(*sdks):
    return [(f'org.package{at}', '1.0', f'{at:016x}', sdk[:16]) for at, sdk in enumerate(sdks)]


class Steps:
    """Steps that record each call in ``calls`` and raise where ``fail`` says."""

    def __init__(self, listed=None, fail=()):
        self.calls, self.fail = [], dict(fail)
        self.listed = rows(SDK, SDK) if listed is None else listed

    def _step(self, call):
        self.calls.append(call)
        if call in self.fail:
            raise seeded.SeededError(self.fail[call])

    def packages(self):
        self._step('packages')
        return self.listed

    def install(self, directory, candidate):
        self.calls.append((directory, candidate['sdk_abi']))
        self._step('install')

    def holds(self, candidate):
        self.calls.append(candidate['sdk_abi'])
        self._step('holds')


class Case(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.directory = tmp.name
        files = {}
        for name in seeded.IMAGE:
            data = name.encode() * 3
            (Path(tmp.name) / name).write_bytes(data)
            files[name] = hashlib.sha256(data).hexdigest()
        self.candidate = {'board': 'p4x_function_ev', 'sdk_abi': SDK, 'files': files}

    def run_it(self, steps):
        seen = []
        results, clean = install.run(self.candidate, self.directory, steps, finished=seen.append)
        self.assertEqual(results, seen)
        self.assertEqual(KEYS, [result['key'] for result in results])
        return [result['status'] for result in results], clean, results


class RefusalTests(unittest.TestCase):
    def test_packages_built_for_the_candidates_sdk_are_accepted(self):
        candidate = {'sdk_abi': SDK}
        self.assertIsNone(install.refusal(rows(SDK, SDK, SDK), candidate))
        self.assertIsNone(install.refusal([], candidate))

    def test_first_package_built_for_another_sdk_is_named(self):
        self.assertEqual(f'package org.package1 on the board is built for SDK {OTHER[:16]}, '
                         f'and the candidate has {SDK[:16]}',
                         install.refusal(rows(SDK, OTHER, 'ef' * 32), {'sdk_abi': SDK}))
        # The list names an SDK by 16 digits: the rest of the fingerprint is not compared.
        self.assertIsNone(install.refusal(rows(SDK), {'sdk_abi': SDK[:16] + '0' * 48}))
        self.assertIsNotNone(install.refusal(rows(SDK), {'sdk_abi': '0' + SDK[1:]}))


class Ra8p1Tests(Case):
    def setUp(self):
        super().setUp()
        data = b'elf' * 5
        (Path(self.directory) / 'native.elf').write_bytes(data)
        self.candidate = {'board': 'ra8p1', 'sdk_abi': SDK,
                          'files': {'native.elf': hashlib.sha256(data).hexdigest(),
                                    'main.map': '0' * 64}}

    def test_elf_is_the_file_checked_and_named(self):
        steps = Steps()
        statuses, clean, results = self.run_it(steps)
        self.assertEqual((['passed'] * 4, True, 'native.elf'),
                         (statuses, clean, results[0]['detail']))
        (Path(self.directory) / 'native.elf').write_bytes(b'relinked')
        steps = Steps()
        statuses, clean, results = self.run_it(steps)
        self.assertEqual((['failed', 'blocked', 'blocked', 'blocked'], True, []),
                         (statuses, clean, steps.calls))
        self.assertIn('native.elf is not the native.elf its manifest names', results[0]['detail'])

    def test_board_without_image_files_is_refused(self):
        with self.assertRaisesRegex(seeded.SeededError, 'no image files are named for board s31'):
            seeded.image(self.directory, {**self.candidate, 'board': 's31'})

    def test_script_resets_loads_and_starts(self):
        self.assertEqual(['device R7KA8P1KF', 'if SWD', 'speed 4000', 'connect', 'r', 'h',
                          'loadfile /build/native.elf', 'r', 'go', 'qc', ''],
                         install.jlink_script('/build/native.elf').split('\n'))
        self.assertEqual(['JLinkExe', '-nogui', '1', '-SelectEmuBySN', '000123456789',
                          '-CommanderScript', '/logs/install-1.jlink'],
                         install.jlink_command('000123456789', '/logs/install-1.jlink'))

    def test_log_must_show_a_download_and_no_failure(self):
        wrote = ('Downloading file [native.elf]...\nJ-Link: Flash download: Total: 3.595s '
                 '(Prepare: 0.151s)\nO.K.\n')
        self.assertIsNone(install.jlink_refusal(wrote))
        self.assertIsNone(install.jlink_refusal('Flash download: Program & Verify speed: 143 KB/s\n'))
        self.assertIsNone(install.jlink_refusal('Download of 2 files complete\n'))
        self.assertEqual('the J-Link log shows no download',
                         install.jlink_refusal('Connecting to J-Link ...\nScript processing completed.\n'))
        for line in ('Verification failed @ address 0x02000000', 'Failed to prepare for programming',
                     'Could not connect to target.', 'Cannot connect to J-Link.', 'Failed to halt CPU.',
                     'ERROR while programming flash', 'error while programming'):
            with self.subTest(line=line):
                self.assertRegex(install.jlink_refusal(wrote + line + '\n'),
                                 '^the J-Link log reads "' + line.split(' @')[0].rstrip('.')[:12])

    def test_serial_is_masked_as_given_and_without_its_leading_zeros(self):
        text = 'S/N: 123456789\n-SelectEmuBySN 000123456789\n'
        self.assertEqual('S/N: <serial>\n-SelectEmuBySN <serial>\n',
                         install.masked(text, '000123456789'))
        self.assertEqual('S/N: <serial>\n-SelectEmuBySN 000<serial>\n',
                         install.masked(text, '123456789'))
        self.assertEqual(text, install.masked(text, ''))
        self.assertEqual('a0b', install.masked('a0b', '000'))


class S31Tests(Case):
    def setUp(self):
        super().setUp()
        files = {}
        for name in ('main.bin', 'partition-table.bin'):
            data = name.encode() * 5
            (Path(self.directory) / name).write_bytes(data)
            files[name] = hashlib.sha256(data).hexdigest()
        self.candidate = {'board': 'esp32s31_korvo1', 'sdk_abi': None, 'packages': {},
                          'files': {**files, 'main.elf': '0' * 64, 'main.map': '1' * 64}}

    def test_image_and_table_are_checked_and_no_package_list_is_read(self):
        steps = Steps()
        statuses, clean, results = self.run_it(steps)
        self.assertEqual((['passed'] * 4, True), (statuses, clean))
        self.assertEqual(('main.bin and partition-table.bin',
                          'none: the candidate has no package SDK'),
                         (results[0]['detail'], results[1]['detail']))
        self.assertEqual([(self.directory, None), 'install', None, 'holds'], steps.calls)

    def test_file_that_is_not_the_manifests_stops_before_the_write(self):
        for name in ('main.bin', 'partition-table.bin'):
            with self.subTest(name=name):
                path = Path(self.directory) / name
                kept = path.read_bytes()
                path.write_bytes(b'relinked')
                steps = Steps()
                statuses, clean, results = self.run_it(steps)
                path.write_bytes(kept)
                self.assertEqual((['failed', 'blocked', 'blocked', 'blocked'], True, []),
                                 (statuses, clean, steps.calls))
                self.assertIn(f'{name} is not the {name} its manifest names', results[0]['detail'])

    def test_failed_write_is_not_a_clean_end(self):
        statuses, clean, results = self.run_it(Steps(fail={'install': 'esp32s31_install.py exit 1'}))
        self.assertEqual((['passed', 'passed', 'failed', 'blocked'], False,
                          'esp32s31_install.py exit 1'), (statuses, clean, results[2]['detail']))

    def test_command_names_the_image_its_table_and_the_backup(self):
        self.assertEqual(
            ['py', 'tools/esp32s31_install.py', '--image', '/build/main.bin',
             '--partition-table', '/build/partition-table.bin', '--project', 'tikusurface_s31_lcd',
             '--backup', '/kept/flash.bin', '--port', '/dev/ttyUSB7', '--log', '/logs/console.log'],
            install.s31_command('py', '/build', '/dev/ttyUSB7', '/kept/flash.bin',
                                '/logs/console.log'))

    def test_backup_is_named_as_a_make_variable(self):
        self.assertEqual('/kept/flash.bin', install.s31_backup(
            ['PYTHON=py', 'S31_BACKUP=/kept/flash.bin']))
        self.assertEqual('/kept/a=b.bin', install.s31_backup(['S31_BACKUP=/kept/a=b.bin']))
        for make_vars in ([], ['PYTHON=py'], ['S31_BACKUP='], ['XS31_BACKUP=/kept/flash.bin']):
            with self.subTest(make_vars=make_vars), self.assertRaisesRegex(
                    seeded.SeededError, '--make-var S31_BACKUP=<file>'):
                install.s31_backup(make_vars)

    def test_boards_written_through_the_tikuos_installer(self):
        self.assertEqual(('esp32s31_korvo1',), install.S31_BOARDS)
        self.assertEqual(('main.bin', 'partition-table.bin'), seeded.IMAGES['esp32s31_korvo1'])


class OrderTests(Case):
    def test_board_is_read_then_written_then_read_against_the_candidate(self):
        steps = Steps()
        statuses, clean, results = self.run_it(steps)
        self.assertEqual(['passed'] * 4, statuses)
        self.assertTrue(clean)
        self.assertEqual(['packages', (self.directory, SDK), 'install', SDK, 'holds'], steps.calls)
        self.assertEqual(['worker.bin and assets.bin', f'2 built for SDK {SDK[:16]}',
                          'written and booted', 'the board holds the candidate and its packages'],
                         [result['detail'] for result in results])

    def test_file_that_is_not_the_manifests_stops_before_the_board_is_read(self):
        (Path(self.directory) / 'assets.bin').write_bytes(b'another')
        steps = Steps()
        statuses, clean, results = self.run_it(steps)
        self.assertEqual(['failed', 'blocked', 'blocked', 'blocked'], statuses)
        self.assertTrue(clean)
        self.assertEqual([], steps.calls)
        self.assertRegex(results[0]['detail'],
                         r'assets\.bin is not the assets\.bin its manifest names; nothing was written$')
        self.assertEqual(['files failed'] * 3, [result['detail'] for result in results[1:]])

    def test_package_list_that_cannot_be_read_stops_before_the_write(self):
        steps = Steps(fail={'packages': 'no answer'})
        statuses, clean, results = self.run_it(steps)
        self.assertEqual(['passed', 'failed', 'blocked', 'blocked'], statuses)
        self.assertTrue(clean)
        self.assertEqual(['packages'], steps.calls)
        self.assertEqual('no answer; nothing was written', results[1]['detail'])
        self.assertEqual(['packages failed'] * 2, [result['detail'] for result in results[2:]])

    def test_package_built_for_another_sdk_stops_before_the_write(self):
        steps = Steps(listed=rows(SDK, OTHER))
        statuses, clean, results = self.run_it(steps)
        self.assertEqual(['passed', 'failed', 'blocked', 'blocked'], statuses)
        self.assertTrue(clean)
        self.assertEqual(['packages'], steps.calls)
        self.assertRegex(results[1]['detail'], r'^package org\.package1 on the board is built for '
                                               r'SDK cdcdcdcdcdcdcdcd, .*; nothing was written$')

    def test_failed_write_is_not_a_clean_end(self):
        steps = Steps(fail={'install': 'esptool exit 2'})
        statuses, clean, results = self.run_it(steps)
        self.assertEqual(['passed', 'passed', 'failed', 'blocked'], statuses)
        self.assertFalse(clean)
        self.assertEqual(['packages', (self.directory, SDK), 'install'], steps.calls)
        self.assertEqual(('esptool exit 2', 'write failed'),
                         (results[2]['detail'], results[3]['detail']))

    def test_board_that_is_not_the_candidate_after_the_write_is_not_a_clean_end(self):
        steps = Steps(fail={'holds': 'package org.package0: not installed'})
        statuses, clean, results = self.run_it(steps)
        self.assertEqual(['passed', 'passed', 'passed', 'failed'], statuses)
        self.assertFalse(clean)
        self.assertEqual('package org.package0: not installed', results[3]['detail'])

    def test_error_of_another_kind_is_raised(self):
        class Broken(Steps):
            def packages(self):
                raise KeyError('rows')
        with self.assertRaises(KeyError):
            install.run(self.candidate, self.directory, Broken())

    def test_run_without_a_listener_returns_the_same_results(self):
        results, clean = install.run(self.candidate, self.directory, Steps())
        self.assertEqual((KEYS, True), ([result['key'] for result in results], clean))


if __name__ == '__main__':
    unittest.main()
