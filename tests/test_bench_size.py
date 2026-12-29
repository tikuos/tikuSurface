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
# map and flash layout, an EK-RA8P1 candidate's ELF and link map, and an
# S31 candidate's image, partition table, ELF and link map, refuses inputs
# from different links and judges each region against its limits.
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

LAYOUT = '''/* ranges */
TIKU_P4_FLASH_RANGE(RESERVED, 0x000000, 0x002000)
TIKU_P4_FLASH_RANGE(BOOT, 0x002000, 0x100000)
TIKU_P4_FLASH_RANGE(DESKTOP, 0x400000, 0x800000)
'''


def link_map(zeros_length=0x100000, assets=ASSETS, assets_limit=0x400000, tier=TIER,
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


# The EK-RA8P1 link of tikuSurface 2e7ea21 with the build record: the symbols
# the link places by what it holds.
RA8P1 = {'__data_end': 0x22009b7c, '__persistent_end': 0x020fc6a0,
         '__surface_image_end': 0x6817f060, '__surface_psram_bss_end': 0x68217c40,
         '__tier_sram_start': 0x22021be0, '__tier_sram_end': 0x22190000}


def ra8p1_map(nor_length=0x400000, nor_at=0x93c00000, code_limit=0x02060000, **moved):
    """Return EK-RA8P1 map text laid out as GNU ld writes it; ``moved`` gives
    other values to symbols of RA8P1."""
    at = dict(RA8P1, **moved)
    return f'''Memory Configuration

Name             Origin             Length             Attributes
MRAM             0x02000000         0x00100000         xr
SRAM             0x22004000         0x0019c000         xrw
SURFACE_NOR      0x93c00000         {nor_length:#010x}         xr
SURFACE_RAM      0x68000000         0x04000000         rw
*default*        0x00000000         0xffffffff

Linker script and memory map

                0x02000000                        __flash_start = ORIGIN (MRAM)
                {code_limit:#010x}                        __tiku_code_limit = (__tiku_layout_code_cap - 0x0)
                0x02100000                        __tiku_nvm_mram_end = __tiku_layout_top

.surface_image  0x68000000   0x17f060 load address {nor_at:#010x}
                0x68000000                        __surface_image_start = .
                {at['__surface_image_end']:#010x}                        __surface_image_end = .
                {nor_at:#010x}                        __surface_nor_start = LOADADDR (.surface_image)

.data           0x22004000     0x5b7c load address 0x0204ca00
                0x22004000                        __data_start = .
                {at['__data_end']:#010x}                        __data_end = .
                0x0204ca00                        __data_load = LOADADDR (.data)

.surface_zero   0x6817f080    0x98bc0
                {at['__surface_psram_bss_end']:#010x}                        __surface_psram_bss_end = .
                {at['__tier_sram_start']:#010x}                        __tier_sram_start = __tiku_tier_span_start
                {at['__tier_sram_end']:#010x}                        __tier_sram_end = (__tiku_tier_span_limit - __tiku_tier_reserve)

.persistent     0x020fc000      0x6a0
                0x020fc000                        __persistent_start = .
                {at['__persistent_end']:#010x}                        __persistent_end = .
'''


class Ra8p1Candidate:
    """Write an EK-RA8P1 candidate directory into a temporary directory."""

    def __init__(self, tmp, elf=None, **map_args):
        self.dir = Path(tmp) / 'build'
        self.dir.mkdir()
        (self.dir / 'native.elf').write_bytes(elf32(dict(RA8P1, **(elf or {}))))
        (self.dir / 'main.map').write_text(ra8p1_map(**map_args))

    def measure(self):
        return size.measure_ra8p1(str(self.dir))


def ra8p1_limits(**reserves):
    regions = {name: {'min_remaining': 0, 'reason': 'test'} for name in size.RA8P1_REGIONS}
    for name, value in reserves.items():
        regions[name.replace('_', ' ')]['min_remaining'] = value
    return {'schema': 1, 'board': 'ra8p1', 'regions': regions}


# The S31 link of tikuSurface af3f2f0 on the Korvo-1: the symbols the link
# places by what it holds, and the bytes of its constants.
S31 = {'__tiku_s31_irom_start': 0x40020020, '__tiku_s31_irom_end': 0x401f3b00,
       '__surface_psram_bss_end': 0x50ff3800,
       '__tier_sram_start': 0x2f046ec0, '__tier_sram_end': 0x2f05c000}
S31_RODATA = 0xe18c
S31_IMAGE = 2150368
S31_BOARD = 'esp32s31_korvo1'


def s31_map(irom_length=0x1fffe0, static_length=0xa0000, rodata=S31_RODATA, **moved):
    """Return S31 map text laid out as GNU ld writes it; ``moved`` gives
    other values to symbols of S31."""
    at = dict(S31, **moved)
    return f'''Memory Configuration

Name             Origin             Length             Attributes
SRAM             0x2f000000         0x00060000         xrw
DROM             0x40000020         0x0001ffe0         r
IROM             0x40020020         {irom_length:#010x}         xr
PSRAMSTATIC      0x50f60000         {static_length:#010x}         rw
*default*        0x00000000         0xffffffff

Linker script and memory map

.flash.rodata   0x40000020     {rodata:#x}
 *(.app_desc)

.flash.text     0x40020020   0x1d3ae0
                {at['__tiku_s31_irom_start']:#010x}                        __tiku_s31_irom_start = .
                {at['__tiku_s31_irom_end']:#010x}                        __tiku_s31_irom_end = .

.surface_psram  0x50f60000    0x93800
                0x50f60000                        __surface_psram_bss_start = .
                {at['__surface_psram_bss_end']:#010x}                        __surface_psram_bss_end = .
                0x2f060000                        __stack = (ORIGIN (SRAM) + LENGTH (SRAM))
                {at['__tier_sram_start']:#010x}                        __tier_sram_start = ALIGN (__retained_end, 0x40)
                {at['__tier_sram_end']:#010x}                        __tier_sram_end = (__stack - DEFINED (S31_FIRMWARE)?0x4000:0x1000)
                0x00010000                        __s31_tier_floor = DEFINED (__tier_sram_floor)?__tier_sram_floor:0x0
'''


def s31_image(segments, length=S31_IMAGE):
    """Return an application image of ``length`` bytes whose header lists
    ``segments``, pairs of address and bytes; the segments' data is not written."""
    head = bytes((0xE9, len(segments))) + bytes(22)
    listed, at = [], len(head)
    for address, count in segments:
        listed.append((at, struct.pack('<II', address, count)))
        at += 8 + count
    out = bytearray(max(length, at))
    out[:len(head)] = head
    for offset, header in listed:
        out[offset:offset + 8] = header
    return bytes(out)


def s31_table(parts=((0x01, 0x02, 0x9000, 0x6000, b'nvs'), (0x00, 0x00, 0x10000, 0x3f0000, b'tikuos'),
                     (0x40, 0x00, 0x400000, 0xbfe000, b'tiku_storage'))):
    """Return a partition table of ``parts``: type, subtype, offset, size and label."""
    entries = b''.join(struct.pack('<HBBII16sI', 0x50AA, kind, sub, offset, length, label, 0)
                       for kind, sub, offset, length, label in parts)
    return (entries + b'\xeb\xeb' + b'\xff' * 14 + bytes(16)).ljust(4096, b'\xff')


S31_SEGMENTS = ((0x40000020, S31_RODATA), (0x2f000000, 7780), (0x40020020, 0x1d3ae0),
                (0x2f001e64, 146984), (0x2f025c90, 22140))


class S31Candidate:
    """Write an S31 candidate directory into a temporary directory."""

    def __init__(self, tmp, elf=None, segments=S31_SEGMENTS, length=S31_IMAGE, table=None,
                 **map_args):
        self.dir = Path(tmp) / 'build'
        self.dir.mkdir()
        (self.dir / 'main.bin').write_bytes(s31_image(segments, length))
        (self.dir / 'partition-table.bin').write_bytes(s31_table() if table is None else table)
        (self.dir / 'main.elf').write_bytes(elf32(dict(S31, **(elf or {}))))
        (self.dir / 'main.map').write_text(s31_map(**map_args))

    def measure(self):
        return size.measure_s31(str(self.dir))


def s31_limits(**reserves):
    regions = {name: {'min_remaining': 0, 'reason': 'test'} for name in size.S31_REGIONS}
    for name, value in reserves.items():
        regions[name.replace('_', ' ')]['min_remaining'] = value
    return {'schema': 1, 'board': S31_BOARD, 'regions': regions}


class Candidate:
    """Write a candidate directory, a flash layout and limits into a temporary directory."""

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
        self.layout = Path(tmp) / 'flash_layout_p4x.def'
        self.layout.write_text(LAYOUT)

    def measure(self):
        return size.measure_p4x(str(self.dir), str(self.layout))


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
        self.assertEqual((184496, 1040384, 855888), tuple(rows['worker.bin'][k] for k in ('used', 'limit', 'remaining')))
        self.assertEqual((2247936, 4194304, 1946368), tuple(rows['assets.bin'][k] for k in ('used', 'limit', 'remaining')))
        self.assertEqual((965756, 1048576, 82820), tuple(rows['.surface_zero'][k] for k in ('used', 'limit', 'remaining')))
        self.assertEqual((None, None, 27840), tuple(rows['HP SRAM tier'][k] for k in ('used', 'limit', 'remaining')))
        self.assertEqual('0x2000 to 0x100000', rows['worker.bin']['span'])
        self.assertEqual('0x400000 to 0x800000', rows['assets.bin']['span'])
        self.assertEqual('0x4ff8d000 - 0x4ff86340', rows['HP SRAM tier']['span'])

    def test_render_prints_the_table_with_grouped_digits(self):
        text = size.render(Candidate(self.tmp.name).measure())
        self.assertIn('| worker.bin, 0x2000 to 0x100000 | 184,496 | 1,040,384 | 855,888 |', text)
        self.assertIn('| assets.bin, 0x400000 to 0x800000 | 2,247,936 | 4,194,304 | 1,946,368 |', text)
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

    def test_link_and_flash_layout_must_agree_on_the_desktop_range(self):
        cand = Candidate(self.tmp.name, assets_limit=0x220000)
        with self.assertRaisesRegex(size.SizeError, 'flash range holds'):
            cand.measure()

    def test_desktop_limit_may_be_a_symbol_of_the_map(self):
        cand = Candidate(self.tmp.name)
        text = (cand.dir / 'native.map').read_text()
        bounded = text.replace('(.surface_assets) <= 0x400000)', '(.surface_assets) <= __slot)')
        self.assertNotEqual(text, bounded)
        (cand.dir / 'native.map').write_text(bounded)
        with self.assertRaisesRegex(size.SizeError, '__slot, which the map does not define'):
            cand.measure()
        (cand.dir / 'native.map').write_text(bounded.replace(
            'LOAD build/p4x', '                0x00400000                        __slot = 0x400000\nLOAD build/p4x', 1))
        self.assertEqual(0x400000, cand.measure()[1]['limit'])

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

    def test_flash_layout_needs_each_range_once(self):
        cand = Candidate(self.tmp.name)
        cand.layout.write_text(LAYOUT + 'TIKU_P4_FLASH_RANGE(BOOT, 0x3000, 0x4000)\n')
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


class Ra8p1Tests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()

    def tearDown(self):
        self.tmp.cleanup()

    def rows(self, **args):
        return {r['name']: r for r in Ra8p1Candidate(self.tmp.name, **args).measure()}

    def test_recorded_link_reproduces_each_row(self):
        rows = self.rows()
        self.assertEqual(list(size.RA8P1_REGIONS), list(rows))
        figures = {name: tuple(row[k] for k in ('used', 'limit', 'remaining'))
                   for name, row in rows.items()}
        self.assertEqual({'MRAM code': (337276, 393216, 55940),
                          '.persistent': (1696, 16384, 14688),
                          '.surface_image': (1568864, 4194304, 2625440),
                          'SDRAM': (2194496, 67108864, 64914368),
                          'SRAM tier': (None, None, 1500192)}, figures)
        self.assertEqual({'MRAM code': '0x2000000 to 0x2060000',
                          '.persistent': '0x20fc000 to 0x2100000',
                          '.surface_image': 'SURFACE_NOR 0x93c00000 + 0x400000',
                          'SDRAM': 'SURFACE_RAM 0x68000000 + 0x4000000',
                          'SRAM tier': '0x22190000 - 0x22021be0'},
                         {name: row['span'] for name, row in rows.items()})

    def test_image_limit_runs_from_its_load_address_to_the_region_end(self):
        row = self.rows(nor_at=0x93c01000)['.surface_image']
        self.assertEqual((1568864, 0x400000 - 0x1000), (row['used'], row['limit']))

    def test_code_limit_is_the_code_window(self):
        row = self.rows(code_limit=0x02058000)['MRAM code']
        self.assertEqual((337276, 0x58000, '0x2000000 to 0x2058000'),
                         (row['used'], row['limit'], row['span']))

    def test_symbol_that_differs_from_the_map_is_refused(self):
        for name in size.RA8P1_LINKED:
            with self.subTest(name=name), tempfile.TemporaryDirectory() as tmp:
                cand = Ra8p1Candidate(tmp, elf={name: RA8P1[name] + 64})
                with self.assertRaisesRegex(size.SizeError, name + '.*different links'):
                    cand.measure()

    def test_symbol_absent_from_the_elf_or_the_map_is_refused(self):
        cand = Ra8p1Candidate(self.tmp.name)
        elf = dict(RA8P1)
        del elf['__surface_image_end']
        (cand.dir / 'native.elf').write_bytes(elf32(elf))
        with self.assertRaisesRegex(size.SizeError, '__surface_image_end is not in both'):
            cand.measure()
        for name in size.RA8P1_LINKED + size.RA8P1_LAYOUT:
            with self.subTest(name=name), tempfile.TemporaryDirectory() as tmp:
                cand = Ra8p1Candidate(tmp)
                text = (cand.dir / 'main.map').read_text().replace(f' {name} = ', f' {name}_x = ')
                (cand.dir / 'main.map').write_text(text)
                with self.assertRaisesRegex(size.SizeError, name + r'\b'):
                    cand.measure()

    def test_map_without_a_desktop_region_is_refused(self):
        for name in ('SURFACE_NOR', 'SURFACE_RAM'):
            with self.subTest(name=name), tempfile.TemporaryDirectory() as tmp:
                cand = Ra8p1Candidate(tmp)
                text = (cand.dir / 'main.map').read_text().replace(name + ' ', 'OTHER_REGN ')
                (cand.dir / 'main.map').write_text(text)
                with self.assertRaisesRegex(size.SizeError, f'no {name} memory region'):
                    cand.measure()

    def test_missing_file_is_named(self):
        for name in size.RA8P1_FILES:
            with self.subTest(name=name), tempfile.TemporaryDirectory() as tmp:
                cand = Ra8p1Candidate(tmp)
                (cand.dir / name).unlink()
                with self.assertRaisesRegex(size.SizeError, name + ': missing'):
                    cand.measure()

    def test_recorded_link_passes_the_committed_limits(self):
        data = size.load_limits(str(ROOT / 'bench/limits/ra8p1.json'), 'ra8p1')
        self.assertEqual(set(size.RA8P1_REGIONS), set(data['regions']))
        rows = size.judge(Ra8p1Candidate(self.tmp.name).measure(), data)
        self.assertEqual(['passed'] * 5, [r['status'] for r in rows])

    def test_image_region_lowered_below_use_fails(self):
        rows = size.judge(Ra8p1Candidate(self.tmp.name, nor_length=0x100000).measure(),
                          ra8p1_limits())
        status = {r['name']: r['status'] for r in rows}
        self.assertEqual('failed', status.pop('.surface_image'))
        self.assertEqual(['passed'] * 4, list(status.values()))
        image = next(r for r in rows if r['name'] == '.surface_image')
        self.assertEqual(0x100000 - 1568864, image['remaining'])
        self.assertIn('over its limit', image['reason'])

    def test_tier_below_the_committed_floor_fails(self):
        data = size.load_limits(str(ROOT / 'bench/limits/ra8p1.json'), 'ra8p1')
        cand = Ra8p1Candidate(self.tmp.name, elf={'__tier_sram_start': 0x22190000 - 262143},
                              __tier_sram_start=0x22190000 - 262143)
        tier = next(r for r in size.judge(cand.measure(), data) if r['name'] == 'SRAM tier')
        self.assertEqual(('failed', 262143), (tier['status'], tier['remaining']))

    def test_limits_name_the_regions_of_their_board(self):
        path = Path(self.tmp.name) / 'limits.json'
        path.write_text(json.dumps(ra8p1_limits()))
        self.assertEqual('ra8p1', size.load_limits(str(path), 'ra8p1')['board'])
        path.write_text(json.dumps(dict(limits(), board='ra8p1')))
        with self.assertRaisesRegex(size.SizeError, r"'\.persistent' is missing"):
            size.load_limits(str(path), 'ra8p1')
        path.write_text(json.dumps(dict(ra8p1_limits(), board='p4x_function_ev')))
        with self.assertRaisesRegex(size.SizeError, r"'\.persistent' is not measured"):
            size.load_limits(str(path), 'p4x_function_ev')

    def test_measure_and_files_go_by_the_board(self):
        cand = Ra8p1Candidate(self.tmp.name)
        rows = size.measure('ra8p1', str(cand.dir), 'unused')
        self.assertEqual(list(size.RA8P1_REGIONS), [r['name'] for r in rows])
        self.assertEqual(('native.elf', 'main.map'), size.files('ra8p1'))
        self.assertEqual(size.P4X_FILES, size.files('p4x_function_ev'))


class S31Tests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()

    def tearDown(self):
        self.tmp.cleanup()

    def rows(self, **args):
        return {r['name']: r for r in S31Candidate(self.tmp.name, **args).measure()}

    def test_recorded_link_reproduces_each_row(self):
        rows = self.rows()
        self.assertEqual(list(size.S31_REGIONS), list(rows))
        figures = {name: tuple(row[k] for k in ('used', 'limit', 'remaining'))
                   for name, row in rows.items()}
        self.assertEqual({'main.bin': (2150368, 4128768, 1978400),
                          'flash constants': (57740, 131040, 73300),
                          'flash code': (1915616, 2097120, 181504),
                          'PSRAM statics': (604160, 655360, 51200),
                          'SRAM tier': (None, None, 86336)}, figures)
        self.assertEqual({'main.bin': '0x10000 to 0x400000',
                          'flash constants': 'DROM 0x40000020 + 0x1ffe0',
                          'flash code': 'IROM 0x40020020 + 0x1fffe0',
                          'PSRAM statics': 'PSRAMSTATIC 0x50f60000 + 0xa0000',
                          'SRAM tier': '0x2f05c000 - 0x2f046ec0'},
                         {name: row['span'] for name, row in rows.items()})

    def test_image_limit_is_the_one_application_partition(self):
        parts = ((0x00, 0x00, 0x10000, 0x200000, b'tikuos'), (0x40, 0x00, 0x400000, 0x1000, b'x'))
        row = self.rows(table=s31_table(parts))['main.bin']
        self.assertEqual((2150368, 0x200000, '0x10000 to 0x210000'),
                         (row['used'], row['limit'], row['span']))
        for parts, said in ((((0x01, 0x02, 0x9000, 0x6000, b'nvs'),), 'holds 0 application partitions'),
                            (((0x00, 0x00, 0x10000, 0x100000, b'a'),
                              (0x00, 0x10, 0x110000, 0x100000, b'b')),
                             'holds 2 application partitions')):
            with self.subTest(parts=parts), tempfile.TemporaryDirectory() as tmp:
                with self.assertRaisesRegex(size.SizeError, 'partition-table.bin.*' + said):
                    S31Candidate(tmp, table=s31_table(parts)).measure()
        with tempfile.TemporaryDirectory() as tmp:
            with self.assertRaisesRegex(size.SizeError, 'partition-table.bin.*no partition table'):
                S31Candidate(tmp, table=b'\xff' * 4096).measure()

    def test_code_and_statics_limits_are_their_regions(self):
        rows = self.rows(irom_length=0x1dffe0, static_length=0x94000)
        self.assertEqual((1915616, 0x1dffe0), (rows['flash code']['used'], rows['flash code']['limit']))
        self.assertEqual((604160, 0x94000),
                         (rows['PSRAM statics']['used'], rows['PSRAM statics']['limit']))

    def test_image_of_another_link_is_refused(self):
        for at, said in ((0, 'constants'), (2, 'code')):
            for change in (4, -4):
                segments = list(S31_SEGMENTS)
                segments[at] = (segments[at][0], segments[at][1] + change)
                with self.subTest(at=at, change=change), tempfile.TemporaryDirectory() as tmp:
                    with self.assertRaisesRegex(size.SizeError, said + '.*different links'):
                        S31Candidate(tmp, segments=segments).measure()
            with self.subTest(at=at, missing=True), tempfile.TemporaryDirectory() as tmp:
                segments = [s for i, s in enumerate(S31_SEGMENTS) if i != at]
                with self.assertRaisesRegex(size.SizeError, said + '.*different links'):
                    S31Candidate(tmp, segments=segments).measure()

    def test_segment_length_is_the_section_to_a_multiple_of_four(self):
        segments = list(S31_SEGMENTS)
        segments[0] = (0x40000020, 0xe190)
        self.assertEqual(0xe18d, self.rows(segments=segments, rodata=0xe18d)['flash constants']['used'])

    def test_file_that_is_no_application_image_is_refused(self):
        cand = S31Candidate(self.tmp.name)
        for data, said in ((b'\x7fELF' + bytes(64), 'not an application image'),
                           (s31_image(S31_SEGMENTS)[:24 + 8 + S31_RODATA + 4], 'segment 1 lies outside the file'),
                           (bytes((0xE9, 2)) + bytes(22) + struct.pack('<II', 0x40000020, 1 << 30),
                            'segment 0 lies outside the file')):
            with self.subTest(said=said):
                (cand.dir / 'main.bin').write_bytes(data)
                with self.assertRaisesRegex(size.SizeError, 'main.bin.*' + said):
                    cand.measure()

    def test_symbol_that_differs_from_the_map_is_refused(self):
        for name in size.S31_LINKED:
            with self.subTest(name=name), tempfile.TemporaryDirectory() as tmp:
                cand = S31Candidate(tmp, elf={name: S31[name] + 64})
                with self.assertRaisesRegex(size.SizeError, name + '.*different links'):
                    cand.measure()

    def test_symbol_absent_from_the_elf_or_the_map_is_refused(self):
        for name in size.S31_LINKED:
            with self.subTest(name=name, where='elf'), tempfile.TemporaryDirectory() as tmp:
                cand = S31Candidate(tmp)
                elf = dict(S31)
                del elf[name]
                (cand.dir / 'main.elf').write_bytes(elf32(elf))
                with self.assertRaisesRegex(size.SizeError, name + ' is not in both'):
                    cand.measure()
            with self.subTest(name=name, where='map'), tempfile.TemporaryDirectory() as tmp:
                cand = S31Candidate(tmp)
                text = (cand.dir / 'main.map').read_text().replace(f' {name} = ', f' {name}_x = ')
                (cand.dir / 'main.map').write_text(text)
                with self.assertRaisesRegex(size.SizeError, name + r' is not in both'):
                    cand.measure()

    def test_map_without_a_region_or_the_constants_is_refused(self):
        for name in ('DROM', 'IROM', 'PSRAMSTATIC'):
            with self.subTest(name=name), tempfile.TemporaryDirectory() as tmp:
                cand = S31Candidate(tmp)
                text = (cand.dir / 'main.map').read_text().replace(name + ' ', 'OTHER_REGN ', 1)
                (cand.dir / 'main.map').write_text(text)
                with self.assertRaisesRegex(size.SizeError, f'no {name} memory region'):
                    cand.measure()
        cand = S31Candidate(self.tmp.name)
        text = (cand.dir / 'main.map').read_text().replace('.flash.rodata ', '.other.rodata ')
        (cand.dir / 'main.map').write_text(text)
        with self.assertRaisesRegex(size.SizeError, r'no \.flash\.rodata output section'):
            cand.measure()

    def test_missing_file_is_named(self):
        for name in size.S31_FILES:
            with self.subTest(name=name), tempfile.TemporaryDirectory() as tmp:
                cand = S31Candidate(tmp)
                (cand.dir / name).unlink()
                with self.assertRaisesRegex(size.SizeError, name + ': missing'):
                    cand.measure()

    def test_recorded_link_passes_the_committed_limits(self):
        data = size.load_limits(str(ROOT / 'bench/limits/esp32s31_korvo1.json'), S31_BOARD)
        self.assertEqual(set(size.S31_REGIONS), set(data['regions']))
        rows = size.judge(S31Candidate(self.tmp.name).measure(), data)
        self.assertEqual(['passed'] * 5, [r['status'] for r in rows])

    def test_image_over_its_partition_fails(self):
        rows = size.judge(S31Candidate(self.tmp.name, length=0x3f0001).measure(), s31_limits())
        status = {r['name']: r['status'] for r in rows}
        self.assertEqual('failed', status.pop('main.bin'))
        self.assertEqual(['passed'] * 4, list(status.values()))
        image = next(r for r in rows if r['name'] == 'main.bin')
        self.assertEqual((-1, '1 bytes over its limit'), (image['remaining'], image['reason'][:22]))

    def test_tier_below_the_committed_floor_fails(self):
        data = size.load_limits(str(ROOT / 'bench/limits/esp32s31_korvo1.json'), S31_BOARD)
        self.assertEqual(0x10000, data['regions']['SRAM tier']['min_remaining'])
        cand = S31Candidate(self.tmp.name, elf={'__tier_sram_start': 0x2f05c000 - 65535},
                            __tier_sram_start=0x2f05c000 - 65535)
        tier = next(r for r in size.judge(cand.measure(), data) if r['name'] == 'SRAM tier')
        self.assertEqual(('failed', 65535), (tier['status'], tier['remaining']))

    def test_measure_and_files_go_by_the_board(self):
        cand = S31Candidate(self.tmp.name)
        rows = size.measure(S31_BOARD, str(cand.dir), 'unused')
        self.assertEqual(list(size.S31_REGIONS), [r['name'] for r in rows])
        self.assertEqual(('main.bin', 'partition-table.bin', 'main.elf', 'main.map'),
                         size.files(S31_BOARD))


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
        rows = size.judge(Candidate(self.tmp.name).measure(), limits(**{'assets.bin': 1946369}))
        assets = next(r for r in rows if r['name'] == 'assets.bin')
        self.assertEqual('failed', assets['status'])
        self.assertIn('1,946,369', assets['reason'])

    def test_tier_reserve_fails_when_the_tier_is_smaller(self):
        rows = size.judge(Candidate(self.tmp.name).measure(), limits(HP_SRAM_tier=27841))
        self.assertEqual('failed', next(r for r in rows if r['name'] == 'HP SRAM tier')['status'])

    def test_difference_from_the_parent_is_the_change_in_remaining_bytes(self):
        parent = {'worker.bin': {'remaining': 855896}, '.surface_zero': {'remaining': 82820}}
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

    def test_limits_that_are_not_an_object_with_regions_are_refused(self):
        path = Path(self.tmp.name) / 'limits.json'
        path.write_text('{')
        with self.assertRaisesRegex(size.SizeError, 'limits.json: '):
            size.load_limits(str(path), 'p4x_function_ev')
        data = limits()
        data['regions'] = []
        with self.assertRaisesRegex(size.SizeError, 'no regions'):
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
        rows = size.measure(read['board'], read['directory'], str(cand.layout))
        self.assertEqual(list(size.P4X_REGIONS), [r['name'] for r in rows])

    def test_manifest_without_a_board_or_with_a_bad_parent_is_refused(self):
        for data in ('{', [], {}, {'board': 7},
                     {'board': 'p4x_function_ev', 'parent_regions': {'worker.bin': 5}},
                     {'board': 'p4x_function_ev', 'parent_regions': {'x': {'remaining': '1'}}}):
            with self.assertRaises(size.SizeError, msg=repr(data)):
                size.read_candidate(self.write(data))

    def test_board_without_a_size_profile_is_refused(self):
        with self.assertRaisesRegex(size.SizeError, 'no size profile.*esp32s31_function_coreboard1'):
            size.measure('esp32s31_function_coreboard1', self.tmp.name, 'unused')
        with self.assertRaisesRegex(size.SizeError, 'no size profile.*esp32s31_function_coreboard1'):
            size.files('esp32s31_function_coreboard1')
        path = Path(self.tmp.name) / 'limits.json'
        path.write_text(json.dumps(dict(limits(), board='esp32s31_function_coreboard1')))
        with self.assertRaisesRegex(size.SizeError, 'no size profile.*esp32s31_function_coreboard1'):
            size.load_limits(str(path), 'esp32s31_function_coreboard1')

    def test_digests_name_each_candidate_file(self):
        cand = Candidate(self.tmp.name)
        digests = size.file_digests(str(cand.dir), size.P4X_FILES)
        self.assertEqual(set(size.P4X_FILES), set(digests))
        import hashlib
        self.assertEqual(hashlib.sha256((cand.dir / 'native.map').read_bytes()).hexdigest(),
                         digests['native.map'])


if __name__ == '__main__':
    unittest.main()
