# SPDX-License-Identifier: GPL-3.0-or-later
"""Synthetic regression for input replacement at snapshot open."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

SCRIPT = Path(__file__).resolve().with_name('check_linux_direct_native_replay.sh')


class ReplayCopy(unittest.TestCase):
    def test_snapshot_open(self):
        for scenario in ('stable', 'kernel-fifo', 'initramfs-fifo', 'kernel-link', 'initramfs-link'):
            with self.subTest(scenario=scenario), tempfile.TemporaryDirectory() as td:
                root = Path(td)
                bin_dir = root / 'bin'
                bin_dir.mkdir()
                kernel, initramfs, report = (root / n for n in ('kernel', 'initramfs', 'report'))
                kernel.write_bytes(b'k')
                initramfs.write_bytes(b'ii')
                source = initramfs if scenario.startswith('initramfs') else kernel
                target = root / 'same-bytes'
                target.write_bytes(source.read_bytes())

                def stub(name, body):
                    path = bin_dir / name
                    path.write_text(body)
                    path.chmod(0o755)

                mutation = '''
if [ "$src" = "$RACE_SOURCE" ] && [ "$SCENARIO" != stable ]; then
    rm -- "$src"
    case "$SCENARIO" in
        *-fifo) mkfifo -- "$src";;
        *-link) ln -s -- "$RACE_TARGET" "$src";;
    esac
fi
'''
                stub('cat', '#!/bin/sh\nset -eu\nsrc=${2:-}\n' + mutation + 'exec "$REAL_CAT" "$@"\n')
                stub('dd', '#!/bin/sh\nset -eu\nsrc=${1#if=}\n' + mutation + 'exec "$REAL_DD" "$@"\n')
                stub('cc-stub', '#!/bin/sh\nexit 0\n')
                stub('qemu-stub', '#!/bin/sh\nhead -c 348 /dev/zero > "$4"\n')
                stub('sha256sum', '''#!/usr/bin/env python3
import hashlib, sys
pinned = {
    b'k': 'd540850bfbf1beba3ded6b2965b9d0249b23fbcb3e90e7dc0845ac7ad86bc861',
    b'ii': '1d4f46893301bd15c214524dab0e44c33d79cf549bc0bb14711ab2224b548d40',
    bytes(348): '464171e68d8448b8ce83a977a40541b572dae334b0a43f05610e67cfa05815b2',
}
data = sys.stdin.buffer.read()
print(pinned.get(data, hashlib.sha256(data).hexdigest()), ' -')
''')
                env = dict(os.environ, PATH=str(bin_dir) + ':' + os.environ['PATH'],
                           CROSS_CC='cc-stub', QEMU_AARCH64='qemu-stub', SCENARIO=scenario,
                           RACE_SOURCE=str(source), RACE_TARGET=str(target), TMPDIR=td,
                           REAL_CAT=shutil.which('cat'), REAL_DD=shutil.which('dd'))
                result = subprocess.run(['timeout', '8', 'sh', str(SCRIPT), str(kernel), str(initramfs), str(report)],
                                        env=env, capture_output=True, text=True, timeout=12)
                if scenario == 'stable':
                    self.assertEqual(result.returncode, 0, (result.stdout, result.stderr))
                    self.assertIn('PASS:', result.stdout)
                    self.assertEqual(report.read_bytes(), bytes(348))
                else:
                    self.assertNotIn(result.returncode, (0, 124), (result.stdout, result.stderr))
                    self.assertNotIn('PASS:', result.stdout)
                    self.assertFalse(report.exists())
                self.assertFalse(list(root.glob('tmp.*')))
                self.assertFalse(list(root.glob('.native-report.*')))


if __name__ == '__main__':
    unittest.main()
