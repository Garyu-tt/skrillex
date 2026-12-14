#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Ensure the replay acceptance oracle refuses disabled assertions."""
import os
import pathlib
import subprocess
import sys
import tempfile
import unittest


class ReplayAssertionGuard(unittest.TestCase):
    def test_optimized_invocations_refuse_before_running_guest(self):
        script = pathlib.Path(__file__).with_name('linux_replay_cli.py')
        env = os.environ.copy()
        env.pop('PYTHONOPTIMIZE', None)
        with tempfile.TemporaryDirectory() as temp:
            marker = pathlib.Path(temp) / 'called'
            fake = [sys.executable, '-c',
                    'import pathlib,sys; pathlib.Path(sys.argv[1]).touch()',
                    str(marker)]
            for flags, optimize in [(['-O'], None), (['-OO'], None),
                                    ([], '1'), ([], '2')]:
                with self.subTest(flags=flags, optimize=optimize):
                    child_env = env.copy()
                    if optimize is not None:
                        child_env['PYTHONOPTIMIZE'] = optimize
                    run = subprocess.run([sys.executable, *flags, str(script), *fake],
                                         env=child_env, capture_output=True, timeout=30)
                    self.assertNotEqual(run.returncode, 0)
                    self.assertEqual(run.stdout, b'')
                    self.assertIn(b'Replay acceptance requires Python assertions', run.stderr)
                    self.assertFalse(marker.exists())


if __name__ == '__main__':
    unittest.main()
