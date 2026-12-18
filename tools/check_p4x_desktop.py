#!/usr/bin/env python3
#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# check_p4x_desktop.py - P4X desktop image checks
#
# Checks the kernel entry point and the placement of the desktop and
# application regions in flash.
#
# SPDX-License-Identifier: Apache-2.0

"""Check the P4X flash image's kernel entry, desktop and application links."""
import argparse
import subprocess


def main(nm, image, app_jobs=False, external_editor=False, external_terminal=False):
    rows = subprocess.check_output([nm, "--defined-only", image], text=True)
    names = {row.split()[-1] for row in rows.splitlines() if row.split()}
    required = {"main", "tiku_p4x_psram_boot", "tiku_sched_loop",
                "tiku_process_register", "tiku_process_psram_reserved",
                "tiku_proc_vfs_get", "tiku_application_start",
                "tiku_trk_builtins", "surface_terminal_start", "tiku_edit_app"}
    if app_jobs:
        required.add("tiku_app_basic_v1")
        addresses = {parts[2]: int(parts[0], 16) for line in rows.splitlines()
                     if len(parts := line.split()) == 3 and
                     parts[2] in {"__tier_sram_start", "__tier_sram_end"}}
        if len(addresses) != 2:
            raise SystemExit("Missing P4X internal SRAM tier bounds")
        span = addresses["__tier_sram_end"] - addresses["__tier_sram_start"]
        if span < 2368:
            raise SystemExit(f"P4X app profile leaves {span} bytes in the internal SRAM tier; requires 2368")
    forbidden = {"tiku_esp32p4_diagnostic", "p4x_check_recordings"}
    if external_editor:
        required.remove("tiku_edit_app")
        required.update({"surface_app_module_load_file", "tiku_surface_app_exports", "tiku_app_basic_v1"})
        forbidden.add("tiku_edit_app")
        forbidden.update(name for name in names if name.startswith("tiku_editor_"))
    if external_terminal:
        required.remove("surface_terminal_start")
        required.update({"tiku_term_stream_open", "tiku_term_stream_read",
                         "tiku_term_stream_write", "tiku_term_stream_close",
                         "surface_app_module_load_file", "tiku_surface_app_exports"})
        forbidden.update({"surface_terminal_start", "tiku_term_app", "tiku_term_frame_band"})
    hooks = {name for name in names if name.startswith("__wrap_") and
             name.removeprefix("__wrap_") in {"tiku_p4x_panel_pattern",
                                              "tiku_trk_deskbar_draw",
                                              "surface_desktop_main", "tiku_p4x_boot_read"}}
    missing, fixtures = required - names, (forbidden & names) | hooks
    if missing or fixtures:
        raise SystemExit(f"Missing production symbols {sorted(missing)}. "
                         f"Linked qualification symbols {sorted(fixtures)}.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("nm")
    parser.add_argument("image")
    parser.add_argument("--app-jobs", action="store_true")
    parser.add_argument("--external-editor", action="store_true")
    parser.add_argument("--external-terminal", action="store_true")
    main(**vars(parser.parse_args()))
