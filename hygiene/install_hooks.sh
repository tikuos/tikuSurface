#!/bin/sh
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
# SPDX-License-Identifier: Apache-2.0
# Install this checkout's dependency and commit-message checks.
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
