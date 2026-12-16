"""Synthetic preflight regression; no guest, checkpoint or real build required.
Run: python3 -B experiments/ubuntu-init-witness/test_reproduce_preflight.py
"""
import hashlib
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

SCRIPT = Path(__file__).with_name('reproduce-init.sh')
PIN = 'aa5d3d7818b006df47593e1ffb6346739e8af259'


class Preflight(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.src = self.root / 'source'
        self.src.mkdir()
        self.inputs = self.root / 'inputs'
        self.inputs.mkdir()
        self.snapshot = self.root / 'snapshot'
        self.snapshot.write_bytes(b'synthetic checkpoint')
        self.out = self.root / 'result'
        self.env = {k: v for k, v in os.environ.items() if not k.startswith('GIT_')}
        self.env.update(HOME=str(self.root), GIT_CONFIG_NOSYSTEM='1',
                        GIT_CONFIG_GLOBAL=os.devnull)
        self.git('init', '-q')
        (self.src / 'tracked').write_text('original\n')
        (self.src / '.gitignore').write_text('ignored\n')
        evidence = self.src / 'evidence'
        evidence.mkdir()
        (self.inputs / 'input').write_bytes(b'input')
        (evidence / 'INPUT-SHA256SUMS').write_text(hashlib.sha256(b'input').hexdigest() + '  input\n')
        (evidence / 'CHECKPOINT-SHA256SUMS').write_text(hashlib.sha256(self.snapshot.read_bytes()).hexdigest() + '\n')
        self.git('add', '.')
        self.git('-c', 'user.name=Fixture', '-c', 'user.email=fixture@example.invalid', 'commit', '-qm', 'fixture')
        commit = self.git('rev-parse', 'HEAD').strip()
        script = SCRIPT.read_text()
        self.assertEqual(script.count(PIN), 1)
        self.script = self.root / 'reproduce.sh'
        self.script.write_text(script.replace(PIN, commit))
        bin_dir = self.root / 'bin'
        bin_dir.mkdir()
        make = bin_dir / 'make'
        make.write_text('#!/bin/sh\necho synthetic-make-boundary\nexit 73\n')
        make.chmod(0o755)
        self.env['PATH'] = str(bin_dir) + os.pathsep + self.env['PATH']

    def git(self, *args):
        return subprocess.check_output(['git', '-C', str(self.src), *args], env=self.env, text=True)

    def run_script(self, source=None, output=None):
        return subprocess.run(['sh', str(self.script), str(source or self.src), str(self.inputs),
                               str(self.snapshot), str(output or self.out)], env=self.env,
                              capture_output=True, text=True, timeout=20)

    def refuse(self, message, **kwargs):
        result = self.run_script(**kwargs)
        self.assertEqual(result.returncode, 4, result.stderr)
        self.assertIn(message, result.stderr)
        self.assertFalse(self.out.exists())

    def test_assume_unchanged(self):
        self.git('update-index', '--assume-unchanged', 'tracked')
        (self.src / 'tracked').write_text('changed\n')
        self.refuse('Source index must not hide tracked files')

    def test_skip_worktree(self):
        self.git('update-index', '--skip-worktree', 'tracked')
        (self.src / 'tracked').write_text('changed\n')
        self.refuse('Source index must not hide tracked files')

    def test_dirty(self):
        (self.src / 'tracked').write_text('changed\n')
        self.refuse('Source digest mismatch')

    def test_ignored(self):
        (self.src / 'ignored').write_text('stale\n')
        self.refuse('Source checkout must be fresh')

    def test_untracked(self):
        (self.src / 'untracked').write_text('stale\n')
        self.refuse('Source checkout must be fresh')

    def test_subdirectory(self):
        self.refuse('Source must be the worktree root', source=self.src / 'evidence')

    def test_output_inside_source(self):
        output = self.src / 'result'
        result = self.run_script(output=output)
        self.assertEqual(result.returncode, 2, result.stderr)
        self.assertFalse(output.exists())

    def test_clean_reaches_build_boundary(self):
        result = self.run_script()
        self.assertEqual(result.returncode, 73, result.stderr)
        self.assertEqual((self.out / 'build.log').read_text(), 'synthetic-make-boundary\n')
        self.assertFalse((self.out / 'serial.log').exists())


if __name__ == '__main__':
    unittest.main()
