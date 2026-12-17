#!/usr/bin/env python3
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
# SPDX-License-Identifier: Apache-2.0
"""Build standalone loadable desktop widget (.tsp) packages against a board SDK."""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parents[1]
WIDGETS_ROOT = ROOT / "packages" / "widgets"

# Extra source files and include directories required by specific widgets.
EXTRA_SOURCES = {
    "dengue": [ROOT / "desktop" / "dengue_sg.c"],
}
EXTRA_INCLUDES = {
    "dengue": [ROOT / "desktop"],
}


def discover_widgets(selected):
    available = sorted(
        d.name for d in WIDGETS_ROOT.iterdir()
        if d.is_dir() and (d / f"{d.name}.manifest").is_file()
    )
    if not selected:
        return available
    missing = [name for name in selected if name not in available]
    if missing:
        raise ValueError(f"unknown widget(s): {', '.join(missing)}")
    return selected


def build_widget(cli, work, name, cross, firmware, output_dir):
    src_dir = WIDGETS_ROOT / name
    manifest = src_dir / f"{name}.manifest"
    source = src_dir / f"{name}.c"
    prefs = src_dir / "widget.prefs"
    if not source.is_file():
        raise ValueError(f"missing widget source {source}")

    module = work / f"{name}.so"
    sources = [source, *EXTRA_SOURCES.get(name, [])]
    includes = [WIDGETS_ROOT, src_dir, *EXTRA_INCLUDES.get(name, [])]
    cmd = [*cli, "build", "--cross", cross, "-o", module]
    for inc in includes:
        cmd.extend(["-I", inc])
    cmd.extend(sources)
    subprocess.run(cmd, check=True)

    if firmware is not None:
        subprocess.run([*cli, "check", module, "--firmware", firmware], check=True)

    out_path = (output_dir / f"{name}.tsp").resolve()
    pack_cmd = [*cli, "package", module, manifest, "-o", out_path]
    if prefs.is_file():
        pack_cmd.extend(["--resource", prefs])
    subprocess.run(pack_cmd, check=True)
    return out_path, module.stat().st_size, out_path.stat().st_size


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--sdk", type=Path, required=True)
    p.add_argument("--cross", default="riscv32-esp-elf-")
    p.add_argument("--firmware", type=Path,
                   help="optional firmware ELF verified with app_sdk.py check")
    p.add_argument("--output-dir", type=Path, required=True)
    p.add_argument("--widget", action="append", default=[],
                   help="build only named widget(s); default builds all")
    args = p.parse_args()

    widgets = discover_widgets(args.widget)
    args.output_dir.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        sdk = work / "sdk"
        with ZipFile(args.sdk) as archive:
            archive.extractall(sdk)
        cli = [sys.executable, sdk / "app_sdk.py"]
        total_tsp = 0
        for name in widgets:
            out_path, so_size, tsp_size = build_widget(
                cli, work, name, args.cross, args.firmware, args.output_dir
            )
            total_tsp += tsp_size
            print(f"  {name:<12}  so={so_size:6d} B  tsp={tsp_size:6d} B  -> {out_path.name}")
        print(f"Built {len(widgets)} widget packages ({total_tsp} bytes total)")


if __name__ == "__main__":
    main()
