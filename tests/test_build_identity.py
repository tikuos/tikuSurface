#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# test_build_identity.py - Build label, record and candidate tests
#
# Checks which repository revisions appear in labels generated for a product
# build, what the /surface/build record and its input manifest hold, and the
# candidate manifest written after a link.
#
# SPDX-License-Identifier: Apache-2.0

"""Build labels, records and candidate manifests identify what a build used."""
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import unittest
import zipfile

ROOT = Path(__file__).resolve().parents[1]
TOOL = ROOT / 'tools/build_identity.py'
spec = importlib.util.spec_from_file_location('surface_size_fixture',
                                              Path(__file__).with_name('test_bench_size.py'))
size_fixture = importlib.util.module_from_spec(spec)
spec.loader.exec_module(size_fixture)
spec = importlib.util.spec_from_file_location('surface_build_identity', TOOL)
tool = importlib.util.module_from_spec(spec)
spec.loader.exec_module(tool)

# Git for the scratch repositories: an identity, and no worktree overrides
# inherited from a hook.
GIT_ENV = dict(os.environ, GIT_AUTHOR_NAME='Test', GIT_AUTHOR_EMAIL='test@example.invalid',
               GIT_COMMITTER_NAME='Test', GIT_COMMITTER_EMAIL='test@example.invalid')
for _key in subprocess.check_output(['git', 'rev-parse', '--local-env-vars'], text=True).splitlines():
    GIT_ENV.pop(_key, None)


def git(root, *args):
    """Run Git in a scratch repository and return its output."""
    return subprocess.run(['git', '-C', str(root), *args], env=GIT_ENV, check=True,
                          capture_output=True, text=True).stdout


def make_repository(path, files):
    """Create a repository at path holding files in one commit."""
    path.mkdir(parents=True)
    git(path, 'init', '-q')
    for name, text in files.items():
        (path / name).write_text(text)
    git(path, 'add', '-A')
    git(path, 'commit', '-q', '-m', 'Start')


# Section flag and types of an ELF32 section header.
SHF_ALLOC, SHT_PROGBITS, SHT_NOBITS = 2, 1, 8


def module(*sections):
    """Return a little-endian ELF32 module with one .tiku.abi section for each
    of sections, in that order: its bytes, or (bytes, flags, type).  Bytes
    alone make an allocated section of file data."""
    names = b'\0.tiku.abi\0.shstrtab\0'
    data, headers = b'', [b'\0' * 40]
    for section in sections:
        held, flags, kind = section if isinstance(section, tuple) else (section, SHF_ALLOC, SHT_PROGBITS)
        headers.append(struct.pack('<10I', 1, kind, flags, 0, 52 + len(data), len(held), 0, 0, 1, 0))
        data += held
    headers.append(struct.pack('<10I', 11, 3, 0, 0, 52 + len(data), len(names), 0, 0, 1, 0))
    header = (b'\x7fELF\x01\x01\x01' + b'\0' * 9 +
              struct.pack('<HHIIIIIHHHHHH', 3, 243, 1, 0, 0, 52 + len(data) + len(names), 3, 52, 0, 0, 40,
                          len(headers), len(headers) - 1))
    return header + data + names + b''.join(headers)


def package(ident, *sections):
    """Return a package envelope for ident whose module has these .tiku.abi sections."""
    manifest = f'id={ident}\nname=Test\n'.encode()
    elf = module(*sections)
    return b'TSAPP001' + struct.pack('<II', len(manifest), len(elf)) + manifest + elf + b'resources'


class BuildIdentityTests(unittest.TestCase):
    def test_selected_repositories_and_stable_header(self):
        """Foreign Git overrides cannot replace product or firmware identity."""
        expected = subprocess.check_output(['git', '-C', str(ROOT), 'rev-parse', '--short=12', 'HEAD'], text=True).strip()
        foundation = ROOT / 'foundation'
        other = subprocess.check_output(['git', '-C', str(foundation), 'rev-parse', '--short=12', 'HEAD'], text=True).strip()
        git_dir = subprocess.check_output(['git', '-C', str(foundation), 'rev-parse', '--absolute-git-dir'], text=True).strip()
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory) / 'identity.h'
            env = dict(os.environ, GIT_DIR=git_dir, GIT_WORK_TREE=str(foundation),
                       GIT_INDEX_FILE=str(Path(directory) / 'absent-index'))
            command = [sys.executable, str(ROOT / 'tools/build_identity.py'), 'label', '--product', str(ROOT),
                       '--firmware', str(foundation), '--output', str(output)]
            subprocess.run(command, env=env, check=True)
            content = output.read_text()
            self.assertIn('Surface ' + expected, content)
            self.assertIn(' / TikuOS ' + other, content)
            self.assertNotIn(other + '-modified', content)
            changed = subprocess.check_output(['git', '-C', str(ROOT), 'status', '--porcelain'], text=True)
            self.assertEqual(expected + '-modified' in content, bool(changed))
            stamp = output.stat().st_mtime_ns
            subprocess.run(command, env=env, check=True)
            self.assertEqual(stamp, output.stat().st_mtime_ns)


class RecordTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        t = self.root = Path(self.tmp.name)
        make_repository(t / 'os', {'main.c': 'int main;\n', '.gitignore': 'build/\n'})
        make_repository(t / 'foundation', {'kit.c': 'int kit;\n'})
        (t / 'assets').mkdir()
        (t / 'assets/icon.txt').write_text('icon\n')
        (t / 'flags').write_text('cc -Os\n')
        (t / 'stamps').mkdir()
        (t / 'stamps/flags-1').write_text('')
        self.sdk('ab')

    def tearDown(self):
        self.tmp.cleanup()

    def sdk(self, digits):
        with zipfile.ZipFile(self.root / 'sdk.zip', 'w') as archive:
            archive.writestr('identity.sha256', digits * 32 + '\n')

    def record(self, *extra, board='p4x_function_ev'):
        t = self.root
        return subprocess.run(
            [sys.executable, str(TOOL), 'record', '--board', board, '--profile', 'desktop-net-packages',
             '--repository', f'tikuos={t / "os"}', '--repository', f'foundation={t / "foundation"}',
             '--repository', f'assets={t / "assets"}', '--repository', f'absent={t / "absent"}',
             '--compiler', 'git', '--flags', str(t / 'flags'), '--named', str(t / 'stamps/flags-*'),
             '--feature', '.surface-net', '--sdk', str(t / 'sdk.zip'),
             '--output', str(t / 'record.h'), '--inputs', str(t / 'inputs.json'), *extra],
            capture_output=True, text=True)

    def input_id(self):
        result = self.record()
        self.assertEqual(result.returncode, 0, result.stderr)
        return re.search(r' input_id=([0-9a-f]{16}) ', (self.root / 'record.h').read_text()).group(1)

    def test_record_states_the_build_and_its_input_id(self):
        """The header starts the node's line; input_id hashes the canonical manifest."""
        t = self.root
        result = self.record()
        self.assertEqual(result.returncode, 0, result.stderr)
        inputs = json.loads((t / 'inputs.json').read_text())
        foundation = git(t / 'foundation', 'rev-parse', 'HEAD').strip()
        self.assertIn('#define SURFACE_BUILD_RECORD "schema=1 board=p4x_function_ev profile=desktop-net-packages '
                      f'input_id={inputs["input_id"]} foundation={foundation[:12]}"\n', (t / 'record.h').read_text())
        manifest = {key: value for key, value in inputs.items() if key != 'input_id'}
        canonical = json.dumps(manifest, sort_keys=True, separators=(',', ':')).encode()
        self.assertEqual(inputs['input_id'], hashlib.sha256(canonical).hexdigest()[:16])
        self.assertEqual(inputs['repositories']['tikuos'],
                         {'revision': git(t / 'os', 'rev-parse', 'HEAD').strip(), 'changes': None})
        self.assertIsNone(inputs['repositories']['assets']['revision'])
        self.assertIsNone(inputs['repositories']['absent'])
        self.assertEqual((inputs['sdk'], inputs['named'], inputs['features'], inputs['flags']),
                         ('ab' * 32, [['flags-1']], ['.surface-net'], ['cc -Os\n']))
        self.assertTrue(inputs['compiler'].startswith('git version'))
        stamps = [(t / name).stat().st_mtime_ns for name in ('record.h', 'inputs.json')]
        self.assertEqual(self.record().returncode, 0)
        self.assertEqual(stamps, [(t / name).stat().st_mtime_ns for name in ('record.h', 'inputs.json')])

    def test_each_input_changes_input_id(self):
        """A change to any input the manifest names gives another input_id."""
        t = self.root

        def stage(root):
            (root / 'main.c').write_text('int staged;\n')
            git(root, 'add', 'main.c')

        # The staged change comes first, against a clean checkout.
        changes = [
            ('a change is staged', lambda: stage(t / 'os')),
            ('a tracked file changes', lambda: (t / 'os/main.c').write_text('int main2;\n')),
            ('an untracked file appears', lambda: (t / 'os/new.c').write_text('int new;\n')),
            ('a file outside Git changes', lambda: (t / 'assets/icon.txt').write_text('icon2\n')),
            ('the flags change', lambda: (t / 'flags').write_text('cc -O2\n')),
            ('a named stamp changes', lambda: os.replace(t / 'stamps/flags-1', t / 'stamps/flags-2')),
            ('the SDK changes', lambda: self.sdk('cd')),
            ('a commit moves HEAD', lambda: git(t / 'foundation', 'commit', '-q', '--allow-empty', '-m', 'Next')),
        ]
        for name, change in changes:
            with self.subTest(name):
                before = self.input_id()
                change()
                self.assertNotEqual(self.input_id(), before)

    def test_ignored_files_leave_input_id(self):
        """Build output a checkout ignores is not an input."""
        before = self.input_id()
        (self.root / 'os/build').mkdir()
        (self.root / 'os/build/main.o').write_text('object\n')
        self.assertEqual(self.input_id(), before)

    def test_nested_checkout_counts_by_its_name(self):
        """A checkout below a tree that Git lists as one untracked name changes
        input_id when it appears and when its name changes; a change inside
        it does not."""
        before = self.input_id()
        make_repository(self.root / 'os/nested', {'lib.c': 'int lib;\n'})
        after = self.input_id()
        self.assertNotEqual(after, before)
        (self.root / 'os/nested/lib.c').write_text('int lib2;\n')
        self.assertEqual(self.input_id(), after)
        os.replace(self.root / 'os/nested', self.root / 'os/moved')
        self.assertNotEqual(self.input_id(), after)

    def test_modified_foundation_is_marked(self):
        """The foundation field says when its checkout differs from its revision."""
        (self.root / 'foundation/kit.c').write_text('int kit2;\n')
        self.input_id()
        foundation = git(self.root / 'foundation', 'rev-parse', 'HEAD').strip()
        self.assertIn(f' foundation={foundation[:12]}-modified"', (self.root / 'record.h').read_text())

    def test_directory_inside_a_checkout_is_a_tree_outside_git(self):
        """A directory below a checkout's top level is hashed, not given that checkout's revision."""
        (self.root / 'os/vendor').mkdir()
        (self.root / 'os/vendor/lib.c').write_text('int lib;\n')
        result = self.record('--repository', f'vendor={self.root / "os/vendor"}')
        self.assertEqual(result.returncode, 0, result.stderr)
        vendor = json.loads((self.root / 'inputs.json').read_text())['repositories']['vendor']
        self.assertIsNone(vendor['revision'])
        self.assertIsNotNone(vendor['changes'])

    def test_names_outside_the_record_are_refused(self):
        """A board with a space, or a repository named twice, writes nothing."""
        self.assertNotEqual(self.record(board='p4x board').returncode, 0)
        self.assertNotEqual(self.record('--repository', f'tikuos={self.root / "os"}').returncode, 0)
        self.assertFalse((self.root / 'record.h').exists())


class CandidateTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        t = Path(self.tmp.name)
        (t / 'image').mkdir()
        (t / 'parent').mkdir()
        self.image = size_fixture.Candidate(t / 'image')
        self.parent = size_fixture.Candidate(t / 'parent', assets=size_fixture.ASSETS - 0x400)
        self.parent_manifest = self.parent.dir / 'candidate.json'
        self.parent_manifest.write_text('{"board": "p4x_function_ev"}\n')
        self.abi = bytes(range(32))
        self.packages = self.image.dir / 'packages'
        self.packages.mkdir()
        (self.packages / 'clock.tsp').write_bytes(package('org.tiku.clock', self.abi))
        (self.packages / 'notes.tsp').write_bytes(package('org.tiku.notes', self.abi))
        self.inputs = t / 'inputs.json'
        self.inputs.write_text(json.dumps({
            'schema': 1, 'board': 'p4x_function_ev', 'profile': 'desktop-net-packages',
            'input_id': '0123456789abcdef', 'sdk': self.abi.hex(),
            'repositories': {'tikuos': {'revision': 'a' * 40, 'changes': None},
                             'assets': {'revision': None, 'changes': 'b' * 64}, 'applications': None}}))
        self.output = self.image.dir / 'candidate.json'

    def tearDown(self):
        self.tmp.cleanup()

    def candidate(self, *extra):
        return subprocess.run(
            [sys.executable, str(TOOL), 'candidate', '--build', str(self.image.dir), '--inputs', str(self.inputs),
             '--flash-layout', str(self.image.layout), '--output', str(self.output), *extra],
            capture_output=True, text=True)

    def test_manifest_names_files_packages_and_parent(self):
        """The manifest holds the inputs' identity, file and package digests,
        the measured regions and the parent's, as the size suite reads them."""
        result = self.candidate('--parent', str(self.parent_manifest))
        self.assertEqual(result.returncode, 0, result.stderr)
        manifest = json.loads(self.output.read_text())
        self.assertEqual((manifest['schema'], manifest['board'], manifest['profile'], manifest['input_id'],
                          manifest['sdk_abi']),
                         (1, 'p4x_function_ev', 'desktop-net-packages', '0123456789abcdef', self.abi.hex()))
        self.assertEqual(manifest['files'], {name: hashlib.sha256((self.image.dir / name).read_bytes()).hexdigest()
                                             for name in ('worker.bin', 'assets.bin', 'worker.elf', 'native.map')})
        self.assertEqual(manifest['packages'], {
            ident: {'file': name, 'sha256': hashlib.sha256((self.packages / name).read_bytes()).hexdigest()}
            for ident, name in (('org.tiku.clock', 'clock.tsp'), ('org.tiku.notes', 'notes.tsp'))})
        self.assertEqual(manifest['regions'], {row['name']: {'used': row['used'], 'remaining': row['remaining']}
                                               for row in self.image.measure()})
        self.assertEqual(manifest['parent_regions'], {row['name']: {'remaining': row['remaining']}
                                                      for row in self.parent.measure()})
        self.assertNotEqual(manifest['parent_regions']['assets.bin']['remaining'],
                            manifest['regions']['assets.bin']['remaining'])
        self.assertEqual(manifest['parent'], hashlib.sha256(self.parent_manifest.read_bytes()).hexdigest())
        self.assertEqual(manifest['repositories'], {'tikuos': {'revision': 'a' * 40, 'modified': False},
                                                    'assets': {'revision': None, 'modified': True},
                                                    'applications': None})
        self.assertIn('candidate_id ' + hashlib.sha256(self.output.read_bytes()).hexdigest(), result.stdout)
        self.assertEqual(size_fixture.size.read_candidate(str(self.output))['parent'], manifest['parent_regions'])

    def test_refusals_write_no_manifest(self):
        """A package for another SDK, a repeated package ID and a parent for
        another board each stop the manifest."""
        other = self.parent.dir / 'other.json'
        other.write_text('{"board": "ra8p1"}\n')
        cases = [
            ('a package for another SDK', 'old.tsp', package('org.tiku.old', bytes(32)), (), ['old.tsp']),
            ('a package whose identity is outside its image', 'loose.tsp',
             package('org.tiku.loose', (self.abi, 0, SHT_PROGBITS)), (), ['loose.tsp', 'no allocated .tiku.abi']),
            ('a package whose identity is 16 bytes', 'short.tsp', package('org.tiku.short', self.abi[:16]), (),
             ['short.tsp', 'not 32 bytes']),
            ('a repeated package ID', 'again.tsp', package('org.tiku.clock', self.abi), (),
             ['again.tsp', 'clock.tsp']),
            ('a parent for another board', None, None, ('--parent', str(other)),
             ['the parent is for board ra8p1']),
        ]
        for name, file, data, extra, named in cases:
            with self.subTest(name):
                if file:
                    (self.packages / file).write_bytes(data)
                try:
                    result = self.candidate(*extra)
                finally:
                    if file:
                        (self.packages / file).unlink()
                self.assertNotEqual(result.returncode, 0)
                for text in named:
                    self.assertIn(text, result.stderr)
                self.assertFalse(self.output.exists())

    def inputs_for(self, board):
        data = json.loads(self.inputs.read_text())
        data['board'] = board
        self.inputs.write_text(json.dumps(data))

    def test_manifest_of_an_ek_ra8p1_image(self):
        """The inputs' board chooses the files and the regions: native.elf and
        main.map, measured without a flash layout."""
        (Path(self.tmp.name) / 'arm').mkdir()
        image = size_fixture.Ra8p1Candidate(Path(self.tmp.name) / 'arm')
        (image.dir / 'packages').mkdir()
        (image.dir / 'packages/clock.tsp').write_bytes(package('org.tiku.clock', self.abi))
        self.inputs_for('ra8p1')
        output = image.dir / 'candidate.json'
        result = subprocess.run(
            [sys.executable, str(TOOL), 'candidate', '--build', str(image.dir), '--inputs', str(self.inputs),
             '--output', str(output)], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        manifest = json.loads(output.read_text())
        self.assertEqual(('ra8p1', self.abi.hex()), (manifest['board'], manifest['sdk_abi']))
        self.assertEqual(manifest['files'], {name: hashlib.sha256((image.dir / name).read_bytes()).hexdigest()
                                             for name in ('native.elf', 'main.map')})
        self.assertEqual(manifest['regions'], {row['name']: {'used': row['used'], 'remaining': row['remaining']}
                                               for row in image.measure()})
        self.assertEqual(['org.tiku.clock'], list(manifest['packages']))
        self.assertNotIn('parent', manifest)

    def test_manifest_of_an_s31_image(self):
        """An S31 image has no SDK and no packages directory: its manifest
        names main.bin, partition-table.bin, main.elf and main.map, the
        regions measured from them, a null sdk_abi and no package."""
        (Path(self.tmp.name) / 's31').mkdir()
        image = size_fixture.S31Candidate(Path(self.tmp.name) / 's31')
        data = json.loads(self.inputs.read_text())
        data.update(board='esp32s31_korvo1', profile='desktop', sdk=None)
        self.inputs.write_text(json.dumps(data))
        output = image.dir / 'candidate.json'
        result = subprocess.run(
            [sys.executable, str(TOOL), 'candidate', '--build', str(image.dir), '--inputs', str(self.inputs),
             '--output', str(output)], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        manifest = json.loads(output.read_text())
        self.assertEqual(('esp32s31_korvo1', 'desktop', None, {}),
                         (manifest['board'], manifest['profile'], manifest['sdk_abi'], manifest['packages']))
        self.assertEqual(manifest['files'], {name: hashlib.sha256((image.dir / name).read_bytes()).hexdigest()
                                             for name in ('main.bin', 'partition-table.bin', 'main.elf',
                                                          'main.map')})
        self.assertEqual(manifest['regions'], {row['name']: {'used': row['used'], 'remaining': row['remaining']}
                                               for row in image.measure()})
        self.assertIn('0 packages', result.stdout)

    def test_board_without_a_size_profile_writes_no_manifest(self):
        self.inputs_for('esp32s31_function_coreboard1')
        result = self.candidate()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("no size profile for board 'esp32s31_function_coreboard1'", result.stderr)
        self.assertFalse(self.output.exists())


class SectionTests(unittest.TestCase):
    """elf_section() takes the section the module loader takes by that name."""

    def setUp(self):
        self.abi, self.other = bytes(range(32)), bytes(range(32, 64))

    def test_the_allocated_section_is_taken(self):
        """A section of the name outside the image, before or after, does not count."""
        loose = (self.other, 0, SHT_PROGBITS)
        for name, elf in (('alone', module(self.abi)), ('after a copy outside the image', module(loose, self.abi)),
                          ('before a copy outside the image', module(self.abi, loose))):
            with self.subTest(name):
                self.assertEqual(tool.elf_section(elf, '.tiku.abi'), self.abi)

    def test_modules_a_load_refuses_have_no_section(self):
        """No allocated section of the name, a second one, and one without
        file data are each an error."""
        cases = [
            ('only outside the image', module((self.abi, 0, SHT_PROGBITS)), 'no allocated .tiku.abi'),
            ('another name', module(self.abi), 'no allocated .tiku.sdk'),
            ('two in the image', module(self.abi, self.other), 'more than one allocated .tiku.abi'),
            ('no file data', module((self.abi, SHF_ALLOC, SHT_NOBITS)), 'no file data'),
        ]
        for name, elf, message in cases:
            with self.subTest(name):
                wanted = '.tiku.sdk' if name == 'another name' else '.tiku.abi'
                with self.assertRaisesRegex(ValueError, re.escape(message)):
                    tool.elf_section(elf, wanted)


class ImageRuleTests(unittest.TestCase):
    def test_record_names_the_allocator_a_processes_image_compiles(self):
        """The P4X image's record takes the TLSF directory as a tree whenever
        the image compiles tlsf.c from it; no other tree it names holds it."""
        text = (ROOT / 'platform/tikuos/p4x-image.mk').read_text()
        self.assertIn('$(app_tlsf): $(TIKU_APP_TLSF_DIR)/tlsf.c', text)
        recipe = re.search(r'build_identity\.py record (?:.*\\\n)*.*\n', text).group(0)
        self.assertIn(' $(if $(app_tlsf),tlsf=$(TIKU_APP_TLSF_DIR))) ', recipe)

    def test_ek_ra8p1_record_names_the_trees_of_the_p4x_record(self):
        """The EK-RA8P1 image's record is for board ra8p1 and names each tree
        the P4X record names without a condition, under the same name; its
        candidate is made from the inputs that record wrote."""
        def trees(text):
            recipe = re.search(r'build_identity\.py record (?:.*\\\n)*.*\n', text).group(0)
            return set(re.findall(r'[ ,](\w+)=', re.sub(r'\$\(if .*?\)\)', '', recipe)))
        native = (ROOT / 'product/ra8p1-native.mk').read_text()
        self.assertEqual(trees((ROOT / 'platform/tikuos/p4x-image.mk').read_text()), trees(native))
        self.assertEqual(9, len(trees(native)))
        self.assertIn('\nSURFACE_BENCH_BOARD := ra8p1\n', native)
        self.assertIn(' record --board $(SURFACE_BENCH_BOARD) ', native)
        self.assertIn(' --output $@ --inputs $(RA8P1_BUILD_INPUTS)\n', native)
        self.assertIn(' candidate --build $(BUILD_DIR) --inputs $(RA8P1_BUILD_INPUTS) ', native)

    def test_s31_record_names_the_trees_of_the_p4x_record(self):
        """The S31 desktop's record is for the board the build names and
        names each tree the P4X record names without a condition, under the
        same name; it is compiled into diagnostics.o, and the candidate is
        made from the inputs that record wrote, after the image and its
        partition table."""
        def trees(text):
            recipe = re.search(r'build_identity\.py record (?:.*\\\n)*.*\n', text).group(0)
            return set(re.findall(r'[ ,](\w+)=', re.sub(r'\$\(if .*?\)\)', '', recipe)))
        firmware = (ROOT / 'desktop/firmware.mk').read_text()
        self.assertEqual(trees((ROOT / 'platform/tikuos/p4x-image.mk').read_text()), trees(firmware))
        self.assertIn('\nSURFACE_BENCH_BOARD := $(BOARD)\n', firmware)
        self.assertIn(' record --board $(SURFACE_BENCH_BOARD) --profile $(SURFACE_PROFILE) ', firmware)
        self.assertIn('\nS31_BUILD_RECORD_OBJ := $(S31_OUT)/$(SURFACE_ROOT)/platform/tikuos/diagnostics.o\n',
                      firmware)
        self.assertIn('\n$(S31_BUILD_RECORD_OBJ): private CFLAGS += -include $(S31_BUILD_RECORD)\n', firmware)
        self.assertIn(' --output $@ --inputs $(S31_BUILD_INPUTS)\n', firmware)
        self.assertIn('\ns31-candidate: all\n', firmware)
        self.assertIn(' candidate --build $(S31_OUT) --inputs $(S31_BUILD_INPUTS) ', firmware)
