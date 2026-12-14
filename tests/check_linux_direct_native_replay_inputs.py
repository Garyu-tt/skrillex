# SPDX-License-Identifier: GPL-3.0-or-later
# Synthetic input snapshot tests; no guest execution or real kernel required.
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

SCRIPT = Path(__file__).resolve().with_name('check_linux_direct_native_replay.sh')


class ReplayInputs(unittest.TestCase):
    def test_verified_inputs_are_used(self):
        for scenario in ('stable', 'kernel-changed', 'initramfs-changed', 'wrong-kernel', 'wrong-initramfs'):
            with self.subTest(scenario=scenario), tempfile.TemporaryDirectory() as td:
                root = Path(td)
                bin_dir = root / 'bin'
                bin_dir.mkdir()
                kernel, initramfs, report = (root / n for n in ('kernel', 'initramfs', 'report'))
                kernel.write_bytes(b'bad' if scenario == 'wrong-kernel' else b'k')
                initramfs.write_bytes(b'bad' if scenario == 'wrong-initramfs' else b'ii')

                def stub(name, body):
                    path = bin_dir / name
                    path.write_text(body)
                    path.chmod(0o755)

                stub('cc-stub', '''#!/bin/sh
set -eu
case "$SCENARIO" in
    kernel-changed) printf changed > "$ORIGINAL_KERNEL";;
    initramfs-changed) printf changed > "$ORIGINAL_INITRAMFS";;
esac
''')
                stub('qemu-stub', '''#!/bin/sh
set -eu
[ "$(cat "$2")" = k ]
[ "$(cat "$3")" = ii ]
head -c 348 /dev/zero > "$4"
''')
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
                           ORIGINAL_KERNEL=str(kernel), ORIGINAL_INITRAMFS=str(initramfs), TMPDIR=td)
                result = subprocess.run(['sh', str(SCRIPT), str(kernel), str(initramfs), str(report)],
                                        env=env, capture_output=True, text=True, timeout=10)
                self.assertFalse(list(root.glob('tmp.*')))
                self.assertFalse(list(root.glob('.native-report.*')))
                if scenario.startswith('wrong-'):
                    self.assertEqual(result.returncode, 3, (result.stdout, result.stderr))
                    self.assertNotIn('PASS:', result.stdout)
                    self.assertFalse(report.exists())
                else:
                    self.assertEqual(result.returncode, 0, (result.stdout, result.stderr))
                    self.assertIn('PASS:', result.stdout)
                    self.assertEqual(report.read_bytes(), bytes(348))
                if scenario == 'kernel-changed':
                    self.assertEqual(kernel.read_bytes(), b'changed')
                if scenario == 'initramfs-changed':
                    self.assertEqual(initramfs.read_bytes(), b'changed')


if __name__ == '__main__':
    unittest.main()
