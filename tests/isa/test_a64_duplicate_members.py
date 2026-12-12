"""Ambiguous JSON must not be silently normalized into A64 inventory evidence."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

IMPORTER = Path(__file__).resolve().parents[2] / 'tools' / 'isa' / 'import_a64.py'
DOCUMENT = '{"_type":"Instruction.Instructions","instructions":[{"_type":"Instruction.InstructionSet","name":"A64","read_width":32,"children":[{"_type":"Instruction.Instruction","name":"ORIGINAL"}]}]}'


class DuplicateMembers(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.source = self.root / 'source'
        self.source.mkdir()
        self.git('init', '-q')
        self.profile = self.root / 'profile.json'
        self.output = self.root / 'output.json'
        self.commit_document(DOCUMENT)
        self.profile.write_text(self.valid_profile(), encoding='utf-8')
        initial = self.invoke()
        self.assertEqual(initial.returncode, 0, initial.stderr)
        self.expected = self.output.read_bytes()

    def git(self, *args):
        return subprocess.check_output(['git', '-C', str(self.source), *args], text=True)

    def commit_document(self, document):
        (self.source / 'Instructions.json').write_text(document, encoding='utf-8')
        self.git('add', 'Instructions.json')
        self.git('-c', 'user.name=Test', '-c', 'user.email=test@example.invalid',
                 'commit', '-qm', 'fixture')
        self.revision = self.git('rev-parse', 'HEAD').strip()

    def valid_profile(self):
        return json.dumps({'source': {'revision': self.revision}})

    def invoke(self):
        return subprocess.run([sys.executable, str(IMPORTER), '--source-root', str(self.source),
                               '--profile', str(self.profile), '--output', str(self.output)],
                              capture_output=True, text=True, timeout=20)

    def assert_rejected(self):
        result = self.invoke()
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn('duplicate JSON member', result.stderr)
        self.assertEqual(self.output.read_bytes(), self.expected)

    def test_profile_duplicate(self):
        for prefix in ['"source":{},', r'"s\u006furce":{},']:
            with self.subTest(prefix=prefix):
                self.profile.write_text('{' + prefix + self.valid_profile()[1:], encoding='utf-8')
                self.assert_rejected()
        self.profile.write_text(self.valid_profile(), encoding='utf-8')
        self.assertEqual(self.invoke().returncode, 0)
        self.assertEqual(self.output.read_bytes(), self.expected)

    def test_source_duplicate(self):
        for prefix in ['"name":"ALTERED",', r'"n\u0061me":"ALTERED",']:
            with self.subTest(prefix=prefix):
                self.commit_document(DOCUMENT.replace('"name":"ORIGINAL"', prefix + '"name":"ORIGINAL"'))
                self.profile.write_text(self.valid_profile(), encoding='utf-8')
                self.assert_rejected()
        self.commit_document(DOCUMENT)
        self.profile.write_text(self.valid_profile(), encoding='utf-8')
        self.assertEqual(self.invoke().returncode, 0)
        actual, expected = json.loads(self.output.read_bytes()), json.loads(self.expected)
        self.assertEqual(actual["forms"], expected["forms"])
        self.assertEqual(actual["source_sha256"], expected["source_sha256"])


if __name__ == '__main__':
    unittest.main()
