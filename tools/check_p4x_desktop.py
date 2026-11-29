#!/usr/bin/env python3
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
# SPDX-License-Identifier: Apache-2.0
"""Check the P4X flash image's kernel entry, desktop and application links."""
import subprocess
import sys


def main(nm, image):
    rows = subprocess.check_output([nm, "--defined-only", image], text=True)
    names = {row.split()[-1] for row in rows.splitlines() if row.split()}
    required = {"main", "tiku_p4x_psram_boot", "tiku_sched_loop",
                "tiku_process_register", "tiku_process_psram_reserved",
                "tiku_proc_vfs_get", "tiku_application_start",
                "tiku_trk_builtins", "surface_terminal_start"}
    forbidden = {"tiku_esp32p4_diagnostic", "p4x_check_recordings"}
    hooks = {name for name in names if name.startswith("__wrap_") and
             name.removeprefix("__wrap_") in {"tiku_p4x_panel_pattern",
                                              "tiku_trk_deskbar_draw",
                                              "surface_desktop_main", "tiku_p4x_boot_read"}}
    missing, fixtures = required - names, (forbidden & names) | hooks
    if missing or fixtures:
        raise SystemExit(f"Missing production symbols {sorted(missing)}. "
                         f"Linked qualification symbols {sorted(fixtures)}.")


if __name__ == "__main__":
    main(*sys.argv[1:])
