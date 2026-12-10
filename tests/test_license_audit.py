# SPDX-License-Identifier: GPL-2.0-or-later
"""Regression: a tracked filename is not a Git wildcard."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

AUDIT = Path(__file__).resolve().parents[1] / 'tools' / 'license_audit.py'


class LicenseAuditTest(unittest.TestCase):
    def test_literal_bracket_path_history(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            env = {k: v for k, v in os.environ.items() if not k.upper().startswith('GIT_')}
            env.update(GIT_CONFIG_NOSYSTEM='1', GIT_CONFIG_GLOBAL=os.devnull)

            def git(*args):
                return subprocess.check_output(['git', *args], cwd=root, env=env)

            git('init', '-q')
            for path, author, content in [('a[1].c', 'Alice', 'literal'),
                                          ('a1.c', 'Bob', 'other')]:
                (root / path).write_text(content, encoding='utf-8')
                git('--literal-pathspecs', 'add', '--', path)
                git('-c', f'user.name={author}', '-c', f'user.email={author.lower()}@example.test',
                    'commit', '-qm', path)
            report = json.loads(subprocess.check_output(
                [sys.executable, str(AUDIT)], cwd=root, env=env))
            files = {entry['path']: entry for entry in report['files']}
            self.assertEqual(set(files), {'a[1].c', 'a1.c'})
            self.assertEqual(files['a[1].c']['git_authors'], ['Alice <alice@example.test>'])
            self.assertEqual(files['a1.c']['git_authors'], ['Bob <bob@example.test>'])
            self.assertEqual(report['revision'], git('rev-parse', 'HEAD').decode().strip())


if __name__ == '__main__':
    unittest.main()
