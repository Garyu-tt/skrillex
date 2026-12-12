"""The A64 CLI must inventory the pinned Git object, not hidden worktree edits."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

IMPORTER = Path(__file__).resolve().parents[2] / 'tools' / 'isa' / 'import_a64.py'


def fixture(name):
    return {'_type': 'Instruction.Instructions', 'instructions': [
        {'_type': 'Instruction.InstructionSet', 'name': 'A64', 'read_width': 32,
         'children': [{'_type': 'Instruction.Instruction', 'name': name}]}]}


class PinnedBlob(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.source = self.root / 'source'
        self.source.mkdir()
        self.git('init', '-q')
        self.file = self.source / 'Instructions.json'
        self.file.write_text(json.dumps(fixture('ORIGINAL')), encoding='utf-8')
        self.git('add', 'Instructions.json')
        self.git('-c', 'user.name=Test', '-c', 'user.email=test@example.invalid',
                 'commit', '-qm', 'fixture')
        self.revision = self.git('rev-parse', 'HEAD').strip()
        self.profile = self.root / 'profile.json'
        self.profile.write_text(json.dumps({'source': {'revision': self.revision}}), encoding='utf-8')
        self.output = self.root / 'output.json'

    def git(self, *args):
        return subprocess.check_output(['git', '-C', str(self.source), *args], text=True)

    def invoke(self):
        return subprocess.run([sys.executable, str(IMPORTER), '--source-root', str(self.source),
                               '--profile', str(self.profile), '--output', str(self.output)],
                              capture_output=True, text=True, timeout=20)

    def test_hidden_worktree_edits(self):
        for flag, reset in [('--assume-unchanged', '--no-assume-unchanged'),
                            ('--skip-worktree', '--no-skip-worktree')]:
            with self.subTest(flag=flag):
                self.file.write_text(json.dumps(fixture('ORIGINAL')), encoding='utf-8')
                self.git('update-index', reset, 'Instructions.json')
                initial = self.invoke()
                self.assertEqual(initial.returncode, 0, initial.stderr)
                expected = self.output.read_bytes()
                self.git('update-index', flag, 'Instructions.json')
                self.file.write_text(json.dumps(fixture('ALTERED')), encoding='utf-8')
                self.assertEqual(self.git('status', '--porcelain'), '')
                result = self.invoke()
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(self.output.read_bytes(), expected)
                self.git('update-index', reset, 'Instructions.json')

    def test_visible_dirty_checkout_refused(self):
        self.file.write_text(json.dumps(fixture('ALTERED')), encoding='utf-8')
        result = self.invoke()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('checkout is not clean', result.stderr)
        self.assertFalse(self.output.exists())

    def test_wrong_revision_refused(self):
        self.profile.write_text(json.dumps({'source': {'revision': '0' * 40}}), encoding='utf-8')
        result = self.invoke()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('revision mismatch', result.stderr)
        self.assertFalse(self.output.exists())


if __name__ == '__main__':
    unittest.main()
