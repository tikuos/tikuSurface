#!/usr/bin/env python3
#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# promote_screens.py - Accept proposed screen references
#
# Copies the references a tikusurface-screens attempt proposed into
# bench/references once each picture hashes as its record says.
#
# SPDX-License-Identifier: Apache-2.0

"""Make the references a tikusurface-screens attempt proposed the committed ones.

usage: promote_screens.py <attempt directory> <board> [state ...]

The attempt directory is the one a failed state names, under TikuBench's
results/screens.  With no state named, every proposal there is copied to
bench/references/<board>.
"""
import importlib
from pathlib import Path
import sys
import types

ROOT = Path(__file__).resolve().parents[1]
REFERENCES = ROOT / 'bench/references'


def main(arguments, references=REFERENCES):
    if len(arguments) < 2:
        print(__doc__.strip(), file=sys.stderr)
        return 2
    package = types.ModuleType('surface_bench_promote')
    package.__path__ = [str(ROOT / 'bench')]
    sys.modules[package.__name__] = package
    states = importlib.import_module(package.__name__ + '.states')
    source, board = Path(arguments[0]), arguments[1]
    if board not in states.LAYOUTS:
        print(f'no states are laid out for board {board}', file=sys.stderr)
        return 2
    try:
        copied = states.promote(source, Path(references) / board, arguments[2:])
    except (OSError, ValueError) as e:
        print(e, file=sys.stderr)
        return 1
    print(f'{Path(references) / board}: ' + ', '.join(copied))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
