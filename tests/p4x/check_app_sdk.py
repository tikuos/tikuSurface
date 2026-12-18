#!/usr/bin/env python3
#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# check_app_sdk.py - Board SDK compatibility tests
#
# Cross-compiles C modules with matching and incompatible board SDKs and
# checks the build results.
#
# SPDX-License-Identifier: Apache-2.0

"""Cross-build C modules against compatible and incompatible board SDKs."""
import argparse
import importlib.util
import shutil
from pathlib import Path
import tempfile
from zipfile import ZipFile

from elftools.elf.elffile import ELFFile


def reject(call, message):
    try:
        call()
    except ValueError as exc:
        if message not in str(exc):
            raise
    else:
        raise AssertionError(f"accepted {message}")


def run(archive, cross):
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        old = root/"sdk"
        with ZipFile(archive) as package:
            package.extractall(old)
        spec = importlib.util.spec_from_file_location("app_sdk", old/"app_sdk.py")
        sdk = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(sdk)
        source = root/"app.c"
        target = sdk.board_target(old)
        if target == sdk.P4X:
            src = ('#include "tiku_app.h"\n#include "tiku_app_basic.h"\n'
                   'static int start(void **s, const tiku_app_services_t *v) '
                   '{ return tiku_app_basic_v1() == 0; }\n'
                   'static const tiku_app_descriptor_t app = {.id="check",.start=start};\n'
                   'const tiku_app_export_t tiku_app_v1 = {TIKU_APP_ABI, sizeof app, &app};\n')
            bad_call = "return tiku_app_basic_v1() == 0;"
        else:
            src = ('#include "tiku_app.h"\n#include "tiku_gfx.h"\n'
                   'static int start(void **s, const tiku_app_services_t *v) '
                   '{ tiku_surface_free(0); return 0; }\n'
                   'static const tiku_app_descriptor_t app = {.id="check",.start=start};\n'
                   'const tiku_app_export_t tiku_app_v1 = {TIKU_APP_ABI, sizeof app, &app};\n')
            bad_call = "tiku_surface_free(0); return 0;"
        source.write_text(src)
        real = root/"app.so"
        build = lambda base, out: sdk.build(base, cross, [source], [], [], out)
        assert build(old, real) == 1
        saved = real.read_bytes()
        for change in ("field order", "signature"):
            new = root/change
            shutil.copytree(old, new)
            header = new/"include/tiku_app.h"
            before = header.read_text()
            if change == "field order":
                before_id = "const char *id;"
                before_name = "const char *name;"
                # Swap equal-sized descriptor fields with no sizeof change.
                start = before.index(before_id, before.index("stable machine-readable identity") - 80)
                end = before.index(before_name, start)+len(before_name)
                altered = before[:start]+before[start:end].replace(before_id,"@ID@").replace(
                    before_name,before_id).replace("@ID@",before_name)+before[end:]
            else:
                altered = before.replace("void (*stop)(void *state)", "int (*stop)(void *state)")
            assert before != altered
            header.write_text(altered)
            new_module = root/(change+".so")
            reject(lambda: build(new, new_module), "installed SDK declarations")
            (new/"identity.sha256").write_text(sdk.fingerprint(new, cross)+"\n")
            assert build(new, new_module) == 1
            reject(lambda: sdk.inspect(new, real), "fingerprint mismatch")
            reject(lambda: sdk.inspect(old, new_module), "fingerprint mismatch")
            print(change + " changed the fingerprint and both stale modules were refused")
        source.write_text(src.replace(bad_call,
                                      "extern int private_job(void); return private_job();"))
        reject(lambda: build(old, real), "undeclared import private_job")
        source.write_text(src.replace("sizeof app, &app", "sizeof app - 4, &app"))
        reject(lambda: build(old, real), "descriptor layout mismatch")
        assert real.read_bytes() == saved
        with real.open("rb") as stream:
            elf = ELFFile(stream)
            dynamic_offset = elf.get_section_by_name(".dynamic")["sh_offset"]
        unsupported = bytearray(saved)
        bad_tag = 1 if target == sdk.RA8P1 else 24  # DT_NEEDED on ARM, DT_BIND_NOW on RV32
        unsupported[dynamic_offset:dynamic_offset+4] = bad_tag.to_bytes(4, "little")
        altered = root/"unhandled-dynamic.so"
        altered.write_bytes(unsupported)
        reject(lambda: sdk.inspect(old, altered), "unsupported dynamic")
        bad = bytearray(saved)
        bad[36:40] = (0).to_bytes(4, "little")
        wrong_target = root/"wrong-float.so"
        wrong_target.write_bytes(bad)
        reject(lambda: sdk.inspect(old, wrong_target), "floating-point ABI")
        print("Rejected private imports, wrong descriptor size and wrong float ABI. Previous output preserved.")


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("archive", type=Path)
    p.add_argument("--cross", required=True)
    args = p.parse_args()
    run(args.archive, args.cross)
