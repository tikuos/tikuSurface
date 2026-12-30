#!/usr/bin/env python3
#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# p4x_process_image.py - Process memory accounting
#
# Assigns allocated ELF sections to their owners and emits the P4X process
# footprint table.
#
# SPDX-License-Identifier: Apache-2.0

"""Build the P4X process footprint table from allocated ELF sections and their owners."""
from pathlib import Path
import re
import struct
import subprocess
import sys

from check_placement import contributions, symbols


PROCESSES = ("tiku_shell_process", "p4x_hid", "tiku_bt_runner",
             "surface_process", "terminal_process")
REQUIRED_PROCESSES = {"tiku_shell_process", "surface_process", "terminal_process"}
PSRAM = {".surface_assets", ".surface_zero"}
SRAM = {".text", ".p4x_hash", ".process_image", ".rodata", ".data", ".bss", ".fault_record",
        ".video_inside", ".video_pool"}


def owner(entry):
    """Assign implementation objects to linked components. Shared code has no PID."""
    obj = "/" + entry["object"]
    section = entry["section"]
    if section == ".process_image":
        return None
    if "/shell/tiku_shell" in obj or "/shell/commands/tiku_shell_cmd_" in obj:
        return "tiku_shell_process"
    if obj.endswith(("/tiku_hog.o", "/tiku_hog_names.o", "/tiku_hid_report.o")):
        return "p4x_hid"
    if obj.endswith("/boot/tiku_p4x_psram.o") and (
            section.rsplit(".", 1)[-1] in {"input_timer", "p4x_hid", "bond_store_ready",
                                           "tiku_process_thread_p4x_hid"}
            or ".preparing." in section):
        return "p4x_hid"
    if obj.endswith(("/net/bluetooth/tiku_bt.o", "/tiku_hosted_ble_arch.o")):
        return "tiku_bt_runner"
    if obj.endswith(("/terminal_io.o", "/libsurface_desktop.a(terminal.o)",
                     "/libsurface_desktop.a(tiku_term.o)")):
        return "terminal_process"
    if "/libsurface_desktop.a(" in obj or "/tikuSurface/platform/tikuos/" in obj:
        return "surface_process"
    return None


def allocated_sections(objdump, elf):
    lines = subprocess.check_output([objdump, "-h", elf], text=True).splitlines()
    sections = {}
    for line, flags in zip(lines, lines[1:]):
        fields = line.split()
        if not fields or not fields[0].isdigit() or "ALLOC" not in flags:
            continue
        name, size, base = fields[1], int(fields[2], 16), int(fields[3], 16)
        if not size:
            continue
        if name not in SRAM | PSRAM:
            raise ValueError(f"Missing memory tier for allocated section {name}")
        sections[name] = (base, size, "LOAD" in flags)
    return sections


def account(entries, sections, addresses):
    """Count resident section bytes by tier and initialized bytes again in flash."""
    totals = [0, 0, 0]
    owners = {name: [0, 0, 0] for name in addresses}
    records = set()
    for name, (base, size, loaded) in sections.items():
        tier = int(name in PSRAM)
        totals[tier] += size
        if loaded:
            totals[2] += size
        end = base + size
        ranges = []
        for entry in entries:
            start = entry["address"]
            if not base <= start < end:
                continue
            length = entry["size"]
            stop = start + length
            if stop > end:
                raise ValueError(f"Input section crosses {name}: {entry}")
            ranges.append((start, stop))
            process = owner(entry)
            if process in owners:
                owners[process][tier] += length
                if loaded:
                    owners[process][2] += length
                if start <= addresses[process] < stop:
                    records.add(process)
        ranges.sort()
        if any(current[0] < previous[1] for previous, current in zip(ranges, ranges[1:])):
            raise ValueError(f"Overlapping contributions in {name}")
    if records != set(addresses):
        raise ValueError(f"Missing process control blocks: {sorted(set(addresses) - records)}")
    return totals, owners


def main(prefix, elf, link_map, output):
    sections = allocated_sections(prefix + "objdump", elf)
    native = symbols(prefix, elf)
    missing = REQUIRED_PROCESSES - native.keys()
    if missing:
        raise ValueError(f"Missing required processes: {sorted(missing)}")
    addresses = {process: native[process]["address"] for process in PROCESSES if process in native}
    totals, owners = account(contributions(Path(link_map)), sections, addresses)
    table = bytearray(struct.pack("<3I", *totals))
    for process in addresses:
        table.extend(struct.pack("<4I", addresses[process], *owners[process]))
    slot, capacity, loaded = sections[".process_image"]
    if (not loaded or native["tiku_process_image"]["address"] != slot or
            len(table) > capacity or (capacity - len(table)) % 16):
        raise ValueError("P4X process image layout does not fit the linked table")
    Path(output).write_bytes(table.ljust(capacity, b"\0"))


if __name__ == "__main__":
    main(*sys.argv[1:])
