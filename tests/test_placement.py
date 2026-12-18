#!/usr/bin/env python3
#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# test_placement.py - Firmware layout tests
#
# Supplies invalid image layouts to the placement checker and verifies that it
# rejects them.
#
# SPDX-License-Identifier: Apache-2.0

"""Exercise firmware placement refusals without requiring a cross compiler."""
import importlib.util
from pathlib import Path
import unittest

spec = importlib.util.spec_from_file_location('placement', Path(__file__).resolve().parents[1] / 'tools/check_placement.py')
placement = importlib.util.module_from_spec(spec)
spec.loader.exec_module(placement)


class PlacementTests(unittest.TestCase):
    """Reject misplaced product/resident ranges and exhausted budgets."""

    def baseline(self):
        """Construct the required symbol contract inside admitted ranges."""
        names = ('surface_runtime_start', 'surface_runtime_poll', 'tiku_application_start', 'surface_paint')
        inputs = {name: {'address': 0, 'size': 4, 'kind': 'T'} for name in names}
        final = {name: dict(value, address=placement.IROM[0] + i * 8) for i, (name, value) in enumerate(inputs.items())}
        final.update({name: {'address': placement.SRAM[0], 'size': 4, 'kind': 'T'} for name in placement.RESIDENT})
        for name, address in (('__tiku_s31_irom_end', placement.IROM[0] + 800000),
                              ('__surface_irom_start', placement.IROM[0]),
                              ('__surface_irom_end', placement.IROM[0] + 1000),
                              ('__tier_sram_start', placement.SRAM[0]),
                              ('__tier_sram_end', placement.SRAM[0] + 102720)):
            final[name] = {'address': address, 'size': 0, 'kind': 'A'}
        return final, inputs

    def test_workspace_arithmetic_placement(self):
        """Keep the workspace clock conversion out of resident SRAM."""
        final, inputs = self.baseline()
        final['__floatdisf'] = {'address': placement.SRAM[0] + 100, 'size': 136, 'kind': 'T'}
        with self.assertRaisesRegex(ValueError, 'Workspace arithmetic'):
            placement.validate(final, inputs)
        final['__floatdisf']['address'] = placement.IROM[0] + 100
        placement.validate(final, inputs)

    def test_core_desktop_budget(self):
        """Bound native workspace and Tracker code independently of application additions."""
        final, inputs = self.baseline()
        final['surface_desktop_create'] = {'address': placement.IROM[0] + 100, 'size': 8, 'kind': 'T'}
        final['__surface_irom_end']['address'] = placement.IROM[0] + 229376
        self.assertEqual(placement.validate(final, inputs)['ui_irom_budget_bytes'], 229376)
        final['__surface_irom_end']['address'] += 1
        with self.assertRaises(ValueError):
            placement.validate(final, inputs)
        final['__surface_irom_end']['address'] -= 1
        final['__tiku_s31_irom_end']['address'] = placement.IROM[1] - 65535
        with self.assertRaisesRegex(ValueError, 'image IROM reserve'):
            placement.validate(final, inputs)

    def test_editor_composition_budget(self):
        final, inputs = self.baseline()
        final['surface_editor_start'] = {'address': placement.IROM[0] + 100, 'size': 8, 'kind': 'T'}
        final['__surface_irom_end']['address'] = placement.IROM[0] + 262144
        self.assertEqual(placement.validate(final, inputs)['ui_irom_budget_bytes'], 262144)
        final['__surface_irom_end']['address'] += 1
        with self.assertRaises(ValueError):
            placement.validate(final, inputs)

    def test_reader_composition_budget(self):
        final, inputs = self.baseline()
        final['surface_reader_start'] = {'address': placement.IROM[0] + 100, 'size': 8, 'kind': 'T'}
        final['__surface_irom_end']['address'] = placement.IROM[0] + 327680
        self.assertEqual(placement.validate(final, inputs)['ui_irom_budget_bytes'], 327680)
        final['__surface_irom_end']['address'] += 1
        with self.assertRaises(ValueError):
            placement.validate(final, inputs)

    def test_diff_composition_budget(self):
        final, inputs = self.baseline()
        final['surface_diff_start'] = {'address': placement.IROM[0] + 100, 'size': 8, 'kind': 'T'}
        final['__surface_irom_end']['address'] = placement.IROM[0] + 393216
        self.assertEqual(placement.validate(final, inputs)['ui_irom_budget_bytes'], 393216)
        final['__surface_irom_end']['address'] += 1
        with self.assertRaises(ValueError):
            placement.validate(final, inputs)

    def test_editor_lines_composition_budget(self):
        final, inputs = self.baseline()
        final['tiku_edit_lines'] = {'address': placement.IROM[0] + 100, 'size': 8, 'kind': 'T'}
        final['__surface_irom_end']['address'] = placement.IROM[0] + 458752
        self.assertEqual(placement.validate(final, inputs)['ui_irom_budget_bytes'], 458752)
        final['__surface_irom_end']['address'] += 1
        with self.assertRaises(ValueError):
            placement.validate(final, inputs)
        final['__surface_irom_end']['address'] -= 1
        final['__tiku_s31_irom_end']['address'] = placement.IROM[1] - 65535
        with self.assertRaisesRegex(ValueError, 'image IROM reserve'):
            placement.validate(final, inputs)

    def test_image_headroom(self):
        final, inputs = self.baseline()
        final['__tiku_s31_irom_end']['address'] = placement.IROM[1] - 65535
        with self.assertRaisesRegex(ValueError, 'image IROM reserve'):
            placement.validate(final, inputs)

    def test_console_foreground_placement(self):
        final, inputs = self.baseline()
        for name in ('surface_os_console_open', 'tiku_console_inject', 'tiku_console_inject_clear'):
            final[name] = {'address': placement.IROM[0], 'size': 4, 'kind': 'T'}
        placement.validate(final, inputs)
        final['tiku_console_inject']['address'] = placement.SRAM[0]
        with self.assertRaisesRegex(ValueError, 'Console foreground helper outside IROM'):
            placement.validate(final, inputs)

    def test_basic_foreground_placement(self):
        final, inputs = self.baseline()
        for name in ('surface_os_program_start', 'tiku_basic_job_start_owned', 'tiku_basic_job_stop_owned', 'strcspn'):
            final[name] = {'address': placement.IROM[0], 'size': 4, 'kind': 'T'}
        placement.validate(final, inputs)
        final['strcspn']['address'] = placement.SRAM[0]
        with self.assertRaisesRegex(ValueError, 'BASIC foreground helper outside IROM'):
            placement.validate(final, inputs)

    def test_device_foreground_placement(self):
        final, inputs = self.baseline()
        for name in ('surface_os_device_read', 'tiku_vfs_read_passive'):
            final[name] = {'address': placement.IROM[0], 'size': 4, 'kind': 'T'}
        placement.validate(final, inputs)
        final['tiku_vfs_read_passive']['address'] = placement.SRAM[0]
        with self.assertRaisesRegex(ValueError, 'Device foreground helper outside IROM'):
            placement.validate(final, inputs)

    def test_vfs_foreground_placement(self):
        final, inputs = self.baseline()
        for name in ('surface_os_vfs_list', 'tiku_vfs_child_at'):
            final[name] = {'address': placement.IROM[0], 'size': 4, 'kind': 'T'}
        placement.validate(final, inputs)
        final['tiku_vfs_child_at']['address'] = placement.SRAM[0]
        with self.assertRaisesRegex(ValueError, 'VFS foreground helper outside IROM'):
            placement.validate(final, inputs)

    def test_symbol_placement(self):
        final, inputs = self.baseline()
        self.assertEqual(placement.validate(final, inputs)['ui_irom_bytes'], 1000)
        for name, address in (('surface_paint', placement.SRAM[0]), ('memcpy', placement.IROM[0])):
            changed = {key: dict(value) for key, value in final.items()}
            changed[name]['address'] = address
            with self.assertRaises(ValueError):
                placement.validate(changed, inputs)

    def test_budgets_and_missing_anchor(self):
        for name, address in (('__surface_irom_end', placement.IROM[0] + 196609),
                              ('__tier_sram_end', placement.SRAM[0] + 100319)):
            final, inputs = self.baseline()
            final[name]['address'] = address
            with self.assertRaises(ValueError):
                placement.validate(final, inputs)
        final, inputs = self.baseline()
        del final['tiku_s31_time']
        with self.assertRaises(ValueError):
            placement.validate(final, inputs)

    def test_anonymous_constants_and_writable_ranges(self):
        good = {'section': '.srodata.cst4', 'address': placement.IROM[0], 'size': 4}
        self.assertEqual(placement.validate_sections([good]), 0)
        for entry in (dict(good, address=placement.SRAM[0]),
                      dict(good, address=placement.IROM[1] - 2),
                      dict(good, section='.bss.runtime', address=placement.SRAM[0], size=2049),
                      dict(good, section='.unknown')):
            with self.assertRaises(ValueError):
                placement.validate_sections([entry])

    def test_display_descriptor_accounting(self):
        descriptor = {'section': '.bss.descriptors', 'address': placement.SRAM[0],
                      'size': 6112, 'object': 'build/lcd/arch/esp32s31/tiku_display_arch.o'}
        state = dict(descriptor, section='.bss.state', size=1024)
        self.assertEqual(placement.validate_sections([descriptor, state], True), 1024)
        for entries in ([], [dict(descriptor, size=6113)], [descriptor, descriptor],
                        [dict(descriptor, object='unrelated.o')],
                        [descriptor, dict(state, size=2049)]):
            with self.assertRaises(ValueError):
                placement.validate_sections(entries, True)

    def test_nvm_orchestration_placement(self):
        """Reject flash-resident core paths, SRAM-resident async paths and moved writable state."""
        obj='build/lcd/arch/esp32s31/tiku_storage_arch.o'
        entries=[{'section': name, 'address': placement.IROM[0], 'size': 16, 'object': obj}
                 for name in ('.text.tiku_s31_storage_write_begin', '.text.tiku_s31_storage_write_poll')]
        resident={'section': '.text.tiku_mem_arch_nvm_flush_status', 'address': placement.SRAM[0],
                  'size': 16, 'object': obj}
        state=dict(resident,section='.bss.active_write',size=4)
        self.assertEqual(len(placement.validate_nvm_sections(entries+[resident,state])),2)
        for changed in (entries[:-1], [dict(entries[0],address=placement.SRAM[0])]+entries[1:],
                        entries+[dict(resident,address=placement.IROM[0])],
                        entries+[dict(state,address=placement.IROM[0])]):
            with self.assertRaises(ValueError):
                placement.validate_nvm_sections(changed)

    def test_tier_helper_regions(self):
        entries = [{'section': name, 'address': placement.IROM[0], 'size': 16}
                   for name in ('.text.arena_create', '.text.work_fit', '.text.tiku_tier_arena_create_span')]
        resident = {'section': '.text.tiku_tier_init', 'address': placement.SRAM[0], 'size': 16}
        self.assertEqual(len(placement.validate_tier_sections(entries + [resident])), 3)
        for altered in (entries[:-1], [dict(entries[0], address=placement.SRAM[0])] + entries[1:],
                        entries + [dict(resident, address=placement.IROM[0])]):
            with self.assertRaises(ValueError):
                placement.validate_tier_sections(altered)

    def test_sd_helper_regions(self):
        base = {'object': 'build/lcd/arch/esp32s31/tiku_sdcard_arch.o', 'size': 16}
        resident = dict(base, section='.text.crc7', address=placement.SRAM[0])
        flash = dict(base, section='.text.tiku_s31_sd_poll', address=placement.IROM[0])
        self.assertEqual(placement.validate_sections([resident, flash]), 0)
        for entries in ([dict(resident, address=placement.IROM[0]), flash],
                        [resident, dict(flash, address=placement.SRAM[0])],
                        [dict(resident, object='unrelated.o'), flash]):
            with self.assertRaises(ValueError):
                placement.validate_sections(entries)

    def test_media_regions(self):
        entries = [dict(object='tiku_mfs.o', section='.text.tiku_mfs_query_step', address=placement.IROM[0], size=16),
                   dict(object='tiku_media_card.o', section='.text.tiku_media_card_read_step', address=placement.IROM[0], size=16),
                   dict(object='tiku_mfs.o', section='.rodata.table', address=placement.IROM[0], size=16),
                   dict(object='tiku_media_card.o', section='.bss.service', address=placement.SRAM[0], size=16)]
        self.assertEqual(len(placement.validate_media_sections(entries)), 3)
        with self.assertRaises(ValueError):
            placement.validate_media_sections(entries[1:])
        for i in range(4):
            altered = [dict(e) for e in entries]
            altered[i]['address'] = placement.IROM[0] if i == 3 else placement.SRAM[0]
            with self.assertRaises(ValueError):
                placement.validate_media_sections(altered)
        placement.validate_media_sections(entries + [dict(object='tiku_mfs.o', section='.debug_info', address=0, size=16)])

    def test_transfer_snapshot_region(self):
        final, inputs = self.baseline()
        final['tiku_media_transfer_server_status'] = {'address': placement.IROM[0], 'size': 16, 'kind': 'T'}
        placement.validate(final, inputs)
        final['tiku_media_transfer_server_status']['address'] = placement.SRAM[0]
        with self.assertRaisesRegex(ValueError, 'Transfer snapshot outside IROM'):
            placement.validate(final, inputs)

    def test_radio_observation_region(self):
        final, inputs = self.baseline()
        final['tiku_wireless_observe'] = {'address': placement.IROM[0], 'size': 16, 'kind': 'T'}
        placement.validate(final, inputs)
        final['tiku_wireless_observe']['address'] = placement.SRAM[0]
        with self.assertRaisesRegex(ValueError, 'Radio observation outside IROM'):
            placement.validate(final, inputs)

    def test_storage_resident_symbols(self):
        final, inputs = self.baseline()
        for name in placement.STORAGE_RESIDENT_SYMBOLS:
            inputs[name] = {'address': 0, 'size': 4, 'kind': 'T'}
            final[name] = dict(inputs[name], address=placement.SRAM[0])
        placement.validate(final, inputs)
        final['tiku_s31_mfs_block_init']['address'] = placement.IROM[0]
        with self.assertRaises(ValueError):
            placement.validate(final, inputs)

    def test_i2c_helper_regions(self):
        entries = [{'section': name, 'address': placement.IROM[0], 'size': 16}
                   for name in ('.text.run_batch', '.text.budget_expired', '.text.tiku_i2c_arch_budget_begin')]
        resident = {'section': '.text.transact', 'address': placement.SRAM[0], 'size': 16}
        self.assertEqual(len(placement.validate_i2c_sections(entries + [resident])), 3)
        for altered in (entries[:-1], [dict(entries[0], address=placement.SRAM[0])] + entries[1:],
                        entries + [dict(resident, address=placement.IROM[0])]):
            with self.assertRaises(ValueError):
                placement.validate_i2c_sections(altered)

    def test_early_net_psram_separation(self):
        """Early network .bss sits in PSRAMSTATIC strictly ahead of desktop clear."""
        import sys
        tools_dir = str(Path(__file__).resolve().parents[1] / 'tools')
        if tools_dir not in sys.path:
            sys.path.insert(0, tools_dir)
        lspec = importlib.util.spec_from_file_location(
            'surface_linker', Path(tools_dir) / 'surface_linker.py')
        slink = importlib.util.module_from_spec(lspec)
        lspec.loader.exec_module(slink)
        base = (
            'MEMORY {\n'
            '    SRAM (rwx) : ORIGIN = 0x2f000000, LENGTH = 384K\n'
            '    IROM (rx) : ORIGIN = 0x40020020, LENGTH = DEFINED(S31_FIRMWARE) ? 1024K - 32 : 512K - 32\n'
            '}\n'
            'SECTIONS {\n'
            '    .flash.rodata : { *(EXCLUDE_FILE (*tiku_bt.o *tiku_shell_cmd_bt.o) .rodata* .srodata .srodata.*) } > DROM\n'
            '    .flash.text : {\n        *(.flash.text)\n    } > IROM\n'
            '    .bss (NOLOAD) : ALIGN(16) {\n'
            '        *(.bss .bss.* .sbss .sbss.* COMMON)\n'
            '    } > SRAM\n'
            '    .uninit (NOLOAD) : ALIGN(4096) {\n    } > SRAM\n'
            '}\n'
        )
        out = slink.native_desktop(slink.generate(base))
        early_pos = out.index('.net_early_psram (NOLOAD)')
        surf_pos = out.index('.surface_psram (NOLOAD)')
        self.assertLess(early_pos, surf_pos)
        self.assertIn('__tiku_s31_early_psram_start = .;', out[early_pos:surf_pos])
        self.assertIn('__tiku_s31_early_psram_end = .;', out[early_pos:surf_pos])
        self.assertIn('*tikukits/net/ipv4/tiku_kits_net_tcp.o(.bss .bss.* COMMON)', out[early_pos:surf_pos])
        self.assertNotIn('tiku_kits_net_tcp.o', out[surf_pos:out.index('.uninit (NOLOAD)')])


if __name__ == '__main__':
    unittest.main()
