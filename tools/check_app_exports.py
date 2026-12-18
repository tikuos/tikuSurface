#!/usr/bin/env python3
#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# check_app_exports.py - Application export checks
#
# Compares the installed SDK with the function types and addresses retained in
# the linked image.
#
# SPDX-License-Identifier: Apache-2.0

"""Compare the installed SDK to the addresses and types retained by the firmware."""
import argparse
from pathlib import Path
import struct
from zipfile import ZipFile
from elftools.elf.elffile import ELFFile


def verify(image, archive):
    with ZipFile(archive) as sdk:
        target = sdk.read("target.txt").decode().strip() if "target.txt" in sdk.namelist() else "esp32-p4x"
        digest = bytes.fromhex(sdk.read("identity.sha256").decode())
        imports = [line.split() for line in sdk.read("imports.txt").decode().splitlines()]
    with image.open("rb") as stream:
        elf = ELFFile(stream)
        table = elf.get_section_by_name(".symtab")
        symbols = {s.name: s for s in table.iter_symbols()
                   if s["st_info"]["bind"] in ("STB_GLOBAL", "STB_WEAK") and s["st_shndx"] != "SHN_UNDEF"}
        sections = { "esp32-p4x": (".surface_assets",),
                     "esp32-s31": (".flash.rodata", ".flash.text"),
                     "ek-ra8p1": (".surface_image", ".rodata", ".text") }[target]
        resident_data = [(section["sh_addr"], section.data()) for name in sections
                         if (section := elf.get_section_by_name(name)) is not None]

        def resident(address, size):
            for base, data in resident_data:
                offset = address - base
                if 0 <= offset <= len(data) - size:
                    return data[offset:offset+size]
            raise ValueError("export table outside the resident desktop payload")

        header = resident(symbols["tiku_surface_app_exports"]["st_value"], 40)
        fingerprint, count, entries = struct.unpack("<32sII", header)
        if fingerprint != digest or count != len(imports):
            raise ValueError("firmware and SDK export contracts differ")
        names = [name for _, name in imports]
        if names != sorted(set(names)):
            raise ValueError("export names must be unique and sorted")
        for i, (kind, name) in enumerate(imports):
            label, address, is_function = struct.unpack("<III", resident(entries+12*i, 12))
            sym = symbols.get(name)
            expected_type = {"object": "STT_OBJECT", "function": "STT_FUNC"}[kind]
            if (sym is None or sym["st_value"] != address or sym["st_info"]["type"] != expected_type
                    or is_function != int(kind == "function")
                    or resident(label, len(name)+1) != name.encode()+b"\0"):
                raise ValueError(f"firmware definition or export entry differs for {name}")
        print(f"{count} SDK exports match firmware kinds and addresses, fingerprint {digest.hex()}")


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("image", type=Path)
    p.add_argument("archive", type=Path)
    args = p.parse_args()
    try:
        verify(args.image, args.archive)
    except (KeyError, ValueError) as error:
        raise SystemExit(str(error))
