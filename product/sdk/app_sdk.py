#!/usr/bin/env python3
#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# app_sdk.py - Board application SDK
#
# Builds application packages with the installed C SDK and checks their
# imports against the firmware.
#
# SPDX-License-Identifier: Apache-2.0

"""Build and check a TikuSurface board application with the installed C SDK."""
import argparse
import hashlib
import json
import re
from pathlib import Path
import struct
import subprocess
import tempfile

P4X = "esp32-p4x"
S31 = "esp32-s31"
RA8P1 = "ek-ra8p1"
ARCH = ["-march=rv32imafc_zicsr_zifencei", "-mabi=ilp32f"]
RA8P1_ARCH = ["-mcpu=cortex-m85", "-mthumb", "-mfloat-abi=hard"]
_P4X_FLAGS = ARCH + ["-Os", "-std=gnu11", "-fPIC", "-mno-relax", "-msmall-data-limit=0",
                 "-ffunction-sections", "-fdata-sections", "-Werror=implicit-function-declaration",
                 "-D_DEFAULT_SOURCE", "-D_GNU_SOURCE", "-DTIKU_SURFACE_TIKUOS=1",
                 "-DTIKU_BOARD_ESP32_P4X_FUNCTION_EV_BOARD=1", "-DSURFACE_NATIVE_DESKTOP=1",
                 "-DSURFACE_APP_JOBS=1", "-DTIKU_APP_SO=1", "-DTIKU_EVENTS_MAX=32",
                 "-include", "tikuos_libc.h", "-include", "tiku_sdk_identity.h"]
_RA8P1_FLAGS = RA8P1_ARCH + ["-Os", "-std=gnu11", "-fPIC",
                 "-fno-asynchronous-unwind-tables", "-fno-unwind-tables",
                 "-ffunction-sections", "-fdata-sections", "-Werror=implicit-function-declaration",
                 "-D_DEFAULT_SOURCE", "-D_GNU_SOURCE", "-D_POSIX_MONOTONIC_CLOCK=200809L",
                 "-D_POSIX_THREADS=200809L", "-D_UNIX98_THREAD_MUTEX_ATTRIBUTES=1",
                 "-DTIKU_SURFACE_TIKUOS=1", "-DTIKU_BOARD_EK_RA8P1=1",
                 "-DSURFACE_NATIVE_DESKTOP=1", "-DTIKU_APP_SO=1", "-DTIKU_EVENTS_MAX=32",
                 "-include", "tikuos_libc.h", "-include", "tiku_sdk_identity.h"]


def board_target(sdk):
    profile = sdk/"target.txt"
    target = profile.read_text().strip() if profile.exists() else P4X
    if target not in (P4X, S31, RA8P1):
        raise ValueError("unknown SDK board target")
    return target


def compiler_flags(sdk):
    target = board_target(sdk)
    if target == P4X:
        return _P4X_FLAGS
    if target == RA8P1:
        return _RA8P1_FLAGS
    flags = list(_P4X_FLAGS)
    flags[flags.index("-DTIKU_BOARD_ESP32_P4X_FUNCTION_EV_BOARD=1")] = "-DTIKU_BOARD_ESP32S31_KORVO1=1"
    flags.remove("-DSURFACE_APP_JOBS=1")
    return flags


def fingerprint(sdk, prefix):
    """Hash the target's preprocessed SDK declarations, macros and export kinds."""
    declarations = subprocess.check_output([prefix+"gcc", *compiler_flags(sdk), "-I", sdk/"include",
                                            "-E", "-P", "-dD", "-x", "c", sdk/"contract.h"])
    inputs = [board_target(sdk).encode(), json.dumps(compiler_flags(sdk)).encode(), declarations,
              (sdk/"imports.txt").read_bytes(), (sdk/"layout.json").read_bytes()]
    digest = hashlib.sha256()
    for item in inputs:
        digest.update(struct.pack("<I", len(item)))
        digest.update(item)
    return digest.hexdigest()


def load_exports(sdk):
    exports = {}
    for line in (sdk/"imports.txt").read_text().splitlines():
        kind, name = line.split()
        if kind not in {"function", "object"} or not re.fullmatch(r"[A-Za-z_]\w*", name) or name in exports:
            raise ValueError(f"invalid export declaration {line}")
        exports[name] = kind
    if list(exports) != sorted(exports):
        raise ValueError("SDK export names must be sorted")
    return exports


def inspect(sdk, module):
    """Check the module identity, exported descriptor and imported relocation kinds."""
    from elftools.elf.elffile import ELFFile
    from elftools.elf.relocation import RelocationSection

    exports = load_exports(sdk)
    target = board_target(sdk)
    is_arm = target == RA8P1
    fingerprint_bytes = bytes.fromhex((sdk/"identity.sha256").read_text().strip())
    layout = json.loads((sdk/"layout.json").read_text())
    with module.open("rb") as stream:
        elf = ELFFile(stream)
        if is_arm:
            header_ok = (elf.elfclass == 32 and elf.little_endian and elf["e_machine"] == "EM_ARM"
                         and elf["e_type"] == "ET_DYN"
                         and (elf["e_flags"] & 0xff000000) == 0x05000000
                         and (elf["e_flags"] & 0x00000400) != 0)
        else:
            header_ok = (elf.elfclass == 32 and elf.little_endian and elf["e_machine"] == "EM_RISCV"
                         and elf["e_type"] == "ET_DYN" and elf["e_flags"] == 3)
        if not header_ok:
            raise ValueError("incompatible target or floating-point ABI")
        tag = elf.get_section_by_name(".tiku.abi")
        if tag is None or tag.data() != fingerprint_bytes:
            raise ValueError("module SDK fingerprint mismatch")
        dyn = elf.get_section_by_name(".dynsym")
        if dyn is None:
            raise ValueError("missing dynamic symbol table")
        published = []
        imports = set()
        for symbol in dyn.iter_symbols():
            if symbol["st_info"]["bind"] == "STB_LOCAL":
                continue
            if symbol["st_shndx"] == "SHN_UNDEF":
                if symbol.name not in exports:
                    raise ValueError(f"undeclared import {symbol.name}")
                imports.add(symbol.name)
            else:
                published.append(symbol)
        if len(published) != 1 or published[0].name != "tiku_app_v1" or (
                published[0]["st_info"]["type"], published[0]["st_size"]) != ("STT_OBJECT", layout["export"]):
            raise ValueError("module must export the RV32 tiku_app_v1 descriptor")
        if (published[0]["st_info"]["bind"] != "STB_GLOBAL" or
                published[0]["st_other"]["visibility"] != "STV_DEFAULT" or published[0]["st_value"] % 4):
            raise ValueError("expected an aligned global descriptor with default visibility")
        initialized = [seg for seg in elf.iter_segments() if seg["p_type"] == "PT_LOAD"]
        if (len(initialized) != 2 or [seg["p_flags"] for seg in initialized] != [5, 6]
                or initialized[0]["p_vaddr"] != 0):
            raise ValueError("expected an RX segment at zero followed by an RW segment")
        writable = [initialized[1]]
        def segment_at(address, size, file_backed=False):
            bound = "p_filesz" if file_backed else "p_memsz"
            for seg in initialized:
                if seg["p_vaddr"] <= address and address+size <= seg["p_vaddr"]+seg[bound]:
                    return seg
            raise ValueError("address outside loadable module storage")

        last_end = 0
        for seg in initialized:
            start, length, align = seg["p_vaddr"], seg["p_memsz"], seg["p_align"]
            if (not length or start < last_end or start+length > 0xffffffff or seg["p_filesz"] > length
                    or seg["p_offset"]+seg["p_filesz"] > elf.stream_len
                    or (align > 1 and (align & (align-1) or (start-seg["p_offset"]) % align))):
                raise ValueError("unsupported loadable segment")
            last_end = start + length
        if any(seg["p_type"] in ("PT_INTERP", "PT_TLS") for seg in elf.iter_segments()):
            raise ValueError("module requires an interpreter or TLS initialization")
        dynamic = elf.get_section_by_name(".dynamic")
        if is_arm:
            supported_tags = {"DT_NULL", "DT_PLTRELSZ", "DT_PLTGOT", "DT_HASH", "DT_STRTAB",
                              "DT_SYMTAB", "DT_REL", "DT_RELSZ", "DT_RELENT", "DT_STRSZ",
                              "DT_SYMENT", "DT_PLTREL", "DT_JMPREL", "DT_SYMBOLIC",
                              "DT_BIND_NOW", "DT_FLAGS", "DT_RELCOUNT", "DT_FLAGS_1"}
        else:
            supported_tags = {"DT_NULL", "DT_PLTRELSZ", "DT_PLTGOT", "DT_HASH", "DT_STRTAB",
                              "DT_SYMTAB", "DT_RELA", "DT_RELASZ", "DT_RELAENT", "DT_STRSZ",
                              "DT_SYMENT", "DT_PLTREL", "DT_JMPREL", "DT_RELACOUNT"}
        if dynamic is None or any(t.entry.d_tag not in supported_tags for t in dynamic.iter_tags()):
            raise ValueError("unsupported dynamic dependency or initializer")
        address = published[0]["st_value"]
        seg = segment_at(address, layout["export"], True)
        abi, size = struct.unpack_from("<II", seg.data(), address-seg["p_vaddr"])
        if abi != layout["abi"] or size != layout["descriptor"]:
            raise ValueError("Stomme application descriptor layout mismatch")
        identity_segment = segment_at(tag["sh_addr"], 32, True)
        if (identity_segment["p_flags"] & 2 or not tag["sh_flags"] & 2 or
                tag["sh_offset"] != identity_segment["p_offset"] + tag["sh_addr"] - identity_segment["p_vaddr"]):
            raise ValueError("SDK identity must be resident and read-only")
        descriptor_pointer = address + 8
        found_descriptor = False
        patched = set()
        for section in elf.iter_sections():
            if not section["sh_flags"] & 2:
                continue
            if section["sh_type"] == "SHT_RELR" or section["sh_flags"] & 0x400:
                raise ValueError("module TLS and packed relocations require a loader extension")
            if not isinstance(section, RelocationSection):
                continue
            if (is_arm and section.is_RELA()) or (not is_arm and not section.is_RELA()) or (
                    elf.get_section(section["sh_link"]).name != ".dynsym"):
                raise ValueError("unsupported relocation table")
            rw_data = writable[0].data()
            rw_vaddr = writable[0]["p_vaddr"]
            for relocation in section.iter_relocations():
                kind = relocation["r_info_type"]
                address = relocation["r_offset"]
                index = relocation["r_info_sym"]
                if address in patched:
                    raise ValueError("duplicate relocation destination")
                patched.add(address)
                if address % 4 or not any(seg["p_vaddr"] <= address and
                        address + 4 <= seg["p_vaddr"] + seg["p_memsz"] for seg in writable):
                    raise ValueError("relocation outside aligned writable module storage")
                if is_arm:
                    if kind == 23 and index == 0:  # R_ARM_RELATIVE
                        off = address - rw_vaddr
                        if off < 0 or off + 4 > len(rw_data):
                            raise ValueError("in-place addend outside initialized RW storage")
                        value = struct.unpack_from("<I", rw_data, off)[0]
                        if address == descriptor_pointer:
                            segment_at(value, size, True)
                            found_descriptor = True
                        else:
                            segment_at(value, 1)
                        continue
                    if kind not in (2, 21, 22) or not index:  # R_ARM_ABS32, GLOB_DAT, JUMP_SLOT
                        raise ValueError(f"unsupported ARM relocation {kind}")
                    name = dyn.get_symbol(index).name
                    if name not in imports or (kind == 22 and exports[name] != "function"):
                        raise ValueError(f"incompatible relocation for {name}")
                else:
                    if kind == 3 and index == 0:  # R_RISCV_RELATIVE
                        value = relocation["r_addend"]
                        if address == descriptor_pointer:
                            segment_at(value, size, True)
                            found_descriptor = True
                        else:
                            segment_at(value, 1)
                        continue
                    if kind not in (1, 5) or not index:  # R_RISCV_32, R_RISCV_JUMP_SLOT
                        raise ValueError(f"unsupported RISC-V relocation {kind}")
                    name = dyn.get_symbol(index).name
                    if name not in imports or (kind == 5 and exports[name] != "function"):
                        raise ValueError(f"incompatible relocation for {name}")
        if not found_descriptor:
            raise ValueError("module export lacks its local descriptor relocation")
        return len(imports)


def check_base_identity(sdk, path):
    """Read the fingerprint from the production ELF's resident export table."""
    from elftools.elf.elffile import ELFFile

    with path.open("rb") as stream:
        base = ELFFile(stream)
        table = base.get_section_by_name(".symtab")
        symbols = table.get_symbol_by_name("tiku_surface_app_exports") if table else None
        if not symbols or len(symbols) != 1:
            raise ValueError("base firmware lacks the app export table")
        symbol = symbols[0]
        section = base.get_section(symbol["st_shndx"])
        offset = symbol["st_value"] - section["sh_addr"]
        resident = {P4X: (".surface_assets",), S31: (".flash.rodata", ".flash.text"),
                    RA8P1: (".surface_image", ".rodata", ".text")}[board_target(sdk)]
        if section.name not in resident or offset < 0 or offset+40 > section["sh_size"]:
            raise ValueError("base export table is outside the desktop payload")
        expected = bytes.fromhex((sdk/"identity.sha256").read_text())
        if section.data()[offset:offset+32] != expected:
            raise ValueError("base firmware SDK fingerprint mismatch")


def build(sdk, prefix, sources, includes, defines, output):
    if fingerprint(sdk, prefix) != (sdk/"identity.sha256").read_text().strip():
        raise ValueError("installed SDK declarations or compiler differ from the export contract")
    if any(not re.fullmatch(r"[A-Za-z_]\w*(?:=\d+)?", flag) for flag in defines):
        raise ValueError("expected a source feature name or NAME=integer")
    extra = ["-D"+flag for flag in defines]
    if extra:
        command = [prefix+"gcc", *compiler_flags(sdk), "-I", sdk/"include", "-E", "-P", "-x", "c"]
        if subprocess.check_output([*command, *extra, sdk/"contract.h"]) != subprocess.check_output(
                [*command, sdk/"contract.h"]):
            raise ValueError("source features change public SDK declarations")
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent) as tmp:
        work = Path(tmp)
        digest = bytes.fromhex((sdk/"identity.sha256").read_text())
        tag = work/"identity.c"
        tag.write_text('__attribute__((section(".tiku.abi"), visibility("hidden"))) '
                       'const unsigned char tiku_surface_module_abi[32] = {' +
                       ','.join(map(str, digest)) + '};\n')
        objects = []
        for index, source in enumerate([*sources, tag]):
            obj = work/f"{index}.o"
            subprocess.run([prefix+"gcc", *compiler_flags(sdk), *extra, "-I", sdk/"include", "-include", sdk/"contract.h",
                            *["-iquote"+str(path) for path in includes], "-c", source, "-o", obj], check=True)
            objects.append(obj)
        version = work/"exports.ld"
        version.write_text("{ global: tiku_app_v1; local: *; };\n")
        candidate = work/"module.so"
        if board_target(sdk) == RA8P1:
            link_cmd = [prefix+"gcc", *RA8P1_ARCH, "-shared", "-nostdlib",
                        "-Wl,--gc-sections,--build-id=none,--hash-style=sysv,-z,max-page-size=4096,"
                        "-u,tiku_app_v1,-u,tiku_surface_module_abi",
                        "-Wl,--version-script="+str(version), *objects, "-o", candidate]
        else:
            link_cmd = [prefix+"gcc", *ARCH, "-shared", "-nostdlib",
                        "-Wl,--gc-sections,--no-relax,--build-id=none,-u,tiku_app_v1,-u,tiku_surface_module_abi",
                        "-Wl,--version-script="+str(version), *objects, "-o", candidate]
        subprocess.run(link_cmd, check=True)
        count = inspect(sdk, candidate)
        candidate.replace(output)
        return count


def package(sdk, module, manifest, resources, output):
    """Write the manifest, checked ELF and named resources as one atomic install unit."""
    inspect(sdk, module)
    metadata = manifest.read_bytes()
    if not 0 < len(metadata) <= 4096 or b"\0" in metadata:
        raise ValueError("invalid manifest size or embedded NUL")
    fields = {}
    for line in metadata.decode("utf-8").splitlines():
        if not line or line.startswith("#"):
            continue
        key, sep, value = line.partition("=")
        if not sep or key in fields:
            raise ValueError("invalid or repeated manifest field")
        fields[key] = value
    if fields.get("module") != module.name or fields.get("version") != "1":
        raise ValueError("manifest must name the supplied module and version 1")
    if not re.fullmatch(r"[A-Za-z0-9_-][A-Za-z0-9._-]{0,62}", fields.get("id", "")):
        raise ValueError("invalid package ID")
    if "heap_bytes" in fields:
        value = fields["heap_bytes"]
        if not re.fullmatch(r"[0-9]+", value) or not 4096 <= int(value) <= 0xffffffff:
            raise ValueError("heap_bytes must be a decimal byte count from 4096 to 4294967295")
    inputs = [manifest, module, *resources]
    if any(path.resolve() == output.resolve() for path in inputs):
        raise ValueError("output overlaps a package input")
    elf = module.read_bytes()
    payload = bytearray(struct.pack("<8sII", b"TSAPP001", len(metadata), len(elf)))
    payload.extend(metadata)
    payload.extend(elf)
    last = ""
    for item in sorted(resources, key=lambda p: p.name):
        if not re.fullmatch(r"[A-Za-z0-9_-][A-Za-z0-9._-]{0,62}", item.name) or item.name == last:
            raise ValueError("invalid or duplicate resource name")
        last = item.name
        data = item.read_bytes()
        payload.extend(struct.pack("<BI", len(item.name), len(data)))
        payload.extend(item.name.encode("ascii") + b"\0")
        payload.extend(data)
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent) as tmp:
        candidate = Path(tmp)/"package"
        candidate.write_bytes(payload)
        candidate.replace(output)
    return fields["id"]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    check = commands.add_parser("check")
    check.add_argument("module", type=Path)
    check.add_argument("--firmware", type=Path, help="target firmware ELF with its symbol table")
    compile_app = commands.add_parser("build")
    compile_app.add_argument("--cross", default="riscv32-esp-elf-")
    compile_app.add_argument("-D", dest="defines", action="append", default=[])
    compile_app.add_argument("-I", dest="includes", type=Path, action="append", default=[])
    compile_app.add_argument("-o", dest="output", type=Path, required=True)
    compile_app.add_argument("sources", type=Path, nargs="+")
    pack = commands.add_parser("package")
    pack.add_argument("module", type=Path)
    pack.add_argument("manifest", type=Path)
    pack.add_argument("--resource", type=Path, action="append", default=[])
    pack.add_argument("-o", dest="output", type=Path, required=True)
    args = parser.parse_args()
    sdk = Path(__file__).resolve().parent
    if args.command == "package":
        print("Packaged", package(sdk, args.module, args.manifest, args.resource, args.output))
        return
    if args.command == "check":
        if args.firmware:
            check_base_identity(sdk, args.firmware)
        count = inspect(sdk, args.module)
    else:
        count = build(sdk, args.cross, args.sources, args.includes, args.defines, args.output)
    print(f"{board_target(sdk)} application accepted, {count} declared imports")


if __name__ == "__main__":
    from elftools.common.exceptions import ELFError
    try:
        main()
    except (ValueError, OSError, ELFError, subprocess.CalledProcessError) as error:
        raise SystemExit(str(error))
