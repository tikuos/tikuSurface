#!/usr/bin/env python3
#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# test_p4x_process_image.py - Process image tests
#
# Checks the attribution of regions in the P4X image to the processes that own
# them.
#
# SPDX-License-Identifier: Apache-2.0

"""Check P4X process attribution across loaded and zero-initialized sections."""
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from p4x_process_image import PROCESSES, account


class ProcessImageTests(unittest.TestCase):
    def setUp(self):
        self.sections = {".data": (0x1000, 40, True), ".bss": (0x1100, 40, False),
                         ".surface_assets": (0x2000, 40, True),
                         ".surface_zero": (0x2100, 40, False)}
        self.addresses = dict(zip(PROCESSES, [0x1000, 0x1004, 0x2000, 0x1100, 0x2100]))
        objects = ["shell/tiku_shell.o", "boot/tiku_p4x_psram.o",
                   "tikukits/net/bluetooth/tiku_bt.o", "tikuSurface/platform/tikuos/bindings.o",
                   "desktop/libsurface_desktop.a(terminal.o)"]
        self.entries = [
            {"address": address, "size": 4, "object": obj, "section": ".data." + process}
            for (process, address), obj in zip(self.addresses.items(), objects)
        ]
        self.entries.append({"address": 0x2004, "size": 8, "object": "kernel/scheduler.o",
                             "section": ".text.shared"})

    def test_ready_and_zero_initialized_bytes(self):
        total, owners = account(self.entries, self.sections, self.addresses)
        self.assertEqual(total, [80, 80, 80])
        self.assertEqual(owners["tiku_bt_runner"], [0, 4, 4])
        self.assertEqual(owners["terminal_process"], [0, 4, 0])
        self.assertEqual(owners["surface_process"], [4, 0, 0])
        self.assertEqual(owners["tiku_shell_process"], [4, 0, 4])
        self.assertEqual(owners["p4x_hid"], [4, 0, 4])

    def test_image_without_bluetooth(self):
        addresses = {name: address for name, address in self.addresses.items()
                     if name not in {"p4x_hid", "tiku_bt_runner"}}
        totals, owners = account(self.entries, self.sections, addresses)
        self.assertEqual(totals, [80, 80, 80])
        self.assertEqual(set(owners), set(addresses))
        self.assertEqual(owners["surface_process"], [4, 0, 0])

    def test_duplicate_contribution(self):
        self.entries.append(self.entries[0])
        with self.assertRaisesRegex(ValueError, "Overlapping"):
            account(self.entries, self.sections, self.addresses)

    def test_process_record_charged_to_wrong_component(self):
        self.entries[4]["object"] = "desktop/libsurface_desktop.a(runtime.o)"
        with self.assertRaisesRegex(ValueError, "Missing process control blocks"):
            account(self.entries, self.sections, self.addresses)


if __name__ == "__main__":
    unittest.main()
