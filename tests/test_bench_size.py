#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# test_bench_size.py - Candidate region size tests
#
# Checks how tikusurface-size reads a P4X candidate's files, boot ELF, link
# map and installer slots, refuses inputs from different links and judges
# each region against its limits.
#
# SPDX-License-Identifier: Apache-2.0

"""The size check reproduces a link's regions and fails a limit lowered below use."""
import importlib.util
import json
from pathlib import Path
import struct
import tempfile
import unittest

spec = importlib.util.spec_from_file_location('surface_bench_size',
        Path(__file__).resolve().parents[1] / 'bench/size.py')
size = importlib.util.module_from_spec(spec)
spec.loader.exec_module(size)

ROOT = Path(__file__).resolve().parents[1]

# The P4X link recorded before the bench work: worker.bin, assets.bin,
# .surface_zero and the SRAM tier symbols.
WORKER = 184496
ASSETS = 0x224d00
ZERO = 0xebc7c
TIER = (0x4ff86340, 0x4ff8d000)

INSTALLER = '''import hashlib

BOOT = 0x2000
ASSETS = 0x50000
PACKAGES = 0x280000
CAPACITY = 16 * 1024**2
'''


def link_map(zeros_length=0x100000, assets=ASSETS, assets_limit=0x230000, tier=TIER,
             zero_at=0x49c00000):
    """Return map text laid out as GNU ld writes it, with the given sizes."""
    return f'''Archive member included to satisfy reference by file (symbol)

Memory Configuration

Name             Origin             Length             Attributes
SRAM             0x4ff50000         0x00040000         xrw
ASSETS           0x49800000         0x00400000         xrw
ZEROS            0x49c00000         {zeros_length:#010x}         rw
FAULT            0x5010fa40         0x00000040         rw
*default*        0x00000000         0xffffffff

Linker script and memory map

LOAD build/p4x/tiku_boot_arch.o

.surface_assets
                0x49800000   {assets:#x}
                0x49800000                        __assets_start = .
 *process_io.o(.text* .rodata* .srodata*)
 .text.process_io_read
                0x49800000       0x5c build/p4x/process_io.o
                0x49800000                process_io_read
                0x49a24d00                        __assets_end = .
                0x00000001                        ASSERT ((SIZEOF (.surface_assets) <= {assets_limit:#x}), desktop payload overlaps onboard packages)

.surface_zero   {zero_at:#x} {ZERO:#10x}
                {zero_at:#x}                        __p4x_psram_bss_start = .

.text           0x4ff50000    0x28c34
                0x4ff78ce0                . = ALIGN (0x4)

.bss            0x4ff7d100     0x9220
                0x4ff86320                        __bss_end = .
                0x4ff90000                        __stack = (ORIGIN (SRAM) + LENGTH (SRAM))
                0x4ff8d000                        __stack_bottom = (__stack - 0x3000)
                {tier[0]:#x}                        __tier_sram_start = ALIGN (__bss_end, 0x40)
                {tier[1]:#x}                        __tier_sram_end = __stack_bottom
                0x00000001                        ASSERT ((__tier_sram_start <= __tier_sram_end), internal memory tier overlaps stack)
'''


def elf32(symbols):
    """Return a little-endian ELF32 file holding only a symbol table of absolute symbols."""
    strtab = b'\0'
    entries = [b'\0' * 16]
    for name, value in symbols.items():
        entries.append(struct.pack('<IIIBBH', len(strtab), value, 0, 0x10, 0, 0xfff1))
        strtab += name.encode() + b'\0'
    shstrtab = b'\0.symtab\0.strtab\0.shstrtab\0'
    symtab = b''.join(entries)
    body = symtab + strtab + shstrtab
    symoff = 52
    stroff = symoff + len(symtab)
    shstroff = stroff + len(strtab)
    shoff = 52 + len(body)
    header = (b'\x7fELF\x01\x01\x01' + b'\0' * 9 +
              struct.pack('<HHIIIIIHHHHHH', 2, 243, 1, 0, 0, shoff, 0, 52, 0, 0, 40, 4, 3))
    sections = [b'\0' * 40,
                struct.pack('<10I', 1, 2, 0, 0, symoff, len(symtab), 2, 1, 4, 16),
                struct.pack('<10I', 9, 3, 0, 0, stroff, len(strtab), 0, 0, 1, 0),
                struct.pack('<10I', 17, 3, 0, 0, shstroff, len(shstrtab), 0, 0, 1, 0)]
    return header + body + b''.join(sections)


class Candidate:
    """Write a candidate directory, an installer and limits into a temporary directory."""

    def __init__(self, tmp, worker=WORKER, assets=ASSETS, elf_tier=TIER, **map_args):
        self.dir = Path(tmp) / 'build'
        self.dir.mkdir()
        with open(self.dir / 'worker.bin', 'wb') as f:
            f.truncate(worker)
        with open(self.dir / 'assets.bin', 'wb') as f:
            f.truncate(assets)
        (self.dir / 'worker.elf').write_bytes(elf32({'__tier_sram_start': elf_tier[0],
                                                       '__tier_sram_end': elf_tier[1]}))
        (self.dir / 'native.map').write_text(link_map(assets=assets, **map_args))
        self.installer = Path(tmp) / 'install_p4x.py'
        self.installer.write_text(INSTALLER)

    def measure(self):
        return size.measure_p4x(str(self.dir), str(self.installer))


def limits(**reserves):
    regions = {name: {'min_remaining': 0, 'reason': 'test'} for name in size.P4X_REGIONS}
    for name, value in reserves.items():
        regions[name.replace('_', ' ') if name == 'HP_SRAM_tier' else name]['min_remaining'] = value
    return {'schema': 1, 'board': 'p4x_function_ev', 'regions': regions}


class MeasureTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()

    def tearDown(self):
        self.tmp.cleanup()

    def test_recorded_link_reproduces_each_row(self):
        rows = {r['name']: r for r in Candidate(self.tmp.name).measure()}
        self.assertEqual(list(size.P4X_REGIONS), list(rows))
        self.assertEqual((184496, 319488, 134992), tuple(rows['worker.bin'][k] for k in ('used', 'limit', 'remaining')))
        self.assertEqual((2247936, 2293760, 45824), tuple(rows['assets.bin'][k] for k in ('used', 'limit', 'remaining')))
        self.assertEqual((965756, 1048576, 82820), tuple(rows['.surface_zero'][k] for k in ('used', 'limit', 'remaining')))
        self.assertEqual((None, None, 27840), tuple(rows['HP SRAM tier'][k] for k in ('used', 'limit', 'remaining')))
        self.assertEqual('0x2000 to 0x50000', rows['worker.bin']['span'])
        self.assertEqual('0x50000 to 0x280000', rows['assets.bin']['span'])
        self.assertEqual('0x4ff8d000 - 0x4ff86340', rows['HP SRAM tier']['span'])

    def test_render_prints_the_table_with_grouped_digits(self):
        text = size.render(Candidate(self.tmp.name).measure())
        self.assertIn('| worker.bin, 0x2000 to 0x50000 | 184,496 | 319,488 | 134,992 |', text)
        self.assertIn('| assets.bin, 0x50000 to 0x280000 | 2,247,936 | 2,293,760 | 45,824 |', text)
        self.assertIn('| .surface_zero, ZEROS 0x49c00000 + 0x100000 | 965,756 | 1,048,576 | 82,820 |', text)
        self.assertIn('| HP SRAM tier, 0x4ff8d000 - 0x4ff86340 |  |  | 27,840 |', text)

    def test_assets_from_another_link_are_refused(self):
        cand = Candidate(self.tmp.name)
        with open(cand.dir / 'assets.bin', 'wb') as f:
            f.truncate(ASSETS - 4)
        with self.assertRaisesRegex(size.SizeError, 'different links'):
            cand.measure()

    def test_tier_symbols_must_match_the_map(self):
        cand = Candidate(self.tmp.name, elf_tier=(TIER[0] + 64, TIER[1]))
        with self.assertRaisesRegex(size.SizeError, '__tier_sram_start'):
            cand.measure()

    def test_link_and_installer_must_agree_on_the_desktop_slot(self):
        cand = Candidate(self.tmp.name, assets_limit=0x220000)
        with self.assertRaisesRegex(size.SizeError, 'installer'):
            cand.measure()

    def test_missing_file_is_named(self):
        for name in size.P4X_FILES:
            with self.subTest(name=name), tempfile.TemporaryDirectory() as tmp:
                cand = Candidate(tmp)
                (cand.dir / name).unlink()
                with self.assertRaisesRegex(size.SizeError, name + ': missing'):
                    cand.measure()

    def test_map_without_the_desktop_slot_assertion_is_refused(self):
        cand = Candidate(self.tmp.name)
        text = (cand.dir / 'native.map').read_text().replace('ASSERT ((SIZEOF', 'ASSERT ((LENGTH')
        (cand.dir / 'native.map').write_text(text)
        with self.assertRaisesRegex(size.SizeError, r'no SIZEOF \(\.surface_assets\) assertion'):
            cand.measure()

    def test_zero_limit_runs_from_the_section_to_the_region_end(self):
        rows = {r['name']: r for r in Candidate(self.tmp.name, zero_at=0x49c01000).measure()}
        self.assertEqual((965756, 0x100000 - 0x1000), (rows['.surface_zero']['used'],
                                                       rows['.surface_zero']['limit']))

    def test_map_without_the_zero_region_is_refused(self):
        cand = Candidate(self.tmp.name)
        text = (cand.dir / 'native.map').read_text().replace('ZEROS   ', 'OTHER   ')
        (cand.dir / 'native.map').write_text(text)
        with self.assertRaisesRegex(size.SizeError, 'ZEROS'):
            cand.measure()

    def test_installer_needs_one_assignment_of_each_slot(self):
        cand = Candidate(self.tmp.name)
        cand.installer.write_text(INSTALLER + 'BOOT = 0x3000\n')
        with self.assertRaisesRegex(size.SizeError, 'BOOT'):
            cand.measure()

    def test_file_that_is_not_elf32_is_refused(self):
        cand = Candidate(self.tmp.name)
        (cand.dir / 'worker.elf').write_bytes(b'not an elf file at all' * 4)
        with self.assertRaisesRegex(size.SizeError, 'not a little-endian ELF32 file'):
            cand.measure()

    def test_symbol_table_outside_the_file_is_refused(self):
        cand = Candidate(self.tmp.name)
        elf = bytearray((cand.dir / 'worker.elf').read_bytes())
        shoff, = struct.unpack_from('<I', elf, 32)
        struct.pack_into('<I', elf, shoff + 40 + 20, len(elf))
        (cand.dir / 'worker.elf').write_bytes(bytes(elf))
        with self.assertRaisesRegex(size.SizeError, 'symbol table lies outside the file'):
            cand.measure()


class JudgeTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()

    def tearDown(self):
        self.tmp.cleanup()

    def test_recorded_link_passes_its_limits(self):
        rows = size.judge(Candidate(self.tmp.name).measure(), limits(**{'assets.bin': 32768}))
        self.assertEqual(['passed'] * 4, [r['status'] for r in rows])

    def test_zero_region_lowered_below_use_fails(self):
        rows = size.judge(Candidate(self.tmp.name, zeros_length=0xe0000).measure(), limits())
        status = {r['name']: r['status'] for r in rows}
        self.assertEqual('failed', status['.surface_zero'])
        self.assertEqual(['passed'] * 3, [status[n] for n in ('worker.bin', 'assets.bin', 'HP SRAM tier')])
        zero = next(r for r in rows if r['name'] == '.surface_zero')
        self.assertEqual(917504 - 965756, zero['remaining'])
        self.assertIn('over its limit', zero['reason'])

    def test_desktop_slot_reserve_fails_when_headroom_is_short(self):
        rows = size.judge(Candidate(self.tmp.name).measure(), limits(**{'assets.bin': 45825}))
        assets = next(r for r in rows if r['name'] == 'assets.bin')
        self.assertEqual('failed', assets['status'])
        self.assertIn('45,825', assets['reason'])

    def test_tier_reserve_fails_when_the_tier_is_smaller(self):
        rows = size.judge(Candidate(self.tmp.name).measure(), limits(HP_SRAM_tier=27841))
        self.assertEqual('failed', next(r for r in rows if r['name'] == 'HP SRAM tier')['status'])

    def test_difference_from_the_parent_is_the_change_in_remaining_bytes(self):
        parent = {'worker.bin': {'remaining': 135000}, '.surface_zero': {'remaining': 82820}}
        rows = {r['name']: r for r in size.judge(Candidate(self.tmp.name).measure(), limits(), parent)}
        self.assertEqual(-8, rows['worker.bin']['difference'])
        self.assertEqual(0, rows['.surface_zero']['difference'])
        self.assertIsNone(rows['assets.bin']['difference'])


class LimitsTests(unittest.TestCase):
    def write(self, data):
        path = Path(self.tmp.name) / 'limits.json'
        path.write_text(json.dumps(data))
        return str(path)

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()

    def tearDown(self):
        self.tmp.cleanup()

    def test_committed_p4x_limits_load(self):
        data = size.load_limits(str(ROOT / 'bench/limits/p4x_function_ev.json'), 'p4x_function_ev')
        self.assertEqual(set(size.P4X_REGIONS), set(data['regions']))
        self.assertEqual(32768, data['regions']['assets.bin']['min_remaining'])
        for entry in data['regions'].values():
            self.assertTrue(entry['reason'])

    def test_missing_or_unknown_region_is_refused(self):
        data = limits()
        del data['regions']['worker.bin']
        with self.assertRaisesRegex(size.SizeError, 'worker.bin'):
            size.load_limits(self.write(data), 'p4x_function_ev')
        data = limits()
        data['regions']['flash'] = {'min_remaining': 0, 'reason': 'x'}
        with self.assertRaisesRegex(size.SizeError, 'flash'):
            size.load_limits(self.write(data), 'p4x_function_ev')

    def test_other_board_schema_or_negative_reserve_is_refused(self):
        with self.assertRaisesRegex(size.SizeError, 'board'):
            size.load_limits(self.write(limits()), 'ra8p1')
        data = limits()
        data['schema'] = 2
        with self.assertRaisesRegex(size.SizeError, 'schema'):
            size.load_limits(self.write(data), 'p4x_function_ev')
        data = limits(**{'worker.bin': -1})
        with self.assertRaisesRegex(size.SizeError, 'min_remaining'):
            size.load_limits(self.write(data), 'p4x_function_ev')

    def test_reserve_without_a_reason_is_refused(self):
        data = limits()
        data['regions']['assets.bin']['reason'] = ''
        with self.assertRaisesRegex(size.SizeError, 'assets.bin: .*reason'):
            size.load_limits(self.write(data), 'p4x_function_ev')


class CandidateTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()

    def tearDown(self):
        self.tmp.cleanup()

    def write(self, data):
        path = Path(self.tmp.name) / 'candidate.json'
        path.write_text(json.dumps(data) if not isinstance(data, str) else data)
        return str(path)

    def test_files_are_beside_the_manifest(self):
        cand = Candidate(self.tmp.name)
        path = cand.dir / 'candidate.json'
        path.write_text(json.dumps({'board': 'p4x_function_ev',
                                    'parent_regions': {'worker.bin': {'remaining': 1}}}))
        (cand.dir / 'sub').mkdir()
        read = size.read_candidate(str(cand.dir / 'sub' / '..' / 'candidate.json'))
        self.assertEqual(('p4x_function_ev', str(cand.dir)), (read['board'], read['directory']))
        self.assertEqual({'worker.bin': {'remaining': 1}}, read['parent'])
        rows = size.measure(read['board'], read['directory'], str(cand.installer))
        self.assertEqual(list(size.P4X_REGIONS), [r['name'] for r in rows])

    def test_manifest_without_a_board_or_with_a_bad_parent_is_refused(self):
        for data in ('{', [], {}, {'board': 7},
                     {'board': 'p4x_function_ev', 'parent_regions': {'worker.bin': 5}},
                     {'board': 'p4x_function_ev', 'parent_regions': {'x': {'remaining': '1'}}}):
            with self.assertRaises(size.SizeError, msg=repr(data)):
                size.read_candidate(self.write(data))

    def test_board_without_a_size_profile_is_refused(self):
        with self.assertRaisesRegex(size.SizeError, 'ra8p1'):
            size.measure('ra8p1', self.tmp.name, 'unused')

    def test_digests_name_each_candidate_file(self):
        cand = Candidate(self.tmp.name)
        digests = size.file_digests(str(cand.dir), size.P4X_FILES)
        self.assertEqual(set(size.P4X_FILES), set(digests))
        import hashlib
        self.assertEqual(hashlib.sha256((cand.dir / 'native.map').read_bytes()).hexdigest(),
                         digests['native.map'])


if __name__ == '__main__':
    unittest.main()
