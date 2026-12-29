#!/usr/bin/env python3
#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# build_identity.py - Build label, build record and candidate manifest
#
# Writes the label a desktop shows; the record /surface/build prints, made
# before linking from a canonical manifest of the build's inputs; and the
# manifest of a candidate, made after linking.
#
# SPDX-License-Identifier: Apache-2.0

"""Write a build's label, the record of its inputs, or its candidate manifest."""
import argparse
import glob
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import zipfile

ROOT = Path(__file__).resolve().parents[1]
# The schema of /surface/build, of the input manifest and of candidate.json.
SCHEMA = 1
# A board, a profile or a repository name: one word of the record.
NAME = re.compile(r'[A-Za-z0-9_.-]+')
_GIT_ENV = None


def git(root, *args):
    """Run Git in root without inherited Git worktree overrides; return its output bytes."""
    global _GIT_ENV
    if _GIT_ENV is None:
        _GIT_ENV = dict(os.environ)
        for key in subprocess.check_output(['git', 'rev-parse', '--local-env-vars'], text=True).splitlines():
            _GIT_ENV.pop(key, None)
    return subprocess.check_output(['git', '-C', str(root), *args], env=_GIT_ENV, stderr=subprocess.DEVNULL)


def revision(root):
    """Return root's HEAD as 12 digits, with -modified when its checkout differs from it."""
    sha = git(root, 'rev-parse', '--short=12', 'HEAD').decode().strip()
    changes = git(root, 'status', '--porcelain', '--untracked-files=normal')
    return sha + ('-modified' if changes else '')


def write_text(path, text):
    """Write text to path unless it already holds it, so that make sees no change."""
    path = Path(path)
    if path.exists() and path.read_text() == text:
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    partial = path.with_name(path.name + '.new')
    partial.write_text(text)
    os.replace(partial, path)


def add_entry(sha, name, data):
    """Add a name and its bytes to sha, each preceded by its length."""
    sha.update(struct.pack('<Q', len(name)) + name + struct.pack('<Q', len(data)) + data)


def file_bytes(path):
    """Return a link's target or a file's bytes."""
    return os.fsencode(os.readlink(path)) if path.is_symlink() else path.read_bytes()


def tree_state(root):
    """Return the state of the source tree at root, or None when root is absent.

    A Git checkout whose top level is root gives its HEAD as ``revision`` and,
    as ``changes``, the SHA-256 of its binary diff from HEAD followed by each
    untracked file that is not ignored, or None when there are neither.  Work
    inside a submodule counts toward that submodule's own state; a submodule
    moved to another commit counts here.  A checkout below root that Git
    lists as one untracked name counts by that name; its files are not read,
    and count when it is named as a tree of its own.  Any other directory, a
    copy of a checkout included, gives no revision and the SHA-256 of each
    file below it: its path and its bytes, or a link's target.
    """
    root = Path(root)
    if not root.is_dir():
        return None
    try:
        top = Path(git(root, 'rev-parse', '--show-toplevel').decode().strip())
    except subprocess.CalledProcessError:
        top = None
    sha = hashlib.sha256()
    if top is not None and top.resolve() == root.resolve():
        diff = git(root, 'diff', 'HEAD', '--binary', '--no-ext-diff', '--no-textconv',
                   '--ignore-submodules=dirty')
        add_entry(sha, b'diff', diff)
        names = sorted(n for n in git(root, 'ls-files', '--others', '--exclude-standard',
                                      '-z').split(b'\0') if n)
        for name in names:
            path = root / os.fsdecode(name)
            nested = path.is_dir() and not path.is_symlink()
            add_entry(sha, name, b'' if nested else file_bytes(path))
        return {'revision': git(root, 'rev-parse', 'HEAD').decode().strip(),
                'changes': sha.hexdigest() if diff or names else None}
    for directory, dirs, files in os.walk(root):
        here = Path(directory)
        dirs.sort()
        for name in sorted(files + [d for d in dirs if (here / d).is_symlink()]):
            path = here / name
            add_entry(sha, os.fsencode(path.relative_to(root)), file_bytes(path))
    return {'revision': None, 'changes': sha.hexdigest()}


def sdk_identity(archive):
    """Return the SDK fingerprint an SDK archive records, as 64 hex digits."""
    with zipfile.ZipFile(archive) as sdk:
        identity = sdk.read('identity.sha256').decode().strip()
    if not re.fullmatch(r'[0-9a-f]{64}', identity):
        raise ValueError(f'{archive}: identity.sha256 holds no SHA-256')
    return identity


def label(args):
    """Write the label header the desktop shows."""
    text = 'Surface ' + revision(args.product)
    text += ' / TikuOS ' + revision(args.firmware) if args.firmware else ' / host'
    write_text(args.output, '#define SURFACE_BUILD_ID ' + json.dumps(text) + '\n')


def record(args):
    """Write the input manifest and the header that starts /surface/build.

    ``input_id`` is the first 16 hex digits of the SHA-256 of the manifest in
    canonical JSON: sorted keys and no spaces.
    """
    for value in (args.board, args.profile):
        if not NAME.fullmatch(value):
            raise SystemExit(f'build_identity: {value!r} is not one word of letters, digits, ".", "_" or "-"')
    repositories = {}
    for entry in args.repository:
        name, sep, path = entry.partition('=')
        if not sep or not NAME.fullmatch(name) or name in repositories:
            raise SystemExit(f'build_identity: --repository {entry!r} needs a new NAME=PATH')
        repositories[name] = tree_state(path)
    manifest = {
        'schema': SCHEMA,
        'board': args.board,
        'profile': args.profile,
        'repositories': repositories,
        'compiler': subprocess.check_output([*args.compiler.split(), '--version'],
                                            text=True).splitlines()[0],
        'flags': [Path(path).read_text() for path in args.flags],
        'named': [sorted(Path(path).name for path in glob.glob(pattern)) for pattern in args.named],
        'features': args.feature,
        'sdk': sdk_identity(args.sdk) if args.sdk else None,
    }
    canonical = json.dumps(manifest, sort_keys=True, separators=(',', ':')).encode()
    input_id = hashlib.sha256(canonical).hexdigest()[:16]
    foundation = repositories.get('foundation')
    pinned = 'none'
    if foundation and foundation['revision']:
        pinned = foundation['revision'][:12] + ('-modified' if foundation['changes'] else '')
    line = (f'schema={SCHEMA} board={args.board} profile={args.profile} '
            f'input_id={input_id} foundation={pinned}')
    write_text(args.inputs, json.dumps(dict(manifest, input_id=input_id), indent=1, sort_keys=True) + '\n')
    write_text(args.output, '/* Written by tools/build_identity.py: the start of the /surface/build record. */\n'
               f'#define SURFACE_BUILD_RECORD "{line}"\n')


def elf_section(elf, wanted):
    """Return the file data of the allocated section named wanted in a
    little-endian ELF32 image: the section the module loader takes by name.

    A section of that name outside the image does not count.  No allocated
    section of the name, a second one, and one without file data are errors,
    as they are to the loader.
    """
    if len(elf) < 52 or elf[:6] != b'\x7fELF\x01\x01':
        raise ValueError('not a little-endian ELF32 module')
    shoff, = struct.unpack_from('<I', elf, 32)
    shentsize, shnum, shstrndx = struct.unpack_from('<HHH', elf, 46)
    if shentsize != 40 or shstrndx >= shnum or shoff + 40 * shnum > len(elf):
        raise ValueError('section headers outside the module')
    headers = [struct.unpack_from('<10I', elf, shoff + 40 * i) for i in range(shnum)]
    names = headers[shstrndx]
    if names[4] + names[5] > len(elf):
        raise ValueError('section names outside the module')
    found = None
    for header in headers:
        start = names[4] + header[0]
        end = elf.find(b'\0', start, names[4] + names[5])
        # SHF_ALLOC: the section is part of the loaded image.
        if end < 0 or elf[start:end] != wanted.encode() or not header[2] & 2:
            continue
        if found:
            raise ValueError(f'more than one allocated {wanted} section')
        found = header
    if not found:
        raise ValueError(f'no allocated {wanted} section')
    # SHT_PROGBITS: the section's bytes are in the file.
    if found[1] != 1 or found[4] + found[5] > len(elf):
        raise ValueError(f'{wanted} has no file data inside the module')
    return elf[found[4]:found[4] + found[5]]


def package_identity(path):
    """Return a package's manifest ID, its module's .tiku.abi fingerprint in hex
    and the SHA-256 of the package, as the package store hashes it."""
    data = Path(path).read_bytes()
    if len(data) < 16:
        raise ValueError(f'{path}: not a package')
    magic, length, elf_length = struct.unpack_from('<8sII', data)
    if magic != b'TSAPP001' or not 0 < length <= 4096 or len(data) < 16 + length + elf_length:
        raise ValueError(f'{path}: invalid package envelope')
    ids = [line[3:] for line in data[16:16 + length].decode().splitlines() if line.startswith('id=')]
    if len(ids) != 1:
        raise ValueError(f'{path}: expected one manifest ID')
    try:
        abi = elf_section(data[16 + length:16 + length + elf_length], '.tiku.abi')
        if len(abi) != 32:
            raise ValueError('.tiku.abi is not 32 bytes')
    except ValueError as e:
        raise ValueError(f'{path}: {e}') from e
    return ids[0], abi.hex(), hashlib.sha256(data).hexdigest()


def load_size():
    """Load the tikusurface-size measurement module from bench/size.py."""
    spec = importlib.util.spec_from_file_location('surface_bench_size', ROOT / 'bench/size.py')
    size = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(size)
    return size


def regions(size, board, directory, layout):
    """Return each region's used and remaining bytes in the candidate for
    board at directory."""
    return {row['name']: {'used': row['used'], 'remaining': row['remaining']}
            for row in size.measure(board, str(directory), str(layout))}


def candidate(args):
    """Write candidate.json for the linked image in args.build, of the board
    its input manifest names.

    The packages are the .tsp files in the build's packages directory; each
    must carry the image's SDK fingerprint.  With a parent manifest, the
    parent's files beside it are measured for ``parent_regions``.
    """
    size = load_size()
    inputs = json.loads(Path(args.inputs).read_text())
    sdk = inputs['sdk']
    packages = {}
    for path in sorted((Path(args.build) / 'packages').glob('*.tsp')):
        ident, abi, digest = package_identity(path)
        if abi != sdk:
            raise SystemExit(f'build_identity: {path} was built for SDK {abi[:16]}, '
                             f'not this image\'s {sdk[:16] if sdk else "none"}')
        if ident in packages:
            raise SystemExit(f'build_identity: {path} repeats package {ident} '
                             f'of {packages[ident]["file"]}')
        packages[ident] = {'file': path.name, 'sha256': digest}
    manifest = {
        'schema': SCHEMA,
        'board': inputs['board'],
        'profile': inputs['profile'],
        'input_id': inputs['input_id'],
        'sdk_abi': sdk,
        'files': size.file_digests(str(args.build), size.files(inputs['board'])),
        'regions': regions(size, inputs['board'], args.build, args.flash_layout),
        'repositories': {name: state and {'revision': state['revision'],
                                          'modified': state['changes'] is not None}
                         for name, state in inputs['repositories'].items()},
        'packages': packages,
    }
    if args.parent:
        parent = size.read_candidate(str(args.parent))
        if parent['board'] != manifest['board']:
            raise SystemExit(f'build_identity: the parent is for board {parent["board"]}')
        manifest['parent'] = hashlib.sha256(Path(args.parent).read_bytes()).hexdigest()
        manifest['parent_regions'] = {name: {'remaining': row['remaining']} for name, row in
                                      regions(size, parent['board'], parent['directory'],
                                              args.flash_layout).items()}
    text = json.dumps(manifest, indent=1, sort_keys=True) + '\n'
    write_text(args.output, text)
    print(f'{args.output}: candidate_id {hashlib.sha256(text.encode()).hexdigest()} '
          f'input_id {manifest["input_id"]}, {len(packages)} packages')


def main():
    """Parse the command line and run the selected command."""
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest='command', required=True)
    p = commands.add_parser('label', help='write the label header the desktop shows')
    p.add_argument('--product', type=Path, required=True)
    p.add_argument('--firmware', type=Path)
    p.add_argument('--output', type=Path, required=True)
    p.set_defaults(run=label)
    p = commands.add_parser('record', help='write the /surface/build header and the input manifest')
    p.add_argument('--board', required=True, help='the board key, as TikuBench names it')
    p.add_argument('--profile', required=True, help='the image profile')
    p.add_argument('--repository', action='append', default=[], metavar='NAME=PATH',
                   help='a source tree the build reads')
    p.add_argument('--compiler', required=True, help='the compiler command')
    p.add_argument('--flags', action='append', default=[], metavar='FILE',
                   help='a file that holds effective flags')
    p.add_argument('--named', action='append', default=[], metavar='PATTERN',
                   help='files whose names record inputs, matched when the command runs')
    p.add_argument('--feature', action='append', default=[], help='a feature switch setting')
    p.add_argument('--sdk', type=Path, help='the SDK archive the image exports')
    p.add_argument('--output', type=Path, required=True, help='the header to write')
    p.add_argument('--inputs', type=Path, required=True, help='the input manifest to write')
    p.set_defaults(run=record)
    p = commands.add_parser('candidate', help='write candidate.json for a linked image')
    p.add_argument('--build', type=Path, required=True, help='the build directory')
    p.add_argument('--inputs', type=Path, required=True, help='the input manifest the record wrote')
    p.add_argument('--parent', type=Path, help="the parent candidate's manifest")
    p.add_argument('--flash-layout', type=Path,
                   help="TikuOS's flash_layout_p4x.def; needed for the P4X")
    p.add_argument('--output', type=Path, required=True)
    p.set_defaults(run=candidate)
    args = parser.parse_args()
    args.run(args)


if __name__ == '__main__':
    main()
