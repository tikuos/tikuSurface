#!/bin/sh
#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# install_hooks.sh - Repository hook installation
#
# Checks the selected foundation and installs the commit and dependency checks
# for the product and its package repositories.
#
# SPDX-License-Identifier: Apache-2.0

set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd -P)
python3 "$root/tools/check_foundation.py"
for repo in "$root/packages/apps" "$root/packages/widgets"; do
    test -e "$repo/.git" || {
        echo "Initialize packages with git submodule update --init --recursive" >&2
        exit 1
    }
    git -C "$repo" config --local core.hooksPath "$root/foundation/hygiene/githooks"
done
git -C "$root" config --local core.hooksPath "$root/hygiene/githooks"
printf 'TikuSurface commit hook: %s\n' "$root/hygiene/githooks"
