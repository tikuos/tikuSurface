#!/usr/bin/env python3
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
# SPDX-License-Identifier: Apache-2.0
"""Package Stomme Terminal for a TikuSurface SDK with the shell stream service."""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "product/sdk"))
from app_sdk import P4X, RA8P1, S31, board_target


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sdk", type=Path, required=True)
    parser.add_argument("--desktop", type=Path, required=True)
    parser.add_argument("--foundation", type=Path, default=ROOT / "foundation")
    parser.add_argument("--cross", default="riscv32-esp-elf-")
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as temp:
        work = Path(temp)
        sdk = work / "sdk"
        with ZipFile(args.sdk) as archive:
            archive.extractall(sdk)
        target = board_target(sdk)
        width, height, heap = {P4X: (1024, 600, 3276800), RA8P1: (1024, 600, 3276800),
                               S31: (800, 480, 1773568)}[target]
        flags = ["TIKU_TERM_EXTERNAL_STREAM=1", "TIKU_APP_EMBED=1", "TIKU_TERM_ROWS=20",
                 f"TIKU_TERM_PANEL_WIDTH={width}", f"TIKU_TERM_PANEL_HEIGHT={height}"]
        if target == S31:
            flags.append("TIKU_TERM_FIXED_GRID=1")
        manifest = (args.desktop / "apps/terminal/terminal.app").read_text().splitlines()
        if manifest.count("id=terminal") != 1:
            raise ValueError("expected the TikuDesktop Terminal manifest")
        manifest[manifest.index("id=terminal")] = "id=org.tikuos.terminal"
        manifest.append(f"heap_bytes={heap}")
        app = work / "terminal.app"
        app.write_text("\n".join(manifest) + "\n")
        cli = [sys.executable, sdk / "app_sdk.py"]
        module = work / "terminal.so"
        source = args.foundation / "packages/apps/apps/terminal/tiku_term.c"
        defines = [arg for flag in flags for arg in ("-D", flag)]
        subprocess.run([*cli, "build", "--cross", args.cross, *defines, "-I", ROOT / "desktop",
                        "-o", module, source], check=True)
        subprocess.run([*cli, "package", module, app, "-o", args.output.resolve()], check=True)


if __name__ == "__main__":
    main()
