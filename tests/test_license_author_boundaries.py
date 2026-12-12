#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Git author records must not split on Unicode line separators."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

AUDIT = Path(__file__).resolve().parents[1] / 'tools' / 'license_audit.py'


class AuthorBoundaries(unittest.TestCase):
    def test_author_records(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            env = {k: v for k, v in os.environ.items() if not k.startswith('GIT_')}
            env.update(GIT_CONFIG_NOSYSTEM='1', GIT_CONFIG_GLOBAL=str(root / 'no-config'))

            def git(*args):
                return subprocess.check_output(['git', *args], cwd=root, env=env)

            git('init', '-q')
            git('config', 'user.email', 'fixture@example.invalid')
            git('config', 'commit.gpgsign', 'false')
            names = ['Ordinary', 'A\u0085B', 'C\u2028D', 'E\u2029F', 'Ordinary']
            for index, name in enumerate(names):
                git('config', 'user.name', name)
                (root / 'file.txt').write_text(str(index), encoding='utf-8')
                git('add', '--', 'file.txt')
                git('commit', '-qm', 'fixture')
                report = json.loads(subprocess.check_output(
                    [sys.executable, str(AUDIT)], cwd=root, env=env))
                expected = sorted({f'{author} <fixture@example.invalid>' for author in names[:index + 1]})
                with self.subTest(index=index):
                    self.assertEqual(report['files'][0]['git_authors'], expected)
                    self.assertEqual(report['files'][0]['review'], 'unverified')


if __name__ == '__main__':
    unittest.main()
