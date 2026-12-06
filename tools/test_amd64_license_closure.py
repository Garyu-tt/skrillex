#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Synthetic regression for full provenance-notice collection."""
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest


class LicenseClosureTests(unittest.TestCase):
    def test_notice_after_thirty_matches_is_retained(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for name in ('source', 'include', 'tools'):
                (root / name).mkdir()
            shutil.copyfile(Path(__file__).with_name('amd64_license_closure.py'),
                            root / 'tools/amd64_license_closure.py')
            (root / 'Makefile').write_text('X64_TEST = source/x64_run.c\n')
            notices = [f'/* Copyright synthetic {i} */' for i in range(35)]
            notices.append('/* Adapted from synthetic tail */')
            source = root / 'source/x64_run.c'
            source.write_text('/* SPDX-License-Identifier: GPL-2.0-or-later */\n'
                              '#include "local.h"\n' + '\n'.join(notices) +
                              '\nint main(void){return 0;}\n')
            (root / 'include/local.h').write_text('/* Copyright synthetic header */\n')
            def run(*args):
                return subprocess.check_output(args, cwd=root, text=True)
            run('git', 'init', '-q')
            run('git', 'add', '.')
            run('git', '-c', 'user.name=Fixture', '-c', 'user.email=fixture@example.invalid',
                '-c', 'commit.gpgsign=false', 'commit', '-qm', 'fixture')
            report = json.loads(run(sys.executable, 'tools/amd64_license_closure.py'))
            files = {f['path']: f for f in report['files']}
            self.assertEqual(set(files), {'include/local.h', 'source/x64_run.c'})
            record = files['source/x64_run.c']
            self.assertEqual(record['notices'], notices)
            self.assertEqual(record['spdx'], ['GPL-2.0-or-later'])
            self.assertEqual(record['sha256'], hashlib.sha256(source.read_bytes()).hexdigest())
            self.assertEqual(files['include/local.h']['notices'], ['/* Copyright synthetic header */'])
            self.assertTrue(all(f['review'] == 'unverified' for f in files.values()))


if __name__ == '__main__':
    unittest.main()
