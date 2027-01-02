#!/usr/bin/env python3
#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# build_app_sdk.py - Board SDK generation
#
# Publishes the headers and tools for native applications and can compile the
# firmware export table.
#
# SPDX-License-Identifier: Apache-2.0

"""Publish the board app SDK and optionally compile the base's export table."""
import argparse
import json
import struct
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]
SPEC = ROOT/"product/sdk"
sys.path.insert(0, str(SPEC))
from app_sdk import P4X, RA8P1, S31, compiler_flags, fingerprint, load_exports


def generate(work, desktop, foundation, prefix, table, packages=False, target_name=P4X, editor_kit=False, terminal=False):
    include = work/"include"
    include.mkdir()
    if target_name != P4X:
        (work/"target.txt").write_text(target_name+"\n")
    roots = {"surface": ROOT, "desktop": desktop}
    for path in (SPEC/"p4x-headers.txt").read_text().splitlines():
        key, rest = path.split("/", 1)
        header = (foundation/rest.removeprefix("foundation/") if key == "surface" and
                  rest.startswith("foundation/") else roots[key]/rest)
        target = include/header.name
        if target.exists():
            raise ValueError(f"SDK header collision: {target.name}")
        shutil.copyfile(header, target)
    # The fingerprint covers this header. The Stomme revision is left out of it,
    # so that packages stay valid while the interface is the same.
    (include/"tiku_sdk_identity.h").write_text('#define TIKU_SDK_IDENTITY "tikusurface-desktop"\n'
            '#define TIKU_SDK_HOST "tikuos"\n')
    shutil.copyfile(SPEC/"app_sdk.py", work/"app_sdk.py")
    imports_spec = {P4X: "p4x-imports.txt", S31: "s31-imports.txt", RA8P1: "ra8p1-imports.txt"}[target_name]
    shutil.copyfile(SPEC/imports_spec, work/"imports.txt")
    imports = (work/"imports.txt").read_text().splitlines()
    if editor_kit:
        imports.extend((SPEC/"s31-editor-kit-imports.txt").read_text().splitlines())
    if packages:
        shutil.copyfile(ROOT/"product/include/tiku_app_asset.h", include/"tiku_app_asset.h")
        imports.append("function tiku_app_asset_read")
    if terminal:
        for name in ("kits/application/tiku_remote.h", "packages/apps/apps/terminal/tiku_term_stream.h"):
            header = foundation/name
            shutil.copyfile(header, include/header.name)
        terminal_functions = (
            "tiku_caret_blink_reset", "tiku_caret_blink_tick", "tiku_surface_resize",
            "tiku_term_stream_close", "tiku_term_stream_open",
            "tiku_term_stream_read", "tiku_term_stream_write",
        )
        for name in terminal_functions:
            declaration = "function "+name
            if declaration not in imports:
                imports.append(declaration)
    if target_name == RA8P1:
        shutil.copyfile(ROOT/"desktop/compat/arm/dirent.h", include/"dirent.h")
        shutil.copyfile(ROOT/"product/include/tiku_app_screen.h", include/"tiku_app_screen.h")
        shutil.copyfile(ROOT/"product/include/tiku_app_vfs.h", include/"tiku_app_vfs.h")
    (work/"imports.txt").write_text("\n".join(sorted(imports, key=lambda line: line.split()[1]))+"\n")
    system = ["ctype.h", "errno.h", "fcntl.h", "math.h", "reent.h", "stdio.h", "stdlib.h",
              "string.h", "strings.h", "sys/stat.h", "time.h", "unistd.h"]
    if target_name != RA8P1:
        system.insert(1, "dirent.h")
    headers = sorted(p.name for p in include.glob("*.h"))
    (work/"contract.h").write_text("".join(f"#include <{h}>\n" for h in system+headers))
    layout_names = ["abi", "descriptor", "services", "export", "basic"]
    layout_source = work/"layout.c"
    layout_source.write_text('#include "contract.h"\n'
            '__attribute__((section(".app_layout"))) const uint32_t sizes[] = {'
            'TIKU_APP_ABI, sizeof(tiku_app_descriptor_t), sizeof(tiku_app_services_t),'
            'sizeof(tiku_app_export_t), sizeof(tiku_app_basic_service_t)};\n')
    subprocess.run([prefix+"gcc", *compiler_flags(work), "-I", include, "-c", layout_source, "-o",
                    work/"layout.o"], check=True)
    subprocess.run([prefix+"objcopy", "-O", "binary", "-j", ".app_layout",
                    work/"layout.o", work/"layout.bin"], check=True)
    sizes = struct.unpack("<5I", (work/"layout.bin").read_bytes())
    (work/"layout.json").write_text(json.dumps(dict(zip(layout_names, sizes)), sort_keys=True)+"\n")
    identity = fingerprint(work, prefix)
    (work/"identity.sha256").write_text(identity+"\n")
    exports = load_exports(work)
    # Each reference below must be declared by the target's public headers.
    entries = "".join(f'    {{"{name}", (uintptr_t)&{name}, {int(kind == "function")}}},\n'
                      for name, kind in exports.items())
    code = ('#include "contract.h"\n#include "app_exports.h"\n'
            'static const surface_app_symbol_t entries[] = {\n'+entries+'};\n'
            'const surface_app_exports_t tiku_surface_app_exports = {\n'
            '    {'+','.join(map(str, bytes.fromhex(identity)))+'},\n'
            '    sizeof entries / sizeof entries[0], entries\n};\n')
    source = work/"exports.c"
    source.write_text(code)
    subprocess.run([prefix+"gcc", *compiler_flags(work), "-fno-pic", "-I", include, "-I", SPEC,
                    "-c", source, "-o", work/"exports.o"], check=True)
    if table:
        with tempfile.NamedTemporaryFile(dir=table.parent, delete=False) as tmp:
            tmp.write((work/"exports.o").read_bytes())
        Path(tmp.name).replace(table)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--target", choices=(P4X, S31, RA8P1), default=P4X)
    p.add_argument("--desktop", required=True, type=Path)
    p.add_argument("--foundation", type=Path, default=ROOT/"foundation")
    p.add_argument("--cross", default="riscv32-esp-elf-")
    p.add_argument("--archive", type=Path, required=True)
    p.add_argument("--table", type=Path)
    p.add_argument("--packages", action="store_true", help="export the installed package asset service")
    p.add_argument("--editor-kit", action="store_true", help="export the resident Editor kit and BASIC service on ESP32-S31")
    p.add_argument("--terminal", action="store_true", help="export the board Terminal shell stream and window functions")
    args = p.parse_args()
    if args.editor_kit and args.target != S31:
        p.error("--editor-kit selects the ESP32-S31 resident library profile")
    args.archive.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=args.archive.parent) as tmp:
        work = Path(tmp)
        generate(work, args.desktop, args.foundation, args.cross, args.table, args.packages, args.target, args.editor_kit, args.terminal)
        archive = work/"sdk.zip"
        with zipfile.ZipFile(archive, "w") as out:
            members = [work/n for n in ("app_sdk.py", "contract.h", "imports.txt",
                                            "layout.json", "identity.sha256")]
            if args.target != P4X:
                members.append(work/"target.txt")
            if args.packages:
                installer = work/"surface_packages.py"
                shutil.copyfile(ROOT/"tools/surface_packages.py", installer)
                example = ROOT/"packages/apps/swatches"
                if not (example/"app.manifest").is_file():
                    p.error("initialize packages/apps with git submodule update --init packages/apps")
                shutil.copytree(example, work/"examples/swatches")
                members.append(installer)
                members.extend(p for p in (work/"examples").rglob("*") if p.is_file())
            for path in sorted([*members, *(work/"include").glob("*.h")]):
                info = zipfile.ZipInfo(path.relative_to(work).as_posix())
                out.writestr(info, path.read_bytes(), compress_type=zipfile.ZIP_DEFLATED)
        archive.replace(args.archive)


if __name__ == "__main__":
    main()
